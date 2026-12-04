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

#include <QJsonObject>
#include <QString>

namespace maps {

/**
 * 大厅服务端入口（endpoint + anon key）。
 *
 * 三层来源，优先级从低到高：
 *   1. 随包只读配置 `:/maps/hall-provider.json` —— ctmmaps 的官方地址与公开 anon key；
 *   2. 本机覆盖文件 `<数据根>/maps/hall-provider.override.json` —— 换域 / 换 key 免编译热修；
 *   3. 设置项 `MapHallEndpoint` / `MapHallAnonKey`（设置 → 地图 → 地图大厅，空 = 不覆盖）。
 *
 * 空值与非法地址一律回落到下一层：一个手误不该把整个大厅打不开。
 * 覆盖文件解析失败只告警、不影响使用（下一个来源照常生效）。
 */
struct HallProviderConfig {
    QString endpoint;
    QString anonKey;
    /// 人话来源（诊断 / 日志用）：内置配置 / 本机覆盖文件 / 设置项
    QString source;
};

class HallProvider {
   public:
    /// 三层解析后的最终配置
    static HallProviderConfig load();

    /// 纯解析（单测用）：把三层输入合并成最终配置
    static HallProviderConfig resolve(const QJsonObject& builtin, const QJsonObject& overrideJson,
                                      const QString& settingsEndpoint, const QString& settingsKey);

    /// 本机覆盖文件：`<数据根>/maps/hall-provider.override.json`
    static QString overridePath();
    /// 读覆盖文件（不存在 / 坏 JSON 返回空对象）
    static QJsonObject loadOverride();
    /// 随包默认配置（资源缺失时返回空对象）
    static QJsonObject builtin();

    /// 去掉首尾空白与结尾斜杠；不是 http(s) 绝对地址返回空
    static QString normalizeEndpoint(const QString& raw);
};

}  // namespace maps
