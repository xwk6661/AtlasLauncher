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
#include <QTemporaryDir>
#include <QTest>

#include "maps/MapProjectArchive.h"

/// 归档标记与 Modrinth 清单：只测纯磁盘逻辑，不碰实例对象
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
        info.officialFiles.append(
            { QStringLiteral("mods/example.jar"), QStringLiteral("example.invalid/example.jar"), QStringLiteral("abc123"), 42 });

        QString error;
        QVERIFY2(maps::archive::writeInfo(dir.path(), info, &error), qPrintable(error));
        QVERIFY(maps::archive::isArchived(dir.path()));

        const auto read = maps::archive::readInfo(dir.path());
        QVERIFY(read.isValid());
        QVERIFY(read.kind == maps::archive::Kind::Pack);
        QCOMPARE(read.previousGroup, QStringLiteral("RPG"));
        QCOMPARE(read.freedBytes, qint64(12345678));
        QCOMPARE(read.keptBytes, qint64(345678));
        QCOMPARE(read.officialFiles.size(), 1);
        QCOMPARE(read.officialFiles.first().path, QStringLiteral("mods/example.jar"));
        QCOMPARE(read.officialFiles.first().sha1, QStringLiteral("abc123"));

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
};

QTEST_GUILESS_MAIN(MapProjectArchiveTest)

#include "MapProjectArchive_test.moc"
