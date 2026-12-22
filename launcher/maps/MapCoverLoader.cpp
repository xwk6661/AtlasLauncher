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
#include "MapCoverLoader.h"
#include "HallProxy.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFont>
#include <QLinearGradient>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#ifndef Q_OS_WIN
#include <csignal>
#include <unistd.h>
#endif
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <iterator>
#include <QUrl>

#include <atomic>

#include "Application.h"
#include "BrowserFetch.h"

namespace maps {
namespace {

constexpr int BATCH_SIZE = 8;          ///< 一次浏览器进程顺带取几张
constexpr int PARALLEL_IN_PAGE = 6;    ///< 页面内同时发几个 <img>
constexpr int COVER_WIDTH = 480;       ///< 落盘宽度：列表 288、详情 96，480 足够且留了余量
constexpr int DIRECT_TIMEOUT_MS = 6000;
constexpr int BROWSER_TIMEOUT_MS = 45000;
constexpr int MAX_ATTEMPTS = 2;
/// 浏览器通道连续几次 403/CF 质询后熔断该图床（整改 T6）：
/// 3 次后本会话内 10 分钟不再为它起浏览器，剩余封面直接落占位图。
constexpr int BROWSER_BLOCK_HITS = 3;
constexpr qint64 BROWSER_BLOCK_MS = 10 * 60 * 1000;

QString unescapeHtml(QByteArray text)
{
    text.replace("&lt;", "<");
    text.replace("&gt;", ">");
    text.replace("&quot;", "\"");
    text.replace("&#39;", "'");
    text.replace("&amp;", "&");
    return QString::fromUtf8(text);
}

/// 从 dump 出来的 DOM 里取 `<pre id="covers">` 的文本
QString extractCovers(const QByteArray& dom)
{
    const int start = dom.indexOf("<pre id=\"covers\"");
    if (start < 0)
        return {};
    const int contentStart = dom.indexOf('>', start);
    const int end = dom.indexOf("</pre>", contentStart);
    if (contentStart < 0 || end < 0)
        return {};
    return unescapeHtml(dom.mid(contentStart + 1, end - contentStart - 1));
}

QByteArray decodeDataUrl(const QString& dataUrl)
{
    const int comma = dataUrl.indexOf(QLatin1Char(','));
    if (comma < 0 || !dataUrl.startsWith(QLatin1String("data:image/")))
        return {};
    return QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1());
}

}  // namespace

MapCoverLoader::MapCoverLoader(QObject* parent) : QObject(parent)
{
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &MapCoverLoader::dispatch);

    m_browserKiller = new QTimer(this);
    m_browserKiller->setSingleShot(true);
    // 只看「此刻挂着的那个浏览器进程」，到点还在跑才杀。谁起表谁停表 ——
    // finishBatch / finished / errorOccurred 三条收尾路径都会停，不会误杀下一个进程。
    connect(m_browserKiller, &QTimer::timeout, this, [this] {
        if (m_browser != nullptr && m_browser->state() != QProcess::NotRunning) {
#ifdef Q_OS_WIN
            const qint64 pid = m_browser->processId();
            if (pid > 0)
                QProcess::startDetached(QStringLiteral("taskkill"), { QStringLiteral("/F"), QStringLiteral("/T"), QStringLiteral("/PID"), QString::number(pid) });
#else
            const qint64 pid = m_browser->processId();
            if (pid > 0)
                ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
            m_browser->kill();
        }
    });

    m_nam = new QNetworkAccessManager(this);
    m_ownNam = true;
}

MapCoverLoader::~MapCoverLoader()
{
    shutdown();
}

void MapCoverLoader::shutdown()
{
    if (m_shutdown)
        return;
    m_shutdown = true;

    if (m_timer != nullptr)
        m_timer->stop();
    if (m_browserKiller != nullptr)
        m_browserKiller->stop();

    const QString profileToClean = std::move(m_browserProfile);
    m_browserProfile.clear();

    if (m_browser != nullptr) {
        QProcess* dying = m_browser;
        m_browser = nullptr;
        dying->disconnect(this);
        if (dying->state() != QProcess::NotRunning) {
            QObject::connect(dying, &QProcess::finished, dying, [dying, profileToClean] {
                if (!profileToClean.isEmpty())
                    QDir(profileToClean).removeRecursively();
                dying->deleteLater();
            });
#ifdef Q_OS_WIN
            const qint64 pid = dying->processId();
            if (pid > 0)
                QProcess::startDetached(QStringLiteral("taskkill"), { QStringLiteral("/F"), QStringLiteral("/T"), QStringLiteral("/PID"), QString::number(pid) });
#else
            const qint64 pid = dying->processId();
            if (pid > 0)
                ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
            dying->kill();
            QTimer::singleShot(3000, dying, &QObject::deleteLater);
        } else {
            dying->deleteLater();
            if (!profileToClean.isEmpty())
                QDir(profileToClean).removeRecursively();
        }
    } else if (!profileToClean.isEmpty()) {
        QDir(profileToClean).removeRecursively();
    }
}

