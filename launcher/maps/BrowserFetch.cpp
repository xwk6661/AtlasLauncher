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
#include "BrowserFetch.h"
#include "HallProxy.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QUrl>

#include <atomic>
#include <QTimer>
#ifndef Q_OS_WIN
#include <csignal>
#include <unistd.h>
#endif

namespace maps {
namespace {

/// 常见的 Chromium 系浏览器安装位置（优先支持 ATLAS_BROWSER 覆盖，其次系统目录与 PATH）
QStringList candidateBrowsers()
{
    QStringList paths;
    const QString envBrowser = qEnvironmentVariable("ATLAS_BROWSER").trimmed();
    if (!envBrowser.isEmpty())
        paths << envBrowser;
#ifdef Q_OS_WIN
    const QStringList roots = { qEnvironmentVariable("ProgramFiles(x86)"), qEnvironmentVariable("ProgramFiles"),
                                qEnvironmentVariable("LOCALAPPDATA") };
    for (const auto& root : roots) {
        if (root.isEmpty())
            continue;
        paths << root + QStringLiteral("/Microsoft/Edge/Application/msedge.exe");
        paths << root + QStringLiteral("/Google/Chrome/Application/chrome.exe");
        paths << root + QStringLiteral("/BraveSoftware/Brave-Browser/Application/brave.exe");
    }
    for (const auto& name : { "msedge", "chrome", "chromium", "brave" }) {
        const QString found = QStandardPaths::findExecutable(QString::fromLatin1(name));
        if (!found.isEmpty() && !paths.contains(found))
            paths << found;
    }
    // Edge WebView2 运行时也带一个 Chromium，但没有 --dump-dom 的 headless 入口，跳过
#elif defined(Q_OS_MACOS)
    paths << QStringLiteral("/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge");
    paths << QStringLiteral("/Applications/Google Chrome.app/Contents/MacOS/Google Chrome");
    paths << QStringLiteral("/Applications/Brave Browser.app/Contents/MacOS/Brave Browser");
#else
    for (const auto& name : { "microsoft-edge", "google-chrome", "chromium", "chromium-browser", "brave-browser" })
        paths << QStandardPaths::findExecutable(QString::fromLatin1(name));
#endif
    return paths;
}

/// 删除临时 profile 目录：Windows 上 Chromium 子进程释放锁可能有短暂延迟，失败时延迟补删一次
void removeProfileDirWithRetry(const QString& dir)
{
    if (dir.isEmpty())
        return;
    if (QDir(dir).removeRecursively())
        return;
    if (auto* app = QCoreApplication::instance()) {
        QTimer::singleShot(1500, app, [dir] { QDir(dir).removeRecursively(); });
    }
}

/// 每进程最多一次：后台清扫上次崩溃或锁文件遗留的临时浏览器 profile 目录
void purgeStaleProfilesOnce()
{
    static std::atomic_flag started = ATOMIC_FLAG_INIT;
    if (started.test_and_set())
        return;

    const QString ownPrefix1 = QStringLiteral("atlas-hall-browser-%1-").arg(QCoreApplication::applicationPid());
    const QString ownPrefix2 = QStringLiteral("atlas-cover-browser-%1-").arg(QCoreApplication::applicationPid());
    QThreadPool::globalInstance()->start([ownPrefix1, ownPrefix2] {
        const QDir tempDir(QDir::tempPath());
        const QDateTime cutoff = QDateTime::currentDateTimeUtc().addSecs(-600);
        const auto entries = tempDir.entryInfoList(
            { QStringLiteral("atlas-hall-browser-*"), QStringLiteral("atlas-cover-browser-*") },
            QDir::Dirs | QDir::NoDotAndDotDot);
        for (const auto& entry : entries) {
            const QString name = entry.fileName();
            if (name.startsWith(ownPrefix1) || name.startsWith(ownPrefix2))
                continue;
            if (entry.lastModified().toUTC() < cutoff)
                QDir(entry.absoluteFilePath()).removeRecursively();
        }
    });
}

/// `&amp;` 这类实体在 dump 出来的 DOM 里是转义过的
QByteArray unescapeHtml(QByteArray text)
{
    text.replace("&lt;", "<");
    text.replace("&gt;", ">");
    text.replace("&quot;", "\"");
    text.replace("&#39;", "'");
    text.replace("&#x27;", "'");
    text.replace("&apos;", "'");
    text.replace("&amp;", "&");
    return text;
}

/// 从 dump 出来的 HTML 里取 `<pre>` 的内容（优先匹配我们注入的 id="bf"）
QByteArray extractPre(const QByteArray& html)
{
    int start = html.indexOf("<pre id=\"bf\"");
    if (start < 0)
        start = html.indexOf("<pre");
    if (start < 0)
        return {};
    const int contentStart = html.indexOf('>', start);
    const int end = html.indexOf("</pre>", contentStart);
    if (contentStart < 0 || end < 0)
        return {};
    return unescapeHtml(html.mid(contentStart + 1, end - contentStart - 1));
}

}  // namespace

QString BrowserFetch::browserPath()
{
    for (const auto& path : candidateBrowsers()) {
        if (!path.isEmpty() && QFileInfo::exists(path))
            return path;
    }
    return {};
}

bool BrowserFetch::available()
{
    return !browserPath().isEmpty();
}

static bool isPrivateOrSpecialIpv4(quint32 v4)
{
    const quint8 b0 = static_cast<quint8>((v4 >> 24) & 0xFF);
    const quint8 b1 = static_cast<quint8>((v4 >> 16) & 0xFF);
    const quint8 b2 = static_cast<quint8>((v4 >> 8) & 0xFF);
    if (b0 == 0 || b0 == 10 || b0 == 127 || b0 >= 224)
        return true;
    if (b0 == 169 && b1 == 254)
        return true;
    if (b0 == 172 && b1 >= 16 && b1 <= 31)
        return true;
    if (b0 == 192 && b1 == 168)
        return true;
    if (b0 == 100 && b1 >= 64 && b1 <= 127)
        return true;
    if (b0 == 192 && b1 == 0 && (b2 == 0 || b2 == 2))
        return true;
    if (b0 == 198 && (b1 == 18 || b1 == 19))
        return true;
    return false;
}

/// 拦截十进制整数（2130706433）、十六进制（0x7f000001）、八进制（0177.0.0.1）、简写（127.1）等非标准 IPv4 字面量
static bool looksLikeNonCanonicalIpv4Literal(const QString& host)
{
    const QStringList parts = host.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    if (parts.isEmpty() || parts.size() > 4)
        return false;
    bool hasNonDecimalOrShorthand = (parts.size() != 4);
    for (const QString& p : parts) {
        if (p.isEmpty())
            return true;
        if (p.startsWith(QLatin1String("0x"))) {
            if (p.size() <= 2)
                return false;
            for (int i = 2; i < p.size(); ++i) {
                const QChar c = p.at(i);
                if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
                      (c >= QLatin1Char('a') && c <= QLatin1Char('f')))) {
                    return false;
                }
            }
            hasNonDecimalOrShorthand = true;
            continue;
        }
        for (int i = 0; i < p.size(); ++i) {
            const QChar c = p.at(i);
            if (c < QLatin1Char('0') || c > QLatin1Char('9'))
                return false;
        }
        if (p.size() > 1 && p.startsWith(QLatin1Char('0')))
            hasNonDecimalOrShorthand = true;
    }
    return hasNonDecimalOrShorthand;
}

