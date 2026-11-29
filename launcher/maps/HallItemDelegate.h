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

#include <QHash>
#include <QPixmap>
#include <QSet>
#include <QStyledItemDelegate>

#include "HallTypes.h"

namespace maps {

/**
 * 大厅列表的行：照 AIO `.hall-row` 的四栏（封面 / 标题+chip+一句话 / 数据 / 动作）。
 *
 * ## 为什么是 delegate 而不是 item-widget
 *
 * 原来每行一个 `HallRow` 控件塞进 `QListWidget`：整库 2287 行就是 2287 个 QWidget，
 * 每行还带 5–6 个 QLabel，滚动时全都要参与布局与绘制 —— 行数一多就掉帧
 * （[04 P2 #33](04-进度与待办.md)）。delegate 只画可见的十几行，控件数量与行数无关。
 *
 * ## 观感怎么保持
 *
 * 尺寸与颜色全部沿用原来的常量与 `MapStyle` / `MapTheme` 的口径：外边距 12/10、
 * 封面 132×74、标题用 `cardTitleFont`、chip 用 `chipStyle` 那套（圆角 4、内边距 1×6、
 * 11px、36/90 两层透明度）、次要行用禁用态前景色。唯一的"看得见的差别"是标题改成
 * 尾部省略号（原来是 QLabel 直接截断，半个字也会被切掉）。
 */
class HallItemDelegate : public QStyledItemDelegate {
    Q_OBJECT

   public:
    /**
     * 三个指针都指向大厅页自己的成员（`m_items` / `m_localSlugs` / `m_covers`），
     * 页面活着就一直有效；数据变了只需 `viewport()->update()`。
     */
    HallItemDelegate(const QList<HallItem>* items, const QSet<QString>* localSlugs, const QHash<QString, QPixmap>* covers,
                     QObject* parent = nullptr);

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

    /// 一行的固定高度（= 封面高 + 上下外边距），列表与页面都用这个值算可视区
    static int rowHeight();

   private:
    QPixmap coverFor(const HallItem& item) const;

    const QList<HallItem>* m_items = nullptr;
    const QSet<QString>* m_localSlugs = nullptr;
    const QHash<QString, QPixmap>* m_covers = nullptr;
};

}  // namespace maps
