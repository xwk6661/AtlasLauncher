// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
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
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Authors: Andrew Okin
 *               Peterix
 *               Orochimarufan <orochimarufan.x3@gmail.com>
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "Application.h"
#include "BaseInstance.h"
#include "BuildConfig.h"
#include "FileSystem.h"

#include "MainWindow.h"
#include "ui_MainWindow.h"

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QUrl>
#include <QUrlQuery>
#include <QVariant>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QDateTime>

#include <algorithm>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QCoreApplication>
#include <QEventLoop>
#include <QProgressDialog>
#include <QUuid>
#include <QShortcut>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>
#include <QWidgetAction>
#include <memory>

#include <BaseInstance.h>
#include <BuildConfig.h>
#include <DesktopServices.h>
#include <InstanceList.h>
#include <MMCZip.h>
#include <icons/IconList.h>
#include <java/JavaInstallList.h>
#include <java/JavaUtils.h>
#include <launch/LaunchTask.h>
#include <minecraft/MinecraftInstance.h>
#include <minecraft/auth/AccountList.h>
#include <net/ApiRequest.h>
#include <net/NetJob.h>
#include <tools/BaseProfiler.h>
#include <updater/ExternalUpdater.h>
#include "InstanceWindow.h"

#include "ui/dialogs/AboutDialog.h"
#include "ui/dialogs/CopyInstanceDialog.h"
#include "ui/dialogs/CreateShortcutDialog.h"
#include "ui/dialogs/CustomMessageBox.h"
#ifndef NDEBUG
#include "ui/dialogs/DownloadAllVersionsDialog.h"
#endif

#include "maps/HallAPI.h"
#include "maps/HallCache.h"
#include "maps/InstanceHallUi.h"
#include "maps/MapArchiveScanner.h"
#include "maps/MapGalleryPage.h"
#include "maps/MapGalleryWindow.h"
#include "maps/MapCoverLoader.h"
#include "maps/MapIconSources.h"
#include "maps/MapInstanceBar.h"
#include "maps/MapImportDialog.h"
#include "maps/MapImportTask.h"
#include "maps/MapLaunchPrep.h"
#include "maps/MapMeta.h"
#include "maps/MapCleanupDialog.h"
#include "maps/MapProjectArchive.h"
#include <QCheckBox>
#include "maps/LocalPackUpdateTask.h"
#include "maps/MapProjectRestoreTask.h"
#include "maps/MapRepository.h"
#include "minecraft/launch/MinecraftTarget.h"
#include "ui/dialogs/ExportInstanceDialog.h"
#include "ui/dialogs/ExportPackDialog.h"
#include "ui/dialogs/IconPickerDialog.h"
#include "ui/dialogs/ImportChoiceDialog.h"
#include "ui/dialogs/ImportResourceDialog.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/dialogs/ProgressDialog.h"
#include "ui/dialogs/skins/SkinManageDialog.h"
#include "ui/instanceview/InstanceDelegate.h"
#include "ui/instanceview/InstanceProxyModel.h"
#include "ui/instanceview/InstanceView.h"
#include "ui/themes/ITheme.h"
#include "ui/themes/ThemeManager.h"
#include "ui/widgets/EditableLabel.h"

#include "minecraft/PackProfile.h"
#include "minecraft/VersionFile.h"
#include "minecraft/WorldList.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/ResourcePackFolderModel.h"
#include "minecraft/mod/ShaderPackFolderModel.h"
#include "minecraft/mod/TexturePackFolderModel.h"
#include "minecraft/mod/tasks/LocalResourceParse.h"

#include "modplatform/ModIndex.h"
#include "icons/IconUtils.h"
#include "modplatform/PackIconFetcher.h"
#include "modplatform/flame/FileResolvingTask.h"
#include "modplatform/flame/FlameAPI.h"
#include "modplatform/flame/PackManifest.h"
#include "modplatform/flame/FlameModIndex.h"
#include "modplatform/modrinth/ModrinthAPI.h"

#include "KonamiCode.h"

#include "InstanceCopyTask.h"
#include "InstanceDirUpdate.h"

#include "Json.h"

#include "MMCTime.h"

namespace {

/// 侧栏那个 80 px 大头像：和网格里的卡片用同一套边框规则（含每个实例自己的选择），
/// 不然同一张图两处观感不一致。
QIcon instanceAvatarIcon(const QIcon& icon, const QString& outline)
{
    const auto style = IconUtils::resolveBezelStyle(outline);
    if (style == IconUtils::BezelStyle::None)
        return icon;

    QPixmap pixmap = icon.pixmap(QSize(80, 80));
    if (pixmap.isNull())
        return icon;
    return QIcon(IconUtils::withBezel(pixmap, style, IconUtils::isExplicitBezelStyle(outline)));
}

QString profileInUseFilter(const QString& profile, bool used)
{
    if (used) {
        return QObject::tr("%1 (in use)").arg(profile);
    } else {
        return profile;
    }
}

/// 以原始字体为基准做倍率（切厅时能回到 1.0×，不会在上一次结果上连乘）。
/// 字号可能是 point 也可能是 pixel，取有效的那个。
QFont scaledFont(const QFont& base, qreal factor)
{
    QFont font = base;
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() * factor);
    else if (font.pixelSize() > 0)
        font.setPixelSize(qMax(1, qRound(font.pixelSize() * factor)));
    return font;
}
}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    // 启动后补图标：只针对「有平台关联、但图标还不是平台给的」实例，每个实例只试一次。
    // 放在 3 秒后，别和启动时的其它网络（账号刷新 / 大厅缓存）抢线程。
    QTimer::singleShot(3000, this, &MainWindow::maybeFetchMissingPackIcons);

    setWindowIcon(APPLICATION->logo());
    setWindowTitle(APPLICATION->applicationDisplayName());
#ifndef QT_NO_ACCESSIBILITY
    setAccessibleName(BuildConfig.LAUNCHER_DISPLAYNAME);
