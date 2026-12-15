// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - Minecraft launcher fork with a map-first workflow
 *  Copyright (C) 2026 Atlas contributors
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful, but
 *  WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * 镜像换节点重试的两半：**判不判**（错误分类）与**敢不敢**（写了一半的文件怎么处理）。
 *
 * 后者是这次改动真正的风险点，也是文档里一直挂着"验证前不动网络层"的原因：
 * 连接错误往往发生在写了几百 KB 之后，如果重入 init() 是 append 语义，重试会拼出一个
 * 校验不过的坏 jar，而且看起来像"镜像给了坏文件"。这里用真实的 FileSink + QSaveFile
 * 把三种时序钉死：重入 init、abort 后重来、失败不碰目标文件。
 */

#include <QFile>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <algorithm>
#include <cstring>

#include "net/ByteArraySink.h"
#include "net/ChecksumValidator.h"
#include "net/FileSink.h"
#include "net/NetJob.h"
#include "net/Request.h"

namespace {

/// 只为 finalize() 提供状态码的最小 QNetworkReply
class StubReply : public QNetworkReply {
   public:
    explicit StubReply(int statusCode, QObject* parent = nullptr) : QNetworkReply(parent)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, statusCode);
        open(QIODevice::ReadOnly);
    }

    void abort() override {}
    auto readData(char*, qint64) -> qint64 override { return -1; }

    /// 206 的长度校验要靠它：FileSink 用 Content-Length 判断"这一段收全了没"
    void setContentLength(qint64 length) { setHeader(QNetworkRequest::ContentLengthHeader, length); }
};

auto readAll(const QString& path) -> QByteArray
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

void writeFile(const QString& path, const QByteArray& data)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(data);
    file.close();
}

/**
 * 假 reply：可以在"给一个 302"、"连接被重置"、"正常给数据"三种表现之间选一种。
 *
 * 信号要等 Request 把 errorOccurred / finished 连上之后再发，所以统一走事件循环。
 */
class FakeReply : public QNetworkReply {
   public:
    enum class Mode { Redirect, Fail, Stall, Ok };

    FakeReply(Mode mode, QByteArray payload = {}, QByteArray location = {}, QObject* parent = nullptr)
        : QNetworkReply(parent), m_mode(mode), m_payload(std::move(payload))
    {
        // 只有在"要跳转"这一种模式下才带 Location —— handleRedirect 只认这个头，
        // 顺手带上的话，一次连接失败会被当成无限重定向。
        if (mode == Mode::Redirect) {
            setRawHeader("Location", location);
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 302);
        } else if (mode == Mode::Ok)
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
        open(QIODevice::ReadOnly);
    }

    void abort() override {}

    void kick()
    {
        QTimer::singleShot(0, this, [this] {
            switch (m_mode) {
                case Mode::Redirect:
                    break;
                case Mode::Fail:
                    setError(QNetworkReply::RemoteHostClosedError, "connection closed");
                    emit errorOccurred(QNetworkReply::RemoteHostClosedError);
                    break;
                case Mode::Stall:
                    // Qt 的传输超时到期时就是这么干的：abort 掉 reply，报 OperationCanceledError
                    setError(QNetworkReply::OperationCanceledError, "Operation canceled");
                    emit errorOccurred(QNetworkReply::OperationCanceledError);
                    break;
                case Mode::Ok:
                    emit readyRead();
                    break;
            }
            emit finished();
        });
    }

   protected:
    auto readData(char* data, qint64 maxSize) -> qint64 override
    {
        const qint64 left = m_payload.size() - m_offset;
        if (left <= 0)
            return -1;
        const qint64 n = std::min(maxSize, left);
        memcpy(data, m_payload.constData() + m_offset, static_cast<size_t>(n));
        m_offset += n;
        return n;
    }

   private:
    Mode m_mode;
    QByteArray m_payload;
    qint64 m_offset = 0;
};

/// 按脚本应答的 Request：记录每一次实际打出去的地址
class ScriptedRequest : public Net::Request {
   public:
    ScriptedRequest(const QUrl& url,
                    QList<QPair<FakeReply::Mode, QByteArray>> script,
                    Net::Request::Options options = Net::Request::Option::NoSourceRewrite)
        : Net::Request(url, options), m_script(std::move(script))
    {
        auto sink = std::make_unique<Net::ByteArraySink>();
        m_output = sink->output();
        setSink(std::move(sink));
        // 官方地址不会走 directNetwork()，得自己给一个（getReply 被覆写，实际不会用到它）。
        // 单测里没有 Application，不设的话 Request 会以 "No network manager" 失败。
        setNetwork(&m_network);
    }

    QList<QUrl> requestedUrls;
    QByteArray* output() { return m_output; }

   protected:
    auto getReply(QNetworkRequest& request) -> QNetworkReply* override
    {
        requestedUrls.append(request.url());
        const int index = std::min<int>(requestedUrls.size() - 1, m_script.size() - 1);
        const auto [mode, payload] = m_script.at(index);
        // 302 的目标固定指向一个"不可达节点"的地址，用来验证重试是否回到入口
        auto* reply = new FakeReply(mode, payload, QByteArray("https://node-7.example.invalid/file.jar"));
        reply->kick();
        return reply;
    }

   private:
    QList<QPair<FakeReply::Mode, QByteArray>> m_script;
    QByteArray* m_output = nullptr;
    QNetworkAccessManager m_network;
};

/// 走真实 QNAM 的 Request：本地"黑洞服务"要的是真实 HTTP 栈，不能像 ScriptedRequest 那样覆写 getReply
class RealNetworkRequest : public Net::Request {
   public:
    RealNetworkRequest(const QUrl& url, Options options) : Net::Request(url, options)
    {
        auto sink = std::make_unique<Net::ByteArraySink>();
        m_output = sink->output();
        setSink(std::move(sink));
        // QNAM 必须是 Request 的子对象（不是成员）：真实的 reply 以 QNAM 为 parent，
        // 如果 QNAM 先于 m_reply 析构，reply 会被删两次（成员析构顺序会踩到这一点）。
        setNetwork(new QNetworkAccessManager(this));
    }

