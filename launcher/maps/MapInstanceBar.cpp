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
#include "MapInstanceBar.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "HallCache.h"
#include "MapHallLink.h"
#include "MapMeta.h"
#include "MapProjectArchive.h"
#include "MapTextUtils.h"
#include "ModPresetDialog.h"
#include "MapNotes.h"
#include "MapRepository.h"
#include "MapStyle.h"
#include "MapTheme.h"
#include "StarRatingWidget.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"

namespace maps {
namespace {

/// 实例 saves/ 下有几个可用存档（有 level.dat 才算）
QStringList scanWorldFolders(const QString& instanceRoot)
{
    QStringList out;
    QDir saves(FS::PathCombine(instanceRoot, ".minecraft", "saves"));
    if (!saves.exists())
        return out;

    const auto entries = saves.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const auto& entry : entries) {
        if (entry.fileName().startsWith(QLatin1Char('.')))
            continue;  // .mcml-backup 之类的内部目录
        if (QFile::exists(FS::PathCombine(entry.absoluteFilePath(), "level.dat")))
            out.append(entry.fileName());
    }
    return out;
}

QString formatPlayTime(qint64 seconds)
{
    if (seconds <= 0)
        return QStringLiteral("0 分钟");
    const qint64 minutes = seconds / 60;
    if (minutes < 60)
        return QStringLiteral("%1 分钟").arg(minutes);
    return QStringLiteral("%1 小时 %2 分").arg(minutes / 60).arg(minutes % 60);
}

QString formatWhen(const QDateTime& when)
{
    if (!when.isValid())
        return QStringLiteral("—");
    return when.toLocalTime().toString(QStringLiteral("MM-dd HH:mm"));
}

/// CTM 的 creators 有两种形态：数组（creators_array）或单个字符串（creator）
QString creatorText(const QJsonValue& value)
{
    if (value.isArray()) {
        QStringList names;
        for (const auto& entry : value.toArray()) {
            const QString name = entry.toString().trimmed();
            if (!name.isEmpty())
                names.append(name);
        }
        return names.join(QStringLiteral(", "));
    }
    return value.toString().trimmed();
}

}  // namespace

MapInstanceBar::MapInstanceBar(QWidget* parent) : QWidget(parent)
{
    buildUi();
    // 与「正常项目」同一档宽度：归档卡少了模组预设/编辑，内容会把侧栏撑窄，
    // 这里兜一个下限，切到归档项目时版式不跳。
    setMinimumWidth(240);
    setVisible(false);
}

