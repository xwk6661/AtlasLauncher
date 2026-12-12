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
#include "ModPresetEditorDialog.h"

#include "MapStyle.h"
#include "ModSearchDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>

namespace maps {

ModPresetEditorDialog::ModPresetEditorDialog(const QString& gameVersion, const QString& loader, QWidget* parent)
    : QDialog(parent), m_gameVersion(gameVersion), m_instanceLoader(loader)
{
    setWindowTitle(tr("管理模组预设"));
    resize(620, 560);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kSpaceL, ui::kSpaceL, ui::kSpaceL, ui::kSpaceL);
    layout->setSpacing(ui::kSpaceS);

    auto* presetRow = new QHBoxLayout();
    presetRow->setSpacing(ui::kSpaceS);
    presetRow->addWidget(new QLabel(tr("预设："), this));
    m_presetCombo = new QComboBox(this);
    m_presetCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    presetRow->addWidget(m_presetCombo, 1);

    auto* addButton = new QPushButton(tr("新建"), this);
    ui::applySecondaryButton(addButton);
    connect(addButton, &QPushButton::clicked, this, &ModPresetEditorDialog::addPreset);
    presetRow->addWidget(addButton);

    auto* removeButton = new QPushButton(tr("删除"), this);
    ui::applySecondaryButton(removeButton);
    connect(removeButton, &QPushButton::clicked, this, &ModPresetEditorDialog::removeCurrent);
    presetRow->addWidget(removeButton);
    layout->addLayout(presetRow);

    auto* nameRow = new QHBoxLayout();
    nameRow->addWidget(new QLabel(tr("名称："), this));
    m_name = new QLineEdit(this);
    nameRow->addWidget(m_name, 1);
    nameRow->addWidget(new QLabel(tr("加载器："), this));
    m_loader = new QComboBox(this);
    m_loader->addItem(tr("只限 Fabric"), QStringLiteral("fabric"));
    m_loader->addItem(tr("只限 Forge"), QStringLiteral("forge"));
    m_loader->addItem(tr("只限 NeoForge"), QStringLiteral("neoforge"));
    m_loader->addItem(tr("只限 Quilt"), QStringLiteral("quilt"));
    m_loader->addItem(tr("不限加载器"), QStringLiteral("any"));
    nameRow->addWidget(m_loader);
    layout->addLayout(nameRow);

    auto* descRow = new QHBoxLayout();
    descRow->addWidget(new QLabel(tr("说明："), this));
    m_description = new QLineEdit(this);
    descRow->addWidget(m_description, 1);
    layout->addLayout(descRow);

    auto* hint = new QLabel(
        tr("每行一个模组：<code>项目 | 显示名 | 说明</code>。Modrinth 填地址最后一段"
           "（<code>https://modrinth.com/mod/sodium</code> → <code>sodium</code>）；"
           "CurseForge 填数字 id 并加前缀 <code>cf:</code>（如 <code>cf:238222</code>）。"
           "后两段可以省略；行首加 <code>-</code> 表示默认不勾选。"),
        this);
    hint->setWordWrap(true);
    hint->setTextFormat(Qt::RichText);
    hint->setFont(ui::metaFont(hint->font()));
    hint->setEnabled(false);
    layout->addWidget(hint);

    auto* searchRow = new QHBoxLayout();
    auto* searchButton = new QPushButton(tr("搜索并添加…"), this);
    searchButton->setToolTip(tr("从 Modrinth 或 CurseForge 搜索，勾选后把条目追加到下面的列表。"));
    ui::applySecondaryButton(searchButton);
    connect(searchButton, &QPushButton::clicked, this, [this] {
        ModSearchDialog dialog(m_gameVersion, m_instanceLoader, this);
        if (dialog.exec() != QDialog::Accepted)
            return;

        QStringList lines;
        for (const auto& entry : dialog.selected()) {
            QString line = entry.provider == QLatin1String(modprovider::CURSEFORGE)
                               ? QStringLiteral("cf:") + entry.project
                               : entry.project;
            QString note = entry.note;
            note.replace(QLatin1Char('\n'), QLatin1Char(' '));  // 简介可能带换行，压成一行
            if (!entry.name.isEmpty() || !note.isEmpty()) {
                line += QStringLiteral(" | ") + entry.name;
                if (!note.isEmpty())
                    line += QStringLiteral(" | ") + note;
            }
            lines.append(line);
        }
        if (lines.isEmpty())
            return;
        if (!m_mods->toPlainText().trimmed().isEmpty())
            m_mods->appendPlainText(QString());
        m_mods->appendPlainText(lines.join(QLatin1Char('\n')));
    });
    searchRow->addWidget(searchButton);
    searchRow->addStretch(1);
    layout->addLayout(searchRow);

    m_mods = new QPlainTextEdit(this);
    m_mods->setPlaceholderText(QStringLiteral("sodium | Sodium | 渲染优化\nlithium\n-ferrite-core"));
    layout->addWidget(m_mods, 1);

    auto* buttons = new QDialogButtonBox(this);
    auto* save = buttons->addButton(tr("保存"), QDialogButtonBox::AcceptRole);
    auto* close = buttons->addButton(tr("关闭"), QDialogButtonBox::RejectRole);
    ui::applyPrimaryButton(save);
    ui::applySecondaryButton(close);
    connect(save, &QPushButton::clicked, this, &ModPresetEditorDialog::saveCurrent);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    layout->addWidget(buttons);

