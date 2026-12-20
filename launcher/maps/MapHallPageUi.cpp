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

void MapHallPage::buildFilterBar(QVBoxLayout* root)
{
    // ── 搜索与筛选 ──
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("搜索地图名 / 系列 / 作者（留空 = 最新发布）"));
    m_search->setClearButtonEnabled(true);
    auto* go = new QPushButton(tr("搜索"), this);

    m_sort = new QComboBox(this);
    m_sort->addItem(tr("最新发布"), QStringLiteral("release_desc"));
    m_sort->addItem(tr("评分最高"), QStringLiteral("rating_desc"));
    m_sort->addItem(tr("最多人玩"), QStringLiteral("popularity_desc"));
    m_sort->addItem(tr("时长最长"), QStringLiteral("playtime_desc"));

    m_series = new QComboBox(this);
    m_series->addItem(tr("系列：不限"), QString());
    m_difficulty = new QComboBox(this);
    m_difficulty->addItem(tr("难度：不限"), QString());

    m_length = new QComboBox(this);
    m_length->addItem(tr("长度：不限"), QString());
    m_year = new QComboBox(this);
    m_year->addItem(tr("年份：不限"), QString());

    m_syncButton = new QPushButton(tr("下载地图库"), this);
    m_syncButton->setToolTip(tr("一次把整库拉到本地（几百张图 + 评论），之后搜索、详情、评论都在本地算；\n"
                                "有新图时再点一次即可。"));

    m_resetFilters = new QToolButton(this);
    m_resetFilters->setText(tr("重置"));
    m_resetFilters->setAutoRaise(true);
    m_resetFilters->setToolTip(tr("清空搜索词与所有筛选条件，回到「最新发布」"));

    /**
     * 宽度按「最长条目」算（2026-11-02 用户反馈：固定 4 个字宽把「难度：不限」裁成了「难度：不…」）。
     * 系列这一项带 stretch，窗口再窄也只是它被压缩，其余下拉保持可读。
     */
    for (auto* combo : { m_sort, m_series, m_difficulty, m_length, m_year }) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        combo->setMinimumWidth(84);
    }

    /**
     * 两行筛选（2026-11-02 调整）：
     *   第一行只放搜索与两个动作 —— 搜索框需要横向拉伸；
     *   第二行放排序 + 四个筛选下拉 + 重置，系列占掉剩余宽度。
     * 挤在一行时，加到第四个下拉就会把搜索框压到只剩几十像素。
     */
    auto* filterTop = new QHBoxLayout();
    filterTop->setSpacing(6);
    filterTop->addWidget(m_search, 1);
    filterTop->addWidget(go);
    filterTop->addWidget(m_syncButton);
    root->addLayout(filterTop);

    auto* filterRow = new QHBoxLayout();
    filterRow->setSpacing(6);
    filterRow->addWidget(m_sort);
    filterRow->addWidget(m_series, 1);
    filterRow->addWidget(m_difficulty);
    filterRow->addWidget(m_length);
    filterRow->addWidget(m_year);
    filterRow->addWidget(m_resetFilters);
    root->addLayout(filterRow);

    connect(go, &QPushButton::clicked, this, &MapHallPage::startSearch);
    connect(m_search, &QLineEdit::returnPressed, this, &MapHallPage::startSearch);
    connect(m_sort, &QComboBox::currentIndexChanged, this, [this](int) { startSearch(); });
    connect(m_series, &QComboBox::currentIndexChanged, this, [this](int) { startSearch(); });
    connect(m_difficulty, &QComboBox::currentIndexChanged, this, [this](int) { startSearch(); });
    connect(m_length, &QComboBox::currentIndexChanged, this, [this](int) { startSearch(); });
    connect(m_year, &QComboBox::currentIndexChanged, this, [this](int) { startSearch(); });
    connect(m_resetFilters, &QToolButton::clicked, this, [this] {
        // 只挡信号会漏掉"搜索词被清空"的联动，直接逐个改完再统一搜一次
        const QSignalBlocker b1(m_sort), b2(m_series), b3(m_difficulty), b4(m_length), b5(m_year);
        m_search->clear();
        m_sort->setCurrentIndex(0);
        m_series->setCurrentIndex(0);
        m_difficulty->setCurrentIndex(0);
        m_length->setCurrentIndex(0);
        m_year->setCurrentIndex(0);
        startSearch();
    });
}

