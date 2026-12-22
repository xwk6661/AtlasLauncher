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
#include "AgentBootstrap.h"

#include <QDebug>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

#include "Commandline.h"
#include "FileSystem.h"
#include "launch/LaunchTask.h"
#include "launch/LogModel.h"
#include "minecraft/MinecraftInstance.h"
#include "settings/SettingsObject.h"

// 只为了 GetShortPathNameW：老版 JVM 解析不了 -javaagent 里的中文路径（整改 T9）。
//
// **必须放在项目头之后**：`winnt.h` 会把 `OPTIONAL` 之类定义成空宏，而
// `modplatform/ModIndex.h` 的枚举里正好有个 `OPTIONAL` —— 放在前面会把那个头炸掉。
// T12（抽离 Windows 平台层）落地时，这个调用要一起搬进 `launcher/maps/platform/`。
#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// 静态库里的 qrc 不会自动注册（与 maps.qrc 同理）。
// Q_INIT_RESOURCE 必须在全局作用域展开，否则会声明成 maps::qInitResources_agents。
static void ensureAgentsResources()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    Q_INIT_RESOURCE(agents);
}

namespace maps {
namespace {

/// Agent 打在日志里的标记前缀
constexpr const char* AGENT_MARKER = "[mcml-agent]";

/// 应用启动时注入的释放根（空 = 还没注入，走 AppData 回落）
QString& agentsRootOverride()
{
    static QString root;
    return root;
}

QString dataRoot()
{
    const QString& injected = agentsRootOverride();
    if (!injected.isEmpty())
        return injected;
    // 无头单测 / 老版本：没有 Application 上下文，只能落 AppData
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return FS::PathCombine(path, "agents");
}

/**
 * 老版 JVM 的 `-javaagent:<path>=<args>` 解析不吃非 ASCII 与 `=`/`,`。
 *
 * Windows 上优先换成 8.3 短路径（`GetShortPathNameW`）：短名一定是 ASCII 且不含
 * 分隔符歧义。卷上关了 8.3（`fsutil 8dot3name query` 为 2）时转换失败，
 * 这时保留原路径并在日志里说清楚 —— 不静默失败，排障才知道该看哪儿。
 */
QString agentPathForJvm(const QString& path)
{
#ifdef Q_OS_WIN
    const bool needsShort = std::any_of(path.begin(), path.end(), [](QChar c) {
        return c.unicode() > 127 || c == QLatin1Char('=') || c == QLatin1Char(',');
    });
    if (!needsShort)
        return path;

    constexpr int kBufferChars = MAX_PATH * 2;
    const QString native = QDir::toNativeSeparators(path);
    wchar_t shortBuffer[kBufferChars] = {};
    const DWORD written = GetShortPathNameW(reinterpret_cast<const wchar_t*>(native.utf16()), shortBuffer,
                                            static_cast<DWORD>(kBufferChars));
    if (written > 0 && written < static_cast<DWORD>(kBufferChars)) {
        const QString shortPath = QString::fromWCharArray(shortBuffer, static_cast<int>(written));
        qInfo().noquote() << "Agent: javaagent path has non-ASCII characters, using 8.3 short path:" << shortPath;
        return shortPath;
    }
    // 8.3 短名被禁用时，若目标是 JAR 文件，尝试复制到纯 ASCII 的公共目录（如 %ProgramData%\AtlasLaunchergents）
    // 以彻底规避 Java 8 `-javaagent:` 遇到中文路径直接崩溃的问题。
    const QFileInfo fi(path);
    if (fi.isFile() && fi.suffix().compare(QLatin1String("jar"), Qt::CaseInsensitive) == 0) {
        auto isPureAsciiSafe = [](const QString& s) {
            return !s.isEmpty() && std::none_of(s.begin(), s.end(), [](QChar c) {
                return c.unicode() > 127 || c == QLatin1Char('=') || c == QLatin1Char(',');
            });
        };
        const QStringList candidates = {
            FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), QStringLiteral("AtlasLauncher/agents")),
            FS::PathCombine(QDir::tempPath(), QStringLiteral("AtlasLauncher/agents")),
        };
        for (const QString& dirPath : candidates) {
            if (!isPureAsciiSafe(dirPath))
                continue;
            if (!FS::ensureFolderPathExists(dirPath))
                continue;
            const QString asciiTarget = FS::PathCombine(dirPath, fi.fileName());
            if (!isPureAsciiSafe(asciiTarget))
                continue;
            QFile src(path);
            if (!src.open(QIODevice::ReadOnly))
                break;
            const QByteArray bytes = src.readAll();
            bool upToDate = false;
            if (QFile::exists(asciiTarget)) {
                QFile dst(asciiTarget);
                if (dst.open(QIODevice::ReadOnly) && dst.readAll() == bytes)
                    upToDate = true;
            }
            if (!upToDate) {
                QSaveFile out(asciiTarget);
                if (out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(bytes) == bytes.size() && out.commit())
                    upToDate = true;
            }
            if (upToDate) {
                const QString nativeAscii = QDir::toNativeSeparators(asciiTarget);
                qInfo().noquote() << "Agent: 8.3 short name unavailable, copied agent JAR to ASCII fallback path:" << nativeAscii;
                return nativeAscii;
            }
        }
    }
    qWarning().noquote() << "Agent: javaagent path has non-ASCII characters and 8.3 short names are unavailable"
                         << "(check `fsutil 8dot3name query`) - passing the long path; an old JVM may fail to parse it:"
                         << native;
    return native;
#else
    return path;
#endif
}

