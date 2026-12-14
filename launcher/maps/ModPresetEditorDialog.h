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
#include <QList>

#include "ModPresets.h"

class QComboBox;
class QLineEdit;
class QPlainTextEdit;

namespace maps {

/**
 * 预设编辑器。
 *
 * 故意做成"一行一个模组"的文本：玩家从浏览器复制 Modrinth 地址里最后那段
 * （slug）就能加进来，不需要我们先做一套模组搜索。格式 `slug | 显示名 | 备注`，
 * 后两段可省。
 */
class ModPresetEditorDialog : public QDialog {
    Q_OBJECT

   public:
    explicit ModPresetEditorDialog(const QString& gameVersion, const QString& loader, QWidget* parent = nullptr);

   private:
    void reloadPresets(const QString& selectId = {});
    void loadIntoEditors(const QString& id);
    void saveCurrent();
    void removeCurrent();
    void addPreset();

    QList<ModPreset> m_presets;
    QString m_currentId;
    /// 打开搜索时用的实例版本/加载器（不是下面那个下拉框 m_loader）
    QString m_gameVersion;
    QString m_instanceLoader;

    QComboBox* m_presetCombo = nullptr;
    QLineEdit* m_name = nullptr;
    QComboBox* m_loader = nullptr;
    QLineEdit* m_description = nullptr;
    QPlainTextEdit* m_mods = nullptr;
};

}  // namespace maps