int MapCoverLoader::clearDiskCache()
{
    QDir dir(cacheDir());
    if (!dir.exists())
        return 0;

    int removed = 0;
    const auto entries = dir.entryInfoList({ QStringLiteral("*.jpg"), QStringLiteral("*.png") }, QDir::Files);
    for (const auto& entry : entries) {
        if (QFile::remove(entry.absoluteFilePath()))
            ++removed;
    }

    m_memory.clear();
    m_lru.clear();
    m_lruPos.clear();
    m_bad.clear();
    m_attempts.clear();
    m_hostModes.clear();
    m_hostBlockedHits.clear();
    m_hostBlockedUntil.clear();
    return removed;
}

MapCoverLoader* MapCoverLoader::instance()
{
    // 必须是 GUI 线程首次创建：对象里有 QTimer，QPixmap 也在 UI 侧用
    Q_ASSERT(QCoreApplication::instance() == nullptr ||
             QThread::currentThread() == QCoreApplication::instance()->thread());
    static MapCoverLoader* loader = [] {
        // 挂到 qApp 下而不是函数内静态：静态析构晚于 QCoreApplication，
        // 那时停表/收进程都会出问题（审查 P0-2）。退出前由 aboutToQuit 主动 shutdown。
        auto* app = QCoreApplication::instance();
        auto* created = new MapCoverLoader(app);
        if (app != nullptr)
            QObject::connect(app, &QCoreApplication::aboutToQuit, created, &MapCoverLoader::shutdown);
        return created;
    }();
    return loader;
}

QPixmap MapCoverLoader::placeholderCover(const QString& title, int width, int height)
{
    QPixmap pixmap(width, height);
    pixmap.fill(Qt::transparent);

    // 由标题算一个稳定的色相，同一张图每次颜色一样
    uint hash = 2166136261u;
    for (const QChar ch : title)
        hash = (hash ^ ch.unicode()) * 16777619u;
    const int hue = static_cast<int>(hash % 360u);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QLinearGradient gradient(0, 0, width, height);
    const QColor base = QColor::fromHsv(hue, 90, 110);
    gradient.setColorAt(0.0, base);
    gradient.setColorAt(1.0, base.darker(150));
    painter.setBrush(gradient);
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(QRect(0, 0, width, height), 3, 3);

    const QString initial = title.trimmed().left(1).toUpper();
    if (!initial.isEmpty()) {
        QFont font = painter.font();
        font.setBold(true);
        font.setPixelSize(qMax(12, height / 2));
        painter.setFont(font);
        painter.setPen(QColor(255, 255, 255, 210));
        painter.drawText(QRect(0, 0, width, height), Qt::AlignCenter, initial);
    }
    return pixmap;
}

QString MapCoverLoader::cacheDir() const
{
    if (!m_cacheDir.isEmpty())
        return m_cacheDir;

    QString root;
    if (auto* app = qobject_cast<Application*>(QCoreApplication::instance()))
        root = app->dataRoot();
    else
        root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);

    return QDir(root).filePath(QStringLiteral("maps/covers"));
}

void MapCoverLoader::setCacheDir(const QString& dir)
{
    m_cacheDir = dir;
    QDir().mkpath(m_cacheDir);
}

void MapCoverLoader::setNetwork(QNetworkAccessManager* nam, std::function<void()> prepareProxy)
{
    if (nam == nullptr)
        return;
    if (m_nam == nam) {
        if (prepareProxy)
            m_prepareProxy = std::move(prepareProxy);
        return;
    }
    // 换 NAM 之前把在途的工作收干净：旧 NAM 析构时 reply 不会发 finished，
    // m_pendingReplies 归不了零 → m_busy 永远 true → 封面从此不再加载
    cancelInFlight();
    if (m_namGuard)
        QObject::disconnect(m_namGuard);
    // 页面窗口关掉会把它的 NAM 一起带走；那时也要把状态机复位，等下次排队
    m_namGuard = connect(nam, &QObject::destroyed, this, &MapCoverLoader::cancelInFlight);
    if (m_ownNam && m_nam != nullptr)
        m_nam->deleteLater();
    m_nam = nam;
    m_ownNam = false;
    m_prepareProxy = std::move(prepareProxy);
}

