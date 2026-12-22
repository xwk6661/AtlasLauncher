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
#include "OptiFineDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>

#include "Application.h"
#include "FileSystem.h"
#include "MapRepository.h"
#include "MapTheme.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "net/DownloadSource.h"

namespace maps {
namespace {

/// BMCLAPI 的 OptiFine 接口（列表 + 下载都是它）
constexpr const char* BMCL_BASE = "https://bmclapi2.bangbang93.com";
/// 官网两条链路：adloadx 是广告页（里面才有 downloadx 链接），downloadx 才是 jar
constexpr const char* OPTIFINE_HOME = "https://optifine.net";

/// `C5` / `D1` / `I6`：字母越靠后越新，同字母比数字（照 AIO 的排序）
int patchKey(const QString& type, const QString& patch)
{
    Q_UNUSED(type)
    const auto match = QRegularExpression(QStringLiteral("^([A-Za-z])(\\d+)$")).match(patch);
    if (!match.hasMatch())
        return 0;
    return match.captured(1).at(0).toUpper().toLatin1() * 1000 + match.captured(2).toInt();
}

QString humanError(QNetworkReply* reply)
{
    const QString detail = reply->errorString();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return status > 0 ? QStringLiteral("%1（HTTP %2）").arg(detail).arg(status) : detail;
}

}  // namespace

OptiFineDialog::OptiFineDialog(MinecraftInstance* instance, QWidget* parent) : QDialog(parent), m_instance(instance)
{
    setWindowTitle(tr("安装 OptiFine"));
    setMinimumWidth(560);

    m_nam = APPLICATION->network();

    auto* layout = new QVBoxLayout(this);

    m_loaderHint = new QLabel(this);
    m_loaderHint->setWordWrap(true);
    // 可选中：玩家常要把版本号发给别人
    m_loaderHint->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_loaderHint);

    auto* row = new QHBoxLayout();
    row->addWidget(new QLabel(tr("版本"), this));
    m_buildCombo = new QComboBox(this);
    m_buildCombo->setMinimumWidth(240);
    row->addWidget(m_buildCombo, 1);
    m_reloadButton = new QPushButton(tr("重新获取"), this);
    row->addWidget(m_reloadButton);
    layout->addLayout(row);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setVisible(false);
    layout->addWidget(m_progress);

    auto* buttons = new QDialogButtonBox(this);
    m_installButton = buttons->addButton(tr("安装"), QDialogButtonBox::AcceptRole);
    m_closeButton = buttons->addButton(tr("关闭"), QDialogButtonBox::RejectRole);
    layout->addWidget(buttons);

    connect(m_reloadButton, &QPushButton::clicked, this, [this] {
        m_buildCombo->clear();
        fetchList();
    });
    connect(m_installButton, &QPushButton::clicked, this, &OptiFineDialog::startInstall);
    connect(m_closeButton, &QPushButton::clicked, this, &QDialog::reject);

    resolveInstance();
    fetchList();
}

OptiFineDialog::~OptiFineDialog()
{
    abortActiveReply();
}

void OptiFineDialog::abortActiveReply()
{
    ++m_requestGen;
    if (m_activeReply != nullptr) {
        QNetworkReply* old = m_activeReply;
        m_activeReply = nullptr;
        old->disconnect(this);
        old->abort();
        old->deleteLater();
    }
}

QString OptiFineDialog::modsDir() const
{
    return m_instance != nullptr ? m_instance->modsRoot() : QString();
}