#endif

    // instance toolbar stuff
    {
        connect(ui->instanceToolBar, &QToolBar::orientationChanged, this, &MainWindow::updateInstanceToolBarOrientation);

        // FIXME: why doesn't this work when done in the UI file?
        ui->instanceToolBar->setMinimumWidth(140);

        // if you try to add a widget to a toolbar in a .ui file
        // qt designer will delete it when you save the file >:(
        // HACK: the toolbar interferes with the sizing for some reason
        //
        // 两套版式各占一个页面（2026-12-01 第二次改）：
        //   整合厅页——**逐行照抄 Prism 原版**：QVBoxLayout，头像 Expanding 按栏宽铺开（iconSize 高 80），
        //             名称在下面、居中、原始字号。不叠任何网格技巧，故与上游逐像素一致；
        //   地图厅页——84px 头像在左，右侧「名称 / 别名」各自成行、两行贴合、整块垂直居中。
        // 头像/名称/别名是**同一批控件**，切厅时在两套布局之间搬（不重建，改名与图标状态只有一份）。
        m_infoWidget = new QWidget(this);
        m_infoWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        m_infoHostLayout = new QVBoxLayout(m_infoWidget);
        m_infoHostLayout->setContentsMargins(0, 0, 0, 0);
        m_infoHostLayout->setSpacing(0);

        m_changeIconButton = new QToolButton(m_infoWidget);
        m_changeIconButton->setObjectName(QStringLiteral("changeIconButton"));
        m_changeIconButton->setAutoRaise(true);
        updateInstanceToolIcon("default");
        connect(m_changeIconButton, &QToolButton::clicked, this, &MainWindow::on_actionChangeInstIcon_triggered);

        m_nameLabel = new EditableLabel(m_infoWidget);
        m_nameLabel->setObjectName(QStringLiteral("nameLabel"));
        m_nameLabel->setText(tr("No Instance Selected"));
        connect(m_nameLabel, &EditableLabel::textChanged, this, [this](const QString& newName) {
            if (m_selectedInstance == nullptr) {
                return;
            }
            auto* instances = APPLICATION->instances();
            const auto oldName = m_selectedInstance->name();
            const bool ok = instances->setData(instances->index(instances->getInstIndex(m_selectedInstance)), newName, Qt::EditRole);
            if (!ok) {
                m_nameLabel->setText(m_selectedInstance->name());
                applyInstanceBarStyle(m_instanceBarMapMode);  // setText 会把段对齐打回左
                return;
            }

            handleInstanceRename(oldName, m_selectedInstance->name());
            m_nameLabel->setText(m_selectedInstance->name());
            applyInstanceBarStyle(m_instanceBarMapMode);
        });

        // 别名由 MapInstanceBar 从 notes.json 读出来（见 instanceChanged），这里只负责显示。
        // 只有地图厅的卡片形态才用它；整合厅永远是隐藏的（Prism 原版没有这一行）。
        m_aliasLabel = new QLabel(m_infoWidget);
        m_aliasLabel->setObjectName(QStringLiteral("aliasLabel"));
        m_aliasLabel->setEnabled(false);
        m_aliasLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_aliasLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_aliasLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_aliasLabel->setVisible(false);

        // 放大倍率以"原始字号"为基准算，切厅时才能回到 1.0×，而不是在上一次的结果上再乘
        m_baseNameFont = m_nameLabel->font();
        m_baseAliasFont = m_aliasLabel->font();

        // 整合厅页：Prism 原版的 QVBoxLayout（头像在上、名称在下，别的一个都不加）
        m_prismInfoPage = new QWidget(m_infoWidget);
        m_prismInfoLayout = new QVBoxLayout(m_prismInfoPage);
        m_prismInfoLayout->setContentsMargins(2, 0, 2, 0);
        m_prismInfoLayout->addWidget(m_changeIconButton);
        m_prismInfoLayout->addWidget(m_nameLabel);
        m_infoHostLayout->addWidget(m_prismInfoPage);

        // 地图厅页：头像在左，右侧一列「名称 + 别名」；列内上下各一个 stretch，
        // 让两行贴在一起并整体垂直居中（2026-12-01 截图：两行被拉开）
        m_mapInfoPage = new QWidget(m_infoWidget);
        m_mapInfoLayout = new QHBoxLayout(m_mapInfoPage);
        m_mapInfoLayout->setContentsMargins(2, 0, 2, 0);
        m_mapInfoLayout->setSpacing(8);
        m_mapInfoLayout->addWidget(m_changeIconButton, 0, Qt::AlignVCenter);
        m_nameColumnLayout = new QVBoxLayout();
        m_nameColumnLayout->setContentsMargins(0, 0, 0, 0);
        m_nameColumnLayout->setSpacing(2);
        m_nameColumnLayout->addStretch(1);
        m_nameColumnLayout->addWidget(m_nameLabel);
        m_nameColumnLayout->addWidget(m_aliasLabel);
        m_nameColumnLayout->addStretch(1);
        m_mapInfoLayout->addLayout(m_nameColumnLayout, 1);
        m_infoHostLayout->addWidget(m_mapInfoPage);
        m_mapInfoPage->setVisible(false);

        m_instanceInfoWidget = ui->instanceToolBar->insertWidgetBefore(ui->actionLaunchInstance, m_infoWidget);
        Q_ASSERT(m_instanceInfoWidget != nullptr);

        // ── 地图卡片：插在实例头像与启动按钮之间。
        // 选中的是地图实例（或至少有一个人存档的实例）时才显示，其余情况整块隐藏，
        // 原生操作栏完全不受影响（docs/atlas 的「融入而非另起炉灶」形态）。
        m_mapBar = new maps::MapInstanceBar(this);
        // 启动 20 秒后（等界面、实例列表都稳下来）再看要不要更新大厅数据
        QTimer::singleShot(20000, this, &MainWindow::maybeUpdateHallLibrary);
        m_mapBar->setVisible(false);
        m_mapBarAction = ui->instanceToolBar->insertWidgetBefore(ui->actionLaunchInstance, m_mapBar);
        Q_ASSERT(m_mapBarAction != nullptr);
        // 显隐一律走 QWidgetAction（见 instanceChanged 里的注释）
        if (m_mapBarAction != nullptr)
            m_mapBarAction->setVisible(false);
        connect(m_mapBar, &maps::MapInstanceBar::launchRequested, this, &MainWindow::launchMapInstance);
        connect(m_mapBar, &maps::MapInstanceBar::reinstallRequested, this, [this](const QString& id) {
            if (auto* instance = APPLICATION->instances()->getInstanceById(id))
                reinstallInstance(instance);
        });

        m_instanceToolBarTopSeparator = ui->instanceToolBar->insertSeparator(ui->actionLaunchInstance);

        // 「编辑」在整合厅排到最上面（地图厅由卡片接管，原生那条由 instanceChanged 隐藏），
        // 按钮文字也从「Edit...」改成「编辑实例」，与卡片里的叫法一致；菜单项仍是原文案。
        ui->instanceToolBar->moveEntryToFront(ui->actionEditInstance);
        ui->instanceToolBar->setEntryText(ui->actionEditInstance, tr("编辑实例"));
    }

    // 侧栏底部只留日常动作：启动/重新安装、结束进程、改变分组、归档实例、实例文件夹；
    // 导出 / 复制 / 创建快捷方式照 Prism 原样留在工具栏里，**不再另加「更多…」**。
    //
    // 为什么删掉那个按钮（2026-12-02 维护者要求）：QToolBar 自带溢出处理 —— 高度不够时
    // 底部会出现一个小箭头（扩展按钮），点开就是放不下的那几项。再叠一条自制的「更多…」等于
    // 两套入口做同一件事，而且那条按钮平时也占一行，把卡片里的内容往下顶。
    // 现在把动作全部交还给工具栏，放得下就平铺，放不下就由 Qt 收进扩展按钮。

    // 启动时没有选中实例，先摆成 Prism 原版；选中地图实例后由 instanceChanged 切成卡片形态
    applyInstanceBarStyle(false);

    // set the menu for the folders help, accounts, and export tool buttons
    {
        auto foldersMenuButton = dynamic_cast<QToolButton*>(ui->mainToolBar->widgetForAction(ui->actionFoldersButton));
        ui->actionFoldersButton->setMenu(ui->foldersMenu);
        foldersMenuButton->setPopupMode(QToolButton::InstantPopup);

        helpMenuButton = dynamic_cast<QToolButton*>(ui->mainToolBar->widgetForAction(ui->actionHelpButton));
        ui->actionHelpButton->setMenu(new QMenu(this));
        ui->actionHelpButton->menu()->addActions(ui->helpMenu->actions());
        ui->actionHelpButton->menu()->removeAction(ui->actionCheckUpdate);
        helpMenuButton->setPopupMode(QToolButton::InstantPopup);

        auto accountMenuButton = dynamic_cast<QToolButton*>(ui->mainToolBar->widgetForAction(ui->actionAccountsButton));
        accountMenuButton->setPopupMode(QToolButton::InstantPopup);

        auto exportInstanceMenu = new QMenu(this);
        exportInstanceMenu->addAction(ui->actionExportInstanceZip);
        exportInstanceMenu->addAction(ui->actionExportInstanceMrPack);
        exportInstanceMenu->addAction(ui->actionExportInstanceFlamePack);
        ui->actionExportInstance->setMenu(exportInstanceMenu);
    }

    // hide, disable and show stuff
    {
        ui->actionReportBug->setVisible(!BuildConfig.BUG_TRACKER_URL.isEmpty());
        ui->actionMATRIX->setVisible(!BuildConfig.MATRIX_URL.isEmpty());
        ui->actionDISCORD->setVisible(!BuildConfig.DISCORD_URL.isEmpty());
        ui->actionREDDIT->setVisible(!BuildConfig.SUBREDDIT_URL.isEmpty());
        // 「帮助」整条指向上游 wiki；没有自己的文档站时留空，菜单项与工具栏入口一起藏起来
        ui->actionOpenWiki->setVisible(!BuildConfig.WIKI_URL.isEmpty());

        /**
         * 「检查更新」两种情况下都要能点：
         *   · 有 updater（`Launcher_BUILD_UPDATER=YES`）—— 走 Qt 更新器；
         *   · 没有 updater（0.1.0 的便携包就是这样）—— 打开本仓库的 Releases 页，玩家自己下新包。
         *
         * 原来只有 `setVisible(updaterEnabled())`：没 updater 时入口**整个消失**，首版有 bug
         * 玩家只能靠口碑找新包（[07 §2](07-发布清单.md) 阻断项 #2）。
         *
         * 为什么不接自更新：便携包没有安装器、也没有代码签名，自动替换 exe 只会让 SmartScreen
         * 的提示更可疑；多花一次点击换"不会自己把启动器换成坏版本"。
         */
        ui->actionCheckUpdate->setVisible(APPLICATION->updaterEnabled() || !BuildConfig.LAUNCHER_GIT.isEmpty());
        if (!APPLICATION->updaterEnabled() && !BuildConfig.LAUNCHER_GIT.isEmpty()) {
            ui->actionCheckUpdate->setToolTip(tr("打开 Releases 页，下载最新版本的便携包"));
        }

#ifndef Q_OS_MAC
        ui->actionAddToPATH->setVisible(false);
#endif

        // disabled until we have an instance selected
        ui->instanceToolBar->setEnabled(false);
        setInstanceActionsEnabled(false);

        // add a close button at the end of the main toolbar when running on gamescope / steam deck
        // this is only needed on gamescope because it defaults to an X11/XWayland session and
        // does not implement decorations
        if (qgetenv("XDG_CURRENT_DESKTOP") == "gamescope") {
            ui->mainToolBar->addAction(ui->actionCloseWindow);
        }

        ui->actionViewJavaFolder->setEnabled(BuildConfig.JAVA_DOWNLOADER_ENABLED);
    }

    {  // logs viewing
        connect(ui->actionViewLog, &QAction::triggered, this, [] { APPLICATION->showLogWindow(); });
    }

    // add the toolbar toggles to the view menu
    ui->viewMenu->addAction(ui->instanceToolBar->toggleViewAction());

    updateThemeMenu();
    updateMainToolBar();
    // OSX magic.
    setUnifiedTitleAndToolBarOnMac(true);

    // Global shortcuts
    {
        // you can't set QKeySequence::StandardKey shortcuts in qt designer >:(
        ui->actionAddInstance->setShortcut(QKeySequence::New);
        ui->actionSettings->setShortcut(QKeySequence::Preferences);
        ui->actionUndoTrashInstance->setShortcut(QKeySequence::Undo);
        ui->actionDeleteInstance->setShortcuts({ QKeySequence(tr("Backspace")), QKeySequence::Delete });
        // 行为已改成「先归档、删除要二级确认」，文案也跟着改，避免"点删除却弹出归档"
        ui->actionDeleteInstance->setText(tr("归档实例…"));
        ui->actionDeleteInstance->setToolTip(tr("归档（默认）或彻底删除选中的项目"));
        ui->actionCloseWindow->setShortcut(QKeySequence::Close);
        connect(ui->actionCloseWindow, &QAction::triggered, APPLICATION, &Application::closeCurrentWindow);

        // FIXME: This is kinda weird. and bad. We need some kind of managed shutdown.
        auto q = new QShortcut(QKeySequence::Quit, this);
        connect(q, &QShortcut::activated, APPLICATION, &Application::quit);
    }

    // Konami Code
    {
        secretEventFilter = new KonamiCode(this);
        connect(secretEventFilter, &KonamiCode::triggered, this, &MainWindow::konamiTriggered);
    }

    // 新闻栏整条隐藏。
    //
    // 它显示的是上游（Prism Launcher）RSS 的最新一条标题，例如
    // 「Prism Launcher Release 11.1.1, now available」——那是别人的版本公告，
    // 点进去也是 prismlauncher.org。Atlas 不是 Prism 的一个发行版，这条不该出现，
    // 所以既不请求 RSS，也不再创建 newsLabel（连"更多新闻"一起收掉）。
    // 控件本身留在 .ui 里不动：删掉它要改 ui 文件与 viewMenu，收益只有几行代码。
    ui->newsToolBar->setVisible(false);
    ui->actionMoreNews->setVisible(false);

    // Create the instance list widgets —— 两个厅，共享同一个实例列表源模型
    {
        m_hallStack = new QStackedWidget(ui->centralWidget);
        buildHall(maps::Hall::Maps);
        buildHall(maps::Hall::Packs);
        for (auto& hall : m_halls)
            m_hallStack->addWidget(hall.page);

        // 先指向地图厅；真正停在哪个厅由 ctor 末尾的 applyHall() 决定（读设置）
        view = m_halls[maps::hallIndex(maps::Hall::Maps)].view;
        proxymodel = m_halls[maps::hallIndex(maps::Hall::Maps)].proxy;

        ui->horizontalLayout->addWidget(m_hallStack);
    }
    // The cat background
    {
        // set the cat action priority here so you can still see the action in qt designer
        ui->actionCAT->setPriority(QAction::LowPriority);
        updateCatState();
        connect(ui->actionCAT, &QAction::toggled, this, &MainWindow::onCatToggled);
        connect(APPLICATION, &Application::currentCatChanged, this, &MainWindow::onCatChanged);
    }

    // Togglable status bar
    {
        bool statusBarVisible = APPLICATION->settings()->get("StatusBarVisible").toBool();
        ui->actionToggleStatusBar->setChecked(statusBarVisible);
        connect(ui->actionToggleStatusBar, &QAction::toggled, this, &MainWindow::setStatusBarVisibility);
        setStatusBarVisibility(statusBarVisible);
    }

    // Lock toolbars
    {
        bool toolbarsLocked = APPLICATION->settings()->get("ToolbarsLocked").toBool();
        ui->actionLockToolbars->setChecked(toolbarsLocked);
        connect(ui->actionLockToolbars, &QAction::toggled, this, &MainWindow::lockToolbars);
        lockToolbars(toolbarsLocked);
    }
    // start instance when double-clicked
    connect(view, &InstanceView::activated, this, &MainWindow::instanceActivated);

    // track the selection -- update the instance toolbar
    connect(view->selectionModel(), &QItemSelectionModel::currentChanged, this, &MainWindow::instanceChanged);

    // track icon changes and update the toolbar!
    connect(APPLICATION->icons(), &IconList::iconUpdated, this, &MainWindow::iconUpdated);

    // handle newly added instances
    connect(APPLICATION->instances(), &InstanceList::instanceSelectRequest, this, &MainWindow::instanceSelectRequest);

    /**
     * 总游戏时长要跟着实例走，而不是跟着"谁被选中"走。
     *
     * `BaseInstance::setMinecraftRunning(false)` 写完 `totalTimePlayed` 会 `emit propertiesChanged()`
     * （`BaseInstance.cpp:319`），经 `InstanceList::propertiesChanged()` 变成模型的 `dataChanged`。
     * 原来是靠"选中实例 / 关设置页"顺手刷一次，所以**玩完退出游戏回到启动器，那个数还是启动前的**
     * ——玩家眼里就是"统计不更新"。增删实例同理。
     *
     * 代价是每次 `dataChanged` 都重算一遍（本机 17 个实例，只读内存里的设置对象）。
     */
    connect(APPLICATION->instances(), &QAbstractItemModel::dataChanged, this, [this] { updateStatusCenter(); });
    connect(APPLICATION->instances(), &InstanceList::instancesChanged, this, &MainWindow::updateStatusCenter);

    // When the global settings page closes, we want to know about it and update our state
    connect(APPLICATION, &Application::globalSettingsApplied, this, &MainWindow::globalSettingsClosed);

    m_statusLeft = new QLabel(tr("No instance selected"), this);
    m_statusCenter = new QLabel(tr("Total playtime: 0s"), this);
    statusBar()->addPermanentWidget(m_statusLeft, 1);
    statusBar()->addPermanentWidget(m_statusCenter, 0);

    // ── 地图启动器：导入 / 设置 / 大厅，全部在代码里加，不动 .ui ──
    {
        auto* importMapAction = new QAction(tr("导入地图…"), this);
        importMapAction->setObjectName(QStringLiteral("actionImportMap"));
        connect(importMapAction, &QAction::triggered, this, &MainWindow::chooseMapArchive);
        ui->fileMenu->addAction(importMapAction);

        auto* mapSettingsAction = new QAction(tr("地图设置…"), this);
        mapSettingsAction->setObjectName(QStringLiteral("actionMapSettings"));
        // 地图设置已经并进设置页（全局「地图」页 / 实例「设置 → 地图」页签），
        // 这里只负责把用户带到那一页，别再维护第二份 UI。
        connect(mapSettingsAction, &QAction::triggered, this,
                [this] { APPLICATION->ShowGlobalSettings(this, QStringLiteral("map-settings")); });
        ui->fileMenu->addAction(mapSettingsAction);

        auto* galleryWindowAction = new QAction(tr("地图画廊（新窗口）"), this);
        galleryWindowAction->setObjectName(QStringLiteral("actionMapGalleryWindow"));
        connect(galleryWindowAction, &QAction::triggered, this, &MainWindow::openMapGallery);
        ui->viewMenu->addAction(galleryWindowAction);

        // 大厅：发现地图的唯一入口。**卡片大厅（MapHallPage）是唯一形态** ——
        // 旧的表格版 HallDialog 已于 2026-12-04 下线（整改 T11 第一批）：
        // 这里直接把「新建实例」对话框开到 CTM 地图页，看得见也导得进来。
        auto* hallAction = new QAction(tr("地图大厅…"), this);
        hallAction->setObjectName(QStringLiteral("actionMapHall"));
        connect(hallAction, &QAction::triggered, this, [this] { addInstanceViaPage(QStringLiteral("ctmmaps")); });
        ui->viewMenu->addAction(hallAction);
    }

    // ── 「添加实例」下拉：常用来源直达 + 地图大厅 ──
    {
        auto* addInstanceMenu = new QMenu(this);
        addInstanceMenu->addAction(tr("自定义…"), this, [this] { addInstanceViaPage(QStringLiteral("vanilla")); });
        addInstanceMenu->addAction(tr("Modrinth…"), this, [this] { addInstanceViaPage(QStringLiteral("modrinth")); });
        addInstanceMenu->addAction(tr("CurseForge…"), this, [this] { addInstanceViaPage(QStringLiteral("flame")); });
        addInstanceMenu->addAction(tr("本地导入…"), this, [this] { addInstanceViaPage(QStringLiteral("import")); });
        addInstanceMenu->addSeparator();
        addInstanceMenu->addAction(tr("CTMMaps…"), this, [this] { addInstanceViaPage(QStringLiteral("ctmmaps")); });
        ui->actionAddInstance->setMenu(addInstanceMenu);
    }

    // Add "manage accounts" button, right align
    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui->mainToolBar->insertWidget(ui->actionAccountsButton, spacer);

    // ── 两个厅的切换器：工具栏右侧、账号左边（插在弹性空白之后）
    {
        m_hallTabs = new maps::InstanceHallTabs(ui->mainToolBar);
        m_hallTabs->setObjectName(QStringLiteral("instanceHallTabs"));
        m_hallTabs->setToolTip(tr("地图厅只显示地图实例，整合厅只显示整合包等普通实例"));
        m_hallTabsAction = ui->mainToolBar->insertWidget(ui->actionAccountsButton, m_hallTabs);
        connect(m_hallTabs, &maps::InstanceHallTabs::hallChanged, this, &MainWindow::setActiveHall);

        // 与账号之间留一点间距，免得两个控件贴在一起
        auto* hallGap = new QWidget(ui->mainToolBar);
        hallGap->setFixedWidth(6);
        m_hallGapAction = ui->mainToolBar->insertWidget(ui->actionAccountsButton, hallGap);

        // 菜单里也留两个入口：工具栏被藏掉（"用菜单栏代替工具栏"）时还能切厅，
        // 平时用户也能在菜单里发现。
        //
        // **故意不给快捷键**：Ctrl+1…Ctrl+9 在账号菜单里已经占给"切换账号"了
        // （见本文件 `updateAccounts` 段），两边同时挂 Ctrl+1 / Ctrl+2 会变成
        // ambiguous shortcut —— Qt 不报错，只是永远有一边按不动。2026-11-29
        // 维护者实测就是账号赢了、切厅没反应。
        auto* mapsHallAction = new QAction(tr("地图厅"), this);
        connect(mapsHallAction, &QAction::triggered, this, [this] { setActiveHall(maps::Hall::Maps); });
        ui->viewMenu->addAction(mapsHallAction);

        auto* packsHallAction = new QAction(tr("整合厅"), this);
        connect(packsHallAction, &QAction::triggered, this, [this] { setActiveHall(maps::Hall::Packs); });
        ui->viewMenu->addAction(packsHallAction);
    }

    // ── 分厅：读设置、跟着实例增删重新过滤、决定初始停在哪个厅 ──
    //     必须放在切换器创建之后（要回填计数与当前段），也在状态栏标签之后
    //     （applyHall 会清一遍选中界面，那两个标签必须已存在）。
    {
        auto* instances = APPLICATION->instances();
        // 只更新计数与空态页。**不要**在这里重算过滤：
        //   · 插入的行由 QSortFilterProxyModel 自己走一遍 filterAcceptsRow（map.json 在实例
        //     提交前就写好了，所以插入那一刻就判得对）；删除的行它也会自己摘掉；
        //   · 每次 invalidateFilter 都会让两个厅各重排一遍网格，`sort(0)` 还会再触发一次
        //     layoutChanged —— 两个厅加起来是这条路径上最贵的事（2026-11-28 实测卡顿来源）。
        connect(instances, &QAbstractItemModel::rowsInserted, this, &MainWindow::updateHallCounts);
        connect(instances, &QAbstractItemModel::rowsRemoved, this, &MainWindow::updateHallCounts);
        connect(instances, &QAbstractItemModel::modelReset, this, &MainWindow::updateHallCounts);

        applyHallSeparation(APPLICATION->settings()->get("SeparateInstanceHalls").toBool());
        // 先把 m_activeHall 设成另一厅，保证下面的 applyHall() 一定会跑（它会换页、回填工具栏）
        m_activeHall = maps::Hall::Packs;
        applyHall(static_cast<maps::Hall>(qBound(0, APPLICATION->settings()->get("InstanceHall").toInt(), 1)), false);

        // 视图菜单里的「排序方式」：作用于当前厅，两厅各记一份（04 P2 #42 ④）
        buildHallSortMenu();
        // 记下启动时的归属快照；之后靠窗口重新获得焦点来发现 map.json 的外部增删
        m_hallFingerprint = hallMembershipFingerprint();
    }

    // Use undocumented property... https://stackoverflow.com/questions/7121718/create-a-scrollbar-in-a-submenu-qt
    ui->accountsMenu->setStyleSheet("QMenu { menu-scrollable: 1; }");

    repopulateAccountsMenu();

    // Update the menu when the active account changes.
    // Shouldn't have to use lambdas here like this, but if I don't, the compiler throws a fit.
    // Template hell sucks...
    connect(APPLICATION->accounts(), &AccountList::defaultAccountChanged, this, [this] { defaultAccountChanged(); });
    connect(APPLICATION->accounts(), &AccountList::listActivityChanged, this, [this] { defaultAccountChanged(); });
    connect(APPLICATION->accounts(), &AccountList::listChanged, this, [this] { defaultAccountChanged(); });

    // Show initial account
    defaultAccountChanged();

    // TODO: refresh accounts here?
    // auto accounts = APPLICATION->accounts();

    /**
     * 「检查更新」的信号**必须无条件接上**。
     *
     * 原来这条 connect 写在 `if (updaterEnabled())` 里面：没有 updater 的包里按钮是显示的
     * （见上面 `setVisible`），但没人接它的 triggered —— 点下去什么都不发生，也不报错。
     * 现在两种情况都由 `checkForUpdates()` 自己分派：有 updater 走更新器，没有就开 Releases 页。
     */
    connect(ui->actionCheckUpdate, &QAction::triggered, this, &MainWindow::checkForUpdates);

    if (APPLICATION->updaterEnabled()) {
        bool updatesAllowed = APPLICATION->updatesAreAllowed();
        updatesAllowedChanged(updatesAllowed);

        // set up the updater object.
        auto updater = APPLICATION->updater();

        if (updater) {
            connect(updater, &ExternalUpdater::canCheckForUpdatesChanged, this, &MainWindow::updatesAllowedChanged);
        }
    }

    connect(ui->actionUndoTrashInstance, &QAction::triggered, this, &MainWindow::undoTrashInstance);

    setSelectedInstanceById(APPLICATION->settings()->get("SelectedInstance").toString());

    // removing this looks stupid
    view->setFocus();

    retranslateUi();

#ifndef NDEBUG
    // 调试用（后续删除）：PRISM_DEBUG_DOWNLOAD_ALL=1 启动即打开"下载全部正式版资源"并开始，
    // 免得在没有鼠标的环境里点不到设置页里那个按钮。
    if (qEnvironmentVariableIsSet("PRISM_DEBUG_DOWNLOAD_ALL")) {
        auto* dialog = new DownloadAllVersionsDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
    }
#endif
}

// macOS always has a native menu bar, so these fixes are not applicable
// Other systems may or may not have a native menu bar (most do not - it seems like only Ubuntu Unity does)
#ifndef Q_OS_MAC
void MainWindow::keyReleaseEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Alt && !APPLICATION->settings()->get("MenuBarInsteadOfToolBar").toBool())
        ui->menuBar->setVisible(!ui->menuBar->isVisible());
    else
        QMainWindow::keyReleaseEvent(event);
}
#endif

void MainWindow::retranslateUi()
{
    if (m_selectedInstance) {
        m_statusLeft->setText(m_selectedInstance->getStatusbarDescription());
    } else {
        m_statusLeft->setText(tr("No instance selected"));
        m_nameLabel->setText(tr("No Instance Selected"));
    }

    ui->retranslateUi(this);

    // 上游的文案是「删除实例」，这里的实际行为是「归档实例…」（默认归档）
    ui->actionDeleteInstance->setText(tr("归档实例…"));
    ui->actionDeleteInstance->setToolTip(tr("归档（默认）或彻底删除选中的项目"));

    MinecraftAccountPtr defaultAccount = APPLICATION->accounts()->defaultAccount();
    if (defaultAccount) {
        auto profileLabel = profileInUseFilter(defaultAccount->displayName(), defaultAccount->isInUse());
        ui->actionAccountsButton->setText(profileLabel);
    }

    m_changeIconButton->setToolTip(ui->actionChangeInstIcon->toolTip());

    // replace the %1 with the launcher display name in some actions
    if (helpMenuButton->toolTip().contains("%1"))
        helpMenuButton->setToolTip(helpMenuButton->toolTip().arg(BuildConfig.LAUNCHER_DISPLAYNAME));

    for (auto action : ui->helpMenu->actions()) {
        if (action->text().contains("%1"))
            action->setText(action->text().arg(BuildConfig.LAUNCHER_DISPLAYNAME));
        if (action->toolTip().contains("%1"))
            action->setToolTip(action->toolTip().arg(BuildConfig.LAUNCHER_DISPLAYNAME));
    }
}

MainWindow::~MainWindow() {}

QMenu* MainWindow::createPopupMenu()
{
    QMenu* filteredMenu = QMainWindow::createPopupMenu();
    filteredMenu->removeAction(ui->mainToolBar->toggleViewAction());

    filteredMenu->addAction(ui->actionToggleStatusBar);
    filteredMenu->addAction(ui->actionLockToolbars);

    return filteredMenu;
}
void MainWindow::setStatusBarVisibility(bool state)
{
    statusBar()->setVisible(state);
    APPLICATION->settings()->set("StatusBarVisible", state);
}
void MainWindow::lockToolbars(bool state)
{
    ui->mainToolBar->setMovable(!state);
    ui->instanceToolBar->setMovable(!state);
    ui->newsToolBar->setMovable(!state);
    APPLICATION->settings()->set("ToolbarsLocked", state);
}

