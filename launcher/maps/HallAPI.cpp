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
#include "HallAPI.h"

#include <QCoreApplication>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QJsonObject>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

#include <algorithm>

#include "Application.h"
#include "settings/SettingsObject.h"
#include "BrowserFetch.h"
#include "HallCache.h"
#include "HallJsonParser.h"
#include "HallProvider.h"
#include "HallProxy.h"
#include "HallQueryBuilder.h"

namespace maps {
namespace {

/// 单次请求的超时。站点在部分网络下只握手不回包，没有这个值对话框会一直转圈。
constexpr int REQUEST_TIMEOUT_MS = 15000;

/// 无 Application（无头单测）时读设置：拿不到就返回空，调用方按默认值走
QString settingString(const char* key)
{
    auto* app = APPLICATION_DYN;
    return app != nullptr ? app->settings()->get(key).toString() : QString();
}

/// 只给同步状态机内部用：slug / uuid / ledger_uuid 这类必定是字符串的字段
QString textOf(const QJsonValue& value)
{
    if (value.isString())
        return value.toString().trimmed();
    if (value.isDouble())
        return QString::number(value.toDouble());
    return {};
}

}  // namespace

QString hallErrorToString(HallError error)
{
    switch (error) {
        case HallError::None:
            return QStringLiteral("none");
        case HallError::Dns:
            return QStringLiteral("dns");
        case HallError::Tls:
            return QStringLiteral("tls");
        case HallError::Blocked:
            return QStringLiteral("blocked");
        case HallError::Timeout:
            return QStringLiteral("timeout");
        case HallError::Http:
            return QStringLiteral("http");
        case HallError::AuthChanged:
            return QStringLiteral("auth_changed");
        case HallError::BlockedByWaf:
            return QStringLiteral("blocked_by_waf");
        case HallError::Empty:
            return QStringLiteral("empty");
        case HallError::SchemaChanged:
            return QStringLiteral("schema_changed");
        case HallError::Parse:
            break;
    }
    return QStringLiteral("parse");
}

HallAPI::HallAPI(QObject* parent) : QObject(parent)
{
    // endpoint / anon key 走三层配置（随包 JSON → 本机覆盖文件 → 设置项），
    // 换域或轮换 key 不需要重新编译（整改 T6）。
    const auto provider = HallProvider::load();
    m_endpoint = provider.endpoint;
    m_anonKey = provider.anonKey;
    m_providerSource = provider.source;

    // 大厅走自己的出口：启动器全局代理常常被设成"直连"（meta/下载更快），
    // 而 *.supabase.co 反过来必须走代理 —— 两边需求相反，不能共用一个 NAM。
    m_nam = new QNetworkAccessManager(this);
    // 懒解析代理：构造时不探活本机端口，避免打开页面/读本地缓存时在 GUI 线程卡顿。
    // 真正需要发 Qt 网络请求时（send / probe / reviews）再解析。
    m_proxyNote = tr("自动检测");

    /**
     * 浏览器通道：不引入代理，也不自己实现 ECH —— 直接借本机的 Edge/Chrome。
     * 详见 BrowserFetch.h 的注释（实测：被封的是 SNI，不是 IP）。
     */
    m_browser = new BrowserFetch(this);
    connect(m_browser, &BrowserFetch::finished, this, [this](bool ok, const QByteArray& body, const QString& error) {
        m_browserBusy = false;
        if (!ok) {
            const QString msg = tr("浏览器通道也没拿到数据：%1").arg(error);
            if (isSyncRequest()) {
                finishSync(false, msg);
                return;
            }
            emit failed(HallError::Blocked, msg, m_lastUrl.toString());
            return;
        }
        m_browserPreferred = true;
        m_browserPreferredUntilMs = QDateTime::currentMSecsSinceEpoch() + 600000;  // 10 分钟后重新探测直连
        // 浏览器通道拿不到 Content-Range：评论总数由界面显示为"未知"，不编数字
        handlePayload(body, {});
    });

    // 本地快照：有的话，搜索/详情/评论全部走内存，不再发请求
    applySnapshot(HallCache::load());

    // 传输方式来自设置：auto（默认）/ network / browser
    const QString mode = settingString("MapHallTransport");
    if (mode == QLatin1String("network"))
        m_transport = Transport::Network;
    else if (mode == QLatin1String("browser"))
        m_transport = Transport::Browser;
    else
        m_transport = Transport::Auto;
}

qint64 HallAPI::libraryBytes() const
{
    return HallCache::sizeBytes();
}

void HallAPI::setTransport(Transport mode)
{
    m_transport = mode;
    if (mode == Transport::Network) {
        m_browserPreferred = false;
        m_browserPreferredUntilMs = 0;
    }
}

QString HallAPI::transportNote() const
{
    if (m_transport == Transport::Browser || m_browserPreferred)
        return tr("浏览器通道");
    return proxyNote();
}

void HallAPI::ensureProxyApplied()
{
    if (!m_proxyResolved)
        applyProxy();
}

void HallAPI::applyProxy()
{
    const QString host = QUrl(m_endpoint).host();
    const auto info = resolveHallProxy(host);
    m_nam->setProxy(info.proxy);
    m_proxyNote = info.note;
    m_proxyActive = !info.url.isEmpty();
    m_proxyResolved = true;
}

QString HallAPI::proxyNote() const
{
    if (!m_fallbackNote.isEmpty())
        return QStringLiteral("%1（%2）").arg(m_proxyNote, m_fallbackNote);
    return m_proxyNote;
}

void HallAPI::invalidateProxyCache()
{
    maps::invalidateHallProxyCache();
}

HallAPI::~HallAPI()
{
    abort();
}

void HallAPI::reloadProvider()
{
    const auto provider = HallProvider::load();
    m_endpoint = provider.endpoint;
    m_anonKey = provider.anonKey;
    m_providerSource = provider.source;
    m_proxyResolved = false;
}

QString HallAPI::endpoint() const
{
    return m_endpoint;
}

void HallAPI::abort()
{
    if (m_browser != nullptr && m_browser->isRunning())
        m_browser->abort();
    m_browserBusy = false;
    if (m_reply != nullptr) {
        auto* reply = m_reply;
        m_reply = nullptr;
        reply->abort();
        reply->deleteLater();
    }
}

void HallAPI::probe()
{
    const qint64 startedAt = QDateTime::currentMSecsSinceEpoch();
    const QString host = QUrl(m_endpoint).host();
    resolveHallProxyAsync(host, this, [this, startedAt](const HallProxyInfo& info) {
        m_nam->setProxy(info.proxy);
        m_proxyNote = info.note;
        m_proxyActive = !info.url.isEmpty();
        m_proxyResolved = true;
        sendProbe(m_proxyActive, startedAt, info.url, false);
    });
}

void HallAPI::sendProbe(bool useProxy, qint64 startedAt, const QString& proxyUrl, bool fromProxyFallback)
{
    // 用真查询而不是 /rest/v1/ 根路径：能同时证明"连得上"和"anon key + RLS 还能读"
    QNetworkRequest request(HallQueryBuilder::probe(m_endpoint));
    request.setRawHeader("apikey", m_anonKey.toUtf8());
    request.setRawHeader("Authorization", QByteArray("Bearer ") + m_anonKey.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(8000);

    QNetworkAccessManager* nam = m_nam;
    if (!useProxy) {
        if (m_directNam == nullptr) {
            m_directNam = new QNetworkAccessManager(this);
            m_directNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        }
        nam = m_directNam;
    }

    auto* reply = nam->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, useProxy, startedAt, proxyUrl, fromProxyFallback] {
        const int elapsed = static_cast<int>(QDateTime::currentMSecsSinceEpoch() - startedAt);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError;

        // 代理这条路不通就换直连再试：诊断要回答"到底哪条通"，不是"第一条通不通"
        if (!ok && useProxy) {
            reply->deleteLater();
            sendProbe(false, startedAt, proxyUrl, true);
            return;
        }

        QString detail;
        if (ok)
            detail = QStringLiteral("HTTP %1").arg(status > 0 ? QString::number(status) : QStringLiteral("—"));
        else
            detail = reply->errorString() + (status > 0 ? QStringLiteral("（HTTP %1）").arg(status) : QString());

        detail += QCoreApplication::translate("maps", " · 出口：%1")
                      .arg(proxyUrl.isEmpty() ? QCoreApplication::translate("maps", "直连") : proxyUrl);
        if (fromProxyFallback) {
            detail += ok ? QCoreApplication::translate("maps", "（代理不通，已自动回落直连）")
                         : QCoreApplication::translate("maps", "（代理不通，换直连也不行）");
        }

        reply->deleteLater();
        emit probeDone(ok, elapsed, detail);
    });
}

