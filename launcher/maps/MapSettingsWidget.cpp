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
#include "MapSettingsWidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

#include "Application.h"
#include "BaseVersionList.h"
#include "BuildConfig.h"
#include "HallAPI.h"
#include "HallProxy.h"
#include "JavaRecommend.h"
#include "MapCoverLoader.h"
#include "MapDiagnostics.h"
#include "MapTheme.h"
#include "MapStyle.h"
#include "java/JavaInstall.h"
#include "java/JavaInstallList.h"
#include "minecraft/MinecraftInstance.h"
#include "settings/SettingsObject.h"
#include "tasks/Task.h"

namespace maps {

namespace {

/// 下拉框里那一行：名字 + 主版本 + 具体版本（名字已经能说明版本时不重复）
QString describeCandidate(const JavaCandidate& candidate)
{
    QString text = candidate.label;
    if (candidate.major > 0) {
        text += QStringLiteral("（Java %1").arg(candidate.major);
        if (!candidate.version.isEmpty() && candidate.version != QString::number(candidate.major))
            text += QStringLiteral(" · %1").arg(candidate.version);
        if (candidate.major > 0 && !candidate.is64)
            text += QStringLiteral(" · 32 位");
        text += QStringLiteral("）");
    }
    return text;
}

QString majorsText(const QList<int>& majors)
{
    QStringList parts;
    for (int major : majors)
        parts.append(QString::number(major));
    return parts.join(QStringLiteral(" / "));
}

}  // namespace

MapSettingsWidget::MapSettingsWidget(MinecraftInstance* instance, QWidget* parent) : QWidget(parent), m_instance(instance)
{
    // 实例作用域下 MapAutoEnter / MapSafeExit / MapEnterDelay 都是 OverrideSetting：
    // 未勾选覆盖时 get() 自动回落到全局值，所以这里读的永远是"实际生效"的值。
    m_settings = m_instance != nullptr ? m_instance->settings() : APPLICATION->settings();

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // 全局页和实例页签都可能很长，统一套一个无边框滚动区（横条永远不需要）
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);

    auto* body = new QWidget(scroll);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(ui::pageMargins());
    layout->setSpacing(ui::kSpaceM);

    buildBehaviorGroup(body, layout);
    if (m_instance == nullptr)
        buildGlobalGroups(body, layout);
    else
        buildJavaGroup(body, layout);

    layout->addStretch(1);
    scroll->setWidget(body);

    loadSettings();
}

void MapSettingsWidget::buildBehaviorGroup(QWidget* parent, QVBoxLayout* layout)
{
    // 实例页签里这个分组是可勾选的：勾 = 用实例自己的值，不勾 = 跟随全局（和「游戏窗口」等分组一致）
    m_behaviorBox = new QGroupBox(m_instance != nullptr ? tr("覆盖全局的地图启动设置") : tr("地图启动"), parent);
    m_behaviorBox->setCheckable(m_instance != nullptr);

    auto* boxLayout = new QVBoxLayout(m_behaviorBox);
    boxLayout->setSpacing(ui::kSpaceS);

    m_autoEnter = new QCheckBox(tr("启动后直接进入地图（跳过主菜单）"), m_behaviorBox);
    m_autoEnter->setToolTip(tr("关掉后 Agent 仍会注入（退出判定要用），只是不替玩家进存档；\n"
                               "1.20+ 的版本关闭后不再带 --quickPlaySingleplayer。"));
    m_safeExit = new QCheckBox(tr("在游戏里退出存档后自动关闭游戏"), m_behaviorBox);
    m_safeExit->setToolTip(tr("存档落盘后让 JVM 自己退出，启动器再据此判定「正常退出 / 异常退出」。"));
    m_skipPrompt = new QCheckBox(tr("跳过「不支持使用实验性设置的世界」确认页"), m_behaviorBox);
    m_skipPrompt->setToolTip(tr("地图自带改过世界生成的数据包时，1.20+ 每次加载都会先问一次；\n"
                                "勾上后由随包的 Java Agent 直接执行「我知道我在做什么」，不动世界数据。\n"
                                "只对 1.20+ 生效，且只认表里有的版本。"));
    m_autoJava = new QCheckBox(tr("启动前按地图版本自动选择 Java"), m_behaviorBox);
    m_autoJava->setToolTip(tr("按这张地图的 MC 版本挑一个本地已装的 Java：\n"
                              "1.16.5 及更早 → 8，1.17 → 16，1.18–1.20.4 → 17，1.20.5+ → 21，26.x → 21。\n"
                              "只挑版本对得上的，找不到就什么都不做；\n"
                              "你在下面（或「Java」页）手动选过的实例不会被改写。"));
    boxLayout->addWidget(m_autoEnter);
    boxLayout->addWidget(m_safeExit);
    boxLayout->addWidget(m_skipPrompt);
    boxLayout->addWidget(m_autoJava);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setVerticalSpacing(ui::kSpaceS);
    m_enterDelay = new QSpinBox(m_behaviorBox);
    m_enterDelay->setRange(0, 60);
    m_enterDelay->setSuffix(tr(" 秒"));
    m_enterDelay->setToolTip(tr("世界加载完之后再等一会儿才点「进入世界」，机器慢的可以调大。"));
    form->addRow(tr("进图前等待"), m_enterDelay);
    boxLayout->addLayout(form);

    layout->addWidget(m_behaviorBox);
}

