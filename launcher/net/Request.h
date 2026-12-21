// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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

#pragma once

#include <QNetworkReply>
#include <QTimer>
#include <QUrl>
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <utility>
#include <variant>

#include "EnumWrapper.h"
#include "HeaderProxy.h"
#include "HttpMetaCache.h"
#include "QObjectPtr.h"
#include "Sink.h"
#include "Validator.h"
#include "tasks/Task.h"

class QIODevice;
class QHttpMultiPart;

namespace Net {

enum class HttpMethodValue : std::uint8_t {
    Get,
    Post,
    Put,
    Patch,
    Delete,
    Head,
    Options,
    Connect,
    Trace,
};
struct HttpMethod : EnumWrapper<HttpMethod, HttpMethodValue> {
    static constexpr auto invalid() { return Get; };
    static constexpr auto mapping()
    {
        return std::array{ std::pair{ Get, "GET" },         std::pair{ Post, "POST" },       std::pair{ Put, "PUT" },
                           std::pair{ Patch, "PATCH" },     std::pair{ Delete, "DELETE" },   std::pair{ Head, "HEAD" },
                           std::pair{ Options, "OPTIONS" }, std::pair{ Connect, "CONNECT" }, std::pair{ Trace, "TRACE" } };
    };
    using enum HttpMethodValue;
    using Base = EnumWrapper<HttpMethod, HttpMethodValue>;
    using Base::Base; /* inherit ctor */
};

class Request : public Task {
    Q_OBJECT
   public:
    using Ptr = shared_qobject_ptr<class Request>;
    enum class Option : std::uint8_t {
        NoOptions = 0,
        AcceptLocalFiles = 1,
        MakeEternal = 2,
        AutoRetry = 4,
        AddAPIHeaders = 8,
        /// 不要按「下载源」改写 URL —— 调用方已经自己算好了最终地址（设置页的连通性测试）
        NoSourceRewrite = 16,
        /// 不要做「连接失败 / 网络停滞自动重试」—— 调用方自己管重试节奏（设置页的连通性测试）
        NoAutoRetry = 32,
    };
    Q_DECLARE_FLAGS(Options, Option)

    using DeviceFactory = std::function<std::expected<QIODevice*, QString>()>;
    using MultiPartFactory = std::function<std::expected<QHttpMultiPart*, QString>()>;
    using ByteArrayFactory = std::function<std::expected<QByteArray, QString>()>;
    using PostData = std::variant<std::monostate, QByteArray, DeviceFactory, MultiPartFactory, ByteArrayFactory>;
    using LogCatFunc = const QLoggingCategory& (*)();

    struct Spec {
        HttpMethod method = HttpMethod::Get;
        QUrl url{};
        Request::PostData data;
        Options options = Option::NoOptions;
        QString name{};
    };

   public:
    /// 连接失败 / 网络停滞时的重试上限（总尝试次数 = 1 + MAX_NETWORK_RETRIES）
    static constexpr int MAX_NETWORK_RETRIES = 3;

    /**
     * 空闲看门狗的时间窗：**整个传输**上这么久没有一个字节就放弃这次尝试。
     *
     * 默认 20 秒；`PRISM_NET_IDLE_TIMEOUT_MS` 可以改（单测用它压到几百毫秒）。
     */
    static constexpr int IDLE_TIMEOUT_MS = 20000;

    /**
     * 重试退避的基数（毫秒）：第 n 次重试等 `BASE * n`。
     *
     * 默认 400（→ 400 / 800 / 1200，合计 2.4 秒）；`PRISM_NET_RETRY_BACKOFF_MS`
     * 可以改。单测把它压到几十毫秒：**真实退避在负载高的机器上会被拉长**，
     * 与固定 `QSignalSpy::wait(8000)` 的裕度只剩 3 倍，是偶发红灯的来源之一
     * （2026-12-04 整改 T3）。压缩之后裕度回到两个数量级。
     */
    static constexpr int RETRY_BACKOFF_MS = 400;

