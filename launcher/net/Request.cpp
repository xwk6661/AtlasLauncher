// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *  Copyright (C) 2023 Rachel Powers <508861+Ryex@users.noreply.github.com>
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include "Request.h"

#include <QDateTime>
#include <QTimeZone>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QHttpMultiPart>
#include <QIODevice>
#include <QLocale>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QNetworkReply>
#include <QUrl>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <variant>

#ifdef LAUNCHER_APPLICATION
#include "Application.h"
#include "net/ApiHeaderProxy.h"
#include "net/ChecksumValidator.h"
#include "net/DownloadSource.h"
#include "net/MetaCacheSink.h"
#include "settings/SettingsObject.h"
#else
#include "BuildConfig.h"
#endif
#include "net/ByteArraySink.h"
#include "net/FileSink.h"
#include "net/Logging.h"
#include "tasks/Task.h"

#include "MMCTime.h"
#include "StringUtils.h"

namespace Net {

namespace {
auto logCatForMethod(HttpMethod method) -> Request::LogCatFunc
{
    switch (method.value()) {
        case HttpMethod::Get:
            return taskDownloadLogC;
        case HttpMethod::Post:
            return taskUploadLogC;
        default:
            break;
    }
    return taskNetLogC;
}

/**
 * 空闲看门狗的时间窗（毫秒）。
 *
 * 默认 20 秒；`PRISM_NET_IDLE_TIMEOUT_MS` 可以改小，给单测和现场排查用
 * （和 `PRISM_DOWNLOAD_CHUNKS` 同一套思路：没有 Application 的上下文里读不到设置）。
 */
auto idleTimeoutMs() -> int
{
    const int fromEnv = qEnvironmentVariableIntValue("PRISM_NET_IDLE_TIMEOUT_MS");
    return fromEnv > 0 ? fromEnv : Request::IDLE_TIMEOUT_MS;
}

/**
 * 重试退避的基数（毫秒）。
 *
 * 默认 400；`PRISM_NET_RETRY_BACKOFF_MS` 可以改小。单测把它压到几十毫秒，
 * 把"退避定时器在高负载下被拉长"这条不确定因素从关键路径上挪走（整改 T3）。
 */
auto retryBackoffMs() -> int
{
    const int fromEnv = qEnvironmentVariableIntValue("PRISM_NET_RETRY_BACKOFF_MS");
    return fromEnv > 0 ? fromEnv : Request::RETRY_BACKOFF_MS;
}

}  // namespace

Request::Request() : Request(Spec{}) {}

Request::Request(const QUrl& url, Options options, const QString& name)
    : Request(Spec{ .method = HttpMethod::Get, .url = url, .data = std::monostate{}, .options = options, .name = name })
{}

Request::Request(const QUrl& url, QByteArray postData, Options options)
    : Request(Spec{ .method = HttpMethod::Post, .url = url, .data = std::move(postData), .options = options })
{}

Request::Request(const Spec& spec) : m_options(spec.options), m_url(spec.url), m_httpMethod(spec.method), m_postData(spec.data)
{
    connect(&m_retryTimer, &QTimer::timeout, this, &Request::executeTask);
    connect(&m_networkRetryTimer, &QTimer::timeout, this, &Request::executeTask);

    // 吞吐看门狗：连续两个 10 秒窗口都低于 15 KB/s 就换一条连接重试。
    // （"完全不回包"由下面的空闲看门狗负责；这一层管的是"有数据但在爬"。）
    connect(&m_speedTimer, &QTimer::timeout, this, [this] {
        if (m_reply == nullptr && !m_parallel)
            return;
        if (m_state != State::Running)
            return;

        // 分片模式：按片统计，慢片换连接（从断点续，代价很小）—— 06 §39
        if (m_parallel) {
            checkChunkSpeed();
            return;
        }

        if (m_slowAborts >= MAX_SLOW_ABORTS)
            return;

        const qint64 received = m_bytesThisAttempt;
        const qint64 delta = received - m_lastSpeedBytes;
        m_lastSpeedBytes = received;

        if (delta >= MIN_SPEED_BYTES_PER_WINDOW) {
            m_slowTicks = 0;
            return;
        }

        if (++m_slowTicks < 2)
            return;

        const double kbps = double(delta) / (SPEED_WINDOW_MS / 1000.0) / 1024.0;
        qCWarning(m_logCat) << getUid().toString() << "Download is crawling at" << QString::number(kbps, 'f', 1)
                            << "KB/s, dropping this connection:" << m_url.toString();
        m_slowTicks = 0;
        m_slowAborts++;
        m_stalled = true;
        m_reply->abort();
    });

    // 空闲看门狗：**整条传输**上一个字节都没有就放弃这次尝试。
    // 以前它只盯"响应头之前"，收到 200 就停表 —— 于是"有响应但之后再无数据"的连接
    // 只能指望 Qt 的传输超时，而它在这种情况下不一定触发（实测挂了 3542 秒，见 06 §39）。
    connect(&m_idleTimer, &QTimer::timeout, this, [this] {
        if (m_state != State::Running)
            return;
        if (!m_parallel && m_reply == nullptr)
            return;

        // 窗口按"秒"打印（保持 04 §6 里 `No response in 20 seconds` 这个排查关键字），
        // 被 PRISM_NET_IDLE_TIMEOUT_MS 压到 1 秒以下时退化成毫秒
        const bool inSeconds = m_idleTimeoutMs >= 1000;
        qCWarning(m_logCat) << getUid().toString() << (m_gotAnyResponse ? "Transfer idle for" : "No response in")
                            << (inSeconds ? m_idleTimeoutMs / 1000 : m_idleTimeoutMs)
                            << (inSeconds ? "seconds, aborting this attempt:" : "ms, aborting this attempt:") << m_url.toString();
        m_stalled = true;
        if (m_parallel) {
            // 分片模式：各片 abort 后由 onChunkFinished → retryChunk 从断点续
            for (auto& reply : m_chunkReplies) {
                if (reply && !reply->isFinished())
                    reply->abort();
            }
        } else {
            m_reply->abort();
        }
    });

    if (spec.name.isEmpty()) {
        setObjectName(QString("BYTES:") + m_url.toString());
    } else {
        setObjectName(spec.name);
    }
    m_logCat = logCatForMethod(m_httpMethod);
#ifdef LAUNCHER_APPLICATION
    if (spec.options.testFlag(Option::AddAPIHeaders)) {
        addHeaderProxy(std::make_unique<ApiHeaderProxy>());
    }
#endif
}

Request::~Request()
{
    releaseAllParallelSlots();
}

void Request::addValidator(Validator* v)
{
    m_sink->addValidator(v);
}

void Request::executeTask()
{
    ++m_generation;
    // NetJob 会在 429 失败后将同一个 Request 重新入队：必须重置终态与计数标志，
    // 否则后续非 429 失败会被 downloadFinished() 中的 if (m_rateLimitFailed) 静默吞掉导致任务挂死。
    if (m_rateLimitFailed) {
        m_rateLimitFailed = false;
        m_retryCount = 0;
    }
    // 记下"用户真正想要的地址"，供镜像彻底不可用时回落官方源使用。
    // 只在第一轮记：重定向之后 m_url 已经是节点地址，不能拿它当回落目标。
    if (m_officialUrl.isEmpty())
        m_officialUrl = m_url;

    // 下载源改写：设置里选了镜像时，把官方域换成镜像前缀（映射表见 Net::DownloadSource）。
    // 做在这里而不是构造函数里，是因为重定向也会回到 executeTask —— 镜像自己返回 302 时，
    // 地址已经不在映射表里，rewrite 对它是空操作，不会二次改写。
    if (!m_options.testFlag(Option::NoSourceRewrite) && !m_fellBackToOfficial)
        m_url = Net::DownloadSource::rewrite(m_url);

    // 只在第一次记下本轮起点。302 之后的节点地址不在映射表里，重试要回到起点，
    // 镜像才会重新挑一个节点 —— 否则重试就是在砸同一个坏节点。
    // 放在 rewrite 之外：连通性测试自己算好的镜像地址同样算"镜像请求"。
    if (m_retryBaseUrl.isEmpty())
        m_retryBaseUrl = m_url;

    m_stalled = false;
    m_errorResponse.clear();

    setStatus(tr("Requesting %1").arg(StringUtils::truncateUrlHumanFriendly(m_url, 80)));

    const bool isFileDownload = m_sink && dynamic_cast<FileSink*>(m_sink.get()) != nullptr;

    if ((Net::DownloadSource::isMirror(m_retryBaseUrl) || Net::DownloadSource::isMirror(m_url)) &&
        Net::DownloadSource::shouldBypassProxyForMirror()) {
        // 镜像走直连：系统/自动代理对 BMCLAPI 的 302 节点通常是帮倒忙；但若用户显式设置了手动 HTTP/SOCKS5 代理则尊重用户配置
        m_network = Net::DownloadSource::directNetwork();
#ifdef LAUNCHER_APPLICATION
    } else if (auto* app = APPLICATION_DYN; app && isFileDownload) {
        // 文件下载**总是**走连接池，哪怕 NetJob 已经塞了一个 QNAM 进来。
        // 这里曾经只在 m_network == nullptr 时才挑池子，而 NetJob::addNetAction()
        // 对每个请求都 setNetwork(APPLICATION->network()) —— 于是池子永远用不上，
        // 所有下载仍然挤在一个 QNAM 的 6 条连接里（06 §35）。
        m_network = app->downloadNetwork();
#endif
    } else if (m_network == nullptr || m_network == Net::DownloadSource::directNetwork()) {
        // 从镜像回落到官方非文件 API 请求时，不能滞留在无代理 directNetwork() 上：
        // 优先还原调用方传入的 QNAM，其次使用主网络管理器。
        if (m_callerNetwork != nullptr && m_callerNetwork != Net::DownloadSource::directNetwork()) {
            m_network = m_callerNetwork;
        } else {
#ifdef LAUNCHER_APPLICATION
        // 用 dynamic_cast 而不是 APPLICATION（static_cast）：单测里 qApp 是个普通
        // QCoreApplication，静态转换出来的指针不是 Application，取 settings() 会炸。
        if (auto* app = APPLICATION_DYN) {
            // 文件下载轮转用 QNAM 池：一个 QNAM 每主机只有 6 条连接，
            // 池子才能把"并发文件数"真正变成"并发连接数"（见 Application::downloadNetwork）。
            // JSON/API 请求留在主 QNAM，避免把会话/cookie 打散。
            m_network = isFileDownload ? app->downloadNetwork() : app->network();
        } else {
            qCCritical(m_logCat) << getUid().toString() << "No network manager set for request:" << m_url.toString();
            emitFailed("No network manager set for request");
            return;
        }
#else
        qCCritical(m_logCat) << getUid().toString() << "No network manager set for request:" << m_url.toString();
        emitFailed("No network manager set for request");
        return;
#endif
        }
    }
    if (getState() == Task::State::AbortedByUser) {
        qCWarning(m_logCat) << getUid().toString() << "Attempt to start an aborted Request:" << m_url.toString();
        emitAborted();
        return;
    }

    QNetworkRequest request(m_url);

    // 文件下载走 HTTP/1.1，不用 HTTP/2。
    //
    // 原因不是"h2 慢"（实测大文件 6 并发：h2 1.86 MB/s / h1.1 1.86 MB/s，没差别），
    // 而是**一条 h2 连接上的流会互相饿死**：Qt 6.8 + Azure CDN，6 个并发下载共用一个连接时，
    // 出现过"同一条连接上一条流 75 秒下完、另一条整整 60 秒零字节"（09-日志见 06 §30），
    // 零字节那条被传输超时掐掉，任务就整体失败。
    // h1.1 下每个文件一条独立连接，一个连接被掐不会连累其他文件。
    // 只对"写文件"的请求生效：JSON / API 请求继续用 h2，多路复用对它们是赚的。
    if (isFileDownload)
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);