void MapSettingsWidget::buildJavaGroup(QWidget* parent, QVBoxLayout* layout)
{
    m_javaBox = new QGroupBox(tr("Java 运行时"), parent);
    auto* boxLayout = new QVBoxLayout(m_javaBox);
    boxLayout->setSpacing(ui::kSpaceS);

    m_javaNeed = new QLabel(m_javaBox);
    m_javaNeed->setWordWrap(true);

    m_javaCurrent = new QLabel(m_javaBox);
    m_javaCurrent->setWordWrap(true);
    m_javaCurrent->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_javaCombo = new QComboBox(m_javaBox);
    m_javaCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_javaCombo->setMinimumContentsLength(28);

    auto* buttonRow = new QHBoxLayout();
    m_javaApply = new QPushButton(tr("使用选中的 Java"), m_javaBox);
    m_javaRefresh = new QPushButton(tr("重新检测"), m_javaBox);
    m_javaApply->setToolTip(tr("写进这个实例：勾上「覆盖 Java 路径」并把路径指过去。\n"
                               "选的是推荐项时仍算「自动选的」，版本变了会跟着换；\n"
                               "选别的就是手选，之后不再被自动流程改写。"));
    m_javaRefresh->setToolTip(tr("重新扫一遍本机 Java（注册表 / 常见目录 / Mojang 托管运行时）。"));
    buttonRow->addWidget(m_javaApply);
    buttonRow->addWidget(m_javaRefresh);
    buttonRow->addStretch(1);

    m_javaHint = ui::makeMuted(QString(), m_javaBox);
    m_javaHint->setWordWrap(true);
    m_javaHint->setTextInteractionFlags(Qt::TextSelectableByMouse);

    boxLayout->addWidget(m_javaNeed);
    boxLayout->addWidget(m_javaCurrent);
    boxLayout->addWidget(m_javaCombo);
    boxLayout->addLayout(buttonRow);
    boxLayout->addWidget(m_javaHint);
    layout->addWidget(m_javaBox);

    connect(m_javaApply, &QPushButton::clicked, this, &MapSettingsWidget::applySelectedJava);
    connect(m_javaRefresh, &QPushButton::clicked, this, [this] { startJavaScan(true); });

    startJavaScan(false);
}

void MapSettingsWidget::startJavaScan(bool forceReload)
{
    if (m_instance == nullptr || m_javaCombo == nullptr)
        return;

    auto* list = APPLICATION->javalist();
    if (list == nullptr) {
        refreshJavaChoices();
        return;
    }
    if (!forceReload && list->isLoaded()) {
        refreshJavaChoices();
        return;
    }
    if (m_javaScanPending)
        return;

    m_javaScanPending = true;
    m_javaApply->setEnabled(false);
    m_javaHint->setText(tr("正在检测本机 Java…"));
    auto task = list->getLoadTask(true);
    if (!task) {
        m_javaScanPending = false;
        refreshJavaChoices();
        return;
    }
    connect(task.get(), &Task::finished, this, [this] {
        m_javaScanPending = false;
        refreshJavaChoices();
    });
    connect(task.get(), &QObject::destroyed, this, [this] {
        if (m_javaScanPending) {
            m_javaScanPending = false;
            refreshJavaChoices();
        }
    });
}

