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
#include "MapProjectArchive.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPair>
#include <QSaveFile>
#include <QSet>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "MapMeta.h"
#include "minecraft/MinecraftInstance.h"
#include "modplatform/ModIndex.h"
#include "modplatform/flame/PackManifest.h"
#include "modplatform/packwiz/Packwiz.h"

namespace maps::archive {
namespace {

constexpr auto kMarker = "archived.json";
constexpr auto kGroupMaps = "已完成";
constexpr auto kGroupPacks = "已归档";

bool isWindowsReservedName(const QString& segment)
{
    const QString base = segment.section(QLatin1Char('.'), 0, 0).toUpper();
    if (base == QLatin1String("CON") || base == QLatin1String("PRN") || base == QLatin1String("AUX") || base == QLatin1String("NUL"))
        return true;
    if (base.size() == 4 && (base.startsWith(QLatin1String("COM")) || base.startsWith(QLatin1String("LPT")))) {
        const QChar d = base.at(3);
        if (d >= QLatin1Char('1') && d <= QLatin1Char('9'))
            return true;
    }
    return false;
}

bool removeTree(const QString& path, qint64* freed)
{
    if (path.isEmpty())
        return true;
    const QFileInfo fi(path);
    if (!fi.exists() && !fi.isSymLink())
        return true;
    if (fi.isSymLink()) {
        qWarning() << "MapProjectArchive: 跳过符号链接删除" << path;
        return false;
    }

    if (freed != nullptr)
        *freed += directoryBytes(path);

    if (!FS::deletePath(path)) {
        qWarning() << "MapProjectArchive: 无法删除" << path;
        return false;
    }
    return true;
}

bool isSafeRelativePath(const QString& path)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.startsWith(QLatin1Char('\\')))
        return false;
    QString normalized = path;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (normalized.contains(QLatin1Char(':')))
        return false;
    const QStringList segments = normalized.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const QString& seg : segments) {
        if (seg.isEmpty() || seg == QLatin1String(".") || seg == QLatin1String(".."))
            return false;
        if (seg.endsWith(QLatin1Char('.')) || seg.endsWith(QLatin1Char(' ')))
            return false;
        if (isWindowsReservedName(seg))
            return false;
    }
    return true;
}

QString indexPath(const QString& instanceRoot, const QString& game)
{
    const QStringList candidates = {
        FS::PathCombine(instanceRoot, QStringLiteral("mrpack"), QStringLiteral("modrinth.index.json")),
        FS::PathCombine(game, QStringLiteral("modrinth.index.json")),
        FS::PathCombine(instanceRoot, QStringLiteral("modrinth.index.json")),
    };
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate))
            return candidate;
    }
    return {};
}

QString flameManifestPath(const QString& instanceRoot, const QString& game)
{
    const QStringList candidates = {
        FS::PathCombine(instanceRoot, QStringLiteral("flame"), QStringLiteral("manifest.json")),
        FS::PathCombine(instanceRoot, QStringLiteral("manifest.json")),
        FS::PathCombine(game, QStringLiteral("manifest.json")),
    };
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate))
            return candidate;
    }
    return {};
}

