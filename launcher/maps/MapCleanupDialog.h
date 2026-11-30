// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2026 Prism Launcher contributors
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

#include <QDialog>

class MinecraftInstance;
class QLabel;
class QRadioButton;

namespace maps {

/**
 * 「归档实例…」——归档是默认项，删除藏在第二层。
 *
 * 文案刻意不写"卸载/仅记录"：玩家只需要知道「内容删不删、记录留不留」。
 */
class MapCleanupDialog : public QDialog {
    Q_OBJECT

   public:
    enum class Choice { Cancel, Archive, Delete };

    explicit MapCleanupDialog(MinecraftInstance* instance, QWidget* parent = nullptr);

    Choice choice() const { return m_choice; }

   private:
    void buildUi();
    void confirmDelete();

    MinecraftInstance* m_instance = nullptr;
    Choice m_choice = Choice::Cancel;
    qint64 m_freedBytes = 0;
    qint64 m_keptBytes = 0;
    bool m_map = false;
    bool m_limited = false;

    QRadioButton* m_archive = nullptr;
    QLabel* m_summary = nullptr;
    QLabel* m_detail = nullptr;
    QLabel* m_warning = nullptr;
};

}  // namespace maps
