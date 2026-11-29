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

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include "Result.h"

class QIODevice;

namespace maps {

/**
 * 「导出诊断包」：把排查一次失败所需的**全部证据**打成一个 zip。
 *
 * ## 为什么要有它
 *
 * 首发版最可能的失败是「停在主菜单」与「进图黑屏」——这两种在日志里各有一条关键行，
 * 但玩家不知道该发哪个文件、也常常发错（发 `latest.log` 而不是启动器的 `Atlas-0.log`，
 * 或忘了实例根的 `agent.log`）。结果就是三轮往返才拿到能定位的信息。
 *
 * 所以 [07 §2](07-发布清单.md) 把它列为发布阻断项：**一个按钮 → 一个 zip**。
 *
 * ## 收什么 / 不收什么
 *
 * | 收 | 为什么 |
 * | --- | --- |
 * | `logs/Atlas-*.log`（最近 2 份，各取尾部） | 启动器自己的日志：轨道选择、看门狗、退出判定 |
 * | 每个地图实例的 `map.json` | 版本判定结论与证据链，是「判错版本」的唯一现场 |
 * | 焦点实例的 `agent.log` / `instance.cfg` / `mmc-pack.json` | Agent 轨道的事件流与实例配置 |
 * | `report.txt` | 生成时的一次性快照：版本、系统、实例清单、Java、关键日志行 |
 *
 * **不收**：`accounts.json`（账号与令牌）、`atlas.cfg`（可能带代理口令）、
 * 任何 `.minecraft/` 下的游戏内容（存档、模组、资源包，动辄几个 GB）。
 * 这条边界写在代码里而不是界面上 —— 玩家点按钮时不会去读说明。
 *
 * ## 为什么不直接依赖 Application
 *
 * `plan()` 只吃「数据根 + 实例根 + 几段由调用方准备好的文字」，所以可以在单测里
 * 造一棵假目录树跑完整个流程（`tests/MapDiagnostics_test.cpp`）。界面层负责把
 * `BuildConfig` 的版本串与 `JavaUtils` 扫出来的 Java 列表填进 `Input`。
 */
class MapDiagnostics {
   public:
    /// 单个文件最多收这么多字节（超出取尾部并留标记）。日志动辄几十 MB，全收会让包变得没法发。
    static constexpr int kFileTailBytes = 512 * 1024;
    /// 启动器日志最多收几份（按修改时间倒序取）
    static constexpr int kMaxLogFiles = 2;
    /// report.txt 里最多列多少条「关键日志行」
    static constexpr int kMaxKeyLines = 120;

    /// 包内一个文件。`data` 已经在内存里 —— 因为要截断，反正得读一遍
    struct Entry {
        QString zipPath;  ///< 包内路径，一律用 `/` 分隔
        QByteArray data;
        bool truncated = false;  ///< 是否只收了尾部
        qint64 sourceBytes = 0;  ///< 原文件大小（截断时用来说明丢了什么）
    };

    struct Input {
        /// 数据根（便携模式 = exe 目录；否则 `%APPDATA%\Atlas\Atlas`）
        QString dataRoot;
        /// 全部实例根目录；内部自己判断哪些是地图实例
        QStringList instanceRoots;
        /// 玩家当前选中的那个实例（可为空）：它的 agent.log / instance.cfg 一并收
        QString focusInstanceRoot;
        /// 启动器版本串（界面从 `BuildConfig` 填，留空写 unknown）
        QString launcherVersion;
        /// Java 列表的多行文本（界面从 `JavaUtils` 填，留空写「未采集」）
        QString javaSummary;
        /// 调用方想补的上下文（当前厅、选中实例、界面语言…），原样贴在 report 里
        QString extraNotes;
    };

    struct Plan {
        QList<Entry> entries;   ///< 第 0 条固定是 `report.txt`
        QStringList notes;      ///< 给界面的说明：跳过了什么、截断了什么
        qint64 rawBytes = 0;    ///< 收集到的原始字节数（未压缩）
    };

    /**
     * 算出这个包要装什么（只读磁盘，不写任何文件）。
     *
     * `dataRoot` 或实例目录不存在时不报错 —— 空包也是合法结果，
     * 由调用方根据 `entries.size()` 提示「没找到日志」。
     */
    static Plan plan(const Input& input);

    /**
     * 把 plan 落成 zip。返回写入的条目数。
     *
     * 失败时删掉半个文件（`ArchiveWriter` 的 close 失败会留下残包，
     * 玩家拿到一个打不开的 zip 比没有更糟）。
     */
    static Result<int> write(const Plan& plan, const QString& outPath);

    /// `Atlas-diag-20261129-133500.zip`：按时间命名，避免覆盖上一份
    static QString defaultFileName(const QDateTime& now);

    /// 关键日志行（轨道 / 退出 / introskip / 错误）。单测直接怼字符串。
    static QStringList keyLogLines(const QString& logText, int limit = kMaxKeyLines);

   private:
    MapDiagnostics() = delete;
};

}  // namespace maps
