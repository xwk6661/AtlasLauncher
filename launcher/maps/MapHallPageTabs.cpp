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

void MapHallPage::showRow(int index)
{
    if (index < 0 || index >= m_items.size())
        return;

    const HallItem& item = m_items.at(index);
    m_title->setText(item.title);

    QStringList sub;
    if (!item.series.isEmpty())
        sub.append(item.series);
    if (!item.author.isEmpty())
        sub.append(item.author);
    if (!item.version.isEmpty())
        sub.append(tr("版本 %1").arg(item.version));
    m_subtitle->setText(sub.join(QStringLiteral(" · ")));

    ui::clearLayout(m_factsGrid);
    m_description->setText(tr("正在读取简介与评论…"));
    clearReviews();
    m_mineDirty = true;
    if (m_tabs != nullptr && m_tabs->currentIndex() == m_mineTabIndex)
        refreshMineTab();
    if (m_covers.contains(item.coverUrl)) {
        if (m_detailCoverUrl != item.coverUrl || m_detailCoverPixmap.isNull()) {
            m_detailCoverUrl = item.coverUrl;
            m_detailCoverPixmap = cropTo(m_covers.value(item.coverUrl), DETAIL_COVER_W, DETAIL_COVER_H);
        }
        m_cover->setPixmap(m_detailCoverPixmap);
    } else {
        m_cover->setPixmap(makePlaceholderCover(item.title, DETAIL_COVER_W, DETAIL_COVER_H));
    }
    requestCover(item.coverUrl);

    // 「从本地库导入」跟着选行走：库里没有这张图时按钮灰掉，并说清下一步该干什么
    updateLocalAction();

    m_api->detail(item.slug);
}

void MapHallPage::syncDescriptionHeight()
{
    // 为什么需要这一手（2026-12-02 实测）：卡片是 `QSizePolicy::Maximum` 且没有开
    // heightForWidth，外层布局拿不到"这段简介按当前宽度换行后需要多高"。于是同一个
    // 布局里出现过两种病：简介长的被压成两行（labelH 67 / 需要 225），简介短的把
    // 整张卡片往下顶 85px（间距本该是 16）。按宽度把高度算出来钉死，卡片和布局
    // 就都有确定尺寸，间距也就恒定了。
    if (m_description == nullptr)
        return;
    const int width = m_description->width();
    if (width <= 0)
        return;
    const int needed = m_description->heightForWidth(width);
    if (needed > 0 && m_description->height() != needed)
        m_description->setFixedHeight(needed);
}

void MapHallPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    syncDescriptionHeight();
    if (m_coverScrollTimer != nullptr)
        m_coverScrollTimer->start();
}

void MapHallPage::onDetail(const HallDetail& detail)
{
    m_details.insert(detail.item.slug, detail);

    // 异步回来时用户可能已经点了别的行
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size() || m_items.at(row).slug != detail.item.slug)
        return;

    const auto& item = detail.item;
    if (m_detailPanel != nullptr)
        m_detailPanel->setUpdatesEnabled(false);

    // 11 项属性：两列（字段名 / 值）填进「基本信息」卡片；字段口径与实例「简介」共用
    ui::clearLayout(m_factsGrid);
    QWidget* factsParent = m_factsGrid->parentWidget() != nullptr ? m_factsGrid->parentWidget() : this;
    MapDetailView::populateFacts(m_factsGrid, factsParent, MapDetailView::fromHallItem(item, false, true));

    // 统计 chip：★ 评分 / 平均时长 / 游玩人数（AIO hall-detail 顶部那排 stat）
    while (m_statRow->count() > 1) {
        QLayoutItem* layoutItem = m_statRow->takeAt(0);
        if (QWidget* widget = layoutItem->widget())
            widget->deleteLater();
        delete layoutItem;
    }
    QStringList stats;
    if (item.rating >= 0)
        stats.append(QStringLiteral("★ %1").arg(item.rating, 0, 'f', 1));
    if (item.minutes > 0)
        stats.append(formatLength(item.minutes));
    if (item.plays > 0)
        stats.append(tr("%1 人玩过").arg(item.plays));
    for (const auto& text : stats) {
        auto* chip = new QLabel(text, m_statBox);
        chip->setStyleSheet(ui::chipStyle(ui::tagColor()));
        m_statRow->insertWidget(m_statRow->count() - 1, chip);
    }

    // 站上的简介常以空行开头（CTMMaps 的正文是 Markdown 段落，前面留了换行）。
    // 不 trim 的话「简介」卡片标题下面先空一两行，看起来就像"基本信息与简介之间多了一段空隙"，
    // 而每张图的空行数不一样 —— 这就是 2026-12-02 截图里"间隔忽大忽小"的来源。
    QString description = detail.description.trimmed();
    if (description.size() > 1200)
        description = description.left(1200) + QStringLiteral("…");
    m_description->setText(description.isEmpty() ? tr("（这张图没有简介）") : description);
    if (m_detailPanel != nullptr)
        m_detailPanel->setUpdatesEnabled(true);

    // 换图回到「简介」顶部：滚动位置留着的话，下一张图的卡片会从半腰开始，
    // 看起来就像"两张卡片之间的空隙变了"。等这一轮布局算完再设，否则会被重置回旧的。
    if (m_aboutScroll != nullptr) {
        QTimer::singleShot(0, m_aboutScroll, [this] {
            syncDescriptionHeight();
            if (m_aboutScroll != nullptr && m_aboutScroll->verticalScrollBar() != nullptr)
                m_aboutScroll->verticalScrollBar()->setValue(0);
        });
    }

    // 简介拿到之后再取评论：HallAPI 同一时刻只允许一个在途请求
    if (m_tabs != nullptr)
        m_tabs->setCurrentIndex(0);
    requestReviews(0);

    if (!detail.downloadLinks.isEmpty() && item.pageUrl.isEmpty())
        m_hint->setText(tr("可以直接打开下载直链。"));
}

