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

#include <QList>
#include <QString>

#include "HallTypes.h"

class QGridLayout;
class QWidget;

namespace maps {

/// 详情面板的一行：字段名 + 值（值已格式化，空值在生成时就被过滤掉）
struct MapDetailField {
    QString label;
    QString value;
};

/**
 * 大厅详情与实例「简介」共用的字段表（整改 T11 第二批）。
 *
 * 只统一「显示哪些字段、标签怎么写、数字怎么格式化、两列怎么排」；
 * 「基本信息 / 简介」卡片的容器与页签仍由各页面自己搭 —— 在没有 UI 自动化、
 * 且三处布局本来就不一样的前提下，把整块面板合成一个控件只会引入观感回归。
 *
 * 字段口径：
 *   · `includeAuthor`：实例页要作者；大厅页把作者放在标题副行，不重复；
 *   · `includeExtra`：目标 / 奖励目标 / 失传提醒只在大厅详情里显示。
 */
struct MapDetailView {
    static QList<MapDetailField> fromHallItem(const HallItem& item, bool includeAuthor, bool includeExtra);

    /// 往已清空的 QGridLayout 里填两列（字段名 / 值）
    static void populateFacts(QGridLayout* grid, QWidget* parent, const QList<MapDetailField>& fields);
};

}  // namespace maps
