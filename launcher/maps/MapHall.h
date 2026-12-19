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

#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QString>

#include "FileSystem.h"

namespace maps {

/**
 * 主界面的两个厅。
 *
 * 命名：界面上是「地图厅 / 整合厅」。产品里「大厅」已经指 CTM 地图大厅（在线整库），
 * 所以这里不叫「大厅」，免得三个"大厅"打架；代码里统一叫 hall。
 */
enum class Hall {
    Maps = 0,   ///< 地图实例：根目录有 map.json
    Packs = 1,  ///< 整合包等普通实例：其余全部
};

/// 数组下标（`Hall::Maps` → 0，`Hall::Packs` → 1）
inline int hallIndex(Hall hall)
{
    return hall == Hall::Maps ? 0 : 1;
}

/**
 * 判据只有一条：实例根目录下有没有 `map.json`。
 *
 * 为什么只认它：
 *   · 不看分组名 —— 分组是玩家自己的数据，改个名字就会让实例换厅；
 *   · 不另建索引 —— 索引会与磁盘不同步（归档被手工删掉、从别处拷进来一个实例）；
 *   · 不看有没有存档 —— 导入失败的实例（`worlds` 为空）也要留在地图厅，
 *     否则玩家连"修复/重装"的入口都找不到（见 MapRepository::collect 的同一条理由）。
 *
 * `map.json` 由 MapImportTask 在提交实例之前写入，所以实例一出现在列表里就已经判得出来。
 */
inline bool isMapInstanceRoot(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return false;
    return QFileInfo(FS::PathCombine(instanceRoot, QStringLiteral("map.json"))).isFile();
}

inline Hall hallOfInstanceRoot(const QString& instanceRoot)
{
    return isMapInstanceRoot(instanceRoot) ? Hall::Maps : Hall::Packs;
}

/// 带短时缓存的地图实例判定（供列表绘制与代理过滤使用，避免每帧/每次过滤查磁盘）
inline bool isMapInstanceRootCached(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return false;

    struct Entry {
        bool isMap = false;
        qint64 timestampMs = 0;
    };
    struct State {
        QMutex mutex;
        QElapsedTimer clock;
        QHash<QString, Entry> entries;
        State() { clock.start(); }
    };
    static State state;
    constexpr qint64 kTtlMs = 1500;

    {
        QMutexLocker lock(&state.mutex);
        const auto it = state.entries.constFind(instanceRoot);
        if (it != state.entries.constEnd() && (state.clock.elapsed() - it->timestampMs) < kTtlMs)
            return it->isMap;
    }

    const bool isMap = isMapInstanceRoot(instanceRoot);
    {
        QMutexLocker lock(&state.mutex);
        state.entries.insert(instanceRoot, { isMap, state.clock.elapsed() });
    }
    return isMap;
}

inline Hall hallOfInstanceRootCached(const QString& instanceRoot)
{
    return isMapInstanceRootCached(instanceRoot) ? Hall::Maps : Hall::Packs;
}

}  // namespace maps