void MapSettingsWidget::refreshJavaChoices()
{
    if (m_instance == nullptr || m_javaCombo == nullptr)
        return;

    auto* settings = m_instance->settings();
    const auto requirement = requirementForInstance(m_instance);
    const auto recommendation = recommend(requirement, collectCandidates());

    if (requirement.isKnown()) {
        const QString source = requirement.source == QLatin1String("meta") ? tr("版本元数据") : tr("版本表");
        m_javaNeed->setText(tr("这个版本需要 Java %1（依据：%2）。").arg(majorsText(requirement.majors), source));
    } else {
        m_javaNeed->setText(tr("判不出这个版本需要哪个 Java，不会自动改动。"));
    }

    const QString path = settings->get("JavaPath").toString();
    const bool overridden = settings->get("OverrideJavaLocation").toBool();
    const QString cached = settings->get("JavaVersion").toString();
    if (path.isEmpty()) {
        m_javaCurrent->setText(tr("当前：未设置（启动时交给 Prism 的自动 Java 流程）"));
    } else {
        const QString prefix = overridden ? tr("实例指定") : tr("跟随全局");
        const QString versionText = cached.isEmpty() ? QString() : tr("（Java %1）").arg(cached);
        m_javaCurrent->setText(tr("当前：%1 %2%3").arg(prefix, QDir::toNativeSeparators(path), versionText));
    }

    m_javaCombo->clear();
    if (recommendation.ok) {
        m_javaCombo->addItem(tr("★ 推荐：%1").arg(describeCandidate(recommendation.chosen)), recommendation.chosen.path);
        m_javaCombo->setItemData(0, QDir::toNativeSeparators(recommendation.chosen.path), Qt::ToolTipRole);
        for (const auto& alternate : recommendation.alternates) {
            m_javaCombo->addItem(describeCandidate(alternate), alternate.path);
            m_javaCombo->setItemData(m_javaCombo->count() - 1, QDir::toNativeSeparators(alternate.path), Qt::ToolTipRole);
        }
    } else {
        m_javaCombo->addItem(tr("没有找到符合要求的 Java"), QString());
    }
    m_javaApply->setEnabled(!m_javaCombo->currentData().toString().isEmpty());
    m_javaHint->setText(recommendation.ok ? recommendation.reason : recommendation.problem);
    m_javaHint->setStyleSheet(QStringLiteral("color: %1;")
                                  .arg(recommendation.ok ? ui::mutedTextColor().name() : ui::warningColorName()));
}

void MapSettingsWidget::applySelectedJava()
{
    if (m_instance == nullptr || m_javaCombo == nullptr)
        return;

    const QString path = m_javaCombo->currentData().toString();
    if (path.isEmpty())
        return;

    const auto requirement = requirementForInstance(m_instance);
    const auto recommendation = recommend(requirement, collectCandidates());

    // 从推荐结果里找回完整的候选信息（major / version / label），别重扫一遍猜
    JavaCandidate chosen;
    bool found = false;
    if (recommendation.ok && recommendation.chosen.path == path) {
        chosen = recommendation.chosen;
        found = true;
    } else if (recommendation.ok) {
        for (const auto& alternate : recommendation.alternates) {
            if (alternate.path == path) {
                chosen = alternate;
                found = true;
                break;
            }
        }
    }
    if (!found)
        return;

    // 选推荐项 → 仍归自动流程管（版本变了会换）；选其它 → 玩家手选，之后不再自动改写
    const bool automatic = recommendation.ok && recommendation.chosen.path == chosen.path;
    QString error;
    if (!applyToInstance(m_instance, chosen, automatic, &error)) {
        m_javaHint->setStyleSheet(QStringLiteral("color: %1;").arg(ui::warningColorName()));
        m_javaHint->setText(error);
        return;
    }
    refreshJavaChoices();
}

void MapSettingsWidget::buildHallsGroup(QWidget* parent, QVBoxLayout* layout)
{
    // ── 主界面：分厅 ──
    auto* hallsBox = new QGroupBox(tr("主界面"), parent);
    auto* hallsLayout = new QVBoxLayout(hallsBox);
    hallsLayout->setSpacing(ui::kSpaceS);

    m_separateHalls = new QCheckBox(tr("地图实例与整合包实例分两个厅显示"), hallsBox);
    m_separateHalls->setToolTip(tr("地图厅只列有 map.json 的实例，整合厅列其余实例。\n"
                                   "关掉后回到一个网格混排全部实例（工具栏上的切换器会隐藏）。"));
    hallsLayout->addWidget(m_separateHalls);
    hallsLayout->addWidget(ui::makeMuted(tr("切换：工具栏右侧的分段控件，或「视图」菜单。"), hallsBox));
    layout->addWidget(hallsBox);
}