void MapHallPage::buildOfflineBanner(QVBoxLayout* root)
{
    /**
     * 离线只读横幅（整改 T6）：在线刷新失败但本地缓存还在时出现。
     * 不弹失败面板、不清缓存 —— 明确告诉用户"现在用的是哪天的数据"，
     * 并给出重试与网络设置两个动作。
     */
    m_offlineBanner = new QFrame(this);
    m_offlineBanner->setObjectName(QStringLiteral("mapCard"));
    m_offlineBanner->setStyleSheet(ui::cardStyle());
    auto* offlineLayout = new QHBoxLayout(m_offlineBanner);
    offlineLayout->setContentsMargins(ui::kSpaceM, ui::kSpaceS, ui::kSpaceM, ui::kSpaceS);
    offlineLayout->setSpacing(ui::kSpaceS);
    m_offlineText = new QLabel(m_offlineBanner);
    m_offlineText->setWordWrap(true);
    m_offlineText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_offlineText->setStyleSheet(QStringLiteral("color: %1;").arg(ui::noticeColorName()));
    auto* offlineRetry = new QPushButton(tr("重试"), m_offlineBanner);
    auto* offlineSettings = new QPushButton(tr("网络设置…"), m_offlineBanner);
    ui::applySecondaryButton(offlineRetry);
    ui::applySecondaryButton(offlineSettings);
    offlineLayout->addWidget(m_offlineText, 1);
    offlineLayout->addWidget(offlineRetry);
    offlineLayout->addWidget(offlineSettings);
    m_offlineBanner->setVisible(false);
    root->addWidget(m_offlineBanner);

    connect(offlineRetry, &QPushButton::clicked, this, [this] {
        // 用户可能刚打开代理：先让出口重新探活，再整库刷新
        HallAPI::invalidateProxyCache();
        syncLibrary();
    });
    connect(offlineSettings, &QPushButton::clicked, this, [this] {
        APPLICATION->ShowGlobalSettings(this, QStringLiteral("map-settings"));
        HallAPI::invalidateProxyCache();
    });
}

void MapHallPage::buildListAndFailurePanel(QSplitter* splitter)
{
    // ── 列表 + 详情 ──
    m_leftStack = new QStackedWidget(splitter);

    m_list = new QListWidget(m_leftStack);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    // 行是画出来的（不是 item-widget）：2287 行也只有可见的十几行参与绘制（04 P2 #33）
    m_list->setItemDelegate(new HallItemDelegate(&m_items, &m_localSlugs, &m_covers, m_list));
    m_leftStack->addWidget(m_list);

    /**
     * ── 失败面板 ─────────────────────────────────────────────────────────────
     * 一屏只说三件事：**出了什么错**（标题 + 一行性质）、**现在能做什么**（三条，动词开头）、
     * **要点哪个按钮**（主按钮只留一个「重试」）。
     *
     * 2026-11-15 收口：原来把"封的是 SNI / Qt 没有 HTTP/3 / Electron 怎么发请求"的取证过程
     * 直接摊在正文里，五行解释配五条长句建议，失败一次要读半屏；同一段话还在底部状态栏
     * 又抄了一遍。需要取证的人会展开「技术细节」，不需要的人只想点重试。
     */
    m_failBox = new QWidget(m_leftStack);
    auto* failOuter = new QVBoxLayout(m_failBox);
    failOuter->setContentsMargins(ui::kPageMargin, ui::kPageMargin, ui::kPageMargin, ui::kPageMargin);
    failOuter->setSpacing(0);

    auto* failCard = new QFrame(m_failBox);
    failCard->setObjectName(QStringLiteral("mapCard"));
    failCard->setStyleSheet(ui::cardStyle());
    failOuter->addWidget(failCard);
    failOuter->addStretch(1);

    auto* failCardLayout = new QVBoxLayout(failCard);
    failCardLayout->setContentsMargins(0, 0, 0, 0);
    m_failPanel = new HallFailurePanel(failCard);
    failCardLayout->addWidget(m_failPanel);

    connect(m_failPanel, &HallFailurePanel::retryRequested, this, [this] {
        HallAPI::invalidateProxyCache();
        startSearch();
    });
    connect(m_failPanel, &HallFailurePanel::probeRequested, this, &MapHallPage::runProbe);
    connect(m_failPanel, &HallFailurePanel::networkSettingsRequested, this, [this] {
        APPLICATION->ShowGlobalSettings(this, QStringLiteral("map-settings"));
        HallAPI::invalidateProxyCache();
    });
    connect(m_failPanel, &HallFailurePanel::openSiteRequested, this,
            [] { QDesktopServices::openUrl(QUrl(QStringLiteral("https://www.ctmmaps.com"))); });

    m_leftStack->addWidget(m_failBox);
    splitter->addWidget(m_leftStack);

    connect(m_list, &QListWidget::currentRowChanged, this, &MapHallPage::showRow);
    m_coverScrollTimer = new QTimer(this);
    m_coverScrollTimer->setSingleShot(true);
    m_coverScrollTimer->setInterval(60);
    connect(m_coverScrollTimer, &QTimer::timeout, this, &MapHallPage::requestVisibleCovers);
    connect(m_list->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (m_coverScrollTimer != nullptr)
            m_coverScrollTimer->start();
    });
}

