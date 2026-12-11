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
#include "MapReveal.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QUrl>

#ifdef Q_OS_WIN
#    include <windows.h>
#    include <shlobj.h>
#endif

namespace maps {
namespace {

#ifdef Q_OS_WIN

/// 注册表某个键的**默认值**（空值名）。读不到返回空串。
/// `Folder\shell` 下的默认值没有名字，QSettings 那套写法取不到。
QString readRegDefault(HKEY root, const QString& subKey)
{
    wchar_t buffer[2048];
    DWORD bytes = sizeof(buffer);
    const LONG result = RegGetValueW(root, reinterpret_cast<LPCWSTR>(subKey.utf16()), nullptr,
                                     RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buffer, &bytes);
    if (result != ERROR_SUCCESS)
        return {};
    const int length = static_cast<int>(bytes / sizeof(wchar_t)) - 1;  // bytes 含结尾的 \0
    return QString::fromWCharArray(buffer, qMax(0, length)).trimmed();
}

/// 这台机器"打开文件夹"用的是哪个动词：`HKCU\Software\Classes` 覆盖优先，其次 `HKCR`。
/// 装了 Directory Opus 的 Explorer Replacement 时是 `openindopus`，原装系统是 `open`。
QString folderOpenVerb()
{
    QString verb = readRegDefault(HKEY_CURRENT_USER, QStringLiteral("Software\\Classes\\Folder\\shell"));
    if (verb.isEmpty())
        verb = readRegDefault(HKEY_CLASSES_ROOT, QStringLiteral("Folder\\shell"));
    if (verb.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0)
        return {};
    return verb;
}

/// 动词对应的命令行，例如 `"D:\…\dopusrt.exe" /nodde /idlist,%I,%L`
QString commandForVerb(const QString& verb)
{
    const QString key = QStringLiteral("Folder\\shell\\%1\\command").arg(verb);
    QString command = readRegDefault(HKEY_CURRENT_USER, QStringLiteral("Software\\Classes\\") + key);
    if (command.isEmpty())
        command = readRegDefault(HKEY_CLASSES_ROOT, key);
    return command;
}

/// 命令行里的可执行文件（第一段，可能带引号）
QString executableFromCommand(const QString& command)
{
    const QString trimmed = command.trimmed();
    if (trimmed.startsWith(QLatin1Char('"'))) {
        const int end = trimmed.indexOf(QLatin1Char('"'), 1);
        if (end > 1)
            return trimmed.mid(1, end - 1);
    }
    return trimmed.section(QLatin1Char(' '), 0, 0);
}

/**
 * 让 DOpus 打开容器并选中这一项。
 *
 * 关键是 **`/acmd` 而不是 `/cmd`**：`/cmd` 只把命令发给"源窗口"，一个 lister 都没开时
 * 命令直接被丢掉 —— 表现就是「点了没反应」（2026-11-30 复现；此前只在开着 Opus 时试过，
 * 所以文档里记的是"能用"）。`/acmd` 在没有活动窗口时会自己开一个新窗口。
 *
 * `OPENCONTAINER` 对文件 / 文件夹 / 压缩包一视同仁；`Go <zip>` 会进到包里面。
 */
bool revealWithDopus(const QString& program, const QString& path)
{
    const QStringList args = {
        QStringLiteral("/acmd"),
        QStringLiteral("Go"),
        QStringLiteral("OPENCONTAINER"),
        QStringLiteral("PATH"),
        QDir::toNativeSeparators(path),
        QStringLiteral("NEWTAB=findexisting"),
        QStringLiteral("TOFRONT"),
    };
    return QProcess::startDetached(program, args);
}

/// 交给系统外壳：打开所在文件夹并选中文件（不拼命令行，避免空格路径被二次加引号）
bool revealWithShell(const QString& path)
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needUninit = SUCCEEDED(init);

    const QString nativePath = QDir::toNativeSeparators(path);
    const PIDLIST_ABSOLUTE idl = ILCreateFromPathW(reinterpret_cast<PCWSTR>(nativePath.utf16()));
    bool ok = false;
    if (idl != nullptr) {
        ok = SUCCEEDED(SHOpenFolderAndSelectItems(idl, 0, nullptr, 0));
        ILFree(idl);
    }
    if (needUninit)
        CoUninitialize();
    return ok;
}

#endif  // Q_OS_WIN

}  // namespace

bool revealInFileManager(const QString& path)
{
    if (path.isEmpty())
        return false;

    const QFileInfo info(path);
    const QString absolute = info.absoluteFilePath();

#ifdef Q_OS_WIN
    if (info.exists()) {
        const QString verb = folderOpenVerb();
        const QString program = verb.isEmpty() ? QString() : executableFromCommand(commandForVerb(verb));

        if (program.endsWith(QLatin1String("dopusrt.exe"), Qt::CaseInsensitive)) {
            if (revealWithDopus(program, absolute))
                return true;
        } else if (program.isEmpty() || program.endsWith(QLatin1String("explorer.exe"), Qt::CaseInsensitive)) {
            if (revealWithShell(absolute))
                return true;
        }
    }
#endif

    // 文件不在了 / 别的文件管理器 / 上面都没成：退回"打开所在目录"，至少让人看到位置。
    // 目录本身就直接打开它自己，别退到上一级。
    const QString target = info.exists() && info.isDir() ? absolute : info.absolutePath();
    return QDesktopServices::openUrl(QUrl::fromLocalFile(target));
}

}  // namespace maps
