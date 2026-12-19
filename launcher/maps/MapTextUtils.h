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
#include <QString>
#include <QStringList>

class QFont;
class QTextDocument;

namespace maps::text {

/**
 * 剥离 Minecraft 格式化码（§a / §l / §x§R§R§G§G§B§B）。
 *
 * 真实样例（Divinity's End）的 Data.Version.Name 是 "§b§l1.19.2"，
 * 不剥离的话任何版本比对都会失败。
 */
QString stripFormattingCodes(const QString& input);

/// 展示用：剥离格式化码 + 折叠空白 + trim；结果为空时返回空串
QString cleanDisplayName(const QString& input);

/**
 * 文本解码：严格 UTF-8 优先，失败则退回系统本地编码（中文 Windows 即 GBK）。
 *
 * 国内地图的 README 大量是 GBK，而版本号旁证依赖可读文本。
 */
QString decodeText(const QByteArray& bytes);

/// 从任意文本里抠出版本号候选（去重，保持出现顺序）
QStringList extractVersionMentions(const QString& text);

/// 粗略判断一段字节像不像文本（用于无扩展名的说明文件）
bool looksLikeText(const QByteArray& bytes);

/**
 * 游玩时长的人话（站上是「365.2 分钟」这种数字）：≥1 小时换成小时，<60 分钟仍用分钟
 * ——「1.3 小时」反而不如「78 分钟」直观。≤0 返回空串。
 */
QString formatPlaytime(int minutes);

/**
 * 把 Markdown 压成纯文本摘要（去掉 # > - 列表符、**粗体**、`代码`、[链接](url) 这类标记），
 * 并保留原有换行。
 */
QString markdownToPlainSummary(const QString& markdown);

/**
 * 预处理用于显示的 Markdown：统一换行符，并将段落/引用内的单换行转成硬换行，
 * 避免用户在笔记里敲的回车在 CommonMark 渲染时被折叠成空格，同时保留代码块、
 * 列表、标题、表格与分割线等原有块级语法。
 */
QString normalizeMarkdownForDisplay(const QString& markdown);

/**
 * 生成适配当前亮/暗主题的 QTextDocument Markdown 样式表。
 * @param compact true 用于侧栏紧凑预览；false 用于「我的」页完整预览。
 */
QString markdownStyleSheet(bool compact = false);

/**
 * 按 GitHub Flavored Markdown 渲染笔记到 QTextDocument，保留单换行并套用主题样式。
 */
void setMarkdownDocument(QTextDocument* document, const QString& markdown, bool compact = false);

/**
 * 按**像素宽度**把文本排成最多 `maxLines` 行，超出时在最后一行末尾加省略号。
 *
 * 侧栏的笔记预览不能用 `QLabel::setMaximumHeight()` 硬裁：那个高度不是整数行高，
 * 最后一行会只露出半截（2026-11-30 截图）。这里用 QTextLayout 真正按宽度换行，
 * 取前 N 行，最后一行用 `QFontMetrics::elidedText` 压到放得下省略号为止。
 *
 * 保留段落内的自然换行（`\n`），空行会被压掉（预览不需要空行）。
 */
QString elideToLines(const QString& text, const QFont& font, int width, int maxLines);

}  // namespace maps::text
