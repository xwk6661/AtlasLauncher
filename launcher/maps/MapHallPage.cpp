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
    covers->setNetwork(m_api->network());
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
        m_status->setText(tr("已打开下载页；下载完点「选择已下载的文件…」"));
        QDesktopServices::openUrl(QUrl(url));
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
    const auto addRow = [](QGridLayout* grid, QWidget* parent, int row, const QString& key, const QString& value) {
        grid->addWidget(ui::makeKeyLabel(key, parent), row, 0, Qt::AlignTop);
        auto* label = new QLabel(value, parent);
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
           QStringLiteral("<b>%1</b>").arg(linked->name().toHtmlEscaped()));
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
        m_reviewNameLabels.insert(review.userUuid, nameLabel);
    return card;
}

void MapHallPage::onReviews(const QList<HallReview>& rows, int total, bool totalKnown, int offset)
{
    if (m_reviewMapUuid.isEmpty())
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
        if (auto* label = m_reviewNameLabels.value(it.key()))
            label->setText(it.value());
    }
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