QNetworkReply* HallAPI::get(const QUrl& url)
{
    abort();
    m_fallbackNote.clear();
    m_lastUrl = url;

    // 每次请求前重读一次通道设置：设置在对话框里改完立刻生效，不用重开大厅页
    const QString mode = settingString("MapHallTransport");
    if (mode == QLatin1String("network"))
        m_transport = Transport::Network;
    else if (mode == QLatin1String("browser"))
        m_transport = Transport::Browser;
    else if (!mode.isEmpty() && (m_transport == Transport::Network || m_transport == Transport::Browser))
        m_transport = Transport::Auto;  // 从"只用 X"切回自动时清掉之前的选择
    // 没有设置项（无头单测）时保留 setTransport() 显式指定的通道

    if (m_browserPreferred && m_browserPreferredUntilMs > 0 &&
        QDateTime::currentMSecsSinceEpoch() >= m_browserPreferredUntilMs) {
        m_browserPreferred = false;
        m_browserPreferredUntilMs = 0;
    }
    if (m_transport == Transport::Browser || m_browserPreferred) {
        sendViaBrowser(url);
        return nullptr;
    }
    return send(url, true);
}

void HallAPI::sendViaBrowser(const QUrl& url)
{
    if (m_browser == nullptr || !BrowserFetch::available()) {
        const QString reason = tr("这张网络下只能用浏览器通道，但本机没找到 Edge / Chrome。");
        if (isSyncRequest()) {
            finishSync(false, reason);
            return;
        }
        emit failed(HallError::Blocked, reason, {});
        return;
    }

    // 页面内 XHR 在 --disable-web-security 下可直接带请求头，不再把 apikey 拼进 URL 查询参数
    QMap<QString, QString> headers;
    if (!m_anonKey.isEmpty()) {
        headers.insert(QStringLiteral("apikey"), m_anonKey);
        headers.insert(QStringLiteral("Authorization"), QStringLiteral("Bearer ") + m_anonKey);
    }
    headers.insert(QStringLiteral("Accept"), QStringLiteral("application/json"));

    m_browserBusy = true;
    m_browser->get(url, 4, headers);
}