QString jvmSafeFilePath(const QString& filePath)
{
    const QFileInfo fi(filePath);
    const QString parentShort = agentPathForJvm(fi.absolutePath());
    const QString candidate = QDir::toNativeSeparators(QDir(parentShort).filePath(fi.fileName()));
#ifdef Q_OS_WIN
    auto isPureAsciiSafe = [](const QString& s) {
        return !s.isEmpty() && std::none_of(s.begin(), s.end(), [](QChar c) {
            return c.unicode() > 127 || c == QLatin1Char('=') || c == QLatin1Char(',');
        });
    };
    if (!isPureAsciiSafe(candidate)) {
        const QString pathHash = QString::fromLatin1(
            QCryptographicHash::hash(fi.absoluteFilePath().toUtf8(), QCryptographicHash::Sha256).toHex().left(12));
        const QString base = fi.completeBaseName();
        const QString ext = fi.suffix();
        const QString isolatedName = ext.isEmpty() ? QStringLiteral("%1-%2").arg(base, pathHash)
                                                   : QStringLiteral("%1-%2.%3").arg(base, pathHash, ext);
        const QStringList logDirs = {
            FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), QStringLiteral("AtlasLauncher/agent-logs")),
            FS::PathCombine(QDir::tempPath(), QStringLiteral("AtlasLauncher/agent-logs")),
        };
        for (const QString& dirPath : logDirs) {
            if (!isPureAsciiSafe(dirPath) || !FS::ensureFolderPathExists(dirPath))
                continue;
            const QString asciiFile = QDir::toNativeSeparators(QDir(dirPath).filePath(isolatedName));
            if (isPureAsciiSafe(asciiFile)) {
                qInfo().noquote() << "Agent: 8.3 short name unavailable for log path, using ASCII fallback:" << asciiFile;
                return asciiFile;
            }
        }
    }
#endif
    return candidate;
}

QString jarTargetPath()
{
    return FS::PathCombine(dataRoot(), "quickboot.jar");
}

QString introSkipJarTargetPath()
{
    return FS::PathCombine(dataRoot(), "introskip.jar");
}