void MapInstanceBar::buildUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 6);
    layout->setSpacing(8);

    // ── 上半截：固定高度，不随窗口压缩（按钮永远点得到） ──
    auto* header = new QWidget(this);
    header->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    // ── 中文名（AIO 的 .detail-alias：次要色、居中、不抢主标题） ──
    m_alias = new QLabel(header);
    m_alias->setWordWrap(true);
    m_alias->setAlignment(Qt::AlignHCenter);
    m_alias->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // 换行标签的 sizeHint 会按"一行最长"算，几十字的笔记能把侧栏的 sizeHint 撑到上千像素。
    // 横向按 Ignored 处理：宽度由布局给，高度仍按 forWidth 算。
    m_alias->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_alias->setEnabled(false);
    m_alias->setVisible(false);
    headerLayout->addWidget(m_alias);

    // ── 徽章行（AIO 的 .badges：版本 / 加载器；置信度不在这里，见「地图」页） ──
    m_chipBox = new QWidget(header);
    m_chipRow = new QHBoxLayout(m_chipBox);
    m_chipRow->setContentsMargins(0, 0, 0, 0);
    m_chipRow->setSpacing(4);
    // 首尾各一个 stretch：只有两侧都有弹性空间，chips 才会居中（原来只加尾巴 → 左对齐）
    m_chipRow->addStretch(1);
    m_chipRow->addStretch(1);
    headerLayout->addWidget(m_chipBox);

    // ── 主操作（AIO 的 .side-actions 第一行） ──
    // 侧栏里唯一的强调色按钮：整块界面上「点一下就能进图」这件事只该有一个视觉落点。
    m_launch = ui::makePrimaryButton(tr("进入地图"), header);
    connect(m_launch, &QPushButton::clicked, this, [this] {
        if (m_instanceId.isEmpty())
            return;

        // 已归档：内容已经删掉，主按钮改成「重新安装」，不再尝试启动
        if (m_archived) {
            emit reinstallRequested(m_instanceId);
            return;
        }

        // 一张地图一个主世界：不再提供"选哪个存档"的下拉（2026-11-29 维护者要求去掉）
        emit launchRequested(m_instanceId, m_selectedWorld);
    });
    headerLayout->addWidget(m_launch);

    // 一行两个动作：模组预设 / 编辑实例。
    // 两者同为次要动作、同宽、齐平；编辑入口原在原生操作栏底部（带齿轮图标），
    // 按用户要求上移到这里，去掉图标只留文字。
    m_presets = new QPushButton(tr("模组预设"), header);
    m_presets->setToolTip(tr("按这个实例的 Minecraft 版本与加载器，一次装好一组常用模组。\n"
                             "安装前可以逐条取消勾选，版本由 Modrinth 现查。"));
    m_presets->setVisible(false);
    ui::applySecondaryButton(m_presets);
    connect(m_presets, &QPushButton::clicked, this, [this] {
        if (m_instance != nullptr)
            ModPresetDialog::run(m_instance, this);
    });
    headerLayout->addWidget(m_presets);

    m_edit = new QPushButton(tr("编辑实例"), header);
    m_edit->setToolTip(tr("打开实例窗口的「地图」页：简介 / 评论 / 我的记录 / 启动设置。"));
    m_edit->setVisible(false);
    ui::applySecondaryButton(m_edit);
    connect(m_edit, &QPushButton::clicked, this, [this] {
        if (m_instance != nullptr)
            APPLICATION->showInstanceWindow(m_instance, QStringLiteral("map"));
    });
    headerLayout->addWidget(m_edit);

    m_notice = new QLabel(header);
    m_notice->setWordWrap(true);
    m_notice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_notice->setVisible(false);
    headerLayout->addWidget(m_notice);

    layout->addWidget(header);

    // ── 下半截：评分 / 笔记 / 详情。内容比可视区高时自己滚，不压扁任何一行 ──
    m_scroll = new QScrollArea(this);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_scroll->setMinimumHeight(0);
    // 侧栏背景来自主题 palette，滚动区自己不要刷一层白底
    m_scroll->viewport()->setAutoFillBackground(false);
    m_scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"
                                           "QScrollArea > QWidget > QWidget { background: transparent; }"));

    auto* body = new QWidget(m_scroll);
    body->setAutoFillBackground(false);
    m_bodyLayout = new QVBoxLayout(body);
    m_bodyLayout->setContentsMargins(0, 0, 0, 0);
    m_bodyLayout->setSpacing(8);

    // ── 我的评分（只读；编辑在实例窗口的「地图」页） ──
    m_ratingHead = addSection(tr("我的评分"));
    auto* ratingRow = new QHBoxLayout();
    ratingRow->setContentsMargins(0, 0, 0, 0);
    ratingRow->setSpacing(6);
    m_stars = new StarRatingWidget(body);
    m_stars->setReadOnly(true);
    m_ratingValue = new QLabel(body);
    m_ratingValue->setEnabled(false);
    ratingRow->addWidget(m_stars);
    ratingRow->addWidget(m_ratingValue, 1);
    m_bodyLayout->addLayout(ratingRow);

    // ── 笔记（预览，悬停看全文） ──
    m_noteHead = addSection(tr("笔记"));
    m_note = new QLabel(body);
    m_note->setWordWrap(true);
    m_note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // 同 m_alias：长笔记不参与宽度协商，否则滚动区的 sizeHint 会被它撑爆
    m_note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    // AIO 的 .note-view 是 max-height:168px + 滚动；侧栏折成"最多约 5 行 + 悬停看全文"。
    // 外层已经是滚动区，这里封顶是为了别让一条长笔记把「详情」推到很远。
    m_note->setMaximumHeight(96);
    m_bodyLayout->addWidget(m_note);

    // ── 详情（AIO 的 .kv-list） ──
    m_detailHead = addSection(tr("详情"));
    m_rowsBox = new QWidget(body);
    m_rows = new QGridLayout(m_rowsBox);
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setHorizontalSpacing(10);
    m_rows->setVerticalSpacing(5);
    m_rows->setColumnMinimumWidth(0, 56);
    m_rows->setColumnStretch(1, 1);
    // 垂直方向按 sizeHint 当最小值：内容区滚动，不需要再靠压扁行来腾空间
    m_rowsBox->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    m_bodyLayout->addWidget(m_rowsBox);
    m_bodyLayout->addStretch(1);

    m_scroll->setWidget(body);
    layout->addWidget(m_scroll, 1);
}

