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
#include "MapIconSources.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QUuid>

#include "BaseInstance.h"
#include "FileSystem.h"
#include "MMCZip.h"
#include "MapHallLink.h"
#include "MapMeta.h"
#include "HallCache.h"

namespace maps {

namespace {

/// 目录下那个 icon.png，没有就返回空
QString iconIn(const QString& dir)
{
    if (dir.isEmpty())
        return {};
    const QString path = FS::PathCombine(dir, QStringLiteral("icon.png"));
    return QFileInfo::exists(path) ? path : QString();
}

/// 从压缩包里抽一个 icon.png 到临时文件。浅层优先（`icon.png` > `a/icon.png` > `a/b/icon.png`）。
std::optional<LocalIconSource> extractIconFrom(const QString& archivePath, const QString& label)
{
    if (archivePath.isEmpty() || !QFileInfo::exists(archivePath))
        return std::nullopt;

    // getFiles() 只是把 collectFiles() 的结果吐出来 —— 必须显式列一遍
    QString best;
    {
        MMCZip::ArchiveReader lister(archivePath);
        if (!lister.collectFiles())
            return std::nullopt;
        for (const auto& entry : lister.getFiles()) {
            if (!entry.endsWith(QLatin1String("icon.png"), Qt::CaseInsensitive))
                continue;
            if (best.isEmpty() || entry.count(QLatin1Char('/')) < best.count(QLatin1Char('/')))
                best = entry;
        }
    }
    if (best.isEmpty())
        return std::nullopt;

    // 另开一个 reader 取内容：上面那个已经遍历到末尾了
    MMCZip::ArchiveReader reader(archivePath);
    const auto data = reader.readFile(best);
    if (!data)
        return std::nullopt;

    const QString temp = QDir::temp().filePath(QStringLiteral("atlas-icon-%1.png").arg(QUuid::createUuid().toString(QUuid::Id128)));
    QFile out(temp);
    if (!out.open(QIODevice::WriteOnly))
        return std::nullopt;
    if (out.write(*data) != data->size())
        return std::nullopt;
    out.close();

    return LocalIconSource{ temp, label, true };
}

}  // namespace

std::optional<LocalIconSource> findLocalMapIcon(BaseInstance* instance)
{
    if (instance == nullptr)
        return std::nullopt;

    const QString root = instance->instanceRoot();

    // 1. 导入时就抽到实例根目录的封面
    if (const QString path = iconIn(root); !path.isEmpty())
        return LocalIconSource{ path, QObject::tr("实例根目录的 icon.png"), false };

    const auto meta = MapMeta::load(root);

    // 2. map.json 记的那个世界
    for (const auto& world : meta.worlds) {
        const QString path = iconIn(FS::PathCombine(instance->gameRoot(), QStringLiteral("saves"), world.folder));
        if (!path.isEmpty())
            return LocalIconSource{ path, QObject::tr("存档 %1 的 icon.png").arg(world.folder), false };
    }

    // 3. 任意存档，新的优先（"最近玩过的那个"通常就是玩家想问的那个）
    QDir saves(FS::PathCombine(instance->gameRoot(), QStringLiteral("saves")));
    if (saves.exists()) {
        for (const auto& entry : saves.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time)) {
            if (const QString path = iconIn(entry.filePath()); !path.isEmpty())
                return LocalIconSource{ path, QObject::tr("存档 %1 的 icon.png").arg(entry.fileName()), false };
        }
    }

    // 4. 原始归档
    QString archive = meta.archive.libraryCopy;
    if (archive.isEmpty() || !QFileInfo::exists(archive))
        archive = meta.archive.path;
    return extractIconFrom(archive, QObject::tr("地图归档里的 icon.png"));
}

std::optional<LocalIconSource> findLocalPackIcon(BaseInstance* instance)
{
    if (instance == nullptr)
        return std::nullopt;

    const QString config = FS::PathCombine(instance->gameRoot(), QStringLiteral("icon.png"));
    if (QFileInfo::exists(config))
        return LocalIconSource{ config, QObject::tr("整合包自带的 icon.png"), false };

    const QString root = iconIn(instance->instanceRoot());
    if (!root.isEmpty())
        return LocalIconSource{ root, QObject::tr("实例根目录的 icon.png"), false };

    const QString overrides = iconIn(FS::PathCombine(instance->instanceRoot(), QStringLiteral("overrides")));
    if (!overrides.isEmpty())
        return LocalIconSource{ overrides, QObject::tr("overrides/icon.png"), false };

    return std::nullopt;
}

QString hallCoverUrl(BaseInstance* instance)
{
    if (instance == nullptr)
        return {};

    const auto link = MapHallLink::load(instance->instanceRoot());
    if (!link.isValid())
        return {};

    const auto row = HallCache::findListRow(link.slug);
    if (row.isEmpty())
        return {};

    return row.value(QStringLiteral("image_main")).toString();
}

}  // namespace maps
