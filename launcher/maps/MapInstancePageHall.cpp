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
#include "MapInstancePage.h"
#include "MapSettingsWidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QFont>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

#include "FileSystem.h"
#include "Application.h"
#include "HallAPI.h"
#include "HallMapPickerDialog.h"
#include "HallMatcher.h"
#include "HallCache.h"
#include "MapCoverLoader.h"
#include "MapDetailView.h"
#include "MapHallLink.h"
#include "MapLibrary.h"
#include "MapLinkService.h"
#include "MapMeta.h"
#include "MapImportTask.h"
#include "MapRepository.h"
#include "MapReveal.h"
#include "MapInfoCard.h"
#include "MapStyle.h"
#include "MapTextUtils.h"
#include "MapTheme.h"
#include "MapReviewCard.h"
#include "StarRatingWidget.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/ProgressDialog.h"
#include "minecraft/MinecraftInstance.h"

namespace maps {
namespace {
/// 简介页封面：16:9，和站上的 1920×1080 同比例。
/// 宽度上限受 MapCoverLoader 的落盘宽度（480px）约束，再大就会糊。
constexpr int ABOUT_COVER_W = 400;
constexpr int ABOUT_COVER_H = 225;

}  // namespace

QWidget* MapInstancePage::buildAboutPage()
{
    m_aboutPage = new QWidget(this);
    m_aboutLayout = new QVBoxLayout(m_aboutPage);
    m_aboutLayout->setContentsMargins(ui::pageMargins());
    m_aboutLayout->setSpacing(ui::kSpaceM);

    /**
     * 顶部一条「封面在左、基本信息在右」：
     * 站上简介页的封面是 16:9 大图，放左边当视觉锚点；作者/版本/难度/长度这些
     * 短字段放右侧，竖排的键值列比横着铺开更好扫（2026-11-02 用户要求）。
     *
     * 信息列改成 QGridLayout 之后：字段名次要色、值正常色、值可换行，
     * 长作者名单不会再把整行挤成一句话。
     */
    auto* hero = new QHBoxLayout();
    hero->setContentsMargins(0, 0, 0, 0);
    hero->setSpacing(ui::kSpaceL);
    // 整组（封面 + 信息）在页面里水平居中
    hero->addStretch(1);

    m_aboutCover = new QLabel(m_aboutPage);
    m_aboutCover->setFixedSize(ABOUT_COVER_W, ABOUT_COVER_H);
    m_aboutCover->setAlignment(Qt::AlignCenter);
    m_aboutCover->setStyleSheet(QStringLiteral("border: 1px solid rgba(127, 127, 127, 48); border-radius: 6px;"));
    m_aboutCover->setPixmap(MapCoverLoader::placeholderCover(QStringLiteral("?"), ABOUT_COVER_W, ABOUT_COVER_H));
    hero->addWidget(m_aboutCover, 0, Qt::AlignTop);

    auto* infoColumn = new QWidget(m_aboutPage);
    auto* infoLayout = new QVBoxLayout(infoColumn);
    infoLayout->setContentsMargins(0, 0, 0, 0);
    infoLayout->setSpacing(ui::kSpaceM);

    m_aboutInfo = new QWidget(infoColumn);
    m_aboutInfoLayout = new QVBoxLayout(m_aboutInfo);
    m_aboutInfoLayout->setContentsMargins(0, 0, 0, 0);
    m_aboutInfoLayout->setSpacing(ui::kSpaceS);
    // 给信息列一个稳定的宽度区间：太窄字段会折行，太宽整组就不像"一块"了
    m_aboutInfo->setMinimumWidth(320);
    m_aboutInfo->setMaximumWidth(560);
    infoLayout->addWidget(m_aboutInfo);

    auto* linkRow = new QHBoxLayout();
    linkRow->setSpacing(ui::kSpaceS);
    m_aboutLinkButton = new QPushButton(tr("关联到 CTM 地图…"), m_aboutPage);
    ui::applySecondaryButton(m_aboutLinkButton);
    connect(m_aboutLinkButton, &QPushButton::clicked, this, &MapInstancePage::pickHallMap);
    m_aboutUnlinkButton = new QPushButton(tr("解除关联"), m_aboutPage);
    ui::applySecondaryButton(m_aboutUnlinkButton);
    m_aboutUnlinkButton->setVisible(false);
    connect(m_aboutUnlinkButton, &QPushButton::clicked, this, [this] {
        if (m_instance == nullptr)
            return;
        // 两侧一起解除：删 hall-link.json + 库条目降回"未确认"（slug 留着，改它只能在库页做）
        MapLinkService::instance()->unlinkInstance(m_instance);
        m_link = MapHallLink{};
        refreshHallTabs();
    });
    linkRow->addWidget(m_aboutLinkButton);
    linkRow->addWidget(m_aboutUnlinkButton);
    linkRow->addStretch(1);
    infoLayout->addLayout(linkRow);
    infoLayout->addStretch(1);

    hero->addWidget(infoColumn, 0);
    hero->addStretch(1);
    m_aboutLayout->addLayout(hero);

    // 封面是异步取的：缓存命中会立刻回，没命中走浏览器通道，回来再换图
    connect(MapCoverLoader::instance(), &MapCoverLoader::coverReady, this,
            [this](const QString& url, const QImage& image) {
                if (!m_aboutCoverUrl.isEmpty() && url == m_aboutCoverUrl)
                    applyAboutCover(image);
            });

    // 简介正文：单独一张卡片，和评论卡片同一套外观
    QVBoxLayout* descBody = nullptr;
    m_aboutLayout->addWidget(ui::makeCard(m_aboutPage, QString(), &descBody));
    m_aboutState = new QLabel(m_aboutPage);
    m_aboutState->setTextFormat(Qt::RichText);
    m_aboutState->setWordWrap(true);
    m_aboutState->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_aboutState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_aboutState->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    descBody->addWidget(m_aboutState);

    m_aboutLayout->addStretch(1);

    // 封面放大到 400×225 之后，窗口拉窄时「封面 + 信息列」会顶出可视区（最低约 760px）。
    // 放进滚动区，窄窗口下是滚动而不是把信息列裁掉。
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setWidget(m_aboutPage);
    return scroll;
}

void MapInstancePage::requestAboutCover(const QString& url, const QString& title)
{
    if (m_aboutCover == nullptr)
        return;

    m_aboutCoverUrl = url;
    m_aboutCover->setPixmap(MapCoverLoader::placeholderCover(title, ABOUT_COVER_W, ABOUT_COVER_H));
    if (url.isEmpty())
        return;

    auto* covers = MapCoverLoader::instance();
    if (const auto image = covers->cached(url); !image.isNull()) {
        applyAboutCover(image);
        return;
    }
    covers->request(url);
}

void MapInstancePage::applyAboutCover(const QImage& image)
{
    if (m_aboutCover == nullptr || image.isNull())
        return;

    const QPixmap scaled = QPixmap::fromImage(image).scaled(ABOUT_COVER_W, ABOUT_COVER_H,
                                                           Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    m_aboutCover->setPixmap(scaled.copy((scaled.width() - ABOUT_COVER_W) / 2, (scaled.height() - ABOUT_COVER_H) / 2,
                                        ABOUT_COVER_W, ABOUT_COVER_H));
}

void MapInstancePage::setAboutFacts(const QList<MapDetailField>& facts)
{
    if (m_aboutInfoLayout == nullptr)
        return;

    ui::clearLayout(m_aboutInfoLayout);
    if (facts.isEmpty())
        return;

    // 两列：字段名次要色、值正常色并允许换行。比原来"<b>键</b>：值<br/>"堆成一段好扫得多，
    // 长作者名单也不会把后面的字段挤到看不见。
    auto* grid = new QGridLayout();
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(ui::kSpaceM + 2);
    grid->setVerticalSpacing(ui::kSpaceS);
    grid->setColumnStretch(1, 1);
    MapDetailView::populateFacts(grid, m_aboutInfo, facts);
    m_aboutInfoLayout->addLayout(grid);
}

QWidget* MapInstancePage::buildReviewsPage()
{
    m_reviewsPage = new QWidget(this);
    auto* outer = new QVBoxLayout(m_reviewsPage);
    outer->setContentsMargins(ui::pageMargins());
    outer->setSpacing(ui::kSpaceS);

    m_reviewsState = new QLabel(m_reviewsPage);
    m_reviewsState->setWordWrap(true);
    m_reviewsState->setFont(ui::metaFont(m_reviewsState->font()));
    m_reviewsState->setStyleSheet(QStringLiteral("color: %1;").arg(ui::mutedTextColor().name()));
    outer->addWidget(m_reviewsState);

    auto* scroll = new QScrollArea(m_reviewsPage);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui::applyOverlayScrollBar(scroll);
    m_reviewsBody = new QWidget(scroll);
    m_reviewsBody->setStyleSheet(ui::cardStyle());
    m_reviewsLayout = new QVBoxLayout(m_reviewsBody);
    m_reviewsLayout->setContentsMargins(0, 0, ui::kSpaceS, 0);
    m_reviewsLayout->setSpacing(ui::kSpaceM);
    m_reviewsLayout->addStretch(1);
    scroll->setWidget(m_reviewsBody);
    outer->addWidget(scroll, 1);

    m_reviewsMore = new QPushButton(tr("加载更多评论"), m_reviewsPage);
    m_reviewsMore->setVisible(false);
    connect(m_reviewsMore, &QPushButton::clicked, this, [this] {
        if (m_hallUuid.isEmpty() || m_hall == nullptr)
            return;
        m_reviewsMore->setEnabled(false);
        m_hall->reviews(m_hallUuid, 20, m_reviewsShown);
    });
    outer->addWidget(m_reviewsMore);
    return m_reviewsPage;
}

void MapInstancePage::ensureHallApi()
{
    if (m_hall != nullptr)
        return;

    m_hall = new HallAPI(this);
    connect(m_hall, &HallAPI::detailDone, this, [this](const HallDetail& detail) {
        if (detail.item.slug != m_hallSlug || m_aboutState == nullptr)
            return;
        const auto& item = detail.item;
        setAboutFacts(MapDetailView::fromHallItem(item, true, false));
        const QString description = detail.description.trimmed();
        m_aboutState->setText(description.isEmpty() ? tr("（站上没写简介）")
                                                    : description.toHtmlEscaped().replace("\n", "<br/>"));
        requestAboutCover(item.coverUrl, item.title.isEmpty() ? m_link.title : item.title);
    });
    connect(m_hall, &HallAPI::reviewsDone, this,
            [this](const QList<HallReview>& rows, int total, bool totalKnown, int offset) {
                if (m_reviewsLayout == nullptr || m_hallUuid.isEmpty())
                    return;
                if (!rows.isEmpty() && !rows.first().mapUuid.isEmpty() && rows.first().mapUuid != m_hallUuid)
                    return;
                Q_UNUSED(offset);
                m_reviewsMore->setEnabled(true);
                m_reviewsShown += rows.size();

                if (m_reviewsBody != nullptr)
                    m_reviewsBody->setUpdatesEnabled(false);
                QWidget* cardParent = m_reviewsBody != nullptr ? m_reviewsBody : m_reviewsPage;
                for (const auto& review : rows) {
                    // 与大厅详情共用同一张卡片，样式不会各走各的
                    auto* card = makeReviewCard(cardParent, review);
                    m_reviewsLayout->insertWidget(m_reviewsLayout->count() - 1, card);
                }
                m_reviewsLayout->activate();
                if (m_reviewsBody != nullptr)
                    m_reviewsBody->setUpdatesEnabled(true);

                m_reviewsState->setText(totalKnown && total >= 0
                                            ? tr("站上共 %1 条评论，已显示 %2 条。").arg(total).arg(m_reviewsShown)
                                            : tr("已显示 %1 条评论。").arg(m_reviewsShown));
                m_reviewsMore->setVisible(totalKnown ? total > m_reviewsShown : rows.size() >= 20);
            });
    connect(m_hall, &HallAPI::failed, this, [this](HallError, const QString& reason, const QString&) {
        if (m_aboutState != nullptr)
            m_aboutState->setText(tr("读取这张图的简介失败：%1").arg(reason.toHtmlEscaped()));
    });
}

void MapInstancePage::linkTo(const HallItem& item)
{
    if (m_instance == nullptr)
        return;

    // 唯一写入口：同时写 hall-link.json 与库条目（verified=true），并通知本地库页刷新
    const auto result = MapLinkService::instance()->linkInstance(m_instance, item.slug, item.title, item.mapUuid);
    if (!result.ok) {
        CustomMessageBox::selectable(this, tr("关联失败"), result.error, QMessageBox::Critical)->show();
        return;
    }

    m_link = MapHallLink::load(m_instance->instanceRoot());
    refreshHallTabs();
}

void MapInstancePage::pickHallMap()
{
    ensureHallApi();
    const auto items = m_hall->libraryItems();
    if (items.isEmpty()) {
        CustomMessageBox::selectable(
            this, tr("还没有大厅数据"),
            tr("大厅数据还没下载。打开「添加实例 → CTM 地图」，点一次「下载地图库」，回来就能在这里关联。"),
            QMessageBox::Information)
            ->show();
        return;
    }

    HallMatchQuery query;
    query.englishName = m_meta.title;
    query.chineseName = m_notes.alias.isEmpty() ? m_meta.title : m_notes.alias;
    query.fileName = QFileInfo(m_meta.archive.path).fileName();
    query.mcVersion = m_meta.version.mcVersion;
    const auto suggestions = HallMatcher::suggest(query, 5);

    bool hadCache = false;
    const QString slug = HallMapPickerDialog::pickFromCache(
        this, tr("选择「%1」对应的 CTMMaps 站点条目：").arg(m_meta.title), suggestions, m_link.slug, &hadCache);
    if (slug.isEmpty())
        return;

    for (const auto& item : items) {
        if (item.slug == slug) {
            linkTo(item);
            return;
        }
    }
}
void MapInstancePage::refreshHallTabs()
{
    if (m_aboutState == nullptr || m_instance == nullptr)
        return;

    ensureHallApi();

    // 清空上一张图的评论
    if (m_reviewsLayout != nullptr) {
        while (m_reviewsLayout->count() > 1) {
            QLayoutItem* item = m_reviewsLayout->takeAt(0);
            if (auto* widget = item->widget())
                widget->deleteLater();
            delete item;
        }
    }
    m_reviewsShown = 0;
    m_reviewsRequested = false;
    m_reviewsMore->setVisible(false);
    m_hallSlug.clear();
    m_hallUuid.clear();

    if (!m_link.isValid()) {
        /**
         * 没关联：先把话说清楚（"还没链接到大数据库"），再给一条能走的建议。
         * 建议来自本地库的标题匹配，不联网。
         */
        const QString suggestion = MapHallLink::suggestSlugFor(m_title->text().isEmpty()
                                                                  ? m_instance->name()
                                                                  : m_title->text());
        QString text = tr("还没关联到 CTM 地图 —— 关联后这里会显示站上的简介、评分和玩家评论。\n"
                          "不会改存档，只写一个 hall-link.json。");
        if (!suggestion.isEmpty())
            text += tr("\n本地库里有一张《%1》看着就是它，点下面的按钮即可关联。").arg(suggestion);
        m_aboutState->setText(text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br/>")));
        setAboutFacts({});
        requestAboutCover({}, m_title->text().isEmpty() ? m_instance->name() : m_title->text());
        m_aboutLinkButton->setText(suggestion.isEmpty() ? tr("关联到 CTM 地图…") : tr("关联到《%1》").arg(suggestion));
        // 按钮点击时如果已经有建议，直接用它（先把所有旧连接断干净，别越连越多）
        disconnect(m_aboutLinkButton, nullptr, this, nullptr);
        m_aboutUnlinkButton->setVisible(false);
        if (suggestion.isEmpty()) {
            connect(m_aboutLinkButton, &QPushButton::clicked, this, &MapInstancePage::pickHallMap);
        } else {
            connect(m_aboutLinkButton, &QPushButton::clicked, this, [this, suggestion] {
                for (const auto& item : m_hall->libraryItems()) {
                    if (item.slug == suggestion) {
                        linkTo(item);
                        return;
                    }
                }
                pickHallMap();
            });
        }
        m_aboutLinkButton->setVisible(true);

        m_reviewsState->setText(tr("还没关联到 CTM 地图，所以没有评论可以显示。"));
        if (const int idx = m_tabs->indexOf(m_reviewsPage); idx >= 0)
            m_tabs->setTabText(idx, tr("评论"));
        return;
    }

    m_aboutLinkButton->setText(tr("换一张…"));
    disconnect(m_aboutLinkButton, nullptr, this, nullptr);
    connect(m_aboutLinkButton, &QPushButton::clicked, this, &MapInstancePage::pickHallMap);
    m_aboutLinkButton->setVisible(true);
    m_aboutUnlinkButton->setVisible(true);

    m_hallSlug = m_link.slug;
    m_hallUuid = m_link.mapUuid;

    if (!m_hall->hasLibrary()) {
        m_aboutState->setText(tr("已关联到《%1》，但本地还没有地图库（简介和评论存在库里）。\n"
                                 "打开「添加实例 → CTM 地图」点一次「下载地图库」即可。")
                                  .arg(m_link.title.toHtmlEscaped())
                                  .replace(QLatin1Char('\n'), QLatin1String("<br/>")));
        if (m_aboutInfo != nullptr)
            setAboutFacts({});
        requestAboutCover({}, m_link.title);
        m_reviewsState->setText(tr("还没有大厅数据，暂时没有评论可显示。"));
        return;
    }

    m_aboutState->setText(tr("正在读取《%1》的简介…").arg(m_link.title.toHtmlEscaped()));
    setAboutFacts({});
    requestAboutCover({}, m_link.title);
    m_hall->detail(m_link.slug);

    /**
     * 评论按需拉：本地库只装了"最近 1000 条"，某张图往往落在窗口外，
     * 这时候要发一次网络请求（几秒）。所以等用户真的点开「评论」页再去拉，
     * 打开页面本身不会卡住。
     */
    m_reviewsRequested = false;
    m_reviewsState->setText(tr("点开「评论」页时再读取。"));
    // 按页面指针判断当前是不是「评论」页 —— 页签数量会随功能开关变，别写死索引
    if (m_tabs != nullptr && m_tabs->currentWidget() == m_reviewsPage)
        m_reviewsRequested = true, m_hall->reviews(m_link.mapUuid, 20, 0);
}

}  // namespace maps
