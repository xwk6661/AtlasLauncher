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
#include "MapHallPage.h"

#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGridLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QAction>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QToolButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QUrl>
#include <QPainter>
#include <QLinearGradient>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "Application.h"
#include "HallAPI.h"
#include "HallFailurePanel.h"
#include "MapCoverLoader.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "MapArchiveScanner.h"
#include "HallItemDelegate.h"
#include "MapImportDialog.h"
#include "MapHallLink.h"
#include "MapRepository.h"
#include "MapImportTask.h"
#include "MapMeta.h"
#include "MapPageIcons.h"
#include "MapNotes.h"
#include "minecraft/MinecraftInstance.h"
#include "MapTheme.h"
#include "MapStyle.h"
#include "MapDetailView.h"
#include "MapInfoCard.h"
#include "MapReviewCard.h"
#include "MapTextUtils.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/NewInstanceDialog.h"

namespace maps {
namespace {

constexpr int ROW_COVER_W = 132;  // AIO .hall-row-cover
constexpr int ROW_COVER_H = 74;
constexpr int DETAIL_COVER_W = 96;  // 头部缩略图，不再是 260×150 的大图
constexpr int DETAIL_COVER_H = 54;
/// 评论一页几条：够填满一屏，又不至于一次拉一堆
constexpr int REVIEWS_PER_PAGE = 6;

/**
 * 占位封面：封面图挂在被阻断的主机上（`*.supabase.co`）或者开了防盗链
 * （`ctmrepository.com` 连浏览器以外的客户端一律 403），Qt 取不到字节。
 * 与其留一块空白，不如按标题画一个稳定的色块 + 首字母 —— 至少列表不"爛"。
 */
QPixmap makePlaceholderCover(const QString& title, int width, int height)
{
    return MapCoverLoader::placeholderCover(title, width, height);
}


/**
 * 时长：≥1 小时就换成小时（实现挪到 MapTextUtils，评论卡片也要用同一套）。
 *
 * 站上很多图是「365.2 分钟」这种数字 —— 玩家得自己除 60。60 分钟以下仍用分钟，
 * 因为「1.3 小时」反而不如「78 分钟」直观。
 */
QString formatLength(int minutes)
{
    return text::formatPlaytime(minutes);
}

/**
 * 难度 / 长度在站上是英文枚举（`medium` / `very hard` / `very long`），
 * 直接塞进下拉框不友好；显示用中文，`userData` 仍保留原值给筛选用。
 */
QString difficultyLabel(const QString& value)
{
    if (value == QLatin1String("very easy"))
        return QObject::tr("非常简单");
    if (value == QLatin1String("easy"))
        return QObject::tr("简单");
    if (value == QLatin1String("medium"))
        return QObject::tr("中等");
    if (value == QLatin1String("hard"))
        return QObject::tr("困难");
    if (value == QLatin1String("very hard"))
        return QObject::tr("极难");
    return value;
}

QString lengthLabel(const QString& value)
{
    if (value == QLatin1String("short"))
        return QObject::tr("短");
    if (value == QLatin1String("medium"))
        return QObject::tr("中");
    if (value == QLatin1String("long"))
        return QObject::tr("长");
    if (value == QLatin1String("very long"))
        return QObject::tr("超长");
    return value;
}

/// 长度按「短 → 中 → 长 → 超长」排，别按字母序（字母序是 long/short/very long，读着别扭）
int lengthRank(const QString& value)
{
    static const QStringList order = { QStringLiteral("short"), QStringLiteral("medium"), QStringLiteral("long"),
                                       QStringLiteral("very long") };
    const int index = order.indexOf(value);
    return index < 0 ? order.size() : index;
}


QPixmap cropTo(const QPixmap& source, int width, int height)
{
    if (source.isNull())
        return {};
    const QPixmap scaled = source.scaled(width, height, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    return scaled.copy(0, 0, width, height);
}

}  // namespace

MapHallPage::MapHallPage(NewInstanceDialog* dialog, QWidget* parent) : QWidget(parent), m_dialog(dialog)
{
    buildUi();

    m_api = new HallAPI(this);
    // endpoint / anon key 由 HallProvider 在构造时解析（随包 JSON → 覆盖文件 → 设置项）

    connect(m_api, &HallAPI::searchDone, this, &MapHallPage::onSearchDone);
    connect(m_api, &HallAPI::detailDone, this, &MapHallPage::onDetail);
    connect(m_api, &HallAPI::failed, this, &MapHallPage::onFailed);
    connect(m_api, &HallAPI::facetsDone, this, &MapHallPage::onFacets);
    connect(m_api, &HallAPI::reviewsDone, this, &MapHallPage::onReviews);
    connect(m_api, &HallAPI::userNamesDone, this, &MapHallPage::onUserNames);
    connect(m_api, &HallAPI::syncProgress, this, [this](int step, int total, const QString& text) {
        m_status->setText(tr("%1（%2/%3）").arg(text).arg(step).arg(total));
    });
    connect(m_api, &HallAPI::syncDone, this, [this](bool ok, const QString& message) {
        m_syncing = false;
        m_syncButton->setEnabled(true);
        m_status->setText(message);
        updateLibraryHint();
        if (ok) {
            hideOfflineBanner();
            startSearch();
            m_api->facets();
        }
    });
    connect(m_syncButton, &QPushButton::clicked, this, &MapHallPage::syncLibrary);
    connect(m_api, &HallAPI::probeDone, this, [this](bool ok, int elapsedMs, const QString& detail) {
        if (m_failPanel != nullptr)
            m_failPanel->setProbeResult(ok, elapsedMs, detail);
    });

    /**
     * 封面统一走 MapCoverLoader：直连拿不到就自动换浏览器通道（SNI 阻断只有
     * Chromium 的 ECH 能过），成功一次之后同类主机都直接走浏览器 + 磁盘缓存。
     */
    auto* covers = MapCoverLoader::instance();
    covers->setNetwork(m_api->network(), [api = QPointer<HallAPI>(m_api)] { if (api) api->ensureProxyApplied(); });
    covers->setTransportMode(APPLICATION->settings()->get("MapHallTransport").toString());
    connect(covers, &MapCoverLoader::coverReady, this, [this](const QString& url, const QImage& image) {
        if (!m_coverPending.contains(url))
            return;
        m_coverPending.remove(url);
        applyCover(url, QPixmap::fromImage(image));
    });
    connect(covers, &MapCoverLoader::coverFailed, this, [this](const QString& url, const QString&) {
        m_coverPending.remove(url);
        // 记下来别再重试：被阻断的主机每次都要等超时
        m_coverFailed.insert(url);
    });
}

QIcon MapHallPage::icon() const
{
    // 与「本地库」区分开：站点/在线地图用地球 + 定位点（见 MapPageIcons）
    return pageIcons::ctmmaps();
}

void MapHallPage::openedImpl()
{
    // 页面第一次被选中才发请求：没人点这个页签就不该占带宽
    /**
     * 打开这一页**只读本地**。
     *
     * 拉取交给启动时的后台任务（`MainWindow::maybeUpdateHallLibrary`）或用户点
     * 「更新数据」，这里再不现拉 —— 以前在这里同步，用户要干等二三十秒。
     * 每次打开都从磁盘重读一次，后台刚更新完也能立刻看到。
     */
    m_api->reloadLibrary();
    hideOfflineBanner();
    updateLibraryHint();
    // 本地地图库（压缩包那一侧）：每张图"我有没有"由它回答
    reloadLocalLibrary();
    m_instanceLinkIndexValid = false;
    m_mineDirty = true;

    // 「地图设置 → 大厅通道」改过之后，封面也跟着换通道（否则要重启才生效）
    MapCoverLoader::instance()->setTransportMode(APPLICATION->settings()->get("MapHallTransport").toString());

    /**
     * 本地库**不完整**也要自动补：旧版同步的详情按 maps 表默认顺序取前 1000，
     * 和列表的 slug 集合对不上，缺详情的图点开就只能干等网络（用户实测"一直加载不出来"）。
     * 检测在 HallCache::detailsCoverList —— 有缓存但覆盖不全 → 直接重新同步。
     */
    if (m_api->hasLibrary() && m_api->libraryIncomplete()) {
        m_status->setText(tr("正在补全缺失的地图详情…"));
        syncLibrary();
    } else if (m_api->hasLibrary()) {
        startSearch();
        m_api->facets();
        const QDateTime at = m_api->libraryFetchedAt().toLocalTime();
        m_status->setText(tr("大厅数据：%1 张地图 · 更新于 %2")
                              .arg(m_api->libraryItemCount())
                              .arg(at.isValid() ? at.toString(QStringLiteral("MM-dd HH:mm")) : tr("未知")));
    } else {
        if (m_leftStack != nullptr)
            setFailMode(false);
        m_status->setText(tr("还没有大厅数据，点「下载地图库」"));
    }
    m_started = true;

    // 从别的来源页切过来时，对话框里可能还留着那边的任务；
    // 这里没准备好导入任务就先禁用「确定」，避免拿别人的任务建实例。
    if (m_hint->text().isEmpty())
        m_dialog->setSuggestedPack(m_dialog->instName(), nullptr);
}

HallQuery MapHallPage::currentQuery() const
{
    HallQuery query;
    query.text = m_search->text().trimmed();
    query.sort = m_sort->currentData().toString();
    query.series = m_series->currentData().toString();
    const QString difficulty = m_difficulty->currentData().toString();
    if (!difficulty.isEmpty())
        query.difficulties = { difficulty };
    const QString length = m_length->currentData().toString();
    if (!length.isEmpty())
        query.lengths = { length };
    query.year = m_year->currentData().toString();
    query.limit = 20;
    return query;
}

void MapHallPage::syncLibrary()
{
    if (m_syncing)
        return;

    m_syncing = true;
    m_syncButton->setEnabled(false);
    // 同步时把失败面板收起来：那上面显示的是上一次的失败，会跟进度混在一起
    if (m_leftStack != nullptr)
        setFailMode(false);
    m_status->setText(tr("正在下载地图库…"));
    m_api->syncLibrary();
}

void MapHallPage::updateLibraryHint()
{
    if (m_api->hasLibrary()) {
        const QDateTime at = m_api->libraryFetchedAt().toLocalTime();
        m_syncButton->setText(tr("更新数据"));
        m_syncButton->setToolTip(tr("大厅数据：%1 张地图 · 更新于 %2 · 缓存 %3 MB\n"
                                    "搜索、详情、评论都在本地算；有新图时点一次即可。")
                                     .arg(m_api->libraryItemCount())
                                     .arg(at.isValid() ? at.toString(QStringLiteral("MM-dd HH:mm")) : tr("未知"))
                                     .arg(m_api->libraryBytes() / 1024.0 / 1024.0, 0, 'f', 1));
        return;
    }
    m_syncButton->setText(tr("下载地图库"));
    m_syncButton->setToolTip(tr("把整库同步到本地，之后离线可搜"));
}

void MapHallPage::startSearch()
{
    HallQuery query = currentQuery();
    query.offset = 0;
    m_loadingMore = false;
    m_loadMore->setVisible(false);
    // 浏览器通道一条请求要几秒：先说明白，别让人以为卡住了
    m_status->setText(m_api->hasLibrary() ? tr("正在搜索（本地数据）…")
                                          : tr("正在查询…"));
    m_api->search(query);
}

void MapHallPage::loadMore()
{
    if (m_items.isEmpty())
        return;
    HallQuery query = currentQuery();
    query.offset = static_cast<int>(m_items.size());
    m_loadingMore = true;
    m_status->setText(tr("正在加载更多…"));
    m_api->search(query);
}

void MapHallPage::onSearchDone(const QList<HallItem>& items)
{
    const bool append = m_loadingMore;
    m_loadingMore = false;

    m_list->setUpdatesEnabled(false);
    {
        const QSignalBlocker listBlocker(m_list);
        if (!append) {
            m_items.clear();
            m_list->clear();
        }

        // 分页之间服务端排序不保证稳定，同一张图可能回来两次
        QSet<QString> seen;
        seen.reserve(m_items.size() + items.size());
        for (const auto& existing : m_items)
            seen.insert(existing.slug);

        for (const auto& item : items) {
            if (seen.contains(item.slug))
                continue;
            seen.insert(item.slug);
            m_items.append(item);

            // 行本身不建控件：尺寸交给 delegate（见 HallItemDelegate），2287 行也只有可见的十几行在画
            auto* row = new QListWidgetItem(m_list);
            row->setSizeHint(QSize(0, HallItemDelegate::rowHeight()));
        }
    }
    m_list->setUpdatesEnabled(true);
    // 新行与封面都在 m_items / m_covers 里，delegate 直接读；先重画当前可见区，
    // 封面改为按视口懒加载，避免搜索结果一次同步解码几十张本地缩略图阻塞主线程。
    m_list->viewport()->update();
    QTimer::singleShot(0, this, &MapHallPage::requestVisibleCovers);

    // facets 要在 search 之后取：HallAPI 只有一个在途请求，同时发会互相 abort
    if (!m_facetsRequested) {
        m_facetsRequested = true;
        m_api->facets();
    }

    m_loadMore->setVisible(items.size() >= 20);
    if (m_leftStack != nullptr)
        setFailMode(false);

    // 本地命中时写「本地库」，别再拿"浏览器通道/直连"误导人（那次搜索根本没出网）
    const QString via = m_api->hasLibrary() ? tr("本地数据") : m_api->transportNote();
    m_status->setText((m_items.isEmpty() ? tr("没有匹配的地图")
                                         : tr("已显示 %1 张。点一行看详情。").arg(m_items.size()))
                      + QStringLiteral("  ·  ") + via);

    if (!append && !m_items.isEmpty() && m_list->currentRow() < 0)
        m_list->setCurrentRow(0);
}

void MapHallPage::onFacets(const HallFacets& facets)
{
    const auto refill = [](QComboBox* combo, const QString& placeholder, const QStringList& values,
                           QString (*label)(const QString&) = nullptr) {
        const QString current = combo->currentData().toString();
        combo->clear();
        combo->addItem(placeholder, QString());
        for (const auto& value : values)
            combo->addItem(label != nullptr ? label(value) : value, value);
        const int index = combo->findData(current);
        if (index >= 0)
            combo->setCurrentIndex(index);
    };

    QStringList lengths = facets.lengths;
    std::sort(lengths.begin(), lengths.end(), [](const QString& a, const QString& b) {
        return lengthRank(a) < lengthRank(b);
    });

    QSignalBlocker s1(m_series), s2(m_difficulty), s3(m_length), s4(m_year);
    refill(m_series, tr("系列：不限"), facets.series);
    refill(m_difficulty, tr("难度：不限"), facets.difficulties, &difficultyLabel);
    refill(m_length, tr("长度：不限"), lengths, &lengthLabel);
    refill(m_year, tr("年份：不限"), facets.years);
}

void MapHallPage::onFailed(HallError kind, const QString& humanReason, const QString& techDetail)
{
    // 「没有匹配的地图」不是故障：列表留空 + 一句提示就够了，
    // 弹失败面板反而让人以为网络坏了（AIO 里这两种状态也是分开的）
    if (kind == HallError::Empty) {
        if (m_syncing) {
            m_syncing = false;
            m_syncButton->setEnabled(true);
        }
        m_items.clear();
        m_list->clear();
        m_loadMore->setVisible(false);
        if (m_leftStack != nullptr)
            setFailMode(false);
        m_status->setText(humanReason);
        return;
    }

    /**
     * 评论 / 用户名这类**附加信息**失败，只影响那一个页签，不能把整页顶掉。
     *
     * 离线时这是最常见的一条：列表与详情都在本地缓存里，只有评论要去问一次；
     * 以前任何失败都走失败页，于是"看图看到一半突然整页变成连接被掐断"（2026-11-22 反馈）。
     */
    if (m_api->lastRequestIsAuxiliary()) {
        clearReviews();
        if (m_reviewLayout != nullptr && m_reviewBox != nullptr) {
            auto* note = new QLabel(tr("评论没取到：%1")
                                        .arg(humanReason),
                                    m_reviewBox);
            note->setWordWrap(true);
            note->setEnabled(false);
            m_reviewLayout->insertWidget(0, note);
        }
        m_status->setText(tr("评论没取到（%1）").arg(humanReason));
        // 列表与详情都还在本地：顶部同时亮一条离线只读提示，别让用户以为大厅坏了
        if (m_api->hasLibrary())
            showOfflineBanner(tr("评论没取到（%1）").arg(humanReason));
        return;
    }

    /**
     * **「更新数据」失败不能把已有的大厅弄没**（2026-11-02 用户反馈）。
     *
     * 本地库是全量快照：搜索、详情、评论、封面都从磁盘读，一个请求都不发。
     * 更新只是"看看站上有没有新图"，失败了最坏也就是数据旧一点，绝不该
     * 用一张失败面板把列表顶掉 —— 那会让人以为整个大厅挂了。
     */
    if (m_syncing && m_api->hasLibrary()) {
        m_syncing = false;
        m_syncButton->setEnabled(true);
        if (m_leftStack != nullptr)
            setFailMode(false);
        updateLibraryHint();

        const QDateTime at = m_api->libraryFetchedAt().toLocalTime();
        // 列表还在、功能都可用：一句话说清"没更新成功，但不影响用"
        m_status->setText(tr("更新失败：%1 · 仍用 %2 的数据（%3 张）")
                              .arg(humanReason,
                                   at.isValid() ? at.toString(QStringLiteral("MM-dd HH:mm")) : tr("上次同步"),
                                   QString::number(m_api->libraryItemCount())));
        showOfflineBanner(humanReason);
        return;
    }

    if (m_syncing) {
        m_syncing = false;
        m_syncButton->setEnabled(true);
    }

    /**
     * 还有本地缓存就**不**用失败面板顶掉列表（整改 T6）：搜索/详情/评论都在内存里，
     * 一次在线刷新失败只是数据旧一点。顶部的离线只读横幅已经说清楚状态与下一步。
     */
    if (m_api->hasLibrary()) {
        showOfflineBanner(humanReason);
        m_status->setText(tr("刷新失败：%1 · 仍用本地缓存").arg(humanReason));
        return;
    }

    /**
     * 状态栏只说"失败 + 通道"这一句：原因、为什么、三条建议都在失败面板里，
     * 以前这里把同样的话又抄了一遍（还是带技术细节的长段落），一眼看上去全是字。
     */
    m_status->setText(tr("失败：%1 · 通道：%2").arg(humanReason, m_api->transportNote()));
    m_loadMore->setVisible(false);
    showFailure(kind, humanReason, techDetail);
}

void MapHallPage::setFailMode(bool on)
{
    if (m_leftStack != nullptr)
        m_leftStack->setCurrentWidget(on ? m_failBox : m_list);
    // 失败时右栏只剩「基本信息 / 简介」两张空卡片，纯噪声
    if (m_detailPanel != nullptr)
        m_detailPanel->setVisible(!on);
}

void MapHallPage::showOfflineBanner(const QString& reason)
{
    if (m_offlineBanner == nullptr || !m_api->hasLibrary())
        return;
    const QDateTime at = m_api->libraryFetchedAt().toLocalTime();
    m_offlineText->setText(tr("离线只读：%1 · 数据更新于 %2（%3 张），可继续浏览与关联；缓存不会被清掉。")
                               .arg(reason,
                                    at.isValid() ? at.toString(QStringLiteral("MM-dd HH:mm")) : tr("上次同步"),
                                    QString::number(m_api->libraryItemCount())));
    m_offlineBanner->setVisible(true);
}

void MapHallPage::hideOfflineBanner()
{
    if (m_offlineBanner != nullptr)
        m_offlineBanner->setVisible(false);
}

void MapHallPage::showFailure(HallError kind, const QString& reason, const QString& detail)
{
    if (m_failPanel != nullptr)
        m_failPanel->showFailure(kind, reason, detail, m_api->endpoint(), m_api->providerSource(), m_api->transportNote());
    setFailMode(true);
}

void MapHallPage::runProbe()
{
    if (m_failPanel != nullptr)
        m_failPanel->setProbeRunning();
    HallAPI::invalidateProxyCache();
    m_api->probe();
}

void MapHallPage::requestVisibleCovers()
{
    if (m_list == nullptr || m_items.isEmpty())
        return;

    const QRect vp = m_list->viewport()->rect();
    if (vp.isEmpty())
        return;

    const QModelIndex topIndex = m_list->indexAt(QPoint(4, 4));
    const QModelIndex bottomIndex = m_list->indexAt(QPoint(4, qMax(4, vp.height() - 4)));
    const int firstVisible = topIndex.isValid() ? topIndex.row() : 0;
    const int lastVisible = bottomIndex.isValid()
                                ? bottomIndex.row()
                                : qMin(static_cast<int>(m_items.size()) - 1,
                                       firstVisible + (vp.height() / qMax(1, HallItemDelegate::rowHeight())) + 2);
    const int from = qMax(0, firstVisible - 3);
    const int to = qMin(static_cast<int>(m_items.size()) - 1, lastVisible + 5);

    m_batchingCoverUpdates = true;
    for (int i = from; i <= to; ++i) {
        const QString& url = m_items.at(i).coverUrl;
        if (!url.isEmpty() && !m_covers.contains(url))
            requestCover(url);
    }
    m_batchingCoverUpdates = false;
    m_list->viewport()->update();
}

void MapHallPage::requestCover(const QString& url)
{
    if (url.isEmpty() || m_covers.contains(url) || m_coverPending.contains(url))
        return;

    if (m_coverFailed.contains(url))
        return;

    auto* covers = MapCoverLoader::instance();
    // 磁盘/内存里已经有就直接用，不必等信号（翻页回来时最常见）
    if (const auto image = covers->cached(url); !image.isNull()) {
        applyCover(url, QPixmap::fromImage(image));
        return;
    }

    m_coverPending.insert(url);
    covers->request(url);
}

void MapHallPage::applyCover(const QString& url, const QPixmap& pixmap)
{
    if (pixmap.isNull())
        return;

    // 只留缩略图并限制上限（最多 200 张），防止长列表滚动时内存无限增长
    constexpr int kMaxCoverCache = 200;
    if (!m_covers.contains(url))
        m_coverOrder.append(url);
    m_covers.insert(url, cropTo(pixmap, 288, ROW_COVER_H * 2));
    while (m_coverOrder.size() > kMaxCoverCache) {
        const QString evicted = m_coverOrder.takeFirst();
        if (evicted != url)
            m_covers.remove(evicted);
    }

    // 行是画出来的，封面在 m_covers 里；批处理视口封面时由外层统一重画一次
    if (!m_batchingCoverUpdates)
        m_list->viewport()->update();

    const int current = m_list->currentRow();
    if (current >= 0 && current < m_items.size() && m_items.at(current).coverUrl == url) {
        m_detailCoverUrl = url;
        m_detailCoverPixmap = cropTo(pixmap, DETAIL_COVER_W, DETAIL_COVER_H);
        m_cover->setPixmap(m_detailCoverPixmap);
    }
}

QString MapHallPage::currentDownloadUrl() const
{
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size())
        return {};
    const auto& item = m_items.at(row);
    const auto detail = m_details.constFind(item.slug);
    if (detail != m_details.constEnd() && !detail->downloadLinks.isEmpty())
        return detail->downloadLinks.first();
    return item.pageUrl;
}

void MapHallPage::reloadLocalLibrary()
{
    m_localLibrary.reload();

    // 第一次打开顺手补一轮自动关联（只写 verified:false）：否则"已入库"标记要等
    // 玩家先去「本地库」页点一次才出现。判据与那边共用同一个函数。
    if (!m_localAutoLinked) {
        m_localAutoLinked = true;
        if (m_localLibrary.autoLinkUnassigned() > 0)
            m_localLibrary.reload();
    }

    m_localSlugs.clear();
    for (const auto& item : m_localLibrary.items()) {
        if (!item.hallSlug.isEmpty())
            m_localSlugs.insert(item.hallSlug);
    }
    // 「已入库」chip 是画出来的：库变了要让列表重画一次
    if (m_list != nullptr)
        m_list->viewport()->update();

    // 当前选中行也跟着变（库可能在别的页面里刚改过）
    updateLocalAction();
}

void MapHallPage::updateLocalAction()
{
    if (m_localImport == nullptr || m_list == nullptr)
        return;
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size()) {
        m_localImport->setEnabled(false);
        return;
    }