void MapSettingsWidget::buildLibraryGroup(QWidget* parent, QVBoxLayout* layout)
{
    // ── 地图库目录 ──
    auto* libraryBox = new QGroupBox(tr("地图库"), parent);
    auto* libraryLayout = new QVBoxLayout(libraryBox);
    libraryLayout->setSpacing(6);

    auto* libraryRow = new QHBoxLayout();
    m_libraryDir = new QLineEdit(libraryBox);
    m_libraryDir->setPlaceholderText(tr("留空则使用数据目录下的 maps"));
    m_libraryDir->setToolTip(tr("导入过的原始压缩包存在这里，重装地图要用。\n"
                                "换成别的位置时旧包不会自动搬。\n\n"
                                "导入对话框里的游戏设置（语言、键位、云、视野…）逐次确认，"
                                "上次的选择会被记住并作为下一次的默认值。"));
    auto* browseLibrary = new QPushButton(tr("浏览…"), libraryBox);
    libraryRow->addWidget(m_libraryDir, 1);
    libraryRow->addWidget(browseLibrary);
    libraryLayout->addLayout(libraryRow);
    connect(browseLibrary, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("选择地图库目录"), m_libraryDir->text());
        if (!dir.isEmpty())
            m_libraryDir->setText(dir);
    });
    layout->addWidget(libraryBox);

    /**
     * 「导入时的游戏设置」不在这个页面里。
     *
     * 那些值只在**新建实例**那一刻有意义，而设置页要提前替未来的某次导入做决定，
     * 玩家看不到"这次导入到底会写什么"。整套控件搬到了导入对话框里（逐次可见、逐次可改），
     * 就在这里不再留一段说明文字 —— 悬空的一段话夹在两个分组之间，既不像设置项，
     * 也没有地方可点（2026-11-29 维护者截图指出）。指路文案放进上面「地图库」的 tooltip。
     */
}