/// 把随包的 jar 释放到数据目录（-javaagent 只认真实文件，读不了 qrc）。
/// 返回实际可用的目标路径；若默认文件正被旧游戏进程锁定且内容已过期，改为写入带哈希后缀的新文件，避免版本错配。
QString copyBundledJar(const QString& resource, const QString& target)
{
    QFile bundled(resource);
    if (!bundled.exists())
        return {};

    if (!FS::ensureFolderPathExists(dataRoot()))
        return {};
    if (!bundled.open(QIODevice::ReadOnly))
        return {};

    const QByteArray bundledBytes = bundled.readAll();
    if (QFile::exists(target)) {
        QFile existing(target);
        if (existing.open(QIODevice::ReadOnly) && existing.readAll() == bundledBytes)
            return target;
    }

    QSaveFile out(target);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(bundledBytes) == bundledBytes.size() && out.commit())
        return target;

    // 默认路径被旧游戏进程锁定时，写入带内容哈希后缀的同级 JAR，确保新启动实例拿到与当前启动器匹配的字节码
    const QFileInfo fi(target);
    const QString hashPrefix = QString::fromLatin1(QCryptographicHash::hash(bundledBytes, QCryptographicHash::Sha256).toHex().left(8));
    const QString versionedTarget = FS::PathCombine(fi.absolutePath(), QStringLiteral("%1-%2.jar").arg(fi.completeBaseName(), hashPrefix));
    if (QFile::exists(versionedTarget)) {
        QFile existing(versionedTarget);
        if (existing.open(QIODevice::ReadOnly) && existing.readAll() == bundledBytes)
            return versionedTarget;
    }
    QSaveFile altOut(versionedTarget);
    if (altOut.open(QIODevice::WriteOnly | QIODevice::Truncate) && altOut.write(bundledBytes) == bundledBytes.size() && altOut.commit()) {
        qInfo() << "AgentBootstrap: target jar locked, using versioned copy:" << versionedTarget;
        return versionedTarget;
    }

    if (QFile::exists(target)) {
        QFile fallback(target);
        if (fallback.open(QIODevice::ReadOnly) && fallback.size() > 0) {
            qWarning() << "AgentBootstrap: target jar is locked and versioned copy failed, reusing existing file:" << target;
            return target;
        }
    }
    return {};
}

QString ensureAgentJar()
{
    return copyBundledJar(QStringLiteral(":/agents/quickboot.jar"), jarTargetPath());
}

QString ensureIntroSkipJar()
{
    return copyBundledJar(QStringLiteral(":/agents/introskip.jar"), introSkipJarTargetPath());
}

QString dotted(const QString& internalName)
{
    QString out = internalName;
    out.replace(QLatin1Char('/'), QLatin1Char('.'));
    return out;
}

}  // namespace

void AgentBootstrap::setAgentsRoot(const QString& root)
{
    agentsRootOverride() = root;
}

QString AgentBootstrap::agentsRoot()
{
    return dataRoot();
}

bool AgentBootstrap::hasAgentJar()
{
    ensureAgentsResources();
    return QFile::exists(jarTargetPath()) || QFile::exists(QStringLiteral(":/agents/quickboot.jar"));
}

QString AgentBootstrap::resolvedAgentLogPath(const QString& instanceRoot)
{
    return jvmSafeFilePath(FS::PathCombine(instanceRoot, QStringLiteral("agent.log")));
}

QString AgentBootstrap::agentJarPath()
{
    return jarTargetPath();
}

bool AgentBootstrap::hasIntroSkipJar()
{
    ensureAgentsResources();
    return QFile::exists(introSkipJarTargetPath()) || QFile::exists(QStringLiteral(":/agents/introskip.jar"));
}

QString AgentBootstrap::introSkipJarPath()
{
    return introSkipJarTargetPath();
}

std::optional<IntroSkipRule> AgentBootstrap::introSkipRule(const QString& mcVersion, QString* error)
{
    ensureAgentsResources();
    if (mcVersion.isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("版本号为空");
        return std::nullopt;
    }

    QFile file(QStringLiteral(":/agents/introskip.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr)
            *error = QStringLiteral("随包缺少 introskip.json");
        return std::nullopt;
    }

    QJsonParseError parseError{};
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error != nullptr)
            *error = QStringLiteral("introskip.json 不是合法 JSON：%1").arg(parseError.errorString());
        return std::nullopt;
    }

    const auto item = document.object().value(QStringLiteral("versions")).toObject().value(mcVersion).toObject();
    IntroSkipRule rule;
    rule.className = item.value(QStringLiteral("class")).toString();
    rule.method = item.value(QStringLiteral("method")).toString();
    rule.descriptor = item.value(QStringLiteral("desc")).toString();
    rule.loadLevelSlot = item.value(QStringLiteral("index")).toInt(3);
    rule.defer = item.value(QStringLiteral("defer")).toBool(false);
    if (rule.className.isEmpty() || rule.method.isEmpty() || rule.descriptor.isEmpty()) {
        // MC 26.x+ 起官方不再混淆，直接回落到明文 Mojang 类名；未命中时 Agent 自动无侵入跳过
        bool okMajor = false;
        const int major = mcVersion.section(QLatin1Char('.'), 0, 0).toInt(&okMajor);
        if (okMajor && major >= 26) {
            rule.className = QStringLiteral("net/minecraft/client/gui/screens/worldselection/WorldOpenFlows");
            rule.method = QStringLiteral("askForBackup");
            rule.descriptor = QStringLiteral(
                "(Lnet/minecraft/world/level/storage/LevelStorageSource$LevelStorageAccess;ZLjava/lang/Runnable;Ljava/lang/Runnable;)V");
            rule.loadLevelSlot = 3;
            rule.defer = false;
            return rule;
        }
        if (error != nullptr)
            *error = QStringLiteral("%1 没有「实验性设置确认页」的签名（只影响少点一次，不影响进图）").arg(mcVersion);
        return std::nullopt;
    }
    return rule;
}