QNetworkReply* HallAPI::send(const QUrl& url, bool allowProxy)
{
    if (allowProxy && !m_proxyResolved)
        applyProxy();

    QNetworkRequest request(url);
    request.setRawHeader("apikey", m_anonKey.toUtf8());
    request.setRawHeader("Authorization", QByteArray("Bearer ") + m_anonKey.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(REQUEST_TIMEOUT_MS);

    // 走代理失败时直连再试一次（AIO 的 fetchWithFallback）：
    // 代理挂掉 / 换规则 / 对某个域名特别慢时，裸连往往还是通的；
    // 只在失败分支付出代价，正常路径零开销。
    QNetworkAccessManager* nam = m_nam;
    if (!allowProxy || !m_proxyActive) {
        if (m_directNam == nullptr) {
            m_directNam = new QNetworkAccessManager(this);
            m_directNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        }
        nam = m_directNam;
    }

    auto* reply = nam->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, url, allowProxy, reply] {
        // 已经被新请求顶掉 / 被 abort() 取消：直接丢掉，别拿取消当"失败"去重试
        if (reply != m_reply) {
            reply->deleteLater();
            return;
        }
        // 只对"连 HTTP 响应都没拿到"的错误兜底：4xx/5xx 说明路是通的，重试没意义
        const bool noResponse = reply->error() != QNetworkReply::NoError &&
                                reply->error() != QNetworkReply::OperationCanceledError &&
                                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 0;
        if (allowProxy && m_proxyActive && noResponse) {
            reply->deleteLater();
            m_fallbackNote = tr("经代理失败，已改直连重试");
            send(url, false);
            return;
        }
        finish(reply);
    });
    return reply;
}