QLabel* MapInstanceBar::addSection(const QString& title)
{
    auto* label = new QLabel(title, m_bodyLayout->parentWidget());
    label->setStyleSheet(ui::sectionHeaderStyle());
    m_bodyLayout->addWidget(label);
    return label;
}

void MapInstanceBar::addChip(const QString& text, const QColor& color)
{
    auto* chip = new QLabel(text, m_chipBox);
    chip->setStyleSheet(ui::chipStyle(color));
    chip->setToolTip(text);
    // 插在末尾的 stretch 之前，整行居中
    m_chipRow->insertWidget(m_chipRow->count() - 1, chip);
}

void MapInstanceBar::clearChips()
{
    while (m_chipRow->count() > 0) {
        QLayoutItem* item = m_chipRow->takeAt(0);
        if (QWidget* widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    // 清空会把两端的 stretch 一起删掉，补回来，下次 addChip 仍然居中
    m_chipRow->addStretch(1);
    m_chipRow->addStretch(1);
}

void MapInstanceBar::setRow(const QString& key, const QString& value, const QString& tooltip)
{
    const int row = m_rows->rowCount();
    auto* keyLabel = new QLabel(key, m_rowsBox);
    keyLabel->setEnabled(false);
    auto* valueLabel = new QLabel(value, m_rowsBox);
    // 这里都是短值（时间 / 体积 / 数量），不换行：换行会让 minimumSizeHint 变成 0，
    // 侧栏高度不够时网格就把行压扁，字的下半截被切掉（2026-11-04 真机截图）
    valueLabel->setWordWrap(false);
    valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    if (!tooltip.isEmpty())
        valueLabel->setToolTip(tooltip);

    const int lineHeight = std::max(keyLabel->fontMetrics().lineSpacing(), valueLabel->fontMetrics().lineSpacing());
    keyLabel->setMinimumHeight(lineHeight);
    valueLabel->setMinimumHeight(lineHeight);
    keyLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    valueLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);

    m_rows->addWidget(keyLabel, row, 0, Qt::AlignTop);
    m_rows->addWidget(valueLabel, row, 1, Qt::AlignTop);
}

void MapInstanceBar::clearRows()
{
    while (QLayoutItem* item = m_rows->takeAt(0)) {
        if (QWidget* widget = item->widget())
            widget->deleteLater();
        delete item;
    }
}

void MapInstanceBar::refreshLaunchButton(bool running)
{
    if (m_archived) {
        m_launch->setText(tr("重新安装"));
        m_launch->setEnabled(true);
        return;
    }

    if (running) {
        m_launch->setText(tr("游戏运行中…"));
        m_launch->setEnabled(false);
    } else {
        m_launch->setText(tr("进入地图"));
        m_launch->setEnabled(true);
    }
}

void MapInstanceBar::showEmptyState()
{
    if (m_runningHook)
        QObject::disconnect(m_runningHook);

    m_instanceId.clear();
    m_instance = nullptr;
    m_selectedWorld.clear();
    m_isMapInstance = false;
    m_archived = false;

    clearChips();
    m_alias->setVisible(false);
    m_chipBox->setVisible(false);
    m_notice->setVisible(false);

    // 骨架与「选中一张地图」一致，只是所有操作都点不动
    m_launch->setText(tr("进入地图"));
    m_launch->setEnabled(false);
    m_presets->setVisible(true);
    m_presets->setEnabled(false);
    m_edit->setVisible(true);
    m_edit->setEnabled(false);

    m_stars->setValue(0);
    m_ratingValue->setText(tr("未评分"));
    m_note->setText(tr("还没有笔记 —— 在实例窗口的「地图 → 我的」页里写"));
    m_note->setEnabled(false);
    m_note->setToolTip({});

    // 详情没有数据：整段（标题 + 网格）一起收起来，别留一张空表
    clearRows();
    m_detailHead->setVisible(false);
    m_rowsBox->setVisible(false);
}

bool MapInstanceBar::updateInstance(MinecraftInstance* instance)
{
    if (m_runningHook)
        QObject::disconnect(m_runningHook);

    m_instanceId.clear();
    m_instance = nullptr;
    m_selectedWorld.clear();
    m_isMapInstance = false;

    if (instance == nullptr)
        return false;

    const QString root = instance->instanceRoot();
    const bool isMapInstance = QFile::exists(FS::PathCombine(root, MapMeta::fileName()));
    const bool archived = archive::isArchived(root);
    const QStringList worlds = scanWorldFolders(root);

    // 既不是导入出来的地图、又一个存档都没有 —— 不打扰原生操作栏
    // 例外：已归档的地图仍要显示卡片（否则玩家找不到「重新安装」）
    if (!isMapInstance && worlds.isEmpty() && !archived)
        return false;

    m_instanceId = instance->id();
    m_instance = instance;
    m_isMapInstance = isMapInstance;
    m_archived = archived;
    // 两个次要动作都保留位置：归档后「模组预设」禁用、「编辑实例」仍可用来改评分/笔记，
    // 这样侧栏的宽度与按钮行高度和正常项目一致。
    m_presets->setVisible(isMapInstance);
    m_edit->setVisible(isMapInstance);
    m_presets->setEnabled(!archived);
    m_edit->setEnabled(true);

    clearRows();
    clearChips();
    m_notice->setVisible(false);
    m_alias->setVisible(false);

    if (isMapInstance)
        showMapCard(instance);
    else
        showWorldCard(instance, worlds);

    // 运行状态实时反映到主按钮上，避免"点了没反应"的错觉
    m_runningHook = connect(instance, &BaseInstance::runningStatusChanged, this,
                            [this](bool running) { refreshLaunchButton(running); });
    refreshLaunchButton(instance->isRunning());
    if (!archived && !instance->isRunning() && !instance->canLaunch()) {
        // 缺核心文件 / Java 没配好：直接说清楚，别让玩家点了没反应
        m_launch->setEnabled(false);
        m_launch->setText(tr("需要先补全游戏文件"));
    }

    return true;
}

void MapInstanceBar::showMapCard(MinecraftInstance* instance)
{
    const MapEntry entry = MapRepository::describe(instance);
    const auto& meta = entry.meta;
    const auto& notes = entry.notes;

    // 中文名：有才显示（没有时上面原生名字就是标题）
    if (!notes.alias.isEmpty()) {
        m_alias->setText(notes.alias);
        m_alias->setVisible(true);
    }
    // 从「空占位」切回来时把骨架恢复成可用的
    m_chipBox->setVisible(true);
    m_presets->setEnabled(!m_archived);
    m_edit->setEnabled(true);
    m_detailHead->setVisible(true);
    m_rowsBox->setVisible(true);

    // 徽章：版本 / 加载器
    addChip(meta.version.isKnown() ? meta.version.mcVersion : tr("版本未知"), ui::tagColor());
    // 汉化版与原版是两个实例，名字可能一样 —— 用一枚语言徽章先把它们分开
    if (meta.variant.kind == variant::Kind::Localized)
        addChip(meta.variant.summary(), ui::bodyTextColor());
    // 加载器取实例实际装的组件：Vanilla 也要显示 —— 玩家靠这一格判断"要不要先装 Forge"
    addChip(entry.loaderVersion.isEmpty()
                ? entry.loaderName
                : QStringLiteral("%1 %2").arg(entry.loaderName, entry.loaderVersion),
            ui::bodyTextColor());

    // 归档状态不单独做徽章：分组名（「已完成 / 已归档」）、主按钮（「重新安装」）
    // 和详情里的「归档于」已经说了三遍，第四枚绿标签只会把版本/加载器挤下去。
    // 置信度（LOW / HIGH）只留在导入确认与实例「地图」页；侧栏是日常操作区，不摆判定细节

    // 主世界固定取第一个：不再提供"选哪个存档"的下拉（2026-11-29 维护者要求去掉）
    m_selectedWorld = meta.worlds.isEmpty() ? QString() : meta.worlds.first().folder;

    // 我的评分 / 笔记：与 AIO 详情栏同款（只读）
    m_stars->setValue(notes.rating);
    m_ratingValue->setText(notes.rating > 0 ? notes.ratingText() : tr("未评分"));
    if (notes.note.trimmed().isEmpty()) {
        m_note->setText(tr("还没有笔记 —— 在实例窗口的「地图 → 我的」页里写"));
        m_note->setEnabled(false);
        m_note->setToolTip({});
    } else {
        // 侧栏只有一两行，放不下富文本：把 Markdown 标记压成纯文本再截断。
        // （真正渲染 Markdown 的是实例「地图 → 我的」页里的「预览」。）
        QString preview = text::markdownToPlainSummary(notes.note.trimmed());
        if (preview.size() > 240)
            preview = preview.left(240) + QStringLiteral("…");
        m_note->setText(preview);
        m_note->setEnabled(true);
        m_note->setToolTip(notes.note);
    }

    // 详情：KV 行。
    // 「状态」「存档」「导入于」是导入时的判定留痕，不进日常操作区（完整信息在实例「地图」页）；
    // 这里只留玩家看卡片时真正会用的：玩了多久、上次什么时候、多大、这张图是谁做的。
    const auto& stats = meta.stats;
    setRow(tr("游玩"), formatPlayTime(stats.playSeconds), tr("累计游玩时长（含本次）"));
    setRow(tr("上次"), formatWhen(stats.lastPlayed));
    if (m_archived) {
        const auto info = archive::readInfo(instance->instanceRoot());
        if (info.archivedAt.isValid())
            setRow(tr("归档于"), formatWhen(info.archivedAt), tr("内容已清理，记录与本地库包保留"));
    }
    if (meta.archive.size > 0) {
        setRow(tr("包体积"), QStringLiteral("%1 MB").arg(meta.archive.size / 1024.0 / 1024.0, 0, 'f', 1),
               meta.archive.path);
    }

    // 已关联 CTM 地图：作者 / 系列从本地大厅库补（hall-link.json + hall-cache.json）。
    // 只读本地缓存、不联网 —— 侧栏刷新是同步的，不能在这里等网络。
    const MapHallLink link = MapHallLink::load(instance->instanceRoot());
    if (link.isValid()) {
        const QJsonObject row = HallCache::findListRow(link.slug);
        const QString author = creatorText(row.value(QStringLiteral("creators_array")));
        const QString series = row.value(QStringLiteral("series")).toString().trimmed();
        if (!author.isEmpty())
            setRow(tr("作者"), author, tr("来自 CTM 地图库"));
        if (!series.isEmpty())
            setRow(tr("系列"), series, tr("来自 CTM 地图库"));
    }

    // 风险提示：能提前说清楚的都不要等到进游戏才发现
    QStringList notices;
    if (!meta.experimentalFeatures.isEmpty()) {
        notices.append(tr("⚠ 存档带实验性设置（%1），游戏会先弹一次确认框")
                           .arg(meta.experimentalFeatures.join(QStringLiteral(", "))));
    }
    if (meta.loader.type != QLatin1String("vanilla") && meta.loader.version.isEmpty()) {
        notices.append(tr("⚠ 判定为 %1 存档，但没装加载器 —— 模组方块会被原版删掉").arg(meta.loader.type));
    }
    if (!meta.requiredMods.isEmpty())
        notices.append(tr("⚠ 存档需要 %1 个模组").arg(meta.requiredMods.size()));
    if (meta.requiresExternalModpack)
        notices.append(tr("⚠ 压缩包里没带 mods/，需要自备整合包"));
    if (!meta.version.isKnown()) {
        notices.append(tr("⚠ 版本未判定，进游戏前请先确认版本"));
    }
    if (!notices.isEmpty()) {
        m_notice->setText(notices.join(QStringLiteral("\n")));
        m_notice->setStyleSheet(QStringLiteral("color: %1;").arg(ui::noticeColorName()));
        m_notice->setVisible(true);
    }
}

void MapInstanceBar::showWorldCard(MinecraftInstance* instance, const QStringList& worlds)
{
    // 不是导入出来的实例：版本和加载器同样从组件读（derive 一次就够）
    const MapEntry entry = MapRepository::describe(instance);
    QString version = instance->getPackProfile() != nullptr
                          ? instance->getPackProfile()->getComponentVersion(QStringLiteral("net.minecraft"))
                          : QString();
    if (version.isEmpty())
        version = tr("版本未知");

    m_chipBox->setVisible(true);
    m_presets->setEnabled(!m_archived);
    m_edit->setEnabled(true);
    m_detailHead->setVisible(true);
    m_rowsBox->setVisible(true);
    addChip(version, ui::tagColor());
    addChip(entry.loaderVersion.isEmpty()
                ? entry.loaderName
                : QStringLiteral("%1 %2").arg(entry.loaderName, entry.loaderVersion),
            ui::bodyTextColor());

    // 与地图卡片同一口径：只用第一个存档，不提供下拉
    m_selectedWorld = worlds.isEmpty() ? QString() : worlds.first();

    m_stars->setValue(0);
    m_ratingValue->setText(tr("未评分"));
    m_note->setText(tr("这个实例不是通过「导入地图」创建的：没有版本置信度与游玩统计。"));
    m_note->setEnabled(false);
    m_note->setToolTip({});

    setRow(tr("存档"), tr("%1 个").arg(worlds.size()));

    // 符号表覆盖 / 置信度属于「版本细节」，只在导入确认与实例「地图」页出现，侧栏不提醒
}

}  // namespace maps