bool BrowserFetch::isSafeExternalHttpUrl(const QUrl& url)
{
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")))
        return false;
    if (!url.userInfo().isEmpty())
        return false;
    QString host = url.host().trimmed().toLower();
    while (host.endsWith(QLatin1Char('.')))
        host.chop(1);
    if (host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']')))
        host = host.mid(1, host.size() - 2);
    if (host.isEmpty() || host == QLatin1String("localhost") || host.endsWith(QLatin1String(".localhost")) ||
        host.endsWith(QLatin1String(".local")) || host.endsWith(QLatin1String(".internal")) ||
        host.endsWith(QLatin1String(".home.arpa"))) {
        return false;
    }
    // 拦截 IPv6 zone-id（如 fe80::1%25eth0）和非标准 IPv4 字面量（十进制/十六进制/八进制/简写）
    if (host.contains(QLatin1Char('%')) || looksLikeNonCanonicalIpv4Literal(host))
        return false;
    QHostAddress addr;
    if (addr.setAddress(host)) {
        if (addr.isLoopback() || addr.isNull() || addr.isLinkLocal() || addr.isMulticast() || addr.isBroadcast())
            return false;
        bool isV4 = false;
        const quint32 v4 = addr.toIPv4Address(&isV4);
        if (isV4)
            return !isPrivateOrSpecialIpv4(v4);
        if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
            const auto ipv6 = addr.toIPv6Address();
            // Unique Local (fc00::/7) 与 Link-Local (fe80::/10)
            if ((ipv6[0] & 0xFE) == 0xFC || (ipv6[0] == 0xFE && (ipv6[1] & 0xC0) == 0x80))
                return false;
            // NAT64 well-known (64:ff9b::/96) 与 local-use (64:ff9b:1::/48)
            if (ipv6[0] == 0x00 && ipv6[1] == 0x64 && ipv6[2] == 0xFF && ipv6[3] == 0x9B)
                return false;
            // 6to4 (2002::/16)：内嵌 IPv4 在 ipv6[2..5]
            if (ipv6[0] == 0x20 && ipv6[1] == 0x02) {
                const quint32 embedded = (static_cast<quint32>(ipv6[2]) << 24) |
                                         (static_cast<quint32>(ipv6[3]) << 16) |
                                         (static_cast<quint32>(ipv6[4]) << 8) |
                                         static_cast<quint32>(ipv6[5]);
                if (isPrivateOrSpecialIpv4(embedded))
                    return false;
            }
            // Teredo (2001:0000::/32)
            if (ipv6[0] == 0x20 && ipv6[1] == 0x01 && ipv6[2] == 0x00 && ipv6[3] == 0x00)
                return false;
            // IPv4-compatible / deprecated ::/96（除已被 isNull/isLoopback 拦截的 :: 与 ::1）
            bool prefix96Zero = true;
            for (int i = 0; i < 12; ++i) {
                if (ipv6[i] != 0) {
                    prefix96Zero = false;
                    break;
                }
            }
            if (prefix96Zero)
                return false;
        }
    }
    return true;
}

