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
#include "HallItemDelegate.h"

#include <QApplication>
#include <QPainter>
#include <QPixmapCache>

#include "MapCoverLoader.h"
#include "MapStyle.h"
#include "MapTextUtils.h"
#include "MapTheme.h"

namespace maps {
namespace {

constexpr int kMarginX = 12;   // 原 HallRow 的 contentsMargins
constexpr int kMarginY = 10;
constexpr int kGap = 12;       // 封面与文字列之间
constexpr int kLineGap = 3;    // 文字列内部行距
constexpr int kCoverW = 132;   // AIO .hall-row-cover
constexpr int kCoverH = 74;

/// 占位封面按标题缓存：不缓存的话每帧都要重画一遍色块与首字母
QPixmap cachedPlaceholder(const QString& title)
{
    const QString key = QStringLiteral("hallph:%1:%2x%3").arg(title).arg(kCoverW).arg(kCoverH);
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap))
        return pixmap;
    pixmap = MapCoverLoader::placeholderCover(title, kCoverW, kCoverH);
    QPixmapCache::insert(key, pixmap);
    return pixmap;
}

/**
 * 行高固定，封面目标尺寸也就固定：缩一次缓存起来。
 *
 * 原来每次 paint 都对原图做一次 `SmoothTransformation` —— 滚动时同一行每秒要缩十几次，
 * 2287 行的大厅在慢机器上就是肉眼可见的发涩。key 里带原图的 `cacheKey()`，封面异步
 * 加载完成换了图会自然失效，不需要手动清缓存。
 */
QPixmap scaledCover(const QPixmap& cover, const QString& identity)
{
    if (cover.isNull())
        return {};

    const QString key =
        QStringLiteral("hallcover:%1:%2:%3x%4").arg(identity).arg(cover.cacheKey()).arg(kCoverW).arg(kCoverH);
    QPixmap scaled;
    if (QPixmapCache::find(key, &scaled))
        return scaled;

    scaled = cover.scaled(kCoverW, kCoverH, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    QPixmapCache::insert(key, scaled);
    return scaled;
}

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

}  // namespace

HallItemDelegate::HallItemDelegate(const QList<HallItem>* items, const QSet<QString>* localSlugs,
                                   const QHash<QString, QPixmap>* covers, QObject* parent)
    : QStyledItemDelegate(parent), m_items(items), m_localSlugs(localSlugs), m_covers(covers)
{
}

int HallItemDelegate::rowHeight()
{
    return kCoverH + 2 * kMarginY;
}

QPixmap HallItemDelegate::coverFor(const HallItem& item) const
{
    if (m_covers != nullptr) {
        const auto it = m_covers->constFind(item.coverUrl);
        if (it != m_covers->constEnd() && !it->isNull())
            return *it;
    }
    return cachedPlaceholder(item.title);
}

QSize HallItemDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    Q_UNUSED(option)
    Q_UNUSED(index)
    return { 0, rowHeight() };
}

void HallItemDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    if (m_items == nullptr || index.row() < 0 || index.row() >= m_items->size())
        return;

    const HallItem& item = m_items->at(index.row());
    const bool inLibrary = m_localSlugs != nullptr && m_localSlugs->contains(item.slug);

    painter->save();
    painter->setClipRect(option.rect);

    const bool selected = (option.state & QStyle::State_Selected) != 0;

    // 选中底色与原生行一致（原来行是 item-widget、背景透明，选中底色照样透出来）
    if (selected)
        painter->fillRect(option.rect, option.palette.color(QPalette::Highlight));

    const QRect content = option.rect.adjusted(kMarginX, kMarginY, -kMarginX, -kMarginY);
    const QRect coverRect(content.left(), content.top(), kCoverW, kCoverH);

    const QPixmap cover = coverFor(item);
    if (!cover.isNull()) {
        // 同一张封面（含占位）只缩一次；identity 用 slug，空则退回 URL
        const QString identity = item.slug.isEmpty() ? item.coverUrl : item.slug;
        painter->drawPixmap(coverRect, scaledCover(cover, identity), QRect(0, 0, kCoverW, kCoverH));
    }

    const int textLeft = coverRect.right() + 1 + kGap;
    const int textWidth = qMax(0, content.right() - textLeft + 1);
    if (textWidth <= 0) {
        painter->restore();
        return;
    }

    /**
     * 两种颜色都**不跟着 accent 走**。
     *
     * accent 就是 palette 的 Highlight —— 选中行的**底色**。chip 与正文都跟着它走时，
     * 选中行是"同色字压同色底"（Fusion 的蓝底下蓝字直接看不见），未选中的行反倒最显眼，
     * 等于把"选中"这件事盖掉。「已入库」改用固定的标签蓝（见 `tagColor()`），
     * 选中行的正文改用 HighlightedText —— 后者是该主题自己保证过对比度的那支颜色，
     * 深色 / 浅色 / 自定义主题都不用再单独判明暗。
     */
    const QColor muted = option.palette.color(QPalette::Disabled, QPalette::WindowText);
    const QColor highlightText = option.palette.color(QPalette::HighlightedText);
    const QColor textColor = selected ? highlightText : option.palette.color(QPalette::Text);
    QColor mutedColor = selected ? highlightText : muted;
    if (selected)
        mutedColor.setAlpha(170);  // 选中行上仍要分主次，靠透明度而不是换色

    int y = content.top();

    // ── 标题：强字重、单行、尾部省略 ──
    const QFont titleFont = ui::cardTitleFont(option.font);
    const QFontMetrics titleMetrics(titleFont);
    painter->setFont(titleFont);
    painter->setPen(textColor);
    painter->drawText(QRect(textLeft, y, textWidth, titleMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                      titleMetrics.elidedText(item.title, Qt::ElideRight, textWidth));
    y += titleMetrics.height() + kLineGap;

    // ── chip 行：系列 / 版本 / 难度 / 时长（细边框、不填充）──
    // 文本与"要不要强调"分开存：原来是拿 `text == "已入库"` 反推状态，
    // 文案一改（加个数量、改个措辞）颜色就静默失效，而且读代码的人看不出这里在判状态。
    struct Chip {
        QString text;
        bool emphasized = false;
    };
    QList<Chip> chips;
    if (inLibrary)
        chips.append({ QStringLiteral("已入库"), true });
    if (!item.series.isEmpty())
        chips.append({ item.series, false });
    if (!item.version.isEmpty())
        chips.append({ item.version, false });
    if (!item.difficulty.isEmpty())
        chips.append({ difficultyLabel(item.difficulty), false });
    if (!item.length.isEmpty())
        chips.append({ lengthLabel(item.length), false });

    if (!chips.isEmpty()) {
        QFont chipFont = option.font;
        chipFont.setPixelSize(11);
        const QFontMetrics chipMetrics(chipFont);
        const int chipHeight = chipMetrics.height() + 2 /*padding*/ + 2 /*border*/;
        painter->setFont(chipFont);
        int x = textLeft;
        for (const Chip& chip : chips) {
            const int chipWidth = chipMetrics.horizontalAdvance(chip.text) + 2 * 6 + 2;
            if (x + chipWidth > textLeft + textWidth)
                break;  // 一行放不下就截断，和原来 QHBoxLayout 的溢出行为一致（不换行）
            const QRect chipRect(x, y, chipWidth, chipHeight);
            // 「已入库」是唯一带颜色的 chip：它回答"我有没有"，别的只是描述。
            // 绿与选中底色的冲突由 `inLibraryChipColor` 一处判掉（含"强调色本身就是绿"的主题）。
            QColor color = chip.emphasized ? ui::inLibraryChipColor(option.palette, selected) : textColor;
            QColor fill = color;
            fill.setAlpha(36);
            QColor border = color;
            border.setAlpha(90);

            painter->setPen(QPen(border, 1));
            painter->setBrush(fill);
            painter->drawRoundedRect(chipRect, 4, 4);
            painter->setPen(color);
            painter->drawText(chipRect, Qt::AlignCenter, chip.text);
            x += chipWidth + 4;
        }
        painter->setBrush(Qt::NoBrush);
        y += chipHeight + kLineGap;
    }

    // ── 数据行：★评分 · 平均时长 · 游玩人数 ──
    QStringList stats;
    if (item.rating >= 0)
        stats.append(QStringLiteral("★ %1").arg(item.rating, 0, 'f', 1));
    if (item.minutes > 0)
        stats.append(text::formatPlaytime(static_cast<int>(item.minutes)));
    if (item.plays > 0)
        stats.append(QObject::tr("%1 人玩过").arg(item.plays));

    painter->setFont(option.font);
    const QFontMetrics metrics(option.font);
    painter->setPen(mutedColor);
    if (!stats.isEmpty()) {
        painter->drawText(QRect(textLeft, y, textWidth, metrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                          metrics.elidedText(stats.join(QStringLiteral("  ·  ")), Qt::ElideRight, textWidth));
        y += metrics.height() + kLineGap;
    }

    // ── 一句话简介 ──
    if (!item.subtitle.isEmpty() && y + metrics.height() <= content.bottom())
        painter->drawText(QRect(textLeft, y, textWidth, metrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                          metrics.elidedText(item.subtitle, Qt::ElideRight, textWidth));

    painter->restore();
}

}  // namespace maps
