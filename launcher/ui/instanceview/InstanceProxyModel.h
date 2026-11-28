/* Copyright 2013-2021 MultiMC Contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <QCollator>
#include <QSortFilterProxyModel>

#include "maps/MapHall.h"

/**
 * 实例列表的排序 + 分厅过滤。
 *
 * 分厅只做一件事：按「实例根目录有没有 map.json」把同一条源模型切成两半
 * （判据在 `maps/MapHall.h`，与 MapRepository 一致）。两个实例各持一个本类对象，
 * 共享同一个 `InstanceList` 源模型 —— 不为分厅复制数据源。
 *
 * 注意：`QSortFilterProxyModel` 的自动重过滤只在模型数据变化时发生，而这里谓词
 * 读的是**磁盘**（map.json）。导入 / 删除实例之后要显式 `invalidateFilter()`，
 * 见 `MainWindow::refreshHallFilters()`。
 */
class InstanceProxyModel : public QSortFilterProxyModel {
    Q_OBJECT

   public:
    InstanceProxyModel(QObject* parent = 0);

    void setHall(maps::Hall hall);
    maps::Hall hall() const { return m_hall; }

    /// 关掉分厅（设置里的回退开关）：两个厅都接受全部实例
    void setAcceptAll(bool acceptAll);

    /// 谓词读磁盘（map.json），模型信号不会自动重过滤 —— 导入/删除实例后由外面调这个
    void refreshFilter() { invalidateFilter(); }

   protected:
    QVariant data(const QModelIndex& index, int role) const override;
    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;
    bool subSortLessThan(const QModelIndex& left, const QModelIndex& right) const;
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

   private:
    QCollator m_naturalSort;
    maps::Hall m_hall = maps::Hall::Maps;
    bool m_acceptAll = false;
};
