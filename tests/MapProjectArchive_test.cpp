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
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include "maps/LocalPackUpdateTask.h"
#include <QCryptographicHash>
#include <atomic>

#include "maps/MapProjectArchive.h"
#include "maps/MapProjectRestoreTask.h"

/// 归档标记、多平台整合包清单与自打包整合包增量更新：只测纯磁盘逻辑，不碰实例对象
class MapProjectArchiveTest : public QObject {
    Q_OBJECT

   private:
    static void writeFile(const QString& path, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(data);
        file.close();
    }

    static QByteArray readFile(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return file.readAll();
    }

   private slots:
    void markerRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        maps::archive::Info info;
        info.valid = true;
        info.kind = maps::archive::Kind::Pack;
        info.archivedAt = QDateTime::currentDateTimeUtc();
        info.previousGroup = QStringLiteral("RPG");
        info.freedBytes = 12345678;
        info.keptBytes = 345678;
        info.limited = false;
        info.pending = false;
        info.officialFiles.append({ QStringLiteral("mods/example.jar"), QStringLiteral("example.invalid/example.jar"),
                                    QStringLiteral("abc123"), 42, QStringLiteral("modrinth"), 0, 0 });
        info.officialFiles.append(
            { QStringLiteral("mods/cf-mod.jar"), QString(), QStringLiteral("def456"), 99, QStringLiteral("curseforge"), 12345, 67890 });

        QString error;
        QVERIFY2(maps::archive::writeInfo(dir.path(), info, &error), qPrintable(error));
        QVERIFY(maps::archive::isArchived(dir.path()));

        const auto read = maps::archive::readInfo(dir.path());
        QVERIFY(read.isValid());
        QVERIFY(read.kind == maps::archive::Kind::Pack);
        QCOMPARE(read.previousGroup, QStringLiteral("RPG"));
        QCOMPARE(read.freedBytes, qint64(12345678));
        QCOMPARE(read.keptBytes, qint64(345678));
        QCOMPARE(read.officialFiles.size(), 2);
        QCOMPARE(read.officialFiles.at(0).path, QStringLiteral("mods/example.jar"));
        QCOMPARE(read.officialFiles.at(0).sha1, QStringLiteral("abc123"));
        QCOMPARE(read.officialFiles.at(0).provider, QStringLiteral("modrinth"));
        QCOMPARE(read.officialFiles.at(1).path, QStringLiteral("mods/cf-mod.jar"));
        QCOMPARE(read.officialFiles.at(1).provider, QStringLiteral("curseforge"));
        QCOMPARE(read.officialFiles.at(1).projectId, 12345);
        QCOMPARE(read.officialFiles.at(1).fileId, 67890);

