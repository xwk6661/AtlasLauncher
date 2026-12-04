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

/**
 * 大厅抓取容错的三类"站点变了"，以及一条不能破的底线（整改 T6）：
 *
 *   · 401 / 403（无防火墙特征）→ AuthChanged：换地址或换 key 才有用；
 *   · 403 + Cloudflare 特征     → BlockedByWaf：是质询，不是断网；
 *   · 200 但缺 slug / name      → SchemaChanged：站方改版，别把空标题写进缓存；
 *   · 任何在线失败都**不能**清掉已有的 hall-cache.json。
 *
 * 全部走本机 loopback（QTcpServer），不碰外网；endpoint / 密钥通过
 * `<数据根>/maps/hall-provider.override.json` 注入，顺带验证覆盖文件真的生效。
 */

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSharedPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

#include "maps/HallAPI.h"
#include "maps/HallCache.h"
#include "maps/HallProvider.h"

namespace {

/// 一次只服务一个请求的最小 HTTP 服务端：状态码 / 头 / 体都由测试指定
class LoopbackServer : public QTcpServer {
   public:
    explicit LoopbackServer(QObject* parent = nullptr) : QTcpServer(parent)
    {
        listen(QHostAddress::LocalHost, 0);
    }

    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(serverPort()); }

    void setResponse(int status, const QByteArray& body, const QList<QPair<QByteArray, QByteArray>>& headers = {})
    {
        m_status = status;
        m_body = body;
        m_headers = headers;
    }

   protected:
    void incomingConnection(qintptr handle) override
    {
        auto* socket = new QTcpSocket(this);
        socket->setSocketDescriptor(handle);
        auto buffer = QSharedPointer<QByteArray>::create();
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
            buffer->append(socket->readAll());
            if (!buffer->contains("\r\n\r\n"))
                return;
            buffer->clear();

            QByteArray response = "HTTP/1.1 " + QByteArray::number(m_status) + " ";
            response += m_status == 200 ? "OK" : "Error";
            response += "\r\n";
            for (const auto& header : m_headers)
                response += header.first + ": " + header.second + "\r\n";
            response += "Content-Type: application/json\r\n";
            response += "Content-Length: " + QByteArray::number(m_body.size()) + "\r\n";
            response += "Connection: close\r\n\r\n";
            response += m_body;
            socket->write(response);
            socket->flush();
            socket->disconnectFromHost();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }

   private:
    int m_status = 200;
    QByteArray m_body;
    QList<QPair<QByteArray, QByteArray>> m_headers;
};

QString overridePath()
{
    return QDir::current().absoluteFilePath(QStringLiteral("maps/hall-provider.override.json"));
}

void writeOverride(const QString& endpoint, const QString& key)
{
    QDir().mkpath(QStringLiteral("maps"));
    QFile file(overridePath());
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QJsonObject object{ { QStringLiteral("endpoint"), endpoint }, { QStringLiteral("anonKey"), key } };
    file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
    file.close();
}

void pointTo(const LoopbackServer& server)
{
    writeOverride(server.baseUrl(), QStringLiteral("test-key"));
}

void cleanState()
{
    QFile::remove(overridePath());
    QFile::remove(QDir::current().absoluteFilePath(QStringLiteral("maps/hall-cache.json")));
}

}  // namespace

class HallAPITest : public QObject {
    Q_OBJECT

   private slots:
    void initTestCase()
    {
        QVERIFY(m_temp.isValid());
        m_original = QDir::currentPath();
        QVERIFY(QDir::setCurrent(m_temp.path()));
        QDir().mkpath(QStringLiteral("maps"));
    }

    void cleanupTestCase()
    {
        QDir::setCurrent(m_original);
    }

    void init() { cleanState(); }
    void cleanup() { cleanState(); }

