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
#include <QStringList>

class QWidget;

namespace maps {

class MapLibrary;

namespace library_dialogs {

/// 弹出「语言标签」编辑框并写回 MapLibrary；返回 true 表示用户确认并更新了记录
bool editVariant(QWidget* parent, MapLibrary& library, const QString& file);

/// 弹出「挂到哪个实例」流程并把资源包挂进实例；返回 true 表示成功挂载（调用方应刷新）
bool attachResourcePack(QWidget* parent, MapLibrary& library, const QString& file, const QString& path);

/// 从大厅缓存中为指定地图文件挑选对应的 CTM 地图条目并建立关联
void pickHallMap(QWidget* parent, const MapLibrary& library, const QStringList& files);

}  // namespace library_dialogs
}  // namespace maps
