// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - Minecraft launcher fork with a map-first workflow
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
#include "HallJsonParser.h"

#include <QCoreApplication>
#include <QJsonValue>

#include <algorithm>
#include <cmath>

namespace maps {
namespace {

QStringList csv(const QJsonValue& value)
{
    QStringList out;
    if (value.isArray()) {
        for (const auto& item : value.toArray()) {
            const QString text = item.toVariant().toString().trimmed();
            if (!text.isEmpty())
                out.append(text);
        }
        return out;
    }
    if (value.isString()) {
        for (const auto& part : value.toString().split(QLatin1Char(','))) {
            const QString text = part.trimmed();
            if (!text.isEmpty())
                out.append(text);
        }
    }
    return out;
}

double numberOr(const QJsonValue& value, double fallback)
{
    if (value.isDouble())
        return value.toDouble();
    if (value.isString()) {
        bool ok = false;
        const double parsed = value.toString().toDouble(&ok);
        if (ok)
            return parsed;
    }
    return fallback;
}

QString textOr(const QJsonValue& value, const QString& fallback = {})
{
    if (value.isString())
        return value.toString().trimmed();
    if (value.isDouble())
        return QString::number(value.toDouble());
    return fallback;
}

/// 一页/一组行里是否至少有一行带这个关键字段。全都缺 = 站方改版（SchemaChanged），
/// 个别行缺 = 数据本来就不全，照常按占位符显示。
bool hasAnyField(const QJsonArray& rows, const char* key)
{
    const QString name = QString::fromLatin1(key);
    for (const auto& value : rows) {
        if (value.isObject() && !textOr(value.toObject().value(name)).isEmpty())
            return true;
    }
    return false;
}

}  // namespace

HallItem HallJsonParser::itemFromRow(const QJsonObject& row)
{
    HallItem item;
    item.mapUuid = textOr(row.value(QStringLiteral("map_uuid")));
    item.slug = textOr(row.value(QStringLiteral("slug")), item.mapUuid);
    item.id = item.slug;
    item.title = textOr(row.value(QStringLiteral("name")));
    if (item.title.isEmpty())
        item.title = QCoreApplication::translate("maps", "(未命名)");

    item.creators = csv(row.value(QStringLiteral("creators_array")));
    if (item.creators.isEmpty()) {
        const QString single = textOr(row.value(QStringLiteral("creator")));
        if (!single.isEmpty())
            item.creators.append(single);
    }
    item.author = item.creators.join(QStringLiteral(", "));
    item.series = textOr(row.value(QStringLiteral("series")));
    QStringList subtitleParts;
    if (!item.series.isEmpty())
        subtitleParts.append(item.series);
    if (!item.author.isEmpty())
        subtitleParts.append(item.author);
    item.subtitle = subtitleParts.join(QStringLiteral(" · "));

    item.edition = textOr(row.value(QStringLiteral("edition")));
    item.version = textOr(row.value(QStringLiteral("version")));
    item.difficulty = textOr(row.value(QStringLiteral("difficulty")));
    item.length = textOr(row.value(QStringLiteral("length")));
    for (const auto& tag : { item.difficulty, item.length, item.edition }) {
        if (!tag.isEmpty())
            item.tags.append(tag);
    }

    item.coverUrl = textOr(row.value(QStringLiteral("image_main")));
    item.pageUrl = QStringLiteral("https://www.ctmmaps.com/map/%1").arg(item.slug);
    item.downloadUrl = textOr(row.value(QStringLiteral("download")));

    item.seriesNum = static_cast<int>(numberOr(row.value(QStringLiteral("series_num")), -1));
    item.objectives = static_cast<int>(numberOr(row.value(QStringLiteral("objectives")), -1));
    item.bonuses = static_cast<int>(numberOr(row.value(QStringLiteral("bonus_objectives")), -1));
    item.minutes = numberOr(row.value(QStringLiteral("average_playtime_minutes")), -1);
    item.plays = static_cast<int>(numberOr(row.value(QStringLiteral("total_unique_plays")), -1));

    const double rating = numberOr(row.value(QStringLiteral("avg_rating")), -1);
    // 站方给的是 1.75000000000000000000 这种高精度值，界面只要一位小数
    item.rating = rating < 0 ? -1 : std::round(rating * 10) / 10;

    const QString date = textOr(row.value(QStringLiteral("release_date")), textOr(row.value(QStringLiteral("sort_date"))));
    item.releaseDate = date.left(10);
    item.lostMedia = row.value(QStringLiteral("lost_media")).toBool(false);

    return item;
}

HallReview HallJsonParser::reviewFromRow(const QJsonObject& row, const QHash<QString, QString>& nameByUuid)
{
    HallReview review;
    review.id = textOr(row.value(QStringLiteral("ledger_uuid")));
    review.mapUuid = textOr(row.value(QStringLiteral("map_uuid")));
    review.userUuid = textOr(row.value(QStringLiteral("user_uuid")));
    review.rating = static_cast<int>(numberOr(row.value(QStringLiteral("rating")), -1));
    review.text = textOr(row.value(QStringLiteral("review")));
    review.playedDate = textOr(row.value(QStringLiteral("played_date"))).left(10);
    review.playtimeMinutes = static_cast<int>(numberOr(row.value(QStringLiteral("playtime_total_minutes")), -1));
    review.deaths = static_cast<int>(numberOr(row.value(QStringLiteral("deaths")), -1));
    review.bonusObjectives = static_cast<int>(numberOr(row.value(QStringLiteral("bonus_objectives")), -1));
    review.hearts = static_cast<int>(numberOr(row.value(QStringLiteral("hearts")), -1));
    review.speedrun = row.value(QStringLiteral("speedrun")).toBool(false);
    /**
     * 名字在解析时就地补：users 表 220/239 有 username（其余是真没填），
     * 不补的话每个界面都得自己再查一遍 —— 之前「地图」页就是这样写死了「匿名玩家」。
     */
    if (!review.userUuid.isEmpty())
        review.userName = nameByUuid.value(review.userUuid);
    return review;
}

void HallJsonParser::applyDetailFields(HallDetail& detail, const QJsonObject& row)
{
    QStringList description;
    for (const auto* key : { "description_1", "description_2", "description_3" }) {
        const QString part = textOr(row.value(QLatin1String(key)));
        if (!part.isEmpty())
            description.append(part);
    }
    detail.description = description.join(QStringLiteral("\n\n"));
    detail.trailerUrl = textOr(row.value(QStringLiteral("trailer")));

    const QString direct = textOr(row.value(QStringLiteral("download")));
    if (!direct.isEmpty())
        detail.downloadLinks.append(direct);
    const auto links = row.value(QStringLiteral("download_links")).toObject();
    for (auto it = links.constBegin(); it != links.constEnd(); ++it) {
        const QString url = it.value().toString();
        if (!url.isEmpty())
            detail.downloadLinks.append(url);
    }
    if (!detail.downloadLinks.isEmpty())
        detail.item.downloadUrl = detail.downloadLinks.first();
}

HallFacets HallJsonParser::facetsFromRows(const QJsonArray& rows)
{
    HallFacets facets;
    const auto add = [](QStringList& list, const QString& item) {
        if (!item.isEmpty() && !list.contains(item))
            list.append(item);
    };
    for (const auto& value : rows) {
        const auto row = value.toObject();
        add(facets.series, textOr(row.value(QStringLiteral("series"))));
        add(facets.difficulties, textOr(row.value(QStringLiteral("difficulty"))));
        add(facets.lengths, textOr(row.value(QStringLiteral("length"))));
        add(facets.editions, textOr(row.value(QStringLiteral("edition"))));
        const QString date = textOr(row.value(QStringLiteral("sort_date")));
        if (date.size() >= 4)
            add(facets.years, date.left(4));
    }
    return facets;
}

QHash<QString, QString> HallJsonParser::userNamesFromRows(const QJsonArray& rows)
{
    QHash<QString, QString> names;
    for (const auto& value : rows) {
        const auto row = value.toObject();
        const QString uuid = textOr(row.value(QStringLiteral("user_uuid")));
        const QString name = textOr(row.value(QStringLiteral("username")),
                                    textOr(row.value(QStringLiteral("name")),
                                           textOr(row.value(QStringLiteral("display_name")))));
        if (!uuid.isEmpty() && !name.isEmpty())
            names.insert(uuid, name);
    }
    return names;
}

int HallJsonParser::totalFromContentRange(const QByteArray& header)
{
    // `0-7/123` -> 123；`0-7/*` 或没有这个头 -> -1（不知道，别编 0）
    const int slash = header.lastIndexOf('/');
    if (slash < 0)
        return -1;
    bool ok = false;
    const int total = header.mid(slash + 1).trimmed().toInt(&ok);
    return ok ? total : -1;
}

bool HallJsonParser::looksLikeSchemaChange(const QJsonArray& rows)
{
    if (rows.isEmpty())
        return false;
    // 列表/详情都至少要有 slug 与 name；两个都全缺才判定为改版，避免误伤个别脏行
    return !hasAnyField(rows, "slug") && !hasAnyField(rows, "name");
}

}  // namespace maps