    /// 三层配置：设置项 > 覆盖文件 > 随包默认；非法地址回落到下一层
    void providerResolvePrecedence()
    {
        const QJsonObject builtin{ { QStringLiteral("endpoint"), QStringLiteral("https://builtin.example") },
                                   { QStringLiteral("anonKey"), QStringLiteral("builtin-key") } };
        const QJsonObject overrideJson{ { QStringLiteral("endpoint"), QStringLiteral("https://override.example/") },
                                        { QStringLiteral("anonKey"), QStringLiteral("override-key") } };

        auto config = maps::HallProvider::resolve(builtin, overrideJson, {}, {});
        QCOMPARE(config.endpoint, QStringLiteral("https://override.example"));
        QCOMPARE(config.anonKey, QStringLiteral("override-key"));

        config = maps::HallProvider::resolve(builtin, overrideJson, QStringLiteral("http://settings.example//"),
                                             QStringLiteral("settings-key"));
        QCOMPARE(config.endpoint, QStringLiteral("http://settings.example"));
        QCOMPARE(config.anonKey, QStringLiteral("settings-key"));

        config = maps::HallProvider::resolve(builtin, {}, {}, {});
        QCOMPARE(config.endpoint, QStringLiteral("https://builtin.example"));
        QCOMPARE(config.anonKey, QStringLiteral("builtin-key"));

        // 非法地址不能把大厅打死：回落到下一层
        config = maps::HallProvider::resolve(builtin, overrideJson, QStringLiteral("ftp://nope"), {});
        QCOMPARE(config.endpoint, QStringLiteral("https://override.example"));
        QVERIFY(maps::HallProvider::normalizeEndpoint(QStringLiteral("   ")).isEmpty());
    }

    /// 覆盖文件优先于随包 JSON，HallAPI 构造时就该用上
    void overrideFileIsApplied()
    {
        LoopbackServer server;
        QVERIFY(server.isListening());
        pointTo(server);

        maps::HallAPI api;
        QCOMPARE(api.endpoint(), server.baseUrl());
        QCOMPARE(api.anonKey(), QStringLiteral("test-key"));
    }

    /// 401：key 过期 → AuthChanged，而不是笼统的 Http
    void unauthorizedIsAuthChanged()
    {
        LoopbackServer server;
        QVERIFY(server.isListening());
        server.setResponse(401, R"({"code":"PGRST301","message":"JWT expired"})");
        pointTo(server);

        maps::HallAPI api;
        api.setTransport(maps::HallAPI::Transport::Network);
        maps::HallError kind = maps::HallError::None;
        QString reason;
        connect(&api, &maps::HallAPI::failed, this,
                [&](maps::HallError error, const QString& human, const QString&) {
                    kind = error;
                    reason = human;
                });

        api.search(maps::HallQuery{});
        QTRY_VERIFY_WITH_TIMEOUT(kind != maps::HallError::None, 5000);
        QCOMPARE(kind, maps::HallError::AuthChanged);
        QVERIFY(reason.contains(QStringLiteral("401")));
    }

    /// 403 + Cloudflare 特征：是 WAF 质询，不是 key 失效
    void cloudflare403IsBlockedByWaf()
    {
        LoopbackServer server;
        QVERIFY(server.isListening());
        server.setResponse(403, "<html>Just a moment...</html>",
                           { { "cf-ray", "8f00000000000000-HKG" }, { "server", "cloudflare" } });
        pointTo(server);

        maps::HallAPI api;
        api.setTransport(maps::HallAPI::Transport::Network);
        maps::HallError kind = maps::HallError::None;
        connect(&api, &maps::HallAPI::failed, this,
                [&](maps::HallError error, const QString&, const QString&) { kind = error; });

        api.search(maps::HallQuery{});
        QTRY_VERIFY_WITH_TIMEOUT(kind != maps::HallError::None, 5000);
        QCOMPARE(kind, maps::HallError::BlockedByWaf);
    }