    /**
     * 已经因为"停滞/龟速"放弃过一次连接之后，空闲窗口缩到这个值（10 秒）。
     *
     * 20 秒是给"第一次、还不知道对面好不好"留的余量；而同一份文件已经被掐过一次，
     * 说明这条线路上 0 字节是常态 —— 再等 20 秒纯属干等（2026-11-21：`fsb-interop`
     * 这类小 jar 在 Modrinth CDN 上反复 0 字节，界面上就是"卡住"）。
     */
    static constexpr int IDLE_TIMEOUT_AFTER_STALL_MS = 10000;

    /// 小于这个大小的文件不值得拆段（拆段的收益来自"每条连接被限速"，小文件本来就快）。
    ///
    /// 2026-11-21 由 4 MiB 降到 1 MiB：Modrinth CDN 对**每条连接**限速得厉害，
    /// 2.56 MiB 的 `fancymenu` 单向只有 29 KB/s（要 90 秒），拆 6 段 15 秒就能下完。
    /// 当年"1 MB 的库拆 8 段把连接数打到 190+"的问题，改由下面的 PARALLEL_MIN_CHUNK
    /// 解决：段数按体积算，1 MiB 只会拆 2 段，不是 8 段。
    static constexpr qint64 PARALLEL_MIN_SIZE = 1 << 20;
    /// 每段至少这么多字节：段数 = min(设置里的 DownloadChunks, 体积 / 这个值)。
    /// 这样 1 MiB 拆 2 段、2.56 MiB 拆 5 段、23 MB 才用满 8–16 段。
    static constexpr qint64 PARALLEL_MIN_CHUNK = 512 << 10;

    /**
     * 单个文件拆成几个并发 Range 请求。
     *
     * 这条线路上**每条连接**被限速在 60 KB/s 左右：实测同一文件 1 条 60 KB/s、
     * 8 条 487 KB/s、32 条 1.19 MB/s。PCL2 默认 63+1 条线程、HMCL 同时下 64 个文件，
     * 快的原因就是这个。Atlas 取 8 作为默认（够拿到 8 倍，又不至于把路由器打爆），
     * 设置项 `DownloadChunks` 可改，0/1 表示关闭分段。
     */
    static int parallelChunks();

    /// 把 total 字节切成 count 段，返回 [start, end]（含端点）。纯函数，单测直接钉住。
    static auto splitChunks(qint64 total, int count) -> QList<QPair<qint64, qint64>>;

    /**
     * 这个体积的文件该拆几段？`wanted` 是设置里的 `DownloadChunks`（或降级后剩下的段数）。
     *
     * 返回 0 表示"不拆"：太小（< PARALLEL_MIN_SIZE）、或者只够 1 段。
     * 纯函数，单测钉住"2.56 MiB 的模组也要拆"和"1 MiB 的库只拆 2 段"这两条。
     */
    static auto chunkCountFor(qint64 total, int wanted) -> int;

    /**
     * 这个 host 在**本次进程**里最多还该拆几段（0 = 没有记录，照常按设置来）。
     *
     * 有些 CDN 会按 IP 限制并发：满段数拆过去被掐掉几条，降级到一半就通了。以前每个
     * Request 都从设置里的满段数重新试 —— 一次任务几十个文件，等于每个文件都要先撞一次墙
     * （[04 P2 #23](04-进度与待办.md)）。所以把"降级之后真的用了几段"按 host 记下来，
     * 下次同 host 直接从这个数起步。
     *
     * 值只会**变小**：一条线路上限就那么多，成功一次不代表满段数可用。重启进程即清空，
     * 不写盘 —— 换了网络环境（热点 → 宽带）应当重新试满。
     */
    static int hostChunkCap(const QString& host);
    /// 比现有值更小时才写入；`host` 为空或 `chunks < 2` 则忽略
    static void lowerHostChunkCap(const QString& host, int chunks);
    /// 单测用：清空记忆
    static void clearHostChunkCaps();