bool AgentBootstrap::hasSymbols(const QString& mcVersion)
{
    ensureAgentsResources();
    if (mcVersion.isEmpty())
        return false;
    return QFile::exists(QStringLiteral(":/agents/symbols/%1.json").arg(mcVersion));
}

std::optional<AgentSymbolTable> AgentBootstrap::loadSymbols(const QString& mcVersion, QString* error)
{
    ensureAgentsResources();
    const QString path = QStringLiteral(":/agents/symbols/%1.json").arg(mcVersion);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr)
            *error = QStringLiteral("没有 %1 的符号表").arg(mcVersion);
        return std::nullopt;
    }

    QJsonParseError parseError{};
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error != nullptr)
            *error = QStringLiteral("符号表不是合法 JSON：%1").arg(parseError.errorString());
        return std::nullopt;
    }

    const auto root = document.object();
    AgentSymbolTable table;
    // AIO 生成的表用 mcVersion，早期版本用 version —— 两个都认
    const QString versionKey = root.contains(QStringLiteral("mcVersion")) ? QStringLiteral("mcVersion")
                                                                          : QStringLiteral("version");
    table.version = root.value(versionKey).toString(mcVersion);

    const auto classes = root.value(QStringLiteral("classes")).toObject();
    for (auto it = classes.constBegin(); it != classes.constEnd(); ++it) {
        const auto item = it.value().toObject();
        AgentClassSlot slot;
        slot.obf = item.value(QStringLiteral("obf")).toString();
        slot.name = item.value(QStringLiteral("name")).toString();
        if (!slot.obf.isEmpty())
            table.classes.insert(it.key(), slot);
    }

    const auto methods = root.value(QStringLiteral("methods")).toObject();
    for (auto it = methods.constBegin(); it != methods.constEnd(); ++it) {
        const auto item = it.value().toObject();
        AgentMethodSlot slot;
        slot.owner = item.value(QStringLiteral("owner")).toString();
        slot.name = item.value(QStringLiteral("name")).toString();
        slot.descriptor = item.value(QStringLiteral("descriptor")).toString();
        if (!slot.name.isEmpty() && !slot.descriptor.isEmpty())
            table.methods.insert(it.key(), slot);
    }

    if (table.isEmpty()) {
        if (error != nullptr)
            *error = QStringLiteral("符号表缺少 classes/methods");
        return std::nullopt;
    }
    return table;
}