bool HallAPI::looksLikeWaf(const QByteArray& body, const QByteArray& server, const QByteArray& cfRay)
{
    // cf-ray 是 Cloudflare 的响应头；server 头在质询页上也会写 cloudflare
    if (!cfRay.trimmed().isEmpty())
        return true;
    if (server.toLower().contains("cloudflare"))
        return true;
    const auto lower = body.left(4096).toLower();
    return lower.contains("just a moment") || lower.contains("attention required") || lower.contains("cf-error") ||
           lower.contains("captcha") || lower.contains("challenge-platform");
}

HallError HallAPI::classify(QNetworkReply* reply, const QByteArray& body, QString* humanReason)
{
    const auto error = reply->error();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    // 401/403 先于通用错误分类：Qt 把它们映射成 AuthenticationRequired / ContentAccessDenied，
    // 混在 Http 里用户只会看到"站点出错了"，而这两类的恢复动作完全不同（换 key / 过质询）。
    if (status == 401 || status == 403) {
        if (status == 403 && looksLikeWaf(body, reply->rawHeader("server"), reply->rawHeader("cf-ray"))) {
            if (humanReason != nullptr)
                *humanReason = QCoreApplication::translate(
                                   "maps", "地图站点前面的防火墙拦下了这次请求（HTTP 403，Cloudflare 质询）。");
            return HallError::BlockedByWaf;
        }
        if (humanReason != nullptr)
            *humanReason = QCoreApplication::translate(
                               "maps", "地图站点拒绝了访问密钥（HTTP %1）：公开 anon key 可能已轮换，或读取权限被收紧。")
                               .arg(status);
        return HallError::AuthChanged;
    }

    if (error == QNetworkReply::NoError) {
        if (status >= 400) {
            if (humanReason != nullptr)
                *humanReason = QCoreApplication::translate("maps", "%1 返回了错误（HTTP %2）。").arg(reply->url().host()).arg(status);
            return HallError::Http;
        }
        return HallError::None;
    }

    // 说清楚是"哪个主机"出了问题：同一句话在换了反代地址之后还成立，才叫有用
    const QString host = reply->url().host();

    switch (error) {
        case QNetworkReply::HostNotFoundError:
            if (humanReason != nullptr)
                *humanReason = QCoreApplication::translate("maps", "%1 解析不出来（DNS 失败），请检查网络、DNS 或代理设置。").arg(host);
            return HallError::Dns;
        case QNetworkReply::SslHandshakeFailedError:
        case QNetworkReply::ProtocolFailure:
            if (humanReason != nullptr)
                *humanReason = QCoreApplication::translate("maps", "和 %1 的 TLS 握手被重置（网络干扰），换个网络或代理再试。").arg(host);
            return HallError::Tls;
        // RemoteHostClosedError：连上了（或假装连上了），对端一声不响把连接关掉。
        // 2026-11-01 实测：*.supabase.co 在本机就是这种——TCP 建连成功，随后被 RST，
        // 端口换 8443/2053、ALPN 换 http/1.1、明文 :80 全都一样，所以是主机级阻断。
        case QNetworkReply::RemoteHostClosedError:
        case QNetworkReply::ConnectionRefusedError:
            if (humanReason != nullptr)
                *humanReason = QCoreApplication::translate("maps", "%1 把连接断掉了（没有返回任何 HTTP 响应），通常是这条线路到该主机被阻断。").arg(host);
            return HallError::Blocked;
        case QNetworkReply::TimeoutError:
        case QNetworkReply::OperationCanceledError:
            if (humanReason != nullptr)
                *humanReason = QCoreApplication::translate("maps", "连接 %1 超时，稍后重试。").arg(host);
            return HallError::Timeout;
        default:
            break;
    }

    if (status >= 400) {
        if (humanReason != nullptr)
            *humanReason = QCoreApplication::translate("maps", "%1 返回了错误（HTTP %2），可能是站点改了接口或 key 轮换了。")
                               .arg(host)
                               .arg(status);
        return HallError::Http;
    }

    if (humanReason != nullptr)
        *humanReason = QCoreApplication::translate("maps", "访问 %1 失败：%2").arg(host, reply->errorString());
    return HallError::Http;
}