bool isSafeExternalHttpUrl(const QUrl& url)
{
    return BrowserFetch::isSafeExternalHttpUrl(url);
}

BrowserFetch::BrowserFetch(QObject* parent) : QObject(parent)
{
    m_killTimer = new QTimer(this);
    m_killTimer->setSingleShot(true);
    // 只有一张表：到点只杀「此刻挂在这个对象上的那个进程」。谁来起表、谁负责停表 ——
    // cleanup() 与 finished/errorOccurred 都会停，所以不会误杀下一次尝试的进程。
    connect(m_killTimer, &QTimer::timeout, this, [this] {
        if (m_proc != nullptr && m_proc->state() != QProcess::NotRunning) {
            m_timedOut = true;
#ifdef Q_OS_WIN
            const qint64 pid = m_proc->processId();
            if (pid > 0)
                QProcess::startDetached(QStringLiteral("taskkill"), { QStringLiteral("/F"), QStringLiteral("/T"), QStringLiteral("/PID"), QString::number(pid) });
#else
            const qint64 pid = m_proc->processId();
            if (pid > 0)
                ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
            m_proc->kill();  // 触发 finished，交给统一收尾
        }
    });
}

BrowserFetch::~BrowserFetch()
{
    cleanup();
}

void BrowserFetch::cleanup()
{
    // 死线表一定要停：它捕获的是「当前这次尝试」，表停不下来就会在后续请求上开杀
    if (m_killTimer != nullptr)
        m_killTimer->stop();

    const QString profileToClean = std::move(m_profileDir);
    m_profileDir.clear();

    if (m_proc != nullptr) {
        /**
         * **不等**进程退出。
         *
         * 原来这里是 `kill(); waitForFinished(3000);`，而 `get()` 每次开新请求前都会先
         * cleanup()：只要上一次是超时被杀、或浏览器正在自更新，界面就会白屏最多 3 秒
         * （审查 P0-5）。现在把"回收"交给 `finished`，自己立刻返回。
         */
        QProcess* dying = m_proc;
        m_proc = nullptr;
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
            // 兜底：kill 之后正常情况下一定有 finished；卡在不可中断状态时 5 秒后自己删。
            // 以 dying 作为 context，进程对象先被删时这张表会自动取消，不会二次 delete。
            QTimer::singleShot(5000, dying, &QObject::deleteLater);
        } else {
            dying->deleteLater();
        }
    }

    if (!profileToClean.isEmpty())
        removeProfileDirWithRetry(profileToClean);
}

