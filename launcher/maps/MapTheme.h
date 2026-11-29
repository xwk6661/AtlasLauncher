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

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QPalette>
#include <QString>

#include "MapTypes.h"

/*
 * 置信度 / 提示条的颜色不写死。
 *
 * Prism 的亮暗主题是两套 QPalette（不是两套 QSS），同一个 `#2e7d32` 在深色底上
 * 对比度只有 1.6:1，等于看不见。这里按当前 palette 的明暗各给一套：
 * 深色底用高亮度同色相（Material 200 档），浅色底用深色相（Material 800 档）。
 */
namespace maps::ui {

/// 当前是否深色主题（没有 QApplication 时按浅色处理，测试里也能安全调用）
inline bool isDarkTheme()
{
    if (qobject_cast<QApplication*>(QCoreApplication::instance()) == nullptr)
        return false;
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

/// 置信度对应的前景色（高=绿 / 中=橙 / 低=红）
inline QColor confidenceColor(Confidence confidence)
{
    const bool dark = isDarkTheme();
    switch (confidence) {
        case Confidence::High:
            return dark ? QColor(0x81, 0xc7, 0x84) : QColor(0x2e, 0x7d, 0x32);
        case Confidence::Medium:
            return dark ? QColor(0xff, 0xb7, 0x4d) : QColor(0xef, 0x6c, 0x00);
        case Confidence::Low:
            break;
    }
    return dark ? QColor(0xef, 0x9a, 0x9a) : QColor(0xc6, 0x28, 0x28);
}

/// 评分星的点亮色：浅色底用琥珀，深色底用亮金，避免在深色面板上糊成一团
inline QColor starColor()
{
    return isDarkTheme() ? QColor(0xff, 0xd5, 0x4f) : QColor(0xf5, 0xa6, 0x23);
}

/// 主题的强调色（Prism 的 palette Highlight）
inline QColor accentColor()
{
    return QApplication::palette().color(QPalette::Highlight);
}

/// 正文色（palette WindowText）。中性徽章用它而不是次要色：
/// 11px 的灰字放在 12% 灰底上，亮色主题只有 2:1 出头，读不清。
inline QColor bodyTextColor()
{
    return QApplication::palette().color(QPalette::WindowText);
}

/// 次要文字色（等价于 AIO 的 --text-3）
inline QColor mutedTextColor()
{
    return QApplication::palette().color(QPalette::Disabled, QPalette::WindowText);
}

/// 小徽章（版本 / 加载器 / 置信度）：矮、圆角、单行，靠色相区分而不是靠粗体
inline QString chipStyle(const QColor& foreground)
{
    return QStringLiteral("padding: 1px 6px; border-radius: 4px; font-size: 11px;"
                          "background: rgba(%1, %2, %3, 36); color: %4;"
                          "border: 1px solid rgba(%1, %2, %3, 90);")
        .arg(foreground.red())
        .arg(foreground.green())
        .arg(foreground.blue())
        .arg(foreground.name());
}

/// 分组标题：上方细线 + 小字 + 次要色（侧栏里用来分段，不抢主标题）
inline QString sectionHeaderStyle()
{
    return QStringLiteral("border-top: 1px solid rgba(127, 127, 127, 50); padding-top: 8px;"
                          "margin-top: 6px; font-size: 11px; font-weight: 600; color: %1;")
        .arg(mutedTextColor().name());
}

/// 卡片外观（评论、实例「地图」页共用）：半透明底 + 1px 边框 + 8px 圆角，亮/暗主题通用
inline QString cardStyle()
{
    return QStringLiteral("QFrame#mapCard { background: rgba(127, 127, 127, 14);"
                          " border: 1px solid rgba(127, 127, 127, 48); border-radius: 8px; }");
}

/// 提示条（风险 / 缺依赖）用的颜色名，可直接塞进 QSS
inline QString noticeColorName()
{
    return isDarkTheme() ? QStringLiteral("#ef9a9a") : QStringLiteral("#c62828");
}

/// 「要注意但不致命」的提示色（未完成的迁移、部分解析失败）：
/// 与置信度 Medium 同一档橙，避免再引入一套写死的色号。
inline QString warningColorName()
{
    return confidenceColor(Confidence::Medium).name();
}

/// 成功提示色（与置信度 High 同一档绿）
inline QColor successColor()
{
    return confidenceColor(Confidence::High);
}

/// 同上，给需要塞进 QSS 的地方用
inline QString successColorName()
{
    return successColor().name();
}

/**
 * 「已入库」标签的固定蓝。
 *
 * 它曾经直接用 `accentColor()`（= palette Highlight），但强调色后来改成绿色了：
 * 标签是**信息**（"这个包我有"），不该跟着"选中"这个交互状态走 —— 否则换一次强调色，
 * 标签的含义也跟着变。给一支写死的蓝，两套强调色下都读得出来。
 */
inline QColor tagColor()
{
    return isDarkTheme() ? QColor(0x79, 0xb8, 0xf3) : QColor(0x1f, 0x6f, 0xb2);
}

/**
 * 「已入库」chip 的前景色。
 *
 * 默认标签蓝；但强调色被设成蓝色（外观设置里有这个选项）时，选中行整行铺的就是这个蓝，
 * 蓝 chip 落在蓝底上等于没有 —— 这时换成 HighlightedText，那是主题自己保证过对比度的颜色。
 * `selected` 只在选中行才需要判。
 */
inline QColor inLibraryChipColor(const QPalette& palette, bool selected)
{
    const QColor tag = tagColor();
    if (!selected)
        return tag;

    const QColor highlight = palette.color(QPalette::Highlight);
    const int dr = tag.red() - highlight.red();
    const int dg = tag.green() - highlight.green();
    const int db = tag.blue() - highlight.blue();
    // 70 大致是"同色相不同深浅"与"不同色相"的分界，与 chip 上 36/255 的填充透明度一起看够用
    if (dr * dr + dg * dg + db * db < 70 * 70)
        return palette.color(QPalette::HighlightedText);
    return tag;
}

}  // namespace maps::ui
