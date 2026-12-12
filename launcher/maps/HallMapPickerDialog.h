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
#pragma once

#include <QDialog>
#include <QList>
#include <QString>

#include "HallMatcher.h"

class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

namespace maps {

/**
 * 从本地大厅缓存中挑选一张 CTM 地图条目（返回其 slug）。
 *
 * 被 MapLibraryPanel 与 MapInstancePage 共用，避免重复维护两套对话框；
 * 内部采用预提取检索键 + 120ms 防抖 + setUpdatesEnabled(false) 批量渲染，
 * 在 2000+ 条目下保持输入即时响应。
 */
class HallMapPickerDialog : public QDialog {
    Q_OBJECT

   public:
    struct Entry {
        QString name;
        QString slug;
        QString version;
        QString author;
        QString searchKey;
    };

    explicit HallMapPickerDialog(const QString& title,
                                 const QString& hintText,
                                 const QList<Entry>& entries,
                                 const QList<HallMatchCandidate>& suggestions,
                                 const QString& currentSlug,
                                 QWidget* parent = nullptr);

    QString selectedSlug() const;

    /// 从 HallCache 快照直接弹窗选择；本地没有缓存或用户取消返回空串
    static QString pickFromCache(QWidget* parent,
                                 const QString& hintText,
                                 const QList<HallMatchCandidate>& suggestions,
                                 const QString& currentSlug,
                                 bool* hadCache = nullptr);

   private:
    void rebuildList(const QString& rawFilter);

    QList<Entry> m_entries;
    QList<HallMatchCandidate> m_suggestions;
    QLineEdit* m_filter = nullptr;
    QListWidget* m_list = nullptr;
    QPushButton* m_okButton = nullptr;
    QTimer* m_debounce = nullptr;
};

}  // namespace maps