void BrowserFetch::abort()
{
    ++m_generation;
    cleanup();
}

void BrowserFetch::get(const QUrl& url, int attempts, const QMap<QString, QString>& headers)
{
    ++m_generation;
    purgeStaleProfilesOnce();
    cleanup();
    m_timedOut = false;
    if (!isSafeExternalHttpUrl(url)) {
        QMetaObject::invokeMethod(
            this, [this] { emit finished(false, {}, tr("拒绝访问非 HTTP/HTTPS 协议地址")); }, Qt::QueuedConnection);
        return;
    }
    m_url = url;
    m_headers = headers;
    m_attempts = std::max(1, attempts);

    m_candidates.clear();
    for (const auto& path : candidateBrowsers()) {
        if (!path.isEmpty() && QFileInfo::exists(path))
            m_candidates << path;
    }
    m_candidateIndex = 0;
    attemptOnce(m_attempts);
}

void BrowserFetch::attemptOnce(int remaining)
{
    const QString browser = m_candidates.value(m_candidateIndex);
    if (browser.isEmpty()) {
        emit finished(false, {}, tr("本机没有找到 Edge / Chrome，无法使用浏览器通道"));
        return;
    }

    /**
     * **每次尝试都用全新的 profile 目录**。
     *
     * 踩过的坑（2026-11-01）：一开始整个对象共用一个 profile 目录，第二次请求时
     * 上一次的浏览器进程还没退干净，新进程判定"这个 profile 已被占用"，直接把工作
     * 交接给老进程然后**自己退出码 21、stdout 为空** —— 界面上就是
     * 「浏览器没有返回内容（退出码 21）」。改成一次一个目录就再没出现过。
     */
    static std::atomic<int> counter{ 0 };
    const QString profileDir = QDir::tempPath() + QStringLiteral("/atlas-hall-browser-%1-%2")
                                                        .arg(QCoreApplication::applicationPid())
                                                        .arg(++counter);
    QDir().mkpath(profileDir);
    QFile::setPermissions(profileDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    m_profileDir = profileDir;

    /**
     * 页面里用 XHR 取，而不是让浏览器直接打开 API 地址。
     *
     * 原因（2026-11-02 实测）：直接 `--dump-dom <API URL>` 是"一锤子买卖"——
     * 这条链路约 1/3 概率 `ERR_CONNECTION_RESET`，一旦撞上就得整体重开浏览器进程，
     * 用户看到的就是「更新数据」失败；更糟的是重试过程中进程被杀，会被报成
     * 「浏览器进程崩溃（退出码 62097）」这种看不懂的话。
     *
     * 改成页面内 XHR 之后：一次进程内可以退避重试、能读到真实 HTTP 状态码、
     * 4xx 不必重试（鉴权/参数问题重试也没用），失败原因也能说人话。
     *
     * 注意**不能**加 `?_r=N` 之类的防缓存参数：PostgREST 对未知查询参数直接
     * 返回 `PGRST100 / unexpected param`（400），重试反而全灭。
     */
    // URL 与请求头均以 JSON 字面量塞进页面（顺带处理引号/反斜杠）；"</" 转义防止截断脚本
    auto urlLiteral = QString::fromUtf8(QJsonDocument(QJsonArray{ m_url.toString() }).toJson(QJsonDocument::Compact));
    urlLiteral = urlLiteral.mid(1, urlLiteral.size() - 2);
    urlLiteral.replace(QLatin1String("</"), QLatin1String("<\\/"));

    QJsonObject headersObj;
    for (auto it = m_headers.constBegin(); it != m_headers.constEnd(); ++it)
        headersObj.insert(it.key(), it.value());
    auto headersLiteral = QString::fromUtf8(QJsonDocument(headersObj).toJson(QJsonDocument::Compact));
    headersLiteral.replace(QLatin1String("</"), QLatin1String("<\\/"));

    QString page = QStringLiteral(R"(<!doctype html>
<html><head><meta charset="utf-8"><title>Atlas fetch</title></head>
<body><pre id="bf">pending</pre>
<script>
const URL = %1;
const HEADERS = %2;
const MAX = 3;
let tries = 0;
function finish(o) { document.getElementById('bf').textContent = JSON.stringify(o); }
async function go() {
  tries++;
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), 20000);
  try {
    // redirect: 'manual' 防止无头浏览器在校验前自动跟随 3xx 跳转到内网/回环地址
    const res = await fetch(URL, { method: 'GET', headers: HEADERS, redirect: 'manual', signal: ctrl.signal });
    clearTimeout(timer);
    if (res.type === 'opaqueredirect' || (res.status >= 300 && res.status < 400)) {
      return finish({ ok: false, status: res.status || 302, redirected: true, tries: tries, finalUrl: res.url || URL, body: '' });
    }
    const body = await res.text();
    const enc = btoa(unescape(encodeURIComponent(body)));
    const finalUrl = res.url || '';
    if (res.status >= 200 && res.status < 300) return finish({ ok: true, status: res.status, tries: tries, finalUrl: finalUrl, body: enc });
    // 4xx 是"路通了但请求不对"（鉴权/参数），重试没有意义
    if (res.status >= 400 && res.status < 500) return finish({ ok: false, status: res.status, tries: tries, finalUrl: finalUrl, body: enc });
  } catch (_) {
    clearTimeout(timer);
  }
  if (tries < MAX) { setTimeout(go, 300 * tries); return; }
  finish({ ok: false, status: 0, tries: tries, body: '' });
}
go();
</script></body></html>)")
                       .arg(urlLiteral, headersLiteral);

    const QString pagePath = QDir(profileDir).filePath(QStringLiteral("fetch.html"));
    QFile pageFile(pagePath);
    if (!pageFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QDir(profileDir).removeRecursively();
        emit finished(false, {}, tr("无法写入浏览器通道的临时页面"));
        return;
    }
    pageFile.write(page.toUtf8());
    pageFile.close();

    // 尊重用户配置的大厅代理（手动/系统/环境变量），仅在明确直连时才传 --no-proxy-server
    QString proxyArg = QStringLiteral("--no-proxy-server");
    const auto proxyInfo = resolveHallProxy(m_url.host());
    if (proxyInfo.proxy.type() != QNetworkProxy::NoProxy && !proxyInfo.proxy.hostName().isEmpty() && proxyInfo.proxy.port() > 0) {
        if (!proxyInfo.proxy.user().isEmpty() || !proxyInfo.proxy.password().isEmpty()) {
            qWarning() << "BrowserFetch: headless Chromium --proxy-server does not support inline proxy credentials; auth may fail";
        }
        const QString scheme = (proxyInfo.proxy.type() == QNetworkProxy::Socks5Proxy) ? QStringLiteral("socks5") : QStringLiteral("http");
        proxyArg = QStringLiteral("--proxy-server=%1://%2:%3").arg(scheme, proxyInfo.proxy.hostName()).arg(proxyInfo.proxy.port());
    }

    m_proc = new QProcess(this);
    m_proc->setProgram(browser);
    m_proc->setArguments({
        QStringLiteral("--headless=new"),
        QStringLiteral("--disable-gpu"),
        // 关掉 QUIC：这台网络到目标主机的 QUIC 会报 ERR_QUIC_PROTOCOL_ERROR，
        // 走 TCP + ECH 才是能通的那条；关掉省一次失败往返
        QStringLiteral("--disable-quic"),
        proxyArg,
        // 图床/接口不一定都带 Access-Control-Allow-Origin；一次性空白 profile，关掉无副作用
        QStringLiteral("--disable-web-security"),
        QStringLiteral("--no-first-run"),
        QStringLiteral("--no-default-browser-check"),
        QStringLiteral("--disable-extensions"),
        QStringLiteral("--disable-background-networking"),
        QStringLiteral("--disable-component-update"),
        QStringLiteral("--disable-sync"),
        QStringLiteral("--mute-audio"),
        QStringLiteral("--user-data-dir=%1").arg(profileDir),
        // 留给 XHR 三次尝试（含退避）和 2.5 MB 级响应体。
        // 重试时给更大的预算：整库列表约 2.5 MB，线慢时 25 秒不够，页面会停在 pending
        QStringLiteral("--virtual-time-budget=%1").arg(remaining < m_attempts ? 45000 : 25000),
        QStringLiteral("--dump-dom"),
        QUrl::fromLocalFile(pagePath).toString(),
    });