void MainWindow::konamiTriggered()
{
    QString gradient =
        " stop:0 rgba(125, 0, 0, 255), stop:0.166 rgba(125, 125, 0, 255), stop:0.333 rgba(0, 125, 0, 255), stop:0.5 rgba(0, 125, 125, "
        "255), stop:0.666 rgba(0, 0, 125, 255), stop:0.833 rgba(125, 0, 125, 255), stop:1 rgba(125, 0, 0, 255));";
    QString stylesheet = "background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:0," + gradient;
    if (ui->mainToolBar->styleSheet() == stylesheet) {
        ui->mainToolBar->setStyleSheet("");
        ui->instanceToolBar->setStyleSheet("");
        ui->centralWidget->setStyleSheet("");
        ui->newsToolBar->setStyleSheet("");
        ui->statusBar->setStyleSheet("");
        qDebug() << "Super Secret Mode DEACTIVATED!";
    } else {
        ui->mainToolBar->setStyleSheet(stylesheet);
        ui->instanceToolBar->setStyleSheet("background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:0, y2:1," + gradient);
        ui->centralWidget->setStyleSheet("background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:1," + gradient);
        ui->newsToolBar->setStyleSheet(stylesheet);
        ui->statusBar->setStyleSheet(stylesheet);
        qDebug() << "Super Secret Mode ACTIVATED!";
    }
}

void MainWindow::showInstanceContextMenu(const QPoint& pos)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setToolTipsVisible(true);  // 图标子菜单里的几条说明只在 tooltip 里写，菜单本身保持短
    QList<QAction*> actions;

    auto* actionSep = new QAction("", menu);
    actionSep->setSeparator(true);

    bool onInstance = view->indexAt(pos).isValid();
    if (onInstance) {
        // reuse the file menu actions
        actions = ui->fileMenu->actions();

        // remove the add instance action, launcher settings action and close action
        actions.removeFirst();
        actions.removeLast();
        actions.removeLast();

        actions.prepend(ui->actionRenameInstance);

        // 「删除实例」不再直接出现在右键菜单里：统一收进「归档实例…」，
        // 默认归档、删除在二级确认。Delete 键走同一个入口（见 on_actionDeleteInstance_triggered）。
        actions.removeOne(ui->actionDeleteInstance);
        // 右键实例菜单不显示「关闭窗口」；将「归档实例…」放到菜单最底部并沿用其图标。
        actions.removeOne(ui->actionCloseWindow);

        auto* actionCleanup = new QAction(ui->actionCloseWindow->icon(), tr("归档实例…"), menu);
        const bool archived = m_selectedInstance != nullptr && maps::archive::isArchived(m_selectedInstance->instanceRoot());
        actionCleanup->setText(archived ? tr("删除项目…") : tr("归档实例…"));
        connect(actionCleanup, &QAction::triggered, this, &MainWindow::cleanupSelectedInstance);
        actions.append(actionCleanup);

        if (archived) {
            auto* actionReinstall = new QAction(tr("重新安装…"), menu);
            connect(actionReinstall, &QAction::triggered, this, [this] {
                if (m_selectedInstance != nullptr)
                    reinstallInstance(m_selectedInstance);
            });
            actions.insert(2, actionReinstall);
        }

        if (m_selectedInstance != nullptr &&
            !QFileInfo::exists(FS::PathCombine(m_selectedInstance->instanceRoot(), QStringLiteral("map.json"))) &&
            !m_selectedInstance->isManagedPack()) {
            auto* actionUpdateLocalPack = new QAction(tr("从压缩包更新整合包…"), menu);
            connect(actionUpdateLocalPack, &QAction::triggered, this, [this] {
                if (m_selectedInstance != nullptr)
                    updateLocalPackInstance(m_selectedInstance);
            });
            actions.insert(archived ? 3 : 2, actionUpdateLocalPack);
        }

        // 「更改图标」收成子菜单：挑图标 / 获取图标（四个来源）/ 外轮廓（每个实例一份）
        auto* iconMenu = new QMenu(tr("更改图标"), menu);
        iconMenu->setIcon(ui->actionChangeInstIcon->icon());

        auto* actionPickIcon = iconMenu->addAction(ui->actionChangeInstIcon->icon(), tr("选择图标…"));
        actionPickIcon->setToolTip(ui->actionChangeInstIcon->toolTip());
        connect(actionPickIcon, &QAction::triggered, this, &MainWindow::on_actionChangeInstIcon_triggered);

        iconMenu->addSeparator();

        // ── 获取图标：地图实例走"大厅 / 本地地图"，普通实例走"网络 / 本地整合包"
        auto* fetchMenu = iconMenu->addMenu(tr("获取图标"));
        const QString root = m_selectedInstance->instanceRoot();
        const bool isMap = QFileInfo::exists(FS::PathCombine(root, QStringLiteral("map.json")));
        const bool hasHallLink = isMap && !maps::hallCoverUrl(m_selectedInstance).isEmpty();

        auto* actionCtmmaps = fetchMenu->addAction(tr("从 CTMMaps 获取"));
        actionCtmmaps->setEnabled(hasHallLink);
        actionCtmmaps->setToolTip(hasHallLink ? tr("用这张图在 CTMMaps 大厅里的封面")
                                              : tr("这个实例还没关联到 CTMMaps 上的地图"));
        connect(actionCtmmaps, &QAction::triggered, this, &MainWindow::fetchIconFromCtmmaps);

        auto* actionLocalMap = fetchMenu->addAction(tr("从本地地图获取"));
        actionLocalMap->setEnabled(isMap);
        actionLocalMap->setToolTip(isMap ? tr("从存档或地图归档里的 icon.png 取一张")
                                         : tr("只对地图实例有效"));
        connect(actionLocalMap, &QAction::triggered, this, &MainWindow::fetchIconFromLocalMap);

        fetchMenu->addSeparator();

        auto* actionNetwork = fetchMenu->addAction(tr("从 CurseForge / Modrinth 获取"));
        actionNetwork->setToolTip(tr("按已关联的工程，或按实例名搜索，抓一张官方图标"));
        connect(actionNetwork, &QAction::triggered, this, &MainWindow::on_actionFetchInstanceIcon_triggered);

        auto* actionLocalPack = fetchMenu->addAction(tr("从本地整合包获取"));
        actionLocalPack->setToolTip(tr("用实例里本来就有的 icon.png，不出网"));
        connect(actionLocalPack, &QAction::triggered, this, &MainWindow::fetchIconFromLocalPack);

        iconMenu->addSeparator();

        // ── 外轮廓：每个实例一份，`iconOutline` 写进 instance.cfg
        auto* bezelMenu = iconMenu->addMenu(tr("外轮廓"));
        auto* bezelGroup = new QActionGroup(bezelMenu);
        bezelGroup->setExclusive(true);
        const QString currentOutline = m_selectedInstance->iconOutline();
        struct BezelChoice {
            const char* label;
            const char* tip;
            const char* value;
        };
        const BezelChoice bezelChoices[] = {
            { QT_TR_NOOP("跟随默认"), QT_TR_NOOP("用「设置 → 外观」里选的那一种"), "default" },
            { QT_TR_NOOP("无"), QT_TR_NOOP("铺满的图标直接顶边显示，不加边"), "none" },
            { QT_TR_NOOP("既定配色"), QT_TR_NOOP("外圈深、内圈浅的固定细边"), "neutral" },
            { QT_TR_NOOP("跟随边缘色"), QT_TR_NOOP("取图标外圈一圈的平均色，压暗当外线、提亮当内线"), "edge" },
        };
        for (const auto& choice : bezelChoices) {
            const QString value = QString::fromLatin1(choice.value);
            auto* action = bezelMenu->addAction(tr(choice.label));
            action->setCheckable(true);
            action->setToolTip(tr(choice.tip));
            const bool storedDefault = currentOutline.isEmpty() || currentOutline == QLatin1String("default");
            action->setChecked(value == QLatin1String("default") ? storedDefault : currentOutline == value);
            bezelGroup->addAction(action);
            connect(action, &QAction::triggered, this, [this, value] {
                if (!m_selectedInstance)
                    return;
                m_selectedInstance->setIconOutline(value);
                view->update();
                updateInstanceToolIcon(m_currentInstIcon);
            });
        }

        actions.insert(1, iconMenu->menuAction());

        // add header
        actions.prepend(actionSep);
        auto* actionVoid = new QAction(m_selectedInstance->name(), menu);
        actionVoid->setEnabled(false);
        actions.prepend(actionVoid);
    } else {
        auto group = view->groupNameAt(pos);

        auto* actionVoid = new QAction(group.isNull() ? BuildConfig.LAUNCHER_DISPLAYNAME : group, menu);
        actionVoid->setEnabled(false);

        auto* actionCreateInstance = new QAction(tr("&Create instance"), menu);
        actionCreateInstance->setToolTip(ui->actionAddInstance->toolTip());
        if (!group.isNull()) {
            QVariantMap instanceActionData;
            instanceActionData["group"] = group;
            actionCreateInstance->setData(instanceActionData);
        }

        connect(actionCreateInstance, &QAction::triggered, this, &MainWindow::on_actionAddInstance_triggered);

        actions.prepend(actionSep);
        actions.prepend(actionVoid);
        actions.append(actionCreateInstance);
        if (!group.isNull()) {
            auto* actionDeleteGroup = new QAction(tr("&Delete group"), menu);
            connect(actionDeleteGroup, &QAction::triggered, this, [this, group] { deleteGroup(group); });
            actions.append(actionDeleteGroup);

            auto* actionRenameGroup = new QAction(tr("&Rename group"), menu);
            connect(actionRenameGroup, &QAction::triggered, this, [this, group] { renameGroup(group); });
            actions.append(actionRenameGroup);
        }
    }
    menu->addActions(actions);
    menu->popup(view->mapToGlobal(pos));
}

void MainWindow::updateMainToolBar()
{
    ui->menuBar->setVisible(APPLICATION->settings()->get("MenuBarInsteadOfToolBar").toBool());
    ui->mainToolBar->setVisible(ui->menuBar->isNativeMenuBar() || !APPLICATION->settings()->get("MenuBarInsteadOfToolBar").toBool());
}

void MainWindow::updateLaunchButton()
{
    QMenu* launchMenu = ui->actionLaunchInstance->menu();
    if (launchMenu)
        launchMenu->clear();
    else
        launchMenu = new QMenu(this);
    if (m_selectedInstance)
        m_selectedInstance->populateLaunchMenu(launchMenu);
    ui->actionLaunchInstance->setMenu(launchMenu);
}

void MainWindow::updateThemeMenu()
{
    QMenu* themeMenu = ui->actionChangeTheme->menu();

    if (themeMenu) {
        themeMenu->clear();
    } else {
        themeMenu = new QMenu(this);
    }

    auto themes = APPLICATION->themeManager()->getValidApplicationThemes();

    QActionGroup* themesGroup = new QActionGroup(this);

    for (auto* theme : themes) {
        QAction* themeAction = themeMenu->addAction(theme->name());

        themeAction->setCheckable(true);
        if (APPLICATION->settings()->get("ApplicationTheme").toString() == theme->id()) {
            themeAction->setChecked(true);
        }
        themeAction->setActionGroup(themesGroup);

        connect(themeAction, &QAction::triggered, APPLICATION, [id = theme->id()]() {
            APPLICATION->themeManager()->setApplicationTheme(id);
            APPLICATION->settings()->set("ApplicationTheme", id);
        });
    }

    ui->actionChangeTheme->setMenu(themeMenu);
}

void MainWindow::repopulateAccountsMenu()
{
    ui->accountsMenu->clear();

    // NOTE: this is done so the accounts button text is not set to the accounts menu title
    QMenu* accountsButtonMenu = ui->actionAccountsButton->menu();
    if (accountsButtonMenu) {
        accountsButtonMenu->clear();
    } else {
        accountsButtonMenu = new QMenu(this);
        ui->actionAccountsButton->setMenu(accountsButtonMenu);
    }

    auto accounts = APPLICATION->accounts();
    MinecraftAccountPtr defaultAccount = accounts->defaultAccount();

    bool canChangeSkin = defaultAccount && (defaultAccount->accountType() == AccountType::MSA) && !defaultAccount->isActive();
    ui->actionManageSkins->setEnabled(canChangeSkin);

    QString active_profileId = "";
    if (defaultAccount) {
        // this can be called before accountMenuButton exists
        if (ui->actionAccountsButton) {
            auto profileLabel = profileInUseFilter(defaultAccount->displayName(), defaultAccount->isInUse());
            ui->actionAccountsButton->setText(profileLabel);
        }
    }

    QActionGroup* accountsGroup = new QActionGroup(this);

    if (accounts->count() <= 0) {
        ui->actionNoAccountsAdded->setEnabled(false);
        ui->accountsMenu->addAction(ui->actionNoAccountsAdded);
    } else {
        // TODO: Nicer way to iterate?
        for (int i = 0; i < accounts->count(); i++) {
            MinecraftAccountPtr account = accounts->at(i);
            auto profileLabel = profileInUseFilter(account->displayName(), account->isInUse());
            QAction* action = new QAction(profileLabel, this);
            action->setData(i);
            action->setCheckable(true);
            action->setActionGroup(accountsGroup);
            if (defaultAccount == account) {
                action->setChecked(true);
            }

            auto face = account->getFace();
            if (!face.isNull()) {
                action->setIcon(face);
            } else {
                action->setIcon(QIcon::fromTheme("noaccount"));
            }

            const int highestNumberKey = 9;
            if (i < highestNumberKey) {
                action->setShortcut(QKeySequence(tr("Ctrl+%1").arg(i + 1)));
            }

            ui->accountsMenu->addAction(action);
            connect(action, &QAction::triggered, this, &MainWindow::changeActiveAccount);
        }
    }

    ui->accountsMenu->addSeparator();

    ui->actionNoDefaultAccount->setData(-1);
    ui->actionNoDefaultAccount->setChecked(!defaultAccount);
    ui->actionNoDefaultAccount->setActionGroup(accountsGroup);

    ui->accountsMenu->addAction(ui->actionNoDefaultAccount);

    connect(ui->actionNoDefaultAccount, &QAction::triggered, this, &MainWindow::changeActiveAccount);

    ui->accountsMenu->addSeparator();
    ui->accountsMenu->addAction(ui->actionManageSkins);
    ui->accountsMenu->addAction(ui->actionManageAccounts);

    accountsButtonMenu->addActions(ui->accountsMenu->actions());
}

void MainWindow::updatesAllowedChanged(bool allowed)
{
    if (!APPLICATION->updaterEnabled()) {
        return;
    }
    ui->actionCheckUpdate->setEnabled(allowed);
}

/*
 * Assumes the sender is a QAction
 */
void MainWindow::changeActiveAccount()
{
    QAction* sAction = (QAction*)sender();

    // Profile's associated Mojang username
    if (sAction->data().typeId() != QMetaType::Int)
        return;

    QVariant action_data = sAction->data();
    bool valid = false;
    int index = action_data.toInt(&valid);
    if (!valid) {
        index = -1;
    }
    auto accounts = APPLICATION->accounts();
    accounts->setDefaultAccount(index == -1 ? nullptr : accounts->at(index));
    defaultAccountChanged();
}

void MainWindow::defaultAccountChanged()
{
    repopulateAccountsMenu();

    MinecraftAccountPtr account = APPLICATION->accounts()->defaultAccount();

    // FIXME: this needs adjustment for MSA
    if (account && account->profileName() != "") {
        auto profileLabel = profileInUseFilter(account->displayName(), account->isInUse());
        ui->actionAccountsButton->setText(profileLabel);
        auto face = account->getFace();
        if (face.isNull()) {
            ui->actionAccountsButton->setIcon(QIcon::fromTheme("noaccount"));
        } else {
            ui->actionAccountsButton->setIcon(face);
        }
        return;
    }

    // Set the icon to the "no account" icon.
    ui->actionAccountsButton->setIcon(QIcon::fromTheme("noaccount"));
    ui->actionAccountsButton->setText(tr("Accounts"));
}

bool MainWindow::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == view) {
        if (ev->type() == QEvent::KeyPress) {
            secretEventFilter->input(ev);
            QKeyEvent* keyEvent = static_cast<QKeyEvent*>(ev);
            switch (keyEvent->key()) {
                    /*
                case Qt::Key_Enter:
                case Qt::Key_Return:
                    activateInstance(m_selectedInstance);
                    return true;
                    */
                case Qt::Key_Delete:
                    on_actionDeleteInstance_triggered();
                    return true;
                case Qt::Key_F5:
                    refreshInstances();
                    return true;
                case Qt::Key_F2:
                    on_actionRenameInstance_triggered();
                    return true;
                default:
                    break;
            }
        }
    }
    return QMainWindow::eventFilter(obj, ev);
}

void MainWindow::onCatToggled(bool state)
{
    setCatBackground(state);
    APPLICATION->settings()->set("TheCat", state);
}

void MainWindow::setCatBackground(bool enabled)
{
    // 两个厅各自一份视图，猫咪背景要一起开/关，否则切过去会"猫没了"
    for (auto& hall : m_halls) {
        if (hall.view == nullptr)
            continue;
        hall.view->setPaintCat(enabled);
        hall.view->viewport()->repaint();
    }
}

void MainWindow::updateCatState()
{
    SettingsObject* settings = APPLICATION->settings();
    const bool catEnabled = settings->get("EnableCat").toBool();
    bool catVisible = settings->get("TheCat").toBool();
    if (!catEnabled && catVisible) {
        settings->set("TheCat", false);
        catVisible = false;
    }

    ui->actionCAT->setVisible(catEnabled);
    ui->actionCAT->setChecked(catVisible);
    setCatBackground(catVisible);
}

void MainWindow::runModalTask(Task* task)
{
    connect(task, &Task::failed, this,
            [this](QString reason) { CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical)->show(); });
    connect(task, &Task::succeeded, this, [this, task]() {
        QStringList warnings = task->warnings();
        if (warnings.count()) {
            CustomMessageBox::selectable(this, tr("Warnings"), warnings.join('\n'), QMessageBox::Warning)->show();
        }
    });
    ProgressDialog loadDialog(this);
    loadDialog.showSkipButton();
    loadDialog.execWithTask(task);
}

void MainWindow::instanceFromInstanceTask(InstanceTask* rawTask)
{
    unique_qobject_ptr<Task> task(APPLICATION->instances()->wrapInstanceTask(rawTask));
    runModalTask(task.get());
}