void MapHallPage::rebuildInstanceLinkIndex()
{
    m_instanceRootBySlug.clear();
    m_instanceLinkIndexValid = true;
    auto* instances = APPLICATION != nullptr ? APPLICATION->instances() : nullptr;
    if (instances == nullptr)
        return;
    for (int i = 0; i < instances->count(); ++i) {
        auto* instance = instances->at(i);
        if (instance == nullptr)
            continue;
        const MapHallLink candidate = MapHallLink::load(instance->instanceRoot());
        if (candidate.isValid() && !m_instanceRootBySlug.contains(candidate.slug))
            m_instanceRootBySlug.insert(candidate.slug, instance->instanceRoot());
    }
}

void MapHallPage::refreshMineTab()
{
    if (m_mineLayout == nullptr)
        return;
    m_mineDirty = false;

    /**
     * 每次重建：卡片数量随状态变（未选 / 未关联 / 已关联），
     * 比摆一堆空标签再逐个藏省事，也不会出现"上一张图的信息还挂着"。
     */
    ui::clearLayout(m_mineLayout);

    const auto addCard = [this](const QString& title, QGridLayout** gridOut) {
        QVBoxLayout* body = nullptr;
        auto* card = ui::makeCard(m_mineBody, title, &body);
        m_mineLayout->addWidget(card);
        auto* grid = new QGridLayout();
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(1, 1);
        body->addLayout(grid);
        if (gridOut != nullptr)
            *gridOut = grid;
        return card;
    };
    const auto addRow = [](QGridLayout* grid, QWidget* parent, int row, const QString& key, const QString& value,
                           bool richText = false) {
        grid->addWidget(ui::makeKeyLabel(key, parent), row, 0, Qt::AlignTop);
        auto* label = new QLabel(value, parent);
        label->setTextFormat(richText ? Qt::RichText : Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        grid->addWidget(label, row, 1);
    };
    const auto addTipCard = [this](const QString& title, const QString& text) {
        QVBoxLayout* body = nullptr;
        m_mineLayout->addWidget(ui::makeCard(m_mineBody, title, &body));
        auto* tip = new QLabel(text, m_mineBody);
        tip->setWordWrap(true);
        tip->setEnabled(false);
        tip->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->addWidget(tip);
    };

    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size()) {
        addTipCard(tr("本机记录"), tr("先在左边选一张图。"));
        m_mineLayout->addStretch(1);
        return;
    }

    const HallItem& item = m_items.at(row);

    // 查缓存的 slug → 实例索引，避免每次切行遍历全部实例并逐个读盘 hall-link.json
    if (!m_instanceLinkIndexValid)
        rebuildInstanceLinkIndex();
    MinecraftInstance* linked = nullptr;
    MapHallLink link;
    const QString cachedRoot = m_instanceRootBySlug.value(item.slug);
    auto* instances = APPLICATION != nullptr ? APPLICATION->instances() : nullptr;
    if (!cachedRoot.isEmpty() && instances != nullptr) {
        for (int i = 0; i < instances->count(); ++i) {
            auto* instance = instances->at(i);
            if (instance != nullptr && instance->instanceRoot() == cachedRoot) {
                const MapHallLink candidate = MapHallLink::load(cachedRoot);
                if (candidate.isValid() && candidate.slug == item.slug) {
                    linked = instance;
                    link = candidate;
                }
                break;
            }
        }
    }

    if (linked == nullptr) {
        addTipCard(tr("关联实例"), tr("本机还没有关联到这张图的实例。\n\n"
                                      "用下面的「选择已下载的文件…」把它导入成实例之后，\n"
                                      "在实例窗口的「地图 → 简介」页可以把它关联到这里 ——\n"
                                      "那时这一页会显示它的中文名、我的评分、笔记和游玩记录。"));
        m_mineLayout->addStretch(1);
        return;
    }

    const MapNotes notes = MapNotes::load(linked->instanceRoot());
    const MapMeta meta = MapMeta::load(linked->instanceRoot());

    // ── 卡片 1：关联实例 ──
    QGridLayout* linkGrid = nullptr;
    QWidget* linkCard = addCard(tr("关联实例"), &linkGrid);
    int line = 0;
    addRow(linkGrid, linkCard, line++, tr("实例"),
           QStringLiteral("<b>%1</b>").arg(linked->name().toHtmlEscaped()), true);
    if (link.title != item.title)
        addRow(linkGrid, linkCard, line++, tr("关联标题"), link.title);
    addRow(linkGrid, linkCard, line++, tr("目录"), linked->instanceRoot());

    // ── 卡片 2：我的记录（notes.json） ──
    QGridLayout* notesGrid = nullptr;
    QWidget* notesCard = addCard(tr("我的记录"), &notesGrid);
    line = 0;
    addRow(notesGrid, notesCard, line++, tr("中文名"),
           notes.alias.isEmpty() ? tr("（未设置）") : notes.alias);
    if (notes.rating > 0) {
        const int full = std::clamp(notes.rating, 0, MapNotes::MAX_RATING) / 2;
        addRow(notesGrid, notesCard, line++, tr("我的评分"),
               QStringLiteral("%1  %2 / 5")
                   .arg(QString(full, QChar(0x2605)) + QString(5 - full, QChar(0x2606)),
                        QString::number(notes.rating / 2.0, 'f', 1)));
    } else {
        addRow(notesGrid, notesCard, line++, tr("我的评分"), tr("未评分"));
    }
    addRow(notesGrid, notesCard, line++, tr("笔记"),
           notes.note.trimmed().isEmpty() ? tr("（空）") : notes.note.trimmed());

    // ── 卡片 3：游玩记录（map.json 的 stats） ──
    QGridLayout* playGrid = nullptr;
    QWidget* playCard = addCard(tr("游玩"), &playGrid);
    line = 0;
    // 时长以实例为准（与状态栏、卡片、实例页同一份账）
    const qint64 played = playSeconds(linked, meta);
    if (played > 0) {
        const int minutes = static_cast<int>(played / 60);
        addRow(playGrid, playCard, line++, tr("时长"),
               minutes >= 60 ? tr("%1 小时").arg(minutes / 60.0, 0, 'f', 1) : tr("%1 分钟").arg(minutes));
    } else {
        addRow(playGrid, playCard, line++, tr("时长"), tr("还没有记录"));
    }
    if (meta.stats.lastPlayed.isValid())
        addRow(playGrid, playCard, line++, tr("上次游玩"),
               meta.stats.lastPlayed.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    if (meta.stats.lastExit == QLatin1String("safe"))
        addRow(playGrid, playCard, line++, tr("退出状态"), tr("正常落盘"));
    else if (meta.stats.lastExit == QLatin1String("crash"))
        addRow(playGrid, playCard, line++, tr("退出状态"), tr("异常退出"));

    m_mineLayout->addStretch(1);
}

void MapHallPage::clearReviews()
{
    m_reviews.clear();
    m_reviewMapUuid.clear();
    m_reviewsLoading = false;
    m_reviewNameLabels.clear();

    if (m_reviewLayout != nullptr) {
        while (QLayoutItem* layoutItem = m_reviewLayout->takeAt(0)) {
            if (QWidget* widget = layoutItem->widget())
                widget->deleteLater();
            delete layoutItem;
        }
        /**
         * 清空时连末尾的 stretch 一起删掉了 —— 不补回去的话，评论只有一两条时
         * 卡片会被拉满整个滚动区（头像在顶、正文掉到底部），2026-11-02 用户截图即此。
         */
        m_reviewLayout->addStretch(1);
    }
    if (m_tabs != nullptr)
        m_tabs->setTabText(m_reviewsTabIndex, tr("评论"));
    if (m_reviewMore != nullptr)
        m_reviewMore->setVisible(false);
}

void MapHallPage::requestReviews(int offset)
{
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size())
        return;

    const HallItem& item = m_items.at(row);
    if (item.mapUuid.isEmpty()) {
        // 没有 uuid 就没法按图筛评论（评论表按 map_uuid 关联，不是 slug）
        m_tabs->setTabText(m_reviewsTabIndex, tr("评论"));
        return;
    }

    if (offset == 0) {
        clearReviews();
        m_reviewMapUuid = item.mapUuid;
    }
    if (m_reviewMapUuid != item.mapUuid)
        return;  // 切换选中后旧的翻页请求直接丢掉

    m_reviewsLoading = true;
    m_tabs->setTabText(m_reviewsTabIndex, offset == 0 ? tr("评论 …") : tr("评论"));
    m_reviewMore->setVisible(false);
    m_api->reviews(item.mapUuid, REVIEWS_PER_PAGE, offset);
}

