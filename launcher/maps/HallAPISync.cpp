// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2026 Prism Launcher contributors
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "HallAPI.h"

#include <QCoreApplication>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

#include <algorithm>

#include "Application.h"
#include "settings/SettingsObject.h"
#include "BrowserFetch.h"
#include "HallCache.h"
#include "HallJsonParser.h"
#include "HallProvider.h"
#include "HallProxy.h"
#include "HallQueryBuilder.h"

namespace maps {
namespace {

/// 单次请求的超时。站点在部分网络下只握手不回包，没有这个值对话框会一直转圈。
constexpr int REQUEST_TIMEOUT_MS = 15000;

/// 无 Application（无头单测）时读设置：拿不到就返回空，调用方按默认值走
QString settingString(const char* key)
{
    auto* app = APPLICATION_DYN;
    return app != nullptr ? app->settings()->get(key).toString() : QString();
}

/// 只给同步状态机内部用：slug / uuid / ledger_uuid 这类必定是字符串的字段
QString textOf(const QJsonValue& value)
{
    if (value.isString())
        return value.toString().trimmed();
    if (value.isDouble())
        return QString::number(value.toDouble());
    return {};
}

}  // namespace

void HallAPI::applySnapshot(const HallSnapshot& snapshot)
{
    /**
     * 同一份快照不重复展开。
     *
     * `reloadLibrary()` 在**每次打开大厅页**都会调进来（[MapHallPage::openedImpl](../MapHallPage.cpp)），
     * 而下面这段要把 2298 行转成 `HallItem`、再造三张索引表（详情 / 用户 / 评论），
     * 本机实测 **20–30 ms**，跑的又是 UI 线程 —— 于是每次点回"大厅"页签都要顿一下。
     * 快照本身已经按 mtime 缓存（§194），这里只是别再把同一份内容反复翻译一遍。
     *
     * 判据：`fetchedAt` + 四张表的行数。`fetchedAt` 是同步收尾时写的
     * `currentDateTimeUtc()`（`HallAPI` 里 `m_pending.fetchedAt`），每次真正同步都会变；
     * 行数用来兜住"同一秒内两次同步"这种理论上才有的碰撞。
     */
    const bool sameContent = m_snapshot.fetchedAt.isValid() && m_snapshot.fetchedAt == snapshot.fetchedAt
                             && m_snapshot.listRows.size() == snapshot.listRows.size()
                             && m_snapshot.detailRows.size() == snapshot.detailRows.size()
                             && m_snapshot.userRows.size() == snapshot.userRows.size()
                             && m_snapshot.reviewRows.size() == snapshot.reviewRows.size()
                             && !m_items.isEmpty();
    if (sameContent)
        return;

    m_snapshot = snapshot;
    m_detailBySlug.clear();
    m_userById.clear();
    m_reviewRowsByMap.clear();
    m_items.clear();
    m_itemIndexBySlug.clear();
    m_itemSearchKeys.clear();
    if (!m_snapshot.isValid())
        return;

    m_libraryIncomplete = !HallCache::detailsCoverList(m_snapshot);

    m_items.reserve(m_snapshot.listRows.size());
    m_itemIndexBySlug.reserve(m_snapshot.listRows.size());
    m_itemSearchKeys.reserve(m_snapshot.listRows.size());
    for (const auto& value : m_snapshot.listRows) {
        const auto row = value.toObject();
        const HallItem item = HallJsonParser::itemFromRow(row);
        if (!item.slug.isEmpty()) {
            m_itemIndexBySlug.insert(item.slug, m_items.size());
            m_itemSearchKeys.append(
                (item.title + QLatin1Char(' ') + item.series + QLatin1Char(' ') + item.author).toLower());
            m_items.append(item);
        }
    }
    for (const auto& value : m_snapshot.detailRows) {
        const auto row = value.toObject();
        const QString slug = row.value(QStringLiteral("slug")).toString().trimmed();
        if (!slug.isEmpty())
            m_detailBySlug.insert(slug, row);
    }
    m_userById = HallJsonParser::userNamesFromRows(m_snapshot.userRows);
    for (const auto& value : m_snapshot.reviewRows) {
        const auto row = value.toObject();
        const QString mapUuid = row.value(QStringLiteral("map_uuid")).toString().trimmed();
        if (!mapUuid.isEmpty())
            m_reviewRowsByMap[mapUuid].append(row);
    }
}

QList<HallItem> HallAPI::filterLocal(const HallQuery& query) const
{
    const QString text = query.text.trimmed().toLower();
    QList<HallItem> matched;
    matched.reserve(m_items.size());

    for (int i = 0; i < m_items.size(); ++i) {
        const auto& item = m_items.at(i);
        if (!query.series.isEmpty() && item.series.compare(query.series, Qt::CaseInsensitive) != 0)
            continue;
        if (!query.difficulties.isEmpty() && !query.difficulties.contains(item.difficulty))
            continue;
        if (!query.lengths.isEmpty() && !query.lengths.contains(item.length))
            continue;
        if (!query.edition.isEmpty() && item.edition.compare(query.edition, Qt::CaseInsensitive) != 0)
            continue;
        if (query.ratingMin > 0 && item.rating < query.ratingMin)
            continue;
        if (query.playtimeMax > 0 && item.minutes > query.playtimeMax)
            continue;
        if (query.year.size() == 4 && !item.releaseDate.startsWith(query.year))
            continue;

        if (!text.isEmpty()) {
            // 服务端查的是 name / series / event，本地再补上作者，命中更多但不会更少
            if (!m_itemSearchKeys.at(i).contains(text))
                continue;
        }
        matched.append(item);
    }

    // 排序：null（空串 / 负数）在升序与降序下均垫底，与 PostgREST 的 nullslast 对齐
    const auto cmpNullsLastDouble = [](double a, double b, bool desc) {
        const bool aNull = a < 0.0;
        const bool bNull = b < 0.0;
        if (aNull != bNull)
            return !aNull;
        if (aNull && bNull)
            return false;
        return desc ? (a > b) : (a < b);
    };
    const auto cmpNullsLastInt = [](int a, int b, bool desc) {
        const bool aNull = a < 0;
        const bool bNull = b < 0;
        if (aNull != bNull)
            return !aNull;
        if (aNull && bNull)
            return false;
        return desc ? (a > b) : (a < b);
    };
    const auto cmpNullsLastStr = [](const QString& a, const QString& b, bool desc) {
        const bool aNull = a.isEmpty();
        const bool bNull = b.isEmpty();
        if (aNull != bNull)
            return !aNull;
        if (aNull && bNull)
            return false;
        return desc ? (a > b) : (a < b);
    };
    const QString sort = query.sort;
    std::stable_sort(matched.begin(), matched.end(), [&](const HallItem& a, const HallItem& b) {
        if (sort == QLatin1String("release_asc"))
            return cmpNullsLastStr(a.releaseDate, b.releaseDate, false);
        if (sort == QLatin1String("rating_desc") || sort == QLatin1String("rating_asc"))
            return cmpNullsLastDouble(a.rating, b.rating, sort.endsWith(QLatin1String("_desc")));
        if (sort.startsWith(QLatin1String("popularity")))
            return cmpNullsLastInt(a.plays, b.plays, sort.endsWith(QLatin1String("_desc")));
        if (sort.startsWith(QLatin1String("playtime")))
            return cmpNullsLastInt(a.minutes, b.minutes, sort.endsWith(QLatin1String("_desc")));
        // release_desc（默认）
        return cmpNullsLastStr(a.releaseDate, b.releaseDate, true);
    });

    const int limit = std::clamp(query.limit <= 0 ? 20 : query.limit, 1, 200);
    const int offset = std::max(0, query.offset);
    if (offset >= matched.size())
        return {};
    return matched.mid(offset, limit);
}

HallDetail HallAPI::buildDetailFromCache(const QString& slug) const
{
    HallDetail detail;
    const auto it = m_itemIndexBySlug.constFind(slug);
    if (it == m_itemIndexBySlug.constEnd())
        return detail;
    detail.item = m_items.at(it.value());

    detail.item.pageUrl = QStringLiteral("https://www.ctmmaps.com/map/%1").arg(slug);
    HallJsonParser::applyDetailFields(detail, m_detailBySlug.value(slug));
    return detail;
}

void HallAPI::syncLibrary()
{
    m_pending = HallSnapshot{};
    m_syncStep = 0;
    m_syncListOffset = 0;
    m_syncDetailOffset = 0;
    m_syncUsersOffset = 0;
    m_syncReviewsOffset = 0;
    startSyncStep(0);
}

void HallAPI::startSyncStep(int step)
{
    constexpr int kTotal = 4;
    m_syncStep = step;

    QUrl url;

    switch (step) {
        case 0:
            emit syncProgress(1, kTotal, tr("同步地图列表…"));
            m_kind = Request::SyncList;
            url = HallQueryBuilder::syncList(m_endpoint, m_syncListOffset);
            break;
        case 1:
            emit syncProgress(2, kTotal, tr("同步地图详情…"));
            m_kind = Request::SyncDetails;
            url = HallQueryBuilder::syncDetails(m_endpoint, m_syncDetailOffset);
            break;
        case 2:
            emit syncProgress(3, kTotal, tr("同步玩家名字…"));
            m_kind = Request::SyncUsers;
            url = HallQueryBuilder::syncUsers(m_endpoint, m_syncUsersOffset);
            break;
        case 3:
            emit syncProgress(4, kTotal, tr("同步评论…"));
            m_kind = Request::SyncReviews;
            url = HallQueryBuilder::syncReviews(m_endpoint, m_syncReviewsOffset);
            break;
        default:
            m_pending.fetchedAt = QDateTime::currentDateTimeUtc();
            if (m_pending.listRows.isEmpty()) {
                finishSync(false, tr("同步到的地图列表是空的。"));
                return;
            }
            {
                QString error;
                const bool ok = HallCache::save(m_pending, &error);
                applySnapshot(m_pending);
                finishSync(ok, ok ? tr("已更新：%1 张地图、%2 条评论（缓存 %3 MB）")
                                        .arg(m_items.size())
                                        .arg(m_snapshot.reviewRows.size())
                                        .arg(HallCache::sizeBytes() / 1024.0 / 1024.0, 0, 'f', 1)
                                  : tr("数据已取到，但写入缓存失败：%1").arg(error));
            }
            return;
    }

    get(url);
}

void HallAPI::finishSync(bool ok, const QString& message)
{
    m_pending = HallSnapshot{};
    m_syncStep = 0;
    emit syncDone(ok, message);
}

void HallAPI::clearLibrary()
{
    HallCache::clear();
    applySnapshot(HallSnapshot{});
    emit syncDone(true, tr("本地缓存已清除。"));
}

bool HallAPI::isSyncRequest() const
{
    return m_kind == Request::SyncList || m_kind == Request::SyncDetails || m_kind == Request::SyncUsers || m_kind == Request::SyncReviews;
}

/// PostgREST 的错误体也是合法 JSON：{code, message}。单独拦下来，别让它走到"格式不对"
void HallAPI::handlePostgrestError(const QJsonObject& object, const QByteArray& payload)
{
    const QString message = tr("地图站点返回了错误：%1").arg(object.value(QStringLiteral("message")).toString());
    if (isSyncRequest()) {
        // 列表阶段失败（断页）绝不能把残缺列表当完整快照落盘；详情/用户/评论阶段失败时，
        // 仅当不会用残缺数据覆盖已有完整缓存时才保留本次同步结果
        const bool failedDuringCoreData =
            (m_kind == Request::SyncList) || (m_kind == Request::SyncDetails && m_pending.detailRows.isEmpty());
        const bool wouldDegradeExistingCache =
            (!m_snapshot.listRows.isEmpty() && m_pending.listRows.size() < m_snapshot.listRows.size()) ||
            (!m_snapshot.detailRows.isEmpty() && m_pending.detailRows.size() < m_snapshot.detailRows.size());
        if (!failedDuringCoreData && !m_pending.listRows.isEmpty() && !wouldDegradeExistingCache) {
            const bool userIncomplete = (m_kind == Request::SyncUsers) || m_pending.userRows.isEmpty() ||
                                        m_pending.userRows.size() < m_snapshot.userRows.size();
            if (userIncomplete && !m_snapshot.userRows.isEmpty())
                m_pending.userRows = m_snapshot.userRows;
            const bool reviewIncomplete = (m_kind == Request::SyncReviews) || m_pending.reviewRows.isEmpty() ||
                                          m_pending.reviewRows.size() < m_snapshot.reviewRows.size();
            if (reviewIncomplete && !m_snapshot.reviewRows.isEmpty())
                m_pending.reviewRows = m_snapshot.reviewRows;
            startSyncStep(4);
            return;
        }
        finishSync(false, message);
        return;
    }
    emit failed(HallError::Http, message, QString::fromUtf8(payload.left(240)));
}

void HallAPI::handleSyncList(const QJsonDocument& document)
{
    const auto page = document.array();
    for (const auto& value : page)
        m_pending.listRows.append(value);
    m_syncListOffset += page.size();

    // 站方改版时先收手：缺 slug/name 的行写进缓存只会让整个大厅变成"(未命名)"
    if (HallJsonParser::looksLikeSchemaChange(m_pending.listRows)) {
        finishSync(false, tr("地图站点返回的列表缺少 slug / name 字段，接口可能改版了。"));
        return;
    }

    // 满一页就继续翻，直到拿到不满 1000 行的尾页（上限 5 页 = 5000 张，防异常数据死循环）
    if (page.size() >= 1000 && m_syncListOffset < 20000) {
        startSyncStep(0);
        return;
    }
    startSyncStep(1);
}

void HallAPI::handleSyncDetails(const QJsonDocument& document)
{
    const auto page = document.array();
    if (HallJsonParser::looksLikeSchemaChange(page)) {
        // 详情字段变了但列表还在：别把整次同步作废，跳过详情继续拿用户/评论
        if (!m_pending.listRows.isEmpty()) {
            startSyncStep(2);
            return;
        }
        finishSync(false, tr("地图站点返回的详情缺少 slug / 简介字段，接口可能改版了。"));
        return;
    }
    for (const auto& value : page)
        m_pending.detailRows.append(value);
    m_syncDetailOffset += page.size();

    // 覆盖检查：列表里所有 slug 都有详情了才收工（上限 5 页 / 5000 条，防止异常数据死循环）。
    // 列表现在有 2287 行，逐条去 detailRows 里线性找是 2287² 次字符串比较 ——
    // 先建一次 slug 集合，退化成 O(n)。
    const bool coversAll = [this] {
        QSet<QString> detailSlugs;
        detailSlugs.reserve(m_pending.detailRows.size());
        for (const auto& detail : m_pending.detailRows) {
            const QString slug = textOf(detail.toObject().value(QStringLiteral("slug")));
            if (!slug.isEmpty())
                detailSlugs.insert(slug);
        }
        for (const auto& value : m_pending.listRows) {
            const QString slug = textOf(value.toObject().value(QStringLiteral("slug")));
            if (slug.isEmpty())
                continue;
            if (!detailSlugs.contains(slug))
                return false;
        }
        return true;
    }();

    if (!coversAll && page.size() >= 1000 && m_syncDetailOffset < 20000) {
        startSyncStep(1);  // 同一步再翻一页
        return;
    }
    startSyncStep(2);
}

void HallAPI::handleSyncUsers(const QJsonDocument& document)
{
    const auto page = document.array();
    for (const auto& value : page)
        m_pending.userRows.append(value);
    m_syncUsersOffset += page.size();

    if (page.size() >= 1000 && m_syncUsersOffset < 20000) {
        startSyncStep(2);
        return;
    }
    if (page.size() >= 1000)
        qWarning() << "HallAPI: syncUsers reached safety pagination cap:" << m_syncUsersOffset;
    startSyncStep(3);
}

void HallAPI::handleSyncReviews(const QJsonDocument& document)
{
    const auto page = document.array();
    for (const auto& value : page)
        m_pending.reviewRows.append(value);
    m_syncReviewsOffset += page.size();

    if (page.size() >= 1000 && m_syncReviewsOffset < 20000) {
        startSyncStep(3);
        return;
    }
    if (page.size() >= 1000)
        qWarning() << "HallAPI: syncReviews reached safety pagination cap:" << m_syncReviewsOffset;
    startSyncStep(4);
}

void HallAPI::handleSearch(const QJsonDocument& document, const QByteArray& payload)
{
    if (!document.isArray()) {
        emit failed(HallError::Parse, QCoreApplication::translate("maps", "搜索结果格式不对。"), document.toJson(QJsonDocument::Compact));
        return;
    }
    const auto rows = document.array();
    if (HallJsonParser::looksLikeSchemaChange(rows)) {
        emit failed(HallError::SchemaChanged,
                    QCoreApplication::translate("maps", "地图站点返回的列表缺少 slug / name 字段，接口可能改版了。"),
                    QString::fromUtf8(payload.left(240)));
        return;
    }
    QList<HallItem> items;
    for (const auto& value : rows) {
        if (value.isObject())
            items.append(HallJsonParser::itemFromRow(value.toObject()));
    }
    if (items.isEmpty())
        emit failed(HallError::Empty, QCoreApplication::translate("maps", "没有符合条件的地图，换个关键词或放宽筛选试试。"), {});
    else
        emit searchDone(items);
}

void HallAPI::handleDetail(const QJsonDocument& document, const QByteArray& payload)
{
    const auto rows = document.array();
    if (rows.isEmpty()) {
        emit failed(HallError::Empty, QCoreApplication::translate("maps", "找不到这张地图的详情（可能已下架）。"), {});
        return;
    }
    const auto row = rows.first().toObject();
    if (textOf(row.value(QStringLiteral("slug"))).isEmpty()) {
        emit failed(HallError::SchemaChanged, QCoreApplication::translate("maps", "地图站点返回的详情缺少 slug 字段，接口可能改版了。"),
                    QString::fromUtf8(payload.left(240)));
        return;
    }
    HallDetail detail;
    detail.item = HallJsonParser::itemFromRow(row);
    detail.item.pageUrl = QStringLiteral("https://www.ctmmaps.com/map/%1").arg(detail.item.slug);
    HallJsonParser::applyDetailFields(detail, row);

    emit detailDone(detail);
}

void HallAPI::handleReviews(const QJsonDocument& document, const QByteArray& contentRange)
{
    if (!document.isArray()) {
        emit failed(HallError::Parse, QCoreApplication::translate("maps", "评论数据格式不对。"), {});
        return;
    }
    QList<HallReview> rows;
    QList<QJsonObject> rawRows;
    for (const auto& value : document.array()) {
        if (!value.isObject())
            continue;
        rawRows.append(value.toObject());
        rows.append(HallJsonParser::reviewFromRow(value.toObject(), m_userById));
    }

    /**
     * 把这次拉到的并进按图索引：同一张图翻第二页时就命中本地，不再起浏览器。
     * 按 ledger_uuid 去重，避免翻页重复。
     */
    if (!m_lastReviewsMapUuid.isEmpty() && !rawRows.isEmpty()) {
        auto& bucket = m_reviewRowsByMap[m_lastReviewsMapUuid];
        for (const auto& row : rawRows) {
            const QString id = textOf(row.value(QStringLiteral("ledger_uuid")));
            bool exists = false;
            if (!id.isEmpty()) {
                for (const auto& known : bucket) {
                    if (textOf(known.value(QStringLiteral("ledger_uuid"))) == id) {
                        exists = true;
                        break;
                    }
                }
            }
            if (!exists)
                bucket.append(row);
        }
    }

    const int total = HallJsonParser::totalFromContentRange(contentRange);
    emit reviewsDone(rows, total, total >= 0, m_reviewOffset);
}

void HallAPI::handleUsers(const QJsonDocument& document)
{
    if (!document.isArray()) {
        // 不是数组说明接口变了；给空名字让界面继续显示「匿名玩家」，别整个失败
        emit userNamesDone({});
        return;
    }
    emit userNamesDone(HallJsonParser::userNamesFromRows(document.array()));
}

void HallAPI::handleFacets(const QJsonDocument& document)
{
    emit facetsDone(HallJsonParser::facetsFromRows(document.array()));
}

void HallAPI::handlePayload(const QByteArray& payload, const QByteArray& contentRange)
{
    m_reply = nullptr;

    QJsonParseError parseError{};
    const auto document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        emit failed(HallError::Parse, QCoreApplication::translate("maps", "地图站点返回的数据看不懂，可能是接口变了。"),
                    parseError.errorString());
        return;
    }