void MapSettingsWidget::buildHallGroup(QWidget* parent, QVBoxLayout* layout)
{
    // ── 大厅 ──
    auto* hallBox = new QGroupBox(tr("地图大厅"), parent);
    auto* hallLayout = new QVBoxLayout(hallBox);
    hallLayout->setSpacing(6);

    auto* hallForm = new QFormLayout();
    hallForm->setContentsMargins(0, 0, 0, 0);

    m_hallEndpoint = new QLineEdit(hallBox);
    m_hallEndpoint->setPlaceholderText(QStringLiteral("https://qtxjbukjyuylqjgiphxs.supabase.co"));
    m_hallEndpoint->setToolTip(tr("留空则使用随包地址；走反向代理时填基地址。"));
    hallForm->addRow(tr("数据地址"), m_hallEndpoint);

    m_hallAnonKey = new QLineEdit(hallBox);
    m_hallAnonKey->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    m_hallAnonKey->setPlaceholderText(tr("留空 = 用随包公开密钥"));
    m_hallAnonKey->setToolTip(tr("站方轮换 anon key 或换反代时填这里；"
                                 "也可以改数据目录下的 maps/hall-provider.override.json（免编译热修）。"));
    hallForm->addRow(tr("访问密钥（可选）"), m_hallAnonKey);

    /**
     * 传输方式。默认 auto：先走 Qt 网络（有代理时最快），一旦被判"连接被掐断"
     * 就自动改用本机浏览器的无头模式 —— 实测这条线路封的是 SNI，
     * 浏览器走 ECH 能过，Qt 的 TLS 栈过不去（见 BrowserFetch.h）。
     */
    m_hallTransport = new QComboBox(hallBox);
    m_hallTransport->addItem(tr("自动"), QStringLiteral("auto"));
    m_hallTransport->addItem(tr("仅网络"), QStringLiteral("network"));
    m_hallTransport->addItem(tr("仅浏览器"), QStringLiteral("browser"));
    m_hallTransport->setItemData(0, tr("先直连；连接被重置时改用本机浏览器取数"), Qt::ToolTipRole);
    m_hallTransport->setItemData(1, tr("只用 Qt 网络栈；有可用代理时最快"), Qt::ToolTipRole);
    m_hallTransport->setItemData(2, tr("只用本机 Edge / Chrome 取数，较慢但能过 SNI 封锁"), Qt::ToolTipRole);
    hallForm->addRow(tr("通道"), m_hallTransport);

    // 大厅出口：auto 会先探活再用（环境变量里的代理常常是别的程序留下的死地址）
    m_hallProxyMode = new QComboBox(hallBox);
    m_hallProxyMode->addItem(tr("自动"), QStringLiteral("auto"));
    m_hallProxyMode->addItem(tr("手动"), QStringLiteral("manual"));
    m_hallProxyMode->addItem(tr("直连"), QStringLiteral("off"));
    m_hallProxyMode->setItemData(0, tr("依次尝试环境变量与系统代理，先探活再用"), Qt::ToolTipRole);
    m_hallProxyMode->setItemData(1, tr("只用下面填写的代理地址"), Qt::ToolTipRole);
    m_hallProxyMode->setItemData(2, tr("不经过任何代理"), Qt::ToolTipRole);
    hallForm->addRow(tr("代理"), m_hallProxyMode);

    m_hallProxyUrl = new QLineEdit(hallBox);
    m_hallProxyUrl->setPlaceholderText(QStringLiteral("http://127.0.0.1:7890"));
    hallForm->addRow(tr("代理地址"), m_hallProxyUrl);

    /**
     * 封面缓存：磁盘上只增不减（内存那份有 LRU，磁盘没有），给一个显式清理入口。
     * 清掉不会丢任何玩家数据 —— 下次打开大厅按需重下（审查 P2-5）。
     */
    auto* coverRow = new QWidget(hallBox);
    auto* coverLayout = new QHBoxLayout(coverRow);
    coverLayout->setContentsMargins(0, 0, 0, 0);
    auto* clearCovers = new QPushButton(tr("清空封面缓存…"), coverRow);
    auto* coverSize = new QLabel(coverRow);
    coverLayout->addWidget(clearCovers);
    coverLayout->addWidget(coverSize, 1);
    hallForm->addRow(tr("封面缓存"), coverRow);

    const auto refreshCoverSize = [coverSize] {
        const QDir dir(MapCoverLoader::instance()->cacheDir());
        const auto files = dir.entryInfoList({ QStringLiteral("*.jpg"), QStringLiteral("*.png") }, QDir::Files);
        qint64 bytes = 0;
        for (const auto& entry : files)
            bytes += entry.size();
        coverSize->setText(tr("%1 个文件，%2 MB")
                               .arg(static_cast<int>(files.size()))
                               .arg(QString::number(bytes / 1024.0 / 1024.0, 'f', 1)));
    };
    refreshCoverSize();

    connect(clearCovers, &QPushButton::clicked, this, [this, refreshCoverSize] {
        const int removed = MapCoverLoader::instance()->clearDiskCache();
        refreshCoverSize();
        m_probeResult->setText(tr("已清空 %1 个封面缓存文件（下次打开大厅会按需重下）。").arg(removed));
    });

    hallLayout->addLayout(hallForm);

    // 「测试连接」：存配置、立刻打一次真查询，把耗时 / 结果 / 走的哪条出口摆出来
    m_hallApi = new HallAPI(this);
    auto* probeRow = new QHBoxLayout();
    m_probeButton = new QPushButton(tr("测试连接"), hallBox);
    m_probeResult = new QLabel(hallBox);
    m_probeResult->setWordWrap(true);
    m_probeResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    probeRow->addWidget(m_probeButton);
    probeRow->addWidget(m_probeResult, 1);
    hallLayout->addLayout(probeRow);
    layout->addWidget(hallBox);

    connect(m_probeButton, &QPushButton::clicked, this, [this] {
        // 先落盘再探测：探测的必须是"这套设置"，不是上一套
        saveSettings();
        m_hallApi->reloadProvider();
        m_probeResult->setText(tr("测试中…"));
        m_probeButton->setEnabled(false);
        m_hallApi->probe();
    });
    connect(m_hallApi, &HallAPI::probeDone, this, [this](bool ok, int elapsedMs, const QString& detail) {
        m_probeButton->setEnabled(true);
        m_probeResult->setText(QStringLiteral("%1 %2 ms · %3")
                                   .arg(ok ? QStringLiteral("✓") : QStringLiteral("✗"))
                                   .arg(elapsedMs)
                                   .arg(detail));
        m_probeResult->setStyleSheet(ok ? QStringLiteral("color: %1;").arg(ui::confidenceColor(Confidence::High).name())
                                        : QStringLiteral("color: %1;").arg(ui::noticeColorName()));
    });
}

