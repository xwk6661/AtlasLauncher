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
#include "HallQueryBuilder.h"

#include <QHash>
#include <QUrlQuery>

#include <algorithm>

namespace maps {
namespace {

QUrl restUrl(const QString& endpoint, const char* path, const QUrlQuery& params)
{
    QUrl url(QStringLiteral("%1/rest/v1/%2").arg(endpoint, QString::fromLatin1(path)));
    url.setQuery(params);
    return url;
}

}  // namespace

QString HallQueryBuilder::inList(const QStringList& values)
{
    QStringList cleaned;
    for (auto value : values) {
        value.remove(QLatin1Char('('));
        value.remove(QLatin1Char(')'));
        value.remove(QLatin1Char(','));
        cleaned.append(value);
    }
    return QStringLiteral("in.(%1)").arg(cleaned.join(QLatin1Char(',')));
}

QUrl HallQueryBuilder::syncList(const QString& endpoint, int offset)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"), QStringLiteral("*"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("1000"));
    params.addQueryItem(QStringLiteral("order"), QStringLiteral("sort_date.desc.nullslast"));
    // 单次上限 1000 行，必须按 offset 翻页；否则后一半地图静默消失
    if (offset > 0)
        params.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    return restUrl(endpoint, "maps_search_view", params);
}

QUrl HallQueryBuilder::syncDetails(const QString& endpoint, int offset)
{
    QUrlQuery params;
    // 只要详情页用得上的列：三列简介 + 下载链接，避免整表拉全字段
    params.addQueryItem(QStringLiteral("select"),
                        QStringLiteral("slug,description_1,description_2,description_3,download,"
                                       "download_links,trailer"));
    /**
     * 按 slug 排序 + offset 分页。踩过的坑：maps 表默认顺序和 maps_search_view
     * 的 sort_date 顺序**不一样**，两边各取前 1000 得到的 slug 集合差很多 ——
     * 结果就是「列表里有、详情没有」，点开一张图只能回落网络（又慢又常失败）。
     */
    params.addQueryItem(QStringLiteral("order"), QStringLiteral("slug.asc"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("1000"));
    if (offset > 0)
        params.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    return restUrl(endpoint, "maps", params);
}

QUrl HallQueryBuilder::syncUsers(const QString& endpoint, int offset)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"), QStringLiteral("user_uuid,username"));
    params.addQueryItem(QStringLiteral("order"), QStringLiteral("user_uuid.asc"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("1000"));
    if (offset > 0)
        params.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    return restUrl(endpoint, "users", params);
}

QUrl HallQueryBuilder::syncReviews(const QString& endpoint, int offset)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"),
                        QStringLiteral("ledger_uuid,map_uuid,user_uuid,rating,review,played_date,"
                                       "playtime_total_minutes"));
    params.addQueryItem(QStringLiteral("review"), QStringLiteral("not.is.null"));
    params.addQueryItem(QStringLiteral("order"), QStringLiteral("played_date.desc"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("1000"));
    if (offset > 0)
        params.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    return restUrl(endpoint, "user_maps", params);
}