void MainWindow::installIconFromPath(const QString& path, const QString& prefix)
{
    auto* icons = APPLICATION->icons();
    if (!m_selectedInstance || icons == nullptr)
        return;

    // 键名与导入时的规则一致：前缀 + 实例名派生的目录名，同一台机器上不会撞
    const QString key = prefix + FS::DirNameFromString(m_selectedInstance->name(), { m_selectedInstance->instanceRoot() });
    icons->installIcon(path, key + QStringLiteral(".png"));
    if (icons->getIcon(key).isNull()) {
        QMessageBox::warning(this, tr("获取图标"), tr("这张图读不出来：%1").arg(path));
        return;
    }

    m_selectedInstance->setIconKey(key);
    view->update();
    updateInstanceToolIcon(key);
}

void MainWindow::installIconFromImage(const QImage& image, const QString& prefix)
{
    if (image.isNull())
        return;

    const QString temp =
        QDir::temp().filePath(QStringLiteral("atlas-icon-%1.png").arg(QUuid::createUuid().toString(QUuid::Id128)));
    if (!image.save(temp, "PNG")) {
        QMessageBox::warning(this, tr("获取图标"), tr("写临时文件失败：%1").arg(temp));
        return;
    }
    installIconFromPath(temp, prefix);
    QFile::remove(temp);
}

void MainWindow::fetchIconFromCtmmaps()
{
    if (!m_selectedInstance)
        return;

    const QString coverUrl = maps::hallCoverUrl(m_selectedInstance);
    if (coverUrl.isEmpty()) {
        QMessageBox::information(this, tr("获取图标"), tr("这个实例还没关联到 CTMMaps 上的地图。"));
        return;
    }

    auto* loader = maps::MapCoverLoader::instance();
    if (const QImage cached = loader->cached(coverUrl); !cached.isNull()) {
        installIconFromImage(cached, QStringLiteral("AtlasMap_"));
        return;
    }

    // 本机没缓存：走封面加载器（直连 → 浏览器通道），带进度条，别让人对着无响应的窗口等
    auto* dialog = new QProgressDialog(tr("正在从 CTMMaps 获取封面…"), tr("取消"), 0, 0, this);
    dialog->setWindowTitle(tr("获取图标"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setMinimumDuration(0);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QProgressDialog> progress(dialog);

    auto* ctx = new QObject(this);
    auto canceled = std::make_shared<bool>(false);  // 取消后信号可能才到，别再弹窗
    connect(dialog, &QProgressDialog::canceled, ctx, [ctx, progress, canceled] {
        *canceled = true;
        ctx->deleteLater();
        if (progress)
            progress->close();
    });
    connect(loader, &maps::MapCoverLoader::coverReady, ctx,
            [this, ctx, coverUrl, progress, canceled](const QString& url, const QImage& image) {
                if (url != coverUrl)
                    return;
                ctx->deleteLater();
                if (progress)
                    progress->close();
                if (*canceled)
                    return;
                installIconFromImage(image, QStringLiteral("AtlasMap_"));
            });
    connect(loader, &maps::MapCoverLoader::coverFailed, ctx,
            [this, ctx, coverUrl, progress, canceled](const QString& url, const QString& reason) {
                if (url != coverUrl)
                    return;
                ctx->deleteLater();
                if (progress)
                    progress->close();
                if (*canceled)
                    return;
                QMessageBox::warning(this, tr("获取图标"), tr("这张封面没能取下来：%1").arg(reason));
            });

    loader->request(coverUrl);
    dialog->exec();
}

void MainWindow::fetchIconFromLocalMap()
{
    if (!m_selectedInstance)
        return;

    const auto source = maps::findLocalMapIcon(m_selectedInstance);
    if (!source) {
        QMessageBox::information(this, tr("获取图标"), tr("这个实例里没找到能用的 icon.png。"));
        return;
    }

    installIconFromPath(source->path, QStringLiteral("AtlasMap_"));
    if (source->temporary)
        QFile::remove(source->path);
    QMessageBox::information(this, tr("获取图标"), tr("已换成：%1").arg(source->label));
}

void MainWindow::fetchIconFromLocalPack()
{
    if (!m_selectedInstance)
        return;

    const auto source = maps::findLocalPackIcon(m_selectedInstance);
    if (!source) {
        QMessageBox::information(this, tr("获取图标"), tr("这个实例里没找到能用的 icon.png。"));
        return;
    }

    installIconFromPath(source->path, QStringLiteral("AtlasPack_"));
    if (source->temporary)
        QFile::remove(source->path);
    QMessageBox::information(this, tr("获取图标"), tr("已换成：%1").arg(source->label));
}

void MainWindow::on_actionFetchInstanceIcon_triggered()
{
    if (!m_selectedInstance)
        return;

    // 手动抓图一律带进度条：接口可能要好几秒（搜索 + 下载），不能点完什么都不发生
    auto* dialog = new QProgressDialog(tr("正在查找图标来源…"), tr("取消"), 0, 0, this);
    dialog->setWindowTitle(tr("获取图标"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setMinimumDuration(0);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QProgressDialog> progress(dialog);

    auto canceled = std::make_shared<bool>(false);
    auto* fetcher = new PackIconFetcher(m_selectedInstance, this);

    connect(fetcher, &PackIconFetcher::progress, this, [progress](const QString& message) {
        if (progress)
            progress->setLabelText(message);
    });
    connect(dialog, &QProgressDialog::canceled, this, [progress, canceled] {
        *canceled = true;  // 取消只收窗口：请求还在飞，落地了也不弹窗
        if (progress)
            progress->close();
    });
    connect(fetcher, &PackIconFetcher::finished, this,
            [this, fetcher, progress, canceled](bool ok, const QString& message) {
                fetcher->deleteLater();
                if (progress)
                    progress->close();
                if (*canceled)
                    return;
                view->update();
                if (ok)
                    QMessageBox::information(this, tr("获取图标"), message);
                else
                    QMessageBox::warning(this, tr("获取图标"), message);
            });

    fetcher->start();
    dialog->exec();
}

void MainWindow::maybeFetchMissingPackIcons()
{
    auto* instances = APPLICATION->instances();
    if (!instances)
        return;

    const QStringList attempted = APPLICATION->settings()->get("IconFetchAttempted").toStringList();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QStringList queue;
    for (int i = 0; i < instances->count(); ++i) {
        auto* instance = instances->at(i);
        if (!PackIconFetcher::isCandidate(instance))
            continue;

        const QString id = instance->id();
        if (attempted.contains(id))  // 上次抓成功过
            continue;
        // 失败记成 "id@时间戳"：一天内不再试，免得网络不好时每次启动都等超时
        const QString failedTag = id + QLatin1Char('@');
        bool recentlyFailed = false;
        for (const auto& entry : attempted) {
            if (entry.startsWith(failedTag) && now - entry.mid(failedTag.size()).toLongLong() < 24 * 3600) {
                recentlyFailed = true;
                break;
            }
        }
        if (recentlyFailed)
            continue;

        queue << id;
    }
    if (!queue.isEmpty())
        fetchPackIconQueue(queue);
}

void MainWindow::fetchPackIconQueue(const QStringList& instanceIds)
{
    if (instanceIds.isEmpty()) {
        view->update();
        return;
    }

    QStringList rest = instanceIds;
    const QString id = rest.takeFirst();
    auto* instance = APPLICATION->instances()->getInstanceById(id);
    if (!instance) {
        fetchPackIconQueue(rest);
        return;
    }

    auto* fetcher = new PackIconFetcher(instance, this);
    connect(fetcher, &PackIconFetcher::finished, this, [this, fetcher, id, rest](bool ok, const QString& message) {
        fetcher->deleteLater();

        auto attempted = APPLICATION->settings()->get("IconFetchAttempted").toStringList();
        // 成功记 id（不再试）；失败记 "id@时间戳"（一天后可以再试）
        const QString tag = ok ? id : QStringLiteral("%1@%2").arg(id).arg(QDateTime::currentSecsSinceEpoch());
        attempted.erase(std::remove_if(attempted.begin(), attempted.end(),
                                       [&id](const QString& entry) { return entry == id || entry.startsWith(id + '@'); }),
                        attempted.end());
        attempted << tag;
        APPLICATION->settings()->set("IconFetchAttempted", attempted);
        qInfo() << "Pack icon auto-fetch" << id << (ok ? "ok:" : "failed:") << message;

        // 图标换掉了要重画：iconKey 变了，但没人替视图发 dataChanged
        if (ok)
            view->update();

        fetchPackIconQueue(rest);
    });
    fetcher->start();
}

void MainWindow::on_actionCopyInstance_triggered()
{
    if (!m_selectedInstance)
        return;

    CopyInstanceDialog copyInstDlg(m_selectedInstance, this);
    if (!copyInstDlg.exec())
        return;

    auto copyTask = new InstanceCopyTask(m_selectedInstance, copyInstDlg.getChosenOptions());
    copyTask->setName(copyInstDlg.instName());
    copyTask->setGroup(copyInstDlg.instGroup());
    copyTask->setIcon(copyInstDlg.iconKey());
    unique_qobject_ptr<Task> task(APPLICATION->instances()->wrapInstanceTask(copyTask));
    runModalTask(task.get());
}

void MainWindow::addInstance(const QString& url, const QMap<QString, QString>& extra_info)
{
    QString groupName;
    do {
        QObject* obj = sender();
        if (!obj)
            break;
        QAction* action = qobject_cast<QAction*>(obj);
        if (!action)
            break;
        auto map = action->data().toMap();
        if (!map.contains("group"))
            break;
        groupName = map["group"].toString();
    } while (0);

    if (groupName.isEmpty()) {
        groupName = APPLICATION->settings()->get("LastUsedGroupForNewInstance").toString();
    }

    NewInstanceDialog newInstDlg(groupName, url, extra_info, this);
    if (!newInstDlg.exec())
        return;

    APPLICATION->settings()->set("LastUsedGroupForNewInstance", newInstDlg.instGroup());
    APPLICATION->settings()->set("LastUsedInstDirForNewInstance", newInstDlg.instDir());

    InstanceTask* creationTask = newInstDlg.extractTask();
    if (creationTask) {
        instanceFromInstanceTask(creationTask);
    }
}

void MainWindow::on_actionAddInstance_triggered()
{
    addInstance();
}

void MainWindow::processURLs(QList<QUrl> urls)
{
    // 用户拖入压缩包文件时，弹出选择 UI，由用户自主决定是走 Atlas 地图导入还是 Prism 默认整合包导入，
    // 杜绝程序私自武断决策。
    static const QStringList archiveSuffixes{ QStringLiteral("zip"), QStringLiteral("rar"), QStringLiteral("7z"),
                                              QStringLiteral("tar"), QStringLiteral("gz"),
                                              QStringLiteral("mcworld"), QStringLiteral("mrpack") };
    for (const auto& url : urls) {
        if (!url.isLocalFile())
            continue;
        const QString localPath = url.toLocalFile();
        if (!archiveSuffixes.contains(QFileInfo(localPath).suffix().toLower()))
            continue;

        // 分厅之后，拖到哪个厅就是哪种意图：地图厅按地图导入，整合厅按整合包导入，
        // 不再每次都弹选择框。拖错厅会被导入流程挡下并给出提示（见 importMapArchive）。
        if (m_separateHalls) {
            if (m_activeHall == maps::Hall::Maps)
                importMapArchive(localPath);
            else
                addInstance(localPath);
            return;
        }

        const auto choice = ImportChoiceDialog::ask(localPath, this);
        if (choice == ImportChoiceDialog::Choice::Map) {
            importMapArchive(localPath);
            return;
        } else if (choice == ImportChoiceDialog::Choice::Modpack) {
            addInstance(localPath);
            return;
        } else {
            // 用户取消导入
            return;
        }
    }

    // NOTE: This loop only processes one dropped file!
    for (auto& url : urls) {
        if (url.isEmpty() || url.toString().trimmed().isEmpty())
            continue;

        qDebug() << "Processing" << url;

        // The isLocalFile() check below doesn't work as intended without an explicit scheme.
        if (url.scheme().isEmpty())
            url.setScheme("file");

        ModPlatform::IndexedVersion version;
        QMap<QString, QString> extra_info;
        QUrl local_url;
        if (!url.isLocalFile()) {  // download the remote resource and identify
            if (url.scheme().compare("modrinth", Qt::CaseInsensitive) == 0) {
                const auto packId = ModrinthAPI::getModpackIdFromUrl(url);
                if (!packId.isEmpty()) {
                    extra_info.insert("pack_id", packId);
                    addInstance(url.toString(), extra_info);
                } else {
                    CustomMessageBox::selectable(
                        this, tr("Error"),
                        tr("Unsupported Modrinth link.\n\nPrism Launcher currently only supports modpack links such as "
                           "modrinth://modpack/fabulously-optimized."),
                        QMessageBox::Critical)
                        ->show();
                }
                continue;
            }

            const bool isExternalURLImport = (url.host().toLower() == "import") || (url.path().startsWith("/import", Qt::CaseInsensitive));

            QUrl dl_url;
            if (url.scheme() == "curseforge" || (url.scheme() == BuildConfig.LAUNCHER_APP_BINARY_NAME && url.host() == "install")) {
                // need to find the download link for the modpack / resource
                // format of url curseforge://install?addonId=IDHERE&fileId=IDHERE
                // format of url binaryname://install?platform=curseforge&addonId=IDHERE&fileId=IDHERE
                QUrlQuery query(url);

                // check if this is a binaryname:// url
                if (url.scheme() == BuildConfig.LAUNCHER_APP_BINARY_NAME) {
                    // check this is an curseforge platform request
                    if (query.queryItemValue("platform").toLower() != "curseforge") {
                        qDebug() << "Invalid mod distribution platform:" << query.queryItemValue("platform");
                        continue;
                    }
                }

                if (query.allQueryItemValues("addonId").isEmpty() || query.allQueryItemValues("fileId").isEmpty()) {
                    qDebug() << "Invalid curseforge link:" << url;
                    continue;
                }

                auto addonId = query.allQueryItemValues("addonId")[0];
                auto fileId = query.allQueryItemValues("fileId")[0];

                extra_info.insert("pack_id", addonId);
                extra_info.insert("pack_version_id", fileId);

                auto [job, array] = FlameAPI::getFile(addonId, fileId);

                connect(job.get(), &Task::failed, this, [this](const QString& reason) {
                    CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical)->show();
                });
                connect(job.get(), &Task::succeeded, this, [this, array, addonId, fileId, &dl_url, &version] {
                    qDebug() << "Returned CFURL Json:\n" << array->toStdString().c_str();
                    auto doc = Json::requireDocument(*array);
                    if (!doc) {
                        CustomMessageBox::selectable(this, tr("Error"), doc.error(), QMessageBox::Critical)->show();
                        return;
                    }
                    auto data = doc->object()["data"].toObject();
                    // No way to find out if it's a mod or a modpack before here
                    // And also we need to check if it ends with .zip, instead of any better way
                    auto versionRes = FlameMod::loadIndexedPackVersion(data);
                    if (!versionRes) {
                        CustomMessageBox::selectable(this, tr("Error"), versionRes.error(), QMessageBox::Critical)->show();
                        return;
                    }
                    version = versionRes.value();
                    auto fileName = version.fileName;

                    // Have to use ensureString then use QUrl to get proper url encoding
                    dl_url = QUrl(version.downloadUrl);
                    if (!dl_url.isValid()) {
                        CustomMessageBox::selectable(
                            this, tr("Error"),
                            tr("The modpack, mod, or resource %1 is blocked for third-parties! Please download it manually.").arg(fileName),
                            QMessageBox::Critical)
                            ->show();
                        return;
                    }
                });

                {  // drop stack
                    ProgressDialog dlUrlDialod(this);
                    dlUrlDialod.showSkipButton();
                    dlUrlDialod.execWithTask(job.get());
                }

            } else if (url.scheme() == BuildConfig.LAUNCHER_APP_BINARY_NAME && !isExternalURLImport) {
                QVariantMap receivedData;
                const QUrlQuery query(url.query());
                const auto items = query.queryItems();
                for (auto it = items.begin(), end = items.end(); it != end; ++it)
                    receivedData.insert(it->first, it->second);
                emit APPLICATION->oauthReplyRecieved(receivedData);
                continue;
            } else if ((url.scheme() == "atlas" || url.scheme() == BuildConfig.LAUNCHER_APP_BINARY_NAME) && isExternalURLImport) {
                // PrismLauncher URL protocol modpack import
                // works for any prism fork
                // preferred import format: atlas://import?url=ENCODED
                const auto host = url.host().toLower();
                const auto path = url.path();

                QString encodedTarget;

                {
                    QUrlQuery query(url);
                    const auto values = query.allQueryItemValues("url");
                    if (!values.isEmpty()) {
                        encodedTarget = values.first();
                    }
                }

                // alternative import format: atlas://import/ENCODED
                if (encodedTarget.isEmpty()) {
                    QString p = path;

                    if (p.startsWith("/import/", Qt::CaseInsensitive)) {
                        p = p.mid(QString("/import/").size());
                    } else if (host == "import" && p.startsWith("/")) {
                        p = p.mid(1);
                    }

                    if (!p.isEmpty() && p != "/import") {
                        encodedTarget = p;
                    }
                }

                if (encodedTarget.isEmpty()) {
                    CustomMessageBox::selectable(this, tr("Error"), tr("Invalid import link: missing 'url' parameter."),
                                                 QMessageBox::Critical)
                        ->show();
                    continue;
                }

                const QString decodedStr = QUrl::fromPercentEncoding(encodedTarget.toUtf8()).trimmed();

                QUrl target = QUrl::fromUserInput(decodedStr);

                // Validate: only allow http(s)
                if (!target.isValid() || (target.scheme() != "https" && target.scheme() != "http")) {
                    CustomMessageBox::selectable(this, tr("Error"), tr("Invalid import link: URL must be http(s)."), QMessageBox::Critical)
                        ->show();
                    continue;
                }

                const auto res = QMessageBox::question(
                    this, tr("Install modpack"),
                    tr("Do you want to download and import a modpack from:\n%1\n\nURL:\n%2").arg(target.host(), target.toString()),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
                if (res != QMessageBox::Yes) {
                    continue;
                }

                dl_url = target;
            } else {
                dl_url = url;
            }

            if (!dl_url.isValid()) {
                continue;  // no valid url to download this resource
            }

            const QString path = dl_url.host() + '/' + dl_url.path();
            auto entry = APPLICATION->metacache()->resolveEntry("general", path);
            entry->setStale(true);
            auto dl_job = unique_qobject_ptr<NetJob>(new NetJob(tr("Modpack download"), APPLICATION->network()));
            dl_job->addNetAction(Net::ApiRequest::makeCached(dl_url, entry));
            auto archivePath = entry->getFullPath();

            bool dl_success = false;
            connect(dl_job.get(), &Task::failed, this,
                    [this](QString reason) { CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical)->show(); });
            connect(dl_job.get(), &Task::succeeded, this, [&dl_success] { dl_success = true; });

            {  // drop stack
                ProgressDialog dlUrlDialod(this);
                dlUrlDialod.showSkipButton();
                dlUrlDialod.execWithTask(dl_job.get());
            }

            if (!dl_success) {
                continue;  // no local file to identify
            }
            local_url = QUrl::fromLocalFile(archivePath);

        } else {
            local_url = url;
        }

        auto localFileName = QDir::toNativeSeparators(local_url.toLocalFile());
        QFileInfo localFileInfo(localFileName);

        if (localFileName.isEmpty() || !localFileInfo.exists()) {
            qDebug() << "Ignoring invalid path" << localFileName;
            continue;
        }

        auto type = ResourceUtils::identify(localFileInfo);

        if (ModPlatform::ResourceTypeUtils::g_VALID_RESOURCES.count(type) == 0) {  // probably instance/modpack
            addInstance(localFileName, extra_info);
            continue;
        }

        if (APPLICATION->instances()->count() <= 0) {
            CustomMessageBox::selectable(this, tr("No instance!"),
                                         tr("No instance available to add the resource to.\nPlease create a new instance before "
                                            "attempting to install this resource again."),
                                         QMessageBox::Critical)
                ->show();
            continue;
        }
        ImportResourceDialog dlg(localFileName, type, this);

        if (dlg.exec() != QDialog::Accepted)
            continue;

        qDebug() << "Adding resource" << localFileName << "to" << dlg.selectedInstanceKey;

        auto inst = APPLICATION->instances()->getInstanceById(dlg.selectedInstanceKey);
        auto minecraftInst = inst;

        switch (type) {
            case ModPlatform::ResourceType::ResourcePack:
                minecraftInst->resourcePackList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::TexturePack:
                minecraftInst->texturePackList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::DataPack:
                qWarning() << "Importing of Data Packs not supported at this time. Ignoring" << localFileName;
                break;
            case ModPlatform::ResourceType::Mod:
                minecraftInst->loaderModList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::ShaderPack:
                minecraftInst->shaderPackList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::World:
                minecraftInst->worldList()->installWorld(localFileInfo);
                break;
            case ModPlatform::ResourceType::Unknown:
            default:
                qDebug() << "Can't Identify" << localFileName << "Ignoring it.";
                break;
        }
    }
}

void MainWindow::on_actionREDDIT_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.SUBREDDIT_URL));
}

