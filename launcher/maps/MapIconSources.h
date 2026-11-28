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

#include <QString>

#include <optional>

class BaseInstance;

namespace maps {

/**
 * 一张"本地就能拿到"的图标。
 *
 * `temporary == true` 表示是刚从压缩包里抽到临时目录的，调用方装完要删掉。
 */
struct LocalIconSource {
    QString path;
    /// 给提示文案用的来源说明，如"实例根目录的 icon.png"
    QString label;
    bool temporary = false;
};

/**
 * 「从本地地图获取」：按可信度依次找
 *   1. 实例根目录 `icon.png`（导入时抽出来的封面）
 *   2. `map.json` 里那个世界在 `saves/` 下的 `icon.png`
 *   3. 任意存档的 `icon.png`（新的优先）
 *   4. 原始归档（`maps/` 里的 zip）里的 `icon.png`，取路径最浅的一个
 *
 * 找不到返回 `std::nullopt`。
 */
std::optional<LocalIconSource> findLocalMapIcon(BaseInstance* instance);

/**
 * 「从本地整合包获取」：`<gameRoot>/icon.png` → 实例根 `icon.png` → `overrides/icon.png`。
 * 整合包的图标通常在 overrides 里，展开后就是 `minecraft/icon.png`。
 */
std::optional<LocalIconSource> findLocalPackIcon(BaseInstance* instance);

/**
 * 「从 CTMMaps 获取」：这个实例绑定的那张图的封面地址（`hall-link.json` → 本地快照的
 * `image_main`）。没绑定、或者本机没有大厅缓存时返回空串 —— 调用方据此提示。
 */
QString hallCoverUrl(BaseInstance* instance);

}  // namespace maps
