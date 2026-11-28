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
#include "InstanceHallUi.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

namespace maps {

namespace {

constexpr int kTabsHeight = 28;
constexpr int kSegmentPadding = 14;

}  // namespace

InstanceHallTabs::InstanceHallTabs(QWidget* parent) : QWidget(parent)
{
    setFocusPolicy(Qt::ClickFocus);
    setCursor(Qt::PointingHandCursor);
    setAccessibleName(tr("地图厅 / 整合厅切换"));
    recomputeLayout();
}

QString InstanceHallTabs::labelFor(Hall hall) const
{
    return hall == Hall::Maps ? tr("地图厅") : tr("整合厅");
}

void InstanceHallTabs::recomputeLayout()
{
    const QFontMetrics fm(font());
    int total = 2;  // 容器左右各 1px 内缩
    for (int i = 0; i < 2; ++i) {
        const Hall hall = i == 0 ? Hall::Maps : Hall::Packs;
        const QString text = labelFor(hall) + QStringLiteral("  ") + QString::number(m_counts[i]);
        m_segmentWidth[i] = fm.horizontalAdvance(text) + kSegmentPadding * 2;
        total += m_segmentWidth[i];
    }
    m_contentWidth = total;
    updateGeometry();
    update();
}

void InstanceHallTabs::setActive(Hall hall)
{
    if (m_active == hall)
        return;
    m_active = hall;
    update();
}

void InstanceHallTabs::setCount(Hall hall, int count)
{
    const int index = hallIndex(hall);
    if (m_counts[index] == count)
        return;
    m_counts[index] = count;
    recomputeLayout();
}

QSize InstanceHallTabs::sizeHint() const
{
    return { m_contentWidth, kTabsHeight };
}

QRect InstanceHallTabs::segmentRect(int index) const
{
    const int top = (height() - (kTabsHeight - 4)) / 2;
    const int h = kTabsHeight - 4;
    int x = 2;
    for (int i = 0; i < index; ++i)
        x += m_segmentWidth[i];
    return { x, top, m_segmentWidth[index], h };
}

int InstanceHallTabs::indexAt(const QPoint& pos) const
{
    for (int i = 0; i < 2; ++i) {
        if (segmentRect(i).contains(pos))
            return i;
    }
    return -1;
}

void InstanceHallTabs::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QPalette pal = palette();
    const QRect outer = rect().adjusted(0, (height() - kTabsHeight) / 2, -1, -(height() - kTabsHeight) / 2);

    QColor background = pal.color(QPalette::Base);
    background.setAlpha(170);
    p.setPen(QPen(pal.color(QPalette::Mid), 1));
    p.setBrush(background);
    p.drawRoundedRect(outer, 7, 7);