    /// 200 但缺 slug/name：接口改版，不能当"没匹配到"
    void missingCoreFieldsIsSchemaChanged()
    {
        LoopbackServer server;
        QVERIFY(server.isListening());
        server.setResponse(200, R"([{"foo":"bar","rating":1}])");
        pointTo(server);

        maps::HallAPI api;
        api.setTransport(maps::HallAPI::Transport::Network);
        maps::HallError kind = maps::HallError::None;
        connect(&api, &maps::HallAPI::failed, this,
                [&](maps::HallError error, const QString&, const QString&) { kind = error; });

        api.search(maps::HallQuery{});
        QTRY_VERIFY_WITH_TIMEOUT(kind != maps::HallError::None, 5000);
        QCOMPARE(kind, maps::HallError::SchemaChanged);
    }

    /// 200 空数组：是"没有匹配"，不是故障
    void emptyResultIsEmpty()
    {
        LoopbackServer server;
        QVERIFY(server.isListening());
        server.setResponse(200, "[]");
        pointTo(server);

        maps::HallAPI api;
        api.setTransport(maps::HallAPI::Transport::Network);
        maps::HallError kind = maps::HallError::None;
        connect(&api, &maps::HallAPI::failed, this,
                [&](maps::HallError error, const QString&, const QString&) { kind = error; });

        api.search(maps::HallQuery{});
        QTRY_VERIFY_WITH_TIMEOUT(kind != maps::HallError::None, 5000);
        QCOMPARE(kind, maps::HallError::Empty);
    }

    /// 正常一页：字段进 HallItem
    void validRowIsParsed()
    {
        LoopbackServer server;
        QVERIFY(server.isListening());
        server.setResponse(200,
                           R"([{"slug":"rc4","name":"Ragecraft IV","version":"1.20.1","map_uuid":"uuid-1",)"
                           R"("avg_rating":4.46,"sort_date":"2024-05-01","edition":"java"}])");
        pointTo(server);

        maps::HallAPI api;
        api.setTransport(maps::HallAPI::Transport::Network);
        QList<maps::HallItem> items;
        bool done = false;
        connect(&api, &maps::HallAPI::searchDone, this, [&](const QList<maps::HallItem>& rows) {
            items = rows;
            done = true;
        });

        api.search(maps::HallQuery{});
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        QCOMPARE(items.size(), 1);
        QCOMPARE(items.first().slug, QStringLiteral("rc4"));
        QCOMPARE(items.first().title, QStringLiteral("Ragecraft IV"));
        QCOMPARE(items.first().version, QStringLiteral("1.20.1"));
        QCOMPARE(items.first().rating, 4.5);
        QCOMPARE(items.first().releaseDate, QStringLiteral("2024-05-01"));
    }

    /// 底线：在线刷新失败不清本地缓存，旧快照原样可读
    void onlineFailureKeepsExistingCache()
    {
        maps::HallSnapshot snapshot;
        snapshot.fetchedAt = QDateTime::currentDateTimeUtc();
        snapshot.listRows.append(QJsonObject{ { QStringLiteral("slug"), QStringLiteral("keep-me") },
                                              { QStringLiteral("name"), QStringLiteral("Keep Me") } });
        QVERIFY(maps::HallCache::save(snapshot));

        LoopbackServer server;
        QVERIFY(server.isListening());
        server.setResponse(401, R"({"code":"PGRST301","message":"JWT expired"})");
        pointTo(server);

        maps::HallAPI api;
        api.setTransport(maps::HallAPI::Transport::Network);
        bool finished = false;
        bool ok = true;
        connect(&api, &maps::HallAPI::syncDone, this, [&](bool success, const QString&) {
            finished = true;
            ok = success;
        });

        api.syncLibrary();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
        QVERIFY(!ok);

        const auto after = maps::HallCache::load();
        QVERIFY(after.isValid());
        QCOMPARE(after.listRows.size(), 1);
        QCOMPARE(after.listRows.first().toObject().value(QStringLiteral("slug")).toString(),
                 QStringLiteral("keep-me"));
    }

   private:
    QTemporaryDir m_temp;
    QString m_original;
};

QTEST_GUILESS_MAIN(HallAPITest)

#include "HallAPI_test.moc"
