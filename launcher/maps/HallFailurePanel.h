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

#include <QWidget>

#include "HallTypes.h"

class QAction;
class QLabel;
class QToolButton;

namespace maps {

/**
 * 大厅加载失败时的空态面板（从 MapHallPage 拆出，独立管理失败文案、出网诊断与反代模板）。
 */
class HallFailurePanel : public QWidget {
    Q_OBJECT

   public:
    explicit HallFailurePanel(QWidget* parent = nullptr);

    void showFailure(HallError kind,
                     const QString& reason,
                     const QString& detail,
                     const QString& endpoint,
                     const QString& providerSource,
                     const QString& transportNote);
    void setProbeRunning();
    void setProbeResult(bool ok, int elapsedMs, const QString& detail);
    void showRelayHelp();

   signals:
    void retryRequested();
    void probeRequested();
    void openSiteRequested();
    void networkSettingsRequested();

   private:
    QLabel* m_title = nullptr;
    QLabel* m_meta = nullptr;
    QLabel* m_tips = nullptr;
    QLabel* m_detail = nullptr;
    QLabel* m_probeResult = nullptr;
    QToolButton* m_detailToggle = nullptr;
    QAction* m_relayAction = nullptr;
};

}  // namespace maps
