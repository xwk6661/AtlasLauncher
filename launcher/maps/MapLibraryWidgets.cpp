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
#include "MapLibraryWidgets.h"

#include <QDateTime>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonObject>
#include <QMimeData>
#include <QPainter>
#include <QPen>
#include <QPolygonF>

#include "HallCache.h"
#include "SeriesNames.h"

namespace maps::library_ui {

namespace {
constexpr qreal kMarkerStemX = 5.0;
constexpr qreal kMarkerArmEndX = 10.0;
constexpr qreal kMarkerMidY = kMarkerHeight / 2.0;
}  // namespace

QString seriesDisplayName(const QString& series)
{
    if (series.endsWith(QLatin1String("series"), Qt::CaseInsensitive))
        return series;
    return series + QStringLiteral(" Series");
}

QString seriesAbbrev(const QString& series, int number)
{
    return maps::series::abbrevFor(series, number);
}

const QHash<QString, SeriesInfo>& hallSeriesIndex()
{
    static QHash<QString, SeriesInfo> cached;
    static qint64 cachedStamp = -1;

    const QFileInfo file(HallCache::path());
    const qint64 stamp = file.exists() ? file.lastModified().toMSecsSinceEpoch() : 0;
    if (stamp == cachedStamp)
        return cached;

    cachedStamp = stamp;
    cached.clear();
    if (stamp == 0)
        return cached;

    const auto snapshot = HallCache::load();
    if (!snapshot.isValid())
        return cached;

    for (const auto& value : snapshot.listRows) {
        const auto row = value.toObject();
        const QString slug = row.value(QStringLiteral("slug")).toString();
        const QString series = row.value(QStringLiteral("series")).toString().trimmed();
        if (slug.isEmpty() || series.isEmpty())
            continue;
        SeriesInfo info;
        info.name = series;
        info.number = row.value(QStringLiteral("series_num")).toInt();
        cached.insert(slug, info);
    }
    return cached;
}

QString seriesNameFor(const QList<LibraryItem>& list, const QHash<QString, SeriesInfo>& index)
{
    for (const auto& item : list) {
        if (item.hallSlug.isEmpty())
            continue;
        const auto it = index.constFind(item.hallSlug);
        if (it != index.constEnd() && !it->name.isEmpty())
            return it->name;
    }
    return {};
}

bool groupHasChinese(const QList<LibraryItem>& list)
{
    for (const auto& item : list) {
        if (item.variant.language == variant::Language::SimplifiedChinese ||
            item.variant.language == variant::Language::TraditionalChinese)
            return true;
    }
    return false;
}

QPixmap elbowPixmap(const QColor& color)
{
    static QHash<QRgb, QPixmap> cache;
    const QRgb key = color.rgba();
    if (const auto it = cache.constFind(key); it != cache.constEnd())
        return it.value();

    QPixmap pixmap(kMarkerWidth, kMarkerHeight);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.2);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.drawLine(QPointF(kMarkerStemX, 0.5), QPointF(kMarkerStemX, kMarkerMidY));
    painter.drawLine(QPointF(kMarkerStemX, kMarkerMidY), QPointF(kMarkerArmEndX, kMarkerMidY));
    cache.insert(key, pixmap);
    return pixmap;
}

QIcon elbowIcon(const QColor& color)
{
    return QIcon(elbowPixmap(color));
}

QPixmap teePixmap(const QColor& color)
{
    static QHash<QRgb, QPixmap> cache;
    const QRgb key = color.rgba();
    if (const auto it = cache.constFind(key); it != cache.constEnd())
        return it.value();

    QPixmap pixmap(kMarkerWidth, kMarkerHeight);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.2);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.drawLine(QPointF(kMarkerStemX, 0.0), QPointF(kMarkerStemX, kMarkerHeight));
    painter.drawLine(QPointF(kMarkerStemX, kMarkerMidY), QPointF(kMarkerArmEndX, kMarkerMidY));
    cache.insert(key, pixmap);
    return pixmap;
}

QIcon teeIcon(const QColor& color)
{
    return QIcon(teePixmap(color));
}

