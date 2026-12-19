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
#pragma once

#include <QList>
#include <QMetaObject>
#include <QString>
#include <QWidget>

class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLayout;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QTextBrowser;
class QVBoxLayout;
class MinecraftInstance;

namespace maps {

class StarRatingWidget;

/**
 * 实例操作栏里的「地图卡片」。
 *
 * 结构照 AIO 的 `#pane-detail`（`ui/app.js renderDetail` + `style.css .detail-inner`）：
 *
 *   中文名（次要色）
 *   徽章行：版本 / 语言 / 加载器 / 已完成（小 chip）
 *   动作行：「进入地图」（主）、「模组预设」、「编辑实例」
 *   风险提示
 *   ── 我的记录：评分（只读五颗星 + 3.5 / 5）+ 笔记预览（固定 4 行，支持 Markdown 渲染与滚动）
 *   ── 详情（游玩 / 上次 / 包体积 / 导入于 / 作者 / 系列）
 *
 * 版式：从「编辑实例」下面开始**顶对齐**，只在最底部留一个 stretch ——
 * 「我的记录」与「详情」的位置不随笔记长短、详情行数变动而上下跳（2026-12-02 维护者要求）。
 *
 * 「编辑实例」原来在原生操作栏底部（`actionEditInstance`，带齿轮图标）。地图卡片
 * 出现时原生那一条会让位（见 MainWindow::instanceChanged），两个一样的入口不同时出现。
 */
class MapInstanceBar : public QWidget {
    Q_OBJECT

   public:
    explicit MapInstanceBar(QWidget* parent = nullptr);

    /**
     * 跟随主窗口选中实例刷新。
     * @return true 表示这块卡片接管了「启动」这个主操作（调用方应隐藏原生启动按钮）
     */
    bool updateInstance(MinecraftInstance* instance);

    /**
     * 卡片里是否有「编辑实例」入口（= 这是个地图实例）。
     *
     * 有的话原生操作栏里的「编辑」要让位（`MainWindow::instanceChanged`）；
     * 只有存档、没有 map.json 的实例不显示这个按钮，原生那条也照旧。
     */
    bool hasEditEntry() const { return m_isMapInstance; }

    /// 中文别名（来自 notes.json）；主窗口把它放到实例名下面，卡片里不再重复
    QString aliasText() const { return m_aliasText; }

    /// 当前实例是否已归档（供主窗口复用，避免重复查磁盘）
    bool isArchived() const { return m_archived; }

    /**
     * 地图厅里**没有选中**任何实例时的占位状态。
     *
     * 目的是让右侧栏的骨架与「选中一张地图」时一致（同样的按钮、同样的分区），
     * 而不是退回整合厅那套原生动作列表 —— 换厅/取消选中时版式不跳。
     * 所有操作都禁用；详情卡藏起来（没数据时一张空表更难看）。
     */
    void showEmptyState();

   signals:
    void launchRequested(const QString& instanceId, const QString& worldFolder);
    /// 已归档：主按钮变成「重新安装」
    void reinstallRequested(const QString& instanceId);

   private:
    struct RowWidgets {
        QLabel* key = nullptr;
        QLabel* value = nullptr;
        bool optional = false;
        bool active = false;
    };

    void buildUi();
    /// 地图实例：map.json + notes.json 的全量信息
    void showMapCard(MinecraftInstance* instance);
    /// 非地图实例但至少有一个存档：轻量卡片，别退回纯原版
    void showWorldCard(MinecraftInstance* instance, const QStringList& worlds);

    void addChip(const QString& text, const QColor& color);
    void clearChips();
    QLabel* addSection(const QString& title);
    void setRow(const QString& key, const QString& value, const QString& tooltip = {}, bool optional = false);
    void clearRows();
    void refreshLaunchButton(bool running);
    /// 按 Markdown 渲染 m_noteRaw，固定占 4 行（紧凑态 3 行）高度；无论有没有笔记都占满这块高度
    void updateNotePreview();
    /// 仅更新笔记区高度（窗口变矮切紧凑态时调用，不重渲染 Markdown）
    void updateNoteHeight();
    /// 窗口/侧栏变矮时收掉次要信息，避免任何一行被压扁
    void updateCompactMode();

    QWidget* m_chipBox = nullptr;
    QLayout* m_chipLayout = nullptr;
    QList<QLabel*> m_chipPool;
    int m_activeChipCount = 0;

    QPushButton* m_launch = nullptr;
    QPushButton* m_presets = nullptr;
    /// 「编辑实例」：从原生操作栏上移到卡片里（图标去掉，与「模组预设」齐平）
    QPushButton* m_edit = nullptr;
    QLabel* m_notice = nullptr;

    QLabel* m_recordHead = nullptr;
    StarRatingWidget* m_stars = nullptr;
    QLabel* m_ratingValue = nullptr;
    QTextBrowser* m_note = nullptr;
    QLabel* m_detailHead = nullptr;
    QWidget* m_rowsBox = nullptr;
    QGridLayout* m_rows = nullptr;
    QList<RowWidgets> m_rowPool;
    int m_activeRowCount = 0;

    QString m_aliasText;
    /// 笔记原文（Markdown）
    QString m_noteRaw;
    /// 紧凑态：笔记 3 行 + 隐藏作者/系列这类次要行
    bool m_compact = false;

    QString m_instanceId;
    MinecraftInstance* m_instance = nullptr;
    QString m_selectedWorld;
    bool m_isMapInstance = false;
    bool m_archived = false;
    QMetaObject::Connection m_runningHook;

   protected:
    void resizeEvent(QResizeEvent* event) override;
};

}  // namespace maps
