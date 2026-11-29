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

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include "MapLibrary.h"

class MinecraftInstance;

namespace maps {

/**
 * 实例 ↔ 大厅图 与 库条目 ↔ 大厅图 的**唯一写入口**。
 *
 * ## 为什么要有它
 *
 * 同一条关系存在两份：
 *   - 实例根的 `hall-link.json`（这个实例进的是哪张图，侧栏/详情页靠它）；
 *   - 库索引条目的 `hall.slug` / `hall.verified`（这个包是哪张图，分组与"已安装"靠它）。
 *
 * 2026-11-29 审计发现四处不一致（[06 §162](06-变更记录.md) 三）：实例页关联会顺手把库条目标成
 * 已确认，但**解除只删自己的文件**；库行改绑又不动实例；`markHallVerified()` 绕过内存态，
 * 已打开的库页要 reload 才看得见；slug 在站上下架后两边都指着死 slug、界面毫无提示。
 *
 * 所以改成：**任何一侧的关联变化都只调用这里**，由它同时写两侧、再发一个进程级信号，
 * 让已打开的本地库页刷新。口径有两条硬规则：
 *   1. `verified:true` 只代表"人工确认过"，自动匹配永远写 false（[01 §10](01-设计.md)）；
 *   2. 库条目的 `slug` 是这条关系的**主事实**，实例的 `hall-link.json` 是它的投影 ——
 *      但解除实例关联只把库侧降为"未确认"（包还是那张图），清 `slug` 只能在库页做。
 */
class MapLinkService : public QObject {
    Q_OBJECT

   public:
    /// 关联动作的结果：`changed` 是实际改动的文件数（0 = 本来就一致，不算失败）
    struct Result {
        bool ok = true;
        int changed = 0;
        QString error;
    };

    /// 站上已经找不到的关联（大厅下架 / 改了 slug）
    struct OrphanLink {
        QString slug;
        QStringList files;
    };

    static MapLinkService* instance();

    // —— 可单测的纯文件部分（不碰 Application）——

    /**
     * 这个实例对应库里的哪个包。
     *
     * 先看 `map.json.archive.libraryCopy`（导入时写下的库副本），退到 `archive.path`，
     * 与 `MapRepository::resolveArchivePath()` 同一口径。返回**文件名**（库索引的键）。
     */
    static QString libraryFileForInstance(const QString& instanceRoot);

    /**
     * 把一批实例根的 `hall-link.json` 规整到某条库结论上。
     *
     * - `slug` 为空 → 删掉链接（解除）；
     * - `slug` 非空且 `verified` → 写/覆盖链接（title / uuid 一并填上）；
     * - `slug` 非空但**未确认** → 一条都不动：自动匹配的结论不往实例里投影。
     *
     * 只处理"来源包在 `libraryFiles` 里"的实例；`instanceRoots` 通常是全部实例。
     */
    static int applyToInstanceRoots(const QStringList& instanceRoots, const QStringList& libraryFiles, const QString& slug,
                                    const QString& title, const QString& mapUuid, bool verified, QString* error = nullptr);

    /// 库里的 slug 在大厅缓存中找不到的条目（按 slug 聚合）。缓存没同步时返回空。
    static QList<OrphanLink> orphanLinks(const QList<LibraryItem>& items);

    /**
     * 库索引已由调用方写好（批量确认页一次写盘），这里只把结论同步到实例。
     *
     * 拆出来是因为 `HallLinkReviewDialog` 必须"一次 `QSaveFile` 写完"，不能为了让实例
     * 跟上而逐条回调本服务（那会读改写索引十几遍）。返回改了几个 `hall-link.json`。
     */
    static int projectToInstances(const QStringList& files, const QString& slug, bool verified, QString* error = nullptr);

    // —— 双写入口（界面只需要调这四个）——

    /// 实例页「关联到 CTM 地图」：写 hall-link.json + 把来源包的库条目标成已确认
    Result linkInstance(MinecraftInstance* instance, const QString& slug, const QString& title = {}, const QString& mapUuid = {});
    /// 实例页「解除关联」：删 hall-link.json + 库侧只降为未确认（slug 保留）
    Result unlinkInstance(MinecraftInstance* instance);
    /// 库页「关联 / 更换关联」：写库（verified=true）+ 把用这些包的实例一起改过来
    Result linkLibraryFiles(const QStringList& files, const QString& slug);
    /// 库页「解除关联」：清库侧 slug + 删掉用这些包的实例的 hall-link.json
    Result unlinkLibraryFiles(const QStringList& files);

   signals:
    /**
     * 两侧都写完了（或什么都没改）。
     *
     * 静态写法（实例页、导入任务手里没有库对象）也能通知界面：`MapLibraryPanel` 连上来 reload 一次。
     * 不要在槽里再调本服务，会打转。
     */
    void changed();

   private:
    explicit MapLinkService(QObject* parent = nullptr);

    /// 进程内全部实例根目录（`Application::instances()`）
    static QStringList allInstanceRoots();
};

}  // namespace maps
