// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - Minecraft Launcher fork with a map-first workflow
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
#include "HallMapPickerDialog.h"

#include <QDialogButtonBox>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include "HallCache.h"

namespace maps {

namespace {
constexpr int kMaxShownRows = 200;
constexpr int kFilterDebounceMs = 120;
}  // namespace

HallMapPickerDialog::HallMapPickerDialog(const QString& title,
                                         const QString& hintText,
                                         const QList<Entry>& entries,
                                         const QList<HallMatchCandidate>& suggestions,
                                         const QString& currentSlug,
                                         QWidget* parent)
    : QDialog(parent), m_entries(entries), m_suggestions(suggestions)
{
    setWindowTitle(title);
    resize(620, 520);
    auto* layout = new QVBoxLayout(this);

    if (!hintText.isEmpty()) {
        auto* hint = new QLabel(hintText, this);
        hint->setWordWrap(true);
        layout->addWidget(hint);
    }

    m_filter = new QLineEdit(this);
    m_filter->setClearButtonEnabled(true);
    m_filter->setPlaceholderText(tr("按名字或 slug 过滤（缓存里有 %1 张）").arg(m_entries.size()));
    m_list = new QListWidget(this);
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);

    m_okButton = buttons->button(QDialogButtonBox::Ok);
    m_okButton->setEnabled(false);

    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(kFilterDebounceMs);
    connect(m_debounce, &QTimer::timeout, this, [this] { rebuildList(m_filter->text()); });
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString&) { m_debounce->start(); });

    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (item != nullptr && (item->flags() & Qt::ItemIsEnabled))
            accept();
    });
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current, QListWidgetItem*) {
        m_okButton->setEnabled(current != nullptr && (current->flags() & Qt::ItemIsEnabled));
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    rebuildList(QString());

    // 已关联的预选那一条；没关联时只在推荐足够确定时预选，避免手快点错就写进索引。
    for (int i = 0; i < m_list->count(); ++i) {
        if (!currentSlug.isEmpty() && m_list->item(i)->data(Qt::UserRole).toString() == currentSlug) {
            m_list->setCurrentRow(i);
            break;
        }
    }
    if (m_list->currentItem() == nullptr && !m_suggestions.isEmpty() && m_suggestions.first().score >= 0.9 &&
        (m_suggestions.size() == 1 || m_suggestions.first().score - m_suggestions.at(1).score >= 0.1) &&
        m_list->count() > 0) {
        m_list->setCurrentRow(0);
    }
}

void HallMapPickerDialog::rebuildList(const QString& rawFilter)
{
    const QString needle = rawFilter.trimmed().toLower();

    m_list->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_list);
    m_list->clear();

    QSet<QString> seen;
    int recommended = 0;
    for (const auto& candidate : m_suggestions) {
        if (!needle.isEmpty() && !candidate.name.toLower().contains(needle) &&
            !candidate.slug.toLower().contains(needle)) {
            continue;
        }
        auto* item = new QListWidgetItem(
            QStringLiteral("★ %1  ·  %2  ·  MC %3").arg(candidate.name, candidate.reason, candidate.version));
        item->setData(Qt::UserRole, candidate.slug);
        item->setToolTip(tr("站上名称：%1\nMC 版本：%2\nslug：%3\n为什么像：%4（%5）")
                             .arg(candidate.name, candidate.version, candidate.slug, candidate.reason)
                             .arg(candidate.score, 0, 'f', 2));
        m_list->addItem(item);
        seen.insert(candidate.slug);
        ++recommended;
    }
    if (recommended > 0) {
        auto* separator = new QListWidgetItem(tr("── 全部条目 ──"));
        separator->setFlags(Qt::NoItemFlags);
        m_list->addItem(separator);
    }

    int shown = 0;
    for (const auto& entry : m_entries) {
        if (seen.contains(entry.slug))
            continue;
        if (!needle.isEmpty() && !entry.searchKey.contains(needle))
            continue;

        auto* item = new QListWidgetItem(
            QStringLiteral("%1  ·  %2  ·  MC %3").arg(entry.name, entry.slug, entry.version));
        item->setData(Qt::UserRole, entry.slug);
        if (!entry.author.isEmpty())
            item->setToolTip(QStringLiteral("%1 · %2").arg(entry.slug, entry.author));
        m_list->addItem(item);
        if (++shown >= kMaxShownRows)
            break;
    }

    m_list->setUpdatesEnabled(true);
    m_okButton->setEnabled(false);
}

QString HallMapPickerDialog::selectedSlug() const
{
    auto* current = m_list->currentItem();
    if (current == nullptr || !(current->flags() & Qt::ItemIsEnabled))
        return {};
    return current->data(Qt::UserRole).toString();
}

QString HallMapPickerDialog::pickFromCache(QWidget* parent,
                                           const QString& hintText,
                                           const QList<HallMatchCandidate>& suggestions,
                                           const QString& currentSlug,
                                           bool* hadCache)
{
    const auto snapshot = HallCache::load();
    if (hadCache != nullptr)
        *hadCache = snapshot.isValid();
    if (!snapshot.isValid())
        return {};

    QList<Entry> entries;
    entries.reserve(snapshot.listRows.size());
    for (const auto& value : snapshot.listRows) {
        const auto row = value.toObject();
        Entry entry;
        entry.name = row.value(QStringLiteral("name")).toString();
        entry.slug = row.value(QStringLiteral("slug")).toString();
        if (entry.name.isEmpty() || entry.slug.isEmpty())
            continue;
        entry.version = row.value(QStringLiteral("version")).toString();
        entry.author = row.value(QStringLiteral("author")).toString();
        entry.searchKey = (entry.name + QLatin1Char(' ') + entry.slug + QLatin1Char(' ') + entry.author).toLower();
        entries.append(std::move(entry));
    }

    HallMapPickerDialog dialog(tr("关联到 CTM 地图站条目"), hintText, entries, suggestions, currentSlug, parent);
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return dialog.selectedSlug();
}

}  // namespace maps