void OptiFineDialog::resolveInstance()
{
    if (m_instance == nullptr || m_instance->getPackProfile() == nullptr) {
        m_loaderHint->setText(tr("这个实例没有版本信息，装不了 OptiFine。"));
        m_installButton->setEnabled(false);
        return;
    }

    // 迁移：之前版本曾误把 OptiFine 写入 instanceRoot/mods/（而不是 .minecraft/mods/），
    // 导致模组列表看不见、游戏运行时 Forge 也无法加载。自动将其迁移到正确位置。
    const QString legacyMods = FS::PathCombine(m_instance->instanceRoot(), QStringLiteral("mods"));
    const QString correctMods = modsDir();
    if (!correctMods.isEmpty() && legacyMods != correctMods && QDir(legacyMods).exists()) {
        QDir legacyDir(legacyMods);
        const auto jars = legacyDir.entryInfoList({ QStringLiteral("*OptiFine*.jar"), QStringLiteral("*optifine*.jar") }, QDir::Files);
        if (!jars.isEmpty()) {
            QDir().mkpath(correctMods);
            for (const auto& info : jars) {
                const QString target = FS::PathCombine(correctMods, info.fileName());
                if (!QFile::exists(target)) {
                    QFile::rename(info.absoluteFilePath(), target);
                } else {
                    QFile::remove(info.absoluteFilePath());
                }
            }
        }
        if (legacyDir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
            legacyDir.rmdir(legacyMods);
        }
    }

    m_mcVersion = m_instance->getPackProfile()->getComponentVersion(QStringLiteral("net.minecraft"));
    // 加载器取实例实际组件（与右侧卡片同一套判定），不看 map.json
    m_loaderName = MapRepository::describe(m_instance).loaderName;

    if (m_mcVersion.isEmpty()) {
        m_loaderHint->setText(tr("读不出游戏版本，先到「版本」页把 Minecraft 组件加回来。"));
        m_installButton->setEnabled(false);
        return;
    }

    if (m_loaderName == QLatin1String("Forge") || m_loaderName == QLatin1String("NeoForge")) {
        m_loaderHint->setText(tr("Minecraft %1 · %2，装到 mods/。").arg(m_mcVersion, m_loaderName));
    } else if (m_loaderName == QLatin1String("Fabric") || m_loaderName == QLatin1String("Quilt")) {
        m_loaderHint->setText(tr("Minecraft %1 · %2，装到 mods/；还要装 OptiFabric 才会被加载。").arg(m_mcVersion, m_loaderName));
    } else {
        m_loaderHint->setText(
            tr("Minecraft %1 · 原版，装到 mods/ 不会生效 —— 先装 Forge，或 Fabric + OptiFabric。").arg(m_mcVersion));
    }
}

void OptiFineDialog::fetchList(int attempt)
{
    if (m_mcVersion.isEmpty())
        return;

    abortActiveReply();
    setBusy(true);
    setStatus(tr("正在获取 OptiFine %1 的版本列表…").arg(m_mcVersion));

    const QString encodedMc = QString::fromUtf8(QUrl::toPercentEncoding(m_mcVersion));
    const QUrl url(QStringLiteral("%1/optifine/%2").arg(QString::fromLatin1(BMCL_BASE), encodedMc));
    QNetworkRequest request(url);
    request.setTransferTimeout(20000);

    // 仅在未配置手动代理时走直连池，避免用户显式配置 HTTP/SOCKS5 代理后被静默绕过
    auto* net = Net::DownloadSource::shouldBypassProxyForMirror() ? Net::DownloadSource::directNetwork() : m_nam;
    auto* reply = net->get(request);
    m_activeReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, attempt] {
        if (m_activeReply == reply)
            m_activeReply = nullptr;
        onListReply(reply, attempt);
        reply->deleteLater();
    });
}