QWidget* MapHallPage::buildReviewCard(const HallReview& review)
{
    QLabel* nameLabel = nullptr;
    auto* card = makeReviewCard(m_reviewBox, review, &nameLabel);
    // 名字是异步补的：先用 uuid 认人，拿到 users 再改文字
    if (!review.userUuid.isEmpty() && nameLabel != nullptr)
        m_reviewNameLabels[review.userUuid].append(nameLabel);
    return card;
}

void MapHallPage::onReviews(const QList<HallReview>& rows, int total, bool totalKnown, int offset)
{
    if (m_reviewMapUuid.isEmpty())
        return;
    if (!rows.isEmpty() && !rows.first().mapUuid.isEmpty() && rows.first().mapUuid != m_reviewMapUuid)
        return;
    if (offset > 0 && offset != m_reviews.size())
        return;
    m_reviewsLoading = false;


    if (m_reviewBox != nullptr)
        m_reviewBox->setUpdatesEnabled(false);
    for (const auto& review : rows) {
        m_reviews.append(review);
        // 插在末尾的 stretch 之前，卡片才会从上往下排
        m_reviewLayout->insertWidget(m_reviewLayout->count() - 1, buildReviewCard(review));
    }

    // 页签只写「评论」：条数在正文里就能数出来，挂在标题上反而把页签撑宽、还得随分页变化
    // （2026-12-01 维护者要求）。总数仍用于下面的空态与「加载更多」。
    m_tabs->setTabText(m_reviewsTabIndex, tr("评论"));

    if (m_reviews.isEmpty()) {
        auto* empty = new QLabel(tr("还没有人写评论。"), m_reviewBox);
        empty->setEnabled(false);
        m_reviewLayout->insertWidget(m_reviewLayout->count() - 1, empty);
    }
    if (m_reviewLayout != nullptr)
        m_reviewLayout->activate();
    if (m_reviewBox != nullptr)
        m_reviewBox->setUpdatesEnabled(true);

    // 还有更多：知道总数就比总数，不知道就按"这一页拿满了"判断
    const bool more = totalKnown ? (total > m_reviews.size()) : (rows.size() >= REVIEWS_PER_PAGE);
    m_reviewMore->setVisible(more && !m_reviews.isEmpty());

    // 名字：缺名字的 uuid 一次性补齐（v1 的 comments 没有外键，只能二次查）
    QStringList missing;
    for (const auto& review : rows) {
        if (!review.userUuid.isEmpty() && review.userName.isEmpty() && !missing.contains(review.userUuid))
            missing.append(review.userUuid);
    }
    if (!missing.isEmpty())
        m_api->userNames(missing);
}

void MapHallPage::onUserNames(const QHash<QString, QString>& names)
{
    for (auto it = names.constBegin(); it != names.constEnd(); ++it) {
        const auto labels = m_reviewNameLabels.value(it.key());
        for (const auto& label : labels) {
            if (!label.isNull())
                label->setText(it.value());
        }
    }
}

}  // namespace maps