    const auto local = localItemsFor(m_items.at(row).slug);
    m_localImport->setEnabled(!local.isEmpty());
    if (local.isEmpty()) {
        m_localImport->setToolTip(tr("本地库还没有这张图"));
        return;
    }

    QStringList names;
    for (const auto& one : local)
        names << (one.variantSummary().isEmpty() ? one.file : one.variantSummary());
    const QString joined = names.join(QStringLiteral("、"));
    m_localImport->setToolTip(tr("本地已有：%1").arg(joined));
    m_hint->setText(tr("本地库已录入"));
}

QList<LibraryItem> MapHallPage::localItemsFor(const QString& slug) const
{
    QList<LibraryItem> result;
    if (slug.isEmpty())
        return result;
    for (const auto& item : m_localLibrary.items()) {
        if (item.hallSlug == slug)
            result << item;
    }
    std::sort(result.begin(), result.end(), [](const LibraryItem& a, const LibraryItem& b) {
        return a.displayName().localeAwareCompare(b.displayName()) < 0;
    });
    return result;
}

void MapHallPage::onImportLocalClicked()
{
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size())
        return;

    const auto local = localItemsFor(m_items.at(row).slug);
    if (local.isEmpty())
        return;

    const auto pathOf = [](const LibraryItem& item) {
        return QFileInfo(QDir(MapLibrary::libraryDir()), item.file).absoluteFilePath();
    };

    // 只有一个版本就直接走导入；有多个才让玩家挑（原版 / 简中 / 不同地图版本）
    if (local.size() == 1) {
        importFromPath(pathOf(local.first()));
        return;
    }

    QMenu menu(this);
    QAction* header = menu.addAction(tr("本地库里有 %1 个版本").arg(local.size()));
    header->setEnabled(false);
    menu.addSeparator();
    for (const auto& item : local) {
        QAction* action = menu.addAction(item.variantSummary().isEmpty()
                                             ? item.file
                                             : QStringLiteral("%1 · %2").arg(item.variantSummary(), item.file));
        connect(action, &QAction::triggered, this,
                [this, path = pathOf(item)] { importFromPath(path); });
    }
    menu.exec(QCursor::pos());
}

