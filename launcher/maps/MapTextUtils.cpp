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
#include "MapTextUtils.h"

#include <QFont>
#include <QFontMetrics>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>

namespace maps::text {

QString stripFormattingCodes(const QString& input)
{
    static const QRegularExpression formatCode(QStringLiteral("\u00a7[0-9a-fk-orx]"),
                                               QRegularExpression::CaseInsensitiveOption);
    QString out = input;
    out.remove(formatCode);
    return out;
}

QString cleanDisplayName(const QString& input)
{
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    QString out = stripFormattingCodes(input);
    out.replace(whitespace, QStringLiteral(" "));
    return out.trimmed();
}

QString decodeText(const QByteArray& bytes)
{
    if (bytes.isEmpty())
        return {};

    // 严格 UTF-8：非法字节会被替换成 U+0000，据此判断是否要换编码
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::ConvertInvalidToNull);
    const QString decoded = utf8.decode(bytes);
    if (!utf8.hasError() && !decoded.contains(QChar(0)))
        return decoded;

    // 中文 Windows 的本地编码就是 GBK，正是国内地图 README 的常见编码
    return QString::fromLocal8Bit(bytes);
}

QStringList extractVersionMentions(const QString& text)
{
    static const QRegularExpression release(QStringLiteral("\\b(1\\.\\d{1,2}(?:\\.\\d{1,2})?)\\b"));
    QStringList out;
    QSet<QString> seen;
    auto it = release.globalMatch(text);
    while (it.hasNext()) {
        const auto match = it.next();
        const QString found = match.captured(1);
        if (seen.contains(found))
            continue;
        seen.insert(found);
        out.append(found);
    }
    return out;
}

bool looksLikeText(const QByteArray& bytes)
{
    const int n = std::min<qsizetype>(bytes.size(), 4096);
    if (n <= 0)
        return false;

    int printable = 0;
    for (int i = 0; i < n; ++i) {
        const auto b = static_cast<unsigned char>(bytes.at(i));
        if (b == 0)
            return false;
        if ((b >= 0x20 && b < 0x7f) || b == 0x0a || b == 0x0d || b == 0x09 || b >= 0x80)
            ++printable;
    }
    return static_cast<double>(printable) / n > 0.9;
}

QString formatPlaytime(int minutes)
{
    if (minutes <= 0)
        return {};
    if (minutes < 60)
        return QObject::tr("%1 分钟").arg(minutes);
    const double hours = minutes / 60.0;
    if (hours >= 100.0)
        return QObject::tr("%1 小时").arg(qRound(hours));
    QString text = QString::number(hours, 'f', 1);
    if (text.endsWith(QLatin1String(".0")))
        text.chop(2);
    return QObject::tr("%1 小时").arg(text);
}

QString markdownToPlainSummary(const QString& markdown)
{
    if (markdown.isEmpty())
        return {};

    static const QRegularExpression horizontalRule(QStringLiteral("^[-*_]\\s*[-*_]\\s*[-*_]"));
    static const QRegularExpression heading(QStringLiteral("^#{1,6}\\s*"));
    static const QRegularExpression quote(QStringLiteral("^>\\s*"));
    static const QRegularExpression unorderedList(QStringLiteral("^[-*+]\\s+"));
    static const QRegularExpression orderedList(QStringLiteral("^\\d+[.)]\\s+"));
    static const QRegularExpression taskList(QStringLiteral("^\\[[ xX]\\]\\s*"));
    static const QRegularExpression image(QStringLiteral("!\\[([^\\]]*)\\]\\([^)]*\\)"));
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]*)\\]\\([^)]*\\)"));
    static const QRegularExpression strongAsterisk(QStringLiteral("\\*\\*"));
    static const QRegularExpression strongUnderscore(QStringLiteral("__"));
    static const QRegularExpression strike(QStringLiteral("~~"));
    static const QRegularExpression emphasis(QStringLiteral("(?<!\\*)\\*([^*\\n]+)\\*(?!\\*)"));

    QStringList parts;
    const auto lines = markdown.split(QLatin1Char('\n'));
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || horizontalRule.match(line).hasMatch())
            continue;

        line.remove(heading);
        line.remove(quote);
        line.remove(unorderedList);
        line.remove(orderedList);
        line.remove(taskList);
        line.replace(image, QStringLiteral("\\1"));
        line.replace(link, QStringLiteral("\\1"));
        line.remove(strongAsterisk);
        line.remove(strongUnderscore);
        line.remove(strike);
        line.replace(emphasis, QStringLiteral("\\1"));
        line.remove(QLatin1Char('`'));
        line = line.simplified();

        if (!line.isEmpty())
            parts.append(line);
    }

    return parts.join(QStringLiteral(" · "));
}

QString elideToLines(const QString& text, const QFont& font, int width, int maxLines)
{
    if (text.isEmpty() || width <= 0 || maxLines <= 0)
        return {};

    const QFontMetrics metrics(font);
    const QString ellipsis = QStringLiteral("…");
    const int ellipsisWidth = metrics.horizontalAdvance(ellipsis);

    QStringList lines;
    bool truncated = false;

    const auto paragraphs = text.split(QLatin1Char('\n'));
    for (const QString& paragraph : paragraphs) {
        if (paragraph.trimmed().isEmpty())
            continue;
        if (lines.size() > maxLines) {
            truncated = true;
            break;
        }

        QTextLayout layout(paragraph, font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        while (true) {
            QTextLine line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(width);
            if (lines.size() >= maxLines) {
                truncated = true;
                break;
            }
            lines.append(paragraph.mid(line.textStart(), line.textLength()));
        }
        layout.endLayout();
        if (truncated)
            break;
    }

    if (lines.isEmpty())
        return {};
    if (!truncated && lines.size() <= maxLines)
        return lines.join(QLatin1Char('\n'));

    lines = lines.mid(0, maxLines);
    QString last = lines.takeLast();
    // 最后一行可能已经排满：先给它腾出省略号的位置，避免 "…" 被裁掉
    if (metrics.horizontalAdvance(last) + ellipsisWidth > width)
        last = metrics.elidedText(last, Qt::ElideRight, qMax(0, width - ellipsisWidth));
    lines.append(last + ellipsis);
    return lines.join(QLatin1Char('\n'));
}

}  // namespace maps::text
