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
#include "MapQuitWatcher.h"

#include <QDebug>
#include <QRegularExpression>
#include <QTimer>

#include "Application.h"
#include "BaseInstance.h"
#include "launch/LaunchTask.h"
#include "minecraft/MinecraftInstance.h"
#include "settings/SettingsObject.h"

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_UNIX)
#include <csignal>
#endif

namespace maps {
namespace {

/// 玩家离开存档（集成服务端开始收摊）—— 这一行在 1.20+ 的日志里一定会出现
constexpr const char* LEAVE_WORLD_MARKER = "Stopping singleplayer server as player logged out";
/// 区块全部落盘。不同版本类名变过（ThreadedAnvilChunkStorage → ChunkStorage），只认后半句
constexpr const char* SAVED_MARKER = "All dimensions are saved";
/// 等不到落盘标记时的静默兜底超时（30 秒；期间若有存档活动日志会自动顺延）
constexpr int ARM_IDLE_TIMEOUT_MS = 30000;
/// 兜底等待总上限（120 秒），防止服务端彻底卡死时无限期挂起
constexpr int ARM_MAX_WAIT_MS = 120000;
/// 决定要关之后给日志/自动存档留的余量
constexpr int FIRE_DELAY_MS = 700;
/// 发了 WM_CLOSE / SIGTERM 还赖着不走，就强制结束
constexpr int FORCE_KILL_MS = 25000;

bool isChatLogLine(const QString& line)
{
    return line.contains(QLatin1String("[CHAT]"));
}

#ifdef Q_OS_WIN
int closeWindowsOfPid(qint64 pid)
{
    struct Context {
        DWORD pid;
        int count;
    } context{ static_cast<DWORD>(pid), 0 };

    EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto* ctx = reinterpret_cast<Context*>(param);
            DWORD windowPid = 0;
            GetWindowThreadProcessId(hwnd, &windowPid);
            if (windowPid != ctx->pid)
                return TRUE;
            // EnumWindows 只给活着的窗口，但到这一拍之间它可能已经没了；对已销毁的 HWND
            // 发消息是未定义行为，先复核
            if (!IsWindow(hwnd))
                return TRUE;
            // 只要顶层可见窗口：GLFW 还会建隐藏的消息窗、辅助窗
            if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr)
                return TRUE;
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            ++ctx->count;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&context));
    return context.count;
}
#endif

}  // namespace

bool MapQuitWatcher::isAgentExitSafeLine(const QString& line)
{
    if (isChatLogLine(line))
        return false;
    // quickboot-agent 的 Log.java 固定输出 `[mcml-agent] +<ms>ms EXIT_SAFE`，
    // Forge 环境下可能被包一层 `[STDOUT]: ` 或 1.12.2 Forge 的 `[STDOUT]: [mcml.agent.Log:info:74]: ` 前缀。
    static const QRegularExpression kAgentExitSafeRe(
        QStringLiteral(R"((?:^|\[STDOUT\]:\s*(?:\[mcml\.agent\.Log:[^\]]+\]:\s*)?)\[mcml-agent\]\s+\+\d+ms\s+EXIT_SAFE\b)"));
    return kAgentExitSafeRe.match(line.trimmed()).hasMatch();
}

bool MapQuitWatcher::isLeaveWorldLine(const QString& line)
{
    return !isChatLogLine(line) && line.contains(QLatin1String(LEAVE_WORLD_MARKER));
}

bool MapQuitWatcher::isSavedLine(const QString& line)
{
    if (isChatLogLine(line))
        return false;
    if (line.contains(QLatin1String(SAVED_MARKER)))
        return true;
    // 1.12.2 等旧版本不会打印 1.20+ 的 "All dimensions are saved"；
    // quickboot-agent 会在集成服务端 stopServer() 完成落盘与维度卸载后输出 SERVER_STOPPED。
    static const QRegularExpression kAgentServerStoppedRe(
        QStringLiteral(R"((?:^|\[STDOUT\]:\s*(?:\[mcml\.agent\.Log:[^\]]+\]:\s*)?)\[mcml-agent\]\s+\+\d+ms\s+SERVER_STOPPED\b)"));
    return kAgentServerStoppedRe.match(line.trimmed()).hasMatch();
}

bool MapQuitWatcher::isSaveActivityLine(const QString& line)
{
    if (isChatLogLine(line))
        return false;
    return line.contains(QLatin1String("Saving chunks")) || line.contains(QLatin1String("Saving worlds")) ||
           line.contains(QLatin1String("Saving players")) || line.contains(QLatin1String("ThreadedAnvilChunkStorage"));
}