void MainWindow::on_actionDISCORD_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.DISCORD_URL));
}

void MainWindow::on_actionMATRIX_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.MATRIX_URL));
}

void MainWindow::on_actionChangeInstIcon_triggered()
{
    if (!m_selectedInstance)
        return;

    IconPickerDialog dlg(this);
    dlg.execWithSelection(m_selectedInstance->iconKey());
    if (dlg.result() == QDialog::Accepted) {
        m_selectedInstance->setIconKey(dlg.selectedIconKey);
        // 统一走 updateInstanceToolIcon：它会按当前是哪个厅决定画不画描边
        updateInstanceToolIcon(dlg.selectedIconKey);
    }
}

void MainWindow::iconUpdated(QString icon)
{
    if (icon == m_currentInstIcon) {
        updateInstanceToolIcon(icon);
    }
}

void MainWindow::updateInstanceToolIcon(QString new_icon)
{
    m_currentInstIcon = new_icon;
    auto icon = APPLICATION->icons()->getIcon(m_currentInstIcon);
    ui->actionChangeInstIcon->setIcon(icon);
    // 实例图标的描边是 Atlas 的卡片特性（地图厅里能逐个手选）；整合厅要跟 Prism 一致，
    // 用原始图标，不画描边。切厅时由 applyInstanceBarStyle() 末尾重新应用一次。
    const QString outline = m_instanceBarMapMode && m_selectedInstance ? m_selectedInstance->iconOutline() : QString();
    m_changeIconButton->setIcon(instanceAvatarIcon(icon, outline));
}

void MainWindow::setSelectedInstanceById(const QString& id)
{
    if (id.isNull())
        return;
    // 只在当前厅里选中。属于另一个厅时**不**在这里切厅 ——
    // selectionBad() 会拿全局 SelectedInstance 重新回填，切厅要是放在这里就会来回打架。
    // 需要"跟着导入结果跳厅"的入口走 instanceSelectRequest()。
    (void) selectInActiveHall(id);
    updateStatusCenter();
}

void MainWindow::buildHall(maps::Hall hall)
{
    auto& hallUiRef = hallUi(hall);

    auto* page = new QStackedWidget(m_hallStack);

    auto* hallView = new InstanceView(page);
    hallView->setSelectionMode(QAbstractItemView::SingleSelection);
    // FIXME: leaks ListViewDelegate
    auto delegate = new ListViewDelegate(this);
    hallView->setItemDelegate(delegate);
    hallView->setFrameShape(QFrame::NoFrame);
    // do not show ugly blue border on the mac
    hallView->setAttribute(Qt::WA_MacShowFocusRect, false);
    connect(delegate, &ListViewDelegate::textChanged, this, &MainWindow::handleInstanceRename);

    hallView->installEventFilter(this);
    hallView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(hallView, &QWidget::customContextMenuRequested, this, &MainWindow::showInstanceContextMenu);
    // 只有可见的那个厅会收到拖放；processURLs 用 m_activeHall 决定走地图还是整合包
    connect(hallView, &InstanceView::droppedURLs, this, [this](QList<QUrl> urls) { processURLs(urls); }, Qt::QueuedConnection);

    auto* hallProxy = new InstanceProxyModel(this);
    hallProxy->setSourceModel(APPLICATION->instances());
    hallProxy->setHall(hall);
    hallProxy->sort(0);
    // 两个厅的 proxy 都会发 dataChanged（比如改图标），只让当前厅那个去刷右侧卡片
    connect(hallProxy, &InstanceProxyModel::dataChanged, this,
            [this, hallProxy](const QModelIndex& topLeft, const QModelIndex& bottomRight) {
                if (hallProxy != proxymodel)
                    return;
                instanceDataChanged(topLeft, bottomRight);
            });

    hallView->setModel(hallProxy);
    /**
     * 折叠状态按厅分开存（`maps::组名` / `packs::组名`）。
     *
     * 之前两厅共用一个键：地图厅把 `Default` 收起来，整合厅的 `Default` 也跟着收，
     * 而且这个"联动"完全看不出因果（[04 P2 #42](04-进度与待办.md) ②）。
     * 老数据是不带前缀的键，升级后各组的折叠状态回到默认（展开）—— 只影响一次观感。
     */
    hallView->setSourceOfGroupCollapseStatus([hall](const QString& groupName) -> bool {
        return APPLICATION->instances()->isGroupCollapsed(hallKeyPrefix(hall) + groupName);
    });
    connect(hallView, &InstanceView::groupStateChanged, this, [hall](const QString& group, bool collapsed) {
        APPLICATION->instances()->on_GroupStateChanged(hallKeyPrefix(hall) + group, collapsed);
    });
    // 跨厅拖拽：目标组里只有另一个厅的实例时拦下来（拖动改不了厅，别让人以为"没反应"）
    hallView->setGroupDropGuard([this, hall](const QString& group) { return canDropIntoGroup(group, hall); });
    connect(hallView, &InstanceView::activated, this, &MainWindow::instanceActivated);
    // setModel() 会新建 selectionModel，所以这条必须放在 setModel 之后
    connect(hallView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this, hallView](const QModelIndex& current, const QModelIndex& previous) {
                if (hallView != view)
                    return;
                instanceChanged(current, previous);
            });

    auto* empty = new maps::InstanceHallEmptyState(hall, page);
    connect(empty, &maps::InstanceHallEmptyState::primaryAction, this, [this, hall] {
        if (hall == maps::Hall::Maps)
            chooseMapArchive();
        else
            on_actionAddInstance_triggered();
    });

    // 第 0 页网格、第 1 页空态
    page->addWidget(hallView);
    page->addWidget(empty);

    hallUiRef.page = page;
    hallUiRef.view = hallView;
    hallUiRef.proxy = hallProxy;
    hallUiRef.empty = empty;
}

QString MainWindow::hallKeyPrefix(maps::Hall hall)
{
    return hall == maps::Hall::Maps ? QStringLiteral("maps::") : QStringLiteral("packs::");
}

bool MainWindow::canDropIntoGroup(const QString& group, maps::Hall hall)
{
    if (!m_separateHalls)
        return true;  // 混合模式：分组本来就不分厅

    auto* instances = APPLICATION->instances();
    if (instances == nullptr)
        return true;

    bool hasSameHall = false;
    bool hasOtherHall = false;
    for (int i = 0; i < instances->count(); ++i) {
        auto* instance = instances->at(i);
        if (instance == nullptr)
            continue;
        if (instances->getInstanceGroup(instance->id()) != group)
            continue;
        if (maps::hallOfInstanceRoot(instance->instanceRoot()) == hall)
            hasSameHall = true;
        else
            hasOtherHall = true;
    }

    // 组里已经有本厅的实例（组跨两厅），或者是空组/新建组 —— 正常改分组
    if (hasSameHall || !hasOtherHall)
        return true;

    const QString only = hall == maps::Hall::Maps ? tr("整合包实例") : tr("地图实例");
    statusBar()->showMessage(tr("「%1」里只有%2 —— 实例属于哪个厅由 map.json 决定，拖过来不会换厅。").arg(group, only),
                             8000);
    return false;
}

QString MainWindow::hallMembershipFingerprint() const
{
    auto* instances = APPLICATION->instances();
    if (instances == nullptr)
        return {};

    QStringList mapIds;
    for (int i = 0; i < instances->count(); ++i) {
        auto* instance = instances->at(i);
        if (instance == nullptr)
            continue;
        if (maps::isMapInstanceRoot(instance->instanceRoot()))
            mapIds.append(instance->id());
    }
    mapIds.sort();
    return mapIds.join(QLatin1Char('\n'));
}

void MainWindow::refreshHallMembershipIfChanged()
{
    const QString current = hallMembershipFingerprint();
    if (current == m_hallFingerprint)
        return;
    m_hallFingerprint = current;

    // map.json 被外部增删（玩家手动删掉、从别处拷进来一个实例）：两个厅各自重算一遍过滤，
    // 卡片当场换厅，不用重启（[04 P2 #42](04-进度与待办.md) ③）
    for (auto& hall : m_halls) {
        if (hall.proxy != nullptr)
            hall.proxy->invalidate();
    }
    updateHallCounts();

    // 选中的那个实例可能已经换厅了：右侧栏留在原地会显示"当前厅里没有的实例"
    if (m_selectedInstance != nullptr && maps::hallOfInstanceRoot(m_selectedInstance->instanceRoot()) != m_activeHall) {
        hallUi(m_activeHall).selectedId.clear();
        clearSelectionUi();
    }
    qInfo() << "Instance hall: map.json 变化，两厅归属已重算（地图实例" << current.count(QLatin1Char('\n')) + (current.isEmpty() ? 0 : 1)
            << "个）";
}

void MainWindow::buildHallSortMenu()
{
    if (ui->viewMenu == nullptr || m_sortNameAction != nullptr)
        return;

    auto* sortMenu = ui->viewMenu->addMenu(tr("排序方式（当前厅）"));
    sortMenu->menuAction()->setToolTip(tr("只改当前这个厅；两个厅各记一份"));

    const auto addMode = [this, sortMenu](const QString& label, const QString& mode) {
        auto* action = sortMenu->addAction(label);
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, mode] { applyHallSortMode(mode); });
        return action;
    };
    m_sortNameAction = addMode(tr("按名称"), QStringLiteral("Name"));
    m_sortLastLaunchAction = addMode(tr("按最后启动"), QStringLiteral("LastLaunch"));
    m_sortPlaytimeAction = addMode(tr("按游玩时长"), QStringLiteral("Playtime"));
    updateHallSortMenu();
}

void MainWindow::applyHallSortMode(const QString& mode)
{
    if (APPLICATION == nullptr || APPLICATION->settings() == nullptr)
        return;
    APPLICATION->settings()->set(InstanceProxyModel::sortModeKey(m_activeHall), mode);

    auto& hall = hallUi(m_activeHall);
    if (hall.proxy != nullptr) {
        hall.proxy->invalidate();
        hall.proxy->sort(0);
    }
    updateHallSortMenu();
}

void MainWindow::updateHallSortMenu()
{
    if (m_sortNameAction == nullptr)
        return;
    const QString mode = InstanceProxyModel::effectiveSortMode(m_activeHall);
    m_sortNameAction->setChecked(mode == QLatin1String("Name"));
    m_sortLastLaunchAction->setChecked(mode == QLatin1String("LastLaunch"));
    m_sortPlaytimeAction->setChecked(mode == QLatin1String("Playtime"));
}

void MainWindow::updateHallCounts()
{
    for (int i = 0; i < 2; ++i) {
        auto& hall = m_halls[i];
        if (hall.proxy == nullptr)
            continue;

        // 顶部计数只算「还能直接玩」的项目；已归档的写在底部折叠组的标题上。
        // 空态页仍按总行数判断：只剩归档项目时不能退回"一个实例都没有"的空态。
        int active = 0;
        const int rows = hall.proxy->rowCount();
        for (int row = 0; row < rows; ++row) {
            auto* instance = static_cast<MinecraftInstance*>(
                hall.proxy->index(row, 0).data(InstanceList::InstancePointerRole).value<void*>());
            if (instance == nullptr || !maps::archive::isArchived(instance->instanceRoot()))
                ++active;
        }

        if (m_hallTabs != nullptr)
            m_hallTabs->setCount(static_cast<maps::Hall>(i), active);
        if (hall.page != nullptr)
            hall.page->setCurrentIndex(rows == 0 ? 1 : 0);
    }
}

void MainWindow::applyHallSeparation(bool separated)
{
    m_separateHalls = separated;

    if (m_hallTabs != nullptr)
        m_hallTabs->setVisible(separated);
    // 工具栏里藏控件必须藏 QWidgetAction，否则 QToolBar 会把它从布局里摘掉、再也放不回来
    if (m_hallTabsAction != nullptr)
        m_hallTabsAction->setVisible(separated);
    if (m_hallGapAction != nullptr)
        m_hallGapAction->setVisible(separated);

    for (auto& hall : m_halls) {
        if (hall.proxy != nullptr)
            hall.proxy->setAcceptAll(!separated);
        if (hall.empty != nullptr)
            hall.empty->setSeparated(separated);
    }

    updateHallCounts();
}

void MainWindow::applyInstanceBarStyle(bool mapMode)
{
    if (m_mapInfoPage == nullptr || m_nameLabel == nullptr)
        return;

    // 对齐每次都重设：EditableLabel 内部是 QTextEdit，setText() 会重建文档，
    // 把段对齐打回默认（左）。只在切模式时设，换一个实例就又变回左对齐了
    // （2026-12-01 截图：整合厅标题该居中却贴在左边）。
    m_nameLabel->setAlignment(mapMode ? (Qt::AlignLeft | Qt::AlignVCenter) : (Qt::AlignHCenter | Qt::AlignVCenter));

    // 幂等：同一模式重复调用不做任何事（实例切换很频繁，搬控件会闪）
    if (m_instanceBarStyleSet && m_instanceBarMapMode == mapMode)
        return;
    m_instanceBarStyleSet = true;
    m_instanceBarMapMode = mapMode;

    constexpr int kMapIconSide = 84;
    constexpr int kMapInfoHeight = 96;
    constexpr int kPrismIconHeight = 80;

    // 控件在两套布局之间搬：先从两边都摘掉，再放进目标布局（派生的厅页会跟着变）
    m_prismInfoLayout->removeWidget(m_changeIconButton);
    m_prismInfoLayout->removeWidget(m_nameLabel);
    m_mapInfoLayout->removeWidget(m_changeIconButton);
    m_nameColumnLayout->removeWidget(m_nameLabel);
    m_nameColumnLayout->removeWidget(m_aliasLabel);

    if (mapMode) {
        m_prismInfoPage->setVisible(false);
        m_mapInfoPage->setVisible(true);

        // 地图厅：84px 头像在左；右侧「名称 / 别名」两行贴合、整列垂直居中
        m_changeIconButton->setMinimumSize(0, 0);
        m_changeIconButton->setFixedSize(kMapIconSide, kMapIconSide);
        m_changeIconButton->setIconSize({ kMapIconSide, kMapIconSide });
        m_changeIconButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        m_mapInfoLayout->insertWidget(0, m_changeIconButton, 0, Qt::AlignVCenter);
        m_nameColumnLayout->insertWidget(1, m_nameLabel);
        m_nameColumnLayout->insertWidget(2, m_aliasLabel);

        m_infoWidget->setMinimumHeight(0);
        m_infoWidget->setFixedHeight(kMapInfoHeight);

        // 标题 1.2×（上一版 1.5 的 0.8 倍）；别名回到原始字号，紧随名称
        m_nameLabel->setFont(scaledFont(m_baseNameFont, 1.2));
        m_nameLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_aliasLabel->setFont(m_baseAliasFont);
        m_aliasLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    } else {
        // 整合厅：**照抄 Prism 原版**——QVBoxLayout、头像 Expanding 按栏宽铺开（高 80）、
        // 名称在下居中、原始字号。这里不要加任何我们自己的排版。
        m_mapInfoPage->setVisible(false);
        m_prismInfoPage->setVisible(true);

        m_changeIconButton->setMinimumSize(0, 0);
        m_changeIconButton->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        m_changeIconButton->setIconSize({ ui->instanceToolBar->minimumWidth(), kPrismIconHeight });
        m_changeIconButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_prismInfoLayout->insertWidget(0, m_changeIconButton);
        m_prismInfoLayout->insertWidget(1, m_nameLabel);

        m_infoWidget->setMinimumHeight(0);
        m_infoWidget->setMaximumHeight(QWIDGETSIZE_MAX);

        m_nameLabel->setFont(m_baseNameFont);
        m_nameLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
        m_aliasLabel->setVisible(false);
    }

    // 图标外观也跟着模式走（描边只在地图厅画；切模式时按当前实例重画一次）
    updateInstanceToolIcon(m_currentInstIcon);

    // 动作清单：两个厅一致 —— 导出 / 复制 / 创建快捷方式都留在工具栏里，
    // 放不下时由 Qt 的扩展按钮收走（地图厅有卡片占高度，通常正好会收起来）。
    ui->instanceToolBar->setEntryVisible(ui->actionExportInstance, true);
    ui->instanceToolBar->setEntryVisible(ui->actionCopyInstance, true);
    ui->instanceToolBar->setEntryVisible(ui->actionCreateInstanceShortcut, true);
}

