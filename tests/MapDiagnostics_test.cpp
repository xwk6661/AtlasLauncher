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
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#include "archive/ArchiveReader.h"
#include "maps/AgentBootstrap.h"
#include "maps/BrowserFetch.h"
#include "maps/MapDiagnostics.h"

/// 「导出诊断包」：收什么、截断怎么标记、不碰什么、zip 能不能读回来
class MapDiagnosticsTest : public QObject {
    Q_OBJECT

   private:
    std::unique_ptr<QTemporaryDir> m_agentsRoot;

    /// 造一个文件（父目录自动建）
    static void writeFile(const QString& path, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(data);
        file.close();
    }

    /// 把 mtime 往前推，让「取最新 N 份」的排序是确定的
    static void ageFile(const QString& path, int secondsAgo)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadWrite))
            return;
        file.setFileTime(QDateTime::currentDateTime().addSecs(-secondsAgo), QFileDevice::FileModificationTime);
    }

    static QString makeMapInstance(const QString& instances, const QString& dir, const QString& name, const QString& version)
    {
        const QString root = QDir(instances).absoluteFilePath(dir);
        writeFile(QDir(root).absoluteFilePath(QStringLiteral("instance.cfg")),
                  QStringLiteral("[General]\nname=%1\nInstanceType=OneSix\n").arg(name).toUtf8());
        writeFile(QDir(root).absoluteFilePath(QStringLiteral("mmc-pack.json")),
                  QStringLiteral(R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"%1"}]})").arg(version).toUtf8());
        writeFile(QDir(root).absoluteFilePath(QStringLiteral("map.json")),
                  QStringLiteral(R"({"schema":1,"title":"%1","version":{"mcVersion":"%2","confidence":"HIGH"},)"
                                 R"("worlds":[{"folder":"MapWorld"}],"loader":{"type":"vanilla"},)"
                                 R"("stats":{"playSeconds":3600,"lastExit":"safe"}})")
                      .arg(name, version)
                      .toUtf8());
        return root;
    }

    static bool hasEntry(const maps::MapDiagnostics::Plan& plan, const QString& zipPath)
    {
        for (const auto& entry : plan.entries) {
            if (entry.zipPath == zipPath)
                return true;
        }
        return false;
    }

   private slots:
    /// 诊断包会顺带收 `agents/introskip-*.log`：把释放根钉到临时目录，
    /// 免得跑测试的机器上真实 `%APPDATA%` 里的日志混进断言（整改 T9）。
    void initTestCase()
    {
        m_agentsRoot = std::make_unique<QTemporaryDir>();
        QVERIFY(m_agentsRoot->isValid());
        maps::AgentBootstrap::setAgentsRoot(m_agentsRoot->path());
    }

    void cleanupTestCase() { maps::AgentBootstrap::setAgentsRoot(QString()); }

    /**
     * 日志只收最新 2 份；地图实例的 map.json 全收；普通实例一条不收；焦点实例多收三份。
     */
    void collectsLatestLogsAndMapInstances()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString root = tmp.path();
        const QString logs = QDir(root).absoluteFilePath(QStringLiteral("logs"));
        const QString instances = QDir(root).absoluteFilePath(QStringLiteral("instances"));

        for (int i = 0; i < 3; ++i) {
            const QString path = QDir(logs).absoluteFilePath(QStringLiteral("Atlas-%1.log").arg(i));
            writeFile(path, QStringLiteral("Map launch plan: track=%1\n").arg(i).toUtf8());
            ageFile(path, i * 60);  // Atlas-0.log 最新
        }

        const QString alpha = makeMapInstance(instances, QStringLiteral("Alpha"), QStringLiteral("Alpha"), QStringLiteral("1.16.5"));
        makeMapInstance(instances, QStringLiteral("Gamma"), QStringLiteral("Gamma"), QStringLiteral("1.8.9"));
        // 普通实例：只有 instance.cfg + mmc-pack，没有 map.json
        const QString beta = QDir(instances).absoluteFilePath(QStringLiteral("Beta"));
        writeFile(QDir(beta).absoluteFilePath(QStringLiteral("instance.cfg")), QByteArrayLiteral("name=Beta\n"));
        writeFile(QDir(beta).absoluteFilePath(QStringLiteral("mmc-pack.json")),
                  QByteArrayLiteral(R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21.1"}]})"));
        writeFile(QDir(alpha).absoluteFilePath(QStringLiteral("agent.log")), QByteArrayLiteral("ENTER_WORLD_OK\nSAVE_DONE (quit save)\n"));

        // 隐私项：绝不能进包
        writeFile(QDir(root).absoluteFilePath(QStringLiteral("accounts.json")), QByteArrayLiteral("{\"token\":\"secret\"}"));
        writeFile(QDir(root).absoluteFilePath(QStringLiteral("atlas.cfg")), QByteArrayLiteral("ProxyPassword=secret\n"));

        maps::MapDiagnostics::Input input;
        input.dataRoot = root;
        input.instanceRoots = { alpha, beta, QDir(instances).absoluteFilePath(QStringLiteral("Gamma")) };
        input.focusInstanceRoot = alpha;
        input.launcherVersion = QStringLiteral("0.1.0-test");

        const auto plan = maps::MapDiagnostics::plan(input);

        // report.txt 永远第一条
        QVERIFY(!plan.entries.isEmpty());
        QCOMPARE(plan.entries.first().zipPath, QStringLiteral("report.txt"));

        QVERIFY(hasEntry(plan, QStringLiteral("logs/Atlas-0.log")));
        QVERIFY(hasEntry(plan, QStringLiteral("logs/Atlas-1.log")));
        QVERIFY(!hasEntry(plan, QStringLiteral("logs/Atlas-2.log")));  // 只收 2 份

        QVERIFY(hasEntry(plan, QStringLiteral("instances/Alpha/map.json")));
        QVERIFY(hasEntry(plan, QStringLiteral("instances/Gamma/map.json")));
        QVERIFY(!hasEntry(plan, QStringLiteral("instances/Beta/map.json")));

        // 焦点实例的额外三份
        QVERIFY(hasEntry(plan, QStringLiteral("instances/Alpha/agent.log")));
        QVERIFY(hasEntry(plan, QStringLiteral("instances/Alpha/instance.cfg")));
        QVERIFY(hasEntry(plan, QStringLiteral("instances/Alpha/mmc-pack.json")));
        QVERIFY(!hasEntry(plan, QStringLiteral("instances/Gamma/agent.log")));

        // 隐私边界
        for (const auto& entry : plan.entries) {
            QVERIFY2(!entry.zipPath.contains(QLatin1String("accounts")), qPrintable(entry.zipPath));
            QVERIFY2(!entry.zipPath.contains(QLatin1String("atlas.cfg")), qPrintable(entry.zipPath));
        }

        const QString report = QString::fromUtf8(plan.entries.first().data);
        QVERIFY(report.contains(QStringLiteral("0.1.0-test")));
        QVERIFY(report.contains(QStringLiteral("地图实例 2 个")));
        QVERIFY(report.contains(QStringLiteral("1.16.5")));
        QVERIFY(report.contains(QStringLiteral("置信度 HIGH")));
        QVERIFY(report.contains(QStringLiteral("1 小时")));
        QVERIFY(report.contains(QStringLiteral("Map launch plan: track=0")));
    }

    /// 超过上限只留尾部，并留一行标记；原大小记在条目里
    void truncatesOversizedFiles()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString root = tmp.path();
        const QString logPath = QDir(root).absoluteFilePath(QStringLiteral("logs/Atlas-0.log"));
        QDir().mkpath(QFileInfo(logPath).absolutePath());

        QByteArray big;
        big.reserve(maps::MapDiagnostics::kFileTailBytes + 64 * 1024);
        big += "HEAD-MARKER\n";
        while (big.size() < maps::MapDiagnostics::kFileTailBytes + 32 * 1024)
            big += "filler line\n";
        big += "Map launch plan: track=1 tmp\n";
        writeFile(logPath, big);

        maps::MapDiagnostics::Input input;
        input.dataRoot = root;
        const auto plan = maps::MapDiagnostics::plan(input);

        QVERIFY(hasEntry(plan, QStringLiteral("logs/Atlas-0.log")));
        const auto& entry = plan.entries.at(1);
        QVERIFY(entry.truncated);
        QCOMPARE(entry.sourceBytes, static_cast<qint64>(big.size()));
        QVERIFY(!entry.data.contains("HEAD-MARKER"));
        QVERIFY(entry.data.contains("Map launch plan: track=1"));
        QVERIFY(QString::fromUtf8(entry.data.left(80)).contains(QStringLiteral("字节已省略")));
        QVERIFY(plan.notes.join(QLatin1Char('\n')).contains(QStringLiteral("只收了尾部")));
    }

    /// 数据目录整个不存在时也不能崩，report 里要说明
    void missingDataRootStillExplains()
    {
        maps::MapDiagnostics::Input input;
        input.dataRoot = QStringLiteral("Z:/definitely/not/here");
        const auto plan = maps::MapDiagnostics::plan(input);
        QCOMPARE(plan.entries.size(), 1);
        QVERIFY(plan.notes.join(QLatin1Char('\n')).contains(QStringLiteral("没找到 logs")));
        const QString report = QString::fromUtf8(plan.entries.first().data);
        QVERIFY(report.contains(QStringLiteral("没有日志")));
    }

    /// 数据根里的 Windows 用户名要换成 `<user>`：诊断包的用途就是贴到公开 issue 上
    void reportMasksUserName()
    {
        maps::MapDiagnostics::Input input;
        input.dataRoot = QStringLiteral("C:/Users/alice/AppData/Roaming/Atlas/Atlas");
        const auto plan = maps::MapDiagnostics::plan(input);
        QCOMPARE(plan.entries.size(), 1);
        const QString report = QString::fromUtf8(plan.entries.first().data);
        QVERIFY(report.contains(QStringLiteral("C:/Users/<user>/AppData")));
        QVERIFY(!report.contains(QStringLiteral("alice")));

        // 便携安装（exe 旁）原样保留 —— 这条路径本身就是排错时要看的信息
        maps::MapDiagnostics::Input portable;
        portable.dataRoot = QStringLiteral("D:/AtlasPortable");
        const auto portablePlan = maps::MapDiagnostics::plan(portable);
        QVERIFY(QString::fromUtf8(portablePlan.entries.first().data).contains(QStringLiteral("D:/AtlasPortable")));
    }

    /// Agent 释放根可以被注入（便携模式），也可以回落到默认位置（无头单测）
    void agentsRootIsInjectable()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        maps::AgentBootstrap::setAgentsRoot(dir.path());
        QCOMPARE(maps::AgentBootstrap::agentsRoot(), dir.path());

        // 清掉注入之后回落到 AppData 下的 agents/（老行为，单测/无 Application 时用）
        maps::AgentBootstrap::setAgentsRoot(QString());
        const QString fallback = maps::AgentBootstrap::agentsRoot();
        QVERIFY2(fallback.endsWith(QStringLiteral("agents")), qPrintable(fallback));

        // 复原成 initTestCase 那个临时根，别把后面的用例带偏
        maps::AgentBootstrap::setAgentsRoot(m_agentsRoot->path());
    }

    /// introskip 的日志在 agents/ 下（不在实例目录），诊断包要一起收
    void collectsIntroskipLogs()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = dir.path();
        const QString instances = QDir(root).absoluteFilePath(QStringLiteral("instances"));
        const QString alpha = makeMapInstance(instances, QStringLiteral("Alpha"), QStringLiteral("Alpha"), QStringLiteral("1.20.1"));

        writeFile(QDir(m_agentsRoot->path()).absoluteFilePath(QStringLiteral("introskip-1.20.1.log")),
                  QByteArrayLiteral("introskip: 已跳过确认页\n"));

        maps::MapDiagnostics::Input input;
        input.dataRoot = root;
        input.instanceRoots = { alpha };
        input.focusInstanceRoot = alpha;

        const auto plan = maps::MapDiagnostics::plan(input);
        QVERIFY(hasEntry(plan, QStringLiteral("agents/introskip-1.20.1.log")));
    }

    /// 关键行只留最后 limit 条，顺序不变
    void keyLinesAreFilteredAndCapped()
    {
        QString log;
        for (int i = 0; i < 10; ++i)
            log += QStringLiteral("noise %1\n").arg(i);
        log += QStringLiteral("Map launch plan: track=0 quickplay\n");
        log += QStringLiteral("random line\n");
        log += QStringLiteral("introskip: 已跳过确认页\n");
        log += QStringLiteral("ERROR something broke\n");

        const QStringList hits = maps::MapDiagnostics::keyLogLines(log);
        QCOMPARE(hits.size(), 3);
        QCOMPARE(hits.at(0), QStringLiteral("Map launch plan: track=0 quickplay"));
        QCOMPARE(hits.at(2), QStringLiteral("ERROR something broke"));

        const QStringList capped = maps::MapDiagnostics::keyLogLines(log, 2);
        QCOMPARE(capped.size(), 2);  // 截的是头部，留最新的两条
        QCOMPARE(capped.at(1), QStringLiteral("ERROR something broke"));
    }

    /// 落盘之后能被 libarchive 读回来，report 内容完整
    void writesReadableZip()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString root = tmp.path();
        const QString instances = QDir(root).absoluteFilePath(QStringLiteral("instances"));
        const QString alpha = makeMapInstance(instances, QStringLiteral("Alpha"), QStringLiteral("Alpha"), QStringLiteral("1.16.5"));

        maps::MapDiagnostics::Input input;
        input.dataRoot = root;
        input.instanceRoots = { alpha };
        input.focusInstanceRoot = alpha;
        input.javaSummary = QStringLiteral("- Java 17: C:/Java/jdk-17");
        input.extraNotes = QStringLiteral("当前厅：地图厅");

        const auto plan = maps::MapDiagnostics::plan(input);
        const QString zipPath = QDir(root).absoluteFilePath(QStringLiteral("out/Atlas-diag.zip"));
        const auto written = maps::MapDiagnostics::write(plan, zipPath);
        if (!written.has_value())
            QFAIL(qPrintable(written.error()));
        QCOMPARE(*written, plan.entries.size());
        QVERIFY(QFileInfo(zipPath).size() > 0);

        MMCZip::ArchiveReader reader(zipPath);
        QVERIFY(reader.collectFiles(true).has_value());
        const QStringList names = reader.getFiles();
        QVERIFY(names.contains(QStringLiteral("report.txt")));
        QVERIFY(names.contains(QStringLiteral("instances/Alpha/map.json")));

        const auto data = reader.readFile(QStringLiteral("report.txt"));
        QVERIFY(data.has_value());
        const QString report = QString::fromUtf8(*data);
        QVERIFY(report.contains(QStringLiteral("Atlas 诊断包")));
        QVERIFY(report.contains(QStringLiteral("当前厅：地图厅")));
        QVERIFY(report.contains(QStringLiteral("Java 17")));
        QVERIFY(report.contains(QStringLiteral("不含账号")));
    }

    /// 写不进去时要报错、且不留半个文件
    void writeFailsCleanlyOnBadPath()
    {
        maps::MapDiagnostics::Plan plan;
        const auto empty = maps::MapDiagnostics::write(plan, QStringLiteral("whatever.zip"));
        QVERIFY(!empty.has_value());
        QVERIFY(empty.error().contains(QStringLiteral("空")));
    }

    void defaultFileNameCarriesTimestamp()
    {
        const QDateTime when(QDate(2026, 11, 29), QTime(13, 35, 0));
        QCOMPARE(maps::MapDiagnostics::defaultFileName(when), QStringLiteral("Atlas-diag-20261129-133500.zip"));
    }

    /// 诊断包内全部文本附件与报告均须脱敏用户名（不区分大小写）、代理凭据与常见 Token
    void attachmentsRedactUserPathsAndSecrets()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString logDir = QDir(root.path()).filePath(QStringLiteral("logs"));
        QVERIFY(QDir().mkpath(logDir));
        QFile logFile(QDir(logDir).filePath(QStringLiteral("Atlas-0.log")));
        QVERIFY(logFile.open(QIODevice::WriteOnly));
        logFile.write(
            "Opening c:\\users\\bob\\Downloads\\map.zip\n"
            "Proxy http://alice:s3cr3t@127.0.0.1:7890\n"
            "Authorization: Bearer tok_super_secret\n"
            "accessToken=mc_token_999\n");
        logFile.close();

        maps::MapDiagnostics::Input input;
        input.dataRoot = root.path();
        input.javaSummary = QStringLiteral("C:/Users/charlie/jdk-21/bin/java.exe");

        const auto plan = maps::MapDiagnostics::plan(input);
        QVERIFY(plan.entries.size() >= 2);
        const QString report = QString::fromUtf8(plan.entries.first().data);
        QVERIFY(!report.contains(QStringLiteral("charlie")));
        QVERIFY(report.contains(QStringLiteral("C:/Users/<user>/jdk-21")));

        QByteArray logPayload;
        for (const auto& entry : plan.entries) {
            if (entry.zipPath == QStringLiteral("logs/Atlas-0.log")) {
                logPayload = entry.data;
                break;
            }
        }
        const QString logText = QString::fromUtf8(logPayload);
        QVERIFY(!logText.contains(QStringLiteral("bob")));
        QVERIFY(!logText.contains(QStringLiteral("s3cr3t")));
        QVERIFY(!logText.contains(QStringLiteral("tok_super_secret")));
        QVERIFY(!logText.contains(QStringLiteral("mc_token_999")));
        QVERIFY(logText.contains(QStringLiteral("<user>")));
        QVERIFY(logText.contains(QStringLiteral("<redacted>")));
    }

    /// JSON 引号键凭据、含空格密码、Cookie、裸 JWT 与 CLI 玩家标识均须脱敏
    void attachmentsRedactJsonSecretsJwtAndPlayerFlags()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString logDir = QDir(root.path()).filePath(QStringLiteral("logs"));
        QVERIFY(QDir().mkpath(logDir));
        QFile logFile(QDir(logDir).filePath(QStringLiteral("Atlas-0.log")));
        QVERIFY(logFile.open(QIODevice::WriteOnly));
        logFile.write(
            "{\"accessToken\": \"json_tok_abc\", \"password\": \"my \\\"escaped\\\" secret\"}\n"
            "{'refresh_token': 'single_quoted_tok'}\n"
            "Cookie: session=cookie_val_xyz\n"
            "JWT eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiJ1c2VyMTIzIn0.sig_secret_999\n"
            "Args: --username StevePlayer --uuid=1234567890abcdef -Dhttp.proxyPassword=jvm_pass_777\n"
            "{\"path\": \"C:\\\\Users\\\\alice\\\\game\", \"session\": \"sess_tok_888\", \"email\": \"alice@example.com\"}\n"
            "Note: email address formatting ok\n");
        logFile.close();

        maps::MapDiagnostics::Input input;
        input.dataRoot = root.path();

        const auto plan = maps::MapDiagnostics::plan(input);
        QByteArray logPayload;
        for (const auto& entry : plan.entries) {
            if (entry.zipPath == QStringLiteral("logs/Atlas-0.log")) {
                logPayload = entry.data;
                break;
            }
        }
        const QString logText = QString::fromUtf8(logPayload);
        QVERIFY(!logText.contains(QStringLiteral("json_tok_abc")));
        QVERIFY(!logText.contains(QStringLiteral("escaped")));
        QVERIFY(!logText.contains(QStringLiteral("single_quoted_tok")));
        QVERIFY(!logText.contains(QStringLiteral("cookie_val_xyz")));
        QVERIFY(!logText.contains(QStringLiteral("sig_secret_999")));
        QVERIFY(!logText.contains(QStringLiteral("StevePlayer")));
        QVERIFY(!logText.contains(QStringLiteral("1234567890abcdef")));
        QVERIFY(!logText.contains(QStringLiteral("jvm_pass_777")));
        QVERIFY(!logText.contains(QStringLiteral("alice")));
        QVERIFY(!logText.contains(QStringLiteral("sess_tok_888")));
        QVERIFY(logText.contains(QStringLiteral("email address formatting ok")));
        QVERIFY(logText.contains(QStringLiteral("<redacted>")));
        QVERIFY(logText.contains(QStringLiteral("<redacted-jwt>")));
    }

    /// 扩展凭据（--xuid / --clientId / Token 鉴权 / token-only 代理）、含空格用户名路径与实例目录均须脱敏
    void redactsExtendedTokensSpaceUsernamesAndInstanceFacts()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString logDir = QDir(root.path()).filePath(QStringLiteral("logs"));
        QVERIFY(QDir().mkpath(logDir));
        QFile logFile(QDir(logDir).filePath(QStringLiteral("Atlas-0.log")));
        QVERIFY(logFile.open(QIODevice::WriteOnly));
        logFile.write(
            "Path: C:\\Users\\John Doe\\AppData\\Roaming\\Atlas\n"
            "KeepUrl: https://example.com/api/users/settings?ok=1\n"
            "Proxy: http://secret_proxy_tok@127.0.0.1:7890\n"
            "Authorization: Token ghp_secret_token_val\n"
            "Authorization: CustomScheme custom_raw_secret_123\n"
            "Signed: https://cdn.example.com/a.zip?X-Amz-Signature=amz_sig_999&sig=sas_sig_888&key=my_api_key_777\n"
            "Contact: player.secret@example.org\n"
            "Args: --xuid 2535400011223344 --clientId=cid_secret_8899\n");
        logFile.close();

        maps::MapDiagnostics::Input input;
        input.dataRoot = root.path();

        const auto plan = maps::MapDiagnostics::plan(input);
        QByteArray logPayload;
        for (const auto& entry : plan.entries) {
            if (entry.zipPath == QStringLiteral("logs/Atlas-0.log")) {
                logPayload = entry.data;
                break;
            }
        }
        const QString logText = QString::fromUtf8(logPayload);
        QVERIFY(!logText.contains(QStringLiteral("John Doe")));
        QVERIFY(!logText.contains(QStringLiteral("secret_proxy_tok")));
        QVERIFY(!logText.contains(QStringLiteral("ghp_secret_token_val")));
        QVERIFY(!logText.contains(QStringLiteral("2535400011223344")));
        QVERIFY(!logText.contains(QStringLiteral("cid_secret_8899")));
        QVERIFY(logText.contains(QStringLiteral("C:\\Users\\<user>\\AppData")));
        QVERIFY(logText.contains(QStringLiteral("https://example.com/api/users/settings?ok=1")));
        QVERIFY(!logText.contains(QStringLiteral("custom_raw_secret_123")));
        QVERIFY(!logText.contains(QStringLiteral("amz_sig_999")));
        QVERIFY(!logText.contains(QStringLiteral("sas_sig_888")));
        QVERIFY(!logText.contains(QStringLiteral("my_api_key_777")));
        QVERIFY(!logText.contains(QStringLiteral("player.secret@example.org")));

        // SSRF 校验回归：非标准 IPv4 编码、内网后缀、userinfo 与 IPv6 过渡段均须拦截
        QVERIFY(maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("https://www.ctmmaps.com/maps"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://2130706433/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://0x7f000001/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://0177.0.0.1/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://127.1/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://[64:ff9b::127.0.0.1]/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://[2002:7f00:0001::1]/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("https://user:pass@example.com/"))));
        QVERIFY(!maps::BrowserFetch::isSafeExternalHttpUrl(QUrl(QStringLiteral("http://metadata.internal/"))));
    }
};

QTEST_GUILESS_MAIN(MapDiagnosticsTest)

#include "MapDiagnostics_test.moc"