    auto result = m_sink->init(request);
    if (!result) {
        emitFailed(result.error());
        return;
    }
    switch (*result) {
        case Sink::InitType::Ok:
            qCDebug(m_logCat) << getUid().toString() << "Running" << m_url.toString();
            break;
        case Sink::InitType::CacheHit:
            qCDebug(m_logCat) << getUid().toString() << "Request cache hit" << m_url.toString();
            emitSucceeded();
            return;
    }

    // 同上：没有 Application（单测）时不要崩，退化成不加 UA / 不设超时。
    QString userAgent;
#ifdef LAUNCHER_APPLICATION
    if (auto* app = APPLICATION_DYN)
        userAgent = app->getUserAgent();
#else
    userAgent = BuildConfig.USER_AGENT;
#endif
    if (!userAgent.isEmpty())
        request.setHeader(QNetworkRequest::UserAgentHeader, userAgent.toUtf8());
    for (auto& headerProxy : m_headerProxies) {
        headerProxy->writeHeaders(request);
    }

#ifdef LAUNCHER_APPLICATION
    if (auto* app = APPLICATION_DYN)
        request.setTransferTimeout(app->settings()->get("RequestTimeout").toInt() * 1000);
    else
        request.setTransferTimeout();
#else
    request.setTransferTimeout();
#endif

    // 分片请求要复用同样的 UA / 超时，这里存下来，免得再写一遍上面的 #ifdef
    m_userAgent = userAgent;
#ifdef LAUNCHER_APPLICATION
    m_transferTimeoutMs = APPLICATION_DYN ? APPLICATION_DYN->settings()->get("RequestTimeout").toInt() * 1000 : 0;
#else
    m_transferTimeoutMs = 0;
#endif

    // 断点续传：sink 里可能已经有上一轮留下的半截数据，init() 会给请求加上 Range 头
    // 并把这些字节先喂给校验器。这里记下前缀长度，进度条才不会从 0 重跳。
    m_resumeOffset = m_sink->bytesWritten();
    m_resumeChecked = false;

    m_lastProgressTime = std::chrono::steady_clock::now();
    m_lastProgressBytes = m_resumeOffset;

    // 新一轮尝试：清掉上一轮的分片状态（m_parallelDisabled 保留——降级过就一直单连接）
    releaseAllParallelSlots();
    m_parallel = false;
    m_parallelTried = false;
    m_chunkFailed = false;
    m_totalBytes = 0;
    m_parallelWanted = 0;
    m_peakActiveChunks = 0;
    m_chunks.clear();
    m_chunkReplies.clear();
    m_lastChunkReply = nullptr;

    auto* rep = getReply(request);
    if (rep == nullptr) {  // it failed
        return;
    }
    m_reply.reset(rep);
    connect(rep, &QNetworkReply::uploadProgress, this, &Request::onProgress);
    connect(rep, &QNetworkReply::downloadProgress, this, &Request::onProgress);
    connect(rep, &QNetworkReply::finished, this, &Request::downloadFinished);
    connect(rep, &QNetworkReply::errorOccurred, this, &Request::downloadError);
    connect(rep, &QNetworkReply::sslErrors, this, &Request::sslErrors);
    connect(rep, &QNetworkReply::readyRead, this, &Request::downloadReadyRead);
    // 头一到就知道文件多大，够大就切成分段并发（见 tryStartParallel）
    connect(rep, &QNetworkReply::metaDataChanged, this, &Request::tryStartParallel);
    connect(rep, &QNetworkReply::metaDataChanged, this, &Request::onFirstResponse);

    m_gotAnyResponse = false;
    armIdleTimer();

    m_bytesThisAttempt = 0;
    m_lastSpeedBytes = 0;
    m_slowTicks = 0;
    m_speedTimer.start(SPEED_WINDOW_MS);
}

void Request::armIdleTimer()
{
    // 没有 Application（单测）时拿不到 RequestTimeout，但仍要有一个上界，
    // 否则"响应头之后永远没数据"这种形态在测试里根本复现不出来。
    int timeout = idleTimeoutMs();
    if (m_transferTimeoutMs > 0)
        timeout = qMin(timeout, m_transferTimeoutMs);
    // 这份文件已经被掐过一次（停滞 / 龟速 / 上一轮重试）：这条线路 0 字节是常态，
    // 再干等 20 秒只会让界面看起来"卡住"。窗口压到 10 秒，靠断点续传补回来。
    if (m_networkRetryCount > 0 || m_slowAborts > 0)
        timeout = qMin(timeout, IDLE_TIMEOUT_AFTER_STALL_MS);
    m_idleTimeoutMs = timeout;
    m_idleTimer.setSingleShot(true);
    m_idleTimer.start(timeout);
}

void Request::onProgress(qint64 bytesReceived, qint64 bytesTotal)
{
    m_bytesThisAttempt = bytesReceived;
    if (bytesReceived > 0)
        m_lastStall = false;

    // 续传时 Qt 只报"这一段"的进度，把前缀加回去才是文件整体进度
    if (m_resumeOffset > 0) {
        bytesReceived += m_resumeOffset;
        if (bytesTotal > 0)
            bytesTotal += m_resumeOffset;
    }

    auto now = std::chrono::steady_clock::now();
    auto elapsed = now - m_lastProgressTime;

    // use milliseconds for speed precision
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    auto bytesReceivedSince = bytesReceived - m_lastProgressBytes;
    const double dlSpeedBps = elapsedMs.count() > 0
                                  ? static_cast<double>(bytesReceivedSince) / static_cast<double>(elapsedMs.count()) * 1000.0
                                  : 0.0;

    //: Current amount of bytes downloaded, out of the total amount of bytes in the download
    QString dlProgress = tr("%1 / %2")
                             .arg(StringUtils::humanReadableFileSize(static_cast<double>(bytesReceived)))
                             .arg(StringUtils::humanReadableFileSize(static_cast<double>(bytesTotal)));

    QString dlSpeedStr;
    if (elapsedMs.count() > 0) {
        QString strEta = tr("unknown");
        if (bytesTotal > 0 && dlSpeedBps > 0.0) {
            const double remainingTimeS = static_cast<double>(qMax<qint64>(0, bytesTotal - bytesReceived)) / dlSpeedBps;
            strEta = Time::humanReadableDuration(remainingTimeS);
        }
        //: Download speed, in bytes per second (remaining download time in parenthesis)
        dlSpeedStr = tr("%1 /s (%2)").arg(StringUtils::humanReadableFileSize(dlSpeedBps)).arg(strEta);
    } else {
        //: Download speed at 0 bytes per second
        dlSpeedStr = tr("0 B/s");
    }

    setDetails(dlProgress + "\n" + dlSpeedStr);

    setProgress(bytesReceived, bytesTotal);
}

void Request::downloadError(QNetworkReply::NetworkError error)
{
    if (error == QNetworkReply::OperationCanceledError) {
        // 用户主动取消走的是 Request::abort()（先断开 errorOccurred 再 abort，进不到这里）。
        // 能走到这里的取消只有一个来源：Qt 的传输超时（Request.setTransferTimeout，
        // 取值是设置里的 RequestTimeout）到期，Qt 内部把 reply abort 掉。
        // 这是"网络停滞"，不是"用户不要了" —— 必须当成可重试的网络故障，
        // 否则弱网/被限速时每个大文件都会在 60 秒整点被杀，任务整体失败（见 06 §30）。
        m_stalled = true;
        qCWarning(m_logCat) << getUid().toString() << "Network stalled (no data for the transfer timeout):" << m_url.toString();
        m_state = State::Failed;
    } else if (replyStatusCode() == 416 && m_sink->supportsResume()) {
        // Range 越界：说明 .part 已经不小于文件长度（常见于"下完了但没来得及收尾"）。
        // 丢掉半截重来，否则每次重试都 416，永远卡死（06 §37）。
        qCWarning(m_logCat) << getUid().toString() << "Range not satisfiable, discarding the partial file:" << m_url.toString();
        m_sink->restartFromZero();
        m_rangeOutOfBounds = true;
        m_state = State::Failed;
    } else if (replyStatusCode() == 429 /* HTTP Too Many Requests*/ &&
               (m_options.testFlag(Option::AutoRetry) ||
                (m_httpMethod == HttpMethod::Get && !m_options.testFlag(Option::NoAutoRetry)))) {
        qCWarning(m_logCat) << getUid().toString() << "Rate Limited (HTTP 429) on" << m_url.toString();
        // 普通下载任务未显式设置 Option::AutoRetry 时采用更短的起步退避（2s/4s/8s/16s），
        // 避免被 NetJob 外层零延迟连轰锁死 BMCLAPI 限流窗口。
        const int baseDelay = m_options.testFlag(Option::AutoRetry) ? 10 : 2;
        auto delay = static_cast<int64_t>(baseDelay * std::pow(2, m_retryCount));
        if (m_reply->hasRawHeader("Retry-After")) {
            auto retryAfter = m_reply->rawHeader("Retry-After").trimmed();
            if (retryAfter.endsWith("GMT")) /* HTTP Date format */ {
                auto afterTimestamp = QDateTime::fromString(QString::fromUtf8(retryAfter), "ddd, dd MMM yyyy HH:mm:ss 'GMT'");
                if (afterTimestamp.isValid()) {
                    afterTimestamp.setTimeZone(QTimeZone::utc());
                    auto seconds = QDateTime::currentDateTimeUtc().secsTo(afterTimestamp);
                    if (seconds > 0) {
                        delay = seconds;
                    }
                }
            } else {
                bool ok = false;
                auto seconds = retryAfter.toLongLong(&ok);
                if (ok && seconds > 0) {
                    delay = seconds;
                }
            }
        }
        handleAutoRetry(delay);
    } else {
        if (m_options.testFlag(Option::AcceptLocalFiles)) {
            if (m_sink->hasLocalData()) {
                m_state = State::Succeeded;
                return;
            }
        }
        // error happened during download.
        qCCritical(m_logCat) << getUid().toString() << "Failed" << m_url.toString() << "with error" << error;
        if (m_reply) {
            qCCritical(m_logCat) << getUid().toString() << "HTTP status:" << replyStatusCode() << errorString();
        }
        if (m_errorResponse.size() > 0) {
            qCCritical(m_logCat) << getUid().toString() << "Response from server:" << m_errorResponse;
        }
        m_state = State::Failed;
    }
}