#ifndef Q_OS_WIN
    m_proc->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
    m_killTimer->start(60000);
    QProcess* proc = m_proc;

    connect(m_proc, &QProcess::finished, this, [this, remaining, proc](int code, QProcess::ExitStatus status) {
        m_killTimer->stop();
        if (m_proc == nullptr || m_proc != proc)
            return;

        constexpr qint64 kMaxBrowserStdoutBytes = 32 * 1024 * 1024;
        const QByteArray out = m_proc->read(kMaxBrowserStdoutBytes);
        const QString err = QString::fromLocal8Bit(m_proc->readAllStandardError());
        cleanup();

        const auto payload = extractPre(out);
        const auto document = QJsonDocument::fromJson(payload);
        if (document.isObject()) {
            const auto object = document.object();
            const int httpStatus = object.value(QStringLiteral("status")).toInt();
            const auto body = QByteArray::fromBase64(object.value(QStringLiteral("body")).toString().toLatin1());

            const QString finalUrlStr = object.value(QStringLiteral("finalUrl")).toString().trimmed();
            if (object.value(QStringLiteral("redirected")).toBool() ||
                (!finalUrlStr.isEmpty() && !isSafeExternalHttpUrl(QUrl(finalUrlStr)))) {
                emit finished(false, {}, tr("拒绝不安全的重定向目标：%1").arg(finalUrlStr));
                return;
            }
            if (object.value(QStringLiteral("ok")).toBool()) {
                emit finished(true, body, {});
                return;
            }

            if (httpStatus >= 400 && httpStatus < 500) {
                // 鉴权/参数问题：把服务端的话原样带出去，别让用户去猜
                QString detail = QString::fromUtf8(body);
                if (const auto parsed = QJsonDocument::fromJson(body); parsed.isObject())
                    detail = parsed.object().value(QStringLiteral("message")).toString(detail);
                emit finished(false, {},
                              tr("HTTP %1：%2").arg(httpStatus).arg(detail.isEmpty() ? tr("请求被拒绝") : detail));
                return;
            }

            // 5xx / 连不上：还是整段重开一次（页面内已经试过 %1 次）
            const QString reason = httpStatus == 0
                                       ? tr("连接被重置或超时（页面内已重试 %1 次）")
                                             .arg(object.value(QStringLiteral("tries")).toInt())
                                       : tr("服务端返回 HTTP %1").arg(httpStatus);
            if (remaining > 1) {
                const quint64 gen = m_generation;
                QTimer::singleShot(400, this, [this, remaining, gen] {
                    if (m_generation == gen)
                        attemptOnce(remaining - 1);
                });
                return;
            }
            emit finished(false, {}, reason);
            return;
        }

        /**
         * 页面跑起来了、但 `<pre>` 还是 `pending`：虚拟时间预算先到，XHR 没回来。
         *
         * 以前这种情况被归到「浏览器没有返回内容（退出码 0）」—— 退出码 0 意味着浏览器
         * 正常结束了，看起来像"浏览器坏了"，实际只是这次没等够，重试一次往往就有。
         */
        if (payload.trimmed() == QLatin1String("pending")) {
            if (remaining > 1) {
                const quint64 gen = m_generation;
                QTimer::singleShot(400, this, [this, remaining, gen] {
                    if (m_generation == gen)
                        attemptOnce(remaining - 1);
                });
                return;
            }
            emit finished(false, {},
                          tr("页面在预算时间内没跑完（数据量大或线路慢，已尝试 %1 次）").arg(m_attempts));
            return;
        }

        /**
         * 浏览器**一个字节都没吐**（stdout 为空、退出码 0）：命令行没问题、页面也在，
         * 但它把活儿交给了别人（Edge 自更新 / 已有实例接管 / 企业策略）。
         * 本机还有另一个浏览器（Chrome）时换过去，比在同一个 exe 上重试三次有用。
         */
        if (out.isEmpty() && remaining > 1 && m_candidateIndex + 1 < m_candidates.size()) {
            ++m_candidateIndex;
            const quint64 gen = m_generation;
                QTimer::singleShot(400, this, [this, remaining, gen] {
                    if (m_generation == gen)
                        attemptOnce(remaining - 1);
                });
            return;
        }

        // 连页面都没跑起来：退回进程层面的诊断
        QString reason;
        if (err.contains(QLatin1String("ERR_CONNECTION_RESET")))
            reason = tr("连接被重置（常见的间歇性阻断）");
        else if (err.contains(QLatin1String("ERR_QUIC_PROTOCOL_ERROR")))
            reason = tr("QUIC 握手失败（已关 QUIC，通常重试即可）");
        else if (err.contains(QLatin1String("ERR_INTERNET_DISCONNECTED")))
            reason = tr("系统提示没有网络连接");
        else if (status == QProcess::CrashExit)
            reason = tr("浏览器进程被系统终止（退出码 %1）").arg(code);
        else if (out.isEmpty())
            reason = tr("浏览器没有返回内容（退出码 %1）").arg(code);
        else
            reason = tr("浏览器返回的页面里没有结果节点（退出码 %1，DOM %2 字节）").arg(code).arg(out.size());

        // 把浏览器的 stderr 尾巴带上：退出码 21 这种没有上下文的数字，光看没用
        QString tail = err;
        const int keep = 240;
        if (tail.size() > keep)
            tail = QStringLiteral("…") + tail.right(keep);
        tail = tail.simplified();
        if (!tail.isEmpty())
            reason += QStringLiteral("｜%1").arg(tail);

        const bool wasTimeout = m_timedOut;
        m_timedOut = false;
        if (remaining > 1 && !wasTimeout) {
            const quint64 gen = m_generation;
                QTimer::singleShot(400, this, [this, remaining, gen] {
                    if (m_generation == gen)
                        attemptOnce(remaining - 1);
                });
            return;
        }
        emit finished(false, {}, reason);
    });

    connect(m_proc, &QProcess::errorOccurred, this, [this, remaining, proc](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;  // 其它错误由 finished 统一处理
        if (m_proc == nullptr || m_proc != proc)
            return;
        m_killTimer->stop();
        cleanup();
        if (m_candidateIndex + 1 < m_candidates.size()) {
            ++m_candidateIndex;
            const quint64 gen = m_generation;
            QTimer::singleShot(100, this, [this, remaining, gen] {
                if (m_generation == gen)
                    attemptOnce(remaining);
            });
            return;
        }
        emit finished(false, {}, tr("浏览器启动失败：%1").arg(m_url.toString()));
    });

    m_proc->start();
}

}  // namespace maps
