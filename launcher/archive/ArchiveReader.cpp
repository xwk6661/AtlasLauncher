// SPDX-License-Identifier: GPL-3.0-only AND LicenseRef-PublicDomain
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
 *
 *  Additional note: Portions of this file are released into the public domain
 *  under LicenseRef-PublicDomain.
 */
#include "ArchiveReader.h"

#include <archive.h>
#include <archive_entry.h>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

#include "Handle.h"

namespace MMCZip {
QStringList ArchiveReader::getFiles()
{
    return m_fileNames;
}

Result<> ArchiveReader::collectFiles(bool onlyFiles, int maxEntries)
{
    m_fileNames.clear();
    int seen = 0;
    return parse([this, onlyFiles, maxEntries, &seen](File* f) -> Result<> {
        if (maxEntries > 0 && ++seen > maxEntries) {
            return std::unexpected{ QStringLiteral("Archive exceeds maximum allowed entry count (%1)").arg(maxEntries) };
        }
        if (!onlyFiles || f->isFile()) {
            m_fileNames << f->filename();
        }
        return f->skip();
    });
}

using getPathFunc = std::function<const char*(archive_entry*)>;
static QString decodeLibArchivePath(archive_entry* entry, const getPathFunc& getUtf8Path, const getPathFunc& getPath)
{
    auto fileName = QString::fromUtf8(getUtf8Path(entry));
    if (fileName.isEmpty()) {
        fileName = QString::fromLocal8Bit(getPath(entry));
    }
    return fileName;
}

QString ArchiveReader::File::filename()
{
    return decodeLibArchivePath(m_entry, archive_entry_pathname_utf8, archive_entry_pathname);
}

Result<QByteArray> ArchiveReader::File::readAll(qint64 maxBytes)
{
    QByteArray data;
    const void* buff = nullptr;
    size_t size = 0;
    la_int64_t offset = 0;

    int status = 0;
    while ((status = archive_read_data_block(m_archive.get(), &buff, &size, &offset)) == ARCHIVE_OK) {
        if (maxBytes >= 0 && (static_cast<qint64>(size) > maxBytes || static_cast<qint64>(data.size()) > maxBytes - static_cast<qint64>(size))) {
            return std::unexpected{ QString("Archive entry exceeds size limit (%1 bytes)").arg(maxBytes) };
        }
        data.append(static_cast<const char*>(buff), static_cast<qsizetype>(size));
    }
    if (status != ARCHIVE_EOF && status != ARCHIVE_OK) {
        return std::unexpected{ QString("Could not read data block: %1").arg(error()) };
    }
    return data;
}

QDateTime ArchiveReader::File::dateTime()
{
    auto mtime = archive_entry_mtime(m_entry);
    auto mtime_nsec = archive_entry_mtime_nsec(m_entry);
    auto dt = QDateTime::fromSecsSinceEpoch(mtime);
    return dt.addMSecs(mtime_nsec / 1e6);
}

qint64 ArchiveReader::File::size()
{
    return static_cast<qint64>(archive_entry_size(m_entry));
}

int ArchiveReader::File::readNextHeader()
{
    return archive_read_next_header(m_archive.get(), &m_entry);
}

auto ArchiveReader::goToFile(const QString& filename) -> Result<std::unique_ptr<File>>
{
    auto f = std::make_unique<File>();
    auto* a = f->m_archive.get();
    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);
#ifdef Q_OS_WIN
    auto fileName = m_archivePath.toStdWString();
    const int openRes = archive_read_open_filename_w(a, fileName.data(), m_blockSize);
#else
    const QByteArray encodedName = QFile::encodeName(m_archivePath);
    const int openRes = archive_read_open_filename(a, encodedName.constData(), m_blockSize);
#endif
    if (openRes != ARCHIVE_OK) {
        return std::unexpected{ QString("Failed to open archive file %1: %2").arg(m_archivePath, archive_error_string(a)) };
    }

    int r = ARCHIVE_OK;
    while ((r = f->readNextHeader()) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        if (f->filename() == filename) {
            return f;
        }
        TRY(f->skip())
    }