QList<OfficialFile> readPackwizModsInternal(const QString& instanceRoot, const QSet<QPair<int, int>>* allowedFlameKeys)
{
    QList<OfficialFile> files;
    const QString game = gameRoot(instanceRoot);
    if (game.isEmpty())
        return files;

    const QDir indexDir(FS::PathCombine(game, QStringLiteral("mods"), QStringLiteral(".index")));
    if (!indexDir.exists())
        return files;

    QSet<QString> seenPaths;
    const QStringList entries = indexDir.entryList({ QStringLiteral("*.pw.toml") }, QDir::Files | QDir::Readable, QDir::Name);
    for (const QString& entryName : entries) {
        const auto mod = Packwiz::V1::getIndexForMod(indexDir, entryName);
        if (mod.filename.isEmpty() || mod.filename.contains(QLatin1Char('/')) || mod.filename.contains(QLatin1Char('\\')))
            continue;

        const QString relPath = QStringLiteral("mods/") + mod.filename;
        if (!isSafeRelativePath(relPath))
            continue;

        const QString key = relPath.toLower();
        if (seenPaths.contains(key))
            continue;

        OfficialFile item;
        item.path = relPath;
        if (mod.hashFormat.compare(QLatin1String("sha1"), Qt::CaseInsensitive) == 0)
            item.sha1 = mod.hash;

        if (mod.provider == ModPlatform::ResourceProvider::FLAME) {
            const int pid = mod.projectId.toInt();
            const int fid = mod.fileId.toInt();
            if (pid <= 0 || fid <= 0)
                continue;
            if (allowedFlameKeys != nullptr && !allowedFlameKeys->contains(qMakePair(pid, fid)))
                continue;

            item.provider = QStringLiteral("curseforge");
            item.projectId = pid;
            item.fileId = fid;
            item.url = mod.url.toString();
        } else if (mod.provider == ModPlatform::ResourceProvider::MODRINTH) {
            if (allowedFlameKeys != nullptr)
                continue;
            if (mod.url.isEmpty())
                continue;

            item.provider = QStringLiteral("modrinth");
            item.url = mod.url.toString();
        } else {
            continue;
        }

        const QFileInfo onDisk(QDir(game).filePath(relPath));
        if (onDisk.isFile())
            item.size = onDisk.size();

        seenPaths.insert(key);
        files.append(item);
    }

    return files;
}

}  // namespace

QString markerFileName()
{
    return QString::fromLatin1(kMarker);
}

QString gameRoot(const QString& instanceRoot)
{
    const QString dotMinecraft = FS::PathCombine(instanceRoot, QStringLiteral(".minecraft"));
    if (QFileInfo(dotMinecraft).isDir())
        return dotMinecraft;

    const QString minecraft = FS::PathCombine(instanceRoot, QStringLiteral("minecraft"));
    if (QFileInfo(minecraft).isDir())
        return minecraft;

    return {};
}

QString gameRoot(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return {};
    const QString root = instance->gameRoot();
    return QFileInfo(root).isDir() ? root : gameRoot(instance->instanceRoot());
}