    QByteArray* output() { return m_output; }

   private:
    QByteArray* m_output = nullptr;
};

/// 临时改环境变量（用例结束后一定要还原，否则会污染后面的用例）
struct ScopedEnv {
    ScopedEnv(const char* key, const QByteArray& value) : m_key(key) { qputenv(key, value); }
    ~ScopedEnv() { qunsetenv(m_key); }
    QByteArray m_key;
};

/**
 * 分片模式的假 reply：带状态码、Content-Length 与一段字节，可以选"这一次连接失败"。
 *
 * `kickHeaderOnly()` 只发 metaDataChanged：用来把 Request 推进分片模式，
 * 那条 200 连接随即被丢掉（真实链路里也是这样）。
 */
class RangedReply : public QNetworkReply {
   public:
    RangedReply(int status, QByteArray payload, bool fail, qint64 contentLength, QObject* parent = nullptr)
        : QNetworkReply(parent), m_payload(std::move(payload)), m_fail(fail)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (contentLength >= 0)
            setHeader(QNetworkRequest::ContentLengthHeader, contentLength);
        open(QIODevice::ReadOnly);
    }

    void kickHeaderOnly()
    {
        // 信号要等 Request 连上之后再发，所以统一走事件循环
        QTimer::singleShot(0, this, [this] { emit metaDataChanged(); });
    }

    void kick()
    {
        QTimer::singleShot(0, this, [this] {
            // 先给已经收到的字节：模拟"下到一半连接断了"，重试必须从断点续
            if (!m_payload.isEmpty())
                emit readyRead();
            if (m_fail) {
                setError(QNetworkReply::RemoteHostClosedError, "connection closed");
                emit errorOccurred(QNetworkReply::RemoteHostClosedError);
            }
            emit finished();
        });
    }

    void abort() override {}

   protected:
    auto readData(char* data, qint64 maxSize) -> qint64 override
    {
        const qint64 left = m_payload.size() - m_offset;
        if (left <= 0)
            return -1;
        const qint64 n = std::min(maxSize, left);
        memcpy(data, m_payload.constData() + m_offset, static_cast<size_t>(n));
        m_offset += n;
        return n;
    }

   private:
    QByteArray m_payload;
    qint64 m_offset = 0;
    bool m_fail = false;
};

/**
 * 走分片入口的测试 Request：头里给 200 + 全长，每条 Range 由 `getChunkReply` 应答。
 *
 * 这正是 `getChunkReply` 那个虚函数存在的理由 —— 没有它，分片的重试/降级只能靠
 * 真实网络探针，跑一次要几十秒且看运气（P2 #25）。
 */
class ChunkHarness : public Net::Request {
   public:
    ChunkHarness(const QUrl& url, QByteArray payload, int failChunks = 0)
        : Net::Request(url, Net::Request::Option::NoSourceRewrite), m_payload(std::move(payload)), m_failChunks(failChunks)
    {
        setNetwork(&m_network);
    }

    int chunkRequests = 0;
    QList<QPair<qint64, qint64>> requestedRanges;

   protected:
    auto getReply(QNetworkRequest&) -> QNetworkReply* override
    {
        auto* reply = new RangedReply(200, {}, false, m_payload.size());
        reply->kickHeaderOnly();
        return reply;
    }

    auto getChunkReply(QNetworkAccessManager*, const QNetworkRequest& request) -> QNetworkReply* override
    {
        ++chunkRequests;

        const auto range = parseRange(request.rawHeader("Range"));
        requestedRanges.append(range);
        const qint64 start = range.first;
        const qint64 end = range.second;
        if (start < 0 || end < start || end >= m_payload.size())
            return new RangedReply(416, {}, true, 0);

        const qint64 length = end - start + 1;
        if (m_failChunks > 0) {
            --m_failChunks;
            // 连接断了：状态码仍是 206（对面确实答过 Range），先给半片再从断点重试
            auto* failed = new RangedReply(206, m_payload.mid(static_cast<int>(start), static_cast<int>(length / 2)), true,
                                           length);
            failed->kick();
            return failed;
        }

        auto* reply = new RangedReply(206, m_payload.mid(static_cast<int>(start), static_cast<int>(length)), false, length);
        reply->kick();
        return reply;
    }

   private:
    static auto parseRange(const QByteArray& header) -> QPair<qint64, qint64>
    {
        // bytes=<start>-<end>
        const QByteArray spec = header.mid(header.indexOf('=') + 1);
        const int dash = spec.indexOf('-');
        bool startOk = false;
        bool endOk = false;
        const qint64 start = spec.left(dash).toLongLong(&startOk);
        const qint64 end = spec.mid(dash + 1).toLongLong(&endOk);
        if (!startOk || !endOk)
            return { -1, -1 };
        return { start, end };
    }

    QByteArray m_payload;
    int m_failChunks = 0;
    QNetworkAccessManager m_network;
};

}  // namespace

class RequestRetryTest : public QObject {
    Q_OBJECT

   private slots:
    /**
     * 整套压掉"时间"这条不确定因素（整改 T3）。
     *
     * 真实退避是 400 / 800 / 1200 ms：在负载高的机器上定时器会被拉长，而每条用例的
     * `QSignalSpy::wait(8000)` 只留了 3 倍裕度 —— 这就是 `RequestRetry_test` 偶发红灯的
     * 根因。压到 20 ms 之后，退避总共只占几十毫秒，等待上限的裕度变成两个数量级；
     * 断言看的是"发了几次请求、回到哪个 URL"，与退避长短无关。
     */
    void initTestCase() { qputenv("PRISM_NET_RETRY_BACKOFF_MS", "20"); }

    void cleanupTestCase() { qunsetenv("PRISM_NET_RETRY_BACKOFF_MS"); }

