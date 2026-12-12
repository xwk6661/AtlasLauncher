// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - Minecraft Launcher fork with a map-first workflow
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
#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QIcon>
#include <QList>
#include <QListWidget>
#include <QPixmap>
#include <QString>
#include <QTableWidget>
#include <functional>

#include "MapLibrary.h"

namespace maps::library_ui {

constexpr const char* kMimeType = "application/x-atlas-map-library-item";

/// 组标题行在 `Qt::UserRole + 1` 里存分组键（`Qt::UserRole` 留给真实条目的文件名）
constexpr int kGroupKeyRole = Qt::UserRole + 1;
/// 系列行：`Qt::UserRole + 3` 存系列名
constexpr int kSeriesRole = Qt::UserRole + 3;

constexpr int kMarkerWidth = 12;
constexpr int kMarkerHeight = 30;
constexpr int kChildRowHeight = 16;
constexpr int kDefaultRowHeight = kMarkerHeight;
constexpr int kCategoryBarWidth = 92;

struct SeriesInfo {
    QString name;
    int number = 0;
};

QString seriesDisplayName(const QString& series);
QString seriesAbbrev(const QString& series, int number);
const QHash<QString, SeriesInfo>& hallSeriesIndex();
QString seriesNameFor(const QList<LibraryItem>& list, const QHash<QString, SeriesInfo>& index);
bool groupHasChinese(const QList<LibraryItem>& list);

/// 带缓存的树形行首图标（按颜色/展开态缓存，避免 rebuildTable 逐行 QPainter 重绘）
QPixmap elbowPixmap(const QColor& color);
QIcon elbowIcon(const QColor& color);
QPixmap teePixmap(const QColor& color);
QIcon teeIcon(const QColor& color);
QPixmap arrowPixmap(bool expanded, const QColor& color);
QIcon arrowIcon(bool expanded, const QColor& color);
QPixmap blankPixmap();
QIcon blankIcon();

QString humanBytes(qint64 bytes);
int displayCells(const QString& text);
QString padToCells(QString text, int cells);
QFont categoryFont(const QFont& base);

/// 只读表格：拖出去时带的是文件名，不是显示文本
class LibraryTable : public QTableWidget {
   public:
    using QTableWidget::QTableWidget;

   protected:
    void startDrag(Qt::DropActions) override;
};

/// 分类列表：接住从右边拖过来的行，回调交给面板
class CategoryList : public QListWidget {
   public:
    using QListWidget::QListWidget;

    std::function<void(const QString&, const QString&)> onDropFile;

   protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

   private:
    static bool accepts(const QMimeData* mime);
};

}  // namespace maps::library_ui