void Request::sslErrors(const QList<QSslError>& errors)
{
    int i = 1;
    for (const auto& error : errors) {
        qCCritical(m_logCat).nospace() << getUid().toString() << " Request " << m_url.toString() << " SSL Error #" << i << ": "
                                       << error.errorString();
        auto cert = error.certificate();
        qCCritical(m_logCat) << getUid().toString() << "Certificate in question:\n" << cert.toText();
        i++;
    }
}

auto Request::handleRedirect() -> bool
{
    QUrl redirect = m_reply->header(QNetworkRequest::LocationHeader).toUrl();
    if (!redirect.isValid()) {
        if (!m_reply->hasRawHeader("Location")) {
            // no redirect -> it's fine to continue
            return false;
        }
        // there is a Location header, but it's not correct. we need to apply some workarounds...
        QByteArray redirectBA = m_reply->rawHeader("Location");
        if (redirectBA.size() == 0) {
            // empty, yet present redirect header? WTF?
            return false;
        }
        QString redirectStr = QString::fromUtf8(redirectBA);

        if (redirectStr.startsWith("//")) {
            /*
             * IF the URL begins with //, we need to insert the URL scheme.
             * See: https://bugreports.qt.io/browse/QTBUG-41061
             * See: http://tools.ietf.org/html/rfc3986#section-4.2
             */
            redirectStr = m_reply->url().scheme() + ":" + redirectStr;
        } else if (redirectStr.startsWith("/")) {
            /*
             * IF the URL begins with /, resolve against origin only so old query/fragment/userinfo
             * cannot leak onto the redirected path and query parameters inside redirectStr are parsed.
             */
            const QUrl prevUrl = m_reply->url();
            QUrl origin;
            origin.setScheme(prevUrl.scheme());
            origin.setHost(prevUrl.host());
            if (prevUrl.port() != -1)
                origin.setPort(prevUrl.port());
            redirectStr = origin.toString() + redirectStr;
        }

        /*
         * Next, make sure the URL is parsed in tolerant mode. Qt doesn't parse the location header in tolerant mode, which causes
         * issues.
         * FIXME: report Qt bug for this
         */
        redirect = QUrl(redirectStr, QUrl::TolerantMode);
        if (!redirect.isValid()) {
            qCWarning(m_logCat) << getUid().toString() << "Failed to parse redirect URL:" << redirectStr;
            downloadError(QNetworkReply::ProtocolFailure);
            return false;
        }
        qCDebug(m_logCat) << getUid().toString() << "Fixed location header:" << redirect;
    } else {
        qCDebug(m_logCat) << getUid().toString() << "Location header:" << redirect;
    }

    QUrl resolved = redirect.isRelative() ? m_reply->url().resolved(redirect) : redirect;
    const QString prevScheme = m_reply->url().scheme().toLower();
    const QString nextScheme = resolved.scheme().toLower();
    auto isPrivateV4 = [](quint32 v4) -> bool {
        const quint8 b0 = static_cast<quint8>((v4 >> 24) & 0xFF);
        const quint8 b1 = static_cast<quint8>((v4 >> 16) & 0xFF);
        return b0 == 0 || b0 == 10 || b0 == 127 || b0 >= 224 ||
               (b0 == 169 && b1 == 254) || (b0 == 172 && b1 >= 16 && b1 <= 31) ||
               (b0 == 192 && b1 == 168) || (b0 == 100 && b1 >= 64 && b1 <= 127);
    };
    auto isNonCanonicalIpv4 = [](const QString& h) -> bool {
        const QStringList parts = h.split(QLatin1Char('.'), Qt::KeepEmptyParts);
        if (parts.isEmpty() || parts.size() > 4)
            return false;
        bool nonCanon = (parts.size() != 4);
        for (const QString& p : parts) {
            if (p.isEmpty())
                return true;
            if (p.startsWith(QLatin1String("0x"))) {
                if (p.size() <= 2)
                    return false;
                for (int i = 2; i < p.size(); ++i) {
                    const QChar c = p.at(i);
                    if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
                          (c >= QLatin1Char('a') && c <= QLatin1Char('f'))))
                        return false;
                }
                nonCanon = true;
                continue;
            }
            for (int i = 0; i < p.size(); ++i) {
                if (p.at(i) < QLatin1Char('0') || p.at(i) > QLatin1Char('9'))
                    return false;
            }
            if (p.size() > 1 && p.startsWith(QLatin1Char('0')))
                nonCanon = true;
        }
        return nonCanon;
    };
    auto isLocalOrPrivateHost = [&](const QUrl& u) -> bool {
        QString h = u.host().trimmed().toLower();
        while (h.endsWith(QLatin1Char('.')))
            h.chop(1);
        if (h.startsWith(QLatin1Char('[')) && h.endsWith(QLatin1Char(']')))
            h = h.mid(1, h.size() - 2);
        if (h.isEmpty() || h == QLatin1String("localhost") || h.endsWith(QLatin1String(".localhost")) ||
            h.endsWith(QLatin1String(".local")) || h.endsWith(QLatin1String(".internal")) ||
            h.endsWith(QLatin1String(".home.arpa")) || h.contains(QLatin1Char('%')) || isNonCanonicalIpv4(h))
            return true;
        QHostAddress addr;
        if (addr.setAddress(h)) {
            if (addr.isLoopback() || addr.isNull() || addr.isLinkLocal() || addr.isMulticast() || addr.isBroadcast())
                return true;
            bool isV4 = false;
            const quint32 v4 = addr.toIPv4Address(&isV4);
            if (isV4)
                return isPrivateV4(v4);
            if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
                const auto v6 = addr.toIPv6Address();
                if ((v6[0] & 0xFE) == 0xFC || (v6[0] == 0xFE && (v6[1] & 0xC0) == 0x80) ||
                    (v6[0] == 0x00 && v6[1] == 0x64 && v6[2] == 0xFF && v6[3] == 0x9B) ||
                    (v6[0] == 0x20 && v6[1] == 0x01 && v6[2] == 0x00 && v6[3] == 0x00))
                    return true;
                if (v6[0] == 0x20 && v6[1] == 0x02) {
                    const quint32 embedded = (static_cast<quint32>(v6[2]) << 24) |
                                             (static_cast<quint32>(v6[3]) << 16) |
                                             (static_cast<quint32>(v6[4]) << 8) | static_cast<quint32>(v6[5]);
                    if (isPrivateV4(embedded))
                        return true;
                }
                bool prefix96Zero = true;
                for (int i = 0; i < 12; ++i) {
                    if (v6[i] != 0) {
                        prefix96Zero = false;
                        break;
                    }
                }
                if (prefix96Zero)
                    return true;
            }
        }
        return false;
    };
    const bool crossBoundarySsrf = !isLocalOrPrivateHost(m_reply->url()) && isLocalOrPrivateHost(resolved);
    if (!resolved.isValid() || !resolved.userInfo().isEmpty() ||
        (nextScheme != QLatin1String("http") && nextScheme != QLatin1String("https")) ||
        (prevScheme == QLatin1String("https") && nextScheme == QLatin1String("http")) || crossBoundarySsrf) {
        qCWarning(m_logCat) << getUid().toString() << "Rejected unsafe redirect URL:" << resolved.toString();
        m_sink->abort();
        emitFailed(tr("Unsafe redirect"));
        return true;
    }

    m_url = resolved;
    qCDebug(m_logCat) << getUid().toString() << "Following redirect to" << m_url.toString();
    if (++m_redirectCount > 10) {
        qCWarning(m_logCat) << getUid().toString() << "Too many redirects for" << m_url.toString();
        m_sink->abort();
        emitFailed(tr("Too many redirects"));
        return true;
    }
    // 必须延后一拍再重开：此刻还在 QNetworkReply::finished 的槽里，立刻 executeTask()
    // 会在信号派发过程中 m_reply.reset()，把正在发信号的 reply 析构掉。
    // 重试路径（tryNetworkRetry）早就改用定时器规避了同一件事，这里以前漏改。
    const quint64 gen = m_generation;
    QTimer::singleShot(0, this, [this, gen] {
        // 这一拍的间隙里可能已经被 abort() 或重开新一轮：别跨代触发
        if (m_generation != gen || getState() == Task::State::AbortedByUser)
            return;
        executeTask();
    });

    return true;
}

void Request::handleAutoRetry(int64_t delay)
{
    m_retryCount++;
    if (delay > 60 || m_retryCount > 4) {
        /* 1 minute is too long to wait for retry, fail for now */
        if (m_sink)
            m_sink->abort();
        m_state = State::Failed;
        m_rateLimitFailed = true;
        auto retryAfter = QDateTime::currentDateTime().addSecs(delay);
        emitFailed(tr("Request Rate Limited for %n second(s): Retry After %1", "seconds", static_cast<int>(delay))
                       .arg(retryAfter.toLocalTime().toString(QLocale::system().dateTimeFormat(QLocale::ShortFormat))));
        return;
    }
    // 429 响应可能附带了 JSON/HTML 错误正文并已写入 FileSink，重试前必须清空防止续传拼接损坏文件；
    // 同时停掉空闲/低速看门狗，避免最长 60s 的退避等待期间误触停滞判定。
    m_idleTimer.stop();
    m_speedTimer.stop();
    if (m_sink)
        m_sink->abort();
    qCDebug(m_logCat) << getUid().toString() << "Retyring Request in" << delay << "seconds";
    setStatus(tr("Rate Limited: Waiting %n second(s)", "seconds", static_cast<int>(delay)));
    m_retryTimer.setTimerType(Qt::VeryCoarseTimer);
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setInterval(static_cast<int>(delay) * 1000);
    m_retryTimer.start();
}

auto Request::isRetryableNetworkError(QNetworkReply::NetworkError error, int httpStatus) -> bool
{
    // 对面给过 4xx/5xx：服务器已经答话了，换节点不会变好（404 换了还是 404）
    if (httpStatus >= 400)
        return false;

    switch (error) {
        // BMCLAPI 302 之后那一段最常见的三种：节点握手被重置、节点域名解析不了、连不上
        case QNetworkReply::RemoteHostClosedError:
        case QNetworkReply::ConnectionRefusedError:
        case QNetworkReply::HostNotFoundError:
        case QNetworkReply::TimeoutError:
        case QNetworkReply::TemporaryNetworkFailureError:
        case QNetworkReply::NetworkSessionFailedError:
            return true;
        default:
            return false;
    }
}