    connect(m_presetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { loadIntoEditors(m_presetCombo->currentData().toString()); });

    reloadPresets();
}

void ModPresetEditorDialog::reloadPresets(const QString& selectId)
{
    m_presets = ModPresets::load();

    m_presetCombo->blockSignals(true);
    m_presetCombo->clear();
    for (const auto& preset : m_presets)
        m_presetCombo->addItem(preset.name, preset.id);
    m_presetCombo->blockSignals(false);

    const int index = selectId.isEmpty() ? 0 : m_presetCombo->findData(selectId);
    if (m_presetCombo->count() > 0)
        m_presetCombo->setCurrentIndex(index >= 0 ? index : 0);
    loadIntoEditors(m_presetCombo->currentData().toString());
}

void ModPresetEditorDialog::loadIntoEditors(const QString& id)
{
    m_currentId = id;
    m_name->clear();
    m_description->clear();
    m_mods->clear();

    for (const auto& preset : m_presets) {
        if (preset.id != id)
            continue;

        m_name->setText(preset.name);
        m_description->setText(preset.description);
        const int loaderIndex = m_loader->findData(preset.loader);
        m_loader->setCurrentIndex(loaderIndex >= 0 ? loaderIndex : m_loader->count() - 1);

        QStringList lines;
        for (const auto& mod : preset.mods) {
            QString line = mod.provider == QLatin1String(modprovider::CURSEFORGE)
                               ? QStringLiteral("cf:") + mod.project
                               : mod.project;
            if (!mod.name.isEmpty() || !mod.note.isEmpty()) {
                line += QStringLiteral(" | ") + mod.name;
                if (!mod.note.isEmpty())
                    line += QStringLiteral(" | ") + mod.note;
            }
            if (!mod.enabled)
                line.prepend(QLatin1Char('-'));
            lines.append(line);
        }
        m_mods->setPlainText(lines.join(QLatin1Char('\n')));
        return;
    }
}

void ModPresetEditorDialog::saveCurrent()
{
    const QString name = m_name->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, tr("缺名称"), tr("给这个预设起个名字。"));
        return;
    }

    ModPreset preset;
    preset.id = m_currentId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : m_currentId;
    preset.name = name;
    preset.description = m_description->text().trimmed();
    preset.loader = m_loader->currentData().toString();

    for (const auto& raw : m_mods->toPlainText().split(QLatin1Char('\n'))) {
        QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;

        ModPresetEntry entry;
        entry.enabled = true;
        if (line.startsWith(QLatin1Char('-'))) {
            entry.enabled = false;
            line = line.mid(1).trimmed();
        }

        const auto parts = line.split(QLatin1Char('|'));
        entry.project = parts.value(0).trimmed();
        entry.name = parts.value(1).trimmed();
        // 说明里本身可能有竖线，第三段之后一律并回 note
        if (parts.size() > 2)
            entry.note = parts.mid(2).join(QLatin1Char('|')).trimmed();

        if (entry.project.startsWith(QLatin1String("cf:"), Qt::CaseInsensitive)) {
            entry.provider = QString::fromLatin1(modprovider::CURSEFORGE);
            entry.project = entry.project.mid(3).trimmed();
        } else if (!entry.project.isEmpty() && entry.project.toInt() > 0) {
            // 纯数字只可能是 CurseForge 的 modId
            entry.provider = QString::fromLatin1(modprovider::CURSEFORGE);
        }

        if (!entry.project.isEmpty())
            preset.mods.append(entry);
    }

    if (preset.mods.isEmpty()) {
        QMessageBox::warning(this, tr("还没有模组"), tr("至少写一个 slug。"));
        return;
    }

    bool replaced = false;
    for (int i = 0; i < m_presets.size(); ++i) {
        if (m_presets.at(i).id == preset.id) {
            m_presets[i] = preset;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        m_presets.append(preset);

    QString error;
    if (!ModPresets::save(m_presets, &error)) {
        QMessageBox::critical(this, tr("保存失败"), error);
        return;
    }

    reloadPresets(preset.id);
    QMessageBox::information(this, tr("已保存"), tr("预设「%1」已保存。").arg(preset.name));
}

void ModPresetEditorDialog::removeCurrent()
{
    if (m_currentId.isEmpty())
        return;

    const auto answer = QMessageBox::question(this, tr("删除预设"), tr("确定删除「%1」吗？").arg(m_name->text()),
                                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    for (int i = m_presets.size() - 1; i >= 0; --i) {
        if (m_presets.at(i).id == m_currentId)
            m_presets.removeAt(i);
    }

    QString error;
    if (!ModPresets::save(m_presets, &error)) {
        QMessageBox::critical(this, tr("保存失败"), error);
        return;
    }
    m_currentId.clear();
    reloadPresets();
}

void ModPresetEditorDialog::addPreset()
{
    m_currentId.clear();
    m_name->setText(tr("新预设"));
    m_description->clear();
    m_mods->clear();
    m_name->setFocus();
    m_name->selectAll();
}

}  // namespace maps
