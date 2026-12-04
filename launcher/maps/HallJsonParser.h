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
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include "HallTypes.h"

namespace maps {

/**
 * 大厅接口返回的 JSON → 结构体（纯函数，可单测）。
 *
 * 接口一律 `select=*`，不写死列名；站方改字段时只需要改这一处，缓存里存的
 * 原始行不用迁移（见 HallCache.h）。字段缺失按占位符处理，**整页都缺**才判
 * `SchemaChanged`，避免个别脏行把整个大厅顶掉。
 */
struct HallJsonParser {
    static HallItem itemFromRow(const QJsonObject& row);
    /// 名字在解析时补：users 表里没有的外键，界面显示「匿名玩家」
    static HallReview reviewFromRow(const QJsonObject& row, const QHash<QString, QString>& nameByUuid);

    /// 详情表的一行：三列简介 / trailer / download / download_links
    static void applyDetailFields(HallDetail& detail, const QJsonObject& row);

    static HallFacets facetsFromRows(const QJsonArray& rows);
    static QHash<QString, QString> userNamesFromRows(const QJsonArray& rows);

    /// 评论总数：`content-range: 0-7/123` → 123；`0-7/*` 或没有头 → -1
    static int totalFromContentRange(const QByteArray& header);

    /// 合法 JSON 但整页都没有 slug / name：站方改版，调用方应停下、别写缓存
    static bool looksLikeSchemaChange(const QJsonArray& rows);
};

}  // namespace maps