    /// 同一 host 触发自动降级后的冷却时间（毫秒）：避免多文件并发时单次网络抖动把上限一秒砸穿到 2
    static constexpr qint64 HOST_CAP_DOWNGRADE_COOLDOWN_MS = 10000;
    /// 同一 host 降级后至少冷却这么久且连续成功达到阈值，才开始逐步恢复上限（AIMD）
    static constexpr qint64 HOST_CAP_RECOVERY_COOLDOWN_MS = 15000;
    /// 连续多少次达到当前上限的分段下载成功后，尝试提高该 host 的分段上限
    static constexpr int HOST_CAP_RECOVERY_SUCCESSES = 4;
    /// 同一 host 全局并行分片槽位默认预算（环境变量 `PRISM_HOST_MAX_SLOTS` 可覆盖）
    static constexpr int HOST_MAX_PARALLEL_SLOTS = 48;
    /// 已进入分段模式的单文件保底并发槽位，避免多文件并行时饿死
    static constexpr int MIN_GUARANTEED_SLOTS_PER_REQUEST = 2;
    /// 首个分段文件启动时的初始突发槽位上限，避免抢先到达的单文件一口气吃光整池预算
    static constexpr int INITIAL_PARALLEL_BURST = 4;
    /// 初始突发后尝试扩容的延迟（毫秒）：给同批并发文件留出到达响应头的窗口，单文件场景仍能快速拉满
    static constexpr int PARALLEL_RAMP_DELAY_MS = 150;

    /// 纯函数：在多文件共享同一 host 预算时，计算单文件公平并发槽位上限（向上取整，不低于保底槽位）
    static auto fairSlotCapForRequest(int budget, int activeRequests) -> int;

    /// 纯函数：此次分段失败是否应当拉低该 host 的全局分段上限（防止小文件因体积上限只开了 2–4 段而污染大文件）
    static auto shouldLowerHostCap(int usedChunks, int wantedChunks, int currentCap) -> bool;
    /// 记录分段失败：通过防污染与冷却检查后才下调 host 上限（`nowMs < 0` 时使用单调时钟）
    static void recordHostParallelFailure(const QString& host, int usedChunks, int wantedChunks, qint64 nowMs = -1);
    /// 记录分段成功：达到当前上限且满足冷却与连续成功次数后，按 AIMD 逐步恢复 host 上限
    static void recordHostParallelSuccess(const QString& host, int usedChunks, int maxWanted, qint64 nowMs = -1);
    /// 查询某 host 当前活跃的并行分片槽位数（供单测核验无槽位泄漏）
    static auto hostActiveParallelSlots(const QString& host) -> int;

    /**
     * 这个网络错误值得再试一次吗？
     *
     * 只认连接层面没谈成的错误：BMCLAPI 会 302 到随机节点，个别节点不可达（实测单次
     * 成功率仅 30–50%），换一次 302 就可能落到好节点上；官方 CDN 在弱网下也会
     * `Connection closed`。反过来，只要服务器给出过 4xx/5xx 状态码，就说明对面答了话 ——
     * 那是内容问题，重试不解决。
     *
     * 纯函数、不碰成员：判定表是这段逻辑最容易写错的地方，单测直接钉住。
     */
    static auto isRetryableNetworkError(QNetworkReply::NetworkError error, int httpStatus) -> bool;

    /**
     * 镜像的节点抽完签还是烂签时，要不要给官方源一次机会？
     *
     * 用户选镜像的初衷是"快"，不是"宁可不下载"；而镜像的 302 目标是随机的，
     * 弱网下抽到不可达节点的概率很高（实测这条线路上 8 个节点里 6 个被 TLS 重置）。
     * 判定条件写成纯函数，方便单测钉住"不会来回绕圈"。
     */
    static auto shouldFallBackToOfficial(const QUrl& retryBase, const QUrl& official, bool alreadyFellBack) -> bool;