qint64 directoryBytes(const QString& path)
{
    if (path.isEmpty() || !QFileInfo::exists(path))
        return 0;

    const QFileInfo info(path);
    if (info.isFile())
        return info.size();

    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

namespace {

struct ArchiveCacheEntry {
    bool archived = false;
    qint64 timestampMs = 0;
};

struct ArchiveCacheState {
    QMutex mutex;
    QElapsedTimer clock;
    QHash<QString, ArchiveCacheEntry> entries;

    ArchiveCacheState() { clock.start(); }
};

ArchiveCacheState& archiveCache()
{
    static ArchiveCacheState state;
    return state;
}

constexpr qint64 kArchiveCacheTtlMs = 1500;

QString normalizeArchiveCacheKey(const QString& instanceRoot)
{
    QString key = QDir::cleanPath(instanceRoot);
#ifdef Q_OS_WIN
    key = key.toLower();
#endif
    return key;
}

void updateArchiveCache(const QString& instanceRoot, bool archived)
{
    if (instanceRoot.isEmpty())
        return;
    auto& state = archiveCache();
    QMutexLocker lock(&state.mutex);
    state.entries.insert(normalizeArchiveCacheKey(instanceRoot), { archived, state.clock.elapsed() });
}

}  // namespace

bool isArchived(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return false;
    const bool archived = QFileInfo::exists(FS::PathCombine(instanceRoot, markerFileName()));
    updateArchiveCache(instanceRoot, archived);
    return archived;
}

bool isArchivedCached(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return false;

    auto& state = archiveCache();
    {
        QMutexLocker lock(&state.mutex);
        const auto it = state.entries.constFind(normalizeArchiveCacheKey(instanceRoot));
        if (it != state.entries.constEnd() && (state.clock.elapsed() - it->timestampMs) < kArchiveCacheTtlMs)
            return it->archived;
    }
    return isArchived(instanceRoot);
}

void invalidateArchiveCache(const QString& instanceRoot)
{
    auto& state = archiveCache();
    QMutexLocker lock(&state.mutex);
    if (instanceRoot.isEmpty())
        state.entries.clear();
    else
        state.entries.remove(normalizeArchiveCacheKey(instanceRoot));
}

Info readInfo(const QString& instanceRoot)
{
    Info info;
    if (instanceRoot.isEmpty())
        return info;

    QFile file(FS::PathCombine(instanceRoot, markerFileName()));
    if (!file.open(QIODevice::ReadOnly))
        return info;

    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return info;

    const auto root = document.object();
    info.valid = true;
    info.schema = root.value(QStringLiteral("schema")).toInt(1);
    info.kind = root.value(QStringLiteral("kind")).toString() == QLatin1String("pack") ? Kind::Pack : Kind::Map;
    info.archivedAt = QDateTime::fromString(root.value(QStringLiteral("archivedAt")).toString(), Qt::ISODate);
    info.previousGroup = root.value(QStringLiteral("previousGroup")).toString();
    info.freedBytes = static_cast<qint64>(root.value(QStringLiteral("freedBytes")).toDouble());
    info.keptBytes = static_cast<qint64>(root.value(QStringLiteral("keptBytes")).toDouble());
    info.limited = root.value(QStringLiteral("limited")).toBool(false);
    info.pending = root.value(QStringLiteral("pending")).toBool(false);

    for (const auto& value : root.value(QStringLiteral("officialFiles")).toArray()) {
        const auto item = value.toObject();
        OfficialFile entry;
        entry.path = item.value(QStringLiteral("path")).toString();
        entry.url = item.value(QStringLiteral("url")).toString();
        entry.sha1 = item.value(QStringLiteral("sha1")).toString();
        entry.size = static_cast<qint64>(item.value(QStringLiteral("size")).toDouble());
        entry.provider = item.value(QStringLiteral("provider")).toString();
        entry.projectId = item.value(QStringLiteral("projectId")).toInt(0);
        entry.fileId = item.value(QStringLiteral("fileId")).toInt(0);
        // 这个文件可以被玩家 / 别的工具改坏，而重装会拿 path 拼绝对路径去写盘。
        // 只认 mods/ 下的安全相对路径，别的条目直接丢掉 —— 宁可少装一个文件，
        // 也不往实例目录外面写（PackRestoreTask 那边还有一道包含性检查）。
        if (entry.path.startsWith(QLatin1String("mods/")) && isSafeRelativePath(entry.path))
            info.officialFiles.append(entry);
    }
    return info;
}

bool writeInfo(const QString& instanceRoot, const Info& info, QString* error)
{
    if (instanceRoot.isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("实例目录为空");
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("schema"), info.schema);
    root.insert(QStringLiteral("kind"), info.kind == Kind::Pack ? QStringLiteral("pack") : QStringLiteral("map"));
    root.insert(QStringLiteral("archivedAt"), info.archivedAt.toString(Qt::ISODate));
    root.insert(QStringLiteral("previousGroup"), info.previousGroup);
    root.insert(QStringLiteral("freedBytes"), static_cast<double>(info.freedBytes));
    root.insert(QStringLiteral("keptBytes"), static_cast<double>(info.keptBytes));
    root.insert(QStringLiteral("limited"), info.limited);
    root.insert(QStringLiteral("pending"), info.pending);

    QJsonArray files;
    for (const auto& file : info.officialFiles) {
        QJsonObject item;
        item.insert(QStringLiteral("path"), file.path);
        item.insert(QStringLiteral("url"), file.url);
        item.insert(QStringLiteral("sha1"), file.sha1);
        item.insert(QStringLiteral("size"), static_cast<double>(file.size));
        if (!file.provider.isEmpty())
            item.insert(QStringLiteral("provider"), file.provider);
        if (file.projectId > 0)
            item.insert(QStringLiteral("projectId"), file.projectId);
        if (file.fileId > 0)
            item.insert(QStringLiteral("fileId"), file.fileId);
        files.append(item);
    }
    root.insert(QStringLiteral("officialFiles"), files);

    QSaveFile output(FS::PathCombine(instanceRoot, markerFileName()));
    if (!output.open(QIODevice::WriteOnly)) {
        if (error != nullptr)
            *error = QStringLiteral("无法写入归档标记：%1").arg(output.errorString());
        return false;
    }
    output.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!output.commit()) {
        if (error != nullptr)
            *error = QStringLiteral("归档标记保存失败：%1").arg(output.errorString());
        return false;
    }
    updateArchiveCache(instanceRoot, true);
    return true;
}