AgentBootstrap::ArgsResult AgentBootstrap::buildAgentArgs(const AgentSymbolTable& table, const AgentOptions& options)
{
    ArgsResult result;

    // 必需槽位。setLevel 不在必需项里：1.7.10/1.12 解析不出来，但进图与玩家自己退出都不需要它
    static const QStringList requiredClasses{ QStringLiteral("menuClass"), QStringLiteral("minecraft") };
    static const QStringList requiredMethods{ QStringLiteral("menuInit"), QStringLiteral("enterWorld"),
                                              QStringLiteral("setScreen"), QStringLiteral("saveAllWorlds") };

    for (const auto& slot : requiredClasses) {
        if (!table.classes.contains(slot))
            result.missing.append(slot);
    }
    for (const auto& slot : requiredMethods) {
        if (!table.methods.contains(slot))
            result.missing.append(slot);
    }
    if (!result.missing.isEmpty()) {
        result.skipReason = QStringLiteral("符号表缺少槽位：%1").arg(result.missing.join(QStringLiteral(", ")));
        return result;
    }

    const auto menu = table.classes.value(QStringLiteral("menuClass"));
    const auto minecraft = table.classes.value(QStringLiteral("minecraft"));
    const auto menuInit = table.methods.value(QStringLiteral("menuInit"));
    const auto enter = table.methods.value(QStringLiteral("enterWorld"));
    const auto setScreen = table.methods.value(QStringLiteral("setScreen"));
    const auto save = table.methods.value(QStringLiteral("saveAllWorlds"));

    auto escapeAgentValue = [](QString v) -> QString {
        v.replace(QLatin1Char('%'), QStringLiteral("%25"));
        v.replace(QLatin1Char(','), QStringLiteral("%2C"));
        v.replace(QLatin1Char('='), QStringLiteral("%3D"));
        v.remove(QLatin1Char('\r'));
        v.remove(QLatin1Char('\n'));
        return v;
    };

    QStringList parts;
    parts << QStringLiteral("world=%1").arg(escapeAgentValue(options.worldFolder));
    parts << QStringLiteral("menu=%1").arg(dotted(menu.obf));
    parts << QStringLiteral("menuMethod=%1").arg(menuInit.name);
    parts << QStringLiteral("menuDesc=%1").arg(menuInit.descriptor);
    parts << QStringLiteral("mc=%1").arg(dotted(minecraft.obf));
    parts << QStringLiteral("launch=%1").arg(enter.name);
    parts << QStringLiteral("enterDesc=%1").arg(enter.descriptor);
    parts << QStringLiteral("displayGui=%1").arg(setScreen.name);
    parts << QStringLiteral("saveClass=%1").arg(save.owner);
    parts << QStringLiteral("saveMethod=%1").arg(save.name);
    parts << QStringLiteral("saveDesc=%1").arg(save.descriptor);
    parts << QStringLiteral("enterDelay=%1").arg(std::clamp(options.enterDelay, 0, 60));
    parts << QStringLiteral("safeExit=1");
    // 与 AIO 的差别（docs/atlas 决策表）：让 JVM 在确认落盘后自己退出。
    // 启动器侧只有「进程退出」概念，没有「落盘完成」，宿主 kill 的时机只能靠猜。
    parts << QStringLiteral("haltOnSafe=%1").arg(options.closeOnQuit ? 1 : 0);
    // 关掉「自动进图」时仍然注入（落盘判定要用），只是不替玩家进存档
    if (!options.autoEnter)
        parts << QStringLiteral("autoEnter=0");

    const auto setLevel = table.methods.value(QStringLiteral("setLevel"));
    result.canRequestQuit = !setLevel.name.isEmpty();
    if (result.canRequestQuit) {
        parts << QStringLiteral("loadWorld=%1").arg(setLevel.name);
        parts << QStringLiteral("loadWorldDesc=%1").arg(setLevel.descriptor);
    }

    const auto stop = table.methods.value(QStringLiteral("stopServer"));
    if (!stop.name.isEmpty()) {
        parts << QStringLiteral("stopClass=%1").arg(stop.owner);
        parts << QStringLiteral("stopMethod=%1").arg(stop.name);
        parts << QStringLiteral("stopDesc=%1").arg(stop.descriptor);
    }

    if (!options.agentLogPath.isEmpty()) {
        parts << QStringLiteral("log=%1").arg(escapeAgentValue(jvmSafeFilePath(options.agentLogPath)));
    }

    if (!options.quitSignalPath.isEmpty() && result.canRequestQuit) {
        parts << QStringLiteral("quitSignal=%1").arg(escapeAgentValue(jvmSafeFilePath(options.quitSignalPath)));
        parts << QStringLiteral("quitSignalTimeout=86400000");
    }

    // 1.19+ 的进图通道。两个值都来自 introskip 表（同一个类就是 WorldOpenFlows），
    // Agent 那边按描述符查方法，查不到就退回 1.7~1.16 的旧扫描 —— 不会比现在更差。
    if (!options.flowsClass.isEmpty() && !options.flowsProbeDesc.isEmpty()) {
        parts << QStringLiteral("flows=%1").arg(options.flowsClass);
        parts << QStringLiteral("flowsProbe=%1").arg(options.flowsProbeDesc);
    }

    result.args = parts.join(QLatin1Char(','));
    return result;
}

