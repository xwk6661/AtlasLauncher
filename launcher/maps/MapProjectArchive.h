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

#include <QDateTime>
#include <QList>
#include <QSet>
#include <QString>

#include <optional>

#include "MapHall.h"
#include "Result.h"

class BaseInstance;
class MinecraftInstance;

namespace maps::archive {

/// 实例根目录下的归档标记。存在即「已归档」。
QString markerFileName();

enum class Kind { Map, Pack };

/**
 * 一个整合包文件。只记「可再下载」的那部分（mods/），
 * 存档、配置、自装模组不在这里 —— 它们从来没被删过。
 */
struct OfficialFile {
    QString path;      ///< 相对 gameRoot，例如 mods/foo.jar
    QString url;       ///< 直接下载地址（Modrinth 等）
    QString sha1;
    qint64 size = 0;
    QString provider;  ///< 来源平台："" / "modrinth" / "curseforge"
    int projectId = 0; ///< CurseForge projectID
    int fileId = 0;    ///< CurseForge fileID
};

/**
 * `archived.json` —— 归档标记与重装所需的最小信息。
 *
 * 刻意不复制评分/笔记/时长：它们仍在 `notes.json` 与 `instance.cfg` 里，
 * 复制一份就会漂移。这里只回答「内容删了什么、怎么装回来」。
 */
struct Info {
    int schema = 1;
    /// 文件真的读到了才为 true（默认构造代表"没有标记"）
    bool valid = false;
    Kind kind = Kind::Map;
    QDateTime archivedAt;
    /// 归档前所在分组，重装后回原位
    QString previousGroup;
    qint64 freedBytes = 0;
    qint64 keptBytes = 0;
    /// true = 没有可再下载清单，只清了日志/缓存（整合包专用）
    bool limited = false;
    /// 写标记时先置 true，内容删完再置 false；中断后仍能重装
    bool pending = false;
    QList<OfficialFile> officialFiles;

    bool isValid() const { return valid; }
};

struct Stats {
    qint64 freedBytes = 0;
    qint64 keptBytes = 0;
    int fileCount = 0;
    bool limited = false;
};

/// 只算体积、不碰磁盘内容的快照；给对话框的后台统计用（可在工作线程调）
struct SizeEstimate {
    qint64 freedBytes = 0;
    qint64 keptBytes = 0;
    bool limited = false;
};

SizeEstimate measure(const QString& instanceRoot, const QString& game, bool isMap);

/// 实例是否已归档（只认标记文件）
bool isArchived(const QString& instanceRoot);
/// 带短时缓存的归档判定（供列表绘制与高频 UI 刷新使用，避免每帧查磁盘）
bool isArchivedCached(const QString& instanceRoot);
/// 立即失效指定实例（或全部实例）的归档状态缓存
void invalidateArchiveCache(const QString& instanceRoot = {});
Info readInfo(const QString& instanceRoot);
bool writeInfo(const QString& instanceRoot, const Info& info, QString* error = nullptr);
void clearInfo(const QString& instanceRoot);

/**
 * 内容装回来之后：清标记 + 放回归档前的分组。
 *
 * 两个入口共用 —— 实例卡片「重新安装」、实例窗口里「更新整合包」成功。
 * 只清标记不还分组会出现「内容回来了、卡片还躺在『已完成』里」，反过来只还分组
 * 则启动仍被 `MapLaunchPrep` 拦着。所以必须成对发生，且只在这一处成对。
 *
 * 没有标记时返回 false；调用方把它当"无事可做"，不是错误。
 */
bool markRestored(BaseInstance* instance);

/// `.minecraft` 或 `minecraft`；都找不到时返回空串
QString gameRoot(const QString& instanceRoot);
QString gameRoot(MinecraftInstance* instance);

/// 递归统计目录体积（跳过符号链接）
qint64 directoryBytes(const QString& path);

/// 归档前预估「将释放」的字节数（不落盘、不删东西）
qint64 estimateFreedBytes(MinecraftInstance* instance, bool* limited = nullptr);

/// 归档：先写标记，再删内容；失败时标记保留，可重试或直接重装
Result<Stats> archive(MinecraftInstance* instance, const QString& previousGroup, const QSet<QString>& excludedRelPaths = {});

/// 整合包来源是否带 Modrinth 文件清单
bool hasModrinthIndex(const QString& instanceRoot);
/// 清单里的 mods/*（只读，不检查文件是否存在）
QList<OfficialFile> modrinthMods(const QString& instanceRoot);

/// 整合包来源是否带 CurseForge manifest.json
bool hasFlameManifest(const QString& instanceRoot);
/// CurseForge 整合包中可反查到 mods/.index/*.pw.toml 的官方模组
QList<OfficialFile> flameMods(const QString& instanceRoot);
/// mods/.index/*.pw.toml 中记录的可重下模组（Modrinth / CurseForge）
QList<OfficialFile> packwizMods(const QString& instanceRoot);
/// 统一收集整合包可安全归档并重下的模组清单（Modrinth → CurseForge → Packwiz 索引）
QList<OfficialFile> archivablePackMods(const QString& instanceRoot);

/// 归档分组名：地图「已完成」、整合包「已归档」
QString archivedGroup(Hall hall);
bool isArchivedGroupName(const QString& name);

}  // namespace maps::archive
