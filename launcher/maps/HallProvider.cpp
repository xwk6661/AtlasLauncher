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
#include "HallProvider.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QUrl>

#include "Application.h"
#include "FileSystem.h"
#include "settings/SettingsObject.h"

namespace maps {
namespace {

QString dataRoot()
{
    auto* app = APPLICATION_DYN;
    return app != nullptr ? app->dataRoot() : QDir::currentPath();
}

QString settingString(const char* key)
{
    auto* app = APPLICATION_DYN;
    return app != nullptr ? app->settings()->get(key).toString().trimmed() : QString();
}

QJsonObject readJson(const QString& path, bool warn)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        if (warn)
            qWarning() << "Hall provider: ignoring malformed config" << path << error.errorString();
        return {};
    }
    return document.object();
}

/// 来源合并：地址与密钥可能来自不同层，写清楚是哪一层
QString describeSource(const QString& endpointSource, const QString& keySource)
{
    if (endpointSource == keySource)
        return endpointSource;
    return QStringLiteral("地址：%1 · 密钥：%2").arg(endpointSource, keySource);
}

}  // namespace

QString HallProvider::normalizeEndpoint(const QString& raw)
{
    QString value = raw.trimmed();
    while (value.endsWith(QLatin1Char('/')))
        value.chop(1);
    if (value.isEmpty())
        return {};
    const QUrl url(value);
    if (!url.isValid() || url.host().isEmpty())
        return {};
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https"))
        return {};
    return value;
}

QString HallProvider::overridePath()
{
    return FS::PathCombine(dataRoot(), "maps", QStringLiteral("hall-provider.override.json"));
}

QJsonObject HallProvider::loadOverride()
{
    const QString path = overridePath();
    if (!QFile::exists(path))
        return {};
    return readJson(path, true);
}

QJsonObject HallProvider::builtin()
{
    return readJson(QStringLiteral(":/maps/hall-provider.json"), false);
}

HallProviderConfig HallProvider::resolve(const QJsonObject& builtinJson, const QJsonObject& overrideJson,
                                        const QString& settingsEndpoint, const QString& settingsKey)
{
    HallProviderConfig config;

    // 地址：设置项 → 覆盖文件 → 随包默认
    config.endpoint = normalizeEndpoint(settingsEndpoint);
    QString endpointSource = QStringLiteral("设置项");
    if (config.endpoint.isEmpty()) {
        config.endpoint = normalizeEndpoint(overrideJson.value(QStringLiteral("endpoint")).toString());
        endpointSource = QStringLiteral("本机覆盖文件");
    }
    if (config.endpoint.isEmpty()) {
        config.endpoint = normalizeEndpoint(builtinJson.value(QStringLiteral("endpoint")).toString());
        endpointSource = QStringLiteral("内置配置");
    }

    // 密钥：设置项 → 覆盖文件 → 随包默认（不校验 JWT 形状，站方换格式时不误伤）
    config.anonKey = settingsKey.trimmed();
    QString keySource = QStringLiteral("设置项");
    if (config.anonKey.isEmpty()) {
        config.anonKey = overrideJson.value(QStringLiteral("anonKey")).toString().trimmed();
        keySource = QStringLiteral("本机覆盖文件");
    }
    if (config.anonKey.isEmpty()) {
        config.anonKey = builtinJson.value(QStringLiteral("anonKey")).toString().trimmed();
        keySource = QStringLiteral("内置配置");
    }

    config.source = describeSource(endpointSource, keySource);
    return config;
}

HallProviderConfig HallProvider::load()
{
    return resolve(builtin(), loadOverride(), settingString("MapHallEndpoint"), settingString("MapHallAnonKey"));
}

}  // namespace maps
