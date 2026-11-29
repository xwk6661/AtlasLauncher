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
#include <QImage>
#include <QPainter>
#include <QStandardItemModel>
#include <QTest>

#include "maps/HallItemDelegate.h"
#include "maps/MapTheme.h"

/**
 * 大厅列表行（delegate）的冒烟：不验观感，只验"画得出来、尺寸对、越界不炸"。
 *
 * 为什么值得一测：行从 item-widget 改成 delegate 之后，**空列表与越界**是新的失败面 ——
 * 以前每行有自己的控件对象，行数不匹配最多是"少一行"；现在 delegate 直接按行号取
 * `m_items`，取错就是崩溃。观感（间距、chip、省略号）只能由人看，这里管不着。
 */
class HallItemDelegateUiTest : public QObject {
    Q_OBJECT

   private:
    static QList<maps::HallItem> sampleItems()
    {
        QList<maps::HallItem> items;
        maps::HallItem first;
        first.slug = QStringLiteral("final_paradox");
        first.title = QStringLiteral("Final Paradox");
        first.subtitle = QStringLiteral("adventure");
        first.rating = 4.6;
        first.minutes = 1234;
        first.plays = 321;
        first.difficulty = QStringLiteral("hard");
        first.length = QStringLiteral("very long");
        first.version = QStringLiteral("1.16.5");
        first.series = QStringLiteral("Final Paradox Series");
        items.append(first);

        maps::HallItem bare;
        bare.slug = QStringLiteral("bare");
        bare.title = QStringLiteral("Bare map");
        items.append(bare);
        return items;
    }

    static QImage paint(bool selected, int row)
    {
        const auto items = sampleItems();
        const QSet<QString> local{ QStringLiteral("final_paradox") };
        const QHash<QString, QPixmap> covers;
        maps::HallItemDelegate delegate(&items, &local, &covers);

        QImage image(640, maps::HallItemDelegate::rowHeight(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        QStyleOptionViewItem option;
        option.rect = QRect(0, 0, 640, maps::HallItemDelegate::rowHeight());
        option.font = QFont();
        option.palette = QPalette();
        option.state = QStyle::State_Enabled | (selected ? QStyle::State_Selected : QStyle::State_None);
        QStandardItemModel model(3, 1);
        delegate.paint(&painter, option, model.index(row, 0));
        painter.end();
        return image;
    }

   private slots:
    void rowHeightMatchesCoverAndMargins()
    {
        // 封面 74 + 上下各 10：改任何一个常量都要让列表的 sizeHint 跟着变
        QCOMPARE(maps::HallItemDelegate::rowHeight(), 94);
    }

    void sizeHintIsRowHeight()
    {
        const auto items = sampleItems();
        const QSet<QString> local;
        const QHash<QString, QPixmap> covers;
        maps::HallItemDelegate delegate(&items, &local, &covers);
        QStyleOptionViewItem option;
        QStandardItemModel model(2, 1);
        QCOMPARE(delegate.sizeHint(option, model.index(0, 0)).height(), maps::HallItemDelegate::rowHeight());
    }

    void paintsSomething()
    {
        const QImage image = paint(false, 0);
        // 至少画出了封面块：左上 12,10 附近不该是透通的
        QVERIFY(qAlpha(image.pixel(20, 20)) > 0);
    }

    void selectedRowIsFilled()
    {
        const QImage plain = paint(false, 1);
        const QImage selected = paint(true, 1);
        // 选中行整行铺底色，右上角（文字列右侧的空白处）必须有像素
        QVERIFY(qAlpha(plain.pixel(620, 5)) == 0);
        QVERIFY(qAlpha(selected.pixel(620, 5)) > 0);
    }

    void inLibraryChipAvoidsAccentColor()
    {
        // 强调色是蓝（Fusion 默认）：绿 chip 与底色不同色相，直接用成功绿
        QPalette blue;
        blue.setColor(QPalette::Highlight, QColor(0x2a, 0x82, 0xda));
        blue.setColor(QPalette::HighlightedText, Qt::white);
        const QColor onBlue = maps::ui::inLibraryChipColor(blue, true);
        QCOMPARE(onBlue.name(), maps::ui::successColor().name());
        QVERIFY(onBlue != blue.color(QPalette::Highlight));
    }

    void inLibraryChipFallsBackOnGreenAccent()
    {
        // dark 主题的 Highlight 本身就是绿：绿 chip 落在绿底上等于没有，必须退到 HighlightedText。
        // 这里直接拿 chip 自己那支绿当底色，不依赖跑测试时用的是深色还是浅色主题。
        const QColor green = maps::ui::successColor();
        QPalette sameGreen;
        sameGreen.setColor(QPalette::Highlight, green);
        sameGreen.setColor(QPalette::HighlightedText, Qt::black);
        QCOMPARE(maps::ui::inLibraryChipColor(sameGreen, true).name(), QStringLiteral("#000000"));
        // 未选中的行没有底色冲突，仍是绿的
        QCOMPARE(maps::ui::inLibraryChipColor(sameGreen, false).name(), green.name());
    }

    void outOfRangeRowDoesNotCrash()
    {
        // 行号越界（列表刚 clear、delegate 还拿到旧索引）必须安静返回，不能解引用
        const auto items = sampleItems();
        const QSet<QString> local;
        const QHash<QString, QPixmap> covers;
        maps::HallItemDelegate delegate(&items, &local, &covers);
        QImage image(640, 94, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        QStyleOptionViewItem option;
        option.rect = QRect(0, 0, 640, 94);
        QStandardItemModel model(5, 1);
        delegate.paint(&painter, option, model.index(4, 0));
        painter.end();
        QVERIFY(true);  // 走到这里就是没崩
    }
};

QTEST_MAIN(HallItemDelegateUiTest)

#include "HallItemDelegateUi_test.moc"
