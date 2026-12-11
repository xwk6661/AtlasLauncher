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
#include "HallCache.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QHash>
#include <QSet>
#include <QThreadPool>
#include <QtConcurrent>

#include "Application.h"
#include "FileSystem.h"

namespace maps {
namespace {
constexpr int CACHE_SCHEMA = 1;
constexpr const char* CACHE_FILE = "hall-cache.json";

/**
 * slug 索引的进程内缓存。
 *
 * 谁会同时碰它：导入任务在**工作线程**里查站上标题（`MapImportTask`），
 * 本地库面板与实例卡片在 **UI 线程**里查同一张表。原来这张表是函数内静态
 * `QHash`，没有锁 —— 一边 `clear()+insert()` 重哈希、另一边 `value()` 就是
 * 未定义行为（审查 P0-1）。现在：锁只保护"命中判断 / 整体换入"，解析在锁外，
 * 所以 UI 不会被 3.6 MB 的解析按住。
 */
QMutex g_indexMutex;
QHash<QString, QJsonObject> g_index;
QDateTime g_indexStamp;

/**
 * 整份快照的进程内缓存（2026-12-06 加）。
 *
 * 为什么必须缓存：`HallCache::load()` 要把 3.6 MB 的 JSON 解析成四张表。本机实测
 * `QJsonDocument::fromJson` 单次 **43 ms**（见 06 §194），而调用点全在 UI 线程上：
 * 启动 20 秒后的 `maybeUpdateHallLibrary`、打开大厅页的 `reloadLibrary`、本地库页、
 * 待确认关联页、`MapLibrary` 的自动关联各一次 —— 每次切页都白卡 40 多毫秒。
 *
 * 原来 `warm()` 只把 slug 索引留下、把解析出来的快照丢掉，于是"预热过"和"没预热"
 * 对 `load()` 毫无区别。现在两份缓存共用一个 mtime：文件没变就返回内存里这份
 * （QJsonArray 是隐式共享，拷出去不复制数据）；文件被同步流程整体换掉时 mtime 变，
 * 下一次调用才重新解析。
 */
QMutex g_snapshotMutex;
HallSnapshot g_snapshot;
QDateTime g_snapshotStamp;
bool g_snapshotCached = false;

QHash<QString, QJsonObject> buildIndex(const HallSnapshot& snapshot)
{
    QHash<QString, QJsonObject> built;
    built.reserve(snapshot.listRows.size());
    for (const auto& value : snapshot.listRows) {
        const QJsonObject row = value.toObject();
        const QString key = row.value(QStringLiteral("slug")).toString();
        if (!key.isEmpty())
            built.insert(key, row);
    }
    return built;
}
}  // namespace

QString HallCache::path()
{
    auto* app = APPLICATION_DYN;
    const QString root = app != nullptr ? app->dataRoot() : QDir::currentPath();
    return FS::PathCombine(root, "maps", QString::fromLatin1(CACHE_FILE));
}

HallSnapshot HallCache::load()
{
    const QFileInfo info(path());
    if (!info.exists()) {
        QMutexLocker lock(&g_snapshotMutex);
        g_snapshot = HallSnapshot{};
        g_snapshotStamp = QDateTime();
        g_snapshotCached = false;
        return {};
    }

    // 文件没变就直接给内存里那份：43 ms 的解析只在"真的换了文件"时付一次
    const QDateTime stamp = info.lastModified();
    {
        QMutexLocker lock(&g_snapshotMutex);
        if (g_snapshotCached && stamp == g_snapshotStamp)
            return g_snapshot;
    }

    HallSnapshot snapshot;
    QFile file(path());
    if (!file.open(QIODevice::ReadOnly))
        return snapshot;

    const auto document = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (!document.isObject())
        return snapshot;

    const auto root = document.object();
    if (root.value(QStringLiteral("schema")).toInt() != CACHE_SCHEMA)
        return snapshot;  // 版本不对就当没有，下一次同步会重写

    snapshot.fetchedAt = QDateTime::fromString(root.value(QStringLiteral("fetchedAt")).toString(), Qt::ISODate);
    snapshot.listRows = root.value(QStringLiteral("list")).toArray();
    snapshot.detailRows = root.value(QStringLiteral("details")).toArray();
    snapshot.userRows = root.value(QStringLiteral("users")).toArray();
    snapshot.reviewRows = root.value(QStringLiteral("reviews")).toArray();

    // 存的时候仍用读之前那个 stamp：解析期间文件若被换掉，下一次调用会因 mtime
    // 不同而重新解析，不会把旧内容当成新内容。
    {
        QMutexLocker lock(&g_snapshotMutex);
        g_snapshot = snapshot;
        g_snapshotStamp = stamp;
        g_snapshotCached = snapshot.isValid();
    }
    return snapshot;
}

bool HallCache::detailsCoverList(const HallSnapshot& snapshot)
{
    if (!snapshot.isValid())
        return false;

    QSet<QString> detailSlugs;
    detailSlugs.reserve(snapshot.detailRows.size());
    for (const auto& value : snapshot.detailRows)
        detailSlugs.insert(value.toObject().value(QStringLiteral("slug")).toString());

    for (const auto& value : snapshot.listRows) {
        const QString slug = value.toObject().value(QStringLiteral("slug")).toString();
        if (!slug.isEmpty() && !detailSlugs.contains(slug))
            return false;
    }
    return true;
}

bool HallCache::save(const HallSnapshot& snapshot, QString* error)
{
    const QString target = path();
    QDir().mkpath(QFileInfo(target).absolutePath());

    QJsonObject root;
    root.insert(QStringLiteral("schema"), CACHE_SCHEMA);
    root.insert(QStringLiteral("fetchedAt"), snapshot.fetchedAt.toUTC().toString(Qt::ISODate));
    root.insert(QStringLiteral("list"), snapshot.listRows);
    root.insert(QStringLiteral("details"), snapshot.detailRows);
    root.insert(QStringLiteral("users"), snapshot.userRows);
    root.insert(QStringLiteral("reviews"), snapshot.reviewRows);

    // QSaveFile：写失败时原文件不动，不会留下"半个缓存"
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr)
            *error = file.errorString();
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!file.commit()) {
        if (error != nullptr)
            *error = file.errorString();
        return false;
    }

    // 刚写进去的就是最新内容：快照与 slug 索引同步刷新，省掉下一次 UI 线程解析与重建
    // 锁顺序与 clear() 一致：先 g_indexMutex，再 g_snapshotMutex
    const QDateTime savedStamp = QFileInfo(target).lastModified();
    QHash<QString, QJsonObject> builtIndex = snapshot.isValid() ? buildIndex(snapshot) : QHash<QString, QJsonObject>{};
    {
        QMutexLocker indexLock(&g_indexMutex);
        QMutexLocker snapLock(&g_snapshotMutex);
        g_index = std::move(builtIndex);
        g_indexStamp = savedStamp;
        g_snapshot = snapshot;
        g_snapshotStamp = savedStamp;
        g_snapshotCached = snapshot.isValid();
    }
    return true;
}

