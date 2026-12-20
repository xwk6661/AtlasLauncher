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
#include <QEventLoop>
#include <QTest>
#include <QTimer>

#include "maps/HallProxy.h"

class HallProxyTest : public QObject {
    Q_OBJECT

   private slots:
    void shouldBypassLocalAndPrivateHosts()
    {
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("localhost")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("127.0.0.1")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("::1")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("10.0.0.5")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("192.168.1.10")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("172.16.0.1")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("172.31.255.254")));

        QVERIFY(!maps::shouldBypassProxy(QStringLiteral("172.32.0.1")));
        QVERIFY(!maps::shouldBypassProxy(QStringLiteral("example.com")));
        QVERIFY(!maps::shouldBypassProxy(QString()));
    }

    void shouldBypassRespectsNoProxyEnv()
    {
        const QByteArray prev = qgetenv("NO_PROXY");
        qputenv("NO_PROXY", ".internal.local,direct.example.org");

        QVERIFY(maps::shouldBypassProxy(QStringLiteral("api.internal.local")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("internal.local")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("direct.example.org")));
        QVERIFY(!maps::shouldBypassProxy(QStringLiteral("other.example.org")));

        if (prev.isNull())
            qunsetenv("NO_PROXY");
        else
            qputenv("NO_PROXY", prev);
    }

    void resolveDirectForBypassedHostAndAsyncCallback()
    {
        maps::invalidateHallProxyCache();
        const auto syncInfo = maps::resolveHallProxy(QStringLiteral("127.0.0.1"));
        QCOMPARE(syncInfo.proxy.type(), QNetworkProxy::NoProxy);
        QVERIFY(syncInfo.url.isEmpty());

        bool called = false;
        maps::HallProxyInfo asyncInfo;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(5000);

        maps::resolveHallProxyAsync(QStringLiteral("127.0.0.1"), this, [&](const maps::HallProxyInfo& info) {
            called = true;
            asyncInfo = info;
            loop.quit();
        });
        loop.exec();

        QVERIFY(called);
        QCOMPARE(asyncInfo.proxy.type(), QNetworkProxy::NoProxy);
        QVERIFY(asyncInfo.url.isEmpty());
    }

    void shouldBypassProxyHandlesWildcards()
    {
        const QByteArray oldNoProxy = qgetenv("NO_PROXY");
        qputenv("NO_PROXY", "*.example.com, internal.local");
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("api.example.com")));
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("example.com")));
        QVERIFY(!maps::shouldBypassProxy(QStringLiteral("other.org")));

        qputenv("NO_PROXY", "*");
        QVERIFY(maps::shouldBypassProxy(QStringLiteral("anything.example.org")));

        if (oldNoProxy.isNull())
            qunsetenv("NO_PROXY");
        else
            qputenv("NO_PROXY", oldNoProxy);
    }

    void asyncCallbackSkipsDestroyedReceiverSafely()
    {
        auto* ephemeral = new QObject();
        bool called = false;
        maps::resolveHallProxyAsync(QStringLiteral("127.0.0.1"), ephemeral, [&](const maps::HallProxyInfo&) {
            called = true;
        });
        delete ephemeral;

        QEventLoop loop;
        QTimer::singleShot(150, &loop, &QEventLoop::quit);
        loop.exec();
        QVERIFY(!called);
    }
};

QTEST_GUILESS_MAIN(HallProxyTest)

#include "HallProxy_test.moc"