void MainWindow::applyEmptyInstanceBar()
{
    // 地图厅没选中任何实例时，右侧栏保持「卡片骨架」——与选中一张地图时同一套分区，
    // 只是操作都禁用、详情收起；整合厅（或混合模式）仍回到原生动作列表。
    const bool mapHallEmpty = m_separateHalls && m_activeHall == maps::Hall::Maps;

    if (m_mapBar != nullptr) {
        if (mapHallEmpty)
            m_mapBar->showEmptyState();
        else
            m_mapBar->updateInstance(nullptr);
        m_mapBar->setVisible(mapHallEmpty);
    }
    // 隐藏/显示必须走 QWidgetAction（见 instanceChanged 里的说明）
    if (m_mapBarAction != nullptr)
        m_mapBarAction->setVisible(mapHallEmpty);

    // 地图卡片固定 280：不同实例的名字/加载器长度不同，只设 minimum 会让侧栏宽度跟着内容跳
    ui->instanceToolBar->setMinimumWidth(mapHallEmpty ? 280 : 140);
    ui->instanceToolBar->setMaximumWidth(mapHallEmpty ? 280 : QWIDGETSIZE_MAX);

    // 空态也按厅决定排版（宽度已定，整合厅的图标才按 140 铺开）
    applyInstanceBarStyle(mapHallEmpty);
    // 卡片在时原生「编辑」让位（卡片里有「编辑实例」）；整合厅照常显示
    ui->instanceToolBar->setEntryVisible(ui->actionEditInstance, !mapHallEmpty);
}

void MainWindow::clearSelectionUi()
{
    // 与 selectionBad() 的区别只有一条：**不**回填全局 SelectedInstance。
    // 切厅时回填会把另一个厅的实例塞回来，触发一次连锁的选中/切厅。
    m_selectedInstance = nullptr;
    m_statusLeft->setText(tr("No instance selected"));
    statusBar()->clearMessage();
    ui->instanceToolBar->setEnabled(false);
    setInstanceActionsEnabled(false);
    updateLaunchButton();
    m_nameLabel->setText(tr("No Instance Selected"));
    updateInstanceToolIcon("default");

    applyEmptyInstanceBar();
    ui->actionLaunchInstance->setVisible(true);
}

bool MainWindow::selectInActiveHall(const QString& id)
{
    if (id.isEmpty() || view == nullptr || proxymodel == nullptr)
        return false;

    auto* instances = APPLICATION->instances();
    const QModelIndex sourceIndex = instances->getInstanceIndexById(id);
    if (!sourceIndex.isValid())
        return false;
    const QModelIndex index = proxymodel->mapFromSource(sourceIndex);
    if (!index.isValid())
        return false;

    view->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
    // 该厅上次选的就是它时 setCurrentIndex 不发信号（切回同一个厅、或重复选中同一个卡片），
    // 右侧面板要手动补一次 —— 判断按 id 而不是按空指针：切厅时 m_selectedInstance 还指着
    // 上一个厅的实例，只看空指针会漏掉这种情况，右边就会显示错的人。
    if (m_selectedInstance == nullptr || m_selectedInstance->id() != id)
        instanceChanged(index, index);
    return true;
}

void MainWindow::applyHall(maps::Hall hall, bool rememberCurrent)
{
    auto& target = hallUi(hall);
    if (target.view == nullptr || target.proxy == nullptr)
        return;

    if (rememberCurrent) {
        // 玩家自己点了空白处（取消选中）就别再记着旧的 id，否则切回来会"复活"一个选中
        if (m_selectedInstance != nullptr)
            hallUi(m_activeHall).selectedId = m_selectedInstance->id();
        else
            hallUi(m_activeHall).selectedId.clear();
    }

    m_activeHall = hall;
    view = target.view;
    proxymodel = target.proxy;

    // 排序是"每个厅各记一份"：切过去要把勾选状态换成这个厅的
    updateHallSortMenu();

    if (m_hallStack != nullptr)
        m_hallStack->setCurrentWidget(target.page);
    if (m_hallTabs != nullptr)
        m_hallTabs->setActive(hall);

    // 记住"上次停在哪个厅"，下次启动直接落在这里
    APPLICATION->settings()->set("InstanceHall", maps::hallIndex(hall));

    // 空态页与计数先摆好（网格 / 空态是 page 的第 0 / 1 页），再处理选中
    updateHallCounts();

    /**
     * 切厅时右侧工具栏只重建**一次**。
     *
     * 之前是"先 clearSelectionUi() 清空、再恢复选中" —— 一次切换要把实例工具栏重排两遍
     * （`setMinimumWidth` + 地图卡片的 QWidgetAction 显隐 + 编辑项插拔，全是昂贵的布局操作），
     * 切起来就有一顿一顿的感觉。现在能恢复就直接恢复，恢复不了才清。
     */
    const bool restored = !target.selectedId.isEmpty() && selectInActiveHall(target.selectedId);
    if (!restored)
        clearSelectionUi();

    view->setFocus();
}

void MainWindow::setActiveHall(maps::Hall hall)
{
    if (hall == m_activeHall)
        return;
    applyHall(hall, true);
}

void MainWindow::on_actionChangeInstGroup_triggered()
{
    if (!m_selectedInstance)
        return;

    InstanceId instId = m_selectedInstance->id();
    QString src(APPLICATION->instances()->getInstanceGroup(instId));

    // 分厅之后，下拉只列**这个厅里已经在用**的分组：
    // 地图厅不该看见 SEVER / COMMON 这类整合包的组，反之亦然。
    // 存储没变（instgroups.json 仍是全局一份），只是不再把别的厅的组摆出来。
    QStringList groups = m_separateHalls
                             ? maps::MapRepository::groupsForHall(APPLICATION->instances(),
                                                                  maps::hallOfInstanceRoot(m_selectedInstance->instanceRoot()))
                             : APPLICATION->instances()->getGroups();
    groups.prepend("");
    int index = groups.indexOf(src);
    bool ok = false;
    QString dst = QInputDialog::getItem(this, tr("Group name"), tr("Enter a new group name."), groups, index, true, &ok);
    dst = dst.simplified();

    if (ok) {
        APPLICATION->instances()->setInstanceGroup(instId, dst);
    }
}

void MainWindow::deleteGroup(QString group)
{
    Q_ASSERT(!group.isEmpty());

    const int reply = QMessageBox::question(this, tr("Delete group"), tr("Are you sure you want to delete the group '%1'?").arg(group),
                                            QMessageBox::Yes | QMessageBox::No);
    if (reply == QMessageBox::Yes)
        APPLICATION->instances()->deleteGroup(group);
}

void MainWindow::renameGroup(QString group)
{
    Q_ASSERT(!group.isEmpty());

    QString name = QInputDialog::getText(this, tr("Rename group"), tr("Enter a new group name."), QLineEdit::Normal, group);
    name = name.simplified();
    if (name.isNull() || name == group)
        return;

    const bool empty = name.isEmpty();
    const bool duplicate = APPLICATION->instances()->getGroups().contains(name, Qt::CaseInsensitive) && group.toLower() != name.toLower();

    if (empty || duplicate) {
        QMessageBox::warning(this, tr("Cannot rename group"), empty ? tr("Cannot set empty name.") : tr("Group already exists. :/"));
        return;
    }

    APPLICATION->instances()->renameGroup(group, name);
}

void MainWindow::undoTrashInstance()
{
    if (!APPLICATION->instances()->undoTrashInstance())
        QMessageBox::warning(
            this, tr("Failed to undo trashing instance"),
            tr("Some instances and shortcuts could not be restored.\nPlease check your trashbin to manually restore them."));
    ui->actionUndoTrashInstance->setEnabled(APPLICATION->instances()->trashedSomething());
}

void MainWindow::on_actionViewLauncherRootFolder_triggered()
{
    DesktopServices::openPath(".");
}

void MainWindow::on_actionViewInstanceFolder_triggered()
{
    QString str = APPLICATION->settings()->get("InstanceDir").toString();
    DesktopServices::openPath(str);
}

void MainWindow::on_actionViewCentralModsFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->settings()->get("CentralModsDir").toString(), true);
}

void MainWindow::on_actionViewSkinsFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->settings()->get("SkinsDir").toString(), true);
}

void MainWindow::on_actionViewIconThemeFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->themeManager()->getIconThemesFolder().path(), true);
}

void MainWindow::on_actionViewWidgetThemeFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->themeManager()->getApplicationThemesFolder().path(), true);
}

void MainWindow::on_actionViewCatPackFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->themeManager()->getCatPacksFolder().path(), true);
}

void MainWindow::on_actionViewIconsFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->icons()->getDirectory(), true);
}

void MainWindow::on_actionViewLogsFolder_triggered()
{
    DesktopServices::openPath("logs", true);
}

void MainWindow::on_actionViewJavaFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->javaPath(), true);
}

void MainWindow::on_actionViewTemplateFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->settings()->get("TemplateDir").toString(), true);
}

void MainWindow::refreshInstances()
{
    APPLICATION->instances()->loadList();
}

void MainWindow::checkForUpdates()
{
    if (APPLICATION->updaterEnabled()) {
        APPLICATION->triggerUpdateCheck();
        return;
    }

    // 没有 updater 时的兜底：把人送到 Releases 页，而不是往日志里写一句就完事
    if (BuildConfig.LAUNCHER_GIT.isEmpty()) {
        qWarning() << "Updater not set up and no repository URL; cannot check for updates.";
        return;
    }
    const QString releasesUrl = BuildConfig.LAUNCHER_GIT + QStringLiteral("/releases/latest");
    qInfo() << "Check for updates: updater disabled, opening" << releasesUrl;
    DesktopServices::openUrl(QUrl(releasesUrl));
}

void MainWindow::on_actionSettings_triggered()
{
    APPLICATION->ShowGlobalSettings(this, "global-settings");
}

void MainWindow::globalSettingsClosed()
{
    // 外观设置里能关掉图标边框，关完得让网格按新设置重画（pixmap 是缓存的）
    for (auto& hall : m_halls) {
        if (hall.view != nullptr)
            hall.view->update();
        if (hall.proxy != nullptr) {
            hall.proxy->invalidate();
            hall.proxy->sort(0);
        }
    }
    // 设置 → 地图 里的「分成两个厅」可能刚被改过
    applyHallSeparation(APPLICATION->settings()->get("SeparateInstanceHalls").toBool());
    updateMainToolBar();
    updateLaunchButton();
    updateThemeMenu();
    updateStatusCenter();
    updateCatState();
    // This needs to be done to prevent UI elements disappearing in the event the config is changed
    // but Prism Launcher exits abnormally, causing the window state to never be saved:
    APPLICATION->settings()->set("MainWindowState", QString::fromUtf8(saveState().toBase64()));
    update();
}

void MainWindow::on_actionEditInstance_triggered()
{
    if (!m_selectedInstance)
        return;

    if (m_selectedInstance->canEdit()) {
        APPLICATION->showInstanceWindow(m_selectedInstance);
    } else {
        CustomMessageBox::selectable(this, tr("Instance not editable"),
                                     tr("This instance is not editable. It may be broken, invalid, or too old. Check logs for details."),
                                     QMessageBox::Critical)
            ->show();
    }
}

void MainWindow::on_actionManageSkins_triggered()
{
    auto account = APPLICATION->accounts()->defaultAccount();

    if (account && (account->accountType() == AccountType::MSA) && !account->isActive()) {
        SkinManageDialog dialog(this, account);
        dialog.exec();
    }
}

void MainWindow::on_actionManageAccounts_triggered()
{
    APPLICATION->ShowGlobalSettings(this, "accounts");
}

void MainWindow::on_actionReportBug_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.BUG_TRACKER_URL));
}

void MainWindow::on_actionClearMetadata_triggered()
{
    // This if contains side effects!
    if (!APPLICATION->metacache()->evictAll()) {
        CustomMessageBox::selectable(this, tr("Error"),
                                     tr("Metadata cache clear Failed!\nTo clear the metadata cache manually, press Folders -> View "
                                        "Launcher Root Folder, and after closing the launcher delete the folder named \"meta\"\n"),
                                     QMessageBox::Warning)
            ->show();
    }

    APPLICATION->metacache()->SaveNow();
}

#ifdef Q_OS_MAC
void MainWindow::on_actionAddToPATH_triggered()
{
    auto binaryPath = APPLICATION->applicationFilePath();
    auto targetPath = QString("/usr/local/bin/%1").arg(BuildConfig.LAUNCHER_APP_BINARY_NAME);
    qDebug() << "Symlinking" << binaryPath << "to" << targetPath;

    QStringList args;
    args << "-e";
    args << QString("do shell script \"mkdir -p /usr/local/bin && ln -sf '%1' '%2'\" with administrator privileges")
                .arg(binaryPath, targetPath);
    auto outcome = QProcess::execute("/usr/bin/osascript", args);
    if (!outcome) {
        QMessageBox::information(this, tr("Successfully added %1 to PATH").arg(BuildConfig.LAUNCHER_DISPLAYNAME),
                                 tr("%1 was successfully added to your PATH. You can now start it by running `%2`.")
                                     .arg(BuildConfig.LAUNCHER_DISPLAYNAME, BuildConfig.LAUNCHER_APP_BINARY_NAME));
    } else {
        QMessageBox::critical(this, tr("Failed to add %1 to PATH").arg(BuildConfig.LAUNCHER_DISPLAYNAME),
                              tr("An error occurred while trying to add %1 to PATH").arg(BuildConfig.LAUNCHER_DISPLAYNAME));
    }
}
#endif

void MainWindow::on_actionOpenWiki_triggered()
{
    // 没有文档站时不打开一个空 URL（菜单项已隐藏，这里防的是快捷键/代码调用）
    if (BuildConfig.WIKI_URL.isEmpty())
        return;
    DesktopServices::openUrl(QUrl(BuildConfig.WIKI_URL));
}

void MainWindow::onCatChanged(int)
{
    setCatBackground(APPLICATION->settings()->get("TheCat").toBool());
}

void MainWindow::on_actionAbout_triggered()
{
    AboutDialog dialog(this);
    dialog.exec();
}

void MainWindow::on_actionDeleteInstance_triggered()
{
    // 「删除」不再直接动手：地图与整合包都先走「归档实例…」，默认归档、删除在二级确认。
    // 这样 Delete 键与右键菜单的行为一致，也不会有"点了删除才发现记录没了"。
    cleanupSelectedInstance();
}