auto Request::shouldFallBackToOfficial(const QUrl& retryBase, const QUrl& official, bool alreadyFellBack) -> bool
{
    if (alreadyFellBack || retryBase.isEmpty() || official.isEmpty())
        return false;
    // 只有"现在打的是镜像、用户本来要的是官方"才回落，方向反过来不成立：
    // 官方失败不该自动切到镜像（那条路上文件更可能根本下不下来）。
    return Net::DownloadSource::isMirror(retryBase) && !Net::DownloadSource::isMirror(official);
}

auto Request::shouldFallBackOnMirrorHttpError(int httpStatus) -> bool
{
    return httpStatus == 404 || (httpStatus >= 500 && httpStatus < 600);
}

auto Request::tryNetworkRetry(QNetworkReply::NetworkError error) -> bool
{
    // 只重试幂等的 GET：重发 POST 可能造成重复副作用。
    if (m_httpMethod != HttpMethod::Get)
        return false;
    if (m_retryBaseUrl.isEmpty())
        return false;
    // 调用方自己管重试节奏的不插手（Option::NoAutoRetry，目前只有连通性测试）
    if (m_options.testFlag(Option::NoAutoRetry))
        return false;

    const int status = replyStatusCode();
    // 镜像返回 404（未缓存的新文件/模组）或 5xx（上游异常）时立即回落官方源，不浪费重试次数
    const bool mirrorHttpFallback = !m_fellBackToMirror &&
                                    shouldFallBackToOfficial(m_retryBaseUrl, m_officialUrl, m_fellBackToOfficial) &&
                                    shouldFallBackOnMirrorHttpError(status);

    const bool retryable = m_stalled || m_rangeOutOfBounds || isRetryableNetworkError(error, status);
    if (!retryable && !mirrorHttpFallback)
        return false;

    const bool budgetLeft = m_networkRetryCount < MAX_NETWORK_RETRIES;

    // 两个方向各只走一次，不会绕圈：镜像用满/404/5xx → 官方；官方用满 → 镜像。
    // 后者是 2026-11-05 加的：官方 piston-meta 会"不回包也不断开"，
    // 用户选了官方源时等于毫无退路（06 §37）。
    const QUrl mirrorCandidate = Net::DownloadSource::mapToMirror(m_officialUrl);
    const bool canFallBackToMirror = !budgetLeft && !m_fellBackToMirror && !m_fellBackToOfficial &&
                                     !Net::DownloadSource::isMirror(m_retryBaseUrl) && !mirrorCandidate.isEmpty() &&
                                     mirrorCandidate != m_officialUrl &&
                                     !Net::DownloadSource::isMirrorCircuitOpen(mirrorCandidate);
    const bool canFallBackToOfficial =
        !budgetLeft && !m_fellBackToMirror && shouldFallBackToOfficial(m_retryBaseUrl, m_officialUrl, m_fellBackToOfficial);

    if (!mirrorHttpFallback && !budgetLeft && !canFallBackToOfficial && !canFallBackToMirror)
        return false;

    if (mirrorHttpFallback) {
        if (status >= 500)
            Net::DownloadSource::recordMirrorFailure(m_retryBaseUrl);
        m_fellBackToOfficial = true;
        m_networkRetryCount = 0;  // 镜像直接 404/5xx 回落官方源时同样给满重试预算
        m_retryBaseUrl = m_officialUrl;
        qCWarning(m_logCat) << getUid().toString() << "Mirror returned HTTP" << status
                            << "- falling back immediately to the official source:" << m_retryBaseUrl.toString();
    } else if (!budgetLeft && canFallBackToOfficial) {
        Net::DownloadSource::recordMirrorFailure(m_retryBaseUrl);
        m_fellBackToOfficial = true;
        m_networkRetryCount = 0;  // 给官方源一整轮重试预算
        m_retryBaseUrl = m_officialUrl;
        qCWarning(m_logCat) << getUid().toString() << "Mirror gave up after" << MAX_NETWORK_RETRIES
                            << "attempts - falling back to the official source:" << m_retryBaseUrl.toString();
    } else if (!budgetLeft && canFallBackToMirror) {
        m_fellBackToMirror = true;
        m_networkRetryCount = 0;  // 给镜像一整轮预算
        m_retryBaseUrl = mirrorCandidate;
        qCWarning(m_logCat) << getUid().toString() << "Official source failed" << MAX_NETWORK_RETRIES
                            << "times - falling back to the mirror:" << m_retryBaseUrl.toString();
    } else {
        m_networkRetryCount++;
        qCWarning(m_logCat) << getUid().toString() << "Request failed:" << m_url.toString() << "(" << errorString() << ")"
                            << (m_stalled ? "- network stalled, retrying" : "- retrying") << "from" << m_retryBaseUrl.toString()
                            << QString("(%1/%2)").arg(m_networkRetryCount).arg(MAX_NETWORK_RETRIES);
    }

    // 跨源切换（镜像 HTTP 回退、或重试耗尽后镜像<->官方切换）必须清掉半截 .part，
    // 否则下一轮会不带 If-Range/ETag 直接向另一个源发 Range 续传，可能静默拼接出损坏文件。
    const bool switchedSource = mirrorHttpFallback || (!budgetLeft && (canFallBackToOfficial || canFallBackToMirror));
    if (!m_sink->supportsResume() || switchedSource)
        m_sink->abort();

    // 下面要清 m_stalled（新一轮要从干净状态开始），但那句"网络停滞，正在重试"和
    // 下载面板都还要用它 —— 先存一份，否则状态文案永远落到最后一个 else（06 §103）。
    const bool wasStalled = m_stalled;
    m_lastStall = wasStalled;

    m_state = State::Running;
    m_url = m_retryBaseUrl;
    m_redirectCount = 0;
    m_errorResponse.clear();
    m_stalled = false;
    m_rangeOutOfBounds = false;
    // 这一轮结束了：两个看门狗都停掉，等 executeTask 重新起表，
    // 否则计时器会把上一轮的"慢"算到下一轮头上。
    m_idleTimer.stop();
    m_speedTimer.stop();
    m_slowTicks = 0;
    m_lastSpeedBytes = 0;
    m_bytesThisAttempt = 0;
    setProgress(0, 0);
    if (m_fellBackToOfficial)
        setStatus(tr("下载源不可用，已改用官方源重试"));
    else if (m_fellBackToMirror)
        setStatus(tr("官方源长时间无响应，已改用镜像重试"));
    else if (wasStalled)
        setStatus(tr("网络停滞，正在重试（%1/%2）").arg(m_networkRetryCount).arg(MAX_NETWORK_RETRIES));
    else
        setStatus(tr("连接中断，正在重试（%1/%2）").arg(m_networkRetryCount).arg(MAX_NETWORK_RETRIES));

    // 用定时器而不是立刻 executeTask()：现在还在 QNetworkReply::finished 的槽里，
    // 立刻重置 m_reply 等于在信号派发过程中析构发信号的对象。
    m_networkRetryTimer.setTimerType(Qt::CoarseTimer);
    m_networkRetryTimer.setSingleShot(true);
    m_networkRetryTimer.start(retryBackoffMs() * m_networkRetryCount);
    return true;
}

auto Request::splitChunks(qint64 total, int count) -> QList<QPair<qint64, qint64>>
{
    QList<QPair<qint64, qint64>> out;
    if (total <= 0 || count < 1)
        return out;

    // 段数不能超过字节数，否则会出现长度为 0 的分片（Range 请求会直接 416）
    const int effective = static_cast<int>(qMin<qint64>(count, total));
    const qint64 per = total / effective;
    qint64 start = 0;
    for (int i = 0; i < effective; ++i) {
        const qint64 end = (i == effective - 1) ? total - 1 : start + per - 1;
        if (end < start)
            break;
        out.append({ start, end });
        start = end + 1;
    }
    return out;
}

auto Request::chunkCountFor(qint64 total, int wanted) -> int
{
    if (total < PARALLEL_MIN_SIZE || wanted < 2)
        return 0;
    // 段数跟着体积走：设置里的 16 段是给大文件的，2.56 MiB 的模组拆 16 段每段才 160 KB，
    // 握手比传数据还贵。按 PARALLEL_MIN_CHUNK 封顶，既拿到"多连接绕开单连接限速"的好处，
    // 又不会把连接数打爆（当年 60 个小库 × 8 段 = 190+ 条连接）。
    const auto bySize = static_cast<int>((total + PARALLEL_MIN_CHUNK - 1) / PARALLEL_MIN_CHUNK);
    const int chunks = qMin(wanted, bySize);
    return chunks >= 2 ? chunks : 0;
}

auto Request::parallelChunks() -> int
{
#ifdef LAUNCHER_APPLICATION
    if (auto* app = APPLICATION_DYN)
        return app->settings()->get("DownloadChunks").toInt();
#endif
    // 没有 Application 的上下文（单测 / 临时探针）不读设置，允许用环境变量
    // 显式打开，方便在不启动整个启动器的情况下验证分段链路。
    return qEnvironmentVariableIntValue("PRISM_DOWNLOAD_CHUNKS");
}

namespace {
struct HostCapState {
    int cap = 0;
    qint64 lastLoweredMs = 0;
    int consecutiveSuccesses = 0;
};

/// host → 本次进程里的分段上限与 AIMD 恢复状态。只在内存里，重启即忘。
QHash<QString, HostCapState>& hostCaps()
{
    static QHash<QString, HostCapState> caps;
    return caps;
}

QMutex& hostCapsMutex()
{
    static QMutex mutex;
    return mutex;
}

QString normalizeHost(const QString& host)
{
    return host.trimmed().toLower();
}

auto steadyNowMs() -> qint64
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

auto hostMaxParallelSlots() -> int
{
    const int fromEnv = qEnvironmentVariableIntValue("PRISM_HOST_MAX_SLOTS");
    return fromEnv >= Request::MIN_GUARANTEED_SLOTS_PER_REQUEST ? fromEnv : Request::HOST_MAX_PARALLEL_SLOTS;
}

struct HostSlotState {
    int activeSlots = 0;
    QList<QPointer<Request>> activeRequests;
};

QHash<QString, HostSlotState>& hostSlots()
{
    static QHash<QString, HostSlotState> slotsMap;
    return slotsMap;
}

QMutex& hostSlotsMutex()
{
    static QMutex mutex;
    return mutex;
}

void registerParallelRequest(const QString& host, Request* req)
{
    const QString key = normalizeHost(host);
    if (key.isEmpty() || req == nullptr)
        return;
    QMutexLocker locker(&hostSlotsMutex());
    auto& state = hostSlots()[key];
    state.activeRequests.removeIf([](const QPointer<Request>& p) { return p.isNull(); });
    for (const auto& existing : state.activeRequests) {
        if (existing.data() == req)
            return;
    }
    state.activeRequests.append(QPointer<Request>(req));
}

auto tryAcquireHostSlot(const QString& host, int requestHeldSlots) -> bool
{
    const QString key = normalizeHost(host);
    if (key.isEmpty())
        return true;
    QMutexLocker locker(&hostSlotsMutex());
    auto& state = hostSlots()[key];
    state.activeRequests.removeIf([](const QPointer<Request>& p) { return p.isNull(); });
    const int budget = hostMaxParallelSlots();
    if (requestHeldSlots < Request::MIN_GUARANTEED_SLOTS_PER_REQUEST) {
        state.activeSlots++;
        return true;
    }
    const int activeCount = qMax(1, static_cast<int>(state.activeRequests.size()));
    const int fairCap = Request::fairSlotCapForRequest(budget, activeCount);
    if (requestHeldSlots >= fairCap)
        return false;
    if (state.activeSlots < budget) {
        state.activeSlots++;
        return true;
    }
    return false;
}
}  // namespace