QJsonObject HallCache::findListRow(const QString& slug)
{
    if (slug.isEmpty())
        return {};

    const QFileInfo info(path());
    if (!info.exists()) {
        QMutexLocker lock(&g_indexMutex);
        g_index.clear();
        g_indexStamp = QDateTime();
        return {};
    }

    // 文件被同步流程整体换掉时 mtime 会变，此时重建成索引
    const QDateTime stamp = info.lastModified();
    {
        QMutexLocker lock(&g_indexMutex);
        if (!g_index.isEmpty() && stamp == g_indexStamp)
            return g_index.value(slug);
    }

    const HallSnapshot snapshot = load();
    QMutexLocker lock(&g_indexMutex);
    g_index = buildIndex(snapshot);
    g_indexStamp = stamp;
    return g_index.value(slug);
}

void HallCache::warm()
{
    const QFileInfo info(path());
    if (!info.exists())
        return;

    const QDateTime stamp = info.lastModified();
    {
        QMutexLocker lock(&g_indexMutex);
        if (!g_index.isEmpty() && stamp == g_indexStamp)
            return;
    }

    // load() 会顺带把整份快照放进进程内缓存：预热之后 UI 侧再调 load() 只花一次 stat
    const HallSnapshot snapshot = load();
    if (!snapshot.isValid())
        return;

    QMutexLocker lock(&g_indexMutex);
    g_index = buildIndex(snapshot);
    g_indexStamp = stamp;
}

void HallCache::warmAsync()
{
    // 启动时就把 3.6 MB 解析掉：这份表第一次被查往往发生在"打开本地库"这种
    // 该立刻出画面的动作里（审查 P1-3）。
    QtConcurrent::run(QThreadPool::globalInstance(), [] { HallCache::warm(); });
}

void HallCache::clear()
{
    QFile::remove(path());
    QMutexLocker lock(&g_indexMutex);
    g_index.clear();
    g_indexStamp = QDateTime();
    {
        QMutexLocker snapshotLock(&g_snapshotMutex);
        g_snapshot = HallSnapshot{};
        g_snapshotStamp = QDateTime();
        g_snapshotCached = false;
    }
}

qint64 HallCache::sizeBytes()
{
    QFileInfo info(path());
    return info.exists() ? info.size() : 0;
}

}  // namespace maps
