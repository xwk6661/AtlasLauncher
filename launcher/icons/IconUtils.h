// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include <QImage>
#include <QPixmap>
#include <QString>

namespace IconUtils {

/**
 * 读一张图片。QImageReader 解不了时（典型是 `.webp`：这台 Qt 6.8.3 没带
 * imageformats/qwebp.dll）走 libwebp 兜底（`ATLAS_HAVE_WEBP`）。失败返回空 QImage。
 */
QImage loadImage(const QString& path);

/**
 * 图标是不是"铺满整个画布"：不透明像素一直顶到四边，既没有留白也没有自带边框。
 *
 * 从 CurseForge / Modrinth 抓下来的整合包 logo 几乎都是这种方块图；地图的世界
 * 图标（`icon.png`）通常自带一圈边框，或者外圈是透明的，不算。
 * 判据：外圈一圈采样里 ≥90% 的像素 alpha ≥ 250。
 */
bool isFullBleed(const QPixmap& pixmap);

/// 这个值是不是"玩家明确选了某种外轮廓"（空 / 无法识别 = 跟随默认，不算明确）
bool isExplicitBezelStyle(const QString& value);

/// 外轮廓的取色方式（实例右键 → 更改图标 → 外轮廓；设置 → 外观里那一项是**默认值**）
enum class BezelStyle {
    Inherit,  ///< 跟随默认（实例没单独设置时就是它）
    None,     ///< 不画
    Neutral,  ///< 既定配色：外圈黑、内圈白，任何图标都一个样
    Edge,     ///< 跟随边缘色：取图标外圈一圈的平均色，压暗当外线、提亮当内线
};

/// "none" / "neutral" / "edge" → 枚举；其它（含空）都当 `Inherit`
BezelStyle parseBezelStyle(const QString& value);

/// 默认值（设置 → 外观）。`InstanceIconBezelStyle` 为空时退回旧的布尔键 `InstanceIconBezel`。
BezelStyle defaultBezelStyle();

/// 实例自己的设置优先，`Inherit` 才看默认值
BezelStyle resolveBezelStyle(const QString& perInstance);

/**
 * 给铺满画布的图标补一圈细边框（外线压暗、内线提亮，四角 2 px 圆角），
 * 让它在网格里和自带边框的地图图标看起来是一套东西。
 *
 * `Neutral` 用固定的黑/白；`Edge` 用图标外圈一圈的平均色（同色系深浅两条线），
 * 观感更像地图作者画的那种彩色描边。
 *
 * 不是铺满的图标、`style == None` 或空图都原样返回（指针级拷贝，无额外开销）。
 */
/**
 * 给图标补一圈细边框。
 *
 * `force=false`：只有"铺满画布且边缘结实"的图片才加（自动判据，见 isFullBleed）；
 * `force=true`：玩家手选过外轮廓，无条件加 —— 边框贴着**内容矩形**画，
 * 所以自带透明留白或软边的图也能框得住。
 */
QPixmap withBezel(const QPixmap& pixmap, BezelStyle style = BezelStyle::Neutral, bool force = false);

// Given a folder and an icon key, find 'best' of the icons with the given key in there and return its path
QString findBestIconIn(const QString& folder, const QString& iconKey);

// Get icon file type filter for file browser dialogs
QString getIconFilter();

bool isIconSuffix(const QString& suffix);
}  // namespace IconUtils