int Request::hostChunkCap(const QString& host)
{
    const QString key = normalizeHost(host);
    if (key.isEmpty())
        return 0;
    QMutexLocker locker(&hostCapsMutex());
    const auto it = hostCaps().constFind(key);
    return it == hostCaps().constEnd() ? 0 : it.value().cap;
}

void Request::lowerHostChunkCap(const QString& host, int chunks)
{
    const QString key = normalizeHost(host);
    // 1 段等于"不拆"，那是单连接降级的结论，不该被后续请求当成段数上限
    if (key.isEmpty() || chunks < 2)
        return;

    QMutexLocker locker(&hostCapsMutex());
    const auto it = hostCaps().find(key);
    if (it == hostCaps().end() || chunks < it.value().cap) {
        hostCaps().insert(key, HostCapState{ .cap = chunks, .lastLoweredMs = steadyNowMs(), .consecutiveSuccesses = 0 });
    }
}

void Request::clearHostChunkCaps()
{
    {
        QMutexLocker locker(&hostCapsMutex());
        hostCaps().clear();
    }
    {
        QMutexLocker locker(&hostSlotsMutex());
        hostSlots().clear();
    }
}

auto Request::fairSlotCapForRequest(int budget, int activeRequests) -> int
{
    const int safeBudget = qMax(MIN_GUARANTEED_SLOTS_PER_REQUEST, budget);
    if (activeRequests <= 1)
        return safeBudget;
    // 向上取整均分预算，确保整池可被充分利用，同时防止单文件独占 30+ 槽位把其余大文件压死在 ×2
    const int share = (safeBudget + activeRequests - 1) / activeRequests;
    return qMax(MIN_GUARANTEED_SLOTS_PER_REQUEST, share);
}

auto Request::shouldLowerHostCap(int usedChunks, int wantedChunks, int currentCap) -> bool
{
    if (usedChunks < 2 || wantedChunks < 2)
        return false;
    const int effectiveTarget = currentCap > 0 ? qMin(wantedChunks, currentCap) : wantedChunks;
    // 仅当本次失败确实达到了当前目标并发段数时才下调 host 上限：
    // 1–2 MiB 小文件因 512 KiB 最小分片限制只开了 2–4 段，其失败不代表大文件不能跑满段数。
    return usedChunks >= effectiveTarget;
}

void Request::recordHostParallelFailure(const QString& host, int usedChunks, int wantedChunks, qint64 nowMs)
{
    const QString key = normalizeHost(host);
    if (key.isEmpty() || usedChunks < 2 || wantedChunks < 2)
        return;

    const qint64 now = nowMs >= 0 ? nowMs : steadyNowMs();
    QMutexLocker locker(&hostCapsMutex());
    const auto it = hostCaps().find(key);
    const int currentCap = it != hostCaps().end() ? it.value().cap : 0;
    if (!shouldLowerHostCap(usedChunks, wantedChunks, currentCap))
        return;

    // 冷却期内不再重复下调：避免 17 个文件同时遭遇一次瞬时抖动把上限连续砸穿到 2
    if (it != hostCaps().end() && it.value().cap > 0 && it.value().lastLoweredMs > 0 &&
        (now - it.value().lastLoweredMs) < HOST_CAP_DOWNGRADE_COOLDOWN_MS) {
        return;
    }

    const int nextCap = qMax(2, usedChunks / 2);
    if (currentCap == 0 || nextCap < currentCap) {
        hostCaps().insert(key, HostCapState{ .cap = nextCap, .lastLoweredMs = now, .consecutiveSuccesses = 0 });
    }
}

void Request::recordHostParallelSuccess(const QString& host, int usedChunks, int maxWanted, qint64 nowMs)
{
    const QString key = normalizeHost(host);
    if (key.isEmpty() || usedChunks < 2)
        return;

    const qint64 now = nowMs >= 0 ? nowMs : steadyNowMs();
    QMutexLocker locker(&hostCapsMutex());
    auto it = hostCaps().find(key);
    if (it == hostCaps().end() || it.value().cap <= 0)
        return;

    // 只有跑满当前上限的成功才计入恢复依据
    if (usedChunks < it.value().cap)
        return;

    it.value().consecutiveSuccesses++;
    if (it.value().consecutiveSuccesses < HOST_CAP_RECOVERY_SUCCESSES)
        return;
    if (it.value().lastLoweredMs > 0 && (now - it.value().lastLoweredMs) < HOST_CAP_RECOVERY_COOLDOWN_MS)
        return;

    const int nextCap = it.value().cap + qMax(2, it.value().cap / 2);
    if (maxWanted > 0 && nextCap >= maxWanted) {
        hostCaps().erase(it);
    } else {
        it.value().cap = nextCap;
        it.value().consecutiveSuccesses = 0;
        it.value().lastLoweredMs = now;
    }
}

auto Request::hostActiveParallelSlots(const QString& host) -> int
{
    const QString key = normalizeHost(host);
    if (key.isEmpty())
        return 0;
    QMutexLocker locker(&hostSlotsMutex());
    const auto it = hostSlots().constFind(key);
    return it == hostSlots().constEnd() ? 0 : it.value().activeSlots;
}

auto Request::makeRangeRequest(qint64 start, qint64 end) -> QNetworkRequest
{
    QNetworkRequest request(m_url);
    request.setRawHeader("Range", QStringLiteral("bytes=%1-%2").arg(start).arg(end).toLatin1());
    // 分片要的是"多条独立连接"，h2 会把它们又塞回一条连接，等于白拆
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    if (!m_userAgent.isEmpty())
        request.setHeader(QNetworkRequest::UserAgentHeader, m_userAgent.toUtf8());
    for (auto& headerProxy : m_headerProxies) {
        headerProxy->writeHeaders(request);
    }
    if (m_transferTimeoutMs > 0)
        request.setTransferTimeout(m_transferTimeoutMs);
    return request;
}

auto Request::writeAtOffset(qint64 offset, const QByteArray& data) -> Result<>
{
    if (auto* fileSink = dynamic_cast<FileSink*>(m_sink.get()))
        return fileSink->writeAt(offset, data);
    return m_sink->write(data);
}

auto Request::getChunkReply(QNetworkAccessManager* network, const QNetworkRequest& request) -> QNetworkReply*
{
    if (network == nullptr)
        return nullptr;
    return network->get(request);
}

void Request::tryStartParallel()
{
    if (m_parallel || m_parallelTried || m_parallelDisabled || m_reply == nullptr || m_sink == nullptr)
        return;
    // 只对"写文件"的下载拆段：ByteArraySink 是 JSON，拆了还得自己拼，没意义
    if (dynamic_cast<FileSink*>(m_sink.get()) == nullptr)
        return;
    if (m_httpMethod != HttpMethod::Get)
        return;
    if (getState() != State::Running)
        return;
    // 镜像源（BMCLAPI / MCIM）对单文件多 Range 并发会立刻触发 HTTP 429 限流，且部分节点忽略 Range 头；
    // 镜像下载统一走单连接，避免瞬间打爆限流窗口。
    if (Net::DownloadSource::isMirror(m_retryBaseUrl) || Net::DownloadSource::isMirror(m_url))
        return;

    const int baseWanted = m_chunkCountOverride > 0 ? m_chunkCountOverride : parallelChunks();
    int wanted = baseWanted;
    // 这个 host 之前被掐过、降级到 N 段才通：直接从 N 起步，别再把满段数撞一遍
    if (const int cap = hostChunkCap(m_url.host()); cap > 0)
        wanted = qMin(wanted, cap);
    if (wanted < 2)
        return;
    // 只有干净的 200 才拆：206/304 是别人已经处理过的场景
    if (replyStatusCode() != 200)
        return;

    bool ok = false;
    const qint64 total = m_reply->header(QNetworkRequest::ContentLengthHeader).toLongLong(&ok);
    if (!ok)
        return;

    // 体积决定段数：≥8 MiB 用满设置里的段数，1–8 MiB 按 512 KiB 一段拆（2.56 MiB → 6 段），
    // 1 MiB 以下不拆。见 Request.h 里 PARALLEL_MIN_SIZE 的注释。
    const int chunks = chunkCountFor(total, wanted);
    if (chunks < 2)
        return;

    m_parallelTried = true;
    m_totalBytes = total;

    // 关键：这条连接没有 Range 头，留着它会把整个文件拉下来，而且写进第 0 段时
    // 会覆盖掉别的分片已经写好的数据。直接丢掉，N 条带 Range 的连接全部重开。
    // （代价只是已经收到的几 KB 响应头）
    //
    // 注意不能在这里直接 delete：我们现在正处在它自己的 metaDataChanged 信号里，
    // 当场析构会把 QNAM 的连接池搞坏（后续请求全部挂死、一个信号都不回）。
    auto* stale = m_reply.release();
    stale->disconnect(this);
    stale->abort();
    stale->deleteLater();

    auto* fileSink = static_cast<FileSink*>(m_sink.get());
    auto begun = fileSink->beginParallel(total);
    if (!begun) {
        // 连 .part 都建不出来（磁盘满/权限），别再拆了
        m_parallelDisabled = true;
        emitFailed(begun.error());
        return;
    }

    const auto ranges = splitChunks(total, chunks);
    m_chunks.reserve(ranges.size());
    for (const auto& range : ranges)
        m_chunks.append(Chunk{ .start = range.first, .end = range.second });
    m_chunkReplies.resize(static_cast<size_t>(m_chunks.size()));
    m_parallelWanted = baseWanted;
    m_parallelHost = m_url.host();
    m_heldHostSlots = 0;
    m_peakActiveChunks = 0;
    m_parallel = true;

    registerParallelRequest(m_parallelHost, this);

    qCDebug(m_logCat) << getUid().toString() << "Splitting" << total << "bytes into" << m_chunks.size() << "ranges:" << m_url.toString();

    launchPendingChunks(INITIAL_PARALLEL_BURST);
    if (hasPendingChunks()) {
        QPointer<Request> self(this);
        const quint64 gen = m_generation;
        QTimer::singleShot(PARALLEL_RAMP_DELAY_MS, this, [self, gen] {
            if (self && self->m_generation == gen && self->m_parallel)
                self->launchPendingChunks();
        });
    }
}

