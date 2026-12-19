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
#include <QTextDocument>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>

#include "MapTheme.h"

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

    return parts.join(QLatin1Char('\n'));
}

QString normalizeMarkdownForDisplay(const QString& markdown)
{
    if (markdown.isEmpty())
        return {};

    QString normalized = markdown;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    static const QRegularExpression fenceOpen(QStringLiteral("^(`{3,}|~{3,})"));
    static const QRegularExpression heading(QStringLiteral("^#{1,6}(?:\\s|$)"));
    static const QRegularExpression horizontalRule(QStringLiteral("^(?:[-*_]\\s*){3,}$"));
    static const QRegularExpression unorderedList(QStringLiteral("^[-*+]\\s+"));
    static const QRegularExpression orderedList(QStringLiteral("^\\d+[.)]\\s+"));
    static const QRegularExpression setextUnderline(QStringLiteral("^(?:=+|-+)$"));
    static const QRegularExpression tableSeparator(QStringLiteral("^\\|?\\s*:?-{3,}:?\\s*(?:\\|\\s*:?-{3,}:?\\s*)+\\|?$"));

    const QStringList lines = normalized.split(QLatin1Char('\n'));
    QStringList out;
    out.reserve(lines.size());

    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;

    for (qsizetype i = 0; i < lines.size(); ++i) {
        QString line = lines.at(i);
        const QString trimmed = line.trimmed();

        const auto fenceMatch = fenceOpen.match(trimmed);
        if (fenceMatch.hasMatch()) {
            const QString marker = fenceMatch.captured(1);
            if (!inFence) {
                inFence = true;
                fenceChar = marker.at(0);
                fenceLen = static_cast<int>(marker.size());
                out.append(line);
                continue;
            }
            if (marker.at(0) == fenceChar && marker.size() >= fenceLen &&
                trimmed.mid(marker.size()).trimmed().isEmpty()) {
                inFence = false;
                out.append(line);
                continue;
            }
        }

        if (inFence || i + 1 >= lines.size()) {
            out.append(line);
            continue;
        }

        const QString nextTrimmed = lines.at(i + 1).trimmed();
        if (trimmed.isEmpty() || nextTrimmed.isEmpty()) {
            out.append(line);
            continue;
        }

        const bool currentIsQuote = trimmed.startsWith(QLatin1Char('>'));
        const bool nextIsQuote = nextTrimmed.startsWith(QLatin1Char('>'));
        const bool currentIsTable = trimmed.startsWith(QLatin1Char('|')) ||
                                    (trimmed.contains(QLatin1Char('|')) && tableSeparator.match(nextTrimmed).hasMatch());
        const bool currentIsBlock = heading.match(trimmed).hasMatch() ||
                                    horizontalRule.match(trimmed).hasMatch() ||
                                    currentIsTable;
        const bool nextStartsBlock = heading.match(nextTrimmed).hasMatch() ||
                                     fenceOpen.match(nextTrimmed).hasMatch() ||
                                     horizontalRule.match(nextTrimmed).hasMatch() ||
                                     unorderedList.match(nextTrimmed).hasMatch() ||
                                     orderedList.match(nextTrimmed).hasMatch() ||
                                     setextUnderline.match(nextTrimmed).hasMatch() ||
                                     nextTrimmed.startsWith(QLatin1Char('|')) ||
                                     (nextIsQuote && !currentIsQuote);

        if (!currentIsBlock && !nextStartsBlock && !line.endsWith(QLatin1String("  ")) && !line.endsWith(QLatin1Char('\\')))
            line += QLatin1String("  ");

        out.append(line);
    }

    return out.join(QLatin1Char('\n'));
}

QString markdownStyleSheet(bool compact)
{
    const bool dark = ui::isDarkTheme();
    const QString muted = ui::mutedTextColor().name();
    const QString link = ui::tagColor().name();
    const QString codeBg = dark ? QStringLiteral("#2c313a") : QStringLiteral("#eef0f3");
    const QString border = dark ? QStringLiteral("#464b54") : QStringLiteral("#d0d4da");
    const QString quoteColor = muted;

    if (compact) {
        return QStringLiteral(
                   "p { margin-top: 0px; margin-bottom: 3px; }"
                   "h1, h2, h3, h4, h5, h6 { font-weight: 600; margin-top: 2px; margin-bottom: 3px; }"
                   "h1 { font-size: 112%; } h2 { font-size: 106%; } h3, h4, h5, h6 { font-size: 100%; }"
                   "ul, ol { margin-top: 0px; margin-bottom: 3px; }"
                   "li { margin-bottom: 1px; }"
                   "blockquote { color: %1; margin-top: 2px; margin-bottom: 3px; margin-left: 8px; }"
                   "code { font-family: Consolas, 'Cascadia Mono', monospace; background-color: %2; }"
                   "pre { font-family: Consolas, 'Cascadia Mono', monospace; background-color: %2; margin: 3px 0px; padding: 4px 6px; }"
                   "a { color: %3; text-decoration: none; }"
                   "table { border-collapse: collapse; margin: 3px 0px; }"
                   "th, td { border: 1px solid %4; padding: 2px 4px; }")
            .arg(quoteColor, codeBg, link, border);
    }

    return QStringLiteral(
               "p { margin-top: 0px; margin-bottom: 6px; }"
               "h1, h2, h3, h4, h5, h6 { font-weight: 600; margin-top: 8px; margin-bottom: 4px; }"
               "h1 { font-size: 130%; } h2 { font-size: 118%; } h3 { font-size: 108%; } h4, h5, h6 { font-size: 100%; }"
               "ul, ol { margin-top: 2px; margin-bottom: 6px; }"
               "li { margin-bottom: 2px; }"
               "blockquote { color: %1; margin-top: 4px; margin-bottom: 6px; margin-left: 10px; }"
               "code { font-family: Consolas, 'Cascadia Mono', monospace; background-color: %2; }"
               "pre { font-family: Consolas, 'Cascadia Mono', monospace; background-color: %2; margin: 4px 0px 6px 0px; padding: 6px 8px; }"
               "a { color: %3; text-decoration: none; }"
               "table { border-collapse: collapse; margin: 4px 0px 6px 0px; }"
               "th, td { border: 1px solid %4; padding: 3px 6px; }")
        .arg(quoteColor, codeBg, link, border);
}

void setMarkdownDocument(QTextDocument* document, const QString& markdown, bool compact)
{
    if (document == nullptr)
        return;

    document->setDocumentMargin(compact ? 0.0 : 4.0);
    document->setDefaultStyleSheet(markdownStyleSheet(compact));
    document->setMarkdown(normalizeMarkdownForDisplay(markdown), QTextDocument::MarkdownDialectGitHub);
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