    void retriesOnlyConnectionLevelErrors()
    {
        using Net::Request;
        // BMCLAPI 302 落到坏节点的三种典型症状
        QVERIFY(Request::isRetryableNetworkError(QNetworkReply::RemoteHostClosedError, -1));
        QVERIFY(Request::isRetryableNetworkError(QNetworkReply::ConnectionRefusedError, -1));
        QVERIFY(Request::isRetryableNetworkError(QNetworkReply::HostNotFoundError, -1));
        QVERIFY(Request::isRetryableNetworkError(QNetworkReply::TimeoutError, -1));
        // 下载到一半连接断了：状态码已经是 200，仍然值得换节点重来
        QVERIFY(Request::isRetryableNetworkError(QNetworkReply::RemoteHostClosedError, 200));

        // 对面答过话的都不是网络抖动，重试只会浪费时间
        QVERIFY(!Request::isRetryableNetworkError(QNetworkReply::ContentNotFoundError, 404));
        QVERIFY(!Request::isRetryableNetworkError(QNetworkReply::RemoteHostClosedError, 503));
        QVERIFY(!Request::isRetryableNetworkError(QNetworkReply::NoError, 200));
        // 用户自己取消的，绝不能"重试"回来
        QVERIFY(!Request::isRetryableNetworkError(QNetworkReply::OperationCanceledError, -1));
        // 磁盘/权限这类本地故障，换节点也没用
        QVERIFY(!Request::isRetryableNetworkError(QNetworkReply::ProtocolFailure, -1));
    }

    /// 段数按体积定，而不是见到 4 MB 才拆：
    /// 2.56 MiB 的模组在"每条连接限速 30 KB/s"的 CDN 上要 90 秒，拆开就只要十几秒（06 §103）
    void chunkCountFollowsFileSize()
    {
        using Net::Request;
        constexpr qint64 MiB = 1024 * 1024;

        // 太小不拆：拆段的收益来自"单连接被限速"，而不是凭空多几条连接
        QCOMPARE(Request::chunkCountFor(512 * 1024, 16), 0);
        QCOMPARE(Request::chunkCountFor(MiB - 1, 16), 0);

        // 1 MiB 只拆 2 段（当年"1 MB 拆 8 段把连接数打到 190+"的教训）
        QCOMPARE(Request::chunkCountFor(MiB, 16), 2);
        // 截图里那个 2.56 MiB 的 fancymenu：6 段（每段 512 KiB）
        QCOMPARE(Request::chunkCountFor(2684354, 16), 6);
        // 8 MiB 用满 16 段；再大也不超过设置
        QCOMPARE(Request::chunkCountFor(8 * MiB, 16), 16);
        QCOMPARE(Request::chunkCountFor(64 * MiB, 16), 16);
        // 用户把 DownloadChunks 设成 0/1 就是关掉分段
        QCOMPARE(Request::chunkCountFor(64 * MiB, 1), 0);
        QCOMPARE(Request::chunkCountFor(64 * MiB, 0), 0);
        // 降级重试时的段数（比如减半到 3）不能被体积算法放大
        QCOMPARE(Request::chunkCountFor(64 * MiB, 3), 3);
    }

    /// host 记忆只降不升：同一条线路降级过一次，后面的文件就不该再从满段数撞一遍
    void hostChunkCapOnlyLowers()
    {
        using Net::Request;
        Request::clearHostChunkCaps();
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 0);

