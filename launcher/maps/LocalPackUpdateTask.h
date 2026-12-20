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

#include <QDateTime>
#include <QFutureWatcher>
#include <QString>
#include <QStringList>

#include <atomic>
#include <memory>

#include "Result.h"
#include "tasks/Task.h"

namespace maps::localpack {

/// 自打包整合包的本地更新清单，位于实例根目录 `local-pack.json`
QString manifestFileName();

/**
 * 自打包整合包身份与受管文件清单。
 *
 * 解决非 Modrinth / CurseForge 自打包整合包的三个更新问题：
 * 1. 身份锚：由玩家在目标实例上显式触发更新，首次落盘稳定 packId；
 * 2. 更新语义：增量替换受管内容，自动清理上一版已移除的包内模组/脚本；
 * 3. 用户数据保护：永不覆盖或删除 saves/、options.txt、screenshots/、自装模组。
 */
struct Manifest {
    int schema = 1;
    bool valid = false;
    QString packId;
    QString sourceArchive;
    QString versionLabel;
    QDateTime updatedAt;
    QStringList managedFiles;

    bool isValid() const { return valid; }
};

struct Options {
    /// true = 覆盖已有 config/ 文件；false（默认）= 仅补充新增配置，保留玩家已有修改
    bool overwriteConfigs = false;
    /// true（默认）= 清理上一版清单中已被移除的 mods/、scripts/、kubejs/、defaultconfigs/ 文件
    bool cleanRemovedManagedFiles = true;
    /// true（默认）= 若新压缩包含 mmc-pack.json，则备份旧文件后更新组件/加载器版本
    bool updateComponents = true;
};

struct Stats {
    int copiedFiles = 0;
    int skippedConfigs = 0;
    int removedStaleFiles = 0;
    bool updatedComponents = false;
};

Manifest readManifest(const QString& instanceRoot);
bool writeManifest(const QString& instanceRoot, const Manifest& manifest, QString* error = nullptr);

/// 判定相对 gameRoot 的路径是否属于用户数据保护区（更新时绝不覆盖或删除）
bool isProtectedUserPath(const QString& relPath);

/// 若上次更新中途崩溃/强杀残留了未提交事务目录，先按持久化日志逆序回滚恢复
bool recoverPendingTransaction(const QString& instanceRoot);

/// 将已解压的自打包整合包目录增量应用到目标实例（纯磁盘逻辑，便于单测）
Result<Stats> applyExtractedPackDir(const QString& instanceRoot,
                                    const QString& gameRoot,
                                    const QString& extractedRoot,
                                    const QString& sourceArchiveName,
                                    const Options& options = {},
                                    const std::atomic_bool* aborted = nullptr);

/**
 * 从本地压缩包增量更新自打包整合包实例的异步任务。
 */
class LocalPackUpdateTask : public Task {
    Q_OBJECT

   public:
    LocalPackUpdateTask(QString instanceRoot, QString archivePath, Options options = {}, QObject* parent = nullptr);
    ~LocalPackUpdateTask() override;

    void executeTask() override;
    bool abort() override;

    const Stats& stats() const { return m_stats; }

   private:
    QString m_instanceRoot;
    QString m_archivePath;
    Options m_options;
    Stats m_stats;
    std::shared_ptr<std::atomic_bool> m_aborted;
    QFutureWatcher<Result<Stats>>* m_watcher = nullptr;
};

}  // namespace maps::localpack