auto Request::hasPendingChunks() const -> bool
{
    for (const auto& chunk : m_chunks) {
        if (!chunk.started && !chunk.done)
            return true;
    }
    return false;
}

auto Request::remainingParallelBytes() const -> qint64
{
    if (!m_parallel || m_totalBytes <= 0)
        return 0;
    qint64 received = 0;
    for (const auto& chunk : m_chunks)
        received += chunk.received;
    return qMax<qint64>(0, m_totalBytes - received);
}

void Request::launchPendingChunks(int maxToLaunch)
{
    if (!m_parallel || m_chunkFailed || getState() != State::Running)
        return;

    int launched = 0;
    for (int i = 0; i < m_chunks.size(); ++i) {
        if (!m_parallel || m_chunkFailed)
            break;
        if (maxToLaunch > 0 && launched >= maxToLaunch)
            break;
        auto& chunk = m_chunks[i];
        if (chunk.started || chunk.done)
            continue;
        if (!tryAcquireHostSlot(m_parallelHost, m_heldHostSlots))
            break;
        m_heldHostSlots++;
        m_peakActiveChunks = qMax(m_peakActiveChunks, m_heldHostSlots);
        chunk.started = true;
        chunk.active = true;
        launched++;
        startChunk(i);
    }
    if (launched > 0 && m_parallel)
        updateParallelProgress();
}

void Request::releaseOneParallelSlot(bool notifyOthers)
{
    const QString key = normalizeHost(m_parallelHost);
    const int toRelease = m_heldHostSlots > 0 ? 1 : 0;
    if (toRelease > 0)
        m_heldHostSlots--;
    if (key.isEmpty())
        return;

    QList<QPointer<Request>> toWake;
    {
        QMutexLocker locker(&hostSlotsMutex());
        auto it = hostSlots().find(key);
        if (it != hostSlots().end()) {
            auto& state = it.value();
            if (toRelease > 0)
                state.activeSlots = qMax(0, state.activeSlots - toRelease);
            state.activeRequests.removeIf([](const QPointer<Request>& p) { return p.isNull(); });
            if (notifyOthers && state.activeSlots < hostMaxParallelSlots()) {
                for (const auto& req : state.activeRequests) {
                    if (req && req.data() != this)
                        toWake.append(req);
                }
            }
            if (state.activeSlots == 0 && state.activeRequests.isEmpty())
                hostSlots().erase(it);
        }
    }

    if (!toWake.isEmpty()) {
        std::stable_sort(toWake.begin(), toWake.end(), [](const QPointer<Request>& a, const QPointer<Request>& b) {
            const qint64 remA = a ? a->remainingParallelBytes() : 0;
            const qint64 remB = b ? b->remainingParallelBytes() : 0;
            return remA > remB;
        });
        for (const auto& req : toWake) {
            if (auto* raw = req.data()) {
                QMetaObject::invokeMethod(
                    raw,
                    [req] {
                        if (req)
                            req->launchPendingChunks();
                    },
                    Qt::QueuedConnection);
            }
        }
    }
}

void Request::releaseAllParallelSlots()
{
    const QString key = normalizeHost(m_parallelHost);
    const int toRelease = m_heldHostSlots;
    m_heldHostSlots = 0;
    m_parallelHost.clear();
    if (key.isEmpty())
        return;

    QList<QPointer<Request>> toWake;
    {
        QMutexLocker locker(&hostSlotsMutex());
        auto it = hostSlots().find(key);
        if (it != hostSlots().end()) {
            auto& state = it.value();
            if (toRelease > 0)
                state.activeSlots = qMax(0, state.activeSlots - toRelease);
            state.activeRequests.removeIf([this](const QPointer<Request>& p) { return p.isNull() || p.data() == this; });
            if (state.activeSlots < hostMaxParallelSlots()) {
                toWake = state.activeRequests;
            }
            if (state.activeSlots == 0 && state.activeRequests.isEmpty())
                hostSlots().erase(it);
        }
    }

    if (!toWake.isEmpty()) {
        std::stable_sort(toWake.begin(), toWake.end(), [](const QPointer<Request>& a, const QPointer<Request>& b) {
            const qint64 remA = a ? a->remainingParallelBytes() : 0;
            const qint64 remB = b ? b->remainingParallelBytes() : 0;
            return remA > remB;
        });
        for (const auto& req : toWake) {
            if (auto* raw = req.data()) {
                QMetaObject::invokeMethod(
                    raw,
                    [req] {
                        if (req)
                            req->launchPendingChunks();
                    },
                    Qt::QueuedConnection);
            }
        }
    }
}

void Request::startChunk(int index)
{
    if (index < 0 || index >= m_chunks.size() || m_network == nullptr)
        return;

    auto& chunk = m_chunks[index];
    // 从已收到的位置续（分片级断点续传）：弱网下一条连接断了，不必把这一片从头再拉
    const qint64 from = chunk.start + chunk.received;
    if (from > chunk.end) {
        chunk.done = true;
        chunk.active = false;
        releaseOneParallelSlot(true);
        maybeFinishParallel();
        return;
    }
    auto request = makeRangeRequest(from, chunk.end);

    // 每个分片换一个池内 QNAM：一个 QNAM 每主机只有 6 条连接，多 QNAM 池才能真正跑满并发。
    // 镜像分片必须走无代理直连池，避免泄漏到全局代理导致节点断开。
    auto* network = m_network;
    if ((Net::DownloadSource::isMirror(m_retryBaseUrl) || Net::DownloadSource::isMirror(request.url())) &&
        Net::DownloadSource::shouldBypassProxyForMirror()) {
        network = Net::DownloadSource::directNetwork();
    }
#ifdef LAUNCHER_APPLICATION
    else if (auto* app = APPLICATION_DYN) {
        network = app->downloadNetwork();
    }
#endif
    if (network == nullptr) {
        chunk.active = false;
        m_chunkFailed = true;
        releaseOneParallelSlot(true);
        maybeFinishParallel();
        return;
    }
    auto* reply = getChunkReply(network, request);
    if (reply == nullptr) {
        chunk.active = false;
        m_chunkFailed = true;
        releaseOneParallelSlot(true);
        maybeFinishParallel();
        return;
    }
    m_chunkReplies.resize(static_cast<size_t>(m_chunks.size()));
    m_chunkReplies[static_cast<size_t>(index)].reset(reply);

    // 新连接刚建好：吞吐窗口从这一刻的已收字节算起，别把上一轮的进度当成这一轮的速度
    chunk.lastSpeedBytes = chunk.received;
    chunk.slowTicks = 0;
    armIdleTimer();

    connect(reply, &QNetworkReply::readyRead, this, [this, index, reply] { onChunkReadyRead(index, reply); });
    connect(reply, &QNetworkReply::finished, this, [this, index, reply] { onChunkFinished(index, reply); });
    connect(reply, &QNetworkReply::errorOccurred, this,
            [this, index, reply](QNetworkReply::NetworkError error) { onChunkError(index, reply, error); });
}

void Request::onChunkReadyRead(int index, QNetworkReply* reply)
{
    if (!m_parallel || index < 0 || index >= m_chunks.size())
        return;
    auto& chunk = m_chunks[index];
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    auto data = reply->readAll();
    if (data.isEmpty())
        return;
    // 仅允许 206 Partial Content 写入分片偏移：4xx/5xx/3xx/200 错误或整包正文直接丢弃，不污染 .part.parallel；
    // 不置 m_chunkFailed（保留给本地写盘错误），让 onChunkFinished 正常执行 429 限流/单片重试/200 降级。
    if (status != 0 && status != 206) {
        if (status == 200)
            reply->abort();
        return;
    }

    // 服务器不认 Range 时会把整个文件塞回来；截到本片应有的长度，并标记失败（随后降级）
    const qint64 capacity = chunk.end - chunk.start + 1 - chunk.received;
    if (data.size() > capacity) {
        data.truncate(static_cast<int>(qMax<qint64>(0, capacity)));
        m_chunkFailed = true;
    }

    auto result = writeAtOffset(chunk.start + chunk.received, data);
    if (!result) {
        m_chunkFailed = true;
        reply->abort();
        return;
    }
    chunk.received += data.size();
    // 任一分片有数据就算整条传输还活着：空闲看门狗重新起表
    m_gotAnyResponse = true;
    armIdleTimer();
    updateParallelProgress();
}

void Request::onChunkError(int index, QNetworkReply* reply, QNetworkReply::NetworkError error)
{
    if (!m_parallel || index < 0 || index >= m_chunks.size())
        return;
    // 只记录，不在这里重试：errorOccurred 之后紧跟着就是 finished，
    // 两处都调 retryChunk 会把一次失败记成两次（曾经因此 1.5 次就放弃）。
    // 我们自己 abort 的分片进不到这里（abortParallel 先置 m_parallel=false）。
    qCWarning(m_logCat) << getUid().toString() << "Range" << index << "failed:" << reply->url().toString() << error;
}

void Request::retryChunk(int index)
{
    if (!m_parallel || index < 0 || index >= m_chunks.size())
        return;
    auto& chunk = m_chunks[index];
    if (chunk.done)
        return;
    if (++chunk.attempts >= MAX_CHUNK_ATTEMPTS) {
        qCWarning(m_logCat) << getUid().toString() << "Range" << index << "gave up after" << chunk.attempts << "attempts";
        m_chunkFailed = true;
        maybeFinishParallel();
        return;
    }

    // 一点进展都没有的尝试：同一偏移再来一次几乎注定还是空手而归，早点改走单连接。
    if (chunk.received == chunk.lastAttemptReceived)
        chunk.zeroProgress++;
    chunk.lastAttemptReceived = chunk.received;

    if (chunk.zeroProgress >= MAX_ZERO_PROGRESS_ATTEMPTS) {
        qCWarning(m_logCat) << getUid().toString() << "Range" << index << "made no progress in" << chunk.zeroProgress
                            << "attempts, giving up on chunking";
        failParallelAndFallBack();
        return;
    }

    chunk.done = false;
    qCDebug(m_logCat) << getUid().toString() << "Retrying range" << index << "attempt" << chunk.attempts << "from offset"
                      << (chunk.start + chunk.received) << m_url.toString();

    // 现在还在旧 reply 的信号里，下一轮事件循环再重开（startChunk 会替换并析构旧 reply）
    const quint64 gen = m_generation;
    QTimer::singleShot(300 * chunk.attempts, this, [this, index, gen] {
        if (m_generation == gen && m_parallel && index < m_chunks.size() && !m_chunks[index].done && m_chunks[index].active)
            startChunk(index);
    });
}