    for (int i = 0; i < 2; ++i) {
        const QRect seg = segmentRect(i);
        const bool active = static_cast<int>(m_active) == i;

        if (active) {
            p.setPen(Qt::NoPen);
            p.setBrush(pal.color(QPalette::Highlight));
            p.drawRoundedRect(seg, 5, 5);
        } else if (m_hover == i) {
            QColor hover = pal.color(QPalette::WindowText);
            hover.setAlpha(22);
            p.setPen(Qt::NoPen);
            p.setBrush(hover);
            p.drawRoundedRect(seg, 5, 5);
        }

        const Hall hall = i == 0 ? Hall::Maps : Hall::Packs;
        const QString label = labelFor(hall);
        const QString count = QString::number(m_counts[i]);

        QColor textColor = active ? pal.color(QPalette::HighlightedText) : pal.color(QPalette::WindowText);
        QColor countColor = textColor;
        if (active) {
            countColor.setAlpha(170);
        } else {
            textColor.setAlpha(210);
            countColor.setAlpha(130);
        }

        const QFontMetrics fm(font());
        const int labelWidth = fm.horizontalAdvance(label);
        const int countWidth = fm.horizontalAdvance(count);
        const int gap = 6;
        const int contentWidth = labelWidth + gap + countWidth;
        const int startX = seg.center().x() - contentWidth / 2;

        p.setFont(font());
        p.setPen(textColor);
        p.drawText(QRect(startX, seg.top(), labelWidth, seg.height()), Qt::AlignLeft | Qt::AlignVCenter, label);
        p.setPen(countColor);
        p.drawText(QRect(startX + labelWidth + gap, seg.top(), countWidth, seg.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   count);
    }
}

void InstanceHallTabs::mousePressEvent(QMouseEvent* event)
{
    const int index = indexAt(event->position().toPoint());
    if (index < 0) {
        QWidget::mousePressEvent(event);
        return;
    }
    const Hall hall = index == 0 ? Hall::Maps : Hall::Packs;
    if (hall != m_active) {
        setActive(hall);
        emit hallChanged(hall);
    }
    event->accept();
}

void InstanceHallTabs::mouseMoveEvent(QMouseEvent* event)
{
    const int index = indexAt(event->position().toPoint());
    if (index != m_hover) {
        m_hover = index;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void InstanceHallTabs::leaveEvent(QEvent* event)
{
    if (m_hover != -1) {
        m_hover = -1;
        update();
    }
    QWidget::leaveEvent(event);
}

void InstanceHallTabs::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
        const Hall hall = m_active == Hall::Maps ? Hall::Packs : Hall::Maps;
        setActive(hall);
        emit hallChanged(hall);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void InstanceHallTabs::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        setAccessibleName(tr("地图厅 / 整合厅切换"));
        recomputeLayout();
    }
    QWidget::changeEvent(event);
}

InstanceHallEmptyState::InstanceHallEmptyState(Hall hall, QWidget* parent) : QWidget(parent), m_hall(hall)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(32, 32, 32, 32);
    layout->setSpacing(0);

    layout->addStretch(1);

    m_title = new QLabel(this);
    QFont titleFont = font();
    titleFont.setBold(true);
    if (titleFont.pointSizeF() > 0)
        titleFont.setPointSizeF(titleFont.pointSizeF() * 1.25);
    m_title->setFont(titleFont);
    m_title->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_title, 0, Qt::AlignHCenter);

    layout->addSpacing(8);

    m_hint = new QLabel(this);
    m_hint->setWordWrap(true);
    m_hint->setAlignment(Qt::AlignCenter);
    m_hint->setForegroundRole(QPalette::PlaceholderText);
    m_hint->setMaximumWidth(460);
    layout->addWidget(m_hint, 0, Qt::AlignHCenter);

    layout->addSpacing(18);

    m_button = new QPushButton(this);
    m_button->setCursor(Qt::PointingHandCursor);
    m_button->setMinimumWidth(120);
    connect(m_button, &QPushButton::clicked, this, &InstanceHallEmptyState::primaryAction);
    layout->addWidget(m_button, 0, Qt::AlignHCenter);

    layout->addStretch(1);

    retranslate();
}

void InstanceHallEmptyState::setSeparated(bool separated)
{
    if (m_separated == separated)
        return;
    m_separated = separated;
    retranslate();
}

void InstanceHallEmptyState::retranslate()
{
    if (!m_separated) {
        m_title->setText(tr("还没有实例"));
        m_hint->setText(tr("把压缩包拖进来，或点右上角的「添加实例」。"));
        m_button->setText(tr("添加实例…"));
        return;
    }

    if (m_hall == Hall::Maps) {
        m_title->setText(tr("地图厅还是空的"));
        m_hint->setText(tr("把地图压缩包（zip / rar / 7z）拖进来，或点「添加实例 → 导入地图…」。\n"
                           "导入后会按存档推断版本，并建一个只属于这张图的实例。"));
        m_button->setText(tr("导入地图…"));
    } else {
        m_title->setText(tr("整合厅还是空的"));
        m_hint->setText(tr("把整合包拖进来，或点「添加实例」从 Modrinth / CurseForge / 本地导入。\n"
                           "这类实例不会出现在地图厅里。"));
        m_button->setText(tr("新建实例…"));
    }
}

void InstanceHallEmptyState::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

}  // namespace maps