QUrl HallQueryBuilder::search(const QString& endpoint, const HallQuery& query)
{
    const int limit = std::clamp(query.limit <= 0 ? 20 : query.limit, 1, 60);
    const int offset = std::max(0, query.offset);

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"), QStringLiteral("*"));
    params.addQueryItem(QStringLiteral("limit"), QString::number(limit));
    params.addQueryItem(QStringLiteral("offset"), QString::number(offset));

    const QString text = query.text.trimmed();
    if (!text.isEmpty()) {
        QString pattern = text;
        for (const auto* forbidden : { "%", ",", "(", ")", "*", "\\", "\"" })
            pattern.remove(QLatin1String(forbidden));
        pattern = pattern.trimmed();
        if (!pattern.isEmpty()) {
            const QString like = QStringLiteral("*%1*").arg(pattern);
            params.addQueryItem(QStringLiteral("or"),
                                QStringLiteral("(name.ilike.%1,series.ilike.%1,event.ilike.%1)").arg(like));
        }
    }
    if (!query.series.isEmpty())
        params.addQueryItem(QStringLiteral("series"), QStringLiteral("eq.%1").arg(query.series));
    if (!query.difficulties.isEmpty())
        params.addQueryItem(QStringLiteral("difficulty"), inList(query.difficulties));
    if (!query.lengths.isEmpty())
        params.addQueryItem(QStringLiteral("length"), inList(query.lengths));
    if (!query.edition.isEmpty())
        params.addQueryItem(QStringLiteral("edition"), QStringLiteral("eq.%1").arg(query.edition));
    if (query.year.size() == 4 && query.year.toInt() > 0) {
        // PostgREST 允许同一个键出现两次来表示区间
        params.addQueryItem(QStringLiteral("sort_date"), QStringLiteral("gte.%1-01-01").arg(query.year));
        params.addQueryItem(QStringLiteral("sort_date"), QStringLiteral("lte.%1-12-31").arg(query.year));
    }
    if (query.ratingMin > 0)
        params.addQueryItem(QStringLiteral("avg_rating"), QStringLiteral("gte.%1").arg(query.ratingMin));
    if (query.playtimeMax > 0)
        params.addQueryItem(QStringLiteral("average_playtime_minutes"), QStringLiteral("lte.%1").arg(query.playtimeMax));

    static const QHash<QString, QStringList> sortOrders{
        { QStringLiteral("release_desc"), { QStringLiteral("sort_date.desc.nullslast") } },
        { QStringLiteral("release_asc"), { QStringLiteral("sort_date.asc.nullslast") } },
        { QStringLiteral("rating_desc"), { QStringLiteral("avg_rating.desc.nullslast") } },
        { QStringLiteral("rating_asc"), { QStringLiteral("avg_rating.asc.nullslast") } },
        { QStringLiteral("popularity_desc"),
          { QStringLiteral("total_unique_plays.desc.nullslast"), QStringLiteral("avg_rating.desc.nullslast") } },
        { QStringLiteral("popularity_asc"), { QStringLiteral("total_unique_plays.asc.nullslast") } },
        { QStringLiteral("playtime_desc"), { QStringLiteral("average_playtime_minutes.desc.nullslast") } },
        { QStringLiteral("playtime_asc"), { QStringLiteral("average_playtime_minutes.asc.nullslast") } },
    };
    const auto order = sortOrders.value(query.sort, sortOrders.value(QStringLiteral("release_desc")));
    for (const auto& clause : order)
        params.addQueryItem(QStringLiteral("order"), clause);

    return restUrl(endpoint, "maps_search_view", params);
}

QUrl HallQueryBuilder::detail(const QString& endpoint, const QString& slug)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"), QStringLiteral("*"));
    params.addQueryItem(QStringLiteral("slug"), QStringLiteral("eq.%1").arg(slug));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("1"));
    return restUrl(endpoint, "maps", params);
}

QUrl HallQueryBuilder::reviews(const QString& endpoint, const QString& mapUuid, int limit, int offset)
{
    const int lim = std::clamp(limit, 1, 30);
    const int start = std::max(0, offset);

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"),
                        QStringLiteral("ledger_uuid,user_uuid,rating,review,played_date,playtime_total_minutes,"
                                       "deaths,bonus_objectives,hearts,speedrun"));
    params.addQueryItem(QStringLiteral("map_uuid"), QStringLiteral("eq.%1").arg(mapUuid));
    params.addQueryItem(QStringLiteral("review"), QStringLiteral("not.is.null"));
    params.addQueryItem(QStringLiteral("order"), QStringLiteral("played_date.desc"));
    params.addQueryItem(QStringLiteral("limit"), QString::number(lim));
    // offset=0 时不写：PostgREST 对两者等价，少一个参数少一处出错
    if (start > 0)
        params.addQueryItem(QStringLiteral("offset"), QString::number(start));
    return restUrl(endpoint, "user_maps", params);
}

QUrl HallQueryBuilder::userNames(const QString& endpoint, const QStringList& uuids)
{
    QStringList escaped;
    for (auto uuid : uuids) {
        for (const char ch : { '(', ')', ',', '"', '\\', '*', '%' })
            uuid.remove(QLatin1Char(ch));
        uuid = uuid.trimmed();
        if (!uuid.isEmpty())
            escaped.append(uuid);
    }

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"), QStringLiteral("*"));
    if (!escaped.isEmpty())
        params.addQueryItem(QStringLiteral("user_uuid"), QStringLiteral("in.(%1)").arg(escaped.join(QLatin1Char(','))));
    return restUrl(endpoint, "users", params);
}

QUrl HallQueryBuilder::facets(const QString& endpoint)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"),
                        QStringLiteral("series,difficulty,length,edition,sort_date"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("2000"));
    return restUrl(endpoint, "maps_search_view", params);
}

QUrl HallQueryBuilder::probe(const QString& endpoint)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("select"), QStringLiteral("name"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("1"));
    return restUrl(endpoint, "maps_search_view", params);
}

}  // namespace maps