void Request::onChunkFinished(int index, QNetworkReply* reply)
{
    if (!m_parallel || index < 0 || index >= m_chunks.size())
        return;
    auto& chunk = m_chunks[index];

    // 状态码必须取分片自己的 reply —— 并行模式下 m_reply 已经丢了；必须在写残留数据之前检查
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    // 收尾时把残留数据读干净，但仅在 206 Partial Content 时写入目标偏移
    auto data = reply->readAll();
    if (!data.isEmpty() && (status == 206 || status == 0)) {
        const qint64 capacity = chunk.end - chunk.start + 1 - chunk.received;
        if (data.size() > capacity)
            data.truncate(static_cast<int>(qMax<qint64>(0, capacity)));
        if (!writeAtOffset(chunk.start + chunk.received, data).has_value())
            m_chunkFailed = true;
        else
            chunk.received += data.size();
    }

    // 200 说明服务器根本没理会 Range（把整个文件塞回来了）：必须耗尽分片重试次数，直接降级单连接
    if (status == 200) {
        qCWarning(m_logCat) << getUid().toString() << "Server ignored the Range header, giving up on chunking";
        m_parallelRetries = MAX_PARALLEL_RETRIES;
        failParallelAndFallBack();
        return;
    }

    // 429 说明触发了域名限流：立刻放弃并发分片、拉低同域名并发上限并按 Retry-After 退避，
    // 避免后续文件继续以满并发段数撞向限流窗口
    if (status == 429) {
        qCWarning(m_logCat) << getUid().toString() << "Chunk hit HTTP 429, disabling parallel chunking:" << m_url.toString();
        const int fallbackUsed = m_chunks.isEmpty() ? (m_chunkCountOverride > 0 ? m_chunkCountOverride : parallelChunks())
                                                    : m_chunks.size();
        const int used = m_peakActiveChunks > 0 ? m_peakActiveChunks : fallbackUsed;
        const int wantedForCap = m_parallelWanted > 0 ? m_parallelWanted : parallelChunks();
        recordHostParallelFailure(m_url.host(), used, wantedForCap);

        int retryDelayMs = 2000;
        if (reply->hasRawHeader("Retry-After")) {
            const auto retryAfter = reply->rawHeader("Retry-After").trimmed();
            int64_t secs = 0;
            if (retryAfter.endsWith("GMT")) {
                auto dt = QDateTime::fromString(QString::fromUtf8(retryAfter), "ddd, dd MMM yyyy HH:mm:ss 'GMT'");
                if (dt.isValid()) {
                    dt.setTimeZone(QTimeZone::utc());
                    secs = QDateTime::currentDateTimeUtc().secsTo(dt);
                }
            } else {
                bool ok = false;
                const auto parsed = retryAfter.toLongLong(&ok);
                if (ok)
                    secs = parsed;
            }
            if (secs > 0)
                retryDelayMs = static_cast<int>(std::clamp<int64_t>(secs, 1, 60) * 1000);
        }
        m_parallelRetries = MAX_PARALLEL_RETRIES;
        failParallelAndFallBack(retryDelayMs);
        return;
    }

    // 本地写盘失败（如磁盘满/权限错误）不应按网络故障反复重试分片，直接降级/中止
    if (m_chunkFailed) {
        qCWarning(m_logCat) << getUid().toString() << "Chunk local write failed, falling back from parallel:" << m_url.toString();
        m_parallelRetries = MAX_PARALLEL_RETRIES;
        failParallelAndFallBack();
        return;
    }

    const bool bad = status != 206 || reply->error() != QNetworkReply::NoError || chunk.received != chunk.end - chunk.start + 1;
    if (bad) {
        // 这一片没拿全：先单独重试它，别把整个文件拖去走单连接
        retryChunk(index);
        return;
    }
    m_lastChunkReply = reply;

    chunk.done = true;
    chunk.active = false;
    const bool morePending = hasPendingChunks();
    releaseOneParallelSlot(/*notifyOthers=*/!morePending);
    if (morePending)
        launchPendingChunks();
    updateParallelProgress();
    maybeFinishParallel();
}

void Request::checkChunkSpeed()
{
    // 分片版的"龟速"判定：每片按自己的收包量算，连续两个 10 秒窗口都低于阈值就换一条连接。
    // 换连接是**从断点续**（retryChunk 用 chunk.start + received），不丢已下载的字节，
    // 所以这里可以比单连接版更果断 —— 单连接换一次要重开整份，这里只重开一片。
    QList<int> toReconnect;
    for (int i = 0; i < m_chunks.size(); ++i) {
        auto& chunk = m_chunks[i];
        if (!chunk.active || chunk.done)
            continue;
        // 已经换过两次还是这个速度：别再掐了，让它慢慢下完 —— 继续掐只会把 6 次
        // attempts 全花在"慢"上，最后整体降级成单连接、从头重下
        if (chunk.slowReconnects >= MAX_SLOW_RECONNECTS)
            continue;

        const qint64 delta = chunk.received - chunk.lastSpeedBytes;
        chunk.lastSpeedBytes = chunk.received;

        if (delta >= MIN_SPEED_BYTES_PER_WINDOW) {
            chunk.slowTicks = 0;
            continue;
        }
        if (++chunk.slowTicks < 2)
            continue;

        chunk.slowTicks = 0;
        chunk.slowReconnects++;
        const double kbps = double(delta) / (SPEED_WINDOW_MS / 1000.0) / 1024.0;
        qCWarning(m_logCat) << getUid().toString() << "Range" << i << "is crawling at" << QString::number(kbps, 'f', 1)
                            << "KB/s, reconnecting from offset" << (chunk.start + chunk.received) << m_url.toString();
        toReconnect.append(i);
    }

    // abort 会同步触发 onChunkFinished → retryChunk（从断点续，占 attempts 计数）。
    // 不在上面的循环里直接 abort：那条链路可能让 m_chunks / m_chunkReplies 重新分配。
    for (int i : toReconnect) {
        if (!m_parallel)
            break;
        if (i < 0 || static_cast<size_t>(i) >= m_chunkReplies.size() || !m_chunkReplies[static_cast<size_t>(i)])
            continue;
        auto& reply = m_chunkReplies[static_cast<size_t>(i)];
        if (!reply->isFinished())
            reply->abort();
    }
}

void Request::updateParallelProgress()
{
    qint64 received = 0;
    for (const auto& chunk : m_chunks)
        received += chunk.received;
    if (received > 0)
        m_lastStall = false;
    setProgress(received, m_totalBytes);
    setDetails(tr("%1 / %2（%3 段并发）")
                   .arg(StringUtils::humanReadableFileSize(static_cast<double>(received)))
                   .arg(StringUtils::humanReadableFileSize(static_cast<double>(m_totalBytes)))
                   .arg(chunkCount()));
}

auto Request::allChunksDone() const -> bool
{
    if (!m_parallel || m_chunks.isEmpty())
        return false;
    for (const auto& chunk : m_chunks) {
        if (!chunk.done)
            return false;
    }
    return true;
}

auto Request::maybeFinishParallel() -> bool
{
    if (!m_parallel)
        return false;

    if (m_chunkFailed) {
        failParallelAndFallBack();
        return true;
    }
    if (!allChunksDone())
        return true;

    QNetworkReply* reply = nullptr;
    for (const auto& candidate : m_chunkReplies) {
        if (candidate) {
            reply = candidate.get();
            break;
        }
    }
    if (reply == nullptr) {
        releaseAllParallelSlots();
        m_sink->abort();
        m_parallel = false;
        emitFailed(tr("分段下载失败：没有可用的响应"));
        return true;
    }
    auto result = m_sink->finalize(*reply);
    if (!result) {
        qCWarning(m_logCat) << getUid().toString() << "Parallel download failed to finalize:" << result.error();
        releaseAllParallelSlots();
        m_sink->abort();
        m_parallel = false;
        emitFailed(result.error());
        return true;
    }

    const int completedConcurrency = m_peakActiveChunks > 0 ? m_peakActiveChunks : m_chunks.size();
    recordHostParallelSuccess(m_url.host(), completedConcurrency, parallelChunks());
    releaseAllParallelSlots();
    qCDebug(m_logCat) << getUid().toString() << "Request succeeded (parallel," << m_chunks.size() << "ranges):" << m_url.toString();
    m_parallel = false;
    m_idleTimer.stop();
    m_speedTimer.stop();
    emitSucceeded();
    return true;
}

void Request::failParallelAndFallBack(int retryDelayMs)
{
    // 先把这个标志关掉再 abort：abort 会同步触发各分片的 finished，
    // 那时若还认为自己在并行，会再次走进这个函数（曾经的递归崩溃点）。
    m_parallel = false;
    m_chunkFailed = false;
    m_idleTimer.stop();
    m_speedTimer.stop();
    m_slowTicks = 0;
    m_lastSpeedBytes = 0;
    abortParallel();

    // 第一站：段数减半再试一次。对面的"掐连接"多是按 IP 限并发（12 条里被掐掉一两条），
    // 并不代表不支持 Range；直接退回单连接等于把 12 倍带宽丢成 1 倍（06 §43）。
    if (m_parallelRetries < MAX_PARALLEL_RETRIES) {
        m_parallelRetries++;
        // 按"上一次实际跑到的并发段数"减半，而不是按设置值减半：小文件本来就只拆了 3–5 段，
        // 拿 32/2=16 去重试等于更多连接，正好和减负相反。
        const int fallbackUsed = m_chunks.isEmpty() ? (m_chunkCountOverride > 0 ? m_chunkCountOverride : parallelChunks())
                                                    : m_chunks.size();
        const int used = m_peakActiveChunks > 0 ? m_peakActiveChunks : fallbackUsed;
        m_chunkCountOverride = qMax(2, used / 2);
        // 仅当本次失败确实达到了当前目标/上限段数且不在冷却期内时，才拉低同 host 上限，
        // 避免小文件失败或瞬时抖动把整个域名的后续大文件永久压死在 2 段。
        const int wantedForCap = m_parallelWanted > 0 ? m_parallelWanted : parallelChunks();
        recordHostParallelFailure(m_url.host(), used, wantedForCap);
        qCWarning(m_logCat) << getUid().toString() << "Parallel download failed, retrying with" << m_chunkCountOverride
                            << "ranges:" << m_url.toString();
        m_state = State::Running;
        m_stalled = false;
        m_url = m_retryBaseUrl;
        m_redirectCount = 0;
        m_errorResponse.clear();
        setProgress(0, 0);
        setStatus(tr("分段下载失败，改用 %1 段重试").arg(m_chunkCountOverride));
        m_networkRetryTimer.setSingleShot(true);
        m_networkRetryTimer.start(300);
        return;
    }

    qCWarning(m_logCat) << getUid().toString() << "Parallel download failed, falling back to a single connection:" << m_url.toString();

    // 只降级一次：之后这个 Request 全程走单连接，不会在两条路之间来回跳
    m_parallelDisabled = true;
    m_parallelTried = true;
    m_parallel = false;
    m_chunkFailed = false;
    m_state = State::Running;
    m_stalled = false;
    m_url = m_retryBaseUrl;
    m_redirectCount = 0;
    m_errorResponse.clear();
    setProgress(0, 0);
    setStatus(tr("分段下载失败，改为单连接重试"));

    // 现在还在某个 QNetworkReply 的信号里，交给事件循环再重开
    m_networkRetryTimer.setSingleShot(true);
    m_networkRetryTimer.start(qMax(0, retryDelayMs));
}

