// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 Rachel Powers <508861+Ryex@users.noreply.github.com>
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
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "NetJob.h"
#include <QNetworkReply>
#include <algorithm>
#include "net/DownloadMonitor.h"
#include "net/Request.h"
#include "tasks/ConcurrentTask.h"

#ifdef LAUNCHER_APPLICATION
#include "Application.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/NetworkJobFailedDialog.h"
#endif

NetJob::NetJob(const QString& jobName, QNetworkAccessManager* network, int maxConcurrent) : ConcurrentTask(jobName), m_network(network)
{
#ifdef LAUNCHER_APPLICATION
    if (APPLICATION_DYN) {
        if (maxConcurrent < 0) {
            maxConcurrent = APPLICATION->settings()->get("NumberOfConcurrentDownloads").toInt();
        }
        m_maxTries = APPLICATION->settings()->get("NetworkRetryLimit").toInt();
    }
#endif
    if (maxConcurrent > 0) {
        setMaxConcurrent(maxConcurrent);
    }
    Net::DownloadMonitor::instance()->registerJob(this);
}

NetJob::~NetJob()
{
    Net::DownloadMonitor::instance()->unregisterJob(this);
}

auto NetJob::addNetAction(const Net::Request::Ptr& action) -> bool
{
    action->setNetwork(m_network);

    addTask(action);

    return true;
}

void NetJob::executeTask()
{
    // 大文件优先入队（LPT 调度）：避免 30–60 MiB 的大模组排在队列尾部拖长整批耗时。
    // 仅在存在已知 expectedSize > 0 的任务时才稳定排序，未知大小的任务保持原相对顺序。
    const bool hasKnownSize = std::ranges::any_of(m_queue, [](const Task::Ptr& task) {
        const auto* req = dynamic_cast<const Net::Request*>(task.get());
        return req != nullptr && req->expectedSize() > 0;
    });
    if (hasKnownSize) {
        std::stable_sort(m_queue.begin(), m_queue.end(), [](const Task::Ptr& a, const Task::Ptr& b) {
            const auto* reqA = dynamic_cast<const Net::Request*>(a.get());
            const auto* reqB = dynamic_cast<const Net::Request*>(b.get());
            const qint64 sizeA = reqA != nullptr ? reqA->expectedSize() : 0;
            const qint64 sizeB = reqB != nullptr ? reqB->expectedSize() : 0;
            return sizeA > sizeB;
        });
    }
    ConcurrentTask::executeTask();
}

void NetJob::executeNextSubTask()
{
    // We're finished, check for failures and retry if we can (up to 3 times)
    if (isRunning() && m_queue.isEmpty() && m_doing.isEmpty() && !m_failed.isEmpty() && m_try <= m_maxTries) {
        m_try += 1;
        m_failed.removeIf([this](QHash<Task*, Task::Ptr>::iterator task) {
            auto* req = dynamic_cast<Net::Request*>(task->get());
            if (req != nullptr) {
                const int status = req->replyStatusCode();
                // 4xx 客户端错误（除 408/429 外）重试没有意义
                if (status >= 400 && status < 500 && status != 408 && status != 429) {
                    return false;
                }
            }
            m_done.remove(task->get());
            m_queue.enqueue(*task);
            return true;
        });
    }
    ConcurrentTask::executeNextSubTask();
}

auto NetJob::size() const -> int
{
    return m_queue.size() + m_doing.size() + m_done.size();
}

auto NetJob::doneCount() const -> int
{
    return m_done.size();
}

auto NetJob::activeDownloads() const -> QList<ActiveDownload>
{
    QList<ActiveDownload> out;
    out.reserve(m_doing.size());
    for (const auto& task : m_doing) {
        auto* request = dynamic_cast<Net::Request*>(task.get());
        if (request == nullptr)
            continue;
        ActiveDownload item;
        item.key = request->url().toString();
        item.name = request->url().fileName();
        if (item.name.isEmpty())
            item.name = item.key;
        item.done = request->getProgress();
        item.total = request->getTotalProgress();
        item.parallel = request->isParallel();
        item.chunks = request->chunkCount();
        item.retries = request->networkRetryCount();
        item.retryBudget = Net::Request::maxNetworkRetries();
        item.waitingRetry = request->isWaitingRetry();
        item.stalled = request->lastFailureWasStall();
        out.append(item);
    }
    return out;
}

auto NetJob::canAbort() const -> bool
{
    bool canFullyAbort = true;

    // can abort the downloads on the queue?
    for (const auto& part : m_queue) {
        canFullyAbort &= part->canAbort();
    }

    // can abort the active downloads?
    for (const auto& part : m_doing) {
        canFullyAbort &= part->canAbort();
    }

    return canFullyAbort;
}

auto NetJob::abort() -> bool
{
    // fail all downloads on the queue
    for (const auto& task : m_queue) {
        m_failed.insert(task.get(), task);
    }
    m_queue.clear();

    if (m_doing.isEmpty()) {
        // no downloads to abort, NetJob is not running
        return true;
    }

    bool fullyAborted = true;

    // abort active downloads
    auto toKill = m_doing.values();
    for (const auto& part : toKill) {
        fullyAborted &= part->abort();
    }

    if (fullyAborted) {
        emitAborted();
    } else {
        emitFailed(tr("Failed to abort all tasks in the NetJob!"));
    }

    return fullyAborted;
}

auto NetJob::getFailedActions() -> QList<Net::Request*>
{
    QList<Net::Request*> failed;
    for (const auto& index : m_failed) {
        if (auto* req = dynamic_cast<Net::Request*>(index.get()))
            failed.push_back(req);
    }
    return failed;
}

auto NetJob::getFailedFiles() -> QList<QString>
{
    QList<QString> failed;
    for (const auto& index : m_failed) {
        if (auto* req = dynamic_cast<Net::Request*>(index.get()))
            failed.append(req->url().toString());
    }
    return failed;
}

void NetJob::updateState()
{
    emit progress(m_done.count(), totalSize());
    setStatus(tr("Executing %1 task(s) (%2 out of %3 are done)")
                  .arg(QString::number(m_doing.count()), QString::number(m_done.count()), QString::number(totalSize())));
}

bool NetJob::isOnline()
{
    return std::ranges::any_of(getFailedActions(), [](const auto& job) {
        auto err = job->error();
        // check some errors that are usually associated with the lack of internet
        return err != QNetworkReply::HostNotFoundError && err != QNetworkReply::NetworkSessionFailedError;
    });
}

void NetJob::emitFailed(QString reason)
{
#ifdef LAUNCHER_APPLICATION

    if (APPLICATION_DYN && m_askRetry && isOnline()) {
        auto failed = getFailedActions();
        QWidget* activeWindow = QApplication::activeWindow();
        auto* dialog = new NetworkJobFailedDialog(objectName(), m_try, m_done.size(), failed.size(), activeWindow);
        dialog->setAttribute(Qt::WA_DeleteOnClose);

        for (const auto& request : failed) {
            dialog->addFailedRequest(request->url(), request->errorString());
        }

        dialog->open();

        connect(dialog, &QDialog::finished, this, [this, reason = std::move(reason)](int result) {
            if (result == QDialog::Accepted) {
                m_maxTries++;
                executeNextSubTask();
            } else {
                ConcurrentTask::emitFailed(reason);
            }
        });

        return;
    }
#endif

    ConcurrentTask::emitFailed(reason);
}

void NetJob::setAskRetry(bool askRetry)
{
    m_askRetry = askRetry;
}

void NetJob::setMaxTries(int maxTries)
{
    m_maxTries = maxTries;
}