    archive_read_close(a);
    if (r != ARCHIVE_EOF) {
        return std::unexpected{ QString("Failed to read archive header: %1").arg(f->error()) };
    }
    return std::unexpected{ "File not found" };
}

Result<> ArchiveReader::File::readTo(QIODevice& out, qint64 maxBytes)
{
    char buffer[65536];
    qint64 totalWritten = 0;
    for (;;) {
        const la_ssize_t n = archive_read_data(m_archive.get(), buffer, sizeof(buffer));
        if (n == 0)
            return {};
        if (n < 0)
            return std::unexpected{ QString::fromUtf8(archive_error_string(m_archive.get())) };
        if (maxBytes > 0 && static_cast<qint64>(n) > maxBytes - totalWritten)
            return std::unexpected{ QStringLiteral("Archive entry exceeded maximum allowed decompressed size") };
        if (out.write(buffer, n) != n)
            return std::unexpected{ out.errorString() };
        totalWritten += n;
    }
}

Result<QByteArray> ArchiveReader::readFile(const QString& fileName, qint64 maxBytes)
{
    return goToFile(fileName).and_then([maxBytes](const auto& v) -> Result<QByteArray> { return v->readAll(maxBytes); });
}

Result<> ArchiveReader::extractFileTo(const QString& fileName, QIODevice& out, qint64 maxBytes)
{
    return goToFile(fileName).and_then([&out, maxBytes](const auto& v) -> Result<> { return v->readTo(out, maxBytes); });
}

static int copy_data(struct archive* ar,
                     struct archive* aw,
                     bool notBlock = false,
                     qint64* cumulativeBytes = nullptr,
                     qint64 maxTotalBytes = -1)
{
    constexpr qint64 kMaxSingleEntryBytes = 4LL * 1024 * 1024 * 1024;  // 4 GiB guard against zip bombs
    int r = 0;
    const void* buff = nullptr;
    size_t size = 0;
    la_int64_t offset = 0;
    qint64 totalWritten = 0;

    for (;;) {
        r = archive_read_data_block(ar, &buff, &size, &offset);
        if (r == ARCHIVE_EOF) {
            return ARCHIVE_OK;
        }
        if (r < ARCHIVE_OK) {
            qCritical() << "Failed reading data block:" << archive_error_string(ar);
            return (r);
        }
        const qint64 chunkBytes = static_cast<qint64>(size);
        if (chunkBytes > kMaxSingleEntryBytes - totalWritten || offset < 0 || offset > kMaxSingleEntryBytes - chunkBytes) {
            qCritical() << "Archive entry exceeded maximum allowed decompressed size or sparse offset:" << kMaxSingleEntryBytes;
            return ARCHIVE_FATAL;
        }
        if (cumulativeBytes != nullptr && maxTotalBytes > 0) {
            if (chunkBytes > maxTotalBytes - *cumulativeBytes) {
                qCritical() << "Archive exceeded maximum allowed cumulative decompressed size:" << maxTotalBytes;
                return ARCHIVE_FATAL;
            }
            *cumulativeBytes += chunkBytes;
        }
        totalWritten += chunkBytes;
        if (notBlock) {
            r = archive_write_data(aw, buff, size);
        } else {
            r = archive_write_data_block(aw, buff, size, offset);
        }
        if (r < ARCHIVE_OK) {
            qCritical() << "Failed writing data block:" << archive_error_string(aw);
            return (r);
        }
    }
}

static bool isPathInsideRoot(const QString& cleanRoot, const QString& candidatePath)
{
    const QString cleanCandidate = QDir::cleanPath(candidatePath);
    if (cleanCandidate == cleanRoot)
        return true;
    const QString prefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : (cleanRoot + QLatin1Char('/'));
#ifdef Q_OS_WIN
    return cleanCandidate.startsWith(prefix, Qt::CaseInsensitive);
#else
    return cleanCandidate.startsWith(prefix, Qt::CaseSensitive);
#endif
}