void OptiFineDialog::onListReply(QNetworkReply* reply, int attempt)
{
    // 变量名不能叫 data：QWidget 有个 data 成员，MSVC 会报 C4458
    const auto payload = reply->readAll();
    if (reply->error() != QNetworkReply::NoError) {
        // 网络错误不能伪装成"没有这个版本"（照 AIO 的处理），重试一次再报
        if (attempt < 2) {
            setStatus(tr("拉取版本列表失败（%1），重试一次…").arg(humanError(reply)));
            const quint64 gen = m_requestGen;
            QTimer::singleShot(800, this, [this, attempt, gen] {
                if (m_requestGen == gen)
                    fetchList(attempt + 1);
            });
            return;
        }
        setBusy(false);
        setStatus(tr("拉取 OptiFine 版本列表失败：%1\n\n这个列表来自 BMCLAPI，通常在国内可直连。"
                     "如果一直失败，可以直接去 optifine.net 下载 jar，再手动放进 mods/。")
                      .arg(humanError(reply)),
                  true);
        return;
    }

    const auto document = QJsonDocument::fromJson(payload);
    if (!document.isArray()) {
        setBusy(false);
        setStatus(tr("OptiFine 版本列表的返回格式看不懂（不是 JSON 数组），站点可能改了接口。"), true);
        return;
    }

    m_builds.clear();
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        Build build;
        build.type = object.value(QStringLiteral("type")).toString();
        build.patch = object.value(QStringLiteral("patch")).toString();
        build.filename = object.value(QStringLiteral("filename")).toString().trimmed();
        if (build.filename.isEmpty())
            continue;
        // 安全校验：只接受纯文件名，拒绝路径分隔符、目录穿越、盘符/ADS、控制字符与 Windows 保留设备名
        static const QSet<QString> kReservedNames = {
            QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),  QStringLiteral("NUL"),
            QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"), QStringLiteral("COM4"),
            QStringLiteral("COM5"), QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
            QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
            QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"), QStringLiteral("LPT7"),
            QStringLiteral("LPT8"), QStringLiteral("LPT9"),
        };
        bool hasControlChar = false;
        for (const QChar ch : build.filename) {
            if (ch.unicode() < 0x20 || ch.unicode() == 0x7F) {
                hasControlChar = true;
                break;
            }
        }
        const QString stemUpper = build.filename.section(QLatin1Char('.'), 0, 0).toUpper();
        if (hasControlChar || kReservedNames.contains(stemUpper) ||
            build.filename.contains(QLatin1Char('/')) || build.filename.contains(QLatin1Char('\\')) ||
            build.filename.contains(QLatin1Char(':')) || build.filename.contains(QLatin1String("..")) ||
            build.filename.endsWith(QLatin1Char('.')) || build.filename.endsWith(QLatin1Char(' ')) ||
            !(build.filename.endsWith(QLatin1String(".jar"), Qt::CaseInsensitive) ||
              build.filename.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive))) {
            continue;
        }
        // 预览版（`preview_...`）的 type 里还嵌着版本号（HD_U_J1 + pre10），
        // 既排不了序也没法拼下载地址 —— 稳定版已经够用，直接滤掉
        if (build.filename.startsWith(QLatin1String("preview_")))
            continue;
        m_builds.append(build);
    }

    if (m_builds.isEmpty()) {
        setBusy(false);
        setStatus(tr("OptiFine 没有 %1 的版本（这个版本可能太新或太旧）。").arg(m_mcVersion), true);
        return;
    }

    std::sort(m_builds.begin(), m_builds.end(), [](const Build& a, const Build& b) {
        return patchKey(a.type, a.patch) > patchKey(b.type, b.patch);
    });

    m_buildCombo->clear();
    for (const auto& build : m_builds) {
        // 只写 `HD_U_I5`：窗口标题已经是「安装 OptiFine」，上面一行也写了 MC 版本与加载器，
        // 再把完整文件名拼一遍就是重复；文件名放 tooltip，要发给别人时仍能复制。
        m_buildCombo->addItem(QStringLiteral("%1_%2").arg(build.type, build.patch));
        m_buildCombo->setItemData(m_buildCombo->count() - 1, build.filename, Qt::ToolTipRole);
    }

    setBusy(false);
    setStatus(tr("共 %1 个版本。").arg(m_builds.size()));
}

void OptiFineDialog::startInstall()
{
    const int index = m_buildCombo->currentIndex();
    if (index < 0 || index >= m_builds.size())
        return;

    m_pending = m_builds.at(index);
    m_payload.clear();

    // 原版 / Fabric 也允许下载：玩家可能要自己配 OptiFabric，或者只是想把 jar 存着
    if (m_loaderName != QLatin1String("Forge") && m_loaderName != QLatin1String("NeoForge")) {
        auto* box = new QMessageBox(this);
        box->setWindowTitle(tr("当前不是 Forge 实例"));
        box->setIcon(QMessageBox::Warning);
        box->setText(tr("当前实例是 %1，OptiFine 作为模组只有 Forge 会加载。").arg(m_loaderName));
        box->setInformativeText(tr("仍然可以下载并放进 mods/：\n"
                                   "· Fabric / Quilt：再装一个 OptiFabric，它会把 OptiFine 接进 Fabric；\n"
                                   "· 原版：装了也不会生效，建议先到「版本」页装 Forge。\n\n继续吗？"));
        box->setStandardButtons(QMessageBox::Yes | QMessageBox::No);
        box->setDefaultButton(QMessageBox::No);
        const bool go = box->exec() == QMessageBox::Yes;
        box->deleteLater();
        if (!go)
            return;
    }

    setBusy(true);
    m_progress->setVisible(true);
    m_progress->setValue(0);
    trySource(0, 1);
}