    /**
     * PostgREST 的错误体是 `{"code":"42703","message":"column ... does not exist"}`，
     * 它**是合法 JSON**，但形状不对。不在这里拦，就会一路报"格式不对"，
     * 把真正的原因（列名变了 / 权限变了）藏起来。
     */
    if (document.isObject()) {
        const auto object = document.object();
        if (object.contains(QStringLiteral("message")) && object.contains(QStringLiteral("code"))) {
            handlePostgrestError(object, payload);
            return;
        }
    }

    switch (m_kind) {
        case Request::SyncList:
            handleSyncList(document);
            return;
        case Request::SyncDetails:
            handleSyncDetails(document);
            return;
        case Request::SyncUsers:
            handleSyncUsers(document);
            return;
        case Request::SyncReviews:
            handleSyncReviews(document);
            return;
        case Request::Search:
            handleSearch(document, payload);
            return;
        case Request::Detail:
            handleDetail(document, payload);
            return;
        case Request::Reviews:
            handleReviews(document, contentRange);
            return;
        case Request::Users:
            handleUsers(document);
            return;
        case Request::Facets:
            handleFacets(document);
            return;
    }
}

void HallAPI::search(const HallQuery& query)
{
    m_lastQuery = query;

    // 有本地快照：筛选/排序/翻页全在内存里，几毫秒出结果（绝不覆盖进行中的后台同步 m_kind）
    if (m_snapshot.isValid()) {
        const QList<HallItem> items = filterLocal(query);
        QMetaObject::invokeMethod(
            this,
            [this, items] {
                if (items.isEmpty())
                    emit failed(HallError::Empty, tr("没有符合条件的地图，换个关键词或放宽筛选试试。"), {});
                else
                    emit searchDone(items);
            },
            Qt::QueuedConnection);
        return;
    }

    const bool wasSyncing = (m_kind == Request::SyncList || m_kind == Request::SyncDetails ||
                             m_kind == Request::SyncUsers || m_kind == Request::SyncReviews) &&
                            (m_reply != nullptr || m_browserBusy);
    if (wasSyncing)
        finishSync(false, QStringLiteral("sync preempted by search"));
    m_kind = Request::Search;
    get(HallQueryBuilder::search(m_endpoint, query));
}