void MapSettingsWidget::buildConsoleTabsGroup(QWidget* parent, QVBoxLayout* layout)
{
    // ── 控制台页签 ──
    // 一个地图一个实例，世界/服务器/备注/其他日志这四页在启动器里基本用不上，默认收起。
    auto* tabsBox = new QGroupBox(tr("控制台页签"), parent);
    auto* tabsLayout = new QGridLayout(tabsBox);
    tabsLayout->setSpacing(ui::kSpaceS);
    m_showNotes = new QCheckBox(tr("备注"), tabsBox);
    m_showWorlds = new QCheckBox(tr("世界"), tabsBox);
    m_showServers = new QCheckBox(tr("服务器"), tabsBox);
    m_showOtherLogs = new QCheckBox(tr("其他日志"), tabsBox);
    tabsLayout->addWidget(m_showNotes, 0, 0);
    tabsLayout->addWidget(m_showWorlds, 0, 1);
    tabsLayout->addWidget(m_showServers, 1, 0);
    tabsLayout->addWidget(m_showOtherLogs, 1, 1);
    tabsLayout->addWidget(ui::makeMuted(tr("重开实例窗口后生效。"), tabsBox), 2, 0, 1, 2);
    layout->addWidget(tabsBox);
}

void MapSettingsWidget::buildDiagnosticsGroup(QWidget* parent, QVBoxLayout* layout)
{
    /**
     * ── 诊断 ──
     *
     * 「停在主菜单」「进图黑屏」这两类失败各自只需要一两条关键行，但玩家不知道该发哪个文件
     * （常常发游戏目录的 `latest.log`，而不是启动器的 `Atlas-0.log`；也常忘了实例根的 `agent.log`）。
     * 所以这里给一个按钮，把日志 + 各实例 `map.json` + 当前实例的 `agent.log` + 一份环境报告
     * 打成一个 zip —— 也就是 [07 §2](07-发布清单.md) 的发布阻断项 #1。
     *
     * 实例清单直接列 `instances/` 目录，不走 `InstanceList`：出问题时实例列表本身也可能是不全的。
     */
    auto* diagBox = new QGroupBox(tr("诊断"), parent);
    auto* diagLayout = new QVBoxLayout(diagBox);
    diagLayout->setSpacing(ui::kSpaceS);

    auto* diagRow = new QHBoxLayout();
    auto* exportButton = new QPushButton(tr("导出诊断包…"), diagBox);
    auto* diagResult = new QLabel(diagBox);
    diagResult->setWordWrap(true);
    diagResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    diagRow->addWidget(exportButton);
    diagRow->addWidget(diagResult, 1);
    diagLayout->addLayout(diagRow);
    diagLayout->addWidget(ui::makeMuted(tr("含启动器日志、地图配置与实例环境报告；不含账号与游戏文件，可直接附在 issue 里。"),
                                        diagBox));
    layout->addWidget(diagBox);

    connect(exportButton, &QPushButton::clicked, this, [this, exportButton, diagResult] {
        const QString dataRoot = APPLICATION->dataRoot();
        const QString instancesDir = QDir(dataRoot).absoluteFilePath(QStringLiteral("instances"));

        MapDiagnostics::Input input;
        input.dataRoot = dataRoot;
        for (const QFileInfo& info : QDir(instancesDir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            input.instanceRoots.append(info.absoluteFilePath());

        // 焦点实例 = 这个设置页对应的实例，或主窗口当前选中的那个
        QString focus = m_instance != nullptr ? m_instance->instanceRoot() : QString();
        if (focus.isEmpty()) {
            const QString selected = APPLICATION->settings()->get("SelectedInstance").toString();
            if (!selected.isEmpty())
                focus = QDir(instancesDir).absoluteFilePath(selected);
        }
        input.focusInstanceRoot = focus;

        input.launcherVersion = QStringLiteral("%1.%2.%3")
                                    .arg(BuildConfig.VERSION_MAJOR)
                                    .arg(BuildConfig.VERSION_MINOR)
                                    .arg(BuildConfig.VERSION_PATCH);
        if (!BuildConfig.VERSION_CHANNEL.isEmpty())
            input.launcherVersion += QStringLiteral("（channel: %1）").arg(BuildConfig.VERSION_CHANNEL);
        if (!BuildConfig.LAUNCHER_GIT.isEmpty())
            input.launcherVersion += QStringLiteral("（git: %1）").arg(BuildConfig.LAUNCHER_GIT);

        QStringList javaLines;
        const QString globalJava = APPLICATION->settings()->get("JavaPath").toString();
        javaLines << tr("全局 Java 路径：%1").arg(globalJava.isEmpty() ? tr("（未设置）") : globalJava);
        if (auto* javas = APPLICATION->javalist(); javas != nullptr && javas->isLoaded() && javas->count() > 0) {
            for (int i = 0; i < javas->count(); ++i) {
                const auto install = std::dynamic_pointer_cast<JavaInstall>(javas->at(i));
                if (install == nullptr)
                    continue;
                javaLines << QStringLiteral("- %1 ｜ %2 ｜ %3").arg(install->id.toString(), install->arch, install->path);
            }
        } else {
            javaLines << tr("（还没扫描过 Java 列表，本次只记录全局路径）");
        }
        input.javaSummary = javaLines.join(QLatin1Char('\n'));

        QStringList context;
        context << tr("界面语言：%1").arg(APPLICATION->settings()->get("Language").toString());
        context << tr("分厅显示：%1").arg(APPLICATION->settings()->get("SeparateInstanceHalls").toBool() ? tr("开") : tr("关"));
        context << tr("焦点实例：%1")
                       .arg(focus.isEmpty() ? tr("（无）")
                                            : QDir(dataRoot).relativeFilePath(focus));
        input.extraNotes = context.join(QLatin1Char('\n'));

        const QString defaultPath =
            QDir(QDir(dataRoot).absoluteFilePath(QStringLiteral("diagnostics")))
                .absoluteFilePath(MapDiagnostics::defaultFileName(QDateTime::currentDateTime()));
        const QString outPath = QFileDialog::getSaveFileName(this, tr("保存诊断包"), defaultPath, tr("Zip 压缩包 (*.zip)"));
        if (outPath.isEmpty())
            return;

        exportButton->setEnabled(false);
        diagResult->setText(tr("正在打包…"));
        const QPointer<MapSettingsWidget> guard(this);
        const QPointer<QPushButton> btnGuard(exportButton);
        const QPointer<QLabel> labelGuard(diagResult);
        QThreadPool::globalInstance()->start([input, outPath, guard, btnGuard, labelGuard]() {
            const auto plan = MapDiagnostics::plan(input);
            const auto written = MapDiagnostics::write(plan, outPath);
            const qint64 outBytes = written.has_value() ? QFileInfo(outPath).size() : 0;
            if (auto* appObj = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(
                    appObj,
                    [guard, btnGuard, labelGuard, written, outBytes, outPath]() {
                        if (guard.isNull())
                            return;
                        if (!btnGuard.isNull())
                        btnGuard->setEnabled(true);
                    if (labelGuard.isNull())
                        return;
                    if (!written.has_value()) {
                        labelGuard->setText(MapSettingsWidget::tr("导出失败：%1").arg(written.error()));
                        return;
                    }
                        labelGuard->setText(MapSettingsWidget::tr("已导出 %1 个文件（%2 KB）：%3")
                                                .arg(*written)
                                                .arg(QString::number(outBytes / 1024.0, 'f', 1), outPath));
                    },
                    Qt::QueuedConnection);
            }
        });
    });
}

void MapSettingsWidget::buildGlobalGroups(QWidget* parent, QVBoxLayout* layout)
{
    buildHallsGroup(parent, layout);
    buildLibraryGroup(parent, layout);
    buildHallGroup(parent, layout);
    buildConsoleTabsGroup(parent, layout);
    buildDiagnosticsGroup(parent, layout);
}

void MapSettingsWidget::loadSettings()
{
    const bool overriding = m_instance == nullptr || m_settings->get("OverrideMapBehaviors").toBool();
    if (m_behaviorBox != nullptr && m_behaviorBox->isCheckable()) {
        // 勾选状态变化时让 Qt 自己管子控件的使能，别再手动 setEnabled
        m_behaviorBox->setChecked(overriding);
    }

    m_autoEnter->setChecked(m_settings->get("MapAutoEnter").toBool());
    m_safeExit->setChecked(m_settings->get("MapSafeExit").toBool());
    m_skipPrompt->setChecked(m_settings->get("MapSkipExperimentalPrompt").toBool());
    m_autoJava->setChecked(m_settings->get("MapAutoJava").toBool());
    m_enterDelay->setValue(m_settings->get("MapEnterDelay").toInt());

    if (m_instance != nullptr)
        return;

    m_libraryDir->setText(m_settings->get("MapLibraryDir").toString());
    m_separateHalls->setChecked(m_settings->get("SeparateInstanceHalls").toBool());
    m_hallEndpoint->setText(m_settings->get("MapHallEndpoint").toString());
    m_hallAnonKey->setText(m_settings->get("MapHallAnonKey").toString());
    m_hallTransport->setCurrentIndex(
        std::max(0, m_hallTransport->findData(m_settings->get("MapHallTransport").toString())));
    m_hallProxyMode->setCurrentIndex(
        std::max(0, m_hallProxyMode->findData(m_settings->get("MapHallProxyMode").toString())));
    m_hallProxyUrl->setText(m_settings->get("MapHallProxyUrl").toString());

    m_showNotes->setChecked(m_settings->get("MapConsoleShowNotes").toBool());
    m_showWorlds->setChecked(m_settings->get("MapConsoleShowWorlds").toBool());
    m_showServers->setChecked(m_settings->get("MapConsoleShowServers").toBool());
    m_showOtherLogs->setChecked(m_settings->get("MapConsoleShowOtherLogs").toBool());
}

void MapSettingsWidget::saveSettings()
{
    if (m_instance != nullptr) {
        // 未勾选 = 跟随全局：必须 reset，否则实例里会留下"看起来生效、其实没用"的旧值
        const bool overriding = m_behaviorBox->isChecked();
        m_settings->set("OverrideMapBehaviors", overriding);
        if (overriding) {
            m_settings->set("MapAutoEnter", m_autoEnter->isChecked());
            m_settings->set("MapSafeExit", m_safeExit->isChecked());
            m_settings->set("MapSkipExperimentalPrompt", m_skipPrompt->isChecked());
            m_settings->set("MapAutoJava", m_autoJava->isChecked());
            m_settings->set("MapEnterDelay", m_enterDelay->value());
        } else {
            m_settings->reset("MapAutoEnter");
            m_settings->reset("MapSafeExit");
            m_settings->reset("MapSkipExperimentalPrompt");
            m_settings->reset("MapAutoJava");
            m_settings->reset("MapEnterDelay");
        }
        return;
    }

    m_settings->set("MapAutoEnter", m_autoEnter->isChecked());
    m_settings->set("MapSafeExit", m_safeExit->isChecked());
    m_settings->set("MapSkipExperimentalPrompt", m_skipPrompt->isChecked());
    m_settings->set("MapAutoJava", m_autoJava->isChecked());
    m_settings->set("MapEnterDelay", m_enterDelay->value());
    m_settings->set("MapLibraryDir", m_libraryDir->text().trimmed());
    m_settings->set("SeparateInstanceHalls", m_separateHalls->isChecked());
    m_settings->set("MapHallEndpoint", m_hallEndpoint->text().trimmed());
    m_settings->set("MapHallAnonKey", m_hallAnonKey->text().trimmed());
    m_settings->set("MapHallTransport", m_hallTransport->currentData().toString());
    m_settings->set("MapHallProxyMode", m_hallProxyMode->currentData().toString());
    m_settings->set("MapHallProxyUrl", m_hallProxyUrl->text().trimmed());
    m_settings->set("MapConsoleShowNotes", m_showNotes->isChecked());
    m_settings->set("MapConsoleShowWorlds", m_showWorlds->isChecked());
    m_settings->set("MapConsoleShowServers", m_showServers->isChecked());
    m_settings->set("MapConsoleShowOtherLogs", m_showOtherLogs->isChecked());
    // 改完立刻生效：下一次请求重新探活
    invalidateHallProxyCache();
}

}  // namespace maps