void OptiFineDialog::trySource(int source, int attempt)
{
    abortActiveReply();
    m_payload.clear();
    m_progress->setValue(0);

    if (source == 0) {
        setStatus(tr("第 %1/2 次尝试：BMCLAPI 下载 %2…").arg(attempt).arg(m_pending.filename));
        const QString encodedMc = QString::fromUtf8(QUrl::toPercentEncoding(m_mcVersion));
        const QString encodedType = QString::fromUtf8(QUrl::toPercentEncoding(m_pending.type));
        const QString encodedPatch = QString::fromUtf8(QUrl::toPercentEncoding(m_pending.patch));
        const QUrl url(QStringLiteral("%1/optifine/%2/%3/%4")
                           .arg(QString::fromLatin1(BMCL_BASE), encodedMc, encodedType, encodedPatch));
        QNetworkRequest request(url);
        // 90 秒：BMCLAPI 会 302 到一个常常连不上的下载节点（实测 sakura.sld.tw 直接 reset），
        // 5 分钟的默认值会让"失败"看起来像"卡住"
        request.setTransferTimeout(90000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

        // 仅在未配置手动代理时走直连池，避免用户显式配置 HTTP/SOCKS5 代理后被静默绕过
        auto* net =
            Net::DownloadSource::shouldBypassProxyForMirror() ? Net::DownloadSource::directNetwork() : m_nam;
        auto* reply = net->get(request);
        m_activeReply = reply;
        connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 done, qint64 total) {
            if (total > 0)
                m_progress->setValue(static_cast<int>(done * 100 / total));
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, source, attempt] {
            if (m_activeReply == reply)
                m_activeReply = nullptr;
            onDownloadReply(reply, source, attempt);
            reply->deleteLater();
        });
        return;
    }

    // 官网第一步：从广告页里抠 downloadx 链接
    // （2026-11-01 实测：BMCLAPI 的 302 目标在本机连不上，官网 7.3 MB 约几秒就下完）
    setStatus(tr("BMCLAPI 下载节点连不上（常见：302 到一个不通的节点），改走 OptiFine 官网…"));
    const QUrl adUrl(QStringLiteral("%1/adloadx?f=%2")
                         .arg(QString::fromLatin1(OPTIFINE_HOME), QString::fromLatin1(QUrl::toPercentEncoding(m_pending.filename))));
    QNetworkRequest request(adUrl);
    request.setTransferTimeout(20000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    auto* reply = m_nam->get(request);
    m_activeReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, attempt] {
        if (m_activeReply == reply)
            m_activeReply = nullptr;
        onAdPage(reply, attempt);
        reply->deleteLater();
    });
}

