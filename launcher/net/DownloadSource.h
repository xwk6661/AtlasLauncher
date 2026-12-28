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

#pragma once

#include <QNetworkAccessManager>
#include <QString>
#include <QHash>
#include <QUrl>
#include <optional>

namespace Net {

/**
 * 下载源：国内镜像加速（BMCLAPI 覆盖 Mojang / Fabric / Forge / NeoForge / Quilt，
 * MCIM 覆盖 Modrinth / CurseForge 模组元数据与 CDN 文件）。
 *
 * 三条设计约束：
 * 1. **默认关**。`DownloadSource` 设置默认 `official`，值不为 `bmclapi` 时 rewrite()
 *    原样返回，官方源的路径与行为一个字都不变。
 * 2. **映射表之外不猜**。没列出来的域一律原样返回，宁可慢也不要想当然地改。
 * 3. **镜像走直连连接池**。启动器自己的代理设置对国内镜像节点往往是帮倒忙（实测：代理会掐掉
 *    BMCLAPI 的 302 跳转），所以镜像请求走不设代理的 QNetworkAccessManager 池；
 *    镜像返回 404（如 MCIM 尚未缓存的新模组）或 5xx 时由 Request 立即回落到官方源。
 */
class DownloadSource {
   public:
    /// 设置项 `DownloadSource` 及各通道覆写的取值
    static constexpr const char* OFFICIAL = "official";
    static constexpr const char* BMCLAPI = "bmclapi";
    static constexpr const char* INHERIT = "inherit";

    /// 可独立配置下载源的逻辑通道
    enum class Channel {
        Mojang,
        NeoForge,
        Forge,
        FabricQuilt,
        Mods,
    };

    /// 原版/加载器镜像根（不带结尾斜杠）
    static constexpr const char* MIRROR_BASE = "https://bmclapi2.bangbang93.com";
    /// 模组镜像根（MCIM，不带结尾斜杠）
    static constexpr const char* MOD_MIRROR_BASE = "https://mod.mcimirror.top";

    /// 当前全局是否启用了镜像
    static bool mirrorEnabled();

    /// 判断指定通道在当前配置下是否启用镜像（优先通道覆写，未覆写时跟随全局设置）
    static bool mirrorEnabledFor(Channel channel);

    /// 返回指定通道的覆写设置键名（如 `DownloadSourceNeoForge`）
    static QString settingKeyFor(Channel channel);

    /// 返回该官方地址归属的下载通道；不在映射表内或已是镜像地址时返回 nullopt
    static std::optional<Channel> channelForUrl(const QUrl& url);

    /// 官方 → 镜像。按 URL 所属通道的生效设置决定是否改写；不在映射表里或本来就是镜像则原样返回。
    static QUrl rewrite(const QUrl& url);

    /// 同上，但显式指定是否走镜像 —— 设置页的「测试连通性」要在**尚未保存**的选择上跑。
    static QUrl rewriteFor(const QUrl& url, bool mirror);

    /// 同上，支持传入尚未保存的全局开关与分通道覆写表（供连通性测试与单测使用）。
    static QUrl rewriteFor(const QUrl& url, bool defaultMirror, const QHash<Channel, QString>& channelOverrides);

    /**
     * 只做映射、不看设置 —— 供单测直接验证映射表。
     *
     * 单独拆出来的原因：rewrite() 依赖运行时设置，单测里没有 Application 就拿不到；
     * 而"域名和路径有没有映射对"恰恰是这层最容易写错的地方，必须能离线钉住。
     */
    static QUrl mapToMirror(const QUrl& url);

    /// 这个地址是否落在镜像域上（决定要不要绕开代理）
    static bool isMirror(const QUrl& url);

    /// 镜像专用、不走任何代理的网络管理器池（轮转返回，避免单 QNAM 6 连接上限，所有权归 QCoreApplication）
    static QNetworkAccessManager* directNetwork();

    /// 是否应对镜像请求绕开代理（用户显式配置了手动 HTTP/SOCKS5 代理时返回 false，尊重用户代理配置）
    static bool shouldBypassProxyForMirror();

    /// 会话级镜像熔断器：同一镜像域连续多次失败后短暂熔断，避免镜像宕机时每个文件都撞超时
    static void recordMirrorFailure(const QUrl& url);
    static void recordMirrorSuccess(const QUrl& url);
    static bool isMirrorCircuitOpen(const QUrl& url);
    static void resetCircuitBreaker();
};

inline size_t qHash(DownloadSource::Channel key, size_t seed = 0) noexcept
{
    return ::qHash(static_cast<int>(key), seed);
}

}  // namespace Net
