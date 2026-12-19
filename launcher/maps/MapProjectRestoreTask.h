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

#include <QList>
#include <QString>

#include "MapProjectArchive.h"
#include "QObjectPtr.h"
#include "tasks/Task.h"

class NetJob;

namespace Flame {
class FileResolvingTask;
}

namespace maps::archive {

/**
 * 把归档时删掉的整合包官方/托管模组重新下回来。
 *
 * 支持 Modrinth 直接下载地址，也支持 CurseForge（先经 Flame::FileResolvingTask
 * 批量反查下载地址，自动享受被限流/第三方禁下模组的 Modrinth 哈希回退）。
 * 存档、配置、自装模组从来没被删，所以下载完就是玩家归档前的样子。
 *
 * 没有清单（`limited == true`）时直接成功：归档只清了日志，内容本来就在。
 */
class PackRestoreTask : public Task {
    Q_OBJECT

   public:
    PackRestoreTask(QString instanceRoot, Info info, QObject* parent = nullptr);
    ~PackRestoreTask() override;

    void executeTask() override;
    bool abort() override;

   private:
    void startDownloads(const QString& game, const QList<OfficialFile>& files);

    QString m_instanceRoot;
    Info m_info;
    shared_qobject_ptr<Flame::FileResolvingTask> m_flameResolver;
    NetJob* m_job = nullptr;
};

}  // namespace maps::archive