void MapCoverLoader::cancelInFlight()
{
    for (auto& reply : m_directReplies) {
        if (reply.isNull())
            continue;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_directReplies.clear();
    m_pendingReplies = 0;
    if (m_browserKiller != nullptr)
        m_browserKiller->stop();
    if (m_browser != nullptr) {
        QProcess* dying = m_browser;
        m_browser = nullptr;
        dying->disconnect(this);
        if (dying->state() != QProcess::NotRunning) {
            QObject::connect(dying, &QProcess::finished, dying, &QObject::deleteLater);
#ifdef Q_OS_WIN
            const qint64 pid = dying->processId();
            if (pid > 0)
                QProcess::startDetached(QStringLiteral("taskkill"), { QStringLiteral("/F"), QStringLiteral("/T"), QStringLiteral("/PID"), QString::number(pid) });
#else
            const qint64 pid = dying->processId();
            if (pid > 0)
                ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
            dying->kill();
            QTimer::singleShot(5000, dying, &QObject::deleteLater);
        } else {
            dying->deleteLater();
        }
    }
    if (!m_browserProfile.isEmpty()) {
        const QString profileToClean = std::move(m_browserProfile);
        m_browserProfile.clear();
        QTimer::singleShot(600, qApp, [profileToClean] { QDir(profileToClean).removeRecursively(); });
    }
    m_directQueue.clear();
    m_browserQueue.clear();

    // 这一批没跑完的重新排队（已经在内存/磁盘里的就不必了，否则会重复发 coverReady）
    QStringList requeue;
    for (const auto& url : m_batch) {
        if (m_bad.contains(url) || !cached(url).isNull())
            continue;
        if (!m_queued.contains(url)) {
            m_queued.insert(url);
            requeue.append(url);
        }
    }
    m_batch.clear();
    m_queue = requeue + m_queue;
    m_busy = false;
    schedule();
}

void MapCoverLoader::setTransportMode(const QString& mode)
{
    const auto lowered = mode.trimmed().toLower();
    m_transport = (lowered == QLatin1String("network") || lowered == QLatin1String("browser")) ? lowered
                                                                                              : QStringLiteral("auto");
}

QString MapCoverLoader::cachePath(const QString& url) const
{
    const auto key = QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QDir(cacheDir()).filePath(QString::fromLatin1(key) + QStringLiteral(".jpg"));
}

QImage MapCoverLoader::loadFromDisk(const QString& url) const
{
    QFile file(cachePath(url));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    // 自动探测格式：兼容 JPEG 重编码失败时落盘的 PNG/WebP 原始字节
    return QImage::fromData(file.readAll());
}

void MapCoverLoader::saveToDisk(const QString& url, const QByteArray& jpeg)
{
    const QString dirPath = cacheDir();
    QDir().mkpath(dirPath);
    QSaveFile file(cachePath(url));
    if (file.open(QIODevice::WriteOnly)) {
        file.write(jpeg);
        file.commit();
    }

    // 抽样淘汰旧封面，避免长期浏览导致 maps/covers/ 无限膨胀
    static int s_writesSincePrune = 0;
    if (++s_writesSincePrune < 50)
        return;
    s_writesSincePrune = 0;

    constexpr int kMaxCacheFiles = 2000;
    constexpr int kTargetCacheFiles = 1500;
    constexpr qint64 kMaxCacheBytes = 200LL * 1024 * 1024;
    constexpr qint64 kTargetCacheBytes = 150LL * 1024 * 1024;

    QDir dir(dirPath);
    QFileInfoList entries = dir.entryInfoList({ QStringLiteral("*.jpg") }, QDir::Files, QDir::Time | QDir::Reversed);
    qint64 totalBytes = 0;
    for (const auto& fi : entries)
        totalBytes += fi.size();
    if (entries.size() <= kMaxCacheFiles && totalBytes <= kMaxCacheBytes)
        return;

    int remaining = entries.size();
    for (const auto& fi : entries) {
        if (remaining <= kTargetCacheFiles && totalBytes <= kTargetCacheBytes)
            break;
        if (QFile::remove(fi.absoluteFilePath())) {
            --remaining;
            totalBytes -= fi.size();
        }
    }
}

QImage MapCoverLoader::cached(const QString& url)
{
    if (url.isEmpty())
        return {};

    auto it = m_memory.constFind(url);
    if (it != m_memory.constEnd()) {
        // O(1) 挪到队尾（最近使用）
        if (const auto posIt = m_lruPos.constFind(url); posIt != m_lruPos.constEnd())
            m_lru.splice(m_lru.end(), m_lru, posIt.value());
        return it.value();
    }

    const auto image = loadFromDisk(url);
    if (!image.isNull())
        rememberImage(url, image);
    return image;
}

void MapCoverLoader::rememberImage(const QString& url, const QImage& image)
{
    if (image.isNull())
        return;
    m_memory.insert(url, image);
    if (const auto posIt = m_lruPos.constFind(url); posIt != m_lruPos.constEnd()) {
        m_lru.splice(m_lru.end(), m_lru, posIt.value());
    } else {
        m_lru.push_back(url);
        m_lruPos.insert(url, std::prev(m_lru.end()));
    }
    while (static_cast<int>(m_lru.size()) > m_memoryCap) {
        const QString oldest = m_lru.front();
        m_lru.pop_front();
        m_lruPos.remove(oldest);
        m_memory.remove(oldest);
    }
}

void MapCoverLoader::request(const QString& url)
{
    if (url.isEmpty() || m_queued.contains(url))
        return;
    const QUrl parsed(url);
    if (!BrowserFetch::isSafeExternalHttpUrl(parsed))
        return;

    if (m_bad.contains(url)) {
        // 已知取不到：也给个回执，免得调用方的「pending」永远挂着
        QTimer::singleShot(0, this, [this, url] { emit coverFailed(url, tr("这张封面之前已确认取不到")); });
        return;
    }

    if (const auto image = cached(url); !image.isNull()) {
        // 缓存命中：延后一拍再发，调用方总能先连上信号
        QTimer::singleShot(0, this, [this, url, image] { emit coverReady(url, image); });
        return;
    }

    m_queued.insert(url);
    m_queue.append(url);
    schedule();
}

void MapCoverLoader::schedule()
{
    if (m_busy || m_queue.isEmpty())
        return;
    if (!m_timer->isActive())
        m_timer->start(120);  // 合并同一帧里的多行请求，别一行一个浏览器进程
}

QStringList MapCoverLoader::takeBatch()
{
    QStringList batch;
    while (!m_queue.isEmpty() && batch.size() < BATCH_SIZE) {
        const auto url = m_queue.takeFirst();
        m_queued.remove(url);
        batch.append(url);
    }
    return batch;
}

MapCoverLoader::HostMode MapCoverLoader::hostMode(const QString& host) const
{
    return m_hostModes.value(host, HostMode::Unknown);
}

void MapCoverLoader::setHostMode(const QString& host, HostMode mode)
{
    if (!host.isEmpty())
        m_hostModes.insert(host, mode);
}

bool MapCoverLoader::hostTripped(const QString& host) const
{
    const qint64 until = m_hostBlockedUntil.value(host);
    return until > QDateTime::currentMSecsSinceEpoch();
}

void MapCoverLoader::dispatch()
{
    if (m_busy)
        return;

    m_batch = takeBatch();
    if (m_batch.isEmpty())
        return;

    m_busy = true;
    m_batchOk = 0;
    m_batchFailed = 0;
    m_directQueue.clear();
    m_browserQueue.clear();

    for (const auto& url : m_batch) {
        const auto host = QUrl(url).host();
        if (m_transport == QLatin1String("browser")) {
            // 浏览器通道已连续被这个图床拒绝：本会话内不再为它起进程，直接落占位图
            if (hostTripped(host))
                failUrl(url, tr("该图床连续拒绝封面请求（403），本会话暂时跳过"));
            else
                m_browserQueue.append(url);
        } else if (m_transport == QLatin1String("network")) {
            m_directQueue.append(url);
        } else if (hostMode(host) == HostMode::Browser) {
            if (hostTripped(host))
                failUrl(url, tr("该图床连续拒绝封面请求（403），本会话暂时跳过"));
            else
                m_browserQueue.append(url);
        } else {
            // 未知主机先直连探一次：没被阻断的网络里 Qt 比开浏览器快一个数量级
            m_directQueue.append(url);
        }
    }

    if (m_directQueue.isEmpty())
        startBrowser();
    else
        tryDirect();
}

void MapCoverLoader::tryDirect()
{
    if (m_nam.isNull()) {
        // 外部给的网络管理器被页面带走了：退回到自己的那个
        m_nam = new QNetworkAccessManager(this);
        m_ownNam = true;
        m_prepareProxy = {};
    }

    if (m_prepareProxy) {
        m_prepareProxy();
    } else if (m_ownNam && !m_directQueue.isEmpty()) {
        const QString targetHost = QUrl(m_directQueue.first()).host();
        m_nam->setProxy(resolveHallProxy(targetHost).proxy);
    }

    m_pendingReplies = m_directQueue.size();

    for (const auto& url : m_directQueue) {
        const QUrl parsed(url);
        if (!BrowserFetch::isSafeExternalHttpUrl(parsed)) {
            failUrl(url, tr("已拦截不安全的封面地址"));
            --m_pendingReplies;
            continue;
        }
        startDirectRequest(url, parsed, 5);
    }
    if (m_pendingReplies <= 0)
        finishBatch();
}

void MapCoverLoader::startDirectRequest(const QString& originalUrl, const QUrl& currentUrl, int redirectsRemaining)
{
    QNetworkRequest request{ currentUrl };
    request.setRawHeader("User-Agent",
                         "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                         "Chrome/156.0.0.0 Safari/537.36");
    request.setRawHeader("Referer", "https://www.ctmmaps.com/");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(DIRECT_TIMEOUT_MS);

    auto* reply = m_nam->get(request);
    m_directReplies.append(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, originalUrl, currentUrl, redirectsRemaining] {
        const auto body = reply->readAll();
        const auto error = reply->error();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QUrl redirectAttr = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        m_directReplies.removeAll(reply);
        reply->deleteLater();

        if (status >= 300 && status < 400 && !redirectAttr.isEmpty()) {
            const QUrl target = currentUrl.resolved(redirectAttr);
            const bool httpsDowngrade =
                currentUrl.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0 &&
                target.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0;
            if (redirectsRemaining > 0 && !httpsDowngrade && BrowserFetch::isSafeExternalHttpUrl(target)) {
                startDirectRequest(originalUrl, target, redirectsRemaining - 1);
                return;
            }
            failUrl(originalUrl, tr("已拦截不安全的封面地址"));
            if (--m_pendingReplies > 0)
                return;
            if (m_browserQueue.isEmpty())
                finishBatch();
            else
                startBrowser();
            return;
        }

        QImage image;
        if (error == QNetworkReply::NoError)
            image.loadFromData(body);

        if (!image.isNull()) {
            // 直连成功 → 这条线路对这个主机是通的，后面同类请求不必再开浏览器
            setHostMode(QUrl(originalUrl).host(), HostMode::Direct);
            // 复用已解码的 QImage，避免主线程重复 loadFromData
            acceptDecodedImage(originalUrl, std::move(image), body, false);
        } else if (status == 404 || status == 410) {
            // 图片资源本身不存在：说明主机直连是通的，不降级整站到浏览器，也不重试
            setHostMode(QUrl(originalUrl).host(), HostMode::Direct);
            failUrl(originalUrl, tr("封面不存在（HTTP %1）").arg(status));
        } else {
            // 仅在 403/CF 阻断或连接/TLS 层错误时切整站为浏览器模式，避免单次 5xx/瞬断永久降级
            const bool likelyBlocked = (status == 403 || (status >= 520 && status <= 526) ||
                                        error == QNetworkReply::SslHandshakeFailedError ||
                                        error == QNetworkReply::ConnectionRefusedError ||
                                        error == QNetworkReply::RemoteHostClosedError);
            if (likelyBlocked)
                setHostMode(QUrl(originalUrl).host(), HostMode::Browser);
            if (m_transport == QLatin1String("network")) {
                failUrl(originalUrl, tr("网络通道取图失败"));
            } else if (hostTripped(QUrl(originalUrl).host())) {
                // 浏览器通道对这个主机已熔断：直连失败后也别再起浏览器
                failUrl(originalUrl, tr("该图床连续拒绝封面请求（403），本会话暂时跳过"));
            } else {
                // 换浏览器通道再试：SNI 阻断只有 Chromium 的 ECH 能过
                if (!m_browserQueue.contains(originalUrl))
                    m_browserQueue.append(originalUrl);
            }
        }

        if (--m_pendingReplies > 0)
            return;
        if (m_browserQueue.isEmpty())
            finishBatch();
        else
            startBrowser();
    });
}

QString MapCoverLoader::generatePage(const QStringList& urls) const
{
    QJsonArray array;
    for (const auto& url : urls)
        array.append(url);
    // 内联进 <script> 前把 "</" 转义，避免 URL 里出现 </script> 把页面截断
    auto json = QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
    json.replace(QLatin1String("</"), QLatin1String("<\\/"));

    return QStringLiteral(R"(<!doctype html>
<html><head><meta charset="utf-8"><title>Atlas covers</title></head>
<body>
<pre id="covers">pending</pre>
<script>
const URLS = %1;
const W = %2;
const LIMIT = %3;
const results = new Array(URLS.length);
let next = 0, done = 0;
function finishOne() {
  if (++done === URLS.length) document.getElementById('covers').textContent = JSON.stringify(results);
}
function loadOne(i, attempt) {
  if (i >= URLS.length) return;
  const img = new Image();
  img.onload = () => {
    try {
      const c = document.createElement('canvas');
      const h = Math.max(1, Math.round(W * img.naturalHeight / img.naturalWidth));
      c.width = W; c.height = h;
      c.getContext('2d').drawImage(img, 0, 0, W, h);
      results[i] = { ok: true, data: c.toDataURL('image/jpeg', 0.82) };
    } catch (e) {
      results[i] = { ok: false, error: String(e) };
    }
    finishOne();
    if (next < URLS.length) loadOne(next++, 1);
  };
  img.onerror = async () => {
    if (attempt < 2) { setTimeout(() => loadOne(i, attempt + 1), 220); return; }
    // <img> 只知道失败，不知道状态码；补一次 HEAD 探针，区分 404 与 403/CF 质询。
    // 熔断只在浏览器通道按主机计 403，别把"图没了"也算成"图床拒绝"。
    let status = 0;
    let blocked = false;
    try {
      const r = await fetch(URLS[i], { method: 'HEAD', cache: 'no-store' });
      status = r.status;
      const server = (r.headers.get('server') || '').toLowerCase();
      blocked = status === 403 || server.includes('cloudflare') || !!r.headers.get('cf-ray');
    } catch (e) {}
    results[i] = { ok: false, error: 'imgError', status: status, blocked: blocked };
    finishOne();
    if (next < URLS.length) loadOne(next++, 1);
  };
  // 不向 URL 追加查询参数，避免破坏带签名的 CDN URL
  img.src = URLS[i];
}
for (let i = 0; i < Math.min(LIMIT, URLS.length); ++i) loadOne(next++, 1);
</script>
</body></html>)")
        .arg(json)
        .arg(COVER_WIDTH)
        .arg(PARALLEL_IN_PAGE);
}

void MapCoverLoader::startBrowser()
{
    // 仅允许外部 http/https 封面进入 --disable-web-security 的无头浏览器页面（复用统一 SSRF 校验）
    for (int i = m_browserQueue.size() - 1; i >= 0; --i) {
        const QString rawUrl = m_browserQueue.at(i);
        const QUrl u(rawUrl);
        if (!BrowserFetch::isSafeExternalHttpUrl(u)) {
            m_browserQueue.removeAt(i);
            failUrl(rawUrl, tr("网络通道取图失败"));
        }
    }
    if (m_browserQueue.isEmpty()) {
        finishBatch();
        return;
    }

    const auto browser = BrowserFetch::browserPath();
    if (browser.isEmpty()) {
        for (const auto& url : m_browserQueue)
            failUrl(url, tr("本机没有找到 Edge / Chrome，无法用浏览器通道取图"));
        m_browserQueue.clear();
        finishBatch();
        return;
    }

    static std::atomic<int> counter{ 0 };
    m_browserProfile = QDir::tempPath() + QStringLiteral("/atlas-cover-browser-%1-%2")
                                                  .arg(QCoreApplication::applicationPid())
                                                  .arg(++counter);
    QDir().mkpath(m_browserProfile);
    QFile::setPermissions(m_browserProfile, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    const auto pagePath = QDir(m_browserProfile).filePath(QStringLiteral("covers.html"));
    QFile page(pagePath);
    if (!page.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        for (const auto& url : m_browserQueue)
            failUrl(url, tr("无法写入取图页面"));
        m_browserQueue.clear();
        finishBatch();
        return;
    }
    page.write(generatePage(m_browserQueue).toUtf8());
    page.close();

    const int budget = 9000 + 1500 * ((m_browserQueue.size() + PARALLEL_IN_PAGE - 1) / PARALLEL_IN_PAGE);

    // 尊重用户配置的大厅代理，避免手动配了代理却在回落浏览器通道时被强制绕过
    QString proxyArg = QStringLiteral("--no-proxy-server");
    const QString targetHost =
        m_browserQueue.isEmpty() ? QStringLiteral("ctmmaps.com") : QUrl(m_browserQueue.first()).host();
    const auto proxyInfo = resolveHallProxy(targetHost);
    if (proxyInfo.proxy.type() != QNetworkProxy::NoProxy && !proxyInfo.proxy.hostName().isEmpty() && proxyInfo.proxy.port() > 0) {
        if (!proxyInfo.proxy.user().isEmpty() || !proxyInfo.proxy.password().isEmpty()) {
            qWarning() << "MapCoverLoader: headless Chromium --proxy-server does not support inline proxy credentials; auth may fail";
        }
        const QString scheme = (proxyInfo.proxy.type() == QNetworkProxy::Socks5Proxy) ? QStringLiteral("socks5") : QStringLiteral("http");
        proxyArg = QStringLiteral("--proxy-server=%1://%2:%3").arg(scheme, proxyInfo.proxy.hostName()).arg(proxyInfo.proxy.port());
    }

    m_browser = new QProcess(this);
    m_browser->setProgram(browser);
    m_browser->setArguments({
        QStringLiteral("--headless=new"),
        QStringLiteral("--disable-gpu"),
        // 图床的 QUIC 常被中间设备打断，走 TCP 更稳（与 BrowserFetch 同一结论）
        QStringLiteral("--disable-quic"),
        /**
         * 必须关 Web 安全：跨域图片画进 canvas 会被标记为 tainted，toDataURL 直接抛异常。
         * 这个进程用一次性空白 profile、只加载上面那个临时页面，跑完即杀。
         */
        QStringLiteral("--disable-web-security"),
        proxyArg,
        QStringLiteral("--no-first-run"),
        QStringLiteral("--no-default-browser-check"),
        QStringLiteral("--disable-extensions"),
        QStringLiteral("--disable-background-networking"),
        QStringLiteral("--disable-component-update"),
        QStringLiteral("--disable-sync"),
        QStringLiteral("--mute-audio"),
        QStringLiteral("--hide-scrollbars"),
        QStringLiteral("--user-data-dir=%1").arg(m_browserProfile),
        QStringLiteral("--virtual-time-budget=%1").arg(budget),
        QStringLiteral("--dump-dom"),
        QUrl::fromLocalFile(pagePath).toString(),
    });

#ifndef Q_OS_WIN
    m_browser->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
    m_browserKiller->start(BROWSER_TIMEOUT_MS);
    QProcess* proc = m_browser;

    connect(m_browser, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus status) {
        m_browserKiller->stop();
        if (m_browser == nullptr || m_browser != proc)
            return;

        constexpr qint64 kMaxCoverDomBytes = 64 * 1024 * 1024;
        const auto dom = m_browser->read(kMaxCoverDomBytes);
        m_browser->deleteLater();
        m_browser = nullptr;
        const QString profileToClean = m_browserProfile;
        m_browserProfile.clear();
        if (!profileToClean.isEmpty() && !QDir(profileToClean).removeRecursively()) {
            QTimer::singleShot(1500, this, [profileToClean] { QDir(profileToClean).removeRecursively(); });
        }

        const auto payload = extractCovers(dom);
        const auto document = QJsonDocument::fromJson(payload.toUtf8());
        if (!document.isArray()) {
            const auto reason = status == QProcess::CrashExit ? tr("浏览器进程崩溃（退出码 %1）").arg(code)
                                                              : tr("浏览器没有返回封面数据（退出码 %1）").arg(code);
            for (const auto& url : m_browserQueue)
                failUrl(url, reason);
            m_browserQueue.clear();
            finishBatch();
            return;
        }

        const auto array = document.array();
        for (int i = 0; i < m_browserQueue.size(); ++i) {
            const auto url = m_browserQueue.at(i);
            const auto entry = i < array.size() ? array.at(i).toObject() : QJsonObject{};
            const auto bytes = entry.value(QStringLiteral("ok")).toBool()
                                   ? decodeDataUrl(entry.value(QStringLiteral("data")).toString())
                                   : QByteArray{};
            const QString host = QUrl(url).host();
            if (bytes.isEmpty()) {
                // 页面里的 HEAD 探针把 403/CF 质询标出来：按主机累计连续次数，
                // 到阈值就熔断 —— 否则一批 8 张、每批都起浏览器，首屏会一直空转。
                const bool blocked = entry.value(QStringLiteral("blocked")).toBool() ||
                                     entry.value(QStringLiteral("status")).toInt() == 403;
                if (blocked) {
                    const int hits = m_hostBlockedHits.value(host) + 1;
                    m_hostBlockedHits.insert(host, hits);
                    if (hits >= BROWSER_BLOCK_HITS) {
                        m_hostBlockedUntil.insert(host, QDateTime::currentMSecsSinceEpoch() + BROWSER_BLOCK_MS);
                        qWarning() << "Map cover: browser channel got 403" << hits << "times from" << host
                                   << "- skipping this host for 10 minutes";
                    }
                    failUrl(url, tr("封面被站点拦截（HTTP 403）：%1").arg(host));
                    continue;
                }

                const auto attempts = m_attempts.value(url) + 1;
                m_attempts.insert(url, attempts);
                if (attempts < MAX_ATTEMPTS) {
                    if (!m_queued.contains(url)) {
                        m_queued.insert(url);
                        m_queue.append(url);
                    }
                } else {
                    failUrl(url, entry.value(QStringLiteral("error")).toString(tr("取图失败")));
                }
                continue;
            }
            // 成功一次说明这个主机还能出图：连续计数清零，熔断只针对"连续"失败
            m_hostBlockedHits.remove(host);
            acceptImage(url, bytes, true);
        }

        m_browserQueue.clear();
        finishBatch();
    });

    connect(m_browser, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_browser != proc)
            return;
        // 起不来也要停表：以前这里不停，45 秒后旧表会去杀下一次 startBrowser 的进程
        m_browserKiller->stop();
        QDir(m_browserProfile).removeRecursively();
        m_browserProfile.clear();
        if (m_browser != nullptr) {
            m_browser->deleteLater();
            m_browser = nullptr;
        }
        for (const auto& url : m_browserQueue)
            failUrl(url, tr("浏览器启动失败"));
        m_browserQueue.clear();
        finishBatch();
    });

    m_browser->start();
}

