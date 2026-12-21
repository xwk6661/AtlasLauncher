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
struct CacheStamp {
    qint64 mtimeMs = -1;
    qint64 size = -1;
    quint64 saveGen = 0;
    bool operator==(const CacheStamp& other) const
    {
        return mtimeMs == other.mtimeMs && size == other.size && saveGen == other.saveGen;
    }
};

quint64 g_saveGen = 0;
CacheStamp stampFor(const QFileInfo& info, quint64 gen)
{
    return CacheStamp{ info.lastModified().toMSecsSinceEpoch(), info.size(), gen };
}

QMutex g_indexMutex;
QHash<QString, QJsonObject> g_index;
CacheStamp g_indexStamp;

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
CacheStamp g_snapshotStamp;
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

static HallSnapshot loadWithStamp(CacheStamp* outStamp)
{
    const QFileInfo info(HallCache::path());
    if (!info.exists()) {
        QMutexLocker lock(&g_snapshotMutex);
        g_snapshot = HallSnapshot{};
        g_snapshotStamp = CacheStamp{};
        g_snapshotCached = false;
        if (outStamp != nullptr)
            *outStamp = CacheStamp{};
        return {};
    }

    // 文件没变就直接给内存里那份：43 ms 的解析只在"真的换了文件"时付一次
    CacheStamp stamp;
    {
        QMutexLocker lock(&g_snapshotMutex);
        stamp = stampFor(info, g_saveGen);
        if (g_snapshotCached && stamp == g_snapshotStamp) {
            if (outStamp != nullptr)
                *outStamp = g_snapshotStamp;
            return g_snapshot;
        }
    }

    HallSnapshot snapshot;
    QFile file(HallCache::path());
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

    // 仅当解析期间未发生更新的 save()（g_saveGen 未前进）时才写回内存快照，
    // 避免旧读线程覆盖掉新保存的快照。
    {
        QMutexLocker lock(&g_snapshotMutex);
        if (g_saveGen == stamp.saveGen) {
            g_snapshot = snapshot;
            g_snapshotStamp = stamp;
            g_snapshotCached = snapshot.isValid();
        }
    }
    if (outStamp != nullptr)
        *outStamp = stamp;
    return snapshot;
}

HallSnapshot HallCache::load()
{
    return loadWithStamp(nullptr);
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
    const QFileInfo savedInfo(target);
    QHash<QString, QJsonObject> builtIndex = snapshot.isValid() ? buildIndex(snapshot) : QHash<QString, QJsonObject>{};
    {
        QMutexLocker indexLock(&g_indexMutex);
        QMutexLocker snapLock(&g_snapshotMutex);
        ++g_saveGen;
        const CacheStamp savedStamp = stampFor(savedInfo, g_saveGen);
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
        g_indexStamp = CacheStamp{};
        return {};
    }

    // 文件被同步流程整体换掉时 mtime/size/saveGen 会变，此时重建成索引
    {
        QMutexLocker indexLock(&g_indexMutex);
        QMutexLocker snapLock(&g_snapshotMutex);
        const CacheStamp stamp = stampFor(info, g_saveGen);
        if (!g_index.isEmpty() && stamp == g_indexStamp)
            return g_index.value(slug);
    }

    CacheStamp loadedStamp;
    const HallSnapshot snapshot = loadWithStamp(&loadedStamp);
    if (!snapshot.isValid())
        return {};
    QHash<QString, QJsonObject> built = buildIndex(snapshot);
    const QJsonObject found = built.value(slug);
    QMutexLocker indexLock(&g_indexMutex);
    QMutexLocker snapLock(&g_snapshotMutex);
    if (loadedStamp.saveGen == g_saveGen && loadedStamp == g_snapshotStamp) {
        g_index = std::move(built);
        g_indexStamp = loadedStamp;
    }
    return found;
}

void HallCache::warm()
{
    const QFileInfo info(path());
    if (!info.exists())
        return;

    {
        QMutexLocker indexLock(&g_indexMutex);
        QMutexLocker snapLock(&g_snapshotMutex);
        const CacheStamp stamp = stampFor(info, g_saveGen);
        if (!g_index.isEmpty() && stamp == g_indexStamp)
            return;
    }

    // loadWithStamp() 会顺带把整份快照放进进程内缓存：预热之后 UI 侧再调 load() 只花一次 stat
    CacheStamp loadedStamp;
    const HallSnapshot snapshot = loadWithStamp(&loadedStamp);
    if (!snapshot.isValid())
        return;

    QHash<QString, QJsonObject> built = buildIndex(snapshot);
    QMutexLocker indexLock(&g_indexMutex);
    QMutexLocker snapLock(&g_snapshotMutex);
    if (loadedStamp.saveGen == g_saveGen && loadedStamp == g_snapshotStamp) {
        g_index = std::move(built);
        g_indexStamp = loadedStamp;
    }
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
    g_indexStamp = CacheStamp{};
    {
        QMutexLocker snapshotLock(&g_snapshotMutex);
        ++g_saveGen;
        g_snapshot = HallSnapshot{};
        g_snapshotStamp = CacheStamp{};
        g_snapshotCached = false;
    }
}

qint64 HallCache::sizeBytes()
{
    QFileInfo info(path());
    return info.exists() ? info.size() : 0;
}

}  // namespace maps
