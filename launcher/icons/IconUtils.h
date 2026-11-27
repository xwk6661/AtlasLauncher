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

/**
 * 给铺满画布的图标补一圈细边框：外圈半透明黑（在白底上分得出边界）、内圈半透明白
 * （在深色图标上也有个亮边），四角按 2 px 圆角裁一下。这样它和自带边框的地图图标
 * 放在一起像同一套东西。
 *
 * 不是铺满的图标、`enabled == false` 或空图都原样返回（指针级拷贝，无额外开销）。
 */
QPixmap withBezel(const QPixmap& pixmap, bool enabled = true);

// Given a folder and an icon key, find 'best' of the icons with the given key in there and return its path
QString findBestIconIn(const QString& folder, const QString& iconKey);

// Get icon file type filter for file browser dialogs
QString getIconFilter();

bool isIconSuffix(const QString& suffix);
}  // namespace IconUtils
