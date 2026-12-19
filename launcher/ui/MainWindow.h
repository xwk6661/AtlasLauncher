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

#pragma once

#include <QFont>
#include <QMainWindow>
#include <QProcess>
#include <QTimer>

class QVBoxLayout;
class QHBoxLayout;

#include "maps/MapHall.h"
#include "minecraft/auth/MinecraftAccount.h"

class EditableLabel;
class LaunchController;
class QImage;
class QLabel;
class QStackedWidget;
class QTextEdit;
class QToolButton;
class InstanceProxyModel;
class MinecraftInstance;
class MinecraftLauncher;
class BaseProfilerFactory;
class InstanceView;
class KonamiCode;

namespace maps {
class MapGalleryWindow;
class MapInstanceBar;
class InstanceHallTabs;
class InstanceHallEmptyState;
}
class InstanceTask;

namespace Ui {
class MainWindow;
}
class MainWindow : public QMainWindow {
    Q_OBJECT

   public:
    explicit MainWindow(QWidget* parent = 0);
    ~MainWindow();

    bool eventFilter(QObject* obj, QEvent* ev) override;
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

    void checkInstancePathForProblems();

    void updatesAllowedChanged(bool allowed);

    void processURLs(QList<QUrl> urls);
   signals:
    void isClosing();

   protected:
    QMenu* createPopupMenu() override;

   private slots:
    void onCatToggled(bool);

    void onCatChanged(int);

    void on_actionAbout_triggered();

    void on_actionAddInstance_triggered();

    void on_actionREDDIT_triggered();

    void on_actionMATRIX_triggered();

    void on_actionDISCORD_triggered();

    void on_actionCopyInstance_triggered();

    void on_actionChangeInstGroup_triggered();

    void on_actionChangeInstIcon_triggered();
    /// 从 CurseForge / Modrinth 抓一张图标（右键菜单，手动）
    void on_actionFetchInstanceIcon_triggered();
    /// 更改图标 → 获取图标 → 从 CTMMaps 获取（已绑定的那张图的封面，缓存优先）
    void fetchIconFromCtmmaps();
    /// 更改图标 → 获取图标 → 从本地地图获取（存档 / 地图归档里的 icon.png）
    void fetchIconFromLocalMap();
    /// 更改图标 → 获取图标 → 从本地整合包获取（minecraft/icon.png 等）
    void fetchIconFromLocalPack();

    void on_actionViewLauncherRootFolder_triggered();

    void on_actionViewInstanceFolder_triggered();
    void on_actionViewCentralModsFolder_triggered();

    void on_actionViewIconThemeFolder_triggered();
    void on_actionViewWidgetThemeFolder_triggered();
    void on_actionViewCatPackFolder_triggered();
    void on_actionViewIconsFolder_triggered();
    void on_actionViewLogsFolder_triggered();
    void on_actionViewJavaFolder_triggered();
    void on_actionViewTemplateFolder_triggered();

    void on_actionViewSkinsFolder_triggered();

    void on_actionViewSelectedInstFolder_triggered();

    void refreshInstances();

    void checkForUpdates();

    void on_actionSettings_triggered();

    void on_actionManageSkins_triggered();

    void on_actionManageAccounts_triggered();

    void on_actionReportBug_triggered();

    void on_actionClearMetadata_triggered();

#ifdef Q_OS_MAC
    void on_actionAddToPATH_triggered();
#endif

    void on_actionOpenWiki_triggered();

    void on_actionLaunchInstance_triggered();

    void on_actionKillInstance_triggered();

    void on_actionDeleteInstance_triggered();

    void deleteGroup(QString group);
    void renameGroup(QString group);
    void undoTrashInstance();

    inline void on_actionExportInstance_triggered() { on_actionExportInstanceZip_triggered(); }
    void on_actionExportInstanceZip_triggered();
    void on_actionExportInstanceMrPack_triggered();
    void on_actionExportInstanceFlamePack_triggered();

    void on_actionRenameInstance_triggered();

    void on_actionEditInstance_triggered();

    void on_actionCreateInstanceShortcut_triggered();

    void taskEnd();

    /**
     * called when an icon is changed in the icon model.
     */
    void iconUpdated(QString);

    void showInstanceContextMenu(const QPoint&);

    void updateMainToolBar();

    void updateLaunchButton();

    void updateThemeMenu();

    void instanceActivated(QModelIndex);

    void instanceChanged(const QModelIndex& current, const QModelIndex& previous);

    void instanceSelectRequest(QString id);

    void instanceDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight);

    void selectionBad();

    void startTask(Task* task);

    void defaultAccountChanged();

    void changeActiveAccount();

    void repopulateAccountsMenu();

    void konamiTriggered();

    void globalSettingsClosed();

    void setStatusBarVisibility(bool);

    void lockToolbars(bool);

