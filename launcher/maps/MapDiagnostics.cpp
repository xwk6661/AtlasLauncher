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
#include "MapDiagnostics.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>
#include <QTextStream>

#include "FileSystem.h"
#include "MMCZip.h"
#include "archive/ArchiveWriter.h"
#include "AgentBootstrap.h"

namespace maps {

namespace {

/// 这些行是排查「没进图 / 没关窗」时唯一有用的东西，report.txt 里单独摘出来
const QSet<QString> kKeyLineTokens = {
    QStringLiteral("Map launch plan:"),   //
    QStringLiteral("Map launch:"),        // 判成 Plain 轨道时的那句「不会自动进图」
    QStringLiteral("Map quit watcher:"),  //
    QStringLiteral("Map window focus:"),  //
    QStringLiteral("Map link:"),          // 关联/孤儿的结论
    QStringLiteral("introskip"),          // 已跳过确认页 / 注入失败
    QStringLiteral("JavaRecommend"),      // 选了哪个 Java（含「没有符合要求的 Java」）
    QStringLiteral("ERROR"),              //
    QStringLiteral("Failed"),             //
    QStringLiteral("Crash"),              //
    QStringLiteral("崩溃"),                //
};

QString humanBytes(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KiB").arg(QString::number(bytes / 1024.0, 'f', 1));
    return QStringLiteral("%1 MiB").arg(QString::number(bytes / 1024.0 / 1024.0, 'f', 1));
}

QString humanDuration(qint64 seconds)
{
    if (seconds <= 0)
        return QStringLiteral("0 秒");
    const qint64 hours = seconds / 3600;
    const qint64 minutes = (seconds % 3600) / 60;
    if (hours > 0)
        return QStringLiteral("%1 秒（%2 小时 %3 分）").arg(seconds).arg(hours).arg(minutes);
    if (minutes > 0)
        return QStringLiteral("%1 秒（%2 分）").arg(seconds).arg(minutes);
    return QStringLiteral("%1 秒").arg(seconds);
}

/**
 * 读文件；超过 `cap` 时只留尾部，并在开头留一行标记。
 *
 * 取尾部而不是取头部：日志是按时间追加的，出问题的是最后这几百行；
 * 一个 30 MB 的 `Atlas-0.log` 全收进诊断包，玩家也没法发出来。
 * 从第一个换行之后开始截，避免留半行让读的人以为日志坏了。
 */
QByteArray readTail(const QString& path, int cap, bool* truncated, qint64* sourceBytes)
{
    if (truncated != nullptr)
        *truncated = false;
    if (sourceBytes != nullptr)
        *sourceBytes = 0;

    const QFileInfo info(path);
    if (!info.isFile())
        return {};

    if (sourceBytes != nullptr)
        *sourceBytes = info.size();

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    if (info.size() <= cap)
        return file.readAll();

    if (!file.seek(info.size() - cap))
        return file.readAll();  // 退化成"读全文"，那就不是截断 —— 别让 report 标成已截断

    if (truncated != nullptr)
        *truncated = true;

    QByteArray data = file.read(cap);
    const int newline = data.indexOf('\n');
    if (newline >= 0 && newline + 1 < data.size())
        data = data.mid(newline + 1);

    const qint64 dropped = info.size() - data.size();
    const QByteArray marker = QStringLiteral("... (前面 %1 字节已省略) ...\n").arg(dropped).toUtf8();
    return marker + data;
}

QString readText(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll());
}

/**
 * 把路径里的「用户名段」换成 `<user>`。
 *
 * 诊断包的用途就是**贴到公开 issue 上**，而数据根在非便携安装时是
 * `C:\Users\<Windows 账户名>\AppData\Roaming\Atlas\Atlas` —— 账户名经常就是玩家的真名。
 * 文档承诺的是"不含账号"，路径里带出去的名字算同一件事。
 *
 * 只管 `Users` / `home` 这两段（Windows 与 Linux 的标准位置）；
 * 便携安装（数据根就在 exe 旁，如 `D:/AtlasPortable`）原样保留，那本来就是有用信息。
 */
QString maskUserPath(const QString& path)
{
    // 优先匹配后接路径分隔符的用户名（允许用户名含空格，如 C:\Users\John Doe\...），再兜底匹配末尾单段
    // 仅在 Windows 盘符/UNC 或独立路径根下匹配 Users/<name>，避免把 URL 里的 /users/settings 误杀
    static const QRegularExpression winUsersSeg(
        QStringLiteral("((?:[A-Za-z]:|(?<![A-Za-z0-9._-]))[\\\\/]+)(Users)([\\\\/]+)([^\\\\/\"'<>|\\r\\n]+?)(?=[\\\\/])"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression winUsers(
        QStringLiteral("((?:[A-Za-z]:|(?<![A-Za-z0-9._-]))[\\\\/]+)(Users)([\\\\/]+)([^\\\\/\\s\"'<>|]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression posixHomeSeg(
        QStringLiteral("([\\\\/]+)(home)([\\\\/]+)([^\\\\/\"'<>|\\r\\n]+?)(?=[\\\\/])"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression posixHome(QStringLiteral("([\\\\/]+)(home)([\\\\/]+)([^\\\\/\\s\"'<>|]+)"),
                                              QRegularExpression::CaseInsensitiveOption);
    // 代理认证 URL: scheme://user:pass@host 或 scheme://token@host -> scheme://<redacted>@host
    static const QRegularExpression proxyAuth(QStringLiteral("((?:https?|socks5h?|socks4a?)://)([^/\\s@]+)@"),
                                              QRegularExpression::CaseInsensitiveOption);
    // 常见凭据/令牌键（Authorization: Bearer/Basic/Token/Digest/NTLM/Negotiate/ApiKey）
    static const QRegularExpression authHeader(
        QStringLiteral("((?:Authorization|Proxy-Authorization)\\s*[:=]\\s*(?:[A-Za-z][A-Za-z0-9_-]{1,20}\\s+)?)([^\\s\"',;\\r\\n]+)"),
        QRegularExpression::CaseInsensitiveOption);
    // JSON / KV / CLI 凭据：支持双引号/单引号键名、含转义引号与空格的值
    static const QRegularExpression tokenQuotedKv(
        QStringLiteral("([\"']?(?:--)?(?:accessToken|refresh_token|access_token|apikey|api_key|x-api-key|cf_api_key|x-auth-token|password|passwd|secret|client_secret)[\"']?\\s*[:=\\s]+)\"((?:\\\\.|[^\"\\\\])*)\""),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tokenSingleQuotedKv(
        QStringLiteral("([\"']?(?:--)?(?:accessToken|refresh_token|access_token|apikey|api_key|x-api-key|cf_api_key|x-auth-token|password|passwd|secret|client_secret)[\"']?\\s*[:=\\s]+)'((?:\\\\.|[^'\\\\])*)'"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tokenStrictQuotedKv(
        QStringLiteral("([\"']?(?:token|session|session_id|clientToken|user_email|email)[\"']?\\s*[:=]\\s*)\"((?:\\\\.|[^\"\\\\])*)\""),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tokenStrictSingleQuotedKv(
        QStringLiteral("([\"']?(?:token|session|session_id|clientToken|user_email|email)[\"']?\\s*[:=]\\s*)'((?:\\\\.|[^'\\\\])*)'"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tokenKv(
        QStringLiteral("([\"']?(?:--)?(?:accessToken|refresh_token|access_token|apikey|api_key|x-api-key|cf_api_key|x-auth-token|password|passwd|secret|client_secret)[\"']?\\s*[:=\\s]+)([^\\s\"',;&\\]\\}]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression jvmPropSecret(
        QStringLiteral("(-D[^\\s=]*(?:password|passwd|token|secret|apikey|api_key)[^\\s=]*=)([^\\s\"',;]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tokenStrictKv(
        QStringLiteral("([\"']?(?:token|session|session_id|clientToken|user_email|email|key|sig|signature|X-Amz-Signature|X-Amz-Credential|X-Amz-Security-Token)[\"']?\\s*[:=]\\s*)([^\\s\"',;&\\]\\}]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression emailAddr(
        QStringLiteral("\\b[A-Za-z0-9._%+-]{1,64}@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}\\b"));
    static const QRegularExpression cookieHeader(
        QStringLiteral("((?:Set-)?Cookie\\s*:\\s*)([^\\r\\n]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression playerCliFlag(
        QStringLiteral("(--(?:username|uuid|xuid|clientId)(?:\\s+|=))(?:\"((?:\\\\.|[^\"\\\\])*)\"|'((?:\\\\.|[^'\\\\])*)'|([^\\s\"',;&]+))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bareJwt(
        QStringLiteral("\\beyJ[A-Za-z0-9_-]{8,}\\.[A-Za-z0-9_-]{8,}\\.[A-Za-z0-9_-]{8,}\\b"));

    QString masked = path;
    masked.replace(winUsersSeg, QStringLiteral("\\1\\2\\3<user>"));
    masked.replace(winUsers, QStringLiteral("\\1\\2\\3<user>"));
    masked.replace(posixHomeSeg, QStringLiteral("\\1\\2\\3<user>"));
    masked.replace(posixHome, QStringLiteral("\\1\\2\\3<user>"));
    masked.replace(proxyAuth, QStringLiteral("\\1<redacted>@"));
    masked.replace(authHeader, QStringLiteral("\\1<redacted>"));
    masked.replace(cookieHeader, QStringLiteral("\\1<redacted>"));
    masked.replace(tokenQuotedKv, QStringLiteral("\\1\"<redacted>\""));
    masked.replace(tokenSingleQuotedKv, QStringLiteral("\\1'<redacted>'"));
    masked.replace(tokenStrictQuotedKv, QStringLiteral("\\1\"<redacted>\""));
    masked.replace(tokenStrictSingleQuotedKv, QStringLiteral("\\1'<redacted>'"));
    masked.replace(tokenKv, QStringLiteral("\\1<redacted>"));
    masked.replace(tokenStrictKv, QStringLiteral("\\1<redacted>"));
    masked.replace(jvmPropSecret, QStringLiteral("\\1<redacted>"));
    masked.replace(playerCliFlag, QStringLiteral("\\1<redacted>"));
    masked.replace(bareJwt, QStringLiteral("<redacted-jwt>"));
    masked.replace(emailAddr, QStringLiteral("<redacted-email>"));
    return masked;
}

QByteArray sanitizeTextPayload(const QByteArray& raw)
{
    if (raw.isEmpty())
        return raw;
    return maskUserPath(QString::fromUtf8(raw)).toUtf8();
}

/// `instance.cfg` 是 INI，取一个键的原始值就够了（不值得为它拉 INIFile 进来）
QString cfgValue(const QString& text, const QString& key)
{
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(key + QLatin1Char('=')))
            return trimmed.mid(key.size() + 1);
    }
    return {};
}

struct InstanceFacts {
    QString root;
    QString dir;
    QString name;
    QString mcVersion;
    QString loader = QStringLiteral("vanilla");
    bool isMap = false;
    int worlds = 0;
    qint64 playSeconds = -1;
    QString lastExit;
    QString confidence;
};

InstanceFacts readFacts(const QString& root)
{
    InstanceFacts facts;
    facts.root = root;
    facts.dir = QFileInfo(root).fileName();
    facts.name = facts.dir;

    const QString cfg = readText(FS::PathCombine(root, QStringLiteral("instance.cfg")));
    if (!cfg.isEmpty()) {
        const QString name = cfgValue(cfg, QStringLiteral("name"));
        if (!name.isEmpty())
            facts.name = name;
    }

    // 加载器：mmc-pack 的组件列表是权威来源，map.json 只补 vanilla 这种没组件的
    const QString pack = readText(FS::PathCombine(root, QStringLiteral("mmc-pack.json")));
    for (const QJsonValue& value : QJsonDocument::fromJson(pack.toUtf8()).object().value(QStringLiteral("components")).toArray()) {
        const QJsonObject component = value.toObject();
        const QString uid = component.value(QStringLiteral("uid")).toString();
        const QString version = component.value(QStringLiteral("version")).toString();
        if (uid == QLatin1String("net.minecraft"))
            facts.mcVersion = version;
        else if (uid == QLatin1String("net.minecraftforge"))
            facts.loader = QStringLiteral("Forge %1").arg(version);
        else if (uid == QLatin1String("net.neoforged"))
            facts.loader = QStringLiteral("NeoForge %1").arg(version);
        else if (uid == QLatin1String("net.fabricmc.fabric-loader"))
            facts.loader = QStringLiteral("Fabric %1").arg(version);
        else if (uid == QLatin1String("org.quiltmc.quilt-loader"))
            facts.loader = QStringLiteral("Quilt %1").arg(version);
    }

    // 「是不是地图实例」只看 map.json 在不在（与 maps::MapHall.h 同一判据），
    // 解析失败也照收 —— 一份坏掉的 map.json 本身就是证据
    const QString mapPath = FS::PathCombine(root, QStringLiteral("map.json"));
    facts.isMap = QFileInfo(mapPath).isFile();
    if (facts.isMap) {
        const QJsonObject map = QJsonDocument::fromJson(readText(mapPath).toUtf8()).object();
        const QJsonObject version = map.value(QStringLiteral("version")).toObject();
        if (facts.mcVersion.isEmpty())
            facts.mcVersion = version.value(QStringLiteral("mcVersion")).toString();
        facts.confidence = version.value(QStringLiteral("confidence")).toString();
        facts.worlds = map.value(QStringLiteral("worlds")).toArray().size();
        const QJsonObject stats = map.value(QStringLiteral("stats")).toObject();
        facts.playSeconds = static_cast<qint64>(stats.value(QStringLiteral("playSeconds")).toDouble(-1));
        facts.lastExit = stats.value(QStringLiteral("lastExit")).toString();
        const QString loaderType = map.value(QStringLiteral("loader")).toObject().value(QStringLiteral("type")).toString();
        if (facts.loader == QLatin1String("vanilla") && !loaderType.isEmpty())
            facts.loader = loaderType;
    }

    return facts;
}

}  // namespace

QStringList MapDiagnostics::keyLogLines(const QString& logText, int limit)
{
    QStringList hits;
    const QStringList lines = logText.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        for (const QString& token : kKeyLineTokens) {
            if (line.contains(token)) {
                hits.append(line.trimmed());
                break;
            }
        }
    }

    // 只要最后 limit 条：一次出问题的现场永远在尾部，早期的同类行只会淹没它
    if (limit > 0 && hits.size() > limit)
        hits = hits.mid(hits.size() - limit);
    return hits;
}

QString MapDiagnostics::defaultFileName(const QDateTime& now)
{
    return QStringLiteral("Atlas-diag-%1.zip").arg(now.toString(QStringLiteral("yyyyMMdd-HHmmss")));
}

namespace {

void appendEntry(MapDiagnostics::Plan& plan,
                 const QString& zipPath,
                 const QByteArray& data,
                 bool truncated,
                 qint64 sourceBytes,
                 bool noteTruncated)
{
    if (data.isEmpty())
        return;
    MapDiagnostics::Entry entry;
    entry.zipPath = zipPath;
    entry.data = data;
    entry.truncated = truncated;
    entry.sourceBytes = sourceBytes;
    plan.rawBytes += data.size();
    plan.entries.append(entry);
    if (truncated && noteTruncated)
        plan.notes.append(QStringLiteral("%1 只收了尾部（原 %2）").arg(zipPath, humanBytes(sourceBytes)));
}

/// 启动器日志：按修改时间取最新几份
void collectLauncherLogs(const MapDiagnostics::Input& input, MapDiagnostics::Plan& plan)
{
    QList<QFileInfo> logs;
    const QDir logDir(FS::PathCombine(input.dataRoot, QStringLiteral("logs")));
    if (logDir.exists()) {
        logs = logDir.entryInfoList({ QStringLiteral("Atlas-*.log") }, QDir::Files, QDir::Time);
        if (logs.size() > MapDiagnostics::kMaxLogFiles)
            logs = logs.mid(0, MapDiagnostics::kMaxLogFiles);
    } else {
        plan.notes.append(QStringLiteral("没找到 logs/ 目录：%1").arg(logDir.absolutePath()));
    }

    for (const QFileInfo& info : logs) {
        bool truncated = false;
        qint64 sourceBytes = 0;
        const QByteArray data =
            sanitizeTextPayload(readTail(info.absoluteFilePath(), MapDiagnostics::kFileTailBytes, &truncated, &sourceBytes));
        appendEntry(plan, QStringLiteral("logs/") + info.fileName(), data, truncated, sourceBytes, true);
    }
}

struct InstanceCollection {
    QList<InstanceFacts> facts;
    int mapCount = 0;
};

/// 实例清单 + 每个地图实例的 map.json（版本判定证据链的唯一现场）
InstanceCollection collectInstances(const MapDiagnostics::Input& input, MapDiagnostics::Plan& plan)
{
    InstanceCollection out;
    out.facts.reserve(input.instanceRoots.size());
    for (const QString& root : input.instanceRoots)
        out.facts.append(readFacts(root));

    for (const InstanceFacts& facts : out.facts) {
        if (!facts.isMap)
            continue;
        ++out.mapCount;

        bool truncated = false;
        qint64 sourceBytes = 0;
        const QByteArray data = sanitizeTextPayload(
            readTail(FS::PathCombine(facts.root, QStringLiteral("map.json")), MapDiagnostics::kFileTailBytes, &truncated, &sourceBytes));
        // map.json 通常很小，截断说明本身异常；这里不额外加 note，保持原报告的说明列表稳定
        appendEntry(plan, QStringLiteral("instances/%1/map.json").arg(facts.dir), data, truncated, sourceBytes, false);
    }
    return out;
}

/// 焦点实例才是出事的那一个：它的 Agent 日志与配置必须全收
void collectFocusFiles(const MapDiagnostics::Input& input, MapDiagnostics::Plan& plan)
{
    if (input.focusInstanceRoot.isEmpty())
        return;

    const InstanceFacts facts = readFacts(input.focusInstanceRoot);
    const QString base = QStringLiteral("instances/%1/").arg(facts.dir);
    for (const QString& name : { QStringLiteral("agent.log"), QStringLiteral("instance.cfg"), QStringLiteral("mmc-pack.json") }) {
        bool truncated = false;
        qint64 sourceBytes = 0;
        const QByteArray data = sanitizeTextPayload(
            readTail(FS::PathCombine(input.focusInstanceRoot, name), MapDiagnostics::kFileTailBytes, &truncated, &sourceBytes));
        appendEntry(plan, base + name, data, truncated, sourceBytes, true);
    }

    // introskip 的日志不在实例目录里（它在 agents/ 下，名字带版本 key）：
    // 1.20+ 卡在确认页时，这份日志才是现场（整改 T9）。
    const QDir agentsDir(AgentBootstrap::agentsRoot());
    const auto skipLogs = agentsDir.entryInfoList({ QStringLiteral("introskip-*.log") }, QDir::Files, QDir::Time);
    for (const QFileInfo& info : skipLogs.mid(0, 3)) {
        bool truncated = false;
        qint64 sourceBytes = 0;
        const QByteArray data =
            sanitizeTextPayload(readTail(info.absoluteFilePath(), MapDiagnostics::kFileTailBytes, &truncated, &sourceBytes));
        appendEntry(plan, QStringLiteral("agents/%1").arg(info.fileName()), data, truncated, sourceBytes, false);
    }
}

/// report.txt：一次快照，读这个就不用再翻别的
QString buildReport(const MapDiagnostics::Input& input, const MapDiagnostics::Plan& plan, const InstanceCollection& instances)
{
    QString report;
    QTextStream out(&report);
    out << "Atlas 诊断包\n";
    out << "生成时间(UTC): " << QDateTime::currentDateTimeUtc().toString(Qt::ISODate) << "\n";
    out << "启动器版本: " << (input.launcherVersion.isEmpty() ? QStringLiteral("unknown") : input.launcherVersion) << "\n";
    out << "Qt: 编译 " << QLatin1String(QT_VERSION_STR) << " / 运行 " << QLatin1String(qVersion()) << "\n";
    out << "系统: " << QSysInfo::prettyProductName() << " / " << QSysInfo::currentCpuArchitecture() << "\n";
    out << "数据根: " << maskUserPath(input.dataRoot) << "\n";
    if (!input.extraNotes.isEmpty()) {
        out << "\n== 调用方上下文 ==\n";
        for (const QString& line : input.extraNotes.split(QLatin1Char('\n')))
            out << "  " << maskUserPath(line) << "\n";
    }

    out << "\n== 实例（" << input.instanceRoots.size() << " 个目录，其中地图实例 " << instances.mapCount << " 个）==\n";
    for (const InstanceFacts& facts : instances.facts) {
        out << "- " << maskUserPath(facts.dir) << " ｜ " << maskUserPath(facts.name) << " ｜ " << (facts.isMap ? "地图" : "普通") << " ｜ "
            << (facts.mcVersion.isEmpty() ? QStringLiteral("版本未知") : facts.mcVersion) << " ｜ " << facts.loader;
        if (facts.isMap) {
            out << " ｜ " << facts.worlds << " 个存档";
            if (!facts.confidence.isEmpty())
                out << " ｜ 置信度 " << facts.confidence;
            if (facts.playSeconds >= 0)
                out << " ｜ 游玩 " << humanDuration(facts.playSeconds);
            if (!facts.lastExit.isEmpty())
                out << " ｜ 上次退出 " << facts.lastExit;
        }
        out << "\n";
    }

    out << "\n== Java ==\n";
    if (input.javaSummary.isEmpty())
        out << "（未采集）\n";
    else
        out << maskUserPath(input.javaSummary.trimmed()) << "\n";

    out << "\n== 关键日志行 ==\n";
    QString newestLogName;
    QString newestLogText;
    for (const MapDiagnostics::Entry& entry : plan.entries) {
        if (entry.zipPath.startsWith(QLatin1String("logs/"))) {
            newestLogName = entry.zipPath;
            newestLogText = QString::fromUtf8(entry.data);
            break;  // 第 0 份就是最新的（entryInfoList 已按 mtime 倒序）
        }
    }
    if (newestLogText.isEmpty()) {
        out << "（没有日志）\n";
    } else {
        out << "来自 " << newestLogName << "（最多 " << MapDiagnostics::kMaxKeyLines << " 行）\n";
        const QStringList lines = MapDiagnostics::keyLogLines(newestLogText);
        if (lines.isEmpty())
            out << "（没有匹配的关键行）\n";
        for (const QString& line : lines)
            out << maskUserPath(line) << "\n";
    }

    out << "\n== 包内文件 ==\n";
    out << "report.txt ｜ 见下\n";
    for (const MapDiagnostics::Entry& entry : plan.entries) {
        out << entry.zipPath << " ｜ " << humanBytes(entry.data.size());
        if (entry.truncated)
            out << "（原 " << humanBytes(entry.sourceBytes) << "，已截断）";
        out << "\n";
    }

    out << "\n== 说明 ==\n";
    out << "本包不含账号（accounts.json）、启动器配置（atlas.cfg）与任何游戏内容。\n";
    out << "数据根路径里的用户名已替换成 <user>（诊断包常被贴到公开 issue 上）。\n";
    if (plan.notes.isEmpty())
        out << "没有需要说明的截断或缺项。\n";
    // notes 里也会带绝对路径（"没找到 logs/ 目录：C:/Users/…"、"X 只收了尾部（原 …）"），
    // 界面上给玩家看不需要脱敏，落进 report.txt 就必须脱敏 —— 所以在这层过滤
    for (const QString& note : plan.notes)
        out << "- " << maskUserPath(note) << "\n";
    out.flush();
    return report;
}

void prependReport(MapDiagnostics::Plan& plan, const QString& report)
{
    MapDiagnostics::Entry reportEntry;
    reportEntry.zipPath = QStringLiteral("report.txt");
    reportEntry.data = report.toUtf8();
    reportEntry.sourceBytes = reportEntry.data.size();
    plan.rawBytes += reportEntry.data.size();
    plan.entries.prepend(reportEntry);
}

}  // namespace

MapDiagnostics::Plan MapDiagnostics::plan(const Input& input)
{
    Plan plan;
    collectLauncherLogs(input, plan);
    const auto instances = collectInstances(input, plan);
    collectFocusFiles(input, plan);
    prependReport(plan, buildReport(input, plan, instances));
    return plan;
}

Result<int> MapDiagnostics::write(const Plan& plan, const QString& outPath)
{
    if (plan.entries.isEmpty())
        return std::unexpected{ QStringLiteral("诊断包是空的：没有可收集的文件") };

    const QFileInfo target(outPath);
    if (!QDir().mkpath(target.absolutePath()))
        return std::unexpected{ QStringLiteral("无法创建目录：%1").arg(target.absolutePath()) };

    MMCZip::ArchiveWriter zip(outPath);
    if (const auto opened = zip.open(); !opened) {
        FS::deletePath(outPath);
        return std::unexpected{ opened.error() };
    }

    int written = 0;
    for (const Entry& entry : plan.entries) {
        if (const auto added = zip.addFile(entry.zipPath, entry.data); !added) {
            const QString error = added.error();
            // 先关再删：Windows 上打开着的文件删不掉，残包比没有更糟。
            // close() 是 [[nodiscard]]，但这里的结果没意义 —— 文件马上就要删掉，
            // 它"关失败"只说明连收尾都没成功，错误原因用上面那条更准。
            (void)zip.close();
            FS::deletePath(outPath);
            return std::unexpected{ QStringLiteral("写入 %1 失败：%2").arg(entry.zipPath, error) };
        }
        ++written;
    }

    if (const auto closed = zip.close(); !closed) {
        FS::deletePath(outPath);
        return std::unexpected{ closed.error() };
    }

    return written;
}

}  // namespace maps