void MainWindow::cleanupSelectedInstance()
{
    if (m_selectedInstance == nullptr)
        return;

    if (m_selectedInstance->isRunning()) {
        CustomMessageBox::selectable(this, tr("Cannot Delete Running Instance"),
                                     tr("The selected instance is currently running and cannot be deleted. Please stop the instance before "
                                        "attempting to delete it."),
                                     QMessageBox::Warning, QMessageBox::Ok)
            ->exec();
        return;
    }

    if (maps::archive::isArchived(m_selectedInstance->instanceRoot())) {
        purgeInstance(m_selectedInstance);
        return;
    }

    maps::MapCleanupDialog dialog(m_selectedInstance, this);
    if (dialog.exec() != QDialog::Accepted || dialog.choice() == maps::MapCleanupDialog::Choice::Cancel)
        return;

    if (dialog.choice() == maps::MapCleanupDialog::Choice::Delete) {
        purgeInstance(m_selectedInstance);
        return;
    }

    auto* instance = m_selectedInstance;
    const QString id = instance->id();
    const QString root = instance->instanceRoot();
    const QString previousGroup = APPLICATION->instances()->getInstanceGroup(id);

    QProgressDialog progress(tr("正在归档…"), QString(), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setCancelButton(nullptr);
    progress.setMinimumDuration(0);
    progress.show();
    QCoreApplication::processEvents();

    // 归档整合包前先向 CurseForge 校验可下载性：作者禁用第三方分发的模组绝不删除，避免重装时只能手动补下
    QSet<QString> excludedRelPaths;
    int skippedBlockedFlame = 0;
    const bool isMapInstance = QFileInfo::exists(FS::PathCombine(root, maps::MapMeta::fileName()));
    if (!isMapInstance) {
        const auto candidates = maps::archive::archivablePackMods(root);
        QList<maps::archive::OfficialFile> flameMods;
        for (const auto& mod : candidates) {
            if (mod.provider == QLatin1String("curseforge") && mod.projectId > 0 && mod.fileId > 0)
                flameMods.append(mod);
        }
        if (!flameMods.isEmpty()) {
            Flame::Manifest manifest;
            for (const auto& mod : flameMods) {
                Flame::File entry;
                entry.projectId = mod.projectId;
                entry.fileId = mod.fileId;
                entry.required = true;
                manifest.files.insert(mod.fileId, entry);
            }
            auto resolver = makeShared<Flame::FileResolvingTask>(manifest);
            QPointer<MainWindow> selfGuard(this);
            QEventLoop loop;
            QObject::connect(resolver.get(), &Task::finished, &loop, &QEventLoop::quit);
            resolver->start();
            if (!resolver->isFinished())
                loop.exec();

            if (!selfGuard)
                return;
            // 嵌套事件循环期间窗口状态或实例列表可能变化，重新按 id 解析实例指针
            instance = dynamic_cast<MinecraftInstance*>(APPLICATION->instances()->getInstanceById(id).get());
            if (instance == nullptr)
                return;

            if (resolver->wasSuccessful()) {
                const auto resolved = resolver->getResults().files;
                for (const auto& mod : flameMods) {
                    const auto it = resolved.constFind(mod.fileId);
                    if (it == resolved.constEnd() || it->version.downloadUrl.isEmpty()) {
                        excludedRelPaths.insert(mod.path);
                        ++skippedBlockedFlame;
                    }
                }
            } else {
                // 离线或 CurseForge API 失败时保守保留全部 CurseForge 模组，防止删除后无法重装
                for (const auto& mod : flameMods) {
                    excludedRelPaths.insert(mod.path);
                    ++skippedBlockedFlame;
                }
            }
        }
    }

    const auto result = maps::archive::archive(instance, previousGroup, excludedRelPaths);
    progress.close();

    if (!result) {
        // 标记已经写下去了，内容可能删了一半：先按已归档摆好，别让玩家再点到「启动」
        if (maps::archive::isArchived(root))
            moveToArchivedGroup(instance, maps::archive::archivedGroup(maps::hallOfInstanceRoot(root)), true);
        CustomMessageBox::selectable(this, tr("归档未完成"), result.error(), QMessageBox::Warning, QMessageBox::Ok)->exec();
        return;
    }

    const auto hall = maps::hallOfInstanceRoot(root);
    const QString group = maps::archive::archivedGroup(hall);
    moveToArchivedGroup(instance, group, true);

    QString msg = tr("已归档「%1」，释放 %2 MiB。").arg(instance->name()).arg(result->freedBytes / (1024.0 * 1024.0), 0, 'f', 1);
    if (skippedBlockedFlame > 0)
        msg += QStringLiteral("（保留 %1 个不可自动重下的 CurseForge 模组）").arg(skippedBlockedFlame);
    statusBar()->showMessage(msg, 8000);
}

void MainWindow::moveToArchivedGroup(MinecraftInstance* instance, const QString& group, bool collapse)
{
    if (instance == nullptr)
        return;

    const QString id = instance->id();
    APPLICATION->instances()->setInstanceGroup(id, group);

    if (collapse) {
        const auto hall = maps::hallOfInstanceRoot(instance->instanceRoot());
        APPLICATION->instances()->on_GroupStateChanged(hallKeyPrefix(hall) + group, true);
    }

    updateHallCounts();
    refreshCurrentInstance();
    if (view != nullptr)
        view->update();
}

void MainWindow::purgeInstance(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return;

    const QString id = instance->id();

    QMessageBox box(QMessageBox::Warning, tr("彻底删除项目"),
                    tr("要彻底删除「%1」吗？\n\n"
                       "会一起删掉：存档与实例内容、评分、笔记、游玩时长、关联与设置。\n"
                       "这一步不可恢复；只想腾空间请用「归档」。")
                        .arg(instance->name()),
                    QMessageBox::NoButton, this);
    auto* deleteButton = box.addButton(tr("彻底删除"), QMessageBox::DestructiveRole);
    auto* cancelButton = box.addButton(tr("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(cancelButton);
    box.exec();
    if (box.clickedButton() != deleteButton)
        return;

    if (!checkLinkedInstances(id, this, tr("Deleting")))
        return;

    APPLICATION->settings()->set("SelectedInstance", QString());
    m_selectedInstance = nullptr;
    APPLICATION->instances()->deleteInstance(id);
    selectionBad();
    updateHallCounts();
}

void MainWindow::reinstallInstance(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return;

    const QString root = instance->instanceRoot();
    const auto info = maps::archive::readInfo(root);
    if (!info.isValid()) {
        CustomMessageBox::selectable(this, tr("无法重新安装"), tr("这个项目没有归档记录。"), QMessageBox::Warning, QMessageBox::Ok)
            ->exec();
        return;
    }

    bool ok = false;
    QStringList blockedFlameEntries;
    if (info.kind == maps::archive::Kind::Map) {
        const auto meta = maps::MapMeta::load(root);
        const QString archivePath = maps::MapRepository::resolveArchivePath(meta);
        if (meta.worlds.isEmpty() || archivePath.isEmpty()) {
            CustomMessageBox::selectable(this, tr("找不到源包"),
                                         tr("本地库里找不到这张图的压缩包。请先把原来的 zip 放回地图库，或重新导入。"),
                                         QMessageBox::Warning, QMessageBox::Ok)
                ->exec();
            return;
        }

        std::unique_ptr<Task> task =
            std::make_unique<maps::MapReinstallTask>(root, meta, false, archivePath, meta.variant);
        ProgressDialog dialog(this);
        ok = dialog.execWithTask(std::move(task)) == QDialog::Accepted;
    } else {
        auto packTask = std::make_unique<maps::archive::PackRestoreTask>(root, info);
        auto* packTaskRaw = packTask.get();
        connect(packTaskRaw, &Task::succeeded, this, [&blockedFlameEntries, packTaskRaw] {
            blockedFlameEntries = packTaskRaw->blockedEntries();
        });
        ProgressDialog dialog(this);
        ok = dialog.execWithTask(std::move(packTask)) == QDialog::Accepted;
    }

    if (!ok)
        return;

    maps::archive::markRestored(instance);
    updateHallCounts();
    refreshCurrentInstance();
    if (view != nullptr)
        view->update();
    if (!blockedFlameEntries.isEmpty()) {
        CustomMessageBox::selectable(
            this, tr("无法重新安装"),
            tr("其余模组已恢复，但以下 CurseForge 模组禁止第三方启动器直接下载，请手动下载后放入 mods 目录：\n%1")
                .arg(blockedFlameEntries.join(QLatin1Char('\n'))),
            QMessageBox::Warning, QMessageBox::Ok)
            ->exec();
    }
    statusBar()->showMessage(tr("「%1」已重新安装。").arg(instance->name()), 8000);
}

void MainWindow::updateLocalPackInstance(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return;

    if (instance->isRunning()) {
        CustomMessageBox::selectable(this, tr("更新整合包"),
                                     tr("「%1」正在运行，请先退出游戏再更新整合包。").arg(instance->name()),
                                     QMessageBox::Warning, QMessageBox::Ok)
            ->exec();
        return;
    }

    const QString archivePath = QFileDialog::getOpenFileName(
        this, tr("选择新版本整合包压缩包"), QDir::homePath(), tr("整合包压缩包 (*.zip *.mrpack *.7z)"));
    if (archivePath.isEmpty())
        return;

    QMessageBox confirm(QMessageBox::Question, tr("从压缩包更新整合包"),
                        tr("将使用「%1」增量更新「%2」：\n\n"
                           "• 保留存档（saves/）、游戏设置（options.txt）、截图与自装模组；\n"
                           "• 自动清理上一版受管清单中已移除的包内模组与脚本；\n"
                           "• 若压缩包含 mmc-pack.json，将备份旧文件后同步更新组件版本。")
                            .arg(QFileInfo(archivePath).fileName(), instance->name()),
                        QMessageBox::NoButton, this);
    auto* overwriteCfg = new QCheckBox(tr("同时覆盖已有配置文件（config/）"), &confirm);
    overwriteCfg->setChecked(false);
    confirm.setCheckBox(overwriteCfg);
    auto* updateBtn = confirm.addButton(tr("开始更新"), QMessageBox::AcceptRole);
    auto* cancelBtn = confirm.addButton(tr("取消"), QMessageBox::RejectRole);
    confirm.setDefaultButton(updateBtn);
    confirm.exec();
    if (confirm.clickedButton() != updateBtn)
        return;

    maps::localpack::Options options;
    options.overwriteConfigs = overwriteCfg->isChecked();

    maps::localpack::LocalPackUpdateTask task(instance->instanceRoot(), archivePath, options);
    ProgressDialog dialog(this);
    if (dialog.execWithTask(&task) != QDialog::Accepted)
        return;

    const auto stats = task.stats();
    maps::archive::markRestored(instance);
    instance->reloadSettings();
    if (stats.updatedComponents && instance->getPackProfile() != nullptr)
        instance->getPackProfile()->reload(Net::Mode::Offline);
    updateHallCounts();
    refreshCurrentInstance();
    if (view != nullptr)
        view->update();

    statusBar()->showMessage(tr("「%1」已更新：写入 %2 个文件，清理 %3 个旧包内文件，保留 %4 个已有配置。")
                                 .arg(instance->name())
                                 .arg(stats.copiedFiles)
                                 .arg(stats.removedStaleFiles)
                                 .arg(stats.skippedConfigs),
                             8000);
}

void MainWindow::on_actionExportInstanceZip_triggered()
{
    if (m_selectedInstance) {
        ExportInstanceDialog dlg(m_selectedInstance, this);
        dlg.exec();
    }
}

void MainWindow::on_actionExportInstanceMrPack_triggered()
{
    if (m_selectedInstance) {
        ExportPackDialog dlg(m_selectedInstance, this);
        dlg.exec();
    }
}

void MainWindow::on_actionExportInstanceFlamePack_triggered()
{
    if (m_selectedInstance) {
        if (auto cmp = m_selectedInstance->getPackProfile()->getComponent("net.minecraft");
            cmp && cmp->getVersionFile() && cmp->getVersionFile()->type == "snapshot") {
            QMessageBox msgBox(this);
            msgBox.setText("Snapshots are currently not supported by CurseForge modpacks.");
            msgBox.exec();
            return;
        }
        ExportPackDialog dlg(m_selectedInstance, this, ModPlatform::ResourceProvider::FLAME);
        dlg.exec();
    }
}

void MainWindow::on_actionRenameInstance_triggered()
{
    if (m_selectedInstance) {
        view->edit(view->currentIndex());
    }
}

void MainWindow::on_actionViewSelectedInstFolder_triggered()
{
    if (m_selectedInstance) {
        QString str = m_selectedInstance->instanceRoot();
        DesktopServices::openPath(QFileInfo(str));
    }
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    // Save the window state and geometry.
    APPLICATION->settings()->set("MainWindowState", QString::fromUtf8(saveState().toBase64()));
    APPLICATION->settings()->set("MainWindowGeometry", QString::fromUtf8(saveGeometry().toBase64()));
    event->accept();
    emit isClosing();
}

void MainWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        retranslateUi();
    }
    // 回到启动器窗口时比一次"哪些实例还是地图实例"：玩家可能刚在资源管理器里
    // 删掉/放进了一个 map.json，卡片应当当场换厅（04 P2 #42 ③）
    if (event->type() == QEvent::ActivationChange && isActiveWindow())
        refreshHallMembershipIfChanged();
    QMainWindow::changeEvent(event);
}

void MainWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);

    if (m_instanceToolBarChecked)
        return;
    m_instanceToolBarChecked = true;

    // QMainWindow::restoreState() 会把工具栏的**可见性和宽度**一起恢复。旧窗口状态里
    // 只要实例操作栏是隐藏的（或被压成 0 宽），主界面就只剩实例列表，看起来像"侧栏没了"，
    // 而且靠「视图」菜单重新勾选也会被下次启动的状态覆盖。
    // 这里在首次显示后延到事件循环下一轮复查（此时布局已经算过，width() 才是真值），
    // 只修不正常的情况，正常布局一行都不动。
    QTimer::singleShot(0, this, [this] {
        auto* bar = ui->instanceToolBar;
        if (bar == nullptr)
            return;

        qDebug().nospace() << "[map] 实例操作栏：visible=" << bar->isVisible() << " hidden=" << bar->isHidden()
                           << " size=" << bar->width() << "x" << bar->height();
        if (!bar->isHidden() && bar->width() >= 80)
            return;

        qWarning() << "[map] 实例操作栏被旧窗口状态隐藏/压扁，按默认位置重新停靠";
        addToolBar(Qt::RightToolBarArea, bar);
        bar->setMinimumWidth(140);
        bar->setMaximumWidth(QWIDGETSIZE_MAX);
        bar->show();
    });
}

void MainWindow::instanceActivated(QModelIndex index)
{
    if (!index.isValid())
        return;
    QString id = index.data(InstanceList::InstanceIDRole).toString();
    MinecraftInstance* inst = APPLICATION->instances()->getInstanceById(id);
    if (!inst)
        return;

    // 已归档：双击不是"启动"，而是把这个项目装回来
    if (maps::archive::isArchived(inst->instanceRoot())) {
        reinstallInstance(inst);
        return;
    }

    if (APPLICATION->settings()->get("EditInstanceOnDoubleClick").toBool()) {
        if (inst->canEdit()) {
            APPLICATION->showInstanceWindow(inst);
        } else {
            CustomMessageBox::selectable(
                this, tr("Instance not editable"),
                tr("This instance is not editable. It may be broken, invalid, or too old. Check logs for details."), QMessageBox::Critical)
                ->show();
        }
        return;
    }
    APPLICATION->launch(inst);
}

void MainWindow::on_actionLaunchInstance_triggered()
{
    if (m_selectedInstance && !m_selectedInstance->isRunning()) {
        if (maps::archive::isArchived(m_selectedInstance->instanceRoot())) {
            reinstallInstance(m_selectedInstance);
            return;
        }

        // 地图实例走这里（原生启动按钮 / 快捷键）：quickPlay 由 JoinWorldOnLaunch 设置驱动，
        // 老版本的 Agent 注入在这里补上，保证所有启动入口行为一致
        prepareMapLaunch(m_selectedInstance);
        APPLICATION->launch(m_selectedInstance);
    }
}

void MainWindow::on_actionKillInstance_triggered()
{
    if (m_selectedInstance && m_selectedInstance->isRunning()) {
        APPLICATION->kill(m_selectedInstance);
    }
}

void MainWindow::on_actionCreateInstanceShortcut_triggered()
{
    if (!m_selectedInstance)
        return;

    CreateShortcutDialog shortcutDlg(m_selectedInstance, this);
    if (!shortcutDlg.exec())
        return;
    shortcutDlg.createShortcut();
}

void MainWindow::taskEnd()
{
    QObject* sender = QObject::sender();
    if (sender == m_versionLoadTask)
        m_versionLoadTask = NULL;

    sender->deleteLater();
}

void MainWindow::startTask(Task* task)
{
    connect(task, &Task::succeeded, this, &MainWindow::taskEnd);
    connect(task, &Task::failed, this, &MainWindow::taskEnd);
    task->start();
}

void MainWindow::instanceChanged(const QModelIndex& current, [[maybe_unused]] const QModelIndex& previous)
{
    /**
     * 「编辑实例」的入口位置：
     *
     * 地图卡片显示时，编辑入口在卡片里（`MapInstanceBar` 的「编辑实例」按钮，无图标），
     * 原生操作栏里那条就摘掉 —— 同一件事摆两个按钮只会让人犹豫点哪个。
     * 只动工具栏，不动 `QAction` 的 visible：File 菜单里的「编辑…」仍然可用，
     * 快捷键（Ctrl+I）也不受影响。
     */
    auto setToolBarEdit = [this](bool hidden) {
        // 只隐藏工具栏条目：QAction 本身仍可见，菜单与快捷键（Ctrl+I）不受影响。
        // 不能再用 removeAction / insertAction —— 工具栏条目是包裹过的 QWidgetAction，
        // 按源 QAction 找不到它，会退化成「在末尾追加一个原生按钮」（11-28 样式走样就是这么来的）。
        ui->instanceToolBar->setEntryVisible(ui->actionEditInstance, !hidden);
    };

    if (!current.isValid()) {
        APPLICATION->settings()->set("SelectedInstance", QString());
        applyEmptyInstanceBar();
        ui->actionLaunchInstance->setVisible(true);
        selectionBad();
        return;
    }
    if (m_selectedInstance) {
        disconnect(m_selectedInstance, &BaseInstance::runningStatusChanged, this, &MainWindow::refreshCurrentInstance);
        disconnect(m_selectedInstance, &BaseInstance::profilerChanged, this, &MainWindow::refreshCurrentInstance);
    }
    QString id = current.data(InstanceList::InstanceIDRole).toString();
    m_selectedInstance = APPLICATION->instances()->getInstanceById(id);
    if (m_selectedInstance) {
        ui->instanceToolBar->setEnabled(true);
        setInstanceActionsEnabled(true);
        ui->actionLaunchInstance->setEnabled(m_selectedInstance->canLaunch());

        ui->actionKillInstance->setEnabled(m_selectedInstance->isRunning());
        ui->actionExportInstance->setEnabled(m_selectedInstance->canExport());
        m_nameLabel->setText(m_selectedInstance->name());
        m_statusLeft->setText(m_selectedInstance->getStatusbarDescription());
        updateStatusCenter();
        updateInstanceToolIcon(m_selectedInstance->iconKey());

        updateLaunchButton();

        // 地图卡片只属于地图厅：整合厅一律用 Prism 原版侧栏（2026-12-01 维护者要求）。
        // 归档的整合包原来靠地图卡片里的「重新安装」找回来，现在改为把原侧栏的
        // 「启动」就地改名成「重新安装」（见下面那段），卡片不再参与。
        const bool packHall = m_separateHalls && m_activeHall == maps::Hall::Packs;
        bool mapCardShown = false;
        if (m_mapBar != nullptr) {
            if (packHall)
                m_mapBar->updateInstance(nullptr);  // 清掉上一个厅残留的卡片状态
            else
                mapCardShown = m_mapBar->updateInstance(m_selectedInstance);
        }
        if (m_mapBarAction != nullptr) {
            m_mapBarAction->setVisible(mapCardShown);
            if (mapCardShown)
                m_mapBar->setVisible(true);
        }
        // 卡片出现时固定 280：只设 minimum 时，标题/加载器越长的实例把栏撑得越宽，
        // 切换实例就会看到宽度跳（2026-11-30 截图）。上限一起锁住。
        // **先定宽度再排版**：整合厅的图标是按"当前栏宽"铺开的，顺序反了会拿到地图厅的 280。
        const int targetMinW = mapCardShown ? 280 : 140;
        const int targetMaxW = mapCardShown ? 280 : QWIDGETSIZE_MAX;
        if (ui->instanceToolBar->minimumWidth() != targetMinW)
            ui->instanceToolBar->setMinimumWidth(targetMinW);
        if (ui->instanceToolBar->maximumWidth() != targetMaxW)
            ui->instanceToolBar->setMaximumWidth(targetMaxW);

        // 卡片出现才用「地图厅」那套排版；整合厅回到 Prism 原版（图标独占一行、原始字号）
        applyInstanceBarStyle(mapCardShown);
        if (m_aliasLabel != nullptr) {
            const QString alias = mapCardShown && m_mapBar != nullptr ? m_mapBar->aliasText() : QString();
            m_aliasLabel->setText(alias);
            m_aliasLabel->setToolTip(alias);
            m_aliasLabel->setVisible(mapCardShown && !alias.isEmpty());
        }
        ui->actionLaunchInstance->setVisible(!mapCardShown);

        // 已归档的整合包没有地图卡片可接管，原生启动按钮改成「重新安装」；
        // 地图实例的卡片在下面自己处理（这里设置了也看不见）。
        {
            const bool archived =
                mapCardShown && m_mapBar != nullptr ? m_mapBar->isArchived()
                                                    : maps::archive::isArchivedCached(m_selectedInstance->instanceRoot());
            ui->actionLaunchInstance->setText(archived ? tr("重新安装") : tr("&Launch"));
            if (archived)
                ui->actionLaunchInstance->setEnabled(true);
        }

        // 地图卡片自带「编辑实例」→ 原生那条让位；非地图实例（或没卡片）时恢复
        // 只看卡片里是否真有那个按钮：只有存档、没有 map.json 的实例照样是原生入口
        setToolBarEdit(m_mapBar != nullptr && m_mapBar->hasEditEntry());

        APPLICATION->settings()->set("SelectedInstance", m_selectedInstance->id());

        connect(m_selectedInstance, &BaseInstance::runningStatusChanged, this, &MainWindow::refreshCurrentInstance);
        connect(m_selectedInstance, &BaseInstance::profilerChanged, this, &MainWindow::refreshCurrentInstance);
    } else {
        APPLICATION->settings()->set("SelectedInstance", QString());
        if (m_mapBar != nullptr) {
            m_mapBar->updateInstance(nullptr);
            m_mapBar->setVisible(false);
        }
        // 隐藏/显示必须走 QWidgetAction：直接 widget->setVisible(false) 会被
        // QToolBar 从布局里摘掉，之后再把 widget 显示出来也回不到栏里（这就是
        // 「地图信息区一直不出现」的原因）。
        if (m_mapBarAction != nullptr)
            m_mapBarAction->setVisible(false);
        if (m_aliasLabel != nullptr) {
            m_aliasLabel->clear();
            m_aliasLabel->setVisible(false);
        }
        setToolBarEdit(false);
        ui->instanceToolBar->setMinimumWidth(140);
        ui->instanceToolBar->setMaximumWidth(QWIDGETSIZE_MAX);
        applyInstanceBarStyle(false);
        ui->actionLaunchInstance->setVisible(true);
        selectionBad();
        return;
    }
}