void Request::abortParallel()
{
    m_parallel = false;
    for (auto& chunk : m_chunks)
        chunk.active = false;
    m_lastChunkReply = nullptr;
    for (auto& reply : m_chunkReplies) {
        if (reply) {
            disconnect(reply.get(), nullptr, this, nullptr);
            reply->abort();
        }
    }
    releaseAllParallelSlots();
    if (m_sink)
        m_sink->abort();
}

void Request::downloadFinished()
{
    m_idleTimer.stop();
    m_speedTimer.stop();
    // currently waiting for retry
    if (m_retryTimer.isActive()) {
        return;
    }

    // 分段模式下所有数据都走分片回调，主 reply 在切分时就被丢掉了
    if (m_parallel)
        return;

    // handle HTTP redirection first
    if (handleRedirect()) {
        qCDebug(m_logCat) << getUid().toString() << "Request redirected:" << m_url.toString();
        return;
    }

    // if the download failed before this point ...
    if (m_state == State::Succeeded)  // pretend to succeed so we continue processing :)
    {
        qCDebug(m_logCat) << getUid().toString() << "Request failed but we are allowed to proceed:" << m_url.toString();
        m_sink->abort();
        emit succeeded();
        emit finished();
        return;
    }
    if (m_state == State::Failed) {
        // handleAutoRetry() 在 429 超限时已经在 downloadError() 里调用过 emitFailed()，
        // 这里不可重复发射 failed/finished 终态信号
        if (m_rateLimitFailed)
            return;
        if (tryNetworkRetry(m_reply->error()))
            return;
        qCDebug(m_logCat) << getUid().toString() << "Request failed in previous step:" << m_url.toString();
        // 半截文件留着：NetJob 还会重试这个 Request，下一轮能接着下（06 §36）；
        // 但若收到 HTTP >= 400 错误响应，不可保留可能被错误正文污染的 .part
        if (!m_sink->supportsResume() || replyStatusCode() >= 400)
            m_sink->abort();
        // 给用户一句能行动的话：Qt 把传输超时报成 "Operation canceled"，
        // 和"用户点了中止"长得一模一样，直接抛出去没人看得懂（06 §30）。
        if (m_stalled) {
            m_failReason = tr("网络停滞：长时间收不到数据（已重试 %1 次）").arg(m_networkRetryCount);
        } else {
            m_failReason = m_reply->errorString();
        }
        emit failed(m_failReason);
        emit finished();
        return;
    }
    if (m_state == State::AbortedByUser) {
        qCDebug(m_logCat) << getUid().toString() << "Request aborted in previous step:" << m_url.toString();
        m_sink->abort();
        emit aborted();
        emit finished();
        return;
    }

    // make sure we got all the remaining data, if any
    auto data = m_reply->readAll();
    if (!data.isEmpty()) {
        qCDebug(m_logCat) << getUid().toString() << "Writing extra" << data.size() << "bytes";
        auto result = m_sink->write(data);
        if (!result) {
            qCDebug(m_logCat) << getUid().toString() << "Request failed to write:" << m_url.toString();
            m_sink->abort();
            emitFailed(result.error());
            return;
        }
    }

    // otherwise, finalize the whole graph
    auto result = m_sink->finalize(*m_reply);
    if (!result) {
        qCDebug(m_logCat) << getUid().toString() << "Request failed to finalize:" << m_url.toString();
        m_sink->abort();
        emitFailed(result.error());
        return;
    }

    qCDebug(m_logCat) << getUid().toString() << "Request succeeded:" << m_url.toString();
    emitSucceeded();
}

void Request::onFirstResponse()
{
    // 服务器至少回了响应头 —— 空闲看门狗**不撤**，只重新起表：
    // "有响应头、但 body 一直不来" 是最容易挂死的形态（06 §39）。
    m_gotAnyResponse = true;
    armIdleTimer();
}

void Request::downloadReadyRead()
{
    if (m_state == State::Running) {
        m_gotAnyResponse = true;
        armIdleTimer();

        // 带了 Range 却收到 200：服务器把整份内容塞回来了，继续往后 append 会得到一个
        // 前面重复、长度翻倍的文件。丢掉半截、从 0 重写（06 §36）。
        if (!m_resumeChecked) {
            m_resumeChecked = true;
            if (m_sink->requestedRange() && replyStatusCode() == 200) {
                qCWarning(m_logCat) << getUid().toString() << "Server ignored the Range header, restarting from zero:" << m_url.toString();
                m_sink->restartFromZero();
                m_resumeOffset = 0;
            }
        }

        auto data = m_reply->readAll();
        const int statusCode = replyStatusCode();
        // 3xx 重定向响应体（如 CDN 返回的 HTML 提示页）绝不可写入 FileSink 污染续传偏移
        if (statusCode >= 300 && statusCode < 400)
            return;
        if (statusCode >= 400) {
            static constexpr qsizetype kMaxErrorResponseBytes = 64 * 1024;
            if (m_errorResponse.size() < kMaxErrorResponseBytes) {
                m_errorResponse.append(data.left(kMaxErrorResponseBytes - m_errorResponse.size()));
            }
            if (m_sink->supportsResume())
                return;
        }
        auto result = m_sink->write(data);
        if (!result) {
            m_state = Task::State::Failed;
            m_failReason = result.error();
            qCCritical(m_logCat) << getUid().toString() << "Failed to process response chunk:" << m_failReason;
        }
        // qDebug() << "Request" << m_url.toString() << "gained" << data.size() << "bytes";
    } else {
        qCCritical(m_logCat) << getUid().toString() << "Cannot write download data! illegal status" << m_status;
    }
}

auto Request::abort() -> bool
{
    ++m_generation;
    m_retryTimer.stop();
    m_networkRetryTimer.stop();
    m_idleTimer.stop();
    m_speedTimer.stop();
    abortParallel();
    m_state = State::AbortedByUser;
    if (m_reply && !m_reply->isFinished()) {
        disconnect(m_reply.get(), &QNetworkReply::errorOccurred, this, nullptr);
        disconnect(m_reply.get(), &QNetworkReply::readyRead, this, nullptr);
        disconnect(m_reply.get(), &QNetworkReply::metaDataChanged, this, nullptr);
        disconnect(m_reply.get(), &QNetworkReply::downloadProgress, this, nullptr);
        disconnect(m_reply.get(), &QNetworkReply::uploadProgress, this, nullptr);
        disconnect(m_reply.get(), &QNetworkReply::sslErrors, this, nullptr);
        m_reply->abort();
    } else {
        emit aborted();
        emit finished();
    }
    return true;
}

int Request::replyStatusCode() const
{
    return m_reply ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : -1;
}

QNetworkReply::NetworkError Request::error() const
{
    return m_reply ? m_reply->error() : QNetworkReply::NoError;
}

QUrl Request::url() const
{
    return m_url;
}

QString Request::errorString() const
{
    return m_reply ? m_reply->errorString() : "";
}

void Request::enableAutoRetry(bool enable)
{
    if (enable) {
        m_options |= Option::AutoRetry;
    } else {
        m_options &= ~static_cast<std::uint8_t>(Option::AutoRetry);
    }
}

QNetworkReply* Request::getReply(QNetworkRequest& request)
{
    if (m_httpMethod == HttpMethod::Get) {
        Q_ASSERT(std::holds_alternative<std::monostate>(m_postData));
        return m_network->get(request);
    }
    const bool isPost = (m_httpMethod == HttpMethod::Post);
    return std::visit(
        [this, &request, isPost](const auto& data) -> QNetworkReply* {
            using T = std::remove_cvref_t<decltype(data)>;
            const auto verb = m_httpMethod.toString().toUtf8();
            if constexpr (std::is_same_v<T, QByteArray>) {
                if (isPost && !request.hasRawHeader("Content-Type")) {
                    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
                }
                return m_network->sendCustomRequest(request, verb, data);
            } else if constexpr (std::is_same_v<T, ByteArrayFactory>) {
                if (isPost && !request.hasRawHeader("Content-Type")) {
                    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
                }
                auto body = data();
                if (!body) {
                    emitFailed(body.error());
                    return nullptr;
                }
                return m_network->sendCustomRequest(request, verb, body.value());

            } else if constexpr (std::is_same_v<T, std::monostate>) {
                return m_network->sendCustomRequest(request, verb);
            } else if constexpr (std::is_same_v<T, DeviceFactory>) {
                auto payload = data();
                if (!payload) {
                    emitFailed(payload.error());
                    return nullptr;
                }
                auto device = payload.value();
                if (device != nullptr) {
                    device->setParent(this);
                }
                return m_network->sendCustomRequest(request, verb, device);
            } else if constexpr (std::is_same_v<T, MultiPartFactory>) {
                auto payload = data();
                if (!payload) {
                    emitFailed(payload.error());
                    return nullptr;
                }
                auto multiPart = payload.value();
                if (multiPart != nullptr) {
                    multiPart->setParent(this);
                }
                return m_network->sendCustomRequest(request, verb, multiPart);
            }
        },
        m_postData);
}

#ifdef LAUNCHER_APPLICATION
auto Request::makeCached(const QUrl& url, MetaEntryPtr entry, Options options) -> Ptr
{
    auto dl = Ptr(new Request(url, options, (QString("CACHE:") + url.toString())));
    auto* md5Node = new ChecksumValidator(QCryptographicHash::Md5);
    auto* cachedNode = new MetaCacheSink(std::move(entry), md5Node, options.testFlag(Option::MakeEternal));
    dl->m_sink.reset(cachedNode);
    return dl;
}
#endif

auto Request::makeByteArray(const QUrl& url, QByteArray postData, Options options) -> std::pair<Ptr, QByteArray*>
{
    auto dl = Ptr(new Request(url, std::move(postData), options));

    auto sink = std::make_unique<ByteArraySink>();
    auto* response = sink->output();
    dl->m_sink = std::move(sink);

    return { dl, response };
}

auto Request::makeByteArray(const QUrl& url, Options options) -> std::pair<Ptr, QByteArray*>
{
    auto dl = Ptr(new Request(url, options));

    auto sink = std::make_unique<ByteArraySink>();
    auto* response = sink->output();
    dl->m_sink = std::move(sink);

    return { dl, response };
}

auto Request::makeFile(const QUrl& url, const QString& path, Options options) -> Ptr
{
    auto dl = Ptr(new Request(url, options, QString("FILE:") + url.toString()));
    dl->m_sink = std::make_unique<FileSink>(path);

    return dl;
}

auto Request::makeCustomRequest(const Spec& spec) -> Ptr
{
    return Ptr(new Request(spec));
}

}  // namespace Net