void MapQuitWatcher::attach(MinecraftInstance* instance)
{
    if (instance == nullptr)
        return;
    // 用「有没有这个子对象」判断，而不是实例属性：属性一旦置上就永远为真，
    // 万一对象被销毁（父对象重建等），后续启动会以为已经挂过，于是再也不挂 —— 表现为
    // 「第一次能自动关，第二次起静默失效」（2026-11-03 实测）。
    if (instance->findChild<MapQuitWatcher*>(QString(), Qt::FindDirectChildrenOnly) != nullptr)
        return;
    instance->setProperty("mapQuitWatcherInstalled", true);
    qDebug() << "Map quit watcher: attached to" << instance->id();
    new MapQuitWatcher(instance);
}

MapQuitWatcher::MapQuitWatcher(MinecraftInstance* instance) : QObject(instance), m_instance(instance)
{
    m_killTimer = new QTimer(this);
    m_killTimer->setSingleShot(true);
    connect(m_killTimer, &QTimer::timeout, this, [this] {
        if (m_fired && m_instance->isRunning()) {
            qDebug() << "Map quit watcher: game did not close by itself, killing" << m_instance->id();
            // 必须走非交互通道：交互版会在 GUI 线程上 exec() 一个「Kill Minecraft?」模态框，
            // 而这条路径本来就是「无人值守也要能关」的兜底
            APPLICATION->forceKill(m_instance);
        }
    });

    m_armTimer = new QTimer(this);
    m_armTimer->setSingleShot(true);
    connect(m_armTimer, &QTimer::timeout, this, &MapQuitWatcher::onArmTimeout);

    // 每 300ms 核对一次「连的是不是当前那个 LaunchTask」。信号来得太早、指针太旧，
    // 只靠信号必然漏（见头文件注释）；这里只是指针比较，开销可以忽略。
    m_recheckTimer = new QTimer(this);
    m_recheckTimer->setInterval(300);
    connect(m_recheckTimer, &QTimer::timeout, this, &MapQuitWatcher::hookTask);

    connect(instance, &BaseInstance::runningStatusChanged, this, &MapQuitWatcher::onRunningChanged);
    // 已经跑起来了（例如从实例窗口重启）就立刻接上
    if (instance->isRunning())
        onRunningChanged(true);
}

void MapQuitWatcher::hookTask()
{
    auto* task = m_instance->getLaunchTask();
    if (task == nullptr)
        return;  // 任务还没建：等下一次核对
    if (task == m_hookedTask && m_logConnection)
        return;  // 已经连在实例当前的 LaunchTask 上

    if (m_logConnection)
        disconnect(m_logConnection);
    m_logConnection = connect(task, &LaunchTask::gameLogLine, this, &MapQuitWatcher::onGameLogLine);
    m_hookedTask = task;

    const qint64 pid = task->pid();
    qDebug() << "Map quit watcher: hooked to launch task" << static_cast<const void*>(task) << "pid" << pid << "of"
             << m_instance->id();
}

void MapQuitWatcher::onRunningChanged(bool running)
{
    // 新一代：上一轮排着的兜底表就此作废
    ++m_armGeneration;
    m_armed = false;
        m_saveConfirmed = false;
    m_fired = false;
    m_killTimer->stop();
    m_armTimer->stop();

    if (!running) {
        m_recheckTimer->stop();
        if (m_logConnection)
            disconnect(m_logConnection);
        m_hookedTask.clear();
        return;
    }
    hookTask();
    m_recheckTimer->start();
}

void MapQuitWatcher::armFallbackTimer()
{
    const qint64 elapsedTotal = m_armedAt.isValid() ? m_armedAt.elapsed() : 0;
    const qint64 remainingTotal = ARM_MAX_WAIT_MS - elapsedTotal;
    if (remainingTotal <= 0) {
        onArmTimeout();
        return;
    }
    const int delay = static_cast<int>(qMin<qint64>(ARM_IDLE_TIMEOUT_MS, remainingTotal));
    m_armTimer->start(delay);
}

void MapQuitWatcher::onArmTimeout()
{
    if (!m_armed || m_fired || !m_instance->isRunning())
        return;
    // 仍未观测到明确落盘完成标记：绝不向进程发送 WM_CLOSE / SIGTERM，直接撤防让玩家自行退出，彻底避免落盘中途被中断丢档
    qWarning() << "Map quit watcher: no save marker in time (elapsed" << m_armedAt.elapsed()
               << "ms), disarming without closing game to avoid interrupting an active save";
    m_armed = false;
    if (m_armTimer)
        m_armTimer->stop();
}