void MainWindow::instanceSelectRequest(QString id)
{
    // 导入/新建完成后的"选中我"：如果它落在另一个厅，先把厅切过去，
    // 否则用户看到的是一张空网格（实例被过滤掉了），以为导入失败。
    if (m_separateHalls) {
        if (auto* instance = APPLICATION->instances()->getInstanceById(id)) {
            const auto hall = maps::hallOfInstanceRoot(instance->instanceRoot());
            if (hall != m_activeHall)
                applyHall(hall, true);
        }
    }
    setSelectedInstanceById(id);
}

void MainWindow::instanceDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight)
{
    auto current = view->selectionModel()->currentIndex();
    QItemSelection test(topLeft, bottomRight);
    if (test.contains(current)) {
        instanceChanged(current, current);
    }
}

void MainWindow::selectionBad()
{
    // start by reseting everything...
    m_selectedInstance = nullptr;
    m_statusLeft->setText(tr("No instance selected"));

    statusBar()->clearMessage();
    ui->instanceToolBar->setEnabled(false);
    setInstanceActionsEnabled(false);
    updateLaunchButton();
    m_nameLabel->setText(tr("No Instance Selected"));
    updateInstanceToolIcon("default");

    // ...and then see if we can enable the previously selected instance
    setSelectedInstanceById(APPLICATION->settings()->get("SelectedInstance").toString());
}

void MainWindow::checkInstancePathForProblems()
{
    QString instanceFolder = APPLICATION->settings()->get("InstanceDir").toString();
    if (FS::checkProblemticPathJava(QDir(instanceFolder))) {
        QMessageBox warning(this);
        warning.setText(tr("Your instance folder contains \'!\' and this is known to cause Java problems!"));
        warning.setInformativeText(tr("You have now two options: <br/>"
                                      " - change the instance folder in the settings <br/>"
                                      " - move this installation of %1 to a different folder")
                                       .arg(BuildConfig.LAUNCHER_DISPLAYNAME));
        warning.setDefaultButton(QMessageBox::Ok);
        warning.exec();
    }
    auto tempFolderText =
        tr("This is a problem: <br/>"
           " - The launcher will likely be deleted without warning by the operating system <br/>"
           " - close the launcher now and extract it to a real location, not a temporary folder");
    QString pathfoldername = QDir(instanceFolder).absolutePath();
    if (pathfoldername.contains("Rar$", Qt::CaseInsensitive)) {
        QMessageBox warning(this);
        warning.setText(tr("Your instance folder contains \'Rar$\' - that means you haven't extracted the launcher archive!"));
        warning.setInformativeText(tempFolderText);
        warning.setDefaultButton(QMessageBox::Ok);
        warning.exec();
    } else if (pathfoldername.startsWith(QDir::tempPath()) || pathfoldername.contains("/TempState/")) {
        QMessageBox warning(this);
        warning.setText(tr("Your instance folder is in a temporary folder: \'%1\'!").arg(QDir::tempPath()));
        warning.setInformativeText(tempFolderText);
        warning.setDefaultButton(QMessageBox::Ok);
        warning.exec();
    }
}

void MainWindow::updateStatusCenter()
{
    m_statusCenter->setVisible(APPLICATION->settings()->get("ShowGlobalGameTime").toBool());

    /**
     * 总游戏时长 = 各实例累计时长之和，而不是 `playtime.cfg` 里那个 `TotalPlayTime` 计数器。
     *
     * 计数器记的是"本启动器自己跑过的会话"流水：启动 +1 次、退出累加一次；而实例的
     * `totalTimePlayed` 才是玩家会拿去对照的那份（实例页「游戏时间」、排序、卡片）。
     * 2026-11-29 实测两者差了一倍 —— 计数器 143,243 秒（39 时 47 分），实例合计
     * 251,332 秒（69 时 49 分）：差在**从别处搬来的历史时长**。`migrateTotalPlayTime()`
     * 只在迁移那天播种过一次，之后手工写进 `instance.cfg` 的历史（Final Paradox 31 时、
     * RC4 26 时是最明显的两条）再也进不了流水，于是总数看着"少了一半"。
     *
     * 按实例求和还有一个好处：删掉实例，总数跟着减，与界面里看到的东西始终一致。
     * 代价是每次重算 N 次（N = 实例数，本机 17 个），`totalTimePlayed()` 只是读内存里的
     * 设置对象，不用碰磁盘。见 [06 §167](06-变更记录.md)。
     */
    qint64 timePlayed = 0;
    if (auto* list = APPLICATION->instances(); list != nullptr) {
        const int count = list->count();
        for (int i = 0; i < count; ++i) {
            if (auto* instance = list->at(i))
                timePlayed += instance->totalTimePlayed();
        }
    }

    if (timePlayed > 0) {
        m_statusCenter->setText(
            tr("Total playtime: %1")
                .arg(Time::prettifyDuration(timePlayed, APPLICATION->settings()->get("ShowGameTimeWithoutDays").toBool())));
    } else {
        // 归零也要写出来：原来 0 走不进上面那个分支，标签会**一直留着上一次的数**。
        // 删掉最后一个实例、或把实例搬空之后，"总时长"不减反而不动，比显示 0 更让人怀疑。
        m_statusCenter->setText(tr("Total playtime: 0s"));
    }
}
// "Instance actions" are actions that require an instance to be selected (i.e. "new instance" is not here)
// Actions that also require other conditions (e.g. a running instance) won't be changed.
void MainWindow::setInstanceActionsEnabled(bool enabled)
{
    ui->actionEditInstance->setEnabled(enabled);
    ui->actionChangeInstGroup->setEnabled(enabled);
    ui->actionViewSelectedInstFolder->setEnabled(enabled);
    ui->actionExportInstance->setEnabled(enabled);
    ui->actionDeleteInstance->setEnabled(enabled);
    ui->actionCopyInstance->setEnabled(enabled);
    ui->actionCreateInstanceShortcut->setEnabled(enabled);
}

void MainWindow::refreshCurrentInstance()
{
    auto current = view->selectionModel()->currentIndex();
    instanceChanged(current, current);
}

void MainWindow::updateInstanceToolBarOrientation(Qt::Orientation orientation)
{
    ui->instanceToolBar->removeAction(ui->actionRenameInstance);
    ui->instanceToolBar->removeAction(ui->actionChangeInstIcon);

    if (orientation == Qt::Vertical) {
        m_instanceInfoWidget->setVisible(true);
    } else {
        m_instanceInfoWidget->setVisible(false);
        ui->instanceToolBar->insertActionBefore(m_instanceToolBarTopSeparator, ui->actionRenameInstance);
        ui->instanceToolBar->insertActionBefore(m_instanceToolBarTopSeparator, ui->actionChangeInstIcon);
    }
    // HACK: sync size (no, I don't know why this works)
    ui->instanceToolBar->resize(0, 0);
}

void MainWindow::handleInstanceRename(const QString& before, const QString& after)
{
    const auto newRoot = askToUpdateInstanceDirName(m_selectedInstance, before, after, this);
    if (newRoot.isEmpty()) {
        return;
    }

    auto oldID = m_selectedInstance->id();
    auto newID = QFileInfo(newRoot).fileName();
    QString origGroup(APPLICATION->instances()->getInstanceGroup(oldID));
    bool syncGroup = origGroup != GroupId() && oldID != newID;
    if (syncGroup) {
        APPLICATION->instances()->setInstanceGroup(oldID, GroupId());
    }

    refreshInstances();
    setSelectedInstanceById(newID);

    if (syncGroup) {
        APPLICATION->instances()->setInstanceGroup(newID, origGroup);
    }
}

// ── 地图启动器（docs/atlas）────────────────────────────────────

void MainWindow::chooseMapArchive()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("选择地图压缩包"), QString(),
        tr("Minecraft 地图 (*.zip *.rar *.7z *.tar *.gz);;所有文件 (*)"));
    if (!path.isEmpty())
        importMapArchive(path);
}

void MainWindow::openMapGallery()
{
    if (m_mapGallery == nullptr) {
        m_mapGallery = new maps::MapGalleryWindow(APPLICATION->instances(), this);
        m_mapGallery->setAttribute(Qt::WA_DeleteOnClose, false);
        connect(m_mapGallery, &maps::MapGalleryWindow::importRequested, this, &MainWindow::importMapArchive);
        connect(m_mapGallery, &maps::MapGalleryWindow::launchRequested, this, &MainWindow::launchMapInstance);
        connect(m_mapGallery, &maps::MapGalleryWindow::hallRequested, this,
                [this] { addInstanceViaPage(QStringLiteral("ctmmaps")); });
        connect(m_mapGallery, &maps::MapGalleryWindow::instanceOpenRequested, this, [this](const QString& instanceId) {
            if (APPLICATION->instances()->getInstanceById(instanceId) != nullptr)
                instanceActivated(APPLICATION->instances()->getInstanceIndexById(instanceId));
        });
    } else {
        m_mapGallery->page()->refresh();
    }

    m_mapGallery->show();
    m_mapGallery->raise();
    m_mapGallery->activateWindow();
}

void MainWindow::importMapArchive(const QString& archivePath)
{
    // 画廊里的「导入地图…」按钮不带路径：这里补一次文件选择，别拿空路径去扫
    if (archivePath.isEmpty()) {
        chooseMapArchive();
        return;
    }

    // 扫描是纯 IO，不落盘；大包会有短暂等待，先用等待光标
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto scanned = maps::MapArchiveScanner::scan(archivePath);
    QApplication::restoreOverrideCursor();

    if (!scanned) {
        CustomMessageBox::selectable(this, tr("导入地图"), scanned.error(), QMessageBox::Critical)->show();
        return;
    }
    if (scanned->worlds.isEmpty()) {
        // 拖错厅最常见的两种情况：整合包装进地图厅、资源包装进地图厅。
        // 这里把"下一步去哪"直接写出来，比只说"没找到世界"有用。
        const QString hint = m_separateHalls
                                 ? tr("这个压缩包里没有找到任何世界。\n"
                                      "如果它是整合包或资源包，请先切到工具栏右侧的「整合厅」再导入。")
                                 : tr("这个压缩包里没有找到任何世界。");
        CustomMessageBox::selectable(this, tr("导入地图"), hint, QMessageBox::Warning)->show();
        return;
    }

    const auto options = maps::MapImportDialog::ask(*scanned, this);
    if (!options)
        return;

    auto* task = new maps::MapImportTask(scanned->archivePath, *scanned, *options);
    instanceFromInstanceTask(task);

    // 导入是同步跑的（runModalTask 是模态），到这里实例已经提交
    refreshInstances();
    if (m_mapGallery != nullptr)
        m_mapGallery->page()->refresh();
}

void MainWindow::maybeUpdateHallLibrary()
{
    /**
     * 为什么放在启动时静默做，而不是等用户点开「CTM 地图」再做：
     *
     * 这条线路上每个请求都要借无头浏览器（3–10 秒），四个请求串起来二三十秒。
     * 用户在对话框里等着看列表，体验就是"卡住了"。把它挪到启动后台做，
     * 点开大厅时只读本地缓存 —— 打开即用；有新图时后台已经替用户拉好了。
     *
     * 条件：设置里开着自动更新，且缓存比 `MapHallUpdateDays` 天更旧（或没有）。
     */
    auto* settings = APPLICATION->settings();
    if (!settings->get("MapHallAutoUpdate").toBool())
        return;

    const auto snapshot = maps::HallCache::load();
    if (snapshot.isValid()) {
        // 详情覆盖不全（旧版同步留下的）不看年龄，立刻补
        const bool incomplete = !maps::HallCache::detailsCoverList(snapshot);
        if (!incomplete && snapshot.fetchedAt.isValid()) {
            const int days = std::max(1, settings->get("MapHallUpdateDays").toInt());
            const qint64 ageSeconds = snapshot.fetchedAt.secsTo(QDateTime::currentDateTimeUtc());
            if (ageSeconds < static_cast<qint64>(days) * 86400)
                return;
        }
    }

    qDebug() << "[hall] 后台更新地图库（静默，不影响界面）…";
    auto* api = new maps::HallAPI(this);
    connect(api, &maps::HallAPI::syncDone, this, [api](bool ok, const QString& message) {
        qDebug().noquote() << "[hall]" << (ok ? "更新完成：" : "更新失败：") << message;
        api->deleteLater();
    });
    api->syncLibrary();
}

void MainWindow::prepareMapLaunch(MinecraftInstance* instance, const QString& worldFolder)
{
    if (instance == nullptr)
        return;
    if (!QFile::exists(FS::PathCombine(instance->instanceRoot(), maps::MapMeta::fileName())))
        return;  // 不是地图实例，什么都不用做

    // 真正的准备工作只在 Application::launch 里做一次（五个启动入口共用同一条路径）。
    // 这里只做两件「界面侧」的事：
    //   1) 把「进入地图」选中的世界记下来，交给 prepareForLaunch 消费；
    //   2) 用纯函数 plan() 预判一次，把「为什么不自动进图」提前告诉玩家。
    if (!worldFolder.isEmpty())
        instance->setProperty("mapRequestedWorld", worldFolder);

    const auto planned = maps::MapLaunchPrep::plan(instance, maps::MapMeta::load(instance->instanceRoot()), worldFolder);
    if (planned.track == maps::MapLaunchPrep::Track::Plain && !planned.reason.isEmpty())
        statusBar()->showMessage(planned.reason, 8000);
}

void MainWindow::launchMapInstance(const QString& instanceId, const QString& worldFolder)
{
    auto* instance = APPLICATION->instances()->getInstanceById(instanceId);
    if (instance == nullptr)
        return;
    if (instance->isRunning()) {
        statusBar()->showMessage(tr("这个地图已经在运行了。"), 5000);
        return;
    }

    // 选中的世界要一路传到 Agent 参数里：只给 quickPlay 传 target 的话，
    // 老版本多世界包无论选哪个都会进第一个存档。
    prepareMapLaunch(instance, worldFolder);

    // 多世界时把选中的世界写进启动参数（processMinecraftArgs 优先读 target）
    if (!worldFolder.isEmpty() && instance->traits().contains(QStringLiteral("feature:is_quick_play_singleplayer"))) {
        auto target = std::make_shared<MinecraftTarget>();
        target->port = 0;
        target->world = worldFolder;
        APPLICATION->launch(instance, LaunchMode::Normal, target);
        return;
    }

    // 进图参数由 processMinecraftArgs 统一处理（target 优先，否则读 JoinWorldOnLaunch）
    APPLICATION->launch(instance);
}

void MainWindow::addInstanceViaPage(const QString& pageId)
{
    QString groupName = APPLICATION->settings()->get("LastUsedGroupForNewInstance").toString();

    NewInstanceDialog newInstDlg(groupName, QString(), {}, this, pageId);
    if (!newInstDlg.exec())
        return;

    APPLICATION->settings()->set("LastUsedGroupForNewInstance", newInstDlg.instGroup());
    APPLICATION->settings()->set("LastUsedInstDirForNewInstance", newInstDlg.instDir());

    InstanceTask* creationTask = newInstDlg.extractTask();
    if (creationTask) {
        instanceFromInstanceTask(creationTask);
    }
}