void MapHallPage::importFromPath(const QString& path)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        m_status->setText(tr("这个包不在本地库目录里了，可能被移动或删除。刷新本地库后再试。"));
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto scanned = MapArchiveScanner::scan(path);
    QApplication::restoreOverrideCursor();

    if (!scanned) {
        CustomMessageBox::selectable(this, tr("导入地图"), scanned.error(), QMessageBox::Critical)->show();
        return;
    }
    if (scanned->worlds.isEmpty()) {
        CustomMessageBox::selectable(this, tr("导入地图"), tr("这个压缩包里没有找到任何世界。"), QMessageBox::Warning)
            ->show();
        return;
    }

    const auto options = MapImportDialog::ask(*scanned, this);
    if (!options)
        return;

    // 交给对话框「确定」按钮：任务本身是 InstanceTask，走的是同一套 staging 流程
    m_dialog->setSuggestedPack(options->displayName, new MapImportTask(scanned->archivePath, *scanned, *options));
    m_hint->setText(tr("已准备好「%1」。点「确定」就会创建实例并解压存档。").arg(options->displayName));
    m_status->setText(tr("确认后开始导入；导入过程中会先把世界解到临时目录再改名，失败不会留半个存档。"));
}

void MapHallPage::pickLocalArchive()
{
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const QString path = QFileDialog::getOpenFileName(this, tr("选择已下载的地图压缩包"), downloads,
                                                      tr("Minecraft 地图 (*.zip *.rar *.7z *.mcworld);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    importFromPath(path);
}


}  // namespace maps
