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

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QResizeEvent>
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

QString confidenceText(Confidence confidence)
{
    switch (confidence) {
        case Confidence::High:
            return QObject::tr("高");
        case Confidence::Medium:
            return QObject::tr("中");
        case Confidence::Low:
            break;
    }
    return QObject::tr("低");
}

QString exitText(const QString& lastExit)
{
    if (lastExit == QLatin1String("safe"))
        return QObject::tr("正常");
    if (lastExit == QLatin1String("crash"))
        return QObject::tr("崩溃");
    return QObject::tr("未知");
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

/**
 * 徽章行的流式布局：一行放不下就换行，而不是把最后一枚裁掉。
 *
 * 侧栏只有 240px，四枚徽章（版本 / 语言变体 / 加载器 / 已完成）在中文长
 * 加载器名上会超过宽度。QHBoxLayout 不会换行，QLabel 就被挤得只剩一半；
 * QGridLayout 又写死列数。FlowLayout 是 Qt 官方示例里的做法，这里只实现
 * 需要的部分（间距固定 4，不做对齐拉伸）。
 */
class ChipFlowLayout : public QLayout {
   public:
    explicit ChipFlowLayout(QWidget* parent) : QLayout(parent)
    {
        setContentsMargins(0, 0, 0, 0);
        setSpacing(4);
    }
    ~ChipFlowLayout() override
    {
        while (QLayoutItem* item = takeAt(0))
            delete item;
    }

    void addItem(QLayoutItem* item) override { m_items.append(item); }
    int count() const override { return static_cast<int>(m_items.size()); }
    QLayoutItem* itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem* takeAt(int index) override
    {
        if (index < 0 || index >= m_items.size())
            return nullptr;
        return m_items.takeAt(index);
    }

    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
    void setGeometry(const QRect& rect) override
    {
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }

    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override
    {
        QSize size(0, 0);
        for (const auto* item : m_items) {
            const QSize hint = item->sizeHint();
            size.setWidth(qMax(size.width(), hint.width()));
            size.setHeight(qMax(size.height(), hint.height()));
        }
        return size;
    }

   private:
    int doLayout(const QRect& rect, bool testOnly) const
    {
        int x = rect.x();
        int y = rect.y();
        int lineHeight = 0;
        const int gap = spacing();

        for (auto* item : m_items) {
            const QSize hint = item->sizeHint();
            if (x + hint.width() > rect.right() + 1 && lineHeight > 0) {
                x = rect.x();
                y += lineHeight + gap;
                lineHeight = 0;
            }
            if (!testOnly)
                item->setGeometry(QRect(QPoint(x, y), hint));
            x += hint.width() + gap;
            lineHeight = qMax(lineHeight, hint.height());
        }
        return y + lineHeight - rect.y();
    }

    QList<QLayoutItem*> m_items;
};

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
    layout->setContentsMargins(4, 2, 4, 4);
    // 比上一版紧一档：去掉滚动条与两段标题后，靠间距而不是空白撑版面
    layout->setSpacing(6);

    // ── 徽章行（版本 / 语言 / 加载器 / 已完成）：一行放不下自动换行 ──
    m_chipBox = new QWidget(this);
    m_chipLayout = new ChipFlowLayout(m_chipBox);
    auto chipPolicy = m_chipBox->sizePolicy();
    chipPolicy.setHeightForWidth(true);
    m_chipBox->setSizePolicy(chipPolicy);
    layout->addWidget(m_chipBox);

    // ── 主操作（AIO 的 .side-actions 第一行） ──
    // 侧栏里唯一的强调色按钮：整块界面上「点一下就能进图」这件事只该有一个视觉落点。
    m_launch = ui::makePrimaryButton(tr("进入地图"), this);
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
    layout->addWidget(m_launch);

    // 一行两个动作：模组预设 / 编辑实例。
    // 两者同为次要动作、同宽、齐平；编辑入口原在原生操作栏底部（带齿轮图标），
    // 按用户要求上移到这里，去掉图标只留文字。
    m_presets = new QPushButton(tr("模组预设"), this);
    m_presets->setToolTip(tr("按这个实例的 Minecraft 版本与加载器，一次装好一组常用模组。\n"
                             "安装前可以逐条取消勾选，版本由 Modrinth 现查。"));
    m_presets->setVisible(false);
    ui::applySecondaryButton(m_presets);
    connect(m_presets, &QPushButton::clicked, this, [this] {
        if (m_instance != nullptr)
            ModPresetDialog::run(m_instance, this);
    });
    layout->addWidget(m_presets);

    m_edit = new QPushButton(tr("编辑实例"), this);
    m_edit->setToolTip(tr("打开实例窗口的「地图」页：简介 / 评论 / 我的记录 / 启动设置。"));
    m_edit->setVisible(false);
    ui::applySecondaryButton(m_edit);
    connect(m_edit, &QPushButton::clicked, this, [this] {
        if (m_instance != nullptr)
            APPLICATION->showInstanceWindow(m_instance, QStringLiteral("map"));
    });
    layout->addWidget(m_edit);

    m_notice = new QLabel(this);
    m_notice->setWordWrap(true);
    m_notice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_notice->setVisible(false);
    layout->addWidget(m_notice);

    // 内容少的时候（没有作者/系列、笔记也短），把剩余高度均分到两处，
    // 而不是在「详情」下面留一个大洞（2026-11-30 截图）
    layout->addStretch(1);

    // ── 我的记录：评分 + 笔记合并成一段（原来两个标题占掉两行高度） ──
    m_recordHead = addSection(tr("我的记录"));
    auto* ratingRow = new QHBoxLayout();
    ratingRow->setContentsMargins(0, 0, 0, 0);
    ratingRow->setSpacing(6);
    m_stars = new StarRatingWidget(this);
    m_stars->setReadOnly(true);
    m_ratingValue = new QLabel(this);
    m_ratingValue->setEnabled(false);
    ratingRow->addWidget(m_stars);
    ratingRow->addWidget(m_ratingValue, 1);
    layout->addLayout(ratingRow);

    m_note = new QLabel(this);
    m_note->setObjectName(QStringLiteral("mapNotePreview"));
    // 换行由 `elideToLines` 按像素宽度算好，这里不能再让 QLabel 自己折行：
    // 两者叠加会在行尾留下半行空白，也会让"最多 3 行"失效。
    m_note->setWordWrap(false);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_note->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(m_note);

    // ── 详情（AIO 的 .kv-list） ──
    m_detailHead = addSection(tr("详情"));
    m_rowsBox = new QWidget(this);
    m_rows = new QGridLayout(m_rowsBox);
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setHorizontalSpacing(10);
    m_rows->setVerticalSpacing(4);
    m_rows->setColumnMinimumWidth(0, 56);
    m_rows->setColumnStretch(1, 1);
    m_rowsBox->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    layout->addWidget(m_rowsBox);
    layout->addStretch(1);
}