    /**
     * 镜像返回 404（例如 MCIM 尚未缓存新发布的模组）或 5xx（节点/上游异常）时，
     * 应当立即回落官方源，无需把镜像重试预算浪费在确定性失败上。
     */
    static auto shouldFallBackOnMirrorHttpError(int httpStatus) -> bool;

#if defined(LAUNCHER_APPLICATION)
    static auto makeCached(const QUrl& url, MetaEntryPtr entry, Options options = Option::NoOptions) -> Request::Ptr;
#endif

    /**
     * Creates a request downloading to the returned QByteArray,.
     * The QByteArray will live as long as the Download object.
     */
    static auto makeByteArray(const QUrl& url, Options options = Option::NoOptions) -> std::pair<Request::Ptr, QByteArray*>;
    static auto makeByteArray(const QUrl& url, QByteArray postData, Options options = Option::NoOptions)
        -> std::pair<Request::Ptr, QByteArray*>;
    static auto makeFile(const QUrl& url, const QString& path, Options options = Option::NoOptions) -> Request::Ptr;
    static auto makeCustomRequest(const Spec& spec) -> Request::Ptr;

   public:
    ~Request() override;
    void addValidator(Validator* v);
    auto abort() -> bool override;
    auto canAbort() const -> bool override { return true; }

    void setNetwork(QNetworkAccessManager* network)
    {
        m_network = network;
        m_callerNetwork = network;
    }
    void addHeaderProxy(std::unique_ptr<Net::HeaderProxy> proxy) { m_headerProxies.push_back(std::move(proxy)); }
    void setSink(std::unique_ptr<Sink> sink) { m_sink = std::move(sink); }
    void setLogCat(LogCatFunc logCat) { m_logCat = logCat; }

    // automatically handle HTTP 429 Too Many Requests errors and retry
    void enableAutoRetry(bool enable);

    QUrl url() const;
    void setUrl(QUrl url) { m_url = std::move(url); }
    int replyStatusCode() const;
    QNetworkReply::NetworkError error() const;
    QString errorString() const;

    /// 调用方已知的文件预期大小（字节，0 = 未知）：供 NetJob 大文件优先调度使用
    void setExpectedSize(qint64 bytes) { m_expectedSize = bytes; }
    auto expectedSize() const -> qint64 { return m_expectedSize; }

    /// 当前这次尝试是不是走的分段并发（给下载面板显示"N 段"用）
    auto isParallel() const -> bool { return m_parallel; }
    /// 当前活跃并发段数（分段模式优先报实际并发槽位，非分段时为 0）
    auto chunkCount() const -> int { return m_parallel ? (m_heldHostSlots > 0 ? m_heldHostSlots : m_chunks.size()) : m_chunks.size(); }

    // ---- 给下载面板看的"为什么不动" ----
    /// 是否正在等下一次重试（两次尝试之间的 400ms–1.2s 空窗）
    auto isWaitingRetry() const -> bool { return m_networkRetryTimer.isActive(); }
    /// 这份文件已经因为网络原因重试了几次（0 表示没重试过）
    auto networkRetryCount() const -> int { return m_networkRetryCount; }
    /// 重试预算上限（面板显示 "2/3" 用）
    static constexpr int maxNetworkRetries() { return MAX_NETWORK_RETRIES; }
    /// 上一次失败是"完全没数据"（而不是连接被重置/4xx）
    auto lastFailureWasStall() const -> bool { return m_lastStall; }

   private:
    auto handleRedirect() -> bool;
    void handleAutoRetry(int64_t delay);
    /**
     * 连接失败 / 网络停滞时回到**本轮请求的起点**再试一次。
     *
     * 对镜像来说起点就是入口（302 之前的地址）：接着打刚失败的那个节点等于确定性失败，
     * 回入口才会重新挑节点。对官方源来说起点就是原地址，换一次 DNS/边缘 IP 往往就好了。
     *
     * 返回 true 表示已经排好重试（调用方不要再走失败分支）。重试前会 abort sink，
     * 把上一轮写了半截的数据丢掉 —— 安全性见 FileSink::init() 的注释与单测。
     */
    auto tryNetworkRetry(QNetworkReply::NetworkError error) -> bool;

