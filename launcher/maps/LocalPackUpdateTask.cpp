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
    if (relPath.isEmpty() || relPath.startsWith(QLatin1Char('/')) || relPath.startsWith(QLatin1Char('\\')))
        return false;
    const QStringList parts = relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        if (part == QLatin1String(".."))
            return false;
    }
    return !parts.isEmpty();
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

    // 常见压缩包会多套一层顶级目录（例如 MyPack-v2/minecraft/...），自动下钻一层
    const QDir topDir(candidateRoot);
    const QFileInfoList topEntries = topDir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    if (topEntries.size() == 1 && topEntries.first().isDir()) {
        const QString onlySub = topEntries.first().absoluteFilePath();
        if (QFileInfo::exists(FS::PathCombine(onlySub, QStringLiteral("mmc-pack.json"))) ||
            QFileInfo(FS::PathCombine(onlySub, QStringLiteral(".minecraft"))).isDir() ||
            QFileInfo(FS::PathCombine(onlySub, QStringLiteral("minecraft"))).isDir() ||
            QFileInfo(FS::PathCombine(onlySub, QStringLiteral("overrides"))).isDir() ||
            hasPackContentDirs(onlySub)) {
            candidateRoot = onlySub;
        }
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

bool copyFileOverwrite(const QString& src, const QString& dst, QString* error)
{
    if (!FS::ensureFolderPathExists(QFileInfo(dst).absolutePath())) {
        if (error != nullptr)
            *error = QStringLiteral("无法创建目标目录：%1").arg(QFileInfo(dst).absolutePath());
        return false;
    }
    if (QFileInfo::exists(dst) && !QFile::remove(dst)) {
        if (error != nullptr)
            *error = QStringLiteral("无法替换目标文件：%1").arg(dst);
        return false;
    }
    if (!QFile::copy(src, dst)) {
        if (error != nullptr)
            *error = QStringLiteral("无法复制文件到：%1").arg(dst);
        return false;
    }
    return true;
}

}  // namespace

QString manifestFileName()
{
    return QString::fromLatin1(kManifestFile);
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

    const Manifest prevManifest = readManifest(instanceRoot);
    const QString targetGameAbs = QDir(gameRoot).absolutePath();
    const QString targetGamePrefix = targetGameAbs + QLatin1Char('/');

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
            const QString dstClean = QDir::cleanPath(QFileInfo(dstPath).absoluteFilePath());
            if (!dstClean.startsWith(targetGamePrefix, Qt::CaseInsensitive))
                continue;

            const QString lowerKey = rel.toLower();
            if (!newManagedKeys.contains(lowerKey)) {
                newManagedKeys.insert(lowerKey);
                newManagedFiles.append(rel);
            }

            if (isConfigPath(rel) && QFileInfo::exists(dstPath) && !options.overwriteConfigs) {
                ++stats.skippedConfigs;
                continue;
            }

            QString copyError;
            if (!copyFileOverwrite(srcPath, dstPath, &copyError))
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
            if (newManagedKeys.contains(oldRel.toLower()))
                continue;

            const QString oldPath = QDir(gameRoot).filePath(oldRel);
            const QString oldClean = QDir::cleanPath(QFileInfo(oldPath).absoluteFilePath());
            if (!oldClean.startsWith(targetGamePrefix, Qt::CaseInsensitive))
                continue;
            if (QFileInfo(oldPath).isFile() && QFile::remove(oldPath))
                ++stats.removedStaleFiles;
        }
    }

    if (options.updateComponents && !layout.mmcPackJson.isEmpty()) {
        const QString targetPackJson = FS::PathCombine(instanceRoot, QStringLiteral("mmc-pack.json"));
        if (QFileInfo(targetPackJson).isFile()) {
            const QString backupPackJson = FS::PathCombine(instanceRoot, QStringLiteral("mmc-pack.json.bak"));
            QFile::remove(backupPackJson);
            QFile::copy(targetPackJson, backupPackJson);
        }
        QString copyError;
        if (!copyFileOverwrite(layout.mmcPackJson, targetPackJson, &copyError))
            return std::unexpected{ copyError };
        stats.updatedComponents = true;
    }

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
