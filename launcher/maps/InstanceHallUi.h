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

#include <QWidget>

#include "MapHall.h"

class QLabel;
class QPushButton;

namespace maps {

/**
 * 「地图厅 / 整合厅」分段切换器。
 *
 * 为什么自己做而不用 QTabBar：它要塞进主工具栏（账号左边），
 * QTabBar 自带边框与基线，在工具栏里会显出一条多余的横线；
 * 而且我们想要的是"胶囊里两段 + 各自计数"，不是页签。
 *
 * 颜色全部取自 palette（`Base` / `Highlight` / `WindowText`），深浅两套主题都不用改代码。
 */
class InstanceHallTabs : public QWidget {
    Q_OBJECT

   public:
    explicit InstanceHallTabs(QWidget* parent = nullptr);

    void setActive(Hall hall);
    Hall active() const { return m_active; }
    /// 段里显示的那个数字（该厅的实例数）
    void setCount(Hall hall, int count);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

   signals:
    void hallChanged(Hall hall);

   protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

   private:
    void recomputeLayout();
    QString labelFor(Hall hall) const;
    QRect segmentRect(int index) const;
    int indexAt(const QPoint& pos) const;

    Hall m_active = Hall::Maps;
    int m_counts[2] = { 0, 0 };
    int m_segmentWidth[2] = { 0, 0 };
    int m_contentWidth = 0;
    int m_hover = -1;
};

/**
 * 厅的空状态。
 *
 * 空网格不能只是一片空白 —— 玩家会以为"东西丢了 / 加载失败"。
 * 这里照大厅失败页那套「发生了什么 / 现在能做什么」给一句话 + 一个主按钮。
 */
class InstanceHallEmptyState : public QWidget {
    Q_OBJECT

   public:
    explicit InstanceHallEmptyState(Hall hall, QWidget* parent = nullptr);

    /// 关掉分厅后（回退模式）换一套通用文案
    void setSeparated(bool separated);

   signals:
    void primaryAction();

   protected:
    void changeEvent(QEvent* event) override;

   private:
    void retranslate();

    Hall m_hall;
    bool m_separated = true;
    QLabel* m_title = nullptr;
    QLabel* m_hint = nullptr;
    QPushButton* m_button = nullptr;
};

}  // namespace maps