void clearInfo(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return;
    const QString path = FS::PathCombine(instanceRoot, markerFileName());
    if (QFileInfo::exists(path) && !QFile::remove(path))
        qWarning() << "MapProjectArchive: 无法删除归档标记" << path;
    updateArchiveCache(instanceRoot, QFileInfo::exists(path));
}

bool markRestored(BaseInstance* instance)
{
    if (instance == nullptr)
        return false;

    const QString root = instance->instanceRoot();
    if (!isArchived(root))
        return false;

    // 先读再清：标记删了就没有 previousGroup 了。
    // 标记损坏（解析不出）也要删 —— 内容已经回来了，留着一个坏标记只会继续拦启动，
    // 只是没法还分组而已。
    const Info info = readInfo(root);
    clearInfo(root);

    auto* app = APPLICATION_DYN;
    if (info.isValid() && app != nullptr && app->instances() != nullptr) {
        // previousGroup 为空是合法的（归档前就在默认组），照旧写一次即可
        app->instances()->setInstanceGroup(instance->id(), info.previousGroup);
    }

    return true;
}

bool hasModrinthIndex(const QString& instanceRoot)
{
    return !indexPath(instanceRoot, gameRoot(instanceRoot)).isEmpty();
}

QList<OfficialFile> modrinthMods(const QString& instanceRoot)
{
    QList<OfficialFile> files;

    QFile file(indexPath(instanceRoot, gameRoot(instanceRoot)));
    if (!file.open(QIODevice::ReadOnly))
        return files;

    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return files;

    for (const auto& value : document.object().value(QStringLiteral("files")).toArray()) {
        const auto item = value.toObject();
        const QString path = item.value(QStringLiteral("path")).toString();
        if (!path.startsWith(QLatin1String("mods/")) || !isSafeRelativePath(path))
            continue;

        OfficialFile mod;
        mod.path = path;
        mod.size = static_cast<qint64>(item.value(QStringLiteral("fileSize")).toDouble());
        mod.sha1 = item.value(QStringLiteral("hashes")).toObject().value(QStringLiteral("sha1")).toString();
        mod.provider = QStringLiteral("modrinth");
        const auto downloads = item.value(QStringLiteral("downloads")).toArray();
        if (!downloads.isEmpty())
            mod.url = downloads.first().toString();
        files.append(mod);
    }
    return files;
}

bool hasFlameManifest(const QString& instanceRoot)
{
    return !flameManifestPath(instanceRoot, gameRoot(instanceRoot)).isEmpty();
}

QList<OfficialFile> flameMods(const QString& instanceRoot)
{
    const QString manifestPath = flameManifestPath(instanceRoot, gameRoot(instanceRoot));
    if (manifestPath.isEmpty())
        return {};

    Flame::Manifest manifest;
    if (!Flame::loadManifest(manifest, manifestPath))
        return {};

    QSet<QPair<int, int>> allowed;
    for (const auto& file : manifest.files) {
        if (file.projectId > 0 && file.fileId > 0)
            allowed.insert(qMakePair(file.projectId, file.fileId));
    }
    if (allowed.isEmpty())
        return {};

    return readPackwizModsInternal(instanceRoot, &allowed);
}

QList<OfficialFile> packwizMods(const QString& instanceRoot)
{
    return readPackwizModsInternal(instanceRoot, nullptr);
}

QList<OfficialFile> archivablePackMods(const QString& instanceRoot)
{
    auto mods = modrinthMods(instanceRoot);
    if (!mods.isEmpty())
        return mods;

    if (hasFlameManifest(instanceRoot)) {
        mods = flameMods(instanceRoot);
        if (!mods.isEmpty())
            return mods;
    }

    return packwizMods(instanceRoot);
}