void HallAPI::finish(QNetworkReply* reply)
{
    if (reply != m_reply) {
        reply->deleteLater();
        return;
    }
    m_reply = nullptr;

    const QByteArray body = reply->readAll();
    const QByteArray contentRange = reply->rawHeader("content-range");

    QString humanReason;
    const auto error = classify(reply, body, &humanReason);
    const QString errorString = reply->errorString();
    reply->deleteLater();

    if ((error == HallError::Blocked || error == HallError::BlockedByWaf || error == HallError::Tls ||
         error == HallError::Timeout) &&
        m_transport == Transport::Auto) {
        // 连接被掐断 / TLS 握手失败 / 超时（国内 SNI 丢包黑洞常见表现）/ CF 质询：
        // 自动改走本机浏览器通道（QUIC + ECH，无需代理）重发。成功一次后 m_browserPreferred 保持为真。
        sendViaBrowser(m_lastUrl);
        return;
    }
    if (error != HallError::None) {
        // 同步过程中的失败要回到「更新数据」按钮，不是大厅失败面板
        if (isSyncRequest()) {
            /**
             * 同步阶段某一步失败：只要列表已经拿到了，就别整批作废 —— 用已有数据落盘，
             * 缺的详情/评论按需回落网络。四步里任何一步都失败时才报告失败。
             */
            // 列表阶段（SyncList）断页失败绝不能把残缺列表当完整快照落盘；
            // 其余阶段失败时，仅当不会用残缺数据覆盖已有完整缓存才保留本次结果
            const bool failedDuringCoreData =
                (m_kind == Request::SyncList) || (m_kind == Request::SyncDetails && m_pending.detailRows.isEmpty());
            const bool wouldDegradeExistingCache =
                (!m_snapshot.listRows.isEmpty() && m_pending.listRows.size() < m_snapshot.listRows.size()) ||
                (!m_snapshot.detailRows.isEmpty() && m_pending.detailRows.size() < m_snapshot.detailRows.size());
            if (!failedDuringCoreData && !m_pending.listRows.isEmpty() && !wouldDegradeExistingCache) {
                const bool userIncomplete = (m_kind == Request::SyncUsers) || m_pending.userRows.isEmpty() ||
                                            m_pending.userRows.size() < m_snapshot.userRows.size();
                if (userIncomplete && !m_snapshot.userRows.isEmpty())
                    m_pending.userRows = m_snapshot.userRows;
                const bool reviewIncomplete = (m_kind == Request::SyncReviews) || m_pending.reviewRows.isEmpty() ||
                                              m_pending.reviewRows.size() < m_snapshot.reviewRows.size();
                if (reviewIncomplete && !m_snapshot.reviewRows.isEmpty())
                    m_pending.reviewRows = m_snapshot.reviewRows;
                startSyncStep(4);
                return;
            }
            finishSync(false, humanReason.isEmpty() ? errorString : humanReason);
            return;
        }
        emit failed(error, humanReason, errorString);
        return;
    }

    handlePayload(body, contentRange);
}

}  // namespace maps
