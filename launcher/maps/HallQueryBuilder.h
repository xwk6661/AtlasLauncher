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

#include <QString>
#include <QStringList>
#include <QUrl>

#include "HallTypes.h"

namespace maps {

/**
 * 大厅 PostgREST 查询的 URL 组装（纯函数，可单测）。
 *
 * 这些 URL 的形状是站方的约定：`select=*`、`order=…nullslast`、`limit` + `offset` 翻页，
 * 以及 `in.(…)` 的转义规则。以前散在 `HallAPI` 的各个请求函数里，改一处要翻半个文件；
 * 现在集中在这里，`HallAPI` 只负责发请求与状态机。
 */
struct HallQueryBuilder {
    /// 搜索：筛选 / 排序 / 分页，limit 夹在 1–60
    static QUrl search(const QString& endpoint, const HallQuery& query);

    /// 整库同步四步（列表 / 详情 / 用户 / 评论）
    static QUrl syncList(const QString& endpoint, int offset);
    static QUrl syncDetails(const QString& endpoint, int offset);
    static QUrl syncUsers(const QString& endpoint, int offset = 0);
    static QUrl syncReviews(const QString& endpoint, int offset = 0);

    /// 单张图：详情 / 评论分页 / 用户名补齐 / facets
    static QUrl detail(const QString& endpoint, const QString& slug);
    static QUrl reviews(const QString& endpoint, const QString& mapUuid, int limit, int offset);
    static QUrl userNames(const QString& endpoint, const QStringList& uuids);
    static QUrl facets(const QString& endpoint);

    /// 出网诊断：真查询而不是根路径，能同时证明"连得上"和"key 还能读"
    static QUrl probe(const QString& endpoint);

    /// `in.(a,b,c)`：括号与逗号会破坏 PostgREST 语法，先剔掉
    static QString inList(const QStringList& values);
};

}  // namespace maps