namespace {

constexpr const char* MAP_AGENT_PROPERTY = "mapsJavaAgents";

QString agentArgument(const QString& jarPath, const QString& agentArgs)
{
    // 老版 JVM（尤其 Java 8）对 -javaagent 里的非 ASCII 与 `=`/`,` 有解析缺陷，
    // 中文/空格便携目录必须走 8.3 短路径（整改 T9）。
    const QString jar = agentPathForJvm(jarPath);
    return agentArgs.isEmpty() ? QStringLiteral("-javaagent:%1").arg(jar)
                               : QStringLiteral("-javaagent:%1=%2").arg(jar, agentArgs);
}

/// 换掉同一个 jar 的旧条目，再放新的。
/// 直接作为 argv 元素交给 JVM：不经 JvmArgs 的字符串拼接与二次切分，也不用引号来回转义。
bool matchesAgentJarPrefix(const QString& arg, const QString& jarPath)
{
    const QString jvmPrefix = QStringLiteral("-javaagent:%1=").arg(agentPathForJvm(jarPath));
    const QString nativePrefix = QStringLiteral("-javaagent:%1=").arg(QDir::toNativeSeparators(jarPath));
    const QString rawPrefix = QStringLiteral("-javaagent:%1=").arg(jarPath);
    if (arg.startsWith(jvmPrefix, Qt::CaseInsensitive) || arg.startsWith(nativePrefix, Qt::CaseInsensitive) ||
        arg.startsWith(rawPrefix, Qt::CaseInsensitive))
        return true;

    // 兼容锁文件时生成的带哈希后缀副本（如 quickboot-a1b2c3d4.jar）或 ASCII 回落副本
    if (arg.startsWith(QLatin1String("-javaagent:"), Qt::CaseInsensitive)) {
        const int eq = arg.indexOf(QLatin1Char('='));
        if (eq > 11) {
            const QString argFile = QFileInfo(arg.mid(11, eq - 11)).fileName();
            const QString stem = QFileInfo(jarPath).completeBaseName();
            if (!stem.isEmpty() && (argFile.compare(stem + QLatin1String(".jar"), Qt::CaseInsensitive) == 0 ||
                                    (argFile.startsWith(stem + QLatin1Char('-'), Qt::CaseInsensitive) &&
                                     argFile.endsWith(QLatin1String(".jar"), Qt::CaseInsensitive))))
                return true;
        }
    }
    return false;
}

void setMapAgent(MinecraftInstance* instance, const QString& jarPath, const QString& agentArgs)
{
    QStringList agents = instance->property(MAP_AGENT_PROPERTY).toStringList();
    for (int i = agents.size() - 1; i >= 0; --i) {
        if (matchesAgentJarPrefix(agents.at(i), jarPath))
            agents.removeAt(i);
    }
    agents.append(agentArgument(jarPath, agentArgs));
    instance->setProperty(MAP_AGENT_PROPERTY, agents);
}

}  // namespace

Result<> AgentBootstrap::injectAgent(MinecraftInstance* instance, const QString& agentArgs)
{
    if (instance == nullptr)
        return std::unexpected{ QStringLiteral("实例为空，无法注入 Agent") };
    if (agentArgs.isEmpty())
        return std::unexpected{ QStringLiteral("Agent 参数为空") };
    const QString jarPath = ensureAgentJar();
    if (jarPath.isEmpty())
        return std::unexpected{ QStringLiteral("找不到 Agent jar（resources/agents/quickboot.jar）") };

    setMapAgent(instance, jarPath, agentArgs);
    return {};
}

Result<> AgentBootstrap::injectIntroSkip(MinecraftInstance* instance, const IntroSkipRule& rule, const QString& logPath,
                                         const QString& worldDir)
{
    if (instance == nullptr)
        return std::unexpected{ QStringLiteral("实例为空，无法注入 Agent") };
    const QString introJarPath = ensureIntroSkipJar();
    if (introJarPath.isEmpty())
        return std::unexpected{ QStringLiteral("找不到 introskip.jar（resources/agents/introskip.jar）") };

    auto escapeValue = [](QString v) -> QString {
        v.replace(QLatin1Char('%'), QStringLiteral("%25"));
        v.replace(QLatin1Char(','), QStringLiteral("%2C"));
        v.replace(QLatin1Char('='), QStringLiteral("%3D"));
        v.remove(QLatin1Char('\r'));
        v.remove(QLatin1Char('\n'));
        return v;
    };
    QString args = QStringLiteral("cls=%1,method=%2,desc=%3,index=%4")
                       .arg(escapeValue(rule.className), escapeValue(rule.method), escapeValue(rule.descriptor))
                       .arg(rule.loadLevelSlot);
    if (rule.defer)
        args += QStringLiteral(",defer=1");
    if (!logPath.isEmpty())
        args += QStringLiteral(",log=%1").arg(escapeValue(jvmSafeFilePath(logPath)));
    if (!worldDir.isEmpty())
        args += QStringLiteral(",worldDir=%1").arg(escapeValue(jvmSafeFilePath(worldDir)));

    setMapAgent(instance, introJarPath, args);
    return {};
}