void MapCoverLoader::acceptImage(const QString& url, const QByteArray& bytes, bool alreadyThumbnail)
{
    QImage image;
    if (!image.loadFromData(bytes)) {
        failUrl(url, tr("拿到的不是图片"));
        return;
    }
    acceptDecodedImage(url, std::move(image), bytes, alreadyThumbnail);
}

void MapCoverLoader::acceptDecodedImage(const QString& url, QImage image, const QByteArray& rawBytes, bool alreadyThumbnail)
{
    QByteArray stored;
    if (alreadyThumbnail) {
        stored = rawBytes;
    } else {
        if (image.width() > COVER_WIDTH)
            image = image.scaledToWidth(COVER_WIDTH, Qt::SmoothTransformation);
        // 使用全新缓冲区并以 Truncate 写入，避免小 JPEG 覆盖大原图后残留尾部脏字节
        QBuffer buffer(&stored);
        buffer.open(QIODevice::WriteOnly | QIODevice::Truncate);
        if (!image.save(&buffer, "JPG", 85))
            stored = rawBytes;
    }

    saveToDisk(url, stored);
    rememberImage(url, image);
    m_bad.remove(url);
    m_attempts.remove(url);
    ++m_batchOk;
    emit coverReady(url, image);
}

void MapCoverLoader::failUrl(const QString& url, const QString& reason)
{
    ++m_batchFailed;
    m_bad.insert(url);
    emit coverFailed(url, reason);
}