    // ---- 分段并发下载（大文件） ----
    struct Chunk {
        qint64 start = 0;
        qint64 end = 0;  // 含端点
        qint64 received = 0;
        int attempts = 0;
        /// 上一次重试时的 received：用来判断这一片是不是"试了但一个字节都没进来"
        qint64 lastAttemptReceived = 0;
        int zeroProgress = 0;
        bool started = false;
        bool active = false;
        bool done = false;
        /// 上一个吞吐窗口结束时的 received：分片版的"龟速"判定（见 checkChunkSpeed）
        qint64 lastSpeedBytes = 0;
        int slowTicks = 0;
        /// 已经因为"太慢"换过几次连接。上限 2 次：换来换去还是慢，说明整条线就慢，
        /// 再掐下去只会把 attempts 耗光、被整体降级成单连接（那要从 0 重下，更亏）。
        int slowReconnects = 0;
    };
    /// 单个分片最多试几次（网络抖一下不该拖垮整个文件；分片会从断点续，所以多试几次很便宜）
    static constexpr int MAX_CHUNK_ATTEMPTS = 6;
    /// 连续几次"一个字节都没收到"就放弃分片、退回单连接。
    ///
    /// 有的主机（实测 piston-data 的 client.jar）会对某一段持续不理人：每 60 秒传输超时一次、
    /// 重试还是同一个偏移、依旧零字节。硬试满 6 次就是 6 分钟白等，所以要早点认输。
    ///
    /// 2 → 3（2026-11-06）：`libraries.minecraft.net` 在并发连接多时会**随机关掉**一两条，
    /// 被掐的那一片两次都从头开始就是"零进展"，整个文件于是被降级成单连接 ——
    /// 一个 23 MB 的 jar 从 12 条连接退回 1 条、爬了十几分钟（06 §43）。多给一次机会。
    static constexpr int MAX_ZERO_PROGRESS_ATTEMPTS = 3;
    /**
     * 分片失败后先用更少的段数再试一次，才退回单连接。
     *
     * 对面按 IP 限并发是常态（同一个文件 12 条连接能被掐掉两条），但这不代表它不支持
     * Range —— 降到一半往往就稳了，而单连接在这条线路上只有 10–25 KB/s。
     */
    static constexpr int MAX_PARALLEL_RETRIES = 1;
    /// 本轮实际使用的段数（0 = 用设置里的 DownloadChunks）
    int m_chunkCountOverride = 0;
    int m_parallelRetries = 0;
    qint64 chunkExpected() const { return m_totalBytes; }
    void tryStartParallel();
    void launchPendingChunks(int maxToLaunch = -1);
    auto hasPendingChunks() const -> bool;
    auto remainingParallelBytes() const -> qint64;
    void releaseOneParallelSlot(bool notifyOthers);
    void releaseAllParallelSlots();
    /// 按偏移写（分段模式）。sink 不是 FileSink 时退回顺序写。
    Result<> writeAtOffset(qint64 offset, const QByteArray& data);
    void startChunk(int index);
    auto makeRangeRequest(qint64 start, qint64 end) -> QNetworkRequest;
    void onChunkReadyRead(int index, QNetworkReply* reply);
    void onChunkFinished(int index, QNetworkReply* reply);
    void onChunkError(int index, QNetworkReply* reply, QNetworkReply::NetworkError error);
    void retryChunk(int index);
    void updateParallelProgress();
    auto allChunksDone() const -> bool;
    auto maybeFinishParallel() -> bool;
    void failParallelAndFallBack(int retryDelayMs = 300);
    void abortParallel();

    virtual QNetworkReply* getReply(QNetworkRequest&);

