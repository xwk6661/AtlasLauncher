// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - 以地图为中心的 Minecraft 启动器
 *  Copyright (c) 2026 Atlas contributors
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "PackIconFetcher.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTemporaryFile>
#include <QTimer>
#include <QRegularExpression>
#include <QUrlQuery>

#include "Application.h"
#include "BaseInstance.h"
#include "BuildConfig.h"
#include "FileSystem.h"
#include "icons/IconList.h"

namespace {
QString iconSuffixOf(const QUrl& url)
{
    const QString suffix = QFileInfo(url.path()).suffix().toLower();
    return suffix.isEmpty() ? QStringLiteral("png") : suffix;
}

/// 标题归一化：去标点、去开头的 "the"、去结尾的 "modpack"。
/// 例子："The WesterosCraft Modpack" 与实例名 "WesterosCraft" 会被认为同一个。
QString normalizeTitle(QString title)
{
    static const QRegularExpression junk(QStringLiteral("[^\\p{L}\\p{N}]+"));
    title = title.toLower();
    title.remove(junk);
    if (title.startsWith(QLatin1String("the")))
        title.remove(0, 3);
    if (title.endsWith(QLatin1String("modpack")))
        title.chop(7);
    return title;
}

/// 只在"归一化后完全一致"时采纳：按名搜索抓错图比抓不到更糟。
bool sameTitle(const QString& candidate, BaseInstance* instance)
{
    if (candidate.isEmpty() || !instance)
        return false;
    const QString wanted = normalizeTitle(candidate);
    if (wanted.isEmpty())
        return false;
    if (wanted == normalizeTitle(instance->name()))
        return true;
    const QString managed = instance->getManagedPackName();
    return !managed.isEmpty() && wanted == normalizeTitle(managed);
}
}  // namespace

PackIconFetcher::PackIconFetcher(BaseInstance* instance, QObject* parent) : QObject(parent), m_instance(instance) {}

bool PackIconFetcher::isCandidate(const BaseInstance* instance)
{
    if (!instance)
        return false;

    const QString type = instance->getManagedPackType().toLower();
    if (!type.contains(QLatin1String("modrinth")) && !type.contains(QLatin1String("curse")) && !type.contains(QLatin1String("flame")))
        return false;

    // 已经是平台给的图标（modrinth_* / curseforge_*）就别再抓一遍
    const QString key = instance->iconKey().toLower();
    return !key.startsWith(QLatin1String("modrinth_")) && !key.startsWith(QLatin1String("curseforge_"));
}

QNetworkReply* PackIconFetcher::get(const QUrl& url, bool flameApi)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    if (flameApi)
        request.setRawHeader("x-api-key", APPLICATION->getFlameAPIKey().toUtf8());

    auto* reply = APPLICATION->network()->get(request);
    // 卡住的请求不该让"抓图标"永远转圈
    QTimer::singleShot(20000, reply, &QNetworkReply::abort);
    return reply;
}

void PackIconFetcher::start()
{
    if (!m_instance) {
        fail(tr("没有选中的实例。"));
        return;
    }

    const QString type = m_instance->getManagedPackType().toLower();
    const QString id = m_instance->getManagedPackID();
    emit progress(tr("正在查找图标来源…"));

    if (type.contains(QLatin1String("modrinth"))) {
        m_source = QStringLiteral("Modrinth");
        if (id.isEmpty())
            searchModrinth();
        else
            fetchModrinthProject(id);
        return;
    }
    if (type.contains(QLatin1String("curse")) || type.contains(QLatin1String("flame"))) {
        m_source = QStringLiteral("CurseForge");
        if (id.isEmpty())
            searchFlame();
        else
            fetchFlameProject(id);
        return;
    }

    // 没有平台关联（从 zip / mrpack 手动导入）：先按名字搜 Modrinth，没有再试 CurseForge
    m_source = QStringLiteral("Modrinth");
    m_fallbackToFlame = true;
    searchModrinth();
}

void PackIconFetcher::fetchModrinthProject(const QString& projectId)
{
    auto* reply = get(QUrl(QStringLiteral("https://api.modrinth.com/v2/project/%1").arg(projectId)));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(tr("查询 Modrinth 工程失败：%1").arg(reply->errorString()));
            return;
        }
        const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
        const QString icon = obj.value(QLatin1String("icon_url")).toString();
        if (icon.isEmpty()) {
            fail(tr("这个 Modrinth 工程没有图标。"));
            return;
        }
        m_title = obj.value(QLatin1String("title")).toString();
        downloadIcon(QUrl(icon));
    });
}

