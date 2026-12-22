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
#include "LocalPackUpdateTask.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>
#include <QtConcurrent>

#include "FileSystem.h"
#include "MMCZip.h"
#include "MapProjectArchive.h"

namespace maps::localpack {
namespace {

constexpr auto kManifestFile = "local-pack.json";

QString normalizeRelPath(const QString& raw)
{
    QString normalized = raw;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (normalized.startsWith(QLatin1String("./")))
        normalized.remove(0, 2);
    while (normalized.startsWith(QLatin1Char('/')))
        normalized.remove(0, 1);
    return normalized;
}

bool isSafeRelativePath(const QString& relPath)
{
    if (relPath.isEmpty() || relPath.startsWith(QLatin1Char('/')) || relPath.startsWith(QLatin1Char('\\')) ||
        relPath.contains(QLatin1Char(':')) || relPath.contains(QLatin1Char('\\'))) {
        return false;
    }
    const QStringList parts = relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return false;
    static const QSet<QString> kReservedNames = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),  QStringLiteral("NUL"),
        QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"), QStringLiteral("COM4"),
        QStringLiteral("COM5"), QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
        QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"), QStringLiteral("LPT7"),
        QStringLiteral("LPT8"), QStringLiteral("LPT9"),
    };
    for (const QString& part : parts) {
        if (part == QLatin1String(".") || part == QLatin1String(".."))
            return false;
        if (part.endsWith(QLatin1Char('.')) || part.endsWith(QLatin1Char(' ')))
            return false;
        const QString base = part.section(QLatin1Char('.'), 0, 0).toUpper();
        if (kReservedNames.contains(base))
            return false;
    }
    return true;
}

bool isConfigPath(const QString& relPath)
{
    return relPath.startsWith(QLatin1String("config/"), Qt::CaseInsensitive);
}