static bool hasSymlinkAncestorWithinRoot(const QString& cleanRoot, const QString& cleanTarget)
{
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
    QString current = cleanTarget;
    while (!current.isEmpty() && current.compare(cleanRoot, kFsCase) != 0) {
        const QFileInfo fi(current);
        if (fi.isSymLink())
            return true;
        const QString parent = QFileInfo(current).path();
        if (parent == current)
            break;
        current = parent;
    }
    return false;
}

static bool willEscapeRoot(const QDir& root, archive_entry* entry)
{
    auto entryPath = decodeLibArchivePath(entry, archive_entry_pathname_utf8, archive_entry_pathname);
    auto linkTarget = decodeLibArchivePath(entry, archive_entry_symlink_utf8, archive_entry_symlink);
    auto hardLink = decodeLibArchivePath(entry, archive_entry_hardlink_utf8, archive_entry_hardlink);

    if (entryPath.isEmpty()) {
        return false;
    }

    entryPath.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const QString cleanRoot = QDir::cleanPath(root.absolutePath());
    const QString cleanEntryFullPath = QDir::cleanPath(QDir::isAbsolutePath(entryPath) ? entryPath : root.filePath(entryPath));

    if (!isPathInsideRoot(cleanRoot, cleanEntryFullPath)) {
        return true;
    }
    if (hasSymlinkAncestorWithinRoot(cleanRoot, cleanEntryFullPath)) {
        return true;
    }

    if (linkTarget.isEmpty() && hardLink.isEmpty()) {
        return false;
    }

    bool isHardLink = false;
    if (isHardLink = linkTarget.isEmpty(); isHardLink) {
        linkTarget = hardLink;
    }
    linkTarget.replace(QLatin1Char('\\'), QLatin1Char('/'));

    const QDir linkDir = QFileInfo(cleanEntryFullPath).dir();
    if (!QDir::isAbsolutePath(linkTarget)) {
        linkTarget = (!isHardLink ? linkDir : root).filePath(linkTarget);
    }
    const QString cleanLinkTarget = QDir::cleanPath(linkTarget);
    if (!isPathInsideRoot(cleanRoot, cleanLinkTarget)) {
        return true;
    }
    return hasSymlinkAncestorWithinRoot(cleanRoot, cleanLinkTarget);
}

Result<> ArchiveReader::File::writeFile(archive* out, const QString& targetFileName, bool notBlock)
{
    return writeFile(out, targetFileName, {}, notBlock);
};

Result<> ArchiveReader::File::writeFile(archive* out,
                                        const QString& targetFileName,
                                        std::optional<QDir> root,
                                        bool notBlock,
                                        qint64* cumulativeBytes,
                                        qint64 maxTotalBytes)
{
    auto* entry = m_entry;
    Handle<archive_entry, archive_entry_free> entryClone;
    if (!targetFileName.isEmpty()) {
        entryClone.reset(archive_entry_clone(m_entry));
        entry = entryClone;
        auto nameUtf8 = targetFileName.toUtf8();
        archive_entry_set_pathname_utf8(entry, nameUtf8.constData());

        if (root.has_value()) {
            auto hardLink = decodeLibArchivePath(entry, archive_entry_hardlink_utf8, archive_entry_hardlink);
            if (!hardLink.isEmpty() && !QDir::isAbsolutePath(hardLink)) {
                auto targetUtf8 = QDir::cleanPath(root->filePath(hardLink)).toUtf8();
                archive_entry_set_hardlink_utf8(entry, targetUtf8.constData());
            }
        }
    }
    if (root.has_value() && willEscapeRoot(root.value(), entry)) {
        return std::unexpected{ "File is outside root" };
    }
    if (archive_write_header(out, entry) < ARCHIVE_OK) {
        return std::unexpected{ QString("Failed to write header: %1").arg(archive_error_string(out)) };
    }
    if (archive_entry_size(m_entry) > 0 || archive_entry_filetype(m_entry) == AE_IFREG) {
        auto r = copy_data(m_archive.get(), out, notBlock, cumulativeBytes, maxTotalBytes);
        if (r < ARCHIVE_OK) {
            const char* outErr = archive_error_string(out);
            const char* inErr = archive_error_string(m_archive.get());
            const QString errMsg = (outErr != nullptr && outErr[0] != '\0')
                                       ? QString::fromUtf8(outErr)
                                       : ((inErr != nullptr && inErr[0] != '\0') ? QString::fromUtf8(inErr)
                                                                                  : QStringLiteral("archive decompression or size limit error"));
            qCritical() << "Failed reading data block:" << errMsg;
            if (r < ARCHIVE_WARN) {
                return std::unexpected{ QString("Failed reading data block: %1").arg(errMsg) };
            }
        }
    }
    auto r = archive_write_finish_entry(out);
    if (r < ARCHIVE_OK) {
        qCritical() << "Failed to finish writing entry:" << archive_error_string(out);
    }
    if (r < ARCHIVE_WARN) {
        return std::unexpected{ QString("Failed to finish writing entry: %1").arg(archive_error_string(out)) };
    }
    return {};
}

