// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas - Minecraft Launcher
 *  Copyright (c) 2026 Atlas contributors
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
#include "MapDiskCleanup.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QRegularExpression>
#include <QFileInfo>
#include <QThreadPool>

#include "Application.h"
#include "FileSystem.h"
#include "ResourcePaths.h"
#include "settings/SettingsObject.h"

namespace maps {
namespace {

qint64 calculateDirectorySize(const QString& dirPath)
{
    qint64 size = 0;
    QDirIterator it(dirPath, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        size += it.fileInfo().size();
    }
    return size;
}

/// 「要清哪些目录」这份纯数据。只在 GUI 线程结算，再整份交给工作线程。
struct CleanupTargets {
    QString instancesDir;
    QStringList dirs;
};

/**
 * 在**调用线程**把目标算成纯字符串。
 *
 * `APPLICATION_DYN->settings()`、`dataRoot()`、`resource::assetsDir()` 都读全局状态
 * （后者还要读设置项），只能在 GUI 线程用；线程池里的 lambda 直接访问既是跨线程，
 * 启动退出阶段还可能撞上已析构的 Application。
 */
CleanupTargets collectTargets()
{
    CleanupTargets targets;

    // 1. instances/.tmp 孤儿临时目录（上次意外崩溃/强杀留下的半截导入）
    if (APPLICATION_DYN && APPLICATION_DYN->settings())
        targets.instancesDir = APPLICATION_DYN->settings()->get("InstanceDir").toString();
    if (targets.instancesDir.isEmpty())
        targets.instancesDir = FS::PathCombine(QDir::currentPath(), "instances");

    // 2. assets / libraries / java / meta / instances 里的悬挂与过期 .part
    targets.dirs << resource::assetsDir() << resource::librariesDir() << resource::javaDir();
    if (APPLICATION_DYN)
        targets.dirs << FS::PathCombine(APPLICATION_DYN->dataRoot(), "meta");
    else
        targets.dirs << FS::PathCombine(QDir::currentPath(), "meta");
    if (!targets.instancesDir.isEmpty())
        targets.dirs << targets.instancesDir;
    targets.dirs.removeDuplicates();

    return targets;
}

}  // namespace

CleanupStats MapDiskCleanup::cleanDirectoryTree(const QString& rootDir, int maxAgeDays)
{
    CleanupStats stats;
    if (rootDir.isEmpty() || !QDir(rootDir).exists())
        return stats;

    const QDateTime now = QDateTime::currentDateTime();

    QDirIterator it(rootDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QString fileName = it.fileName();
        const QString filePath = it.filePath();

        // 1. *.part.parallel（分片临时空洞文件）或 *.part-<hex>[.parallel]（私有 Sink 临时占用文件）
        // 严格匹配末尾后缀，且增加最小陈旧时间保护（>= 1 小时），避免并发下载时误删正在写入的分片
        static const QRegularExpression kPrivatePartRe(QStringLiteral("\\.part-[0-9a-fA-F]+(\\.parallel)?$"));
        if (fileName.endsWith(QStringLiteral(".part.parallel")) || kPrivatePartRe.match(fileName).hasMatch()) {
            const QDateTime mtime = it.fileInfo().lastModified();
            // 即使手动清理传 maxAgeDays <= 0，也保留 10 分钟保护窗口，避免误删正在写入的活跃分片
            const qint64 graceSecs = maxAgeDays <= 0 ? 600 : 3600;
            if (mtime.isValid() && mtime.secsTo(now) >= graceSecs) {
                const qint64 size = it.fileInfo().size();
                if (QFile::remove(filePath)) {
                    stats.removedParallelPartFiles++;
                    stats.freedBytes += size;
                }
            }
            continue;
        }

        // 2. 超过 maxAgeDays 天未修改的 *.part 悬挂断点文件（跳过存档目录，且手动清理时保留 10 分钟保护窗口）
        if (fileName.endsWith(QStringLiteral(".part"))) {
            const QString normalizedPath = QDir::fromNativeSeparators(filePath);
            if (normalizedPath.contains(QStringLiteral("/saves/"), Qt::CaseInsensitive))
                continue;
            const QDateTime mtime = it.fileInfo().lastModified();
            const qint64 graceSecs = maxAgeDays <= 0 ? 600 : static_cast<qint64>(maxAgeDays) * 86400;
            if (mtime.isValid() && mtime.secsTo(now) >= graceSecs) {
                const qint64 size = it.fileInfo().size();
                if (QFile::remove(filePath)) {
                    stats.removedStalePartFiles++;
                    stats.freedBytes += size;
                }
            }
        }
    }

    return stats;
}

CleanupStats MapDiskCleanup::cleanStaleResidues(int maxAgeDays)
{
    const auto targets = collectTargets();
    return cleanStaleResidues(targets.dirs, targets.instancesDir, maxAgeDays);
}

CleanupStats MapDiskCleanup::cleanStaleResidues(const QStringList& targetDirs, const QString& instancesDir, int maxAgeDays)
{
    CleanupStats totalStats;

    // 1. 清理 instances/.tmp 孤儿临时目录
    if (!instancesDir.isEmpty()) {
        const QString tmpDir = FS::PathCombine(instancesDir, ".tmp");
        const QFileInfo tmpInfo(tmpDir);
        if (tmpInfo.exists() && tmpInfo.isDir() && !tmpInfo.isSymLink()) {
            const QString canonicalTmp = tmpInfo.canonicalFilePath();
            const QString canonicalPrefix = canonicalTmp.endsWith(QLatin1Char('/')) ? canonicalTmp : (canonicalTmp + QLatin1Char('/'));
            QDir dir(tmpDir);
            const QDateTime now = QDateTime::currentDateTime();
            constexpr qint64 kTmpDirGraceSecs = 3600;
#ifdef Q_OS_WIN
            constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
            constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
            const auto entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
            for (const auto& info : entries) {
                if (info.isSymLink())
                    continue;
                const QDateTime mtime = info.lastModified();
                // 即使手动清理传 maxAgeDays <= 0，也保留 10 分钟保护窗口，避免误删正在进行的导入临时目录
                const qint64 tmpGraceSecs = maxAgeDays <= 0 ? 600 : kTmpDirGraceSecs;
                if (!mtime.isValid() || mtime.secsTo(now) < tmpGraceSecs)
                    continue;
                const QString canonicalEntry = info.canonicalFilePath();
                if (!canonicalTmp.isEmpty() && !canonicalEntry.isEmpty() &&
                    !canonicalEntry.startsWith(canonicalPrefix, kFsCase)) {
                    continue;
                }
                const qint64 size = calculateDirectorySize(info.absoluteFilePath());
                if (FS::deletePath(info.absoluteFilePath())) {
                    totalStats.removedTmpInstanceDirs++;
                    totalStats.freedBytes += size;
                }
            }
        }
    }

    // 2. 清理 assets, libraries, java, meta, instances 里的悬挂/过期 part 文件
    for (const auto& path : targetDirs) {
        const auto stats = cleanDirectoryTree(path, maxAgeDays);
        totalStats.removedParallelPartFiles += stats.removedParallelPartFiles;
        totalStats.removedStalePartFiles += stats.removedStalePartFiles;
        totalStats.freedBytes += stats.freedBytes;
    }

    if (totalStats.removedParallelPartFiles > 0 || totalStats.removedStalePartFiles > 0 || totalStats.removedTmpInstanceDirs > 0) {
        qInfo() << "MapDiskCleanup: freed" << totalStats.freedBytes << "bytes ("
                << totalStats.removedParallelPartFiles << "parallel part files,"
                << totalStats.removedStalePartFiles << "stale part files,"
                << totalStats.removedTmpInstanceDirs << "orphaned tmp instance dirs)";
    }

    return totalStats;
}

void MapDiskCleanup::cleanAsync(int maxAgeDays)
{
    // 取值就在调用线程（GUI）做完，工作线程只拿到一份字符串清单
    const auto targets = collectTargets();
    QThreadPool::globalInstance()->start([targets, maxAgeDays]() {
        cleanStaleResidues(targets.dirs, targets.instancesDir, maxAgeDays);
    });
}

}  // namespace maps