void MapCoverLoader::finishBatch()
{
    // 收尾就把表停掉：这一批结束了，看门狗没有存在的理由
    if (m_browserKiller != nullptr)
        m_browserKiller->stop();
    if (m_browser != nullptr) {
        QProcess* dying = m_browser;
        m_browser = nullptr;
        dying->disconnect(this);
        if (dying->state() != QProcess::NotRunning) {
            QObject::connect(dying, &QProcess::finished, dying, &QObject::deleteLater);
#ifdef Q_OS_WIN
            const qint64 pid = dying->processId();
            if (pid > 0)
                QProcess::startDetached(QStringLiteral("taskkill"), { QStringLiteral("/F"), QStringLiteral("/T"), QStringLiteral("/PID"), QString::number(pid) });
#else
            const qint64 pid = dying->processId();
            if (pid > 0)
                ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
            dying->kill();
            QTimer::singleShot(5000, dying, &QObject::deleteLater);
        } else {
            dying->deleteLater();
        }
    }
    if (!m_browserProfile.isEmpty()) {
        const QString profileToClean = std::move(m_browserProfile);
        m_browserProfile.clear();
        QTimer::singleShot(600, qApp, [profileToClean] { QDir(profileToClean).removeRecursively(); });
    }

    m_busy = false;
    m_directQueue.clear();
    m_browserQueue.clear();
    emit batchFinished(m_batchOk, m_batchFailed);

    if (!m_queue.isEmpty())
        schedule();
}

}  // namespace maps