void MapHallPage::buildDetailHeader(QWidget* detail, QVBoxLayout* detailLayout)
{
    /**
     * 头部：缩略图 + 标题，横排。
     *
     * 以前封面是 260×150 的大图，把下半屏全占了，而简介和评论被挤进一个小滚动框 ——
     * 既看不清评论，中间又空。现在封面缩成 96×54 的缩略图，剩下的高度全给
     * 「简介 / 评论」两个页签。
     */
    auto* head = new QHBoxLayout();
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(8);

    m_cover = new QLabel(detail);
    m_cover->setFixedSize(DETAIL_COVER_W, DETAIL_COVER_H);
    m_cover->setAlignment(Qt::AlignCenter);
    m_cover->setScaledContents(false);
    head->addWidget(m_cover, 0, Qt::AlignTop);

    auto* headText = new QVBoxLayout();
    headText->setContentsMargins(0, 0, 0, 0);
    headText->setSpacing(2);

    m_title = new QLabel(detail);
    m_title->setFont(ui::pageTitleFont(m_title->font()));
    m_title->setWordWrap(true);
    headText->addWidget(m_title);

    m_subtitle = new QLabel(detail);
    m_subtitle->setWordWrap(true);
    m_subtitle->setFont(ui::metaFont(m_subtitle->font()));
    m_subtitle->setStyleSheet(QStringLiteral("color: %1;").arg(ui::mutedTextColor().name()));
    headText->addWidget(m_subtitle);

    m_statBox = new QWidget(detail);
    m_statRow = new QHBoxLayout(m_statBox);
    m_statRow->setContentsMargins(0, 0, 0, 0);
    m_statRow->setSpacing(ui::kSpaceS);
    m_statRow->addStretch(1);
    headText->addWidget(m_statBox);
    headText->addStretch(1);

    head->addLayout(headText, 1);
    detailLayout->addLayout(head);
}