    /**
     * 单个分片的出口（每条 Range 一次）。
     *
     * 与 `getReply` 分开：单连接那条要处理重定向与换源，分片这条只发一条带 Range 的
     * 裸请求。抽成虚函数是为了让单测能塞假 reply，把「某片失败 → 从断点重试」这条
     * 链路真跑一遍，而不是只测纯函数（[04 P2 #25](04-进度与待办.md)）。
     */
    virtual QNetworkReply* getChunkReply(QNetworkAccessManager* network, const QNetworkRequest& request);

   protected slots:
    void onProgress(qint64 bytesReceived, qint64 bytesTotal);
    void downloadError(QNetworkReply::NetworkError error);
    void sslErrors(const QList<QSslError>& errors);
    void downloadFinished();
    void downloadReadyRead();
    void executeTask() override;

   protected:
    // ToDo: Remove this constructor and use the Spec constructor instead. This is a temporary workaround to avoid breaking existing code.
    explicit Request();
    explicit Request(const QUrl& url, Options options = Option::NoOptions, const QString& name = QString());
    Request(const QUrl& url, QByteArray postData, Options options);
    explicit Request(const Spec& spec);

    std::unique_ptr<Sink> m_sink;
    Options m_options;

    LogCatFunc m_logCat = nullptr;

    std::chrono::time_point<std::chrono::steady_clock> m_lastProgressTime;
    qint64 m_lastProgressBytes = 0;

    QNetworkAccessManager* m_network = nullptr;
    /// 调用方显式传入的 QNAM：镜像回落官方源时恢复使用，避免滞留在无代理 directNetwork()
    QNetworkAccessManager* m_callerNetwork = nullptr;

    /// the network reply
    std::unique_ptr<QNetworkReply> m_reply;
    QByteArray m_errorResponse;

    /// source URL
    QUrl m_url;
    std::vector<std::unique_ptr<Net::HeaderProxy>> m_headerProxies;

    int m_retryCount = 0;
    bool m_rateLimitFailed = false;
    QTimer m_retryTimer;

    /// 本轮请求的起点（302 之前的地址）。重试必须回到这里，镜像才会重新挑节点
    QUrl m_retryBaseUrl;
    /// 改写之前用户真正想要的地址。镜像彻底不可用时用它回落（见 tryNetworkRetry）
    QUrl m_officialUrl;
    bool m_fellBackToOfficial = false;
    int m_networkRetryCount = 0;
    QTimer m_networkRetryTimer;
    /// 本轮是不是被 Qt 的传输超时掐掉的（`RequestTimeout` 到期 → OperationCanceledError）。
    /// 这不是用户取消，必须和"用户点了中止"区分开，否则慢盘上的大文件永远装不完。
    bool m_stalled = false;
    /// 上一轮重试的原因是不是"停滞"：m_stalled 在重试前会被清掉，
    /// 但状态文案和下载面板都要知道"这次是没数据"，所以单独记一份。
    bool m_lastStall = false;

    /// 这一轮从第几个字节开始写（断点续传时的前缀长度，用来把进度补回去）
    qint64 m_resumeOffset = 0;

    /**
     * "一个字节都没进来"的看门狗 —— **覆盖整个传输过程，不只看响应头**。
     *
     * 官方域（尤其 piston-meta）有时既不回包、也不断开：传输超时要等满
     * `RequestTimeout`（默认 60 秒）才触发，一个 20 KB 的版本 json 也要干等一分钟（06 §37）。
     *
     * 但只盯"响应头"是不够的：2026-11-05 那份日志里，1.10.2 的 client.jar 在**收到 200 之后**
     * 整整 3542 秒没有任何字节日志，Qt 的传输超时没有触发、我们的看门狗早在 `onFirstResponse`
     * 里停了 —— 请求就这么永久挂着（06 §39）。所以改成：
     * 建好 reply 就起表，**每收到一次数据就重新起表**，20 秒一个字节都没有就放弃这次尝试。
     * 分片模式下由任一分片的数据续命，整条传输都死了才会触发（随后各片各自续传重连）。
     */
    QTimer m_idleTimer;
    /// 当前生效的空闲窗口（可能被 RequestTimeout 或环境变量压低，日志里要打真实值）
    int m_idleTimeoutMs = IDLE_TIMEOUT_MS;
    /// 收到过响应头（只影响日志措辞：区分"连响应都没有"与"有响应但不动了"）
    bool m_gotAnyResponse = false;
    /// 起/重置空闲看门狗（数据一到就调用）
    void armIdleTimer();

