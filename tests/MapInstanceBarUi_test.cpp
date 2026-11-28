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

#include <QApplication>
#include <QPushButton>
#include <QTest>

#include "maps/MapInstanceBar.h"

/**
 * 界面冒烟：只验「卡片没塌」，不验好不好看。
 *
 * 为什么单独一个 GUI 测试：其余套件都是 QTEST_GUILESS，共用 create_test_sourcelist
 * 的 driver；这里需要 QApplication 才能建控件，所以独立成 exe，用 offscreen 平台跑。
 *
 * 挡的是这类硬故障：控件被删/被藏、布局算出 0 高度、卡片宽度失控（2026-11-28 侧栏
 * 改版翻车后补的）。观感仍然只能由人看（00 §1.5）。
 */
class MapInstanceBarUiTest : public QObject {
    Q_OBJECT
   private slots:
    void cardHasSaneSize();
    void emptySelectionStillUsable();
    void emptyStateKeepsSkeleton();
};

void MapInstanceBarUiTest::cardHasSaneSize()
{
    maps::MapInstanceBar bar;
    bar.resize(280, 700);
    bar.show();
    QTest::qWait(20);

    const QSize hint = bar.sizeHint();
    QVERIFY2(hint.width() > 80, qPrintable(QStringLiteral("width=%1").arg(hint.width())));
    QVERIFY2(hint.width() <= 420, qPrintable(QStringLiteral("width=%1").arg(hint.width())));
    // 没选实例时「模组预设 / 编辑实例 / 提示条」都藏着，卡片比真实状态矮；
    // 这里只卡「没塌成 0」和「没炸成整屏」，真实高度由人选实例后看。
    QVERIFY2(hint.height() > 150, qPrintable(QStringLiteral("height=%1").arg(hint.height())));
    QVERIFY2(hint.height() < 1200, qPrintable(QStringLiteral("height=%1").arg(hint.height())));

    // 三个动作按钮（进入地图 / 模组预设 / 编辑实例）在构造时就存在
    const auto buttons = bar.findChildren<QPushButton*>();
    QVERIFY2(buttons.size() >= 3, qPrintable(QStringLiteral("buttons=%1").arg(buttons.size())));

    int visible = 0;
    for (auto* button : buttons) {
        if (!button->isVisible())
            continue;
        ++visible;
        QVERIFY2(button->height() >= 20,
                 qPrintable(QStringLiteral("%1 height=%2").arg(button->text()).arg(button->height())));
    }
    QVERIFY(visible >= 1);
}

void MapInstanceBarUiTest::emptySelectionStillUsable()
{
    maps::MapInstanceBar bar;
    // 没选中实例时不该接管任何操作（调用方据此隐藏原生「启动」）
    QVERIFY(!bar.updateInstance(nullptr));
    QVERIFY(!bar.isVisible());
    QVERIFY(bar.sizeHint().height() > 0);
}

void MapInstanceBarUiTest::emptyStateKeepsSkeleton()
{
    maps::MapInstanceBar bar;
    bar.showEmptyState();
    bar.resize(280, 700);
    bar.show();
    QTest::qWait(20);

    // 地图厅空态要保留卡片骨架：三个动作都在，但都点不动
    int visible = 0;
    int disabled = 0;
    for (auto* button : bar.findChildren<QPushButton*>()) {
        if (!button->isVisible())
            continue;
        ++visible;
        if (!button->isEnabled())
            ++disabled;
    }
    QVERIFY2(visible >= 3, qPrintable(QStringLiteral("visible=%1").arg(visible)));
    QVERIFY2(disabled >= 2, qPrintable(QStringLiteral("disabled=%1").arg(disabled)));
    QVERIFY(bar.sizeHint().height() > 140);
}

int main(int argc, char* argv[])
{
    // 无显示器也能跑：控件按真实字号布局，只是不画到屏幕上
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication app(argc, argv);
    MapInstanceBarUiTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "MapInstanceBarUi_test.moc"