QWidget* MapHallPage::buildAboutTab()
{
    /**
     * 「简介」：与实例「地图 → 简介」同款 —— 写基本信息的卡片 + 写正文的卡片，
     * 整页一个滚动区（以前正文单独套一个滚动框，和属性区互相抢高度）。
     */
    auto* about = new QWidget(m_tabs);
    auto* aboutLayout = new QVBoxLayout(about);
    aboutLayout->setContentsMargins(ui::pageMargins());
    aboutLayout->setSpacing(0);

    auto* aboutScroll = new QScrollArea(about);
    aboutScroll->setWidgetResizable(true);
    aboutScroll->setFrameShape(QFrame::NoFrame);
    aboutScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // 详情面板只有两个方向的宽度，原生滚动条那圈带箭头的槽太抢眼
    ui::applyOverlayScrollBar(aboutScroll);
    m_aboutScroll = aboutScroll;

    auto* aboutBody = new QWidget(aboutScroll);
    auto* aboutBodyLayout = new QVBoxLayout(aboutBody);
    aboutBodyLayout->setContentsMargins(0, 0, ui::kSpaceS, 0);
    aboutBodyLayout->setSpacing(ui::kSpaceM);
    // 卡片从上往下排，多出来的高度**只**给最底下那个 stretch。
    // 显式写一次 AlignTop 是防"某张卡被拉高 → 行间距看起来忽大忽小"（2026-12-02 截图）。
    aboutBodyLayout->setAlignment(Qt::AlignTop);

    QVBoxLayout* factsBody = nullptr;
    aboutBodyLayout->addWidget(ui::makeCard(aboutBody, tr("基本信息"), &factsBody));
    m_factsGrid = new QGridLayout();
    m_factsGrid->setHorizontalSpacing(ui::kSpaceM);
    m_factsGrid->setVerticalSpacing(ui::kSpaceS);
    m_factsGrid->setColumnStretch(1, 1);
    factsBody->addLayout(m_factsGrid);

    QVBoxLayout* descBody = nullptr;
    aboutBodyLayout->addWidget(ui::makeCard(aboutBody, tr("简介"), &descBody));
    m_description = new QLabel(aboutBody);
    m_description->setWordWrap(true);
    m_description->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_description->setTextInteractionFlags(Qt::TextSelectableByMouse);
    descBody->addWidget(m_description);

    aboutBodyLayout->addStretch(1);
    aboutScroll->setWidget(aboutBody);
    aboutLayout->addWidget(aboutScroll, 1);

    return about;
}

QWidget* MapHallPage::buildReviewsTab()
{
    auto* reviewsTab = new QWidget(m_tabs);
    auto* reviewsLayout = new QVBoxLayout(reviewsTab);
    reviewsLayout->setContentsMargins(ui::pageMargins());
    reviewsLayout->setSpacing(ui::kSpaceS);

    auto* reviewsScroll = new QScrollArea(reviewsTab);
    reviewsScroll->setWidgetResizable(true);
    reviewsScroll->setFrameShape(QFrame::NoFrame);
    // 评论卡片按宽度换行，永远不该出现横向滚动条（2026-11-02 用户反馈）
    reviewsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui::applyOverlayScrollBar(reviewsScroll);
    m_reviewBox = new QWidget(reviewsScroll);
    m_reviewBox->setStyleSheet(ui::cardStyle());
    m_reviewLayout = new QVBoxLayout(m_reviewBox);
    m_reviewLayout->setContentsMargins(0, 0, ui::kSpaceS, 0);
    m_reviewLayout->setSpacing(ui::kSpaceM);
    m_reviewLayout->addStretch(1);
    reviewsScroll->setWidget(m_reviewBox);
    reviewsLayout->addWidget(reviewsScroll, 1);

    m_reviewMore = new QPushButton(tr("加载更多评论"), reviewsTab);
    m_reviewMore->setVisible(false);
    reviewsLayout->addWidget(m_reviewMore);

    connect(m_reviewMore, &QPushButton::clicked, this, [this] {
        if (!m_reviewMapUuid.isEmpty())
            requestReviews(m_reviews.size());
    });

    return reviewsTab;
}

QWidget* MapHallPage::buildMineTab()
{
    // 「我的」：本机视角 —— 哪张实例关联了这张图、它的评分笔记与游玩记录
    // 「我的」：与实例「地图 → 我的」同款卡片列表，内容随选中项重建
    auto* mineTab = new QWidget(m_tabs);
    auto* mineLayout = new QVBoxLayout(mineTab);
    mineLayout->setContentsMargins(ui::pageMargins());
    mineLayout->setSpacing(0);

    auto* mineScroll = new QScrollArea(mineTab);
    mineScroll->setWidgetResizable(true);
    mineScroll->setFrameShape(QFrame::NoFrame);
    mineScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui::applyOverlayScrollBar(mineScroll);

    m_mineBody = new QWidget(mineScroll);
    m_mineLayout = new QVBoxLayout(m_mineBody);
    m_mineLayout->setContentsMargins(0, 0, ui::kSpaceS, 0);
    m_mineLayout->setSpacing(ui::kSpaceM);
    mineScroll->setWidget(m_mineBody);
    mineLayout->addWidget(mineScroll, 1);

    return mineTab;
}

