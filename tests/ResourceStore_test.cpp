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
#include <QTest>

#include "maps/ResourceStore.h"

class ResourceStoreTest : public QObject {
    Q_OBJECT

   private slots:
    void managedNamesReturnsExpectedThree()
    {
        const QStringList names = maps::ResourceStore::managedNames();
        QCOMPARE(names.size(), 3);
        QVERIFY(names.contains(QStringLiteral("assets")));
        QVERIFY(names.contains(QStringLiteral("libraries")));
        QVERIFY(names.contains(QStringLiteral("java")));
    }

    void scanCandidatesIsSafeInHeadlessEnv()
    {
        const auto candidates = maps::ResourceStore::scanCandidates();
        for (const auto& c : candidates) {
            QVERIFY(!c.path.isEmpty());
            QVERIFY(c.any());
        }
    }
};

QTEST_GUILESS_MAIN(ResourceStoreTest)

#include "ResourceStore_test.moc"