void PackIconFetcher::searchModrinth()
{
    QUrl url(QStringLiteral("https://api.modrinth.com/v2/search"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("query"), m_instance->name());
    query.addQueryItem(QStringLiteral("limit"), QStringLiteral("10"));
    query.addQueryItem(QStringLiteral("facets"), QStringLiteral("[[\"project_type:modpack\"]]"));
    url.setQuery(query);

    auto* reply = get(url);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (m_fallbackToFlame) {
                m_fallbackToFlame = false;
                m_source = QStringLiteral("CurseForge");
                searchFlame();
            } else {
                fail(tr("搜索 Modrinth 失败：%1").arg(reply->errorString()));
            }
            return;
        }

        const auto hits = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("hits")).toArray();
        for (const auto& value : hits) {
            const auto hit = value.toObject();
            const QString title = hit.value(QLatin1String("title")).toString();
            if (!sameTitle(title, m_instance))
                continue;
            m_title = title;
            const QString icon = hit.value(QLatin1String("icon_url")).toString();
            if (!icon.isEmpty()) {
                downloadIcon(QUrl(icon));
                return;
            }
        }

        if (m_fallbackToFlame) {
            m_fallbackToFlame = false;
            m_source = QStringLiteral("CurseForge");
            searchFlame();
        } else {
            fail(tr("Modrinth 上没有找到与「%1」完全同名的整合包。\n"
                    "可以手动「更改图标…」，或者在实例设置里补上 Modrinth 关联。")
                     .arg(m_instance->name()));
        }
    });
}

void PackIconFetcher::fetchFlameProject(const QString& projectId)
{
    auto* reply = get(QUrl(QStringLiteral("%1/mods/%2").arg(BuildConfig.FLAME_BASE_URL, projectId)), true);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(tr("查询 CurseForge 工程失败：%1").arg(reply->errorString()));
            return;
        }
        const auto data = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("data")).toObject();
        const QString icon = data.value(QLatin1String("logo")).toObject().value(QLatin1String("url")).toString();
        if (icon.isEmpty()) {
            fail(tr("这个 CurseForge 工程没有图标。"));
            return;
        }
        m_title = data.value(QLatin1String("name")).toString();
        downloadIcon(QUrl(icon));
    });
}

void PackIconFetcher::searchFlame()
{
    QUrl url(QStringLiteral("%1/mods/search").arg(BuildConfig.FLAME_BASE_URL));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("gameId"), QStringLiteral("432"));       // Minecraft
    query.addQueryItem(QStringLiteral("classId"), QStringLiteral("4471"));      // Modpacks
    query.addQueryItem(QStringLiteral("searchFilter"), m_instance->name());
    query.addQueryItem(QStringLiteral("pageSize"), QStringLiteral("10"));
    url.setQuery(query);

    auto* reply = get(url, true);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(tr("搜索 CurseForge 失败：%1").arg(reply->errorString()));
            return;
        }

        const auto items = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("data")).toArray();
        for (const auto& value : items) {
            const auto item = value.toObject();
            const QString title = item.value(QLatin1String("name")).toString();
            if (!sameTitle(title, m_instance))
                continue;
            m_title = title;
            const QString icon = item.value(QLatin1String("logo")).toObject().value(QLatin1String("url")).toString();
            if (!icon.isEmpty()) {
                downloadIcon(QUrl(icon));
                return;
            }
        }

        fail(tr("CurseForge 上也没有找到与「%1」完全同名的整合包。").arg(m_instance->name()));
    });
}

void PackIconFetcher::downloadIcon(const QUrl& url)
{
    emit progress(tr("正在下载图标…"));
    auto* reply = get(url);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(tr("下载图标失败：%1").arg(reply->errorString()));
            return;
        }
        applyIcon(reply->readAll(), iconSuffixOf(url));
    });
}

void PackIconFetcher::applyIcon(const QByteArray& data, const QString& suffix)
{
    emit progress(tr("正在写入图标…"));
    auto* icons = APPLICATION->icons();
    if (!icons) {
        fail(tr("图标列表还没准备好，稍后再试。"));
        return;
    }

    QTemporaryFile temp(QDir::tempPath() + QStringLiteral("/atlas-fetched-icon-XXXXXX.") + suffix);
    if (!temp.open()) {
        fail(tr("写临时文件失败。"));
        return;
    }
    temp.write(data);
    temp.flush();
    temp.close();

    const QString key =
        QStringLiteral("AtlasPack_%1").arg(FS::DirNameFromString(m_instance->name(), { icons->getDirectory() }));

    // 重抓时覆盖旧的：installIcon 用的是 QFile::copy，目标存在会失败
    if (icons->iconFileExists(key))
        icons->deleteIcon(key);

    icons->installIcon(temp.fileName(), key + QStringLiteral(".") + suffix);

    const QString dir = icons->getDirectory();
    if (!QFile::exists(QDir(dir).filePath(key + QStringLiteral(".png"))) &&
        !QFile::exists(QDir(dir).filePath(key + QStringLiteral(".") + suffix))) {
        fail(tr("图标下载了但写不进 %1。").arg(dir));
        return;
    }

    m_instance->setIconKey(key);
    m_instance->saveNow();

    qInfo() << "Pack icon:" << m_instance->name() << "->" << key << "from" << m_source;
    succeed(tr("已从 %1 取到图标%2。").arg(m_source, m_title.isEmpty() ? QString() : QStringLiteral("：%1").arg(m_title)));
}

void PackIconFetcher::fail(const QString& message)
{
    qWarning() << "Pack icon fetch failed:" << message;
    emit finished(false, message);
}

void PackIconFetcher::succeed(const QString& message)
{
    emit finished(true, message);
}
