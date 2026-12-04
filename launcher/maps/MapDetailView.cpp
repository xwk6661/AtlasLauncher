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
#include "MapDetailView.h"

#include <QGridLayout>
#include <QLabel>

#include "MapInfoCard.h"
#include "MapTextUtils.h"

namespace maps {

QList<MapDetailField> MapDetailView::fromHallItem(const HallItem& item, bool includeAuthor, bool includeExtra)
{
    QList<MapDetailField> fields;
    const auto add = [&fields](const QString& label, const QString& value) {
        if (!value.isEmpty())
            fields.append({ label, value });
    };

    add(QObject::tr("系列"), item.series);
    if (includeAuthor)
        add(QObject::tr("作者"), item.author);
    add(QObject::tr("版本"), item.version);
    add(QObject::tr("难度"), item.difficulty);
    add(QObject::tr("长度"), item.length);
    add(QObject::tr("类型"), item.edition);
    if (includeExtra) {
        if (item.objectives >= 0)
            add(QObject::tr("目标"), QString::number(item.objectives));
        if (item.bonuses >= 0)
            add(QObject::tr("奖励目标"), QString::number(item.bonuses));
    }
    if (item.rating >= 0)
        add(QObject::tr("评分"), QString::number(item.rating, 'f', 1));
    if (item.minutes > 0)
        add(QObject::tr("平均时长"), text::formatPlaytime(static_cast<int>(item.minutes)));
    if (item.plays > 0)
        add(QObject::tr("游玩人数"), QString::number(item.plays));
    add(QObject::tr("发布"), item.releaseDate);
    if (includeExtra && item.lostMedia)
        add(QObject::tr("提醒"), QObject::tr("原下载已失效"));

    return fields;
}

void MapDetailView::populateFacts(QGridLayout* grid, QWidget* parent, const QList<MapDetailField>& fields)
{
    if (grid == nullptr)
        return;

    int row = 0;
    for (const auto& field : fields) {
        grid->addWidget(ui::makeKeyLabel(field.label, parent), row, 0, Qt::AlignTop);
        auto* value = new QLabel(field.value, parent);
        value->setWordWrap(true);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        grid->addWidget(value, row, 1);
        ++row;
    }
}

}  // namespace maps
