// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - Minecraft launcher fork with a map-first workflow
 *  Copyright (C) 2026 Atlas contributors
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

#include "DownloadSource.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkProxy>
#include <array>
#include <atomic>

#include "Application.h"
// Application.h 只前置声明了 SettingsObject，这里要调 settings()->get()
#include "settings/SettingsObject.h"

namespace {

struct Rule {
    const char* host;
    /// 官方路径前缀（带前导斜杠，空串表示整站都映射）
    const char* pathPrefix;
    /// 目标镜像域名
    const char* targetHost;
    /// 镜像上的路径前缀。`pathPrefix` 为空时 rest 带前导斜杠，否则不带 —— 见下面注释
    const char* mirrorPrefix;
    /// 归属的分通道设置
    Net::DownloadSource::Channel channel;
};

constexpr const char* kBmclapiHost = "bmclapi2.bangbang93.com";
constexpr const char* kMcimHost = "mod.mcimirror.top";

/// 取自 <https://bmclapidoc.bangbang93.com/> 与 <https://www.mcimirror.top/> 的映射表，顺序即匹配优先级。
///
/// `pathPrefix` 与 `mirrorPrefix` 的斜杠约定（照抄比"统一处理"更不容易出错）：
/// - 前缀为空：rest 保留原 path 的前导斜杠 → mirrorPrefix 不带结尾斜杠
///   （`libraries.minecraft.net/net/...` + `/maven` → `/maven/net/...`）
/// - 前缀非空：rest 是 cut 掉前缀后的剩余部分 → mirrorPrefix 带结尾斜杠
///   （`files.minecraftforge.net/maven/net/...` + `/maven/` → `/maven/net/...`）
using Channel = Net::DownloadSource::Channel;

constexpr Rule RULES[] = {
    // ── BMCLAPI：原版资源 / 库 / 加载器 / 版本清单 ──
    // 资源对象：resources.download.minecraft.net/<xx>/<hash>
    { "resources.download.minecraft.net", "", kBmclapiHost, "/assets", Channel::Mojang },
    // Mojang 库
    { "libraries.minecraft.net", "", kBmclapiHost, "/maven", Channel::Mojang },
    // Forge / NeoForge / Fabric / Quilt 的 maven 都在镜像的 /maven 下
    { "files.minecraftforge.net", "/maven/", kBmclapiHost, "/maven/", Channel::Forge },
    { "maven.minecraftforge.net", "", kBmclapiHost, "/maven", Channel::Forge },
    { "maven.fabricmc.net", "", kBmclapiHost, "/maven", Channel::FabricQuilt },
    { "maven.neoforged.net", "/releases/", kBmclapiHost, "/maven/", Channel::NeoForge },
    { "maven.quiltmc.org", "/repository/release/", kBmclapiHost, "/maven/", Channel::FabricQuilt },
    // 加载器的 meta（版本清单），不是文件下载，但同样是官方域且被镜像
    { "meta.fabricmc.net", "", kBmclapiHost, "/fabric-meta", Channel::FabricQuilt },
    { "meta.quiltmc.org", "", kBmclapiHost, "/quilt-meta", Channel::FabricQuilt },
    // 版本清单 / 版本 json / 运行时清单：路径原样拼到镜像根
    { "launchermeta.mojang.com", "", kBmclapiHost, "", Channel::Mojang },
    { "launcher.mojang.com", "", kBmclapiHost, "", Channel::Mojang },
    { "piston-meta.mojang.com", "", kBmclapiHost, "", Channel::Mojang },
    { "piston-data.mojang.com", "", kBmclapiHost, "", Channel::Mojang },

    // ── MCIM：国内 Modrinth / CurseForge 模组 API 与 CDN 镜像 ──
    // 未缓存的新模组/文件会返回 404，由 Request::tryNetworkRetry 立即回落官方源，不阻塞下载。
    { "api.modrinth.com", "", kMcimHost, "/modrinth", Channel::Mods },
    { "cdn.modrinth.com", "", kMcimHost, "", Channel::Mods },
    { "api.curseforge.com", "", kMcimHost, "/curseforge", Channel::Mods },
    { "edge.forgecdn.net", "", kMcimHost, "", Channel::Mods },
    { "mediafilez.forgecdn.net", "", kMcimHost, "", Channel::Mods },
};

const Rule* findRule(const QUrl& url)
{
    if (url.isEmpty() || Net::DownloadSource::isMirror(url))
        return nullptr;

    const QString host = url.host().toLower();
    const QString path = url.path();
    for (const auto& rule : RULES) {
        if (host != QLatin1String(rule.host))
            continue;
        const QString prefix = QString::fromLatin1(rule.pathPrefix);
        if (!prefix.isEmpty() && !path.startsWith(prefix, Qt::CaseSensitive))
            return nullptr;
        return &rule;
    }
    return nullptr;
}

constexpr int kDirectPoolSize = 12;

}  // namespace