SizeEstimate measure(const QString& instanceRoot, const QString& game, bool isMap)
{
    SizeEstimate estimate;
    if (instanceRoot.isEmpty() || game.isEmpty())
        return estimate;

    qint64 freed = directoryBytes(FS::PathCombine(game, QStringLiteral("logs"))) +
                   directoryBytes(FS::PathCombine(game, QStringLiteral("crash-reports")));

    if (isMap) {
        freed += directoryBytes(FS::PathCombine(game, QStringLiteral("saves")));
    } else {
        const auto mods = archivablePackMods(instanceRoot);
        if (mods.isEmpty()) {
            estimate.limited = true;
        } else {
            for (const auto& mod : mods) {
                const QFileInfo info(QDir(game).filePath(mod.path));
                if (info.isFile())
                    freed += info.size();
            }
        }
    }

    estimate.freedBytes = freed;
    estimate.keptBytes = qMax<qint64>(0, directoryBytes(game) - freed);
    return estimate;
}

qint64 estimateFreedBytes(MinecraftInstance* instance, bool* limited)
{
    if (limited != nullptr)
        *limited = false;
    if (instance == nullptr)
        return 0;

    const QString root = instance->instanceRoot();
    const QString game = gameRoot(instance);
    if (game.isEmpty())
        return 0;

    const bool isMap = QFileInfo::exists(FS::PathCombine(root, MapMeta::fileName()));
    const auto estimate = measure(root, game, isMap);
    if (limited != nullptr)
        *limited = estimate.limited;
    return estimate.freedBytes;
}

Result<Stats> archive(MinecraftInstance* instance, const QString& previousGroup, const QSet<QString>& excludedRelPaths)
{
    if (instance == nullptr)
        return std::unexpected{ QStringLiteral("没有选中实例") };

    const QString root = instance->instanceRoot();
    const QString game = gameRoot(instance);
    if (game.isEmpty())
        return std::unexpected{ QStringLiteral("找不到实例的游戏目录") };

    const bool isMap = QFileInfo::exists(FS::PathCombine(root, MapMeta::fileName()));

    Info info;
    info.valid = true;
    info.kind = isMap ? Kind::Map : Kind::Pack;
    info.archivedAt = QDateTime::currentDateTimeUtc();
    info.previousGroup = previousGroup;
    info.pending = true;

    QStringList targets;
    if (isMap) {
        targets = {
            FS::PathCombine(game, QStringLiteral("saves")),
            FS::PathCombine(game, QStringLiteral("logs")),
            FS::PathCombine(game, QStringLiteral("crash-reports")),
        };
    } else {
        QSet<QString> normalizedExcluded;
        normalizedExcluded.reserve(excludedRelPaths.size());
        for (const QString& rel : excludedRelPaths)
            normalizedExcluded.insert(rel.toLower());

        const auto candidates = archivablePackMods(root);
        for (const auto& mod : candidates) {
            if (!normalizedExcluded.contains(mod.path.toLower()))
                info.officialFiles.append(mod);
        }
        info.limited = info.officialFiles.isEmpty();

        for (const auto& mod : info.officialFiles) {
            if (isSafeRelativePath(mod.path))
                targets.append(QDir(game).filePath(mod.path));
        }
        targets.append(FS::PathCombine(game, QStringLiteral("logs")));
        targets.append(FS::PathCombine(game, QStringLiteral("crash-reports")));
    }

    // 先立档案再动内容：中途断电也不会出现"内容没了、记录也没了"
    QString error;
    if (!writeInfo(root, info, &error))
        return std::unexpected{ error };

    Stats stats;
    stats.limited = info.limited;
    bool failed = false;
    for (const auto& target : targets) {
        if (QFileInfo::exists(target))
            ++stats.fileCount;
        if (!removeTree(target, &stats.freedBytes))
            failed = true;
    }

    info.freedBytes = stats.freedBytes;
    const qint64 remaining = directoryBytes(game);
    info.keptBytes = qMax<qint64>(0, remaining);
    info.pending = failed;
    if (!writeInfo(root, info, &error))
        return std::unexpected{ error };

    if (failed)
        return std::unexpected{ QStringLiteral("部分文件没能删除，归档未完成；可重试，或直接重新安装") };

    stats.keptBytes = info.keptBytes;
    return stats;
}

QString archivedGroup(Hall hall)
{
    return QString::fromUtf8(hall == Hall::Maps ? kGroupMaps : kGroupPacks);
}

bool isArchivedGroupName(const QString& name)
{
    return name == QString::fromUtf8(kGroupMaps) || name == QString::fromUtf8(kGroupPacks);
}

}  // namespace maps::archive