void MapQuitWatcher::onGameLogLine(const QString& line)
{
    if (!m_instance->isRunning())
        return;
    if (m_fired) {
        // 已进入 700ms 关窗延迟窗口时若落盘标记刚好到达，仍记录 m_saveConfirmed
        if (!m_saveConfirmed && (isAgentExitSafeLine(line) || isSavedLine(line)))
            m_saveConfirmed = true;
        return;
    }

    // 玩家可能中途把「退出存档后关闭游戏」关掉，这里要读当下的值
    if (!m_instance->settings()->get("MapSafeExit").toBool())
        return;

    // Agent 轨道安全标记：当看到 Agent 确认安全落盘完成（EXIT_SAFE）时，
    // 启动器作为双保险外部守护，稍后代为关闭游戏（防止被模组安全管理器拦截）
    if (isAgentExitSafeLine(line)) {
        qDebug() << "Map quit watcher: Agent EXIT_SAFE marker seen for" << m_instance->id();
        m_saveConfirmed = true;
        fire();
        return;
    }

    if (!m_armed) {
        if (!isLeaveWorldLine(line))
            return;
        m_armed = true;
        m_armedAt.start();
        m_lastSaveActivityAt.start();
        ++m_armGeneration;
        qDebug() << "Map quit watcher: player left the world, waiting for the save marker" << m_instance->id();
        armFallbackTimer();
        return;
    }

    // 先看到「离开存档」，再看到「全部落盘」才动手
    if (isSavedLine(line)) {
        m_saveConfirmed = true;
        fire();
        return;
    }

    // 大型世界仍在持续写盘时顺延静默超时，避免落盘中途被提前关停
    if (isSaveActivityLine(line)) {
        m_lastSaveActivityAt.restart();
        armFallbackTimer();
    }
}

void MapQuitWatcher::fire()
{
    if (m_fired)
        return;
    m_fired = true;
    m_armTimer->stop();
    const int gen = m_armGeneration;
    // 落盘标记往往比最后一笔写入早一点点，留一点余量再关；校验代次防止快速重启误关新实例
    QTimer::singleShot(FIRE_DELAY_MS, this, [this, gen] {
        if (m_armGeneration != gen || !m_fired)
            return;
        closeGame();
    });
}

void MapQuitWatcher::closeGame()
{
    if (!m_instance->isRunning())
        return;

    auto* task = m_instance->getLaunchTask();
    const qint64 pid = task != nullptr ? task->pid() : -1;

#ifdef Q_OS_WIN
    /**
     * 先拿进程句柄、再枚举窗口。
     *
     * `isRunning()` 与 `EnumWindows` 之间游戏可能刚好退出，Windows 会把 PID 回收给
     * 下一个进程；那时按 PID 找到的窗口属于别人，`WM_CLOSE` 就打到无关程序上
     * （审查 P0-4）。句柄在手期间 PID 不会被复用，顺便还能确认它真的还活着。
     */
    HANDLE process = pid > 0 ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE,
                                           static_cast<DWORD>(pid))
                             : nullptr;
    const bool stillRunning = process != nullptr && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    const int closed = stillRunning ? closeWindowsOfPid(pid) : 0;
    if (process != nullptr)
        CloseHandle(process);

    if (closed > 0) {
        qDebug() << "Map quit watcher: asked the game window to close, pid" << pid;
        // 仅在确认落盘完成后才武装强杀兜底；超时未确认落盘时只发优雅关闭信号，避免损坏存档
        if (m_saveConfirmed)
            m_killTimer->start(FORCE_KILL_MS);
        return;
    }
#elif defined(Q_OS_UNIX)
    if (pid > 0 && ::kill(static_cast<pid_t>(pid), SIGTERM) == 0) {
        qDebug() << "Map quit watcher: sent SIGTERM to game process, pid" << pid;
        if (m_saveConfirmed)
            m_killTimer->start(FORCE_KILL_MS);
        return;
    }
#else
    Q_UNUSED(pid)
#endif

    if (!m_saveConfirmed) {
        qWarning() << "Map quit watcher: save marker unconfirmed and no graceful close target, skipping force-kill for"
                   << m_instance->id();
        return;
    }

    // 已确认落盘完成但找不到顶层窗口（无边框/被包装器接管）：延迟兜底结束，不立刻强杀
    qDebug() << "Map quit watcher: save confirmed but no game window found, arming delayed force-kill for" << m_instance->id();
    m_killTimer->start(FORCE_KILL_MS);
}

}  // namespace maps