namespace Net {

bool DownloadSource::mirrorEnabled()
{
#ifdef LAUNCHER_APPLICATION
    // dynamic_cast 而不是 APPLICATION：没有 Application 的上下文（单测）里
    // APPLICATION（static_cast）是个假指针，取 settings() 会直接崩。
    auto* app = APPLICATION_DYN;
    if (app == nullptr || app->settings() == nullptr)
        return false;
    return app->settings()->get("DownloadSource").toString() == QLatin1String(BMCLAPI);
#else
    return false;
#endif
}

namespace {

struct MirrorCircuitState {
    int consecutiveFailures = 0;
    qint64 openUntilMs = 0;
};

constexpr int kMirrorCircuitThreshold = 5;
constexpr qint64 kMirrorCircuitCooldownMs = 5 * 60 * 1000;

QMutex& circuitMutex()
{
    static QMutex mutex;
    return mutex;
}

QHash<QString, MirrorCircuitState>& circuitStates()
{
    static QHash<QString, MirrorCircuitState> states;
    return states;
}

}  // namespace

QString DownloadSource::settingKeyFor(Channel channel)
{
    switch (channel) {
        case Channel::Mojang:
            return QStringLiteral("DownloadSourceMojang");
        case Channel::NeoForge:
            return QStringLiteral("DownloadSourceNeoForge");
        case Channel::Forge:
            return QStringLiteral("DownloadSourceForge");
        case Channel::FabricQuilt:
            return QStringLiteral("DownloadSourceFabricQuilt");
        case Channel::Mods:
            return QStringLiteral("DownloadSourceMods");
    }
    return QStringLiteral("DownloadSourceMojang");
}

bool DownloadSource::mirrorEnabledFor(Channel channel)
{
#ifdef LAUNCHER_APPLICATION
    auto* app = APPLICATION_DYN;
    if (app != nullptr && app->settings() != nullptr) {
        const QString mode = app->settings()->get(settingKeyFor(channel)).toString();
        if (mode == QLatin1String(BMCLAPI))
            return true;
        if (mode == QLatin1String(OFFICIAL))
            return false;
    }
#endif
    return mirrorEnabled();
}

std::optional<DownloadSource::Channel> DownloadSource::channelForUrl(const QUrl& url)
{
    if (const auto* rule = findRule(url))
        return rule->channel;
    return std::nullopt;
}

QUrl DownloadSource::rewrite(const QUrl& url)
{
    const auto channel = channelForUrl(url);
    if (!channel.has_value() || !mirrorEnabledFor(*channel))
        return url;
    const QUrl mirrored = mapToMirror(url);
    if (mirrored != url && isMirrorCircuitOpen(mirrored))
        return url;
    return mirrored;
}

QUrl DownloadSource::rewriteFor(const QUrl& url, bool mirror)
{
    return mirror ? mapToMirror(url) : url;
}

QUrl DownloadSource::rewriteFor(const QUrl& url, bool defaultMirror, const QHash<Channel, QString>& channelOverrides)
{
    const auto channel = channelForUrl(url);
    if (!channel.has_value())
        return url;
    const QString mode = channelOverrides.value(*channel, QString::fromLatin1(INHERIT));
    bool useMirror = defaultMirror;
    if (mode == QLatin1String(BMCLAPI))
        useMirror = true;
    else if (mode == QLatin1String(OFFICIAL))
        useMirror = false;
    return useMirror ? mapToMirror(url) : url;
}

QUrl DownloadSource::mapToMirror(const QUrl& url)
{
    if (url.isEmpty() || isMirror(url))
        return url;

    const QString host = url.host().toLower();
    const QString path = url.path();

    for (const auto& rule : RULES) {
        if (host != QLatin1String(rule.host))
            continue;

        const QString prefix = QString::fromLatin1(rule.pathPrefix);
        if (!prefix.isEmpty() && !path.startsWith(prefix, Qt::CaseSensitive)) {
            // 同一个域下还有不归镜像管的路径（例如 Forge 的 promotions），保持官方地址
            return url;
        }

        const QString rest = prefix.isEmpty() ? path : path.mid(prefix.size());
        QUrl mirrored = url;
        mirrored.setScheme(QStringLiteral("https"));
        mirrored.setHost(QString::fromLatin1(rule.targetHost));
        mirrored.setPath(QString::fromLatin1(rule.mirrorPrefix) + rest);
        return mirrored;
    }

    return url;
}

bool DownloadSource::isMirror(const QUrl& url)
{
    const QString host = url.host().toLower();
    // 302 之后会落到各 OpenBMCLAPI / MCIM 节点，域名五花八门；这里认镜像入口域。
    // 跳转由 QNetworkReply 自己跟随，走的是同一条（无代理的）连接。
    return host == QLatin1String("bmclapi2.bangbang93.com") || host == QLatin1String("bmclapi.bangbang93.com") ||
           host.endsWith(QLatin1String(".bangbang93.com")) || host == QLatin1String("mod.mcimirror.top") ||
           host.endsWith(QLatin1String(".mcimirror.top"));
}

QNetworkAccessManager* DownloadSource::directNetwork()
{
    // 12 个独立 QNAM 轮转（与 Application::downloadNetwork() 同规格，最多 72 条并行连接），
    // 明确设 NoProxy —— 镜像节点的 302 跳转和国内直连最怕中间那层代理。
    static std::array<QNetworkAccessManager*, kDirectPoolSize> pool = [] {
        std::array<QNetworkAccessManager*, kDirectPoolSize> created{};
        auto* owner = QCoreApplication::instance();
        for (auto& mgr : created) {
            mgr = new QNetworkAccessManager(owner);
            mgr->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        }
        return created;
    }();
    static std::atomic<uint32_t> next{ 0 };
    const uint32_t idx = next.fetch_add(1, std::memory_order_relaxed) % static_cast<uint32_t>(kDirectPoolSize);
    return pool[static_cast<size_t>(idx)];
}

bool DownloadSource::shouldBypassProxyForMirror()
{
#ifdef LAUNCHER_APPLICATION
    auto* app = APPLICATION_DYN;
    if (app != nullptr && app->settings() != nullptr) {
        const QString proxyType = app->settings()->get("ProxyType").toString();
        if (proxyType == QLatin1String("HTTP") || proxyType == QLatin1String("SOCKS5"))
            return false;
    }
#endif
    return true;
}

void DownloadSource::recordMirrorFailure(const QUrl& url)
{
    if (!isMirror(url))
        return;
    const QString host = url.host().toLower();
    QMutexLocker locker(&circuitMutex());
    auto& state = circuitStates()[host];
    ++state.consecutiveFailures;
    if (state.consecutiveFailures >= kMirrorCircuitThreshold) {
        state.openUntilMs = QDateTime::currentMSecsSinceEpoch() + kMirrorCircuitCooldownMs;
    }
}

void DownloadSource::recordMirrorSuccess(const QUrl& url)
{
    if (!isMirror(url))
        return;
    const QString host = url.host().toLower();
    QMutexLocker locker(&circuitMutex());
    circuitStates().remove(host);
}

bool DownloadSource::isMirrorCircuitOpen(const QUrl& url)
{
    if (!isMirror(url))
        return false;
    const QString host = url.host().toLower();
    QMutexLocker locker(&circuitMutex());
    auto it = circuitStates().find(host);
    if (it == circuitStates().end())
        return false;
    if (it->openUntilMs <= 0)
        return false;
    if (QDateTime::currentMSecsSinceEpoch() >= it->openUntilMs) {
        // 冷却期结束，允许半开试探
        it->consecutiveFailures = 0;
        it->openUntilMs = 0;
        return false;
    }
    return true;
}

void DownloadSource::resetCircuitBreaker()
{
    QMutexLocker locker(&circuitMutex());
    circuitStates().clear();
}

}  // namespace Net