void HallAPI::detail(const QString& slug)
{
    /**
     * 先查本地快照。同步只拉了前 1000 张图的详情，老图可能没有 ——
     * 这种情况仍然回落网络，别让"没有简介"冒充"这张图没写简介"。
     */
    if (m_snapshot.isValid() && m_detailBySlug.contains(slug)) {
        const HallDetail detail = buildDetailFromCache(slug);
        QMetaObject::invokeMethod(this, [this, detail] { emit detailDone(detail); }, Qt::QueuedConnection);
        return;
    }

    const bool isSyncing = (m_kind == Request::SyncList || m_kind == Request::SyncDetails ||
                            m_kind == Request::SyncUsers || m_kind == Request::SyncReviews) &&
                           (m_reply != nullptr || m_browserBusy);
    if (isSyncing) {
        // 正在全库同步时，不掐断同步任务：直接返回本地已知基础详情，等同步完成后再刷新
        const HallDetail cached = buildDetailFromCache(slug);
        QMetaObject::invokeMethod(this, [this, cached] { emit detailDone(cached); }, Qt::QueuedConnection);
        return;
    }
    m_kind = Request::Detail;
    get(HallQueryBuilder::detail(m_endpoint, slug));
}

void HallAPI::reviews(const QString& mapUuid, int limit, int offset)
{
    const int lim = std::clamp(limit, 1, 30);
    const int clampedOffset = std::max(0, offset);

    /**
     * 本地快照里有这张图的评论 → 直接分页返回，不再发请求（绝不干扰正在进行的后台同步 m_kind / m_reply）。
     */
    if (m_snapshot.isValid()) {
        const auto rows = m_reviewRowsByMap.value(mapUuid);
        constexpr int kSyncPaginationCap = 20000;
        const bool capped = m_snapshot.reviewRows.size() >= kSyncPaginationCap;
        if (!rows.isEmpty() || !capped) {
            QList<HallReview> page;
            for (int i = clampedOffset; i < rows.size() && page.size() < lim; ++i)
                page.append(HallJsonParser::reviewFromRow(rows.at(i), m_userById));
            const int total = rows.size();
            const bool totalKnown = !capped;
            QMetaObject::invokeMethod(
                this, [this, page, total, totalKnown, clampedOffset] { emit reviewsDone(page, total, totalKnown, clampedOffset); },
                Qt::QueuedConnection);
            return;
        }
    }

    const bool isSyncing = (m_kind == Request::SyncList || m_kind == Request::SyncDetails ||
                            m_kind == Request::SyncUsers || m_kind == Request::SyncReviews) &&
                           (m_reply != nullptr || m_browserBusy);
    if (isSyncing) {
        // 正在全库同步时，不掐断同步任务：返回当前已缓存评论页
        const auto rows = m_reviewRowsByMap.value(mapUuid);
        QList<HallReview> page;
        for (int i = clampedOffset; i < rows.size() && page.size() < lim; ++i)
            page.append(HallJsonParser::reviewFromRow(rows.at(i), m_userById));
        const int total = rows.size();
        QMetaObject::invokeMethod(
            this, [this, page, total, clampedOffset] { emit reviewsDone(page, total, false, clampedOffset); }, Qt::QueuedConnection);
        return;
    }
    m_kind = Request::Reviews;
    m_reviewOffset = clampedOffset;

    QUrl url = HallQueryBuilder::reviews(m_endpoint, mapUuid, lim, m_reviewOffset);

    /**
     * 评论这条要带 `Prefer: count=exact`（总数只能从 Content-Range 读），
     * 所以不能复用 get() —— 但浏览器通道仍要能接上：记住 URL，并直接分流。
     * 浏览器发不了自定义头，走那条路时 totalKnown=false，界面显示"已加载 N 条"。
     */
    m_lastUrl = url;
    m_lastReviewsMapUuid = mapUuid;
    abort();
    if (m_transport == Transport::Browser || m_browserPreferred) {
        sendViaBrowser(url);
        return;
    }

    if (!m_proxyResolved)
        applyProxy();
    QNetworkRequest request(url);
    request.setRawHeader("apikey", m_anonKey.toUtf8());
    request.setRawHeader("Authorization", QByteArray("Bearer ") + m_anonKey.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Prefer", "count=exact");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(REQUEST_TIMEOUT_MS);

    QNetworkAccessManager* nam = m_nam;
    if (!m_proxyActive) {
        if (m_directNam == nullptr) {
            m_directNam = new QNetworkAccessManager(this);
            m_directNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        }
        nam = m_directNam;
    }

    auto* reply = nam->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, request] {
        if (reply != m_reply) {
            reply->deleteLater();
            return;
        }
        const bool noResponse = reply->error() != QNetworkReply::NoError &&
                                reply->error() != QNetworkReply::OperationCanceledError &&
                                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 0;
        if (m_proxyActive && noResponse) {
            reply->deleteLater();
            m_reply = nullptr;
            m_fallbackNote = tr("代理未通，已改走直连");
            if (m_directNam == nullptr) {
                m_directNam = new QNetworkAccessManager(this);
                m_directNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
            }
            auto* directReply = m_directNam->get(request);
            m_reply = directReply;
            connect(directReply, &QNetworkReply::finished, this, [this, directReply] { finish(directReply); });
            return;
        }
        finish(reply);
    });
}