void MapHallPage::buildDetailActions(QWidget* detail, QVBoxLayout* detailLayout)
{
    auto* actions = new QHBoxLayout();
    // 「从本地库导入」排第一：库里已经有这张图时，它才是玩家真正想点的那个
    m_localImport = new QPushButton(tr("从本地库导入"), detail);
    m_localImport->setEnabled(false);
    m_localImport->setToolTip(tr("本地库已录入，直接导入"));
    auto* openButton = new QPushButton(tr("打开下载页"), detail);
    auto* pickButton = new QPushButton(tr("选择已下载的文件…"), detail);
    actions->addWidget(m_localImport);
    actions->addWidget(openButton);
    actions->addWidget(pickButton);
    actions->addStretch(1);
    detailLayout->addLayout(actions);

    m_hint = new QLabel(detail);
    m_hint->setWordWrap(true);
    m_hint->setEnabled(false);
    detailLayout->addWidget(m_hint);

    connect(openButton, &QPushButton::clicked, this, [this] {
        const QString url = currentDownloadUrl();
        if (url.isEmpty()) {
            // 没选行（或者大厅连不上）时，至少让人能去站上逛
            m_status->setText(tr("已打开下载页；下载完点「选择已下载的文件…」"));
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://www.ctmmaps.com")));
            return;
        }
        const QUrl targetUrl(url);
        const QString scheme = targetUrl.scheme().toLower();
        if (!targetUrl.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")))
            return;
        m_status->setText(tr("已打开下载页；下载完点「选择已下载的文件…」"));
        QDesktopServices::openUrl(targetUrl);
    });
    connect(pickButton, &QPushButton::clicked, this, &MapHallPage::pickLocalArchive);
    connect(m_localImport, &QPushButton::clicked, this, &MapHallPage::onImportLocalClicked);
}

void MapHallPage::buildDetailPanel(QSplitter* splitter)
{
    auto* detail = new QWidget(splitter);
    m_detailPanel = detail;
    detail->setMinimumWidth(320);
    auto* detailLayout = new QVBoxLayout(detail);
    detailLayout->setContentsMargins(10, 6, 4, 4);
    detailLayout->setSpacing(ui::kSpaceS);

    buildDetailHeader(detail, detailLayout);

    // ── 简介 / 评论 / 我的 三个页签：各自独立滚动，谁也挤不着谁 ──
    m_tabs = new QTabWidget(detail);
    m_tabs->setDocumentMode(true);

    m_tabs->addTab(buildAboutTab(), tr("简介"));
    m_tabs->addTab(buildReviewsTab(), tr("评论"));
    m_reviewsTabIndex = m_tabs->count() - 1;
    m_tabs->addTab(buildMineTab(), tr("我的"));
    m_mineTabIndex = m_tabs->count() - 1;
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == m_mineTabIndex && m_mineDirty)
            refreshMineTab();
    });

    detailLayout->addWidget(m_tabs, 1);
    buildDetailActions(detail, detailLayout);

    splitter->addWidget(detail);
}

void MapHallPage::buildStatusBar(QVBoxLayout* root)
{
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    root->addWidget(m_status);

    m_loadMore = new QPushButton(tr("加载更多…"), this);
    m_loadMore->setVisible(false);
    root->addWidget(m_loadMore);

    connect(m_loadMore, &QPushButton::clicked, this, &MapHallPage::loadMore);
}

void MapHallPage::buildUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    buildFilterBar(layout);
    buildOfflineBanner(layout);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    buildListAndFailurePanel(splitter);
    buildDetailPanel(splitter);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter, 1);

    buildStatusBar(layout);
    m_status->setText(tr("数据来自 CTMMaps；下载交给浏览器"));
}

}  // namespace maps