QPixmap arrowPixmap(bool expanded, const QColor& color)
{
    static QHash<quint64, QPixmap> cache;
    const quint64 key = (static_cast<quint64>(color.rgba()) << 1) | (expanded ? 1ULL : 0ULL);
    if (const auto it = cache.constFind(key); it != cache.constEnd())
        return it.value();

    QPixmap pixmap(kMarkerWidth, kMarkerHeight);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);

    const qreal top = kMarkerMidY - 5.0;
    QPolygonF triangle;
    if (expanded) {
        triangle << QPointF(2.5, top + 2.0) << QPointF(9.5, top + 2.0) << QPointF(6.0, top + 7.0);
    } else {
        triangle << QPointF(4.0, top + 1.0) << QPointF(9.0, top + 4.5) << QPointF(4.0, top + 8.0);
    }
    painter.drawPolygon(triangle);
    cache.insert(key, pixmap);
    return pixmap;
}

QIcon arrowIcon(bool expanded, const QColor& color)
{
    return QIcon(arrowPixmap(expanded, color));
}

QPixmap blankPixmap()
{
    static const QPixmap pixmap = [] {
        QPixmap backing(kMarkerWidth, kMarkerHeight);
        backing.fill(Qt::transparent);
        return backing;
    }();
    return pixmap;
}

QIcon blankIcon()
{
    static const QIcon icon(blankPixmap());
    return icon;
}

QString humanBytes(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 0);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MB").arg(bytes / 1024.0 / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(bytes / 1024.0 / 1024.0 / 1024.0, 0, 'f', 2);
}

int displayCells(const QString& text)
{
    int cells = 0;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        const bool wide = (u >= 0x1100 && u <= 0x115F) || (u >= 0x2E80 && u <= 0xA4CF) || (u >= 0xAC00 && u <= 0xD7A3) ||
                          (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFE30 && u <= 0xFE4F) || (u >= 0xFF00 && u <= 0xFF60) ||
                          (u >= 0xFFE0 && u <= 0xFFE6);
        cells += wide ? 2 : 1;
    }
    return cells;
}

QString padToCells(QString text, int cells)
{
    const int need = cells - displayCells(text);
    if (need > 0)
        text += QString(need, QLatin1Char(' '));
    return text;
}

QFont categoryFont(const QFont& base)
{
    static const QStringList preferred{
        QStringLiteral("Cascadia Mono"),  QStringLiteral("Consolas"),        QStringLiteral("JetBrains Mono"),
        QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Liberation Mono"),
    };

    QFont font = base;
    const auto families = QFontDatabase::families();
    bool found = false;
    for (const auto& name : preferred) {
        if (families.contains(name, Qt::CaseInsensitive)) {
            font.setFamily(name);
            found = true;
            break;
        }
    }
    if (!found)
        font = QFontDatabase::systemFont(QFontDatabase::FixedFont);

    font.setPointSize(qMax(8, int(qRound(base.pointSizeF()))));
    font.setHintingPreference(QFont::PreferFullHinting);
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

void LibraryTable::startDrag(Qt::DropActions)
{
    auto* item = currentItem();
    if (item == nullptr)
        return;
    const QString file = item->data(Qt::UserRole).toString();
    if (file.isEmpty())
        return;

    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(kMimeType), file.toUtf8());
    mime->setText(file);

    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->exec(Qt::MoveAction);
}

void CategoryList::dragEnterEvent(QDragEnterEvent* event)
{
    if (accepts(event->mimeData()))
        event->acceptProposedAction();
    else
        event->ignore();
}

void CategoryList::dragMoveEvent(QDragMoveEvent* event)
{
    if (accepts(event->mimeData()) && itemAt(event->position().toPoint()) != nullptr)
        event->acceptProposedAction();
    else
        event->ignore();
}

void CategoryList::dropEvent(QDropEvent* event)
{
    const QString file = QString::fromUtf8(event->mimeData()->data(QString::fromLatin1(kMimeType)));
    auto* target = itemAt(event->position().toPoint());
    if (file.isEmpty() || target == nullptr || !onDropFile) {
        event->ignore();
        return;
    }
    const QString catId = target->data(Qt::UserRole).toString();
    if (catId.isEmpty()) {
        event->ignore();
        return;
    }
    onDropFile(file, catId);
    event->acceptProposedAction();
}

bool CategoryList::accepts(const QMimeData* mime)
{
    return mime != nullptr && mime->hasFormat(QString::fromLatin1(kMimeType));
}

}  // namespace maps::library_ui