    /**
     * "在爬"的看门狗：服务器回包了、也一直在给数据，但只有 20 KB/s。
     *
     * 传输超时只认"完全没数据"，对这种龟速毫无办法 —— 实测一个 17.5 MB 的 client.jar
     * 以 ~20 KB/s 爬了 278 秒才被服务器关掉，界面看起来就是卡死（06 §38）。
     * 这里按"每 10 秒收了多少字节"判定，连续两个窗口低于阈值就放弃这次尝试
     * （有断点续传，换一条连接重试几乎不亏）。
     *
     * 2026-11-05 补：**分片模式以前完全没被这层覆盖**（`m_parallel` 直接 return），而这恰恰是
     * 症状最重的地方 —— 12 条连接每条 13 KB/s，25 MB 的文件爬了 152 秒、日志里一行都没有，
     * 既不算失败也没人管（06 §39）。现在分片按片统计，慢片直接 abort 后**从断点续**。
     */
    static constexpr int SPEED_WINDOW_MS = 10000;
    static constexpr qint64 MIN_SPEED_BYTES_PER_WINDOW = 150 * 1024;  // ≈15 KB/s
    static constexpr int MAX_SLOW_ABORTS = 3;
    QTimer m_speedTimer;
    /// 本次尝试收到的字节（来自 downloadProgress，不含续传前缀）
    qint64 m_bytesThisAttempt = 0;
    qint64 m_lastSpeedBytes = 0;
    int m_slowTicks = 0;
    int m_slowAborts = 0;
    /// 分片模式的吞吐检查：慢到离谱的片换连接（从断点续，不丢已下载的字节）
    void checkChunkSpeed();
    /// 同一片最多因"慢"换几次连接（超过就认了，让它慢慢下完）
    static constexpr int MAX_SLOW_RECONNECTS = 2;

    /// 服务端回了 416（Range 越界）：说明 .part 已经不小于文件长度，必须丢掉重来
    bool m_rangeOutOfBounds = false;
    /// 已经因为"官方不行"回落到镜像了（防止在官方/镜像之间来回绕）
    bool m_fellBackToMirror = false;
    void onFirstResponse();
    /// 只检查一次"服务器到底认不认 Range"
    bool m_resumeChecked = false;

    // ---- 分段并发下载 ----
    qint64 m_expectedSize = 0;
    bool m_parallel = false;
    bool m_parallelTried = false;
    bool m_parallelDisabled = false;
    bool m_chunkFailed = false;
    qint64 m_totalBytes = 0;
    int m_parallelWanted = 0;
    int m_heldHostSlots = 0;
    int m_peakActiveChunks = 0;
    QString m_parallelHost;
    QList<Chunk> m_chunks;
    std::vector<std::unique_ptr<QNetworkReply>> m_chunkReplies;
    /// 最近一个完成的分片 reply（finalize 需要它读状态码/缓存头）
    QNetworkReply* m_lastChunkReply = nullptr;
    /// 供分片请求复用：UA 与超时在 executeTask 里算好，避免重复那段 #ifdef
    QString m_userAgent;
    int m_transferTimeoutMs = 0;

    int m_redirectCount = 0;
    quint64 m_generation = 0;

    HttpMethod m_httpMethod = HttpMethod::Get;
    PostData m_postData;
};

}  // namespace Net

Q_DECLARE_OPERATORS_FOR_FLAGS(Net::Request::Options)
