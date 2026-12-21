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
#include "HallProxy.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>
#include <QList>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QSettings>
#include <QTcpSocket>
#include <QThreadPool>
#include <QUrl>

#include "Application.h"
#include "settings/SettingsObject.h"

namespace maps {
namespace {

/// 环境变量里的代理（大小写都认，ALL_PROXY 兜底）
QString fromEnvironment()
{
    static const char* keys[] = { "HTTPS_PROXY", "https_proxy", "HTTP_PROXY", "http_proxy", "ALL_PROXY", "all_proxy" };
    for (const char* key : keys) {
        const QString value = qEnvironmentVariable(key).trimmed();
        if (!value.isEmpty())
            return value;
    }
    return {};
}

/// `host:port` 补成 `http://host:port`；空串返回空
QString normalizeProxyUrl(const QString& raw)
{
    const QString value = raw.trimmed();
    if (value.isEmpty())
        return {};
    if (value.contains(QStringLiteral("://")))
        return value;
    return QStringLiteral("http://%1").arg(value);
}

/// 常见的代理端口（Clash / v2rayN / sing-box 默认**不开**系统代理，也不写环境变量）
constexpr int kLocalProxyPorts[] = { 7890, 7897, 7891, 10808, 10809, 1080, 2080, 2081, 8889, 4780 };

/**
 * 一批候选里挑出**第一个真有人监听**的。
 *
 * 为什么需要：Clash / v2rayN / sing-box 默认不开「系统代理」、也不写环境变量，
 * 而它们确实在 127.0.0.1 上开着 HTTP 入口。只读环境变量 + 注册表的话，
 * 用户明明开着代理，启动器却报「没有检测到代理」。
 *
 * 实现上一次性全部 connectToHost，再按总预算顺序等第一个连上的 —— 以前是
 * 每个候选各 waitForConnected(600/900)，最坏 2.4 秒全卡在 GUI 线程上。
 *
 * 仍然是**同步**的：调用方拿到 HallProxyInfo 就要立刻配置 QNAM，异步化要改 HallAPI
 * 取到代理之后才发请求的时序；这里先把最坏耗时压到一个预算内。
 */
QString firstAlive(const QStringList& candidates)
{
    if (candidates.isEmpty())
        return {};

    // 并行竞速探活：全部候选同时 connectToHost，谁先连上立刻返回；
    // 所有候选均拒绝或达到 250ms 总预算立即结束，避免前一个挂起端口耗尽预算并卡顿 UI。
    constexpr int BUDGET_MS = 250;
    QEventLoop loop;
    QList<QTcpSocket*> sockets;
    sockets.reserve(candidates.size());

    QString found;
    int pending = 0;

    for (const auto& candidate : candidates) {
        const QUrl parsed(candidate);
        if (!parsed.isValid() || parsed.host().isEmpty())
            continue;
        auto* socket = new QTcpSocket();
        sockets.append(socket);
        ++pending;
        QObject::connect(socket, &QTcpSocket::connected, &loop, [&found, candidate, &loop] {
            if (found.isEmpty()) {
                found = candidate;
                loop.quit();
            }
        });
        QObject::connect(socket, &QTcpSocket::errorOccurred, &loop, [&pending, &loop](QAbstractSocket::SocketError) {
            if (--pending <= 0)
                loop.quit();
        });
        const int defaultPort = (parsed.scheme() == QLatin1String("socks5") || parsed.scheme() == QLatin1String("socks5h"))
                                    ? 1080
                                    : (parsed.scheme() == QLatin1String("https") ? 443 : 80);
        const int port = parsed.port(defaultPort);
        if (port < 1 || port > 65535) {
            sockets.removeLast();
            --pending;
            socket->deleteLater();
            continue;
        }
        socket->connectToHost(parsed.host(), static_cast<quint16>(port));
    }

    if (pending > 0 && found.isEmpty()) {
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(BUDGET_MS);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }

    for (auto* socket : sockets) {
        socket->disconnect();
        socket->abort();
    }
    qDeleteAll(sockets);
    return found;
}

/// Windows「Internet 选项 → 局域网设置」里那个代理（浏览器用的就是它）
QString fromWindowsSystemProxy()
{
#ifdef Q_OS_WIN
    QSettings ie(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings"),
                 QSettings::NativeFormat);
    if (ie.value(QStringLiteral("ProxyEnable")).toInt() != 1)
        return {};

    const QString raw = ie.value(QStringLiteral("ProxyServer")).toString().trimmed();
    if (raw.isEmpty())
        return {};

    // 可能是 "a=b;c=d" 的分协议写法，也可能只是 "host:port"
    const auto parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    QString socksFallback;
    for (const auto& part : parts) {
        const QString entry = part.trimmed();
        const int eq = entry.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString scheme = entry.left(eq).trimmed().toLower();
        const QString value = entry.mid(eq + 1).trimmed();
        if (scheme == QLatin1String("http") || scheme == QLatin1String("https"))
            return value;
        if (scheme == QLatin1String("socks") && !value.isEmpty() && socksFallback.isEmpty())
            socksFallback = QStringLiteral("socks5://") + value;
    }
    if (!socksFallback.isEmpty())
        return socksFallback;
    const QString first = parts.isEmpty() ? QString() : parts.first().trimmed();
    return first.contains(QLatin1Char('=')) ? QString() : first;
#else
    return {};
#endif
}

QNetworkProxy makeProxy(const QString& url)
{
    const QUrl parsed(url);
    const QString scheme = parsed.scheme().toLower();
    const bool isSocks5 = scheme == QLatin1String("socks5") || scheme == QLatin1String("socks5h");
    const auto type = isSocks5 ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy;
    const int defaultPort = isSocks5 ? 1080 : 8080;
    QNetworkProxy proxy(type, parsed.host(), static_cast<quint16>(parsed.port(defaultPort)));
    if (!parsed.userName().isEmpty())
        proxy.setUser(parsed.userName());
    if (!parsed.password().isEmpty())
        proxy.setPassword(parsed.password());
    return proxy;
}

/// 解析结果缓存：探活要建 TCP，不能每个请求都跑（AIO 的 INFO_TTL 也是 10s）
HallProxyInfo g_cachedProxy;
QString g_cachedKey;
qint64 g_cachedAt = 0;
/// 缓存是进程级的全局状态，解析函数可能被多个对象调用（大厅页 / 详情对话框）：
/// 读写都要过这把锁，否则解析结果可能被写到一半读走
QMutex g_cachedMutex;

HallProxyInfo direct(const QString& from, const QString& note)
{
    HallProxyInfo info;
    info.proxy = QNetworkProxy(QNetworkProxy::NoProxy);
    info.from = from;
    info.note = note;
    return info;
}

HallProxyInfo usingProxy(const QString& url, const QString& from, const QString& note)
{
    HallProxyInfo info;
    info.url = url;
    info.proxy = makeProxy(url);
    info.from = from;
    info.note = note;
    return info;
}

}  // namespace

bool shouldBypassProxy(const QString& host)
{
    QString lower = host.trimmed().toLower();
    if (lower.startsWith(QLatin1Char('[')) && lower.endsWith(QLatin1Char(']')))
        lower = lower.mid(1, lower.size() - 2);
    if (lower.isEmpty())
        return false;
    if (lower == QLatin1String("localhost") || lower.endsWith(QLatin1String(".localhost")) ||
        lower == QLatin1String("::1") || lower == QLatin1String("0.0.0.0"))
        return true;
    if (lower.startsWith(QLatin1String("127.")) || lower.startsWith(QLatin1String("10.")) ||
        lower.startsWith(QLatin1String("192.168.")) || lower.startsWith(QLatin1String("169.254.")))
        return true;
    // 172.16.0.0/12 与 CGNAT 100.64.0.0/10
    if (lower.startsWith(QLatin1String("172.")) || lower.startsWith(QLatin1String("100."))) {
        const QStringList parts = lower.split(QLatin1Char('.'));
        if (parts.size() >= 2) {
            bool ok = false;
            const int second = parts.at(1).toInt(&ok);
            if (ok && lower.startsWith(QLatin1String("172.")) && second >= 16 && second <= 31)
                return true;
            if (ok && lower.startsWith(QLatin1String("100.")) && second >= 64 && second <= 127)
                return true;
        }
    }
    // IPv6 ULA (fc00::/7) 与 Link-Local (fe80::/10)
    if (lower.startsWith(QLatin1String("fc")) || lower.startsWith(QLatin1String("fd")) ||
        lower.startsWith(QLatin1String("fe8")) || lower.startsWith(QLatin1String("fe9")) ||
        lower.startsWith(QLatin1String("fea")) || lower.startsWith(QLatin1String("feb"))) {
        if (lower.contains(QLatin1Char(':')))
            return true;
    }

    const QString noProxy = qEnvironmentVariable("NO_PROXY").isEmpty() ? qEnvironmentVariable("no_proxy")
                                                                      : qEnvironmentVariable("NO_PROXY");
    if (noProxy.trimmed().isEmpty())
        return false;
    for (const auto& raw : noProxy.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        QString entry = raw.trimmed().toLower();
        if (entry == QLatin1String("*"))
            return true;
        if (entry.startsWith(QLatin1String("*.")))
            entry = entry.mid(2);
        else if (entry.startsWith(QLatin1Char('.')))
            entry = entry.mid(1);
        if (entry.isEmpty())
            continue;
        if (lower == entry || lower.endsWith(QLatin1String(".") + entry))
            return true;
    }
    return false;
}

static quint64 g_cacheEpoch = 0;

QString sanitizeProxyUrlForNote(const QString& rawUrl)
{
    const QUrl parsed(rawUrl);
    if (!parsed.isValid() || parsed.userInfo().isEmpty())
        return rawUrl;
    return parsed.toString(QUrl::RemoveUserInfo);
}

void invalidateHallProxyCache()
{
    QMutexLocker locker(&g_cachedMutex);
    ++g_cacheEpoch;
    g_cachedAt = 0;
    g_cachedKey.clear();
}

HallProxyInfo resolveHallProxy(const QString& host)
{
    // 本机 / 内网 / NO_PROXY：一律直连（代理接这种目标只会 502）
    if (shouldBypassProxy(host))
        return direct(QStringLiteral("none"), QStringLiteral("本机/内网地址，不走代理"));

    auto* app = APPLICATION_DYN;
    auto* settings = app != nullptr ? app->settings() : nullptr;
    const QString mode = settings != nullptr ? settings->get("MapHallProxyMode").toString() : QStringLiteral("auto");
    const QString manualUrl = settings != nullptr ? settings->get("MapHallProxyUrl").toString() : QString();
    const QString cacheKey = mode + QLatin1Char('|') + manualUrl;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    {
        QMutexLocker locker(&g_cachedMutex);
        if (g_cachedAt != 0 && now - g_cachedAt < 10000 && g_cachedKey == cacheKey)
            return g_cachedProxy;
    }

    const auto remember = [now, &cacheKey](const HallProxyInfo& info) {
        QMutexLocker locker(&g_cachedMutex);
        g_cachedProxy = info;
        g_cachedKey = cacheKey;
        g_cachedAt = now;
        return info;
    };

    if (mode == QLatin1String("off"))
        return remember(direct(QStringLiteral("none"), QStringLiteral("已关闭大厅代理（直连）")));

    if (mode == QLatin1String("manual")) {
        const QString url = normalizeProxyUrl(manualUrl);
        if (url.isEmpty())
            return remember(direct(QStringLiteral("none"), QStringLiteral("手动模式但没填地址，按直连处理")));
        return remember(usingProxy(url, QStringLiteral("manual"), QStringLiteral("手动代理 %1").arg(sanitizeProxyUrlForNote(url))));
    }

    // auto：环境变量 → 系统代理 → 本机常见端口，按这个优先级挑第一个真有人监听的。
    // 环境变量也要探活：用户说"我没开代理"时，那个地址往往是别的程序留下的。
    const QString env = normalizeProxyUrl(fromEnvironment());
    const QString system = normalizeProxyUrl(fromWindowsSystemProxy());

    QStringList candidates;
    if (!env.isEmpty())
        candidates << env;
    if (!system.isEmpty() && !candidates.contains(system))
        candidates << system;
    for (int port : kLocalProxyPorts) {
        const bool isSocksPort = (port == 1080 || port == 7891 || port == 10808);
        const QString url = QStringLiteral("%1://127.0.0.1:%2").arg(isSocksPort ? QStringLiteral("socks5") : QStringLiteral("http")).arg(port);
        if (!candidates.contains(url))
            candidates << url;
    }

    const QString alive = firstAlive(candidates);
    if (!alive.isEmpty()) {
        if (alive == env)
            return remember(usingProxy(alive, QStringLiteral("env"), QStringLiteral("环境变量代理 %1").arg(sanitizeProxyUrlForNote(alive))));
        if (alive == system)
            return remember(usingProxy(alive, QStringLiteral("system"), QStringLiteral("系统代理 %1").arg(sanitizeProxyUrlForNote(alive))));
        return remember(usingProxy(alive, QStringLiteral("local-port"),
                                   QStringLiteral("自动发现的本地代理 %1").arg(alive)));
    }

    const QString stale = env.isEmpty() ? system : env;
    return remember(direct(QStringLiteral("none"),
                           stale.isEmpty() ? QStringLiteral("没有检测到代理（直连）")
                                           : QStringLiteral("检测到 %1 但连不上它，按直连处理").arg(sanitizeProxyUrlForNote(stale))));
}

void resolveHallProxyAsync(const QString& host, QObject* receiver, std::function<void(const HallProxyInfo&)> callback)
{
    if (!callback)
        return;
    // 在调用线程（GUI 线程）先读取设置快照，避免工作线程并发读取全局 SettingsObject
    auto* app = APPLICATION_DYN;
    auto* settings = app != nullptr ? app->settings() : nullptr;
    const QString mode = settings != nullptr ? settings->get("MapHallProxyMode").toString() : QStringLiteral("auto");
    const QString manualUrl = settings != nullptr ? settings->get("MapHallProxyUrl").toString() : QString();

    const QPointer<QObject> guard(receiver);
    QThreadPool::globalInstance()->start([host, mode, manualUrl, guard, cb = std::move(callback)]() mutable {
        HallProxyInfo info;
        if (shouldBypassProxy(host)) {
            info = direct(QStringLiteral("bypass"), QStringLiteral("本地或免代理地址，直连"));
        } else if (mode == QLatin1String("off")) {
            info = direct(QStringLiteral("none"), QStringLiteral("已关闭大厅代理（直连）"));
        } else if (mode == QLatin1String("manual")) {
            const QString url = normalizeProxyUrl(manualUrl);
            info = url.isEmpty() ? direct(QStringLiteral("none"), QStringLiteral("手动模式但没填地址，按直连处理"))
                                 : usingProxy(url, QStringLiteral("manual"), QStringLiteral("手动代理 %1").arg(sanitizeProxyUrlForNote(url)));
        } else {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            bool hit = false;
            const QString cacheKey = mode + QLatin1Char('|') + manualUrl;
            quint64 startEpoch = 0;
            {
                QMutexLocker locker(&g_cachedMutex);
                startEpoch = g_cacheEpoch;
                if (g_cachedAt > 0 && now - g_cachedAt < 10000 && g_cachedKey == cacheKey) {
                    info = g_cachedProxy;
                    hit = true;
                }
            }
            if (!hit) {
                const QString env = normalizeProxyUrl(fromEnvironment());
                const QString system = normalizeProxyUrl(fromWindowsSystemProxy());
                QStringList candidates;
                if (!env.isEmpty())
                    candidates << env;
                if (!system.isEmpty() && !candidates.contains(system))
                    candidates << system;
                for (int port : kLocalProxyPorts) {
                    const bool isSocksPort = (port == 1080 || port == 7891 || port == 10808);
                    const QString url = QStringLiteral("%1://127.0.0.1:%2")
                                            .arg(isSocksPort ? QStringLiteral("socks5") : QStringLiteral("http"))
                                            .arg(port);
                    if (!candidates.contains(url))
                        candidates << url;
                }
                const QString alive = firstAlive(candidates);
                if (!alive.isEmpty()) {
                    if (alive == env)
                        info = usingProxy(alive, QStringLiteral("env"), QStringLiteral("环境变量代理 %1").arg(sanitizeProxyUrlForNote(alive)));
                    else if (alive == system)
                        info = usingProxy(alive, QStringLiteral("system"), QStringLiteral("系统代理 %1").arg(sanitizeProxyUrlForNote(alive)));
                    else
                        info = usingProxy(alive, QStringLiteral("local-port"), QStringLiteral("自动发现的本地代理 %1").arg(alive));
                } else {
                    const QString stale = env.isEmpty() ? system : env;
                    info = direct(QStringLiteral("none"),
                                  stale.isEmpty() ? QStringLiteral("没有检测到代理（直连）")
                                                  : QStringLiteral("检测到 %1 但连不上它，按直连处理").arg(sanitizeProxyUrlForNote(stale)));
                }
                QMutexLocker locker(&g_cachedMutex);
                if (g_cacheEpoch == startEpoch) {
                    g_cachedProxy = info;
                    g_cachedKey = cacheKey;
                    g_cachedAt = now;
                }
            }
        }
        // 通过主线程 QCoreApplication 派发，再在主线程检查 QPointer，避免工作线程解引用已析构对象
        if (auto* appObj = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                appObj,
                [guard, cb = std::move(cb), info]() mutable {
                    if (!guard.isNull())
                        cb(info);
                },
                Qt::QueuedConnection);
        }
    });
}

}  // namespace maps