        maps::archive::clearInfo(dir.path());
        QVERIFY(!maps::archive::isArchived(dir.path()));
    }

    void modrinthModsOnlyTakesMods()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir().mkpath(QDir(dir.path()).filePath(QStringLiteral(".minecraft")));

        const QByteArray index = R"({
            "files": [
                {"path": "mods/a.jar", "fileSize": 10, "hashes": {"sha1": "aaa"}, "downloads": ["example.invalid/a.jar"]},
                {"path": "config/b.json", "fileSize": 20, "hashes": {"sha1": "bbb"}, "downloads": ["example.invalid/b.json"]},
                {"path": "mods/c.jar", "fileSize": 30, "hashes": {"sha1": "ccc"}, "downloads": ["example.invalid/c.jar"]},
                {"path": "../escape.jar", "fileSize": 40}
            ]
        })";
        writeFile(QDir(dir.path()).filePath(QStringLiteral("mrpack/modrinth.index.json")), index);

        const auto mods = maps::archive::modrinthMods(dir.path());
        QCOMPARE(mods.size(), 2);
        QCOMPARE(mods.at(0).path, QStringLiteral("mods/a.jar"));
        QCOMPARE(mods.at(0).size, qint64(10));
        QCOMPARE(mods.at(1).path, QStringLiteral("mods/c.jar"));
        QCOMPARE(mods.at(1).sha1, QStringLiteral("ccc"));
    }

    /// CurseForge 整合包：通过 flame/manifest.json + mods/.index/*.pw.toml 反查官方模组，自装模组不被误删
    void flameModsMatchesManifestAndIndex()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString game = QDir(dir.path()).filePath(QStringLiteral(".minecraft"));

        const QByteArray manifest = R"({
            "minecraft": {"version": "1.20.1", "modLoaders": [{"id": "forge-47.2.0", "primary": true}]},
            "manifestType": "minecraftModpack",
            "manifestVersion": 1,
            "name": "CFPack",
            "version": "1.0",
            "files": [
                {"projectID": 1001, "fileID": 2001, "required": true}
            ]
        })";
        writeFile(QDir(dir.path()).filePath(QStringLiteral("flame/manifest.json")), manifest);
        writeFile(QDir(game).filePath(QStringLiteral("mods/official-cf.jar")), QByteArray(128, 'a'));
        writeFile(QDir(game).filePath(QStringLiteral("mods/user-extra-cf.jar")), QByteArray(64, 'b'));

        const QByteArray officialToml =
            "name = 'Official CF'\n"
            "filename = 'official-cf.jar'\n"
            "side = 'both'\n"
            "[download]\n"
            "mode = 'metadata:curseforge'\n"
            "url = ''\n"
            "hash-format = 'sha1'\n"
            "hash = '1111aaaa'\n"
            "[update.curseforge]\n"
            "project-id = 1001\n"
            "file-id = 2001\n";
        const QByteArray userExtraToml =
            "name = 'User Extra'\n"
            "filename = 'user-extra-cf.jar'\n"
            "side = 'both'\n"
            "[download]\n"
            "mode = 'metadata:curseforge'\n"
            "url = ''\n"
            "hash-format = 'sha1'\n"
            "hash = '2222bbbb'\n"
            "[update.curseforge]\n"
            "project-id = 9999\n"
            "file-id = 8888\n";
        writeFile(QDir(game).filePath(QStringLiteral("mods/.index/official-cf.pw.toml")), officialToml);
        writeFile(QDir(game).filePath(QStringLiteral("mods/.index/user-extra.pw.toml")), userExtraToml);

        QVERIFY(maps::archive::hasFlameManifest(dir.path()));
        const auto mods = maps::archive::archivablePackMods(dir.path());
        QCOMPARE(mods.size(), 1);
        QCOMPARE(mods.first().path, QStringLiteral("mods/official-cf.jar"));
        QCOMPARE(mods.first().provider, QStringLiteral("curseforge"));
        QCOMPARE(mods.first().projectId, 1001);
        QCOMPARE(mods.first().fileId, 2001);
        QCOMPARE(mods.first().size, qint64(128));

        const auto est = maps::archive::measure(dir.path(), game, false);
        QVERIFY(!est.limited);
        QCOMPARE(est.freedBytes, qint64(128));
    }

    /// 无官方清单的自打包整合包：mods/.index/*.pw.toml 中托管模组可归档，纯本地自装 jar 保留
    void packwizModsFallbackForSelfPackaged()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString game = QDir(dir.path()).filePath(QStringLiteral(".minecraft"));

        writeFile(QDir(game).filePath(QStringLiteral("mods/sodium.jar")), QByteArray(256, 's'));
        writeFile(QDir(game).filePath(QStringLiteral("mods/private-custom.jar")), QByteArray(512, 'p'));

        const QByteArray mrToml =
            "name = 'Sodium'\n"
            "filename = 'sodium.jar'\n"
            "side = 'client'\n"
            "[download]\n"
            "mode = 'url'\n"
            "url = 'https://example.invalid/sodium.jar'\n"
            "hash-format = 'sha1'\n"
            "hash = 'aaaa'\n"
            "[update.modrinth]\n"
            "mod-id = 'AANobbMI'\n"
            "version = 'v1'\n";
        writeFile(QDir(game).filePath(QStringLiteral("mods/.index/sodium.pw.toml")), mrToml);

        const auto mods = maps::archive::archivablePackMods(dir.path());
        QCOMPARE(mods.size(), 1);
        QCOMPARE(mods.first().path, QStringLiteral("mods/sodium.jar"));
        QCOMPARE(mods.first().provider, QStringLiteral("modrinth"));
        QCOMPARE(mods.first().url, QStringLiteral("https://example.invalid/sodium.jar"));

        const auto est = maps::archive::measure(dir.path(), game, false);
        QVERIFY(!est.limited);
        QCOMPARE(est.freedBytes, qint64(256));
    }

    /// 自打包整合包增量更新：保护存档/设置/已有配置/自装模组，第二轮自动清理上一版已移除的受管模组
    void localPackIncrementalUpdatePreservesUserData()
    {
        QTemporaryDir instDir;
        QTemporaryDir packV1Dir;
        QTemporaryDir packV2Dir;
        QVERIFY(instDir.isValid());
        QVERIFY(packV1Dir.isValid());
        QVERIFY(packV2Dir.isValid());

        const QString game = QDir(instDir.path()).filePath(QStringLiteral(".minecraft"));
        writeFile(QDir(game).filePath(QStringLiteral("saves/world1/level.dat")), "user-save");
        writeFile(QDir(game).filePath(QStringLiteral("options.txt")), "lang:zh_cn\n");
        writeFile(QDir(game).filePath(QStringLiteral("config/user.toml")), "user-custom-config");
        writeFile(QDir(game).filePath(QStringLiteral("mods/user-own-mod.jar")), "user-mod");
        writeFile(QDir(instDir.path()).filePath(QStringLiteral("mmc-pack.json")), "{\"v\":1}");

        // V1 压缩包内容（带一层顶级目录）
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/.minecraft/mods/core-v1.jar")), "core1");
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/.minecraft/mods/removed-in-v2.jar")), "old");
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/.minecraft/config/user.toml")), "pack-v1-config");
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/.minecraft/config/new.toml")), "new-v1-config");
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/.minecraft/saves/world1/level.dat")), "evil-overwrite");
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/.minecraft/options.txt")), "evil-options");
        writeFile(QDir(packV1Dir.path()).filePath(QStringLiteral("MyPack-1.0/mmc-pack.json")), "{\"v\":2}");

        maps::localpack::Options opts;
        opts.overwriteConfigs = false;
        const auto res1 = maps::localpack::applyExtractedPackDir(instDir.path(), game, packV1Dir.path(), QStringLiteral("MyPack-1.0.zip"),
                                                                 opts);
        QVERIFY2(res1.has_value(), res1.has_value() ? "" : qPrintable(res1.error()));
        QCOMPARE(res1->copiedFiles, 3);
        QCOMPARE(res1->skippedConfigs, 1);
        QCOMPARE(res1->removedStaleFiles, 0);
        QVERIFY(res1->updatedComponents);

        // 用户数据必须原封不动
        QCOMPARE(readFile(QDir(game).filePath(QStringLiteral("saves/world1/level.dat"))), QByteArray("user-save"));
        QCOMPARE(readFile(QDir(game).filePath(QStringLiteral("options.txt"))), QByteArray("lang:zh_cn\n"));
        QCOMPARE(readFile(QDir(game).filePath(QStringLiteral("config/user.toml"))), QByteArray("user-custom-config"));
        QCOMPARE(readFile(QDir(game).filePath(QStringLiteral("config/new.toml"))), QByteArray("new-v1-config"));
        QCOMPARE(readFile(QDir(game).filePath(QStringLiteral("mods/user-own-mod.jar"))), QByteArray("user-mod"));
        QCOMPARE(readFile(QDir(instDir.path()).filePath(QStringLiteral("mmc-pack.json"))), QByteArray("{\"v\":2}"));
        QCOMPARE(readFile(QDir(instDir.path()).filePath(QStringLiteral("mmc-pack.json.bak"))), QByteArray("{\"v\":1}"));

        const auto m1 = maps::localpack::readManifest(instDir.path());
        QVERIFY(m1.isValid());
        QVERIFY(!m1.packId.isEmpty());

        // V2 压缩包：移除 removed-in-v2.jar，新增 core-v2.jar
        writeFile(QDir(packV2Dir.path()).filePath(QStringLiteral(".minecraft/mods/core-v2.jar")), "core2");
        const auto res2 = maps::localpack::applyExtractedPackDir(instDir.path(), game, packV2Dir.path(), QStringLiteral("MyPack-2.0.zip"),
                                                                 opts);
        QVERIFY2(res2.has_value(), res2.has_value() ? "" : qPrintable(res2.error()));
        QCOMPARE(res2->copiedFiles, 1);
        QCOMPARE(res2->removedStaleFiles, 2);  // core-v1.jar + removed-in-v2.jar
        QVERIFY(!QFileInfo::exists(QDir(game).filePath(QStringLiteral("mods/removed-in-v2.jar"))));
        QVERIFY(!QFileInfo::exists(QDir(game).filePath(QStringLiteral("mods/core-v1.jar"))));
        QVERIFY(QFileInfo::exists(QDir(game).filePath(QStringLiteral("mods/core-v2.jar"))));
        // 玩家自装模组仍然保留
        QVERIFY(QFileInfo::exists(QDir(game).filePath(QStringLiteral("mods/user-own-mod.jar"))));

        const auto m2 = maps::localpack::readManifest(instDir.path());
        QCOMPARE(m2.packId, m1.packId);
    }

    /// 归档标记是玩家/别的工具都能改的文件：重装只认 mods/ 下的安全相对路径
    void readInfoDropsUnsafePaths()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QByteArray marker = R"({
            "schema": 1,
            "kind": "pack",
            "officialFiles": [
                {"path": "mods/ok.jar", "url": "example.invalid/ok.jar", "size": 1},
                {"path": "../../escape.jar", "url": "example.invalid/e.jar", "size": 1},
                {"path": "mods/../../escape.jar", "url": "example.invalid/e.jar", "size": 1},
                {"path": "/abs/evil.jar", "url": "example.invalid/e.jar", "size": 1},
                {"path": "saves/world/level.dat", "url": "example.invalid/l.dat", "size": 1}
            ]
        })";
        writeFile(QDir(dir.path()).filePath(QStringLiteral("archived.json")), marker);

        const auto info = maps::archive::readInfo(dir.path());
        QVERIFY(info.isValid());
        QCOMPARE(info.officialFiles.size(), 1);
        QCOMPARE(info.officialFiles.first().path, QStringLiteral("mods/ok.jar"));
    }

    void directoryBytesCountsNestedFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        writeFile(QDir(dir.path()).filePath(QStringLiteral("a.txt")), QByteArray(3, 'a'));
        writeFile(QDir(dir.path()).filePath(QStringLiteral("sub/b.txt")), QByteArray(5, 'b'));

        QCOMPARE(maps::archive::directoryBytes(dir.path()), qint64(8));
        QCOMPARE(maps::archive::directoryBytes(QDir(dir.path()).filePath(QStringLiteral("missing"))), qint64(0));
    }

    /// 增量更新中途取消时必须回滚已写改动，不留半旧半新损坏态
    void localPackUpdateRollsBackOnAbort()
    {
        QTemporaryDir instDir;
        QTemporaryDir packDir;
        QVERIFY(instDir.isValid());
        QVERIFY(packDir.isValid());

        const QString game = QDir(instDir.path()).filePath(QStringLiteral(".minecraft"));
        writeFile(QDir(game).filePath(QStringLiteral("mods/existing.jar")), "v1-original");
        writeFile(QDir(packDir.path()).filePath(QStringLiteral(".minecraft/mods/existing.jar")), "v2-new");
        writeFile(QDir(packDir.path()).filePath(QStringLiteral(".minecraft/mods/added.jar")), "added");

        std::atomic_bool aborted{ true };
        maps::localpack::Options opts;
        const auto res = maps::localpack::applyExtractedPackDir(instDir.path(), game, packDir.path(),
                                                                QStringLiteral("Pack-2.0.zip"), opts, &aborted);
        QVERIFY(!res.has_value());
        QCOMPARE(readFile(QDir(game).filePath(QStringLiteral("mods/existing.jar"))), QByteArray("v1-original"));
        QVERIFY(!QFileInfo::exists(QDir(game).filePath(QStringLiteral("mods/added.jar"))));
        QVERIFY(!maps::localpack::readManifest(instDir.path()).isValid());
    }

    /// 归档恢复跳过已有文件时必须校验 SHA-1，避免同大小损坏文件被误跳过
    void packRestoreExistingFileValidatesSha1()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString modPath = QDir(dir.path()).filePath(QStringLiteral("mod.jar"));
        const QByteArray payload("hello-world-mod");
        writeFile(modPath, payload);

        const QString goodSha1 = QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha1).toHex());
        const QString badSha1 = QStringLiteral("0000000000000000000000000000000000000000");

        QVERIFY(maps::archive::isExistingFileValid(modPath, payload.size(), goodSha1));
        QVERIFY(!maps::archive::isExistingFileValid(modPath, payload.size(), badSha1));
        QVERIFY(!maps::archive::isExistingFileValid(modPath, payload.size() + 1, goodSha1));
        QVERIFY(maps::archive::isExistingFileValid(modPath, payload.size(), QString()));
        QVERIFY(!maps::archive::isExistingFileValid(QDir(dir.path()).filePath(QStringLiteral("missing.jar")), payload.size(), goodSha1));
    }

    /// 模拟上次本地整合包更新中途崩溃残留 .atlas-pack-update-tx/journal.json，恢复函数应逆序还原原文件并清理新建文件
    void localPackUpdateRecoversPendingJournal()
    {
        QTemporaryDir instDir;
        QVERIFY(instDir.isValid());
        const QString game = QDir(instDir.path()).filePath(QStringLiteral(".minecraft"));
        const QString origMod = QDir(game).filePath(QStringLiteral("mods/orig.jar"));
        const QString createdMod = QDir(game).filePath(QStringLiteral("mods/partial-new.jar"));
        writeFile(origMod, "corrupted-v2");
        writeFile(createdMod, "partial-file");

        const QString txDir = QDir(instDir.path()).filePath(QStringLiteral(".atlas-pack-update-tx"));
        const QString bakFile = QDir(txDir).filePath(QStringLiteral("bak_1"));
        writeFile(bakFile, "intact-v1");

        QJsonObject journal;
        journal.insert(QStringLiteral("schema"), 1);
        journal.insert(QStringLiteral("created"), QJsonArray{ createdMod });
        QJsonObject bakEntry;
        bakEntry.insert(QStringLiteral("originalPath"), origMod);
        bakEntry.insert(QStringLiteral("backupPath"), bakFile);
        journal.insert(QStringLiteral("backups"), QJsonArray{ bakEntry });
        writeFile(QDir(txDir).filePath(QStringLiteral("journal.json")), QJsonDocument(journal).toJson(QJsonDocument::Compact));

        QVERIFY(maps::localpack::recoverPendingTransaction(instDir.path()));
        QCOMPARE(readFile(origMod), QByteArray("intact-v1"));
        QVERIFY(!QFileInfo::exists(createdMod));
        QVERIFY(!QFileInfo::exists(txDir));
    }

    /// 归档清单应拒绝 Windows 保留设备名、NTFS ADS 冒号与尾部点
    void rejectsWindowsReservedNamesAndAds()
    {
        QTemporaryDir instDir;
        QVERIFY(instDir.isValid());
        const QString archivedPath = QDir(instDir.path()).filePath(QStringLiteral("archived.json"));
        writeFile(archivedPath,
                  QByteArray("{\"schema\":1,\"kind\":\"modpack\",\"mode\":\"full\",\"officialFiles\":["
                             "{\"path\":\"mods/CON.jar\",\"url\":\"https://example.com/con.jar\"},"
                             "{\"path\":\"mods/evil:ads.jar\",\"url\":\"https://example.com/ads.jar\"},"
                             "{\"path\":\"mods/trailing..jar.\",\"url\":\"https://example.com/dot.jar\"},"
                             "{\"path\":\"mods/valid.jar\",\"url\":\"https://example.com/valid.jar\"}]}"));

        const auto info = maps::archive::readInfo(instDir.path());
        QVERIFY(info.isValid());
        QCOMPARE(info.officialFiles.size(), 1);
        QCOMPARE(info.officialFiles.first().path, QStringLiteral("mods/valid.jar"));
    }
};

QTEST_GUILESS_MAIN(MapProjectArchiveTest)

#include "MapProjectArchive_test.moc"