QLabel* MapInstanceBar::addSection(const QString& title)
{
    auto* label = new QLabel(title, this);
    label->setStyleSheet(ui::sectionHeaderStyle());
    static_cast<QVBoxLayout*>(layout())->addWidget(label);
    return label;
}

void MapInstanceBar::addChip(const QString& text, const QColor& color)
{
    auto* chip = new QLabel(text, m_chipBox);
    chip->setStyleSheet(ui::chipStyle(color));
    chip->setToolTip(text);
    m_chipLayout->addWidget(chip);
    // 自定义布局的 addItem 不会替我们重算换行高度
    m_chipLayout->invalidate();
}

void MapInstanceBar::clearChips()
{
    while (QLayoutItem* item = m_chipLayout->takeAt(0)) {
        if (QWidget* widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    m_chipLayout->invalidate();
}

void MapInstanceBar::setRow(const QString& key, const QString& value, const QString& tooltip, bool optional)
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
    if (optional) {
        m_optionalRows.append(keyLabel);
        m_optionalRows.append(valueLabel);
        keyLabel->setVisible(!m_compact);
        valueLabel->setVisible(!m_compact);
    }
}

void MapInstanceBar::clearRows()
{
    while (QLayoutItem* item = m_rows->takeAt(0)) {
        if (QWidget* widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    m_optionalRows.clear();
}

void MapInstanceBar::updateNotePreview()
{
    if (m_note == nullptr)
        return;

    const int lines = m_compact ? 2 : 3;
    if (m_noteRaw.isEmpty()) {
        m_note->setText(tr("还没有笔记 —— 在实例窗口的「地图 → 我的」页里写"));
        m_note->setEnabled(false);
        m_note->setToolTip({});
        return;
    }

    const int available = m_note->width() > 40 ? m_note->width() : qMax(120, width() - 16);
    m_note->setText(text::elideToLines(m_noteRaw, m_note->font(), available, lines));
    m_note->setEnabled(true);
    m_note->setToolTip(m_noteRaw);
}

void MapInstanceBar::updateCompactMode()
{
    // 卡片本身被压到 340px 以下时（窗口矮 / 侧栏被别的条目挤），
    // 收掉次要行并让笔记少一行；宁可少显示，也不要让任何一行只露出半截。
    // 阈值要低于正常内容的 sizeHint（约 380px），否则自然高度也会被误判成紧凑态。
    const bool compact = height() > 0 && height() < 340;
    if (compact == m_compact)
        return;

    m_compact = compact;
    for (auto* widget : m_optionalRows)
        widget->setVisible(!compact);
    updateNotePreview();
}

void MapInstanceBar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateNotePreview();
    updateCompactMode();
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
    m_aliasText.clear();
    m_noteRaw.clear();

    clearChips();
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
    updateNotePreview();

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
    m_aliasText.clear();
    m_noteRaw.clear();

    if (instance == nullptr)
        return false;

    const QString root = instance->instanceRoot();
    const bool isMapInstance = QFile::exists(FS::PathCombine(root, MapMeta::fileName()));
    const bool archived = archive::isArchived(root);
    const QStringList worlds = scanWorldFolders(root);

    // 既不是导入出来的地图、又一个存档都没有 —— 不打扰原生操作栏。
    // 已归档的**整合包**也走这里：它没有 map.json、内容又被清空，卡片上没有可用信息，
    // 「重新安装」交给原侧栏（2026-12-01 维护者要求）。已归档的**地图**仍有 map.json，
    // 照常显示卡片。
    if (!isMapInstance && worlds.isEmpty())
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

    updateCompactMode();
    return true;
}

void MapInstanceBar::showMapCard(MinecraftInstance* instance)
{
    const MapEntry entry = MapRepository::describe(instance);
    const auto& meta = entry.meta;
    const auto& notes = entry.notes;

    // 别名由主窗口放在实例名下面（顶部图标那一行），卡片里不再重复
    m_aliasText = notes.alias;

    // 从「空占位」切回来时把骨架恢复成可用的
    m_chipBox->setVisible(true);
    m_presets->setEnabled(!m_archived);
    m_edit->setEnabled(true);
    m_detailHead->setVisible(true);
    m_rowsBox->setVisible(true);

    // 徽章：版本 / 语言 / 加载器 / 已完成
    addChip(meta.version.isKnown() ? meta.version.mcVersion : tr("版本未知"), ui::tagColor());
    // 汉化版与原版是两个实例，名字可能一样 —— 用一枚语言徽章先把它们分开
    if (meta.variant.kind == variant::Kind::Localized)
        addChip(meta.variant.summary(), ui::bodyTextColor());
    // 加载器取实例实际装的组件：Vanilla 也要显示 —— 玩家靠这一格判断"要不要先装 Forge"
    addChip(entry.loaderVersion.isEmpty()
                ? entry.loaderName
                : QStringLiteral("%1 %2").arg(entry.loaderName, entry.loaderVersion),
            ui::bodyTextColor());
    // 归档状态放最后一枚：分组名与主按钮已经说过，但侧栏里一眼能看到更省事；
    // 徽章行会换行，不会把版本/加载器挤掉（2026-11-30 维护者确认加回）
    if (m_archived)
        addChip(tr("已完成"), ui::successColor());

    // 主世界固定取第一个：不再提供"选哪个存档"的下拉（2026-11-29 维护者要求去掉）
    m_selectedWorld = meta.worlds.isEmpty() ? QString() : meta.worlds.first().folder;

    // 我的记录：评分 + 笔记预览
    m_stars->setValue(notes.rating);
    m_ratingValue->setText(notes.rating > 0 ? notes.ratingText() : tr("未评分"));
    m_noteRaw.clear();
    if (!notes.note.trimmed().isEmpty()) {
        // 侧栏只有两三行，放不下富文本：把 Markdown 标记压成纯文本再按宽度截断。
        // （真正渲染 Markdown 的是实例「地图 → 我的」页里的「预览」。）
        m_noteRaw = text::markdownToPlainSummary(notes.note.trimmed());
    }
    updateNotePreview();

    // 详情：KV 行。
    // 前半段是玩家日常会看的：玩了多久、上次什么时候、多大；
    // 后半段（存档数 / 导入于 / 置信度 / 上次退出）用来补齐不同实例的行数差，
    // 免得没有作者/系列的地图在侧栏底部空一大块。完整信息仍在实例「地图」页。
    const auto& stats = meta.stats;
    setRow(tr("游玩"), formatPlayTime(playSeconds(instance, meta)), tr("累计游玩时长（与实例页、状态栏同一份账）"));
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
    // 下面四行是「详情」的固定补位：不同实例的详情行数差别很大（有没有作者/系列、
    // 是否归档），只靠可选行会让侧栏底部空一大块。存档数 / 导入时间 / 判定置信度 /
    // 上次退出状态 每张地图都有，既填满版面，也确实是卡片上有用的信息。
    setRow(tr("存档"), tr("%1 个").arg(meta.worlds.size()));
    if (meta.importedAt.isValid())
        setRow(tr("导入于"), meta.importedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd")));
    setRow(tr("置信度"), confidenceText(meta.version.confidence), tr("版本判定的置信度"));
    setRow(tr("上次退出"), exitText(meta.stats.lastExit));

    // 已关联 CTM 地图：作者 / 系列从本地大厅库补（hall-link.json + hall-cache.json）。
    // 只读本地缓存、不联网 —— 侧栏刷新是同步的，不能在这里等网络。
    const MapHallLink link = MapHallLink::load(instance->instanceRoot());
    if (link.isValid()) {
        const QJsonObject row = HallCache::findListRow(link.slug);
        const QString author = creatorText(row.value(QStringLiteral("creators_array")));
        const QString series = row.value(QStringLiteral("series")).toString().trimmed();
        if (!author.isEmpty())
            setRow(tr("作者"), author, tr("来自 CTM 地图库"), true);
        if (!series.isEmpty())
            setRow(tr("系列"), series, tr("来自 CTM 地图库"), true);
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
    if (m_archived)
        addChip(tr("已归档"), ui::successColor());

    // 与地图卡片同一口径：只用第一个存档，不提供下拉
    m_selectedWorld = worlds.isEmpty() ? QString() : worlds.first();

    m_stars->setValue(0);
    m_ratingValue->setText(tr("未评分"));
    m_noteRaw.clear();
    updateNotePreview();

    setRow(tr("存档"), tr("%1 个").arg(worlds.size()));

    // 符号表覆盖 / 置信度属于「版本细节」，只在导入确认与实例「地图」页出现，侧栏不提醒
}

}  // namespace maps