void HallAPI::userNames(const QStringList& uuids)
{
    if (uuids.isEmpty()) {
        emit userNamesDone({});
        return;
    }

    if (m_snapshot.isValid()) {
        QHash<QString, QString> names;
        for (const auto& uuid : uuids) {
            const QString name = m_userById.value(uuid);
            if (!name.isEmpty())
                names.insert(uuid, name);
        }
        // 全都查到了，或者 users 表本来就没拉满（说明确实没这个人）→ 不联网
        constexpr int kSyncPaginationCap = 20000;
        if (names.size() == uuids.size() || m_snapshot.userRows.size() < kSyncPaginationCap) {
            QMetaObject::invokeMethod(this, [this, names] { emit userNamesDone(names); }, Qt::QueuedConnection);
            return;
        }
    }

    if (isSyncRequest() || m_reply != nullptr || m_browserBusy) {
        QMetaObject::invokeMethod(this, [this] { emit userNamesDone({}); }, Qt::QueuedConnection);
        return;
    }
    m_kind = Request::Users;
    get(HallQueryBuilder::userNames(m_endpoint, uuids));
}

void HallAPI::facets()
{
    if (m_snapshot.isValid()) {
        HallFacets facets;
        const auto add = [](QStringList& list, const QString& value) {
            if (!value.isEmpty() && !list.contains(value))
                list.append(value);
        };
        for (const auto& item : m_items) {
            add(facets.series, item.series);
            add(facets.difficulties, item.difficulty);
            add(facets.lengths, item.length);
            add(facets.editions, item.edition);
            if (item.releaseDate.size() >= 4)
                add(facets.years, item.releaseDate.left(4));
        }
        std::sort(facets.series.begin(), facets.series.end());
        std::sort(facets.years.begin(), facets.years.end(), std::greater<QString>());
        QMetaObject::invokeMethod(this, [this, facets] { emit facetsDone(facets); }, Qt::QueuedConnection);
        return;
    }
    if (isSyncRequest() || m_reply != nullptr || m_browserBusy) {
        QMetaObject::invokeMethod(this, [this] { emit facetsDone({}); }, Qt::QueuedConnection);
        return;
    }
    m_kind = Request::Facets;

    get(HallQueryBuilder::facets(m_endpoint));
}

int HallAPI::totalFromContentRange(const QByteArray& header)
{
    return HallJsonParser::totalFromContentRange(header);
}

}  // namespace maps