        // 大小写与首尾空白归一
        Request::lowerHostChunkCap("CDN.Example.com ", 8);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 8);
        QCOMPARE(Request::hostChunkCap("  CDN.EXAMPLE.COM"), 8);

        // 更大的值不该把上限抬回去（成功一次不代表满段数可用）
        Request::lowerHostChunkCap("cdn.example.com", 16);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 8);
        Request::lowerHostChunkCap("cdn.example.com", 4);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 4);

        // 1 段 = 单连接降级的结论，不作为拆段上限；空 host 直接忽略
        Request::lowerHostChunkCap("cdn.example.com", 1);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 4);
        Request::lowerHostChunkCap(QString(), 2);
        QCOMPARE(Request::hostChunkCap(QString()), 0);

        // 只影响这个 host
        QCOMPARE(Request::hostChunkCap("other.example.com"), 0);

        Request::clearHostChunkCaps();
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 0);
    }

    /// 分片链路：某一片下到一半断了，从断点重试，最终落盘内容完整（P2 #25 的自动化覆盖）
    void parallelChunkRetriesFromOffset()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("chunked.bin");

        // 2 MiB 的伪随机内容：4 片 × 512 KiB，内容有差异才能发现"写错偏移"
        QByteArray payload(2 * 1024 * 1024, '\0');
        for (int i = 0; i < payload.size(); ++i)
            payload[i] = static_cast<char>((i * 31 + i / 251) % 251);

        ScopedEnv chunks("PRISM_DOWNLOAD_CHUNKS", "4");

        ChunkHarness request(QUrl("https://cdn.example.com/file.bin"), payload, 1);
        request.setSink(std::make_unique<Net::FileSink>(path));

        QSignalSpy succeeded(&request, &Task::succeeded);
        QSignalSpy failed(&request, &Task::failed);
        request.start();

        QVERIFY(succeeded.wait(15000));
        QCOMPARE(failed.count(), 0);

        // 4 片 + 1 次断点重试
        QCOMPARE(request.chunkRequests, 5);
        QCOMPARE(request.requestedRanges.size(), 5);

        // 重试的起点落在第一片已收到的位置，终点仍到这一片的末尾
        const auto first = request.requestedRanges.first();
        const auto retry = request.requestedRanges.last();
        QCOMPARE(first.first, qint64(0));
        QVERIFY2(retry.first > first.first, "重试必须从断点续，而不是整片从头来");
        QCOMPARE(retry.second, first.second);

        QCOMPARE(readAll(path), payload);
    }

    /// 切出来的段必须首尾相接、正好覆盖整个文件（不然 finalize 的校验一定不过）
    void splitChunksCoversWholeFile()
    {
        using Net::Request;
        constexpr qint64 total = 2684354;  // 2.56 MiB：不能被段数整除的那种
        const auto ranges = Request::splitChunks(total, Request::chunkCountFor(total, 16));
        QCOMPARE(ranges.size(), 6);
        QCOMPARE(ranges.first().first, qint64(0));
        QCOMPARE(ranges.last().second, total - 1);
        for (int i = 1; i < ranges.size(); ++i)
            QCOMPARE(ranges.at(i).first, ranges.at(i - 1).second + 1);
    }

    /// 重入 init() 是"从零写"，不是 append —— 这是重试能不能上线的前提
    /// 重试必须**续传**，不是重来：CDN 会在传到一半时关连接，从头下永远下不完（06 §36）
    void fileSinkResumesFromPartialFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("lib.jar");

        Net::FileSink sink(path);
        QNetworkRequest first{ QUrl("https://libraries.minecraft.net/maven/x.jar") };

        auto result = sink.init(first);
        QVERIFY(result.has_value());
        QVERIFY(*result == Net::Sink::InitType::Ok);
        QVERIFY(!sink.requestedRange());
        QVERIFY(sink.write(QByteArray("HALF-A-FILE")).has_value());

        // 不 abort、直接再来一轮 —— 这正是 Request 重试的时序
        QNetworkRequest second{ QUrl("https://libraries.minecraft.net/maven/x.jar") };
        QVERIFY(sink.init(second).has_value());
        QVERIFY(sink.requestedRange());
        QCOMPARE(second.rawHeader("Range"), QByteArray("bytes=11-"));
        QCOMPARE(sink.bytesWritten(), qint64(11));

        QVERIFY(sink.write(QByteArray("-GOOD")).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), QByteArray("HALF-A-FILE-GOOD"));
        QVERIFY2(!QFile::exists(path + ".part"), "收尾后不该留下 .part");
    }

    /// 分片模式的预分配文件（满尺寸 + 空洞）绝不能被顺序下载当成断点
    void parallelScratchIsNotUsedAsResumePrefix()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("big.jar");

        Net::FileSink sink(path);
        QNetworkRequest request{ QUrl("https://libraries.minecraft.net/maven/big.jar") };
        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.beginParallel(4096).has_value());
        QVERIFY(sink.writeAt(0, QByteArray("abc")).has_value());

        // 模拟分片失败后回到顺序下载（Request 会重入 init）
        QNetworkRequest again{ QUrl("https://libraries.minecraft.net/maven/big.jar") };
        QVERIFY(sink.init(again).has_value());
        QVERIFY2(!sink.requestedRange(), "预分配的空洞文件不能当断点，否则会 Range 到文件末尾");
        QCOMPARE(again.rawHeader("Range"), QByteArray());
        QVERIFY(sink.write(QByteArray("fresh")).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), QByteArray("fresh"));
        QVERIFY(!QFile::exists(path + ".part.parallel"));
    }

    /// 服务器无视 Range（回了 200 全量）时必须丢掉半截重写，否则文件会重复一倍
    void restartFromZeroAfterServerIgnoresRange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("asset.bin");

        Net::FileSink sink(path);
        QNetworkRequest request{ QUrl("https://resources.download.minecraft.net/xx/hash") };
        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(QByteArray("OLD-HALF")).has_value());

        QNetworkRequest again{ request };
        QVERIFY(sink.init(again).has_value());
        QVERIFY(sink.requestedRange());

        // Request 在 downloadReadyRead 里做的就是这一下
        sink.restartFromZero();
        QVERIFY(sink.write(QByteArray("WHOLE")).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), QByteArray("WHOLE"));
    }

    /// 续传前必须把已有字节补喂给校验器，否则 sha1 永远对不上
    void resumeFeedsValidatorsWithExistingBytes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("checked.jar");
        const QByteArray payload("HELLO-WORLD");

        Net::FileSink sink(path);
        auto* checksum = new Net::ChecksumValidator(QCryptographicHash::Sha1);
        checksum->setExpected(QCryptographicHash::hash(payload, QCryptographicHash::Sha1));
        sink.addValidator(checksum);

        QNetworkRequest request{ QUrl("https://libraries.minecraft.net/maven/checked.jar") };
        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(payload.left(6)).has_value());

        QNetworkRequest again{ request };
        QVERIFY(sink.init(again).has_value());
        QVERIFY(sink.write(payload.mid(6)).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), payload);
    }

    /// 206 只收到一段、长度不够：保留 .part 等下一轮续，不能落到目标路径
    void incompleteResumeKeepsPartFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("partial.jar");

        Net::FileSink sink(path);
        QNetworkRequest request{ QUrl("https://libraries.minecraft.net/maven/partial.jar") };
        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(QByteArray("ABC")).has_value());

        StubReply reply(206);
        reply.setContentLength(10);  // 说好还有 10 字节，实际只写了 3
        QVERIFY(!sink.finalize(reply).has_value());
        QVERIFY2(!QFile::exists(path), "不完整的数据不能落到目标路径");
        QVERIFY2(QFile::exists(path + ".part"), "半截文件要留着给下一轮续传");
    }

    /// Request 里真实走的那条路：abort() 掉上一轮，再 init()
    void fileSinkRestartsAfterAbort()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("asset");
        writeFile(path, QByteArray("OLD-BUT-VALID"));

        Net::FileSink sink(path);
        QNetworkRequest request{ QUrl("https://bmclapi2.bangbang93.com/assets/ab/abcdef") };

        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(QByteArray("garbage")).has_value());
        sink.abort();

        // 没 commit 过，目标文件必须原封不动
        QCOMPARE(readAll(path), QByteArray("OLD-BUT-VALID"));

        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(QByteArray("NEW")).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), QByteArray("NEW"));
    }

    /// 校验器也必须跟着重来：否则第二轮会接着上一轮的哈希，算出永远不对的 md5
    void abortAndReinitResetsValidators()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("checked.jar");

        Net::FileSink sink(path);
        auto* checksum = new Net::ChecksumValidator(QCryptographicHash::Md5);
        checksum->setExpected(QCryptographicHash::hash(QByteArray("GOOD"), QCryptographicHash::Md5));
        sink.addValidator(checksum);

        QNetworkRequest request{ QUrl("https://bmclapi2.bangbang93.com/maven/checked.jar") };
        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(QByteArray("HALF")).has_value());
        sink.abort();

        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.write(QByteArray("GOOD")).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), QByteArray("GOOD"));
    }

    /// 端到端：302 → 节点断连 → 必须回到**入口**再要一次（而不是继续砸那个坏节点）
    void retriesFromMirrorEntryAfterNodeFailure()
    {
        const QUrl entrance("https://bmclapi2.bangbang93.com/maven/x.jar");
        ScriptedRequest request(
            entrance, { { FakeReply::Mode::Redirect, {} }, { FakeReply::Mode::Fail, {} }, { FakeReply::Mode::Ok, QByteArray("PAYLOAD") } });

        QSignalSpy succeeded(&request, &Task::succeeded);
        QSignalSpy failed(&request, &Task::failed);
        request.start();

        QVERIFY(succeeded.wait(8000));
        QCOMPARE(failed.count(), 0);
        QCOMPARE(*request.output(), QByteArray("PAYLOAD"));

        QCOMPARE(request.requestedUrls.size(), 3);
        QCOMPARE(request.requestedUrls.at(0), entrance);                                                       // 入口
        QCOMPARE(request.requestedUrls.at(1).toString(), QString("https://node-7.example.invalid/file.jar"));  // 302 节点
        QCOMPARE(request.requestedUrls.at(2), entrance);                                                       // 回到入口重新 302
    }

    /// 一直连不上：试满 MAX_NETWORK_RETRIES 次就老实失败，不要无限重试
    void givesUpAfterRetryBudget()
    {
        const QUrl entrance("https://bmclapi2.bangbang93.com/maven/y.jar");
        ScriptedRequest request(entrance, { { FakeReply::Mode::Fail, {} } });

        QSignalSpy succeeded(&request, &Task::succeeded);
        QSignalSpy failed(&request, &Task::failed);
        request.start();

        QVERIFY(failed.wait(8000));
        QCOMPARE(succeeded.count(), 0);
        QCOMPARE(request.requestedUrls.size(), 1 + Net::Request::MAX_NETWORK_RETRIES);
        for (const auto& url : request.requestedUrls)
            QCOMPARE(url, entrance);
    }

    /// 自己管重试的调用方（连通性测试）开关必须真的生效，否则会被叠成 20 次请求
    void noAutoRetryOptionDisablesRetry()
    {
        const QUrl entrance("https://bmclapi2.bangbang93.com/maven/z.jar");
        ScriptedRequest request(entrance, { { FakeReply::Mode::Fail, {} } },
                                Net::Request::Option::NoSourceRewrite | Net::Request::Option::NoAutoRetry);

        QSignalSpy failed(&request, &Task::failed);
        request.start();

        QVERIFY(failed.wait(3000));
        QCOMPARE(request.requestedUrls.size(), 1);
    }

    /// 官方源一样要重试：Azure CDN 也会 `Connection closed`（实测弱网下每轮都有几个）
    void retriesOfficialSourceToo()
    {
        const QUrl official("https://libraries.minecraft.net/io/netty/netty-handler/4.2.7.Final/netty-handler-4.2.7.Final.jar");
        ScriptedRequest request(official, { { FakeReply::Mode::Fail, {} }, { FakeReply::Mode::Ok, QByteArray("JAR") } });

        QSignalSpy succeeded(&request, &Task::succeeded);
        request.start();

        QVERIFY(succeeded.wait(8000));
        QCOMPARE(request.requestedUrls.size(), 2);
        QCOMPARE(*request.output(), QByteArray("JAR"));
    }

    /**
     * 60 秒收不到数据被 Qt 掐掉（OperationCanceledError）不能当成"用户中止"。
     *
     * 这条是 06 §30 的病根：原来这种取消被记成 Aborted，既不重试也不给可读的错，
     * 任务直接失败，界面上只剩一串 "Operation canceled"。
     */
    void retriesAfterTransferTimeout()
    {
        const QUrl official("https://libraries.minecraft.net/it/unimi/dsi/fastutil/8.5.18/fastutil-8.5.18.jar");
        ScriptedRequest request(official, { { FakeReply::Mode::Stall, {} }, { FakeReply::Mode::Ok, QByteArray("OK") } });

        QSignalSpy succeeded(&request, &Task::succeeded);
        request.start();

        QVERIFY(succeeded.wait(8000));
        QCOMPARE(request.requestedUrls.size(), 2);
    }

    /// 一直停滞：重试预算用完要给出人话，而不是 "Operation canceled"
    void stallFailureIsReadable()
    {
        // textures 域没有镜像映射：这里要验证的是"重试预算用尽后的文案"，
        // 不能让官方→镜像回落把它变成"还有一轮"（那条链路由 fallsBackToMirror 覆盖）
        const QUrl official("https://textures.minecraft.net/texture/stall.png");
        ScriptedRequest request(official, { { FakeReply::Mode::Stall, {} } });

        QSignalSpy failed(&request, &Task::failed);
        request.start();

        QVERIFY(failed.wait(8000));
        QCOMPARE(request.requestedUrls.size(), 1 + Net::Request::MAX_NETWORK_RETRIES);
        const auto reason = failed.at(0).at(0).toString();
        QVERIFY2(reason.contains("网络停滞"), qPrintable(reason));
        QVERIFY2(!reason.contains("Operation canceled"), qPrintable(reason));
    }

    /// 切分必须无缝无重叠地覆盖 [0, total-1]：漏一个字节就是坏文件
    void splitsIntoContiguousRanges()
    {
        for (qint64 total : { qint64(1), qint64(1023), qint64(1024 * 1024), qint64(23965563) }) {
            for (int count : { 1, 2, 3, 8, 32 }) {
                const auto ranges = Net::Request::splitChunks(total, count);
                QVERIFY(!ranges.isEmpty());
                QCOMPARE(ranges.first().first, qint64(0));
                QCOMPARE(ranges.last().second, total - 1);
                for (int i = 0; i < ranges.size(); ++i) {
                    QVERIFY(ranges.at(i).first <= ranges.at(i).second);
                    if (i > 0)
                        QCOMPARE(ranges.at(i).first, ranges.at(i - 1).second + 1);
                }
            }
        }
        // 段数比字节数还多：不能切出空段
        const auto tiny = Net::Request::splitChunks(3, 8);
        QCOMPARE(tiny.size(), 3);
        for (const auto& range : tiny)
            QCOMPARE(range.second - range.first + 1, qint64(1));
        QVERIFY(Net::Request::splitChunks(0, 8).isEmpty());
    }

    /// 分段模式按偏移写：乱序写入后落盘内容必须正确
    void fileSinkWritesAtOffsets()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("chunked.bin");

        Net::FileSink sink(path);
        QNetworkRequest request{ QUrl("https://libraries.minecraft.net/x.jar") };
        QVERIFY(sink.init(request).has_value());
        QVERIFY(sink.beginParallel(10).has_value());

        // 故意倒着写，模拟分片乱序到达
        QVERIFY(sink.writeAt(5, QByteArray("FGHIJ")).has_value());
        QVERIFY(sink.writeAt(0, QByteArray("ABCDE")).has_value());

        StubReply reply(200);
        QVERIFY(sink.finalize(reply).has_value());
        QCOMPARE(readAll(path), QByteArray("ABCDEFGHIJ"));
    }

    /// 分段写入没经过校验器，finalize 要按顺序补一遍；校验不过不能落盘
    void parallelDownloadHonoursChecksum()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString good = dir.filePath("good.bin");
        const QString bad = dir.filePath("bad.bin");
        const QByteArray payload("ABCDEFGHIJ");

        for (const auto& [path, expected] :
             { qMakePair(good, QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Md5).toHex())),
               qMakePair(bad, QString("00000000000000000000000000000000")) }) {
            Net::FileSink sink(path);
            auto* checksum = new Net::ChecksumValidator(QCryptographicHash::Md5, expected);
            sink.addValidator(checksum);

            QNetworkRequest request{ QUrl("https://libraries.minecraft.net/y.jar") };
            QVERIFY(sink.init(request).has_value());
            QVERIFY(sink.beginParallel(payload.size()).has_value());
            QVERIFY(sink.writeAt(5, payload.mid(5)).has_value());
            QVERIFY(sink.writeAt(0, payload.left(5)).has_value());

            StubReply reply(200);
            const auto result = sink.finalize(reply);
            if (path == good) {
                QVERIFY(result.has_value());
                QCOMPARE(readAll(path), payload);
            } else {
                QVERIFY(!result.has_value());
                QVERIFY2(!QFile::exists(path), "校验失败时不能把坏文件落到目标位置");
            }
        }
    }

    /**
     * 响应头到了、body 再也不来 —— 2026-11-05「卡 59 分钟」的形态。
     *
     * 现场（logs/Atlas-0.log）：1.10.2 的 client.jar 收到 200 之后整整 3542 秒没有任何字节日志，
     * Qt 的传输超时没有触发，而我们的看门狗在 `onFirstResponse` 里已经停了 —— 请求就永久挂着，
     * 界面上是"进度条不动、也不报错"（06 §39）。
     *
     * 这里用本地黑洞服务复现：先回 200 + Content-Length，然后一个字节都不发、也不断开。
     * 期望：空闲看门狗掐掉每次尝试并重试，预算用尽后给出可读的失败，而不是永远等下去。
     */
    void idleConnectionIsAbortedAfterHeaders()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        QList<QTcpSocket*> sockets;
        connect(&server, &QTcpServer::newConnection, this, [&server, &sockets] {
            while (auto* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                    socket->readAll();
                    if (socket->property("answered").toBool())
                        return;  // 之后就装死：不回 body、也不断开
                    socket->setProperty("answered", true);
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 1000000\r\n\r\n");
                    socket->flush();
                });
                sockets.append(socket);
            }
        });

        // 真实的 20 秒窗口在这里没意义：压到 800ms，四条尝试加起来约 3.2 秒，
        // 相对 15 秒的等待上限留了近 5 倍裕度（原来是 300ms —— 机器一忙，连上
        // 本地 loopback 都可能来不及，socket 计数就对不上了，整改 T3）。
        ScopedEnv idleWindow("PRISM_NET_IDLE_TIMEOUT_MS", "800");

        RealNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/blackhole.jar").arg(server.serverPort())),
                                   Net::Request::Option::NoSourceRewrite);
        QSignalSpy failed(&request, &Task::failed);
        request.start();

        QVERIFY(failed.wait(15000));
        QCOMPARE(failed.at(0).at(0).toString().contains("网络停滞"), true);

        // 每次尝试都重新连了一条（看门狗确实在掐，而不是一直等）
        QCOMPARE(sockets.size(), 1 + Net::Request::MAX_NETWORK_RETRIES);

        qDeleteAll(sockets);
    }

    /**
     * 两个请求同时下同一个目标文件：绝不能共用 `.part`。
     *
     * 现场（06 §41）：`meta/index.json` 会被两个组件各拉一次，两个 NetJob 并行跑。
     * 共用 `.part` 时一个在续传、另一个从头覆盖，互相把对方字节冲掉；416 之后
     * `restartFromZero()` 又因为文件被对方打开而删不掉 → Range 越界 → 重试 → 还是越界，
     * 三次预算耗尽，整个安装失败。第二个 sink 必须退到自己的临时文件。
     */
    void concurrentSinksOnTheSameTargetUsePrivatePartFiles()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("index.json");

        Net::FileSink first(path);
        Net::FileSink second(path);
        QNetworkRequest firstRequest{ QUrl("https://meta.prismlauncher.org/v1/index.json") };
        QNetworkRequest secondRequest{ QUrl("https://meta.prismlauncher.org/v1/index.json") };

        QVERIFY(first.init(firstRequest).has_value());
        QVERIFY(second.init(secondRequest).has_value());

        // 都是全新文件：谁都不该带 Range（带了就会 416）
        QVERIFY(!firstRequest.hasRawHeader("Range"));
        QVERIFY(!secondRequest.hasRawHeader("Range"));

        QVERIFY(first.write("FIRST").has_value());
        QVERIFY(second.write("SECOND").has_value());

        StubReply firstReply(200);
        StubReply secondReply(200);
        QVERIFY(first.finalize(firstReply).has_value());
        QVERIFY(second.finalize(secondReply).has_value());

        // 真实场景里两个 URL 相同、内容也一样；这里只验"都写成功、目标文件不残缺"
        const auto data = readAll(path);
        QVERIFY2(data == QByteArray("FIRST") || data == QByteArray("SECOND"), data.constData());
    }

    /// 反方向也要有退路：官方源连续失败 → 回落到镜像（只走一次，不来回绕）
    void fallsBackToMirrorWhenOfficialKeepsFailing()
    {
        const QUrl official("https://libraries.minecraft.net/io/netty/x.jar");
        const QUrl mirrored("https://bmclapi2.bangbang93.com/maven/io/netty/x.jar");

        ScriptedRequest request(official, { { FakeReply::Mode::Fail, {} },
                                            { FakeReply::Mode::Fail, {} },
                                            { FakeReply::Mode::Fail, {} },
                                            { FakeReply::Mode::Fail, {} },
                                            { FakeReply::Mode::Ok, QByteArray("PAYLOAD") } });

        QSignalSpy succeeded(&request, &Task::succeeded);
        request.start();
        QVERIFY(succeeded.wait(15000));

        QCOMPARE(request.requestedUrls.size(), 5);
        for (int i = 0; i < 4; ++i)
            QCOMPARE(request.requestedUrls.at(i), official);
        QCOMPARE(request.requestedUrls.at(4), mirrored);
    }

    /// 回落只允许"镜像 → 官方"单向，且只回一次：不能来回绕圈
    void fallBackRuleIsOneWay()
    {
        using Net::Request;
        const QUrl mirror("https://bmclapi2.bangbang93.com/maven/x.jar");
        const QUrl official("https://libraries.minecraft.net/x.jar");

        QVERIFY(Request::shouldFallBackToOfficial(mirror, official, false));
        QVERIFY(!Request::shouldFallBackToOfficial(mirror, official, true));     // 已经回落过
        QVERIFY(!Request::shouldFallBackToOfficial(official, official, false));  // 本来就在官方
        QVERIFY(!Request::shouldFallBackToOfficial(mirror, mirror, false));      // 回落目标还是镜像
        QVERIFY(!Request::shouldFallBackToOfficial(mirror, QUrl(), false));      // 没有可回落目标
        QVERIFY(Request::shouldFallBackToOfficial(QUrl("https://mod.mcimirror.top/modrinth/v2/project/x"),
                                                  QUrl("https://api.modrinth.com/v2/project/x"), false));
    }

    /// 镜像返回 404（MCIM 尚未缓存的新模组）或 5xx 时，应当立即触发回落官方源
    void mirrorHttpErrorFallbackRule()
    {
        using Net::Request;
        QVERIFY(Request::shouldFallBackOnMirrorHttpError(404));
        QVERIFY(Request::shouldFallBackOnMirrorHttpError(500));
        QVERIFY(Request::shouldFallBackOnMirrorHttpError(502));
        QVERIFY(Request::shouldFallBackOnMirrorHttpError(503));
        QVERIFY(Request::shouldFallBackOnMirrorHttpError(504));
        QVERIFY(!Request::shouldFallBackOnMirrorHttpError(200));
        QVERIFY(!Request::shouldFallBackOnMirrorHttpError(400));
        QVERIFY(!Request::shouldFallBackOnMirrorHttpError(401));
        QVERIFY(!Request::shouldFallBackOnMirrorHttpError(403));
        QVERIFY(!Request::shouldFallBackOnMirrorHttpError(429));
    }

    /// 小文件因 512 KiB 最小分片限制只开了 2–4 段，失败时不该污染同 host 后续大文件的上限；
    /// 且大文件降级后在冷却期内不重复下调，防止多文件并发抖动把上限一秒砸穿到 2。
    void smallFileFailureDoesNotPoisonHostCap()
    {
        using Net::Request;
        Request::clearHostChunkCaps();

        QVERIFY(!Request::shouldLowerHostCap(3, 32, 0));
        QVERIFY(!Request::shouldLowerHostCap(3, 32, 8));
        QVERIFY(Request::shouldLowerHostCap(32, 32, 0));
        QVERIFY(Request::shouldLowerHostCap(8, 32, 8));

        // 1.5 MiB 小文件只用了 3 段失败：不能把 host 上限压成 2
        Request::recordHostParallelFailure("cdn.example.com", 3, 32, 1000);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 0);

        // 大文件跑满 32 段失败：正常减半到 16
        Request::recordHostParallelFailure("cdn.example.com", 32, 32, 2000);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 16);

        // 10 秒冷却期内同 host 再次失败：不再连续减半
        Request::recordHostParallelFailure("cdn.example.com", 16, 32, 2000 + Request::HOST_CAP_DOWNGRADE_COOLDOWN_MS - 1);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 16);

        // 超过冷却期后再次达到上限失败：允许继续降到 8
        Request::recordHostParallelFailure("cdn.example.com", 16, 32, 2000 + Request::HOST_CAP_DOWNGRADE_COOLDOWN_MS + 1000);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 8);

        Request::clearHostChunkCaps();
    }

    /// 降级后的 host 在冷却期满且连续多次跑满当前上限成功后，按 AIMD 逐步恢复直至解除上限
    void hostChunkCapRecoversAfterConsecutiveSuccesses()
    {
        using Net::Request;
        Request::clearHostChunkCaps();

        Request::recordHostParallelFailure("cdn.example.com", 16, 16, 1000);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 8);

        // 未达到当前上限的小文件成功不计入恢复
        for (int i = 0; i < Request::HOST_CAP_RECOVERY_SUCCESSES + 2; ++i)
            Request::recordHostParallelSuccess("cdn.example.com", 4, 16, 20000 + i * 100);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 8);

        // 冷却期内即使连续成功也不提前抬升
        for (int i = 0; i < Request::HOST_CAP_RECOVERY_SUCCESSES; ++i)
            Request::recordHostParallelSuccess("cdn.example.com", 8, 16, 2000 + i * 100);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 8);

        // 冷却期满后再来一次达标成功：8 → 8 + 4 = 12
        const qint64 afterFirstCooldown = 1000 + Request::HOST_CAP_RECOVERY_COOLDOWN_MS + 1000;
        Request::recordHostParallelSuccess("cdn.example.com", 8, 16, afterFirstCooldown);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 12);

        // 再经历一轮冷却与连续成功：12 + 6 = 18 >= 16 → 彻底清除上限（0）
        const qint64 afterSecondCooldown = afterFirstCooldown + Request::HOST_CAP_RECOVERY_COOLDOWN_MS + 1000;
        for (int i = 0; i < Request::HOST_CAP_RECOVERY_SUCCESSES; ++i)
            Request::recordHostParallelSuccess("cdn.example.com", 12, 16, afterSecondCooldown + i * 100);
        QCOMPARE(Request::hostChunkCap("cdn.example.com"), 0);

        Request::clearHostChunkCaps();
    }

    /// 多文件共享同一 host 并行槽位池：受预算约束分批拉起，前序分片完成后自动唤醒剩余分片，结束后零泄漏
    void hostSlotPoolCapsConcurrencyAndExpandsDynamically()
    {
        using Net::Request;
        Request::clearHostChunkCaps();

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pathA = dir.filePath("a.bin");
        const QString pathB = dir.filePath("b.bin");

        QByteArray payloadA(2 * 1024 * 1024, '\0');
        QByteArray payloadB(2 * 1024 * 1024, '\0');
        for (int i = 0; i < payloadA.size(); ++i) {
            payloadA[i] = static_cast<char>((i * 17 + i / 251) % 251);
            payloadB[i] = static_cast<char>((i * 29 + i / 199) % 251);
        }

        ScopedEnv chunks("PRISM_DOWNLOAD_CHUNKS", "4");
        ScopedEnv hostSlotsEnv("PRISM_HOST_MAX_SLOTS", "4");

        ChunkHarness reqA(QUrl("https://slot-pool.example.com/a.bin"), payloadA, 0);
        ChunkHarness reqB(QUrl("https://slot-pool.example.com/b.bin"), payloadB, 0);
        reqA.setSink(std::make_unique<Net::FileSink>(pathA));
        reqB.setSink(std::make_unique<Net::FileSink>(pathB));

        QSignalSpy spyA(&reqA, &Task::succeeded);
        QSignalSpy spyB(&reqB, &Task::succeeded);
        reqA.start();
        reqB.start();

        QTRY_COMPARE_WITH_TIMEOUT(spyA.count(), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(spyB.count(), 1, 15000);

        QCOMPARE(reqA.chunkRequests, 4);
        QCOMPARE(reqB.chunkRequests, 4);
        QCOMPARE(readAll(pathA), payloadA);
        QCOMPARE(readAll(pathB), payloadB);
        QCOMPARE(Request::hostActiveParallelSlots("slot-pool.example.com"), 0);

        Request::clearHostChunkCaps();
    }

    /// NetJob 启动时按 expectedSize 降序稳定排布：大文件优先开始，未知大小任务保持相对顺序
    void netJobStartsLargestFilesFirst()
    {
        QNetworkAccessManager nam;
        NetJob job("sort-test", &nam, 1);
        job.setAskRetry(false);

        QStringList startedOrder;
        auto addReq = [&](const QString& label, qint64 expectedSize) {
            auto req = Net::Request::Ptr(new ScriptedRequest(QUrl(QStringLiteral("https://cdn.example.com/%1.jar").arg(label)),
                                                             { { FakeReply::Mode::Ok, QByteArray("OK") } }));
            req->setExpectedSize(expectedSize);
            connect(req.get(), &Task::started, this, [&startedOrder, label] { startedOrder.append(label); });
            job.addNetAction(req);
        };

        addReq("unknown-1", 0);
        addReq("small", 100);
        addReq("huge", 5000);
        addReq("medium", 1000);
        addReq("unknown-2", 0);

        QSignalSpy succeeded(&job, &Task::succeeded);
        job.start();
        QVERIFY(succeeded.wait(8000));
        QCOMPARE(startedOrder, QStringList({ "huge", "medium", "small", "unknown-1", "unknown-2" }));
    }

    /// 多文件并发共享 host 槽位预算时，单文件公平上限应按活跃文件数均分且不低于保底槽位
    void fairSlotCapDistributesBudgetAcrossConcurrentFiles()
    {
        using Net::Request;
        QCOMPARE(Request::fairSlotCapForRequest(48, 1), 48);
        QCOMPARE(Request::fairSlotCapForRequest(48, 2), 24);
        QCOMPARE(Request::fairSlotCapForRequest(48, 6), 8);
        QCOMPARE(Request::fairSlotCapForRequest(48, 9), 6);
        QCOMPARE(Request::fairSlotCapForRequest(48, 40), Request::MIN_GUARANTEED_SLOTS_PER_REQUEST);
        QCOMPARE(Request::fairSlotCapForRequest(1, 3), Request::MIN_GUARANTEED_SLOTS_PER_REQUEST);
    }
};

QTEST_GUILESS_MAIN(RequestRetryTest)

#include "RequestRetry_test.moc"