#ifndef Q_OS_MAC
    void keyReleaseEvent(QKeyEvent* event) override;
#endif

    void refreshCurrentInstance();

   private:
    void retranslateUi();

    void updateInstanceToolBarOrientation(Qt::Orientation orientation);

    void addInstance(const QString& url = QString(), const QMap<QString, QString>& extra_info = {});
    void setCatBackground(bool enabled);
    void updateCatState();
    void updateInstanceToolIcon(QString new_icon);
    void setSelectedInstanceById(const QString& id);
    void updateStatusCenter();
    /// 没有选中实例时右侧栏的形态：地图厅保留卡片骨架，整合厅回到原生动作列表
    void applyEmptyInstanceBar();
    /// 右侧栏两种形态：地图厅=大图标+名称同排+「更多…」；整合厅=Prism 原版（图标独占一行）。
    /// 只切样式与动作清单，不动控件身份（改名/图标/别名状态都只有一份）
    void applyInstanceBarStyle(bool mapMode);
    void setInstanceActionsEnabled(bool enabled);

    void runModalTask(Task* task);
    /// 启动后静默给「有平台关联但图标不是平台给的」实例补图标（每实例只试一次）
    void maybeFetchMissingPackIcons();
    /// 把一张本地图片装成选中实例的图标（键名前缀 AtlasMap_ / AtlasPack_）
    void installIconFromPath(const QString& path, const QString& prefix);
    /// 同上，但来源是内存里的图（CTMMaps 封面）
    void installIconFromImage(const QImage& image, const QString& prefix);
    void fetchPackIconQueue(const QStringList& instanceIds);
    void instanceFromInstanceTask(InstanceTask* task);

    // ── 地图启动器入口（docs/atlas）──────────────────────────
    void openMapGallery();
    void chooseMapArchive();
    void importMapArchive(const QString& archivePath);
    void launchMapInstance(const QString& instanceId, const QString& worldFolder = {});
    /// 地图实例启动前的准备 + 把「为什么不自动进图」说给玩家听。
    /// 真正的落地逻辑在 MapLaunchPrep::prepareForLaunch（Application::launch 也会调一次，
    /// 保证从实例窗口 / 快捷方式启动时同样生效），这里只负责取世界与提示。
    /// 启动后静默更新大厅数据（点开大厅只读本地）
    void maybeUpdateHallLibrary();
    void prepareMapLaunch(MinecraftInstance* instance, const QString& worldFolder = {});
    /// 打开「添加实例」对话框并定位到指定来源页（页 id 见 BasePage::id()）
    void addInstanceViaPage(const QString& pageId);

    void handleInstanceRename(const QString& before, const QString& after);

    // ── 归档 / 清理空间（maps/MapProjectArchive）────────────────
    /// 选中实例的「清理空间…」：默认归档，删除在二级确认里
    void cleanupSelectedInstance();
    /// 把归档项目装回来（地图重解存档 / 整合包重下官方模组），成功后回原分组
    void reinstallInstance(MinecraftInstance* instance);
    /// 从本地压缩包增量更新自打包整合包（保留存档、配置与自装模组）
    void updateLocalPackInstance(MinecraftInstance* instance);
    /// 彻底删除实例目录与归档标记（不走回收站，否则没省空间）
    void purgeInstance(MinecraftInstance* instance);
    /// 归档成功后把实例移进底部「已完成 / 已归档」组并默认折叠
    void moveToArchivedGroup(MinecraftInstance* instance, const QString& group, bool collapse);

   private:
    Ui::MainWindow* ui;
    // these are managed by Qt's memory management model!
    /// 当前厅的实例视图。切换厅时改指向（两个厅各自持有一个，见 m_halls）
    InstanceView* view = nullptr;
    InstanceProxyModel* proxymodel = nullptr;

    /**
     * 一个厅的界面与状态。
     *
     * 两个厅共享同一个 `InstanceList` 源模型，各自持一个 `InstanceProxyModel` 做过滤，
     * 各自一个 `InstanceView`（各自的滚动位置、折叠状态、选中），装进各自的
     * `QStackedWidget`（第一页网格、第二页空态）。
     */
    struct HallUi {
        QStackedWidget* page = nullptr;
        InstanceView* view = nullptr;
        InstanceProxyModel* proxy = nullptr;
        maps::InstanceHallEmptyState* empty = nullptr;
        /// 切走时记住这个厅选中的实例 id，切回来恢复
        QString selectedId;
    };
    HallUi& hallUi(maps::Hall hall) { return m_halls[maps::hallIndex(hall)]; }

    void buildHall(maps::Hall hall);
    /// 真正切换：换 view/proxy、换页、回填选中
    void applyHall(maps::Hall hall, bool rememberCurrent);
    void setActiveHall(maps::Hall hall);
    /// 回退开关：关掉后只显示一个格子（含全部实例），切换器隐藏
    void applyHallSeparation(bool separated);
    void updateHallCounts();
    /// 只清界面，不动选中设置（selectionBad 会回填全局 SelectedInstance，切厅时不能用它）
    void clearSelectionUi();
    /// 在当前厅里选中；实例属于另一个厅时返回 false
    bool selectInActiveHall(const QString& id);

    /**
     * 分厅之后的三件"跨厅"事（[04 P2 #42](04-进度与待办.md)）：
     *   - 拖放守卫：目标组里只有另一个厅的实例时，拒绝并说明"拖过去不会换厅"；
     *   - 折叠状态按厅存：键前缀 `maps::` / `packs::`，同名组在两厅各自折叠；
     *   - `map.json` 被外部增删后重新判定归属：窗口重新获得焦点时比一次指纹，
     *     变了就让两个厅各自 invalidate 一遍，不用重启。
     */
    bool canDropIntoGroup(const QString& group, maps::Hall hall);
    static QString hallKeyPrefix(maps::Hall hall);
    /// 当前"哪些实例算地图实例"的快照；用来判断要不要重算归属
    QString hallMembershipFingerprint() const;
    void refreshHallMembershipIfChanged();
    /// 视图菜单里的「排序方式」（作用于当前厅，两个厅各记一份）
    void buildHallSortMenu();
    void applyHallSortMode(const QString& mode);
    void updateHallSortMenu();

    HallUi m_halls[2];
    maps::Hall m_activeHall = maps::Hall::Maps;
    /// 上一次算出来的「地图实例 id 列表」，用于发现 map.json 被外部增删
    QString m_hallFingerprint;
    /// 视图菜单里「排序方式」的三个勾选项（作用于当前厅）
    QAction* m_sortNameAction = nullptr;
    QAction* m_sortLastLaunchAction = nullptr;
    QAction* m_sortPlaytimeAction = nullptr;
    maps::InstanceHallTabs* m_hallTabs = nullptr;
    /// 工具栏里的显隐只能走 QWidgetAction（直接 setVisible 会被 QToolBar 摘掉，回不来）
    QAction* m_hallTabsAction = nullptr;
    QAction* m_hallGapAction = nullptr;
    QStackedWidget* m_hallStack = nullptr;
    bool m_separateHalls = true;

    /// 实例操作栏里的地图信息区（选中的是地图实例时才显示）
    maps::MapInstanceBar* m_mapBar = nullptr;
    QAction* m_mapBarAction = nullptr;
    /// 地图画廊独立窗口（次要入口；主界面在原生实例列表里直接看地图信息）
    maps::MapGalleryWindow* m_mapGallery = nullptr;
    /// 实例操作栏自检是否已跑过（旧窗口状态可能把它藏起来）
    bool m_instanceToolBarChecked = false;
    QLabel* m_statusLeft = nullptr;
    QLabel* m_statusCenter = nullptr;
    QToolButton* m_changeIconButton = nullptr;
    QAction* m_instanceToolBarTopSeparator = nullptr;
    QAction* m_instanceInfoWidget = nullptr;
    /// 头像 + 名称 + 别名所在的容器；两个页面各有一套布局，切厅时把同一批控件搬过去
    QWidget* m_infoWidget = nullptr;
    QVBoxLayout* m_infoHostLayout = nullptr;
    QWidget* m_prismInfoPage = nullptr;
    QVBoxLayout* m_prismInfoLayout = nullptr;
    QWidget* m_mapInfoPage = nullptr;
    QHBoxLayout* m_mapInfoLayout = nullptr;
    /// 地图厅页右侧那列「名称 / 别名」（两行贴合、整列垂直居中）
    QVBoxLayout* m_nameColumnLayout = nullptr;
    /// 原始字号：放大/还原都以它为基准
    QFont m_baseNameFont;
    QFont m_baseAliasFont;
    bool m_instanceBarStyleSet = false;
    bool m_instanceBarMapMode = false;
    EditableLabel* m_nameLabel = nullptr;
    /// 中文别名（notes.json）：放在实例名下面，顶部图标那一行的右侧（仅地图厅）
    QLabel* m_aliasLabel = nullptr;
    QToolButton* helpMenuButton = nullptr;
    KonamiCode* secretEventFilter = nullptr;

    MinecraftInstance* m_selectedInstance = nullptr;
    QString m_currentInstIcon;

    // managed by the application object
    Task* m_versionLoadTask = nullptr;
};
