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
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include "FileSystem.h"
#include "maps/MapHallLink.h"
#include "maps/MapLinkService.h"

/**
 * `MapLinkService` 的文件层：关联是"实例根的文件 + 库索引的一条"，两侧同时变。
 *
 * 这里只测不依赖 `Application` 的那部分 —— 库索引与实例列表都需要真实的 `Application`，
 * 在 GUILESS driver 里起不来（和 MapVariant / MapSeriesNames 同样的边界）。
 * 覆盖的是审计里最容易写错的三条：投影只认已确认、解除要删干净、别人家的包不碰。
 */
class MapLinkServiceTest : public QObject {
    Q_OBJECT

   private:
    /// 造一个实例根：`map.json` + `saves/MapWorld/level.dat`
    static void makeInstance(const QString& root, const QString& libraryFile)
    {
        QVERIFY(QDir().mkpath(FS::PathCombine(root, QStringLiteral("saves/MapWorld"))));
        QJsonObject archive{ { "path", QStringLiteral("D:/maps/origin.zip") },
                             { "libraryCopy", QStringLiteral("D:/library/%1").arg(libraryFile) } };
        QJsonObject rootObject{ { "schema", 1 }, { "title", QStringLiteral("Test Map") }, { "archive", archive } };
        QFile file(FS::PathCombine(root, QStringLiteral("map.json")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(rootObject).toJson());
        file.close();
    }

   private slots:
    void libraryFileNameComesFromLibraryCopy()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = FS::PathCombine(dir.path(), QStringLiteral("instance-a"));
        makeInstance(root, QStringLiteral("[1.16.5]Final Paradox v1.1.15.zip"));

        QCOMPARE(maps::MapLinkService::libraryFileForInstance(root),
                 QStringLiteral("[1.16.5]Final Paradox v1.1.15.zip"));
    }

    void missingMapJsonHasNoLibraryFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(maps::MapLinkService::libraryFileForInstance(dir.path()).isEmpty());
    }

    void confirmedLinkIsWrittenToTheInstance()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = FS::PathCombine(dir.path(), QStringLiteral("instance-a"));
        makeInstance(root, QStringLiteral("A.zip"));

        const int changed = maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("A.zip") },
                                                                      QStringLiteral("lacuna_sanctum"),
                                                                      QStringLiteral("Lacuna Sanctum"),
                                                                      QStringLiteral("uuid-1"), true);
        QCOMPARE(changed, 1);

        const auto link = maps::MapHallLink::load(root);
        QVERIFY(link.isValid());
        QCOMPARE(link.slug, QStringLiteral("lacuna_sanctum"));
        QCOMPARE(link.title, QStringLiteral("Lacuna Sanctum"));
        QCOMPARE(link.mapUuid, QStringLiteral("uuid-1"));
    }

    void unconfirmedLinkIsNotProjected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = FS::PathCombine(dir.path(), QStringLiteral("instance-a"));
        makeInstance(root, QStringLiteral("A.zip"));

        // 自动匹配只写库（verified:false），不该往实例里塞一条"这个实例进这张图"
        const int changed = maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("A.zip") },
                                                                      QStringLiteral("guessed_slug"), QString(), QString(), false);
        QCOMPARE(changed, 0);
        QVERIFY(!maps::MapHallLink::load(root).isValid());
    }

    void emptySlugRemovesTheLink()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = FS::PathCombine(dir.path(), QStringLiteral("instance-a"));
        makeInstance(root, QStringLiteral("A.zip"));

        maps::MapHallLink link;
        link.slug = QStringLiteral("somewhere");
        QVERIFY(link.save(root));
        QVERIFY(maps::MapHallLink::load(root).isValid());

        const int changed = maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("A.zip") }, QString(), QString(),
                                                                      QString(), false);
        QCOMPARE(changed, 1);
        QVERIFY(!maps::MapHallLink::load(root).isValid());

        // 本来就没链接：再解除一次不算改动（避免每次点都返回 1）
        QCOMPARE(maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("A.zip") }, QString(), QString(),
                                                            QString(), false),
                 0);
    }

    void otherPackagesAreLeftAlone()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = FS::PathCombine(dir.path(), QStringLiteral("instance-a"));
        makeInstance(root, QStringLiteral("A.zip"));

        const int changed = maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("B.zip") },
                                                                      QStringLiteral("other_map"), QStringLiteral("Other"),
                                                                      QString(), true);
        QCOMPARE(changed, 0);
        QVERIFY(!maps::MapHallLink::load(root).isValid());
    }

    void repeatedLinkDoesNotRewrite()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = FS::PathCombine(dir.path(), QStringLiteral("instance-a"));
        makeInstance(root, QStringLiteral("A.zip"));

        QCOMPARE(maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("A.zip") }, QStringLiteral("s"),
                                                            QStringLiteral("T"), QStringLiteral("u"), true),
                 1);
        // 同一份结论再来一次 = 0（时间戳不该被反复刷新；也免得库页每次刷新都触发写盘）
        QCOMPARE(maps::MapLinkService::applyToInstanceRoots({ root }, { QStringLiteral("A.zip") }, QStringLiteral("s"),
                                                            QStringLiteral("T"), QStringLiteral("u"), true),
                 0);
    }
};

QTEST_GUILESS_MAIN(MapLinkServiceTest)

#include "MapLinkService_test.moc"
