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

#include <QString>

namespace maps {

/**
 * 在**用户当前的文件管理器**里打开这个文件所在目录，并选中它。
 *
 * 为什么不是一句 `QDesktopServices::openUrl(dir)`：那样只打开目录，玩家还得自己在
 * 几百个包里找刚才那一份。为什么也不是硬编码 `explorer.exe /select,`：
 *
 *   · 路径带空格时 Qt 会把整个参数再加一层引号，explorer 解析失败后**退回「文档」**
 *     （2026-11 用户实际撞到的现象：点了没反应，实际是打开了别处）；
 *   · 装了 Directory Opus 的 Explorer Replacement 时，`Folder\shell` 的默认动词是
 *     `openindopus`，硬调资源管理器等于绕开用户的选择；而 DOpus 把压缩包当文件夹，
 *     `Go <zip>` 会进到包**里面**，必须用 `OPENCONTAINER`。
 *
 * 三级回退：DOpus（按注册表判断）→ 系统外壳 `SHOpenFolderAndSelectItems` →
 * 打开所在目录。文件不在了就直接打开它原来的位置，至少让人看到"这里没有"。
 *
 * @return 是否成功把请求交给了某个文件管理器
 */
bool revealInFileManager(const QString& path);

}  // namespace maps
