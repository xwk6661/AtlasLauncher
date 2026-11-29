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
#include "MapLinkService.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "HallCache.h"
#include "InstanceList.h"
#include "MapHallLink.h"
#include "MapMeta.h"
#include "MapRepository.h"
#include "minecraft/MinecraftInstance.h"

namespace maps {

namespace {

/// 一个实例的 `map.json` 指向的库内文件名（libraryCopy 优先，退到 archive.path）
QString libraryFileForMeta(const MapMeta& meta)
{
    if (!meta.archive.libraryCopy.isEmpty()) {
        const QString name = QFileInfo(meta.archive.libraryCopy).fileName();
        if (!name.isEmpty())
            return name;
    }
    if (!meta.archive.path.isEmpty())
        return QFileInfo(meta.archive.path).fileName();
    return {};
}

/**
 * 大厅缓存里出现过的 slug 集合（按缓存文件 mtime 失效）。
 *
 * `HallCache::load()` 每次都要解析 3.6 MB，而「待确认 N 条」这类按钮每次刷新都会问一次；
 * 这里缓存一份集合，缓存文件没变就不重复解析。
 */
QSet<QString> knownHallSlugs(bool* cacheValid)
{
    static QString cachedKey;
    static QSet<QString> cached;

    const QFileInfo info(HallCache::path());
    const QString key = QStringLiteral("%1|%2").arg(info.lastModified().toMSecsSinceEpoch()).arg(info.size());
    if (key == cachedKey) {
        if (cacheValid != nullptr)
            *cacheValid = !cached.isEmpty();
        return cached;
    }

    const HallSnapshot snapshot = HallCache::load();
    cached.clear();
    if (snapshot.isValid()) {
        for (const auto& value : snapshot.listRows) {
            const QString slug = value.toObject().value(QStringLiteral("slug")).toString();
            if (!slug.isEmpty())
                cached.insert(slug);
        }
    }
    cachedKey = key;
    if (cacheValid != nullptr)
        *cacheValid = snapshot.isValid();
    return cached;
}

}  // namespace

MapLinkService::MapLinkService(QObject* parent) : QObject(parent) {}

MapLinkService* MapLinkService::instance()
{
    // 挂在 qApp 上：进程级单例，实例页与库页看到的是同一个信号源
    static MapLinkService* service = new MapLinkService(qApp);
    return service;
}

QString MapLinkService::libraryFileForInstance(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return {};
    if (!QFileInfo::exists(FS::PathCombine(instanceRoot, MapMeta::fileName())))
        return {};
    const MapMeta meta = MapMeta::load(instanceRoot);
    // map.json 存在但 archive 全空也算"没有来源包"，交给调用方决定怎么办
    return libraryFileForMeta(meta);
}

int MapLinkService::applyToInstanceRoots(const QStringList& instanceRoots, const QStringList& libraryFiles, const QString& slug,
                                         const QString& title, const QString& mapUuid, bool verified, QString* error)
{
    const QString trimmed = slug.trimmed();
    // 自动匹配的结论不往实例里投影：只有人工确认过的关联才写成"这个实例进这张图"
    if (!trimmed.isEmpty() && !verified)
        return 0;

    int changed = 0;
    for (const auto& root : instanceRoots) {
        if (root.isEmpty())
            continue;
        const QString file = libraryFileForInstance(root);
        if (file.isEmpty() || !libraryFiles.contains(file))
            continue;

        if (trimmed.isEmpty()) {
            if (!MapHallLink::load(root).isValid())
                continue;  // 本来就没链接，不算改动
            MapHallLink::clear(root);
            ++changed;
            continue;
        }

        MapHallLink link = MapHallLink::load(root);
        if (link.slug == trimmed && link.title == title && link.mapUuid == mapUuid)
            continue;  // 已经是这条，别每次点都重写一遍时间戳

        link.slug = trimmed;
        link.mapUuid = mapUuid;
        link.title = title;
        link.linkedAt = QDateTime::currentDateTimeUtc();
        QString why;
        if (!link.save(root, &why)) {
            if (error != nullptr)
                *error = why;
            continue;
        }
        ++changed;
    }
    return changed;
}

QList<MapLinkService::OrphanLink> MapLinkService::orphanLinks(const QList<LibraryItem>& items)
{
    bool cacheValid = false;
    const QSet<QString> known = knownHallSlugs(&cacheValid);
    if (!cacheValid)
        return {};

    QHash<QString, QStringList> bySlug;
    for (const auto& item : items) {
        if (item.hallSlug.isEmpty() || known.contains(item.hallSlug))
            continue;
        bySlug[item.hallSlug].append(item.file);
    }

    QList<OrphanLink> out;
    for (auto it = bySlug.constBegin(); it != bySlug.constEnd(); ++it)
        out.append({ it.key(), it.value() });
    std::sort(out.begin(), out.end(), [](const OrphanLink& a, const OrphanLink& b) { return a.slug < b.slug; });
    return out;
}

int MapLinkService::projectToInstances(const QStringList& files, const QString& slug, bool verified, QString* error)
{
    const QString trimmed = slug.trimmed();
    const auto row = trimmed.isEmpty() ? QJsonObject{} : HallCache::findListRow(trimmed);
    return applyToInstanceRoots(allInstanceRoots(), files, trimmed, row.value(QStringLiteral("name")).toString(),
                                row.value(QStringLiteral("map_uuid")).toString(), verified, error);
}

QStringList MapLinkService::allInstanceRoots()
{
    QStringList roots;
    if (!APPLICATION || APPLICATION->instances() == nullptr)
        return roots;
    InstanceList* list = APPLICATION->instances();
    for (int i = 0; i < list->count(); ++i) {
        if (auto* instance = list->at(i); instance != nullptr)
            roots.append(instance->instanceRoot());
    }
    return roots;
}

MapLinkService::Result MapLinkService::linkInstance(MinecraftInstance* instance, const QString& slug, const QString& title,
                                                    const QString& mapUuid)
{
    Result result;
    if (instance == nullptr || slug.trimmed().isEmpty()) {
        result.ok = false;
        result.error = tr("没有可关联的目标。");
        return result;
    }

    const QString root = instance->instanceRoot();
    MapHallLink link;
    link.slug = slug.trimmed();
    link.title = title;
    link.mapUuid = mapUuid;
    link.linkedAt = QDateTime::currentDateTimeUtc();
    if (!link.save(root, &result.error)) {
        result.ok = false;
        return result;
    }
    result.changed = 1;

    // 库侧跟着转成"已确认"：这条关联是玩家自己点的，不是匹配器猜的。
    // 走 setHallLink（非静态）而不是 markHallVerified：后者读改写索引、绕过内存态与 changed
    const QString file = libraryFileForInstance(root);
    if (!file.isEmpty()) {
        MapLibrary library;
        library.reload();
        if (!library.setHallLink(file, link.slug, true)) {
            result.ok = false;
            result.error = tr("实例已关联，但库索引写入失败（%1）。").arg(QDir::toNativeSeparators(MapLibrary::indexPath()));
            return result;
        }
    }

    emit changed();
    return result;
}

MapLinkService::Result MapLinkService::unlinkInstance(MinecraftInstance* instance)
{
    Result result;
    if (instance == nullptr) {
        result.ok = false;
        return result;
    }

    const QString root = instance->instanceRoot();
    const QString file = libraryFileForInstance(root);
    const bool hadLink = MapHallLink::load(root).isValid();
    MapHallLink::clear(root);
    if (hadLink)
        result.changed = 1;

    // 库侧只把"人工确认"撤回，slug 留着 —— 包还是那张图，改它只能在库页做
    if (!file.isEmpty()) {
        MapLibrary library;
        library.reload();
        QString current;
        for (const auto& item : library.items()) {
            if (item.file == file) {
                current = item.hallSlug;
                break;
            }
        }
        if (!current.isEmpty() && library.setHallLink(file, current, false))
            ++result.changed;
    }

    emit changed();
    return result;
}

MapLinkService::Result MapLinkService::linkLibraryFiles(const QStringList& files, const QString& slug)
{
    Result result;
    const QString trimmed = slug.trimmed();
    if (files.isEmpty() || trimmed.isEmpty()) {
        result.ok = false;
        result.error = tr("没有可关联的目标。");
        return result;
    }

    MapLibrary library;
    library.reload();
    QList<MapLibrary::HallLinkEdit> edits;
    for (const auto& file : files)
        edits.append({ file, trimmed, true });

    QString error;
    const int touched = library.applyHallLinkEdits(edits, &error);
    if (!error.isEmpty()) {
        result.ok = false;
        result.error = error;
        return result;
    }
    result.changed = touched;

    // 投影到实例：用这些包的实例，hall-link.json 一起改成这张图
    const auto row = HallCache::findListRow(trimmed);
    const QString title = row.value(QStringLiteral("name")).toString();
    const QString uuid = row.value(QStringLiteral("map_uuid")).toString();
    QString linkError;
    result.changed += applyToInstanceRoots(allInstanceRoots(), files, trimmed, title, uuid, true, &linkError);
    if (!linkError.isEmpty()) {
        result.ok = false;
        result.error = linkError;
    }

    emit changed();
    return result;
}

MapLinkService::Result MapLinkService::unlinkLibraryFiles(const QStringList& files)
{
    Result result;
    if (files.isEmpty())
        return result;

    MapLibrary library;
    library.reload();
    QList<MapLibrary::HallLinkEdit> edits;
    for (const auto& file : files)
        edits.append({ file, QString(), false });

    QString error;
    result.changed = library.applyHallLinkEdits(edits, &error);
    if (!error.isEmpty()) {
        result.ok = false;
        result.error = error;
        return result;
    }

    QString linkError;
    result.changed += applyToInstanceRoots(allInstanceRoots(), files, QString(), QString(), QString(), false, &linkError);
    if (!linkError.isEmpty()) {
        result.ok = false;
        result.error = linkError;
    }

    emit changed();
    return result;
}

}  // namespace maps
