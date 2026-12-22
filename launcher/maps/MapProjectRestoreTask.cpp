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
#include "MapProjectRestoreTask.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include "Application.h"
#include "FileSystem.h"
#include "modplatform/flame/FileResolvingTask.h"
#include "modplatform/flame/PackManifest.h"
#include "net/ChecksumValidator.h"
#include "net/NetJob.h"
#include "net/Request.h"

namespace maps::archive {

bool isExistingFileValid(const QString& filePath, qint64 expectedSize, const QString& expectedSha1)
{
    const QFileInfo existing(filePath);
    if (!existing.isFile())
        return false;
    if (expectedSize > 0 && existing.size() != expectedSize)
        return false;

    const QString trimmedSha1 = expectedSha1.trimmed();
    if (!trimmedSha1.isEmpty()) {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        QCryptographicHash hash(QCryptographicHash::Sha1);
        if (!hash.addData(&file))
            return false;
        return QString::fromLatin1(hash.result().toHex()).compare(trimmedSha1, Qt::CaseInsensitive) == 0;
    }

    return expectedSize > 0 && existing.size() == expectedSize;
}

PackRestoreTask::PackRestoreTask(QString instanceRoot, Info info, QObject* parent)
    : Task(), m_instanceRoot(std::move(instanceRoot)), m_info(std::move(info))
{
    if (parent != nullptr)
        setParent(parent);
}

PackRestoreTask::~PackRestoreTask()
{
    if (m_flameResolver)
        m_flameResolver->abort();
    // 任务被取消/对话框关掉时，别让 NetJob 在析构后继续往文件里写
    if (m_job != nullptr)
        m_job->abort();
}

void PackRestoreTask::executeTask()
{
    setAbortable(true);
    setAbortButtonText(tr("取消"));
    setStatus(tr("正在检查整合包文件…"));
    m_blockedEntries.clear();

    if (m_info.officialFiles.isEmpty()) {
        // limited 归档只清了日志；内容还在，等于已经装好
        emitSucceeded();
        return;
    }

    const QString game = gameRoot(m_instanceRoot);
    if (game.isEmpty()) {
        emitFailed(tr("找不到实例的游戏目录，无法重新安装。"));
        return;
    }

    // 清单里的 path 已经在 readInfo() 里过滤过一遍，这里再兜一道：
    // 拼出来的绝对路径必须仍在游戏目录里，否则宁可不装这个文件。
    const QString cleanGame = QDir::cleanPath(QDir(game).absolutePath());
    const QString gamePrefix = cleanGame.endsWith(QLatin1Char('/')) ? cleanGame : (cleanGame + QLatin1Char('/'));
    const QString canonicalGame = QFileInfo(game).canonicalFilePath();
    const QString canonicalGamePrefix =
        canonicalGame.isEmpty() ? QString()
                                : (canonicalGame.endsWith(QLatin1Char('/')) ? canonicalGame : (canonicalGame + QLatin1Char('/')));

#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
    auto isWithinGameRoot = [&](const QString& candidate) -> bool {
        const QString cleanTarget = QDir::cleanPath(QFileInfo(candidate).absoluteFilePath());
        if (!cleanTarget.startsWith(gamePrefix, kFsCase))
            return false;
        if (canonicalGamePrefix.isEmpty())
            return true;
        // 检查目标及已存在祖先路径，防止符号链接/目录联接逃逸
        QString probe = cleanTarget;
        while (!probe.isEmpty() && probe.compare(cleanGame, kFsCase) != 0) {
            const QFileInfo fi(probe);
            if (fi.isSymLink())
                return false;
            if (fi.exists()) {
                const QString canon = fi.canonicalFilePath();
                if (canon.isEmpty() ||
                    (canon.compare(canonicalGame, kFsCase) != 0 &&
                     !canon.startsWith(canonicalGamePrefix, kFsCase))) {
                    return false;
                }
                break;
            }
            const QString parent = fi.path();
            if (parent == probe)
                break;
            probe = parent;
        }
        return true;
    };

    QList<OfficialFile> directFiles;
    QList<OfficialFile> flameFiles;
    for (const auto& file : m_info.officialFiles) {
        if (file.path.isEmpty())
            continue;

        const QString target = QDir(game).filePath(file.path);
        if (!isWithinGameRoot(target)) {
            qWarning() << "PackRestoreTask: 跳过越界或符号链接路径" << file.path;
            continue;
        }
        if (isExistingFileValid(target, file.size, file.sha1))
            continue;

        if (!file.url.isEmpty()) {
            directFiles.append(file);
        } else if (file.provider == QLatin1String("curseforge") && file.projectId > 0 && file.fileId > 0) {
            flameFiles.append(file);
        } else {
            emitFailed(tr("归档清单里缺少下载地址：%1").arg(file.path));
            return;
        }
    }

    if (directFiles.isEmpty() && flameFiles.isEmpty()) {
        emitSucceeded();
        return;
    }

    if (flameFiles.isEmpty()) {
        startDownloads(game, directFiles);
        return;
    }

    Flame::Manifest manifest;
    for (const auto& file : flameFiles) {
        Flame::File entry;
        entry.projectId = file.projectId;
        entry.fileId = file.fileId;
        entry.required = true;
        manifest.files.insert(file.fileId, entry);
    }

    m_flameResolver = makeShared<Flame::FileResolvingTask>(manifest);
    connect(m_flameResolver.get(), &Task::succeeded, this, [this, game, directFiles, flameFiles] {
        const auto resolved = m_flameResolver->getResults().files;
        m_flameResolver.reset();

        QList<OfficialFile> allFiles = directFiles;
        m_blockedEntries.clear();
        for (OfficialFile file : flameFiles) {
            const auto it = resolved.constFind(file.fileId);
            if (it == resolved.constEnd() || it->version.downloadUrl.isEmpty()) {
                if (file.projectId > 0 && file.fileId > 0) {
                    m_blockedEntries.append(QStringLiteral("%1 (https://www.curseforge.com/projects/%2/files/%3)")
                                                .arg(file.path)
                                                .arg(file.projectId)
                                                .arg(file.fileId));
                } else {
                    m_blockedEntries.append(file.path);
                }
                continue;
            }
            file.url = it->version.downloadUrl;
            if (file.sha1.isEmpty() && it->version.hashType.compare(QLatin1String("sha1"), Qt::CaseInsensitive) == 0)
                file.sha1 = it->version.hash;
            allFiles.append(file);
        }

        if (allFiles.isEmpty() && !m_blockedEntries.isEmpty()) {
            emitFailed(tr("以下 CurseForge 模组禁止第三方启动器直接下载，无法自动重装：\n%1")
                           .arg(m_blockedEntries.join(QLatin1Char('\n'))));
            return;
        }

        // 先恢复全部可自动下载的模组，再在收尾时汇报需手动下载的禁下条目
        startDownloads(game, allFiles);
    });
    connect(m_flameResolver.get(), &Task::failed, this, [this](const QString& reason) {
        m_flameResolver.reset();
        emitFailed(reason.isEmpty() ? tr("解析 CurseForge 模组下载地址失败，请检查网络后重试。") : reason);
    });
    connect(m_flameResolver.get(), &Task::aborted, this, [this] {
        m_flameResolver.reset();
        if (isRunning())
            emitAborted();
    });
    connect(m_flameResolver.get(), &Task::progress, this, &Task::setProgress);
    connect(m_flameResolver.get(), &Task::status, this, &Task::setStatus);

    setStatus(tr("正在解析 %1 个 CurseForge 模组下载地址…").arg(flameFiles.size()));
    m_flameResolver->start();
}

void PackRestoreTask::startDownloads(const QString& game, const QList<OfficialFile>& files)
{
    if (files.isEmpty()) {
        if (!m_blockedEntries.isEmpty()) {
            emitFailed(tr("以下 CurseForge 模组禁止第三方启动器直接下载，无法自动重装：\n%1")
                           .arg(m_blockedEntries.join(QLatin1Char('\n'))));
            return;
        }
        emitSucceeded();
        return;
    }

    auto* job = new NetJob(QStringLiteral("ProjectRestore"), APPLICATION->network(), 6);
    job->setParent(this);
    job->setAskRetry(false);
    job->setMaxTries(2);

    const QString cleanGame = QDir::cleanPath(QFileInfo(game).absoluteFilePath());
    const QString gamePrefix = cleanGame.endsWith(QLatin1Char('/')) ? cleanGame : (cleanGame + QLatin1Char('/'));
    const QString canonicalGame = QFileInfo(game).canonicalFilePath();
    const QString canonicalGamePrefix =
        canonicalGame.isEmpty() ? QString()
                                : (canonicalGame.endsWith(QLatin1Char('/')) ? canonicalGame : (canonicalGame + QLatin1Char('/')));
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
    auto isWithinGameRoot = [&](const QString& candidate) -> bool {
        const QString cleanTarget = QDir::cleanPath(QFileInfo(candidate).absoluteFilePath());
        if (!cleanTarget.startsWith(gamePrefix, kFsCase))
            return false;
        if (canonicalGamePrefix.isEmpty())
            return true;
        QString probe = cleanTarget;
        while (!probe.isEmpty() && probe.compare(cleanGame, kFsCase) != 0) {
            const QFileInfo fi(probe);
            if (fi.isSymLink())
                return false;
            if (fi.exists()) {
                const QString canon = fi.canonicalFilePath();
                if (canon.isEmpty() ||
                    (canon.compare(canonicalGame, kFsCase) != 0 && !canon.startsWith(canonicalGamePrefix, kFsCase)))
                    return false;
                break;
            }
            const QString parent = fi.path();
            if (parent == probe)
                break;
            probe = parent;
        }
        return true;
    };

    int queued = 0;
    for (const auto& file : files) {
        const QUrl downloadUrl(file.url);
        const QString scheme = downloadUrl.scheme().toLower();
        if (!downloadUrl.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
            emitFailed(tr("无法准备下载：%1").arg(file.path));
            return;
        }
        const QString target = QDir(game).filePath(file.path);
        if (!isWithinGameRoot(target)) {
            emitFailed(tr("无法准备下载：%1").arg(file.path));
            return;
        }
        if (!FS::ensureFolderPathExists(QFileInfo(target).absolutePath())) {
            emitFailed(tr("无法创建目录：%1").arg(QFileInfo(target).absolutePath()));
            return;
        }

        auto request = Net::Request::makeFile(downloadUrl, target);
        if (!file.sha1.isEmpty())
            request->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha1, file.sha1));
        if (!job->addNetAction(request)) {
            emitFailed(tr("无法准备下载：%1").arg(file.path));
            return;
        }
        ++queued;
    }

    if (queued == 0) {
        emitSucceeded();
        return;
    }

    m_job = job;
    connect(job, &Task::succeeded, this, [this] {
        m_job = nullptr;
        // 即使存在禁止第三方下载的 CurseForge 模组，其余可自动恢复的内容已就位；
        // 由调用方先解除归档状态并向用户提示需手动补齐的模组列表，避免实例永久卡死在已归档分组。
        emitSucceeded();
    });
    connect(job, &Task::failed, this, [this](const QString& reason) {
        m_job = nullptr;
        emitFailed(reason.isEmpty() ? tr("整合包文件下载失败，请检查网络后重试。") : reason);
    });
    connect(job, &Task::aborted, this, [this] {
        m_job = nullptr;
        if (isRunning())
            emitAborted();
    });
    connect(job, &Task::progress, this, &Task::setProgress);
    connect(job, &Task::status, this, &Task::setStatus);

    setStatus(tr("正在下载 %1 个文件…").arg(queued));
    job->start();
}

bool PackRestoreTask::abort()
{
    bool aborted = false;
    if (m_flameResolver)
        aborted = m_flameResolver->abort() || aborted;
    if (m_job != nullptr)
        aborted = m_job->abort() || aborted;
    if (isRunning() && (aborted || (!m_flameResolver && m_job == nullptr))) {
        emitAborted();
        return true;
    }
    return aborted;
}

}  // namespace maps::archive