bool isCleanableManagedPath(const QString& relPath)
{
    static const QStringList kCleanablePrefixes = {
        QStringLiteral("mods/"),
        QStringLiteral("scripts/"),
        QStringLiteral("kubejs/"),
        QStringLiteral("defaultconfigs/"),
    };
    for (const QString& prefix : kCleanablePrefixes) {
        if (relPath.startsWith(prefix, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

/// 防止目标路径通过已有符号链接/目录联接逃逸出根目录
bool isWithinCanonicalRoot(const QString& targetPath, const QString& rootCanonical)
{
    if (rootCanonical.isEmpty())
        return false;
    const QString rootPrefix = rootCanonical.endsWith(QLatin1Char('/')) ? rootCanonical : rootCanonical + QLatin1Char('/');
    const QFileInfo targetInfo(targetPath);
    if (targetInfo.isSymLink())
        return false;

    // 向上找到最近的已存在祖先目录，校验其真实路径仍在根目录下
    QDir probe(targetInfo.absolutePath());
    while (!probe.exists()) {
        const QString current = probe.absolutePath();
        if (!probe.cdUp() || probe.absolutePath() == current)
            return false;
    }
    const QString ancestorCanonical = QFileInfo(probe.absolutePath()).canonicalFilePath();
    if (ancestorCanonical.isEmpty())
        return false;
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
    if (ancestorCanonical.compare(rootCanonical, kFsCase) == 0)
        return true;
    return ancestorCanonical.startsWith(rootPrefix, kFsCase);
}

struct PackLayout {
    QString packRoot;
    QString sourceGameDir;
    QString mmcPackJson;
};

bool hasPackContentDirs(const QString& dirPath)
{
    static const QStringList kMarkers = {
        QStringLiteral("mods"),
        QStringLiteral("config"),
        QStringLiteral("scripts"),
        QStringLiteral("kubejs"),
        QStringLiteral("resourcepacks"),
        QStringLiteral("shaderpacks"),
        QStringLiteral("defaultconfigs"),
    };
    const QDir dir(dirPath);
    for (const QString& marker : kMarkers) {
        if (QFileInfo(dir.filePath(marker)).isDir())
            return true;
    }
    return false;
}

PackLayout detectPackLayout(const QString& extractedRoot)
{
    PackLayout layout;
    QString candidateRoot = extractedRoot;

    // 常见压缩包会多套 1~3 层目录，或与主目录并排放置 README.txt/更新日志.txt；
    // 当当前层本身不含整合包内容目录且仅有唯一子目录时自动下钻。
    auto looksLikePackRoot = [](const QString& dir) {
        return QFileInfo::exists(FS::PathCombine(dir, QStringLiteral("mmc-pack.json"))) ||
               QFileInfo(FS::PathCombine(dir, QStringLiteral(".minecraft"))).isDir() ||
               QFileInfo(FS::PathCombine(dir, QStringLiteral("minecraft"))).isDir() ||
               QFileInfo(FS::PathCombine(dir, QStringLiteral("overrides"))).isDir() ||
               hasPackContentDirs(dir);
    };
    for (int depth = 0; depth < 3 && !looksLikePackRoot(candidateRoot); ++depth) {
        const QDir curDir(candidateRoot);
        const QFileInfoList dirs = curDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
        if (dirs.size() != 1)
            break;
        candidateRoot = dirs.first().absoluteFilePath();
    }

    layout.packRoot = candidateRoot;
    const QString mmcPack = FS::PathCombine(candidateRoot, QStringLiteral("mmc-pack.json"));
    if (QFileInfo(mmcPack).isFile())
        layout.mmcPackJson = mmcPack;

    const QStringList gameCandidates = {
        FS::PathCombine(candidateRoot, QStringLiteral(".minecraft")),
        FS::PathCombine(candidateRoot, QStringLiteral("minecraft")),
        FS::PathCombine(candidateRoot, QStringLiteral("overrides")),
    };
    for (const QString& gameCandidate : gameCandidates) {
        if (QFileInfo(gameCandidate).isDir()) {
            layout.sourceGameDir = gameCandidate;
            return layout;
        }
    }

    if (hasPackContentDirs(candidateRoot))
        layout.sourceGameDir = candidateRoot;

    return layout;
}

/**
 * 增量更新事务守卫：
 * 所有文件覆盖与旧文件删除前都先在临时目录留存备份，写入新文件时先写同目录临时文件再改名替换。
 * 只要中途出现错误或用户取消，析构时自动逆序回滚全部改动，避免实例停留在半旧半新的损坏状态。
 */
constexpr auto kTxDirName = ".atlas-pack-update-tx";
constexpr auto kTxJournalFile = "journal.json";

bool rollbackFromJournal(const QString& txDir)
{
    const QString journalPath = FS::PathCombine(txDir, QString::fromLatin1(kTxJournalFile));
    QFile file(journalPath);
    if (!file.open(QIODevice::ReadOnly))
        return false;

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    file.close();
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return false;

    const QJsonObject root = doc.object();
    const QString instanceRoot = QFileInfo(txDir).absolutePath();
    auto isSafeChildPath = [](const QString& rootDir, const QString& targetPath) -> bool {
        const QString cleanRoot = QDir::cleanPath(QFileInfo(rootDir).absoluteFilePath());
        const QString cleanTarget = QDir::cleanPath(QFileInfo(targetPath).absoluteFilePath());
        if (cleanRoot.isEmpty() || cleanTarget.isEmpty())
            return false;
        const QString prefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : (cleanRoot + QLatin1Char('/'));
#ifdef Q_OS_WIN
        return cleanTarget.startsWith(prefix, Qt::CaseInsensitive);
#else
        return cleanTarget.startsWith(prefix, Qt::CaseSensitive);
#endif
    };
    bool allOk = true;

    const QJsonArray created = root.value(QStringLiteral("created")).toArray();
    for (int i = created.size() - 1; i >= 0; --i) {
        const QString path = created.at(i).toString();
        if (path.isEmpty() || !isSafeChildPath(instanceRoot, path)) {
            if (!path.isEmpty()) {
                qWarning() << "LocalPackUpdateTask: 拒绝回滚实例目录外的路径:" << path;
                allOk = false;
            }
            continue;
        }
        if (QFileInfo::exists(path) && !QFile::remove(path)) {
            qWarning() << "LocalPackUpdateTask: 回滚删除新建文件失败:" << path;
            allOk = false;
        }
    }

    const QJsonArray backups = root.value(QStringLiteral("backups")).toArray();
    for (int i = backups.size() - 1; i >= 0; --i) {
        const QJsonObject entry = backups.at(i).toObject();
        const QString orig = entry.value(QStringLiteral("originalPath")).toString();
        const QString bak = entry.value(QStringLiteral("backupPath")).toString();
        if (orig.isEmpty() || bak.isEmpty())
            continue;
        if (!isSafeChildPath(instanceRoot, orig) || !isSafeChildPath(txDir, bak)) {
            qWarning() << "LocalPackUpdateTask: 拒绝回滚越界备份条目:" << orig << bak;
            allOk = false;
            continue;
        }
        if (!QFileInfo::exists(bak))
            continue;
        if (!FS::ensureFolderPathExists(QFileInfo(orig).absolutePath())) {
            qWarning() << "LocalPackUpdateTask: 回滚重建目录失败:" << orig;
            allOk = false;
            continue;
        }
        const QString tmpRestore = orig + QStringLiteral(".rollback.tmp");
        QFile::remove(tmpRestore);
        if (!QFile::copy(bak, tmpRestore)) {
            qWarning() << "LocalPackUpdateTask: 回滚复制备份到临时文件失败:" << orig;
            allOk = false;
            continue;
        }
        if (QFileInfo::exists(orig) && !QFile::remove(orig)) {
            QFile::remove(tmpRestore);
            qWarning() << "LocalPackUpdateTask: 回滚清理目标文件失败:" << orig;
            allOk = false;
            continue;
        }
        if (!QFile::rename(tmpRestore, orig)) {
            QFile::remove(tmpRestore);
            qWarning() << "LocalPackUpdateTask: 回滚恢复备份失败:" << orig;
            allOk = false;
        }
    }

    if (allOk)
        FS::deletePath(txDir);
    return allOk;
}

class UpdateTransaction {
   public:
    bool init(const QString& instanceRoot, QString* error)
    {
        m_txDir = FS::PathCombine(instanceRoot, QString::fromLatin1(kTxDirName));
        if (QFileInfo::exists(m_txDir)) {
            // 若上次更新中途崩溃留下未提交事务，先尝试回滚；回滚失败时必须保留现场，绝不直接删除备份
            if (!rollbackFromJournal(m_txDir)) {
                if (error != nullptr)
                    *error = QStringLiteral("上次更新中断后的回滚未完成，已保留回滚备份目录：%1").arg(m_txDir);
                return false;
            }
            FS::deletePath(m_txDir);
        }
        if (!FS::ensureFolderPathExists(m_txDir)) {
            if (error != nullptr)
                *error = QStringLiteral("无法创建更新回滚备份目录");
            return false;
        }
        return persistJournal(error);
    }

    ~UpdateTransaction()
    {
        if (!m_committed)
            rollback();
    }

    bool replaceFile(const QString& src, const QString& dst, QString* error)
    {
        const QString parentDir = QFileInfo(dst).absolutePath();
        if (!FS::ensureFolderPathExists(parentDir)) {
            if (error != nullptr)
                *error = QStringLiteral("无法创建目标目录：%1").arg(parentDir);
            return false;
        }

        // 先写到目标同级临时文件，确保磁盘空间与读源成功，绝不在复制前删掉旧文件
        const QString tmpPath =
            FS::PathCombine(parentDir, QStringLiteral(".atlas-tmp-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        if (!QFile::copy(src, tmpPath)) {
            QFile::remove(tmpPath);
            if (error != nullptr)
                *error = QStringLiteral("无法写入临时文件：%1").arg(dst);
            return false;
        }

        const bool existed = QFileInfo::exists(dst);
        QString backupPath;
        if (existed) {
            if (!backupExisting(dst, &backupPath, error)) {
                QFile::remove(tmpPath);
                return false;
            }
            // 先把备份记录持久化进 journal，确保即使在 remove/rename 窗口崩溃也能恢复原文件
            m_backups.append({ dst, backupPath });
            if (!persistJournal(error)) {
                m_backups.removeLast();
                QFile::remove(tmpPath);
                return false;
            }
            if (!QFile::remove(dst)) {
                m_backups.removeLast();
                persistJournal(nullptr);
                QFile::remove(tmpPath);
                if (error != nullptr)
                    *error = QStringLiteral("无法替换目标文件（可能正被占用）：%1").arg(dst);
                return false;
            }
        } else {
            m_created.append(dst);
            if (!persistJournal(error)) {
                m_created.removeLast();
                QFile::remove(tmpPath);
                return false;
            }
        }

        if (!QFile::rename(tmpPath, dst)) {
            QFile::remove(tmpPath);
            if (existed && !backupPath.isEmpty()) {
                if (QFile::copy(backupPath, dst)) {
                    if (!m_backups.isEmpty() && m_backups.last().originalPath == dst)
                        m_backups.removeLast();
                    persistJournal(nullptr);
                } else {
                    qWarning() << "LocalPackUpdateTask: rename 失败后恢复备份失败:" << dst;
                }
            }
            if (error != nullptr)
                *error = QStringLiteral("无法提交替换文件：%1").arg(dst);
            return false;
        }

        return true;
    }

    bool removeFile(const QString& path, QString* error)
    {
        if (!QFileInfo(path).isFile() || QFileInfo(path).isSymLink())
            return false;
        QString backupPath;
        if (!backupExisting(path, &backupPath, error))
            return false;
        m_backups.append({ path, backupPath });
        if (!persistJournal(error)) {
            m_backups.removeLast();
            return false;
        }
        if (!QFile::remove(path)) {
            m_backups.removeLast();
            persistJournal(nullptr);
            if (error != nullptr)
                *error = QStringLiteral("无法删除旧受管文件：%1").arg(path);
            return false;
        }
        return true;
    }

    void commit()
    {
        m_committed = true;
        if (!m_txDir.isEmpty())
            FS::deletePath(m_txDir);
    }

    bool rollback()
    {
        bool allOk = true;
        QStringList remainingCreated;
        for (int i = m_created.size() - 1; i >= 0; --i) {
            const QString& path = m_created.at(i);
            if (QFileInfo::exists(path) && !QFile::remove(path)) {
                qWarning() << "LocalPackUpdateTask: 回滚删除新建文件失败:" << path;
                remainingCreated.prepend(path);
                allOk = false;
            }
        }
        m_created = std::move(remainingCreated);

        QList<BackupEntry> remainingBackups;
        for (int i = m_backups.size() - 1; i >= 0; --i) {
            const auto& entry = m_backups.at(i);
            if (!FS::ensureFolderPathExists(QFileInfo(entry.originalPath).absolutePath())) {
                qWarning() << "LocalPackUpdateTask: 回滚重建目录失败:" << entry.originalPath;
                remainingBackups.prepend(entry);
                allOk = false;
                continue;
            }
            const QString tmpRestore = entry.originalPath + QStringLiteral(".rollback.tmp");
            QFile::remove(tmpRestore);
            if (!QFile::copy(entry.backupPath, tmpRestore)) {
                qWarning() << "LocalPackUpdateTask: 回滚复制备份到临时文件失败:" << entry.originalPath;
                remainingBackups.prepend(entry);
                allOk = false;
                continue;
            }
            if (QFileInfo::exists(entry.originalPath) && !QFile::remove(entry.originalPath)) {
                QFile::remove(tmpRestore);
                qWarning() << "LocalPackUpdateTask: 回滚移除目标文件失败:" << entry.originalPath;
                remainingBackups.prepend(entry);
                allOk = false;
                continue;
            }
            if (!QFile::rename(tmpRestore, entry.originalPath)) {
                QFile::remove(tmpRestore);
                qWarning() << "LocalPackUpdateTask: 回滚恢复备份文件失败:" << entry.originalPath;
                remainingBackups.prepend(entry);
                allOk = false;
            }
        }
        m_backups = std::move(remainingBackups);
        if (allOk && !m_txDir.isEmpty())
            FS::deletePath(m_txDir);
        else if (!allOk)
            persistJournal(nullptr);
        return allOk;
    }

   private:
    struct BackupEntry {
        QString originalPath;
        QString backupPath;
    };

    bool persistJournal(QString* error) const
    {
        if (m_txDir.isEmpty())
            return false;
        QJsonObject root;
        root.insert(QStringLiteral("schema"), 1);
        QJsonArray createdArr;
        for (const QString& p : m_created)
            createdArr.append(p);
        root.insert(QStringLiteral("created"), createdArr);
        QJsonArray backupsArr;
        for (const auto& b : m_backups) {
            QJsonObject obj;
            obj.insert(QStringLiteral("originalPath"), b.originalPath);
            obj.insert(QStringLiteral("backupPath"), b.backupPath);
            backupsArr.append(obj);
        }
        root.insert(QStringLiteral("backups"), backupsArr);

        QSaveFile out(FS::PathCombine(m_txDir, QString::fromLatin1(kTxJournalFile)));
        if (!out.open(QIODevice::WriteOnly)) {
            if (error != nullptr)
                *error = QStringLiteral("无法写入更新事务日志");
            return false;
        }
        out.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        if (!out.commit()) {
            if (error != nullptr)
                *error = QStringLiteral("无法提交更新事务日志");
            return false;
        }
        return true;
    }

    bool backupExisting(const QString& path, QString* outBackupPath, QString* error)
    {
        const QString backupPath = FS::PathCombine(m_txDir, QStringLiteral("bak_%1").arg(++m_seq));
        if (!QFile::copy(path, backupPath)) {
            if (error != nullptr)
                *error = QStringLiteral("无法备份原文件以便回滚：%1").arg(path);
            return false;
        }
        if (outBackupPath != nullptr)
            *outBackupPath = backupPath;
        return true;
    }

    QString m_txDir;
    QStringList m_created;
    QList<BackupEntry> m_backups;
    int m_seq = 0;
    bool m_committed = false;
};

}  // namespace

QString manifestFileName()
{
    return QString::fromLatin1(kManifestFile);
}

bool recoverPendingTransaction(const QString& instanceRoot)
{
    if (instanceRoot.isEmpty())
        return false;
    const QString txDir = FS::PathCombine(instanceRoot, QString::fromLatin1(kTxDirName));
    if (!QFileInfo::exists(txDir))
        return false;
    return rollbackFromJournal(txDir);
}

bool isProtectedUserPath(const QString& relPath)
{
    const QString norm = normalizeRelPath(relPath);
    if (norm.isEmpty())
        return true;

    static const QStringList kProtectedPrefixes = {
        QStringLiteral("saves/"),
        QStringLiteral("screenshots/"),
        QStringLiteral("logs/"),
        QStringLiteral("crash-reports/"),
    };
    for (const QString& prefix : kProtectedPrefixes) {
        if (norm.startsWith(prefix, Qt::CaseInsensitive))
            return true;
    }

    static const QStringList kProtectedFiles = {
        QStringLiteral("options.txt"),
        QStringLiteral("optionsof.txt"),
        QStringLiteral("optionsshaders.txt"),
        QStringLiteral("servers.dat"),
        QStringLiteral("servers.dat_old"),
        QStringLiteral("local-pack.json"),
        QStringLiteral("archived.json"),
        QStringLiteral("map.json"),
        QStringLiteral("notes.json"),
        QStringLiteral("instance.cfg"),
    };
    for (const QString& name : kProtectedFiles) {
        if (norm.compare(name, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

Manifest readManifest(const QString& instanceRoot)
{
    Manifest manifest;
    if (instanceRoot.isEmpty())
        return manifest;

    QFile file(FS::PathCombine(instanceRoot, manifestFileName()));
    if (!file.open(QIODevice::ReadOnly))
        return manifest;

    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return manifest;

    const auto root = doc.object();
    manifest.valid = true;
    manifest.schema = root.value(QStringLiteral("schema")).toInt(1);
    manifest.packId = root.value(QStringLiteral("packId")).toString();
    manifest.sourceArchive = root.value(QStringLiteral("sourceArchive")).toString();
    manifest.versionLabel = root.value(QStringLiteral("versionLabel")).toString();
    manifest.updatedAt = QDateTime::fromString(root.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);

    for (const auto& value : root.value(QStringLiteral("managedFiles")).toArray()) {
        const QString rel = normalizeRelPath(value.toString());
        if (isSafeRelativePath(rel) && !isProtectedUserPath(rel))
            manifest.managedFiles.append(rel);
    }
    return manifest;
}

bool writeManifest(const QString& instanceRoot, const Manifest& manifest, QString* error)
{
    if (instanceRoot.isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("实例目录为空");
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("schema"), manifest.schema);
    root.insert(QStringLiteral("packId"), manifest.packId);
    root.insert(QStringLiteral("sourceArchive"), manifest.sourceArchive);
    root.insert(QStringLiteral("versionLabel"), manifest.versionLabel);
    root.insert(QStringLiteral("updatedAt"), manifest.updatedAt.toString(Qt::ISODate));

    QJsonArray files;
    for (const QString& rel : manifest.managedFiles)
        files.append(rel);
    root.insert(QStringLiteral("managedFiles"), files);

    QSaveFile output(FS::PathCombine(instanceRoot, manifestFileName()));
    if (!output.open(QIODevice::WriteOnly)) {
        if (error != nullptr)
            *error = QStringLiteral("无法写入本地整合包清单：%1").arg(output.errorString());
        return false;
    }
    output.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!output.commit()) {
        if (error != nullptr)
            *error = QStringLiteral("保存本地整合包清单失败：%1").arg(output.errorString());
        return false;
    }
    return true;
}

Result<Stats> applyExtractedPackDir(const QString& instanceRoot,
                                    const QString& gameRoot,
                                    const QString& extractedRoot,
                                    const QString& sourceArchiveName,
                                    const Options& options,
                                    const std::atomic_bool* aborted)
{
    if (instanceRoot.isEmpty() || gameRoot.isEmpty())
        return std::unexpected{ QStringLiteral("找不到目标实例或游戏目录") };

    const PackLayout layout = detectPackLayout(extractedRoot);
    if (layout.sourceGameDir.isEmpty() && layout.mmcPackJson.isEmpty())
        return std::unexpected{ QStringLiteral("压缩包里没有识别到整合包内容（缺少 .minecraft / minecraft / overrides / mods 目录或 mmc-pack.json）") };

    if (!FS::ensureFolderPathExists(gameRoot))
        return std::unexpected{ QStringLiteral("无法创建目标游戏目录：%1").arg(gameRoot) };

    const QString targetGameCanonical = QFileInfo(gameRoot).canonicalFilePath();
    const QString targetGameAbs = QDir::cleanPath(QDir(gameRoot).absolutePath());
    const QString targetGamePrefix = targetGameAbs.endsWith(QLatin1Char('/')) ? targetGameAbs : (targetGameAbs + QLatin1Char('/'));

    UpdateTransaction tx;
    QString txError;
    if (!tx.init(instanceRoot, &txError))
        return std::unexpected{ txError };

    const Manifest prevManifest = readManifest(instanceRoot);

    Stats stats;
    QStringList newManagedFiles;
    QSet<QString> newManagedKeys;

    if (!layout.sourceGameDir.isEmpty()) {
        const QDir srcDir(layout.sourceGameDir);
        QDirIterator it(layout.sourceGameDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            if (aborted != nullptr && aborted->load())
                return std::unexpected{ QStringLiteral("更新已取消") };

            const QString srcPath = it.next();
            const QString rel = normalizeRelPath(srcDir.relativeFilePath(srcPath));
            if (!isSafeRelativePath(rel) || isProtectedUserPath(rel))
                continue;

            const QString dstPath = QDir(gameRoot).filePath(rel);
#ifdef Q_OS_WIN
            constexpr Qt::CaseSensitivity kLocalFsCase = Qt::CaseInsensitive;
            const QString managedKey = rel.toLower();
#else
            constexpr Qt::CaseSensitivity kLocalFsCase = Qt::CaseSensitive;
            const QString managedKey = rel;
#endif
            const QString dstClean = QDir::cleanPath(QFileInfo(dstPath).absoluteFilePath());
            if (!dstClean.startsWith(targetGamePrefix, kLocalFsCase) || !isWithinCanonicalRoot(dstPath, targetGameCanonical))
                continue;

            if (!newManagedKeys.contains(managedKey)) {
                newManagedKeys.insert(managedKey);
                newManagedFiles.append(rel);
            }

            if (isConfigPath(rel) && QFileInfo::exists(dstPath) && !options.overwriteConfigs) {
                ++stats.skippedConfigs;
                continue;
            }

            QString copyError;
            if (!tx.replaceFile(srcPath, dstPath, &copyError))
                return std::unexpected{ copyError };
            ++stats.copiedFiles;
        }
    }

    if (options.cleanRemovedManagedFiles && prevManifest.isValid()) {
        for (const QString& oldRel : prevManifest.managedFiles) {
            if (aborted != nullptr && aborted->load())
                return std::unexpected{ QStringLiteral("更新已取消") };

            if (!isSafeRelativePath(oldRel) || isProtectedUserPath(oldRel) || !isCleanableManagedPath(oldRel))
                continue;
#ifdef Q_OS_WIN
            constexpr Qt::CaseSensitivity kLocalFsCase = Qt::CaseInsensitive;
            const QString oldManagedKey = oldRel.toLower();
#else
            constexpr Qt::CaseSensitivity kLocalFsCase = Qt::CaseSensitive;
            const QString oldManagedKey = oldRel;
#endif
            if (newManagedKeys.contains(oldManagedKey))
                continue;

            const QString oldPath = QDir(gameRoot).filePath(oldRel);
            const QString oldClean = QDir::cleanPath(QFileInfo(oldPath).absoluteFilePath());
            if (!oldClean.startsWith(targetGamePrefix, kLocalFsCase) || !isWithinCanonicalRoot(oldPath, targetGameCanonical))
                continue;
            if (tx.removeFile(oldPath, nullptr))
                ++stats.removedStaleFiles;
        }
    }

    if (options.updateComponents && !layout.mmcPackJson.isEmpty()) {
        if (aborted != nullptr && aborted->load())
            return std::unexpected{ QStringLiteral("更新已取消") };

        const QString targetPackJson = FS::PathCombine(instanceRoot, QStringLiteral("mmc-pack.json"));
        if (QFileInfo(targetPackJson).isFile()) {
            const QString backupPackJson = FS::PathCombine(instanceRoot, QStringLiteral("mmc-pack.json.bak"));
            QString bakError;
            if (!tx.replaceFile(targetPackJson, backupPackJson, &bakError))
                return std::unexpected{ bakError };
        }
        QString copyError;
        if (!tx.replaceFile(layout.mmcPackJson, targetPackJson, &copyError))
            return std::unexpected{ copyError };
        stats.updatedComponents = true;
    }

    if (aborted != nullptr && aborted->load())
        return std::unexpected{ QStringLiteral("更新已取消") };

    Manifest nextManifest;
    nextManifest.valid = true;
    nextManifest.schema = 1;
    nextManifest.packId = prevManifest.packId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : prevManifest.packId;
    nextManifest.sourceArchive = sourceArchiveName;
    nextManifest.versionLabel = QFileInfo(sourceArchiveName).completeBaseName();
    nextManifest.updatedAt = QDateTime::currentDateTimeUtc();
    nextManifest.managedFiles = newManagedFiles;

    QString writeError;
    if (!writeManifest(instanceRoot, nextManifest, &writeError))
        return std::unexpected{ writeError };

    tx.commit();
    return stats;
}

LocalPackUpdateTask::LocalPackUpdateTask(QString instanceRoot, QString archivePath, Options options, QObject* parent)
    : Task(),
      m_instanceRoot(std::move(instanceRoot)),
      m_archivePath(std::move(archivePath)),
      m_options(options),
      m_aborted(std::make_shared<std::atomic_bool>(false))
{
    if (parent != nullptr)
        setParent(parent);
}

LocalPackUpdateTask::~LocalPackUpdateTask()
{
    if (m_aborted)
        m_aborted->store(true);
    if (m_watcher != nullptr) {
        m_watcher->disconnect(this);
        if (m_watcher->isRunning())
            m_watcher->waitForFinished();
    }
}

void LocalPackUpdateTask::executeTask()
{
    setAbortable(true);
    setAbortButtonText(tr("取消"));
    setStatus(tr("正在解压并更新本地整合包…"));

    const QString game = archive::gameRoot(m_instanceRoot);
    if (game.isEmpty()) {
        emitFailed(tr("找不到实例的游戏目录，无法更新整合包。"));
        return;
    }
    if (!QFileInfo(m_archivePath).isFile()) {
        emitFailed(tr("找不到所选的整合包压缩包。"));
        return;
    }

    const QString instanceRoot = m_instanceRoot;
    const QString archivePath = m_archivePath;
    const Options options = m_options;
    const auto aborted = m_aborted;

    m_watcher = new QFutureWatcher<Result<Stats>>(this);
    connect(m_watcher, &QFutureWatcher<Result<Stats>>::finished, this, [this] {
        const auto result = m_watcher->result();
        m_watcher->deleteLater();
        m_watcher = nullptr;

        if (m_aborted && m_aborted->load()) {
            emitAborted();
            return;
        }
        if (!result) {
            emitFailed(result.error());
            return;
        }
        m_stats = result.value();
        emitSucceeded();
    });

    m_watcher->setFuture(QtConcurrent::run([instanceRoot, game, archivePath, options, aborted]() -> Result<Stats> {
        QTemporaryDir staging;
        if (!staging.isValid())
            return std::unexpected{ QStringLiteral("无法创建临时解压目录") };

        const auto extracted = MMCZip::extractDir(archivePath, staging.path());
        if (!extracted)
            return std::unexpected{ QStringLiteral("解压整合包失败：%1").arg(extracted.error()) };

        if (aborted->load())
            return std::unexpected{ QStringLiteral("更新已取消") };

        return applyExtractedPackDir(instanceRoot, game, staging.path(), QFileInfo(archivePath).fileName(), options, aborted.get());
    }));
}

bool LocalPackUpdateTask::abort()
{
    if (m_aborted)
        m_aborted->store(true);
    return true;
}

}  // namespace maps::localpack
