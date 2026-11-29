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
 * 注意：谓词读的是**磁盘**（map.json），而不是模型数据 —— 但不需要额外刷新：
 * 插入的行由 QSortFilterProxyModel 自己过一遍 `filterAcceptsRow`（`map.json` 在实例
 * 提交前就写好了），删除的行它自己会摘掉。只有"实例不动、map.json 被外部增删"才需要
 * 手动 `invalidate()`，那是运行期的已知限制（04 P2 #42）。
 */
class InstanceProxyModel : public QSortFilterProxyModel {
    Q_OBJECT

   public:
    InstanceProxyModel(QObject* parent = 0);

    void setHall(maps::Hall hall);
    maps::Hall hall() const { return m_hall; }

    /// 关掉分厅（设置里的回退开关）：两个厅都接受全部实例
    void setAcceptAll(bool acceptAll);

    /**
     * 这个厅用的排序设置键（`InstSortModeMaps` / `InstSortModePacks`）。
     *
     * 两个厅共用一个 `InstSortMode` 时会互相干扰：地图厅按"最后启动"排，整合厅跟着变
     * （[04 P2 #42](04-进度与待办.md) ④）。各厅一个键，键里空串 = 跟随全局设置页的
     * `InstSortMode`（老行为，也是从没改过排序的人的默认）。
     */
    static QString sortModeKey(maps::Hall hall);
    /// 实际生效的排序：本厅的键优先，空则回落到全局 `InstSortMode`
    static QString effectiveSortMode(maps::Hall hall);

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
