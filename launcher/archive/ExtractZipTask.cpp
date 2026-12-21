// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2025 Trial97 <alexandru.tripon97@gmail.com>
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
#include "ExtractZipTask.h"
#include <QFileInfo>
#include <QMetaObject>
#include <QtConcurrent>
#include "FileSystem.h"
#include "archive/ArchiveReader.h"
#include "archive/ArchiveWriter.h"

namespace MMCZip {

ExtractZipTask::~ExtractZipTask()
{
    m_zipWatcher.disconnect(this);
    if (m_zipFuture.isRunning()) {
        m_zipFuture.cancel();
        m_zipFuture.waitForFinished();
    }
}

void ExtractZipTask::executeTask()
{
    m_zipFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this]() { return extractZip(); });
    connect(&m_zipWatcher, &QFutureWatcher<Result<>>::finished, this, &ExtractZipTask::finish);
    m_zipWatcher.setFuture(m_zipFuture);
}

auto ExtractZipTask::extractZip() -> Result<>
{
    auto target = m_outputDir.absolutePath();
    auto target_top_dir = QUrl::fromLocalFile(target);

    QStringList extracted;

    qDebug() << "Extracting subdir" << m_subdirectory << "from" << m_input.getZipName() << "to" << target;
    TRY(m_input.collectFiles())

    if (m_input.getFiles().isEmpty()) {
        logWarning(tr("Extracting empty archives seems odd..."));
        return {};
    }

    auto extPtr = ArchiveWriter::createDiskWriter();
    auto ext = extPtr.get();

    const qint64 totalEntries = m_input.getFiles().count();
    qint64 processedEntries = 0;
    QMetaObject::invokeMethod(this, [this, totalEntries] {
        setStatus("Extracting files...");
        setProgress(0, totalEntries);
    }, Qt::QueuedConnection);
    auto fileName = m_input.getZipName();
    constexpr qint64 kMaxTotalExtractBytes = 16LL * 1024 * 1024 * 1024;  // 16 GiB
    constexpr int kMaxExtractEntries = 200000;
    qint64 cumulativeBytes = 0;
    int entryCount = 0;
    const QString cleanRoot = QDir::cleanPath(target_top_dir.toLocalFile());
    const QString rootPrefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : (cleanRoot + QLatin1Char('/'));

    if (const auto result = m_input.parse([this, &target, &target_top_dir, &cleanRoot, &rootPrefix, ext, &extracted,
                                           &cumulativeBytes, &entryCount, &processedEntries, totalEntries](ArchiveReader::File* f) -> Result<> {
            if (m_zipFuture.isCanceled())
                return std::unexpected{ "Cancelled" };
            const qint64 current = ++processedEntries;
            QMetaObject::invokeMethod(this, [this, current, totalEntries] {
                setProgress(current, totalEntries);
            }, Qt::QueuedConnection);
            QString file_name = f->filename();
            if (!file_name.startsWith(m_subdirectory)) {
                return f->skip();
            }

            if (++entryCount > kMaxExtractEntries) {
                return std::unexpected(QStringLiteral("Archive exceeds maximum allowed entry count (%1)").arg(kMaxExtractEntries));
            }
            if (cumulativeBytes >= kMaxTotalExtractBytes) {
                return std::unexpected(QStringLiteral("Archive exceeds maximum allowed extracted size"));
            }

            auto relative_file_name = QDir::fromNativeSeparators(file_name.mid(m_subdirectory.size()));
            auto original_name = relative_file_name;
            const QString unpackStatus = "Unpacking: " + relative_file_name;
            QMetaObject::invokeMethod(this, [this, unpackStatus] {
                setStatus(unpackStatus);
            }, Qt::QueuedConnection);

            // Normalize backslash separators before path-escape checks on all platforms
            relative_file_name.replace(QLatin1Char('\\'), QLatin1Char('/'));

            // Fix subdirs/files ending with a / getting transformed into absolute paths
            while (relative_file_name.startsWith('/'))
                relative_file_name = relative_file_name.mid(1);

            // Reject drive-letter/ADS or parent-traversal segments BEFORE touching the filesystem
            const QStringList rawSegments = relative_file_name.split('/', Qt::SkipEmptyParts);
            for (const QString& seg : rawSegments) {
                if (seg == QLatin1String("..") || seg.contains(QLatin1Char(':'))) {
                    return std::unexpected(tr("Extracting %1 was cancelled, because it was effectively outside of the target path %2")
                                               .arg(original_name, target));
                }
            }

            // Fix weird "folders with a single file get squashed" thing
            QString sub_path;
            if (relative_file_name.contains('/') && !relative_file_name.endsWith('/')) {
                sub_path = relative_file_name.section('/', 0, -2) + '/';

                relative_file_name = relative_file_name.split('/').last();
            }

            QString target_file_path;
            if (relative_file_name.isEmpty()) {
                target_file_path = target + '/';
            } else {
                target_file_path = FS::PathCombine(target_top_dir.toLocalFile(), sub_path, relative_file_name);
                if (relative_file_name.endsWith('/') && !target_file_path.endsWith('/'))
                    target_file_path += '/';
            }

            const QString cleanTargetPath = QDir::cleanPath(target_file_path);
#ifdef Q_OS_WIN
            constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
            constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
            const bool isRootEntry = (cleanTargetPath.compare(cleanRoot, kFsCase) == 0);
            const bool insideRoot = isRootEntry || cleanTargetPath.startsWith(rootPrefix, kFsCase);
            if (!insideRoot || (!isRootEntry && !target_top_dir.isParentOf(QUrl::fromLocalFile(cleanTargetPath)))) {
                return std::unexpected(tr("Extracting %1 was cancelled, because it was effectively outside of the target path %2")
                                           .arg(relative_file_name, target));
            }

            // Probe leaf target and existing ancestor directories for symlinks before creating directories
            QString probe = cleanTargetPath;
            while (!probe.isEmpty() && probe.compare(cleanRoot, kFsCase) != 0) {
                const QFileInfo fi(probe);
                if (fi.isSymLink()) {
                    return std::unexpected(tr("Extracting %1 was cancelled, because it was effectively outside of the target path %2")
                                               .arg(original_name, target));
                }
                const QString parent = fi.path();
                if (parent == probe)
                    break;
                probe = parent;
            }

            const bool existedBefore = QFileInfo::exists(target_file_path);
            // only create the folder if is not outside
            FS::ensureFilePathExists(target_file_path);

            if (const auto writeResult = f->writeFile(ext, target_file_path, target, false, &cumulativeBytes, kMaxTotalExtractBytes); !writeResult) {
                return std::unexpected(tr("Failed to extract file %1 to %2: %3").arg(original_name, target_file_path, writeResult.error()));
            }
            if (!existedBefore)
                extracted.append(target_file_path);

            qDebug() << "Extracted file" << relative_file_name << "to" << target_file_path;
            return {};
        });
        !result) {
        FS::removeFiles(extracted);
        return std::unexpected{ result.error() };
    }
    return {};
}

void ExtractZipTask::finish()
{
    if (m_zipFuture.isCanceled()) {
        emitAborted();
    } else if (auto result = m_zipFuture.result(); !result) {
        emitFailed(result.error());
    } else {
        emitSucceeded();
    }
}

bool ExtractZipTask::abort()
{
    if (m_zipFuture.isRunning()) {
        m_zipFuture.cancel();
        // NOTE: Here we don't do `emitAborted()` because it will be done when `m_build_zip_future` actually cancels, which may not occur
        // immediately.
        return true;
    }
    return false;
}

}  // namespace MMCZip
