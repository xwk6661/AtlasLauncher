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

#include "maps/MapQuitWatcher.h"

class MapQuitWatcherTest : public QObject {
    Q_OBJECT

   private slots:
    void agentExitSafeRequiresExactPrefix()
    {
        QVERIFY(maps::MapQuitWatcher::isAgentExitSafeLine(QStringLiteral("[mcml-agent] +1234ms EXIT_SAFE")));
        QVERIFY(maps::MapQuitWatcher::isAgentExitSafeLine(
            QStringLiteral("[12:34:56] [Client thread/INFO] [STDOUT]: [mcml-agent] +987ms EXIT_SAFE done")));
        QVERIFY(maps::MapQuitWatcher::isAgentExitSafeLine(
            QStringLiteral("[19:09:38] [Server thread/INFO] [STDOUT]: [mcml.agent.Log:info:74]: [mcml-agent] +938404ms EXIT_SAFE")));

        // 游戏内聊天、命令方块或无关模组日志绝不能误触发关闭游戏
        QVERIFY(!maps::MapQuitWatcher::isAgentExitSafeLine(QStringLiteral("<Steve> EXIT_SAFE")));
        QVERIFY(!maps::MapQuitWatcher::isAgentExitSafeLine(
            QStringLiteral("[12:34:56] [Render thread/INFO]: [CHAT] [mcml-agent] +1ms EXIT_SAFE")));
        QVERIFY(!maps::MapQuitWatcher::isAgentExitSafeLine(QStringLiteral("[SomeMod/INFO]: EXIT_SAFE")));
        QVERIFY(!maps::MapQuitWatcher::isAgentExitSafeLine(QStringLiteral("EXIT_SAFE")));
    }

    void leaveAndSavedMarkersRejectChatSpoof()
    {
        QVERIFY(maps::MapQuitWatcher::isLeaveWorldLine(
            QStringLiteral("[12:34:56] [Server thread/INFO]: Stopping singleplayer server as player logged out")));
        QVERIFY(!maps::MapQuitWatcher::isLeaveWorldLine(
            QStringLiteral("[12:34:56] [Render thread/INFO]: [CHAT] Stopping singleplayer server as player logged out")));

        QVERIFY(maps::MapQuitWatcher::isSavedLine(
            QStringLiteral("[12:34:57] [Server thread/INFO]: ThreadedAnvilChunkStorage: All dimensions are saved")));
        QVERIFY(!maps::MapQuitWatcher::isSavedLine(
            QStringLiteral("[12:34:57] [Render thread/INFO]: [CHAT] All dimensions are saved")));
        QVERIFY(maps::MapQuitWatcher::isSavedLine(
            QStringLiteral("[19:09:38] [Server thread/INFO] [STDOUT]: [mcml.agent.Log:info:74]: [mcml-agent] +938404ms SERVER_STOPPED")));
        QVERIFY(!maps::MapQuitWatcher::isSavedLine(
            QStringLiteral("[19:09:38] [Render thread/INFO]: [CHAT] [mcml-agent] +938404ms SERVER_STOPPED")));
    }

    void saveActivityLineDetectsChunkSaving()
    {
        QVERIFY(maps::MapQuitWatcher::isSaveActivityLine(QStringLiteral("[Server thread/INFO]: Saving chunks for level 'ServerLevel[MapWorld]'")));
        QVERIFY(maps::MapQuitWatcher::isSaveActivityLine(QStringLiteral("[Server thread/INFO]: Saving worlds")));
        QVERIFY(maps::MapQuitWatcher::isSaveActivityLine(QStringLiteral("[Server thread/INFO]: Saving players")));
        QVERIFY(!maps::MapQuitWatcher::isSaveActivityLine(QStringLiteral("[Render thread/INFO]: [CHAT] Saving chunks")));
        QVERIFY(!maps::MapQuitWatcher::isSaveActivityLine(QStringLiteral("[Render thread/INFO]: Sound engine started")));
    }
};

QTEST_GUILESS_MAIN(MapQuitWatcherTest)

#include "MapQuitWatcher_test.moc"