void OptiFineDialog::onAdPage(QNetworkReply* reply, int attempt)
{
    if (reply->error() != QNetworkReply::NoError) {
        if (attempt < 2) {
            setStatus(tr("官网页面打不开（%1），重试一次…").arg(humanError(reply)));
            const quint64 gen = m_requestGen;
            QTimer::singleShot(800, this, [this, attempt, gen] {
                if (m_requestGen == gen)
                    trySource(1, attempt + 1);
            });
            return;
        }
        fail(tr("官网页面打不开：%1").arg(humanError(reply)));
        return;
    }

    const QString html = QString::fromUtf8(reply->readAll());
    const QRegularExpression pattern(QStringLiteral("downloadx\\?f=[^'\"\\s]+"));
    const auto match = pattern.match(html);
    if (!match.hasMatch()) {
        fail(tr("官网页面里找不到下载链接（可能改版了，或需要过人机验证）。\n"
                "可以手动打开 https://optifine.net/downloads 下载 %1，再放进 mods/。")
                 .arg(m_pending.filename));
        return;
    }

    QString link = match.captured(0);
    link.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    const QUrl jarUrl(QStringLiteral("%1/%2").arg(QString::fromLatin1(OPTIFINE_HOME), link));
    const QString queryFile = QUrlQuery(jarUrl).queryItemValue(QStringLiteral("f"), QUrl::FullyDecoded);
    if (!jarUrl.isValid() || queryFile != m_pending.filename) {
        fail(tr("官网页面返回的下载链接与目标文件不匹配（%1）。").arg(m_pending.filename));
        return;
    }

    setStatus(tr("官网：正在下载 %1…").arg(m_pending.filename));
    QNetworkRequest request(jarUrl);
    // 不带 Referer 官网会回 403 —— AIO 在这上面踩过
    request.setRawHeader(
        "Referer",
        QByteArray(OPTIFINE_HOME) + "/adloadx?f=" + QUrl::toPercentEncoding(m_pending.filename));
    request.setTransferTimeout(300000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    auto* jarReply = m_nam->get(request);
    m_activeReply = jarReply;
    connect(jarReply, &QNetworkReply::downloadProgress, this, [this](qint64 done, qint64 total) {
        if (total > 0)
            m_progress->setValue(static_cast<int>(done * 100 / total));
    });
    connect(jarReply, &QNetworkReply::finished, this, [this, jarReply, attempt] {
        if (m_activeReply == jarReply)
            m_activeReply = nullptr;
        onDownloadReply(jarReply, 1, attempt);
        jarReply->deleteLater();
    });
}

void OptiFineDialog::onDownloadReply(QNetworkReply* reply, int source, int attempt)
{
    if (reply->error() == QNetworkReply::NoError) {
        constexpr qint64 kMaxOptiFineJarBytes = 64 * 1024 * 1024;
        if (reply->bytesAvailable() > kMaxOptiFineJarBytes) {
            m_payload.clear();
            reply->setProperty("failure", tr("下载内容超出允许大小上限（64 MB）"));
        } else {
            m_payload = reply->read(kMaxOptiFineJarBytes + 1);
            if (m_payload.size() > kMaxOptiFineJarBytes) {
                m_payload.clear();
                reply->setProperty("failure", tr("下载内容超出允许大小上限（64 MB）"));
            } else if (m_payload.size() < 10 * 1024) {
                // 几 MB 的 jar 不可能这么小：多半是错误页 / 空文件
                const int size = m_payload.size();
                m_payload.clear();
                reply->setProperty("failure", tr("下载到的文件只有 %1 字节，明显不是 jar").arg(size));
            } else if (!m_payload.startsWith("PK\x03\x04")) {
                // JAR 必须是 ZIP 格式，拒绝 HTML 错误页或被劫持的非 JAR 响应
                m_payload.clear();
                reply->setProperty("failure", tr("下载到的文件不是有效的 JAR/ZIP 归档"));
            }
        }
    }

    if (m_payload.isEmpty()) {
        const QString why = reply->error() != QNetworkReply::NoError
                                ? humanError(reply)
                                : reply->property("failure").toString();
        const QString sourceName = source == 0 ? tr("BMCLAPI") : tr("官网");
        if (attempt < 2) {
            setStatus(tr("%1 第 %2 次失败（%3），重试…").arg(sourceName).arg(attempt).arg(why));
            const quint64 gen = m_requestGen;
            QTimer::singleShot(800, this, [this, source, attempt, gen] {
                if (m_requestGen == gen)
                    trySource(source, attempt + 1);
            });
            return;
        }
        if (source == 0) {
            trySource(1, 1);
            return;
        }
        fail(tr("两个源都下不到 %1。\n\n官网：%2\n\n"
                "提示：OptiFine 官网在国内常常能直连（BMCLAPI 的下载节点反而常连不上）。"
                "如果两边都不通，换一条网络（例如手机热点）再试，或手动下载后放进 mods/。")
                 .arg(m_pending.filename, why));
        return;
    }

    // 落盘：先写 .part 再改名，避免中断留下半个 jar 被 Forge 当成坏模组
    const QString dir = modsDir();
    if (dir.isEmpty() || !QDir().mkpath(dir)) {
        fail(tr("建不出 mods 目录：%1").arg(dir));
        return;
    }
    const QString safeName = QFileInfo(m_pending.filename).fileName();
    if (safeName.isEmpty() || safeName != m_pending.filename || safeName.contains(QLatin1Char('/')) ||
        safeName.contains(QLatin1Char('\\')) || safeName.contains(QLatin1Char(':')) ||
        safeName.contains(QLatin1String(".."))) {
        fail(tr("写不进 %1：%2").arg(m_pending.filename, QStringLiteral("invalid filename")));
        return;
    }
    const QString cleanDir = QDir::cleanPath(QDir(dir).absolutePath());
    const QString target = QDir::cleanPath(FS::PathCombine(cleanDir, safeName));
    const QString dirPrefix = cleanDir.endsWith(QLatin1Char('/')) ? cleanDir : (cleanDir + QLatin1Char('/'));
#ifdef Q_OS_WIN
    const bool insideMods = target.startsWith(dirPrefix, Qt::CaseInsensitive);
#else
    const bool insideMods = target.startsWith(dirPrefix, Qt::CaseSensitive);
#endif
    const QString temp = target + QStringLiteral(".part");
    const QString backup = target + QStringLiteral(".bak");
    if (!insideMods || QFileInfo(target).isSymLink() || QFileInfo(temp).isSymLink() || QFileInfo(backup).isSymLink()) {
        fail(tr("写不进 %1：%2").arg(target, QStringLiteral("target path escapes mods directory")));
        return;
    }

    QFile file(temp);
    if (!file.open(QIODevice::WriteOnly)) {
        fail(tr("写不进 %1：%2").arg(temp, file.errorString()));
        return;
    }
    const qint64 written = file.write(m_payload);
    const bool flushed = file.flush();
    file.close();
    if (written != m_payload.size() || !flushed) {
        QFile::remove(temp);
        fail(tr("写入不完整（%1 / %2 字节），已删除半成品。").arg(written).arg(m_payload.size()));
        return;
    }

    // 保留旧文件备份，rename 失败时回滚，避免新旧双失
    bool backedUp = false;
    if (QFile::exists(target)) {
        QFile::remove(backup);
        if (QFile::rename(target, backup)) {
            backedUp = true;
        } else if (!QFile::remove(target)) {
            QFile::remove(temp);
            fail(tr("改名失败：%1").arg(target));
            return;
        }
    }
    if (!QFile::rename(temp, target)) {
        QFile::remove(temp);
        if (backedUp)
            QFile::rename(backup, target);
        fail(tr("改名失败：%1").arg(target));
        return;
    }
    if (backedUp)
        QFile::remove(backup);

    finishOk(QStringLiteral("%1_%2").arg(m_pending.type, m_pending.patch),
             source == 0 ? QStringLiteral("BMCLAPI") : tr("官网"));
}

void OptiFineDialog::finishOk(const QString& file, const QString& via)
{
    setBusy(false);
    m_progress->setValue(100);
    setStatus(tr("✓ %1 已安装（%2）。").arg(file, via));
}

void OptiFineDialog::fail(const QString& message)
{
    setBusy(false);
    setStatus(message, true);
}

void OptiFineDialog::setBusy(bool busy)
{
    m_installButton->setEnabled(!busy && !m_builds.isEmpty());
    m_reloadButton->setEnabled(!busy);
    m_buildCombo->setEnabled(!busy);
    if (!busy)
        m_progress->setVisible(false);
}

void OptiFineDialog::setStatus(const QString& text, bool error)
{
    m_status->setText(text);
    // 颜色跟主题走：深色底上写死 #c62828 几乎看不见
    m_status->setStyleSheet(error ? QStringLiteral("color: %1;").arg(ui::noticeColorName()) : QString());
}

}  // namespace maps