Result<> AgentBootstrap::clearIntroSkip(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return {};

    const QString targetJar = introSkipJarTargetPath();
    QStringList agents = instance->property(MAP_AGENT_PROPERTY).toStringList();
    const int before = agents.size();
    for (int i = agents.size() - 1; i >= 0; --i) {
        if (matchesAgentJarPrefix(agents.at(i), targetJar))
            agents.removeAt(i);
    }
    if (agents.size() != before)
        instance->setProperty(MAP_AGENT_PROPERTY, agents);
    return {};
}

QString AgentBootstrap::introSkipLogPath(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return {};
    // 用实例 id 的确定性 SHA-256 前缀做文件名：避免 Qt6 随机种子 qHash 每次启动生成不同日志名
    const QByteArray digest = QCryptographicHash::hash(instance->id().toUtf8(), QCryptographicHash::Sha256).toHex();
    const QString key = QString::fromLatin1(digest.left(12));
    return FS::PathCombine(dataRoot(), QStringLiteral("introskip-%1.log").arg(key));
}

QStringList AgentBootstrap::mapAgents(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return {};
    return instance->property(MAP_AGENT_PROPERTY).toStringList();
}

void AgentBootstrap::clearMapAgents(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return;
    instance->setProperty(MAP_AGENT_PROPERTY, QStringList());
}

AgentBootstrap::Event AgentBootstrap::parseEvent(const QString& line, int* saveSequence)
{
    if (line.contains(QLatin1String("[CHAT]")))
        return Event::Unknown;
    static const QRegularExpression markerRe(QStringLiteral("(?:^|\\[STDOUT\\]:\\s*)\\[mcml-agent\\]"));
    if (!markerRe.match(line.trimmed()).hasMatch())
        return Event::Unknown;

    if (line.contains(QLatin1String("EXIT_SAFE")))
        return Event::ExitSafe;
    if (line.contains(QLatin1String("EXIT_UNSAFE_TIMEOUT")))
        return Event::ExitUnsafeTimeout;
    if (line.contains(QLatin1String("ENTER_WORLD_OK")))
        return Event::EnteredWorld;
    if (line.contains(QLatin1String("MENU_2_SEEN")))
        return Event::Menu2Seen;
    if (line.contains(QLatin1String("SAVE_DONE_FALSE")))
        return Event::Unknown;
    if (line.contains(QLatin1String("SAVE_DONE"))) {
        static const QRegularExpression sequence(QStringLiteral("SAVE_DONE #(\\d+)"));
        if (saveSequence != nullptr) {
            const auto match = sequence.match(line);
            *saveSequence = match.hasMatch() ? match.captured(1).toInt() : 0;
        }
        return Event::SaveDone;
    }
    return Event::Unknown;
}

AgentBootstrap::AgentBootstrap(QObject* parent) : QObject(parent) {}

void AgentBootstrap::attach(LaunchTask* task)
{
    if (task == nullptr)
        return;

    auto model = task->getLogModel();
    if (!model)
        return;

    m_context = task;
    // 逐行扫新增的日志：不解析游戏日志格式，只认 Agent 自己的标记
    connect(model.get(), &QAbstractItemModel::rowsInserted, this, [this, model](const QModelIndex&, int first, int last) {
        for (int row = first; row <= last; ++row) {
            const QString line = model->data(model->index(row, 0), Qt::DisplayRole).toString();
            int sequence = 0;
            switch (parseEvent(line, &sequence)) {
                case Event::EnteredWorld:
                    emit enteredWorld();
                    break;
                case Event::SaveDone:
                    emit saveCompleted(sequence);
                    break;
                case Event::Menu2Seen:
                    emit menuSeenAgain();
                    break;
                case Event::ExitSafe:
                    emit exitSafe();
                    break;
                case Event::ExitUnsafeTimeout:
                    emit exitUnsafeTimeout();
                    break;
                case Event::Unknown:
                    break;
            }
        }
    });
}

}  // namespace maps