Result<> ArchiveReader::parse(const std::function<Result<bool>(File*)>& doStuff)
{
    auto f = std::make_unique<File>();
    auto* a = f->m_archive.get();
    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);
#ifdef Q_OS_WIN
    auto fileName = m_archivePath.toStdWString();
    const int openRes = archive_read_open_filename_w(a, fileName.data(), m_blockSize);
#else
    const QByteArray encodedName = QFile::encodeName(m_archivePath);
    const int openRes = archive_read_open_filename(a, encodedName.constData(), m_blockSize);
#endif
    if (openRes != ARCHIVE_OK) {
        return std::unexpected{ QString("Failed to open archive file %1: %2").arg(m_archivePath, f->error()) };
    }

    int r = ARCHIVE_OK;
    bool stoppedEarly = false;
    while ((r = f->readNextHeader()) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        TRY_INTO(const bool shouldStop, doStuff(f.get()))
        if (shouldStop) {
            stoppedEarly = true;
            break;
        }
    }

    archive_read_close(a);
    if (!stoppedEarly && r != ARCHIVE_EOF) {
        return std::unexpected{ QString("Failed to read archive header: %1").arg(f->error()) };
    }
    return {};
}

Result<> ArchiveReader::parse(const std::function<Result<>(File*)>& doStuff)
{
    return parse([doStuff](File* f) -> Result<bool> {
        TRY(doStuff(f));
        return false;
    });
}

bool ArchiveReader::File::isFile()
{
    return (archive_entry_filetype(m_entry) & AE_IFMT) == AE_IFREG;
}
Result<> ArchiveReader::File::skip()
{
    if (archive_read_data_skip(m_archive.get()) < ARCHIVE_OK) {
        return std::unexpected{ QString("Could not skip entry: %1").arg(error()) };
    }
    return {};
}
const char* ArchiveReader::File::error()
{
    return archive_error_string(m_archive.get());
}
QString ArchiveReader::getZipName()
{
    return m_archivePath;
}

bool ArchiveReader::exists(const QString& filePath) const
{
    if (filePath == QLatin1String("/") || filePath.isEmpty()) {
        return true;
    }
    // Normalize input path (remove trailing slash, if any)
    QString normalizedPath = QDir::cleanPath(filePath);
    if (normalizedPath.startsWith('/')) {
        normalizedPath.remove(0, 1);
    }
    if (normalizedPath == QLatin1String(".")) {
        return true;
    }
    if (normalizedPath == QLatin1String("..")) {
        return false;  // root only
    }

    // Check for exact file match
    if (m_fileNames.contains(normalizedPath, Qt::CaseInsensitive)) {
        return true;
    }

    // Check for directory existence by seeing if any file starts with that path
    QString dirPath = normalizedPath + QLatin1Char('/');
    for (const QString& f : m_fileNames) {
        if (f.startsWith(dirPath, Qt::CaseInsensitive)) {
            return true;
        }
    }

    return false;
}

ArchiveReader::File::File() : m_archive(archive_read_new()) {}
}  // namespace MMCZip
