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
#include <QScrollBar>
#include <QTextBrowser>
#include <QDesktopServices>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "HallCache.h"
#include "MapHallLink.h"
#include "MapMeta.h"
#include "MapNotes.h"
#include "MapProjectArchive.h"
#include "MapRepository.h"
#include "MapStyle.h"
#include "MapTextUtils.h"
#include "MapTheme.h"
#include "ModPresetDialog.h"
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

/// 详情区缺值时的占位符：行数必须恒定，缺什么都不能少一行（2026-12-02）
const QString kDash = QStringLiteral("—");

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
            if (auto* widget = item->widget(); widget != nullptr && widget->isHidden())
                continue;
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
            if (auto* widget = item->widget(); widget != nullptr && widget->isHidden())
                continue;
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
    m_notice->setStyleSheet(QStringLiteral("color: %1;").arg(ui::noticeColorName()));
    m_notice->setVisible(false);
    layout->addWidget(m_notice);

    // 从这里往下全部顶对齐：只在最底部留一个 stretch。
    // 曾经在「我的记录」上方也放过一个（11-30，为了让内容少时不留大洞），代价是两块 stretch
    // 均分剩余高度 —— 换实例时笔记行数与详情行数一变，「我的记录」就跟着上下跳
    // （2026-12-02 维护者截图，Torre de Piedra 的长笔记 vs Lacuna Sanctum 的无笔记）。
    // 现在内容从「编辑实例」下面直接排下来，洞留在最底部。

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

    m_note = new QTextBrowser(this);
    m_note->setObjectName(QStringLiteral("mapNotePreview"));
    m_note->setReadOnly(true);
    m_note->setOpenExternalLinks(false);
    connect(m_note, &QTextBrowser::anchorClicked, this, [](const QUrl& url) {
        const QString scheme = url.scheme().toLower();
        if (url.isValid() && (scheme == QLatin1String("http") || scheme == QLatin1String("https")))
            QDesktopServices::openUrl(url);
    });
    m_note->setFrameShape(QFrame::NoFrame);
    m_note->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_note->viewport()->setAutoFillBackground(false);
    m_note->setStyleSheet(QStringLiteral("QTextBrowser#mapNotePreview { background: transparent; border: none; padding: 0; }"));
    m_note->document()->setDocumentMargin(0);
    m_note->setPlaceholderText(tr("还没有笔记"));
    ui::applyOverlayScrollBar(m_note);
    updateNoteHeight();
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
    QLabel* chip = nullptr;
    if (m_activeChipCount < m_chipPool.size()) {
        chip = m_chipPool.at(m_activeChipCount);
    } else {
        chip = new QLabel(m_chipBox);
        m_chipLayout->addWidget(chip);
        m_chipPool.append(chip);
    }
    ++m_activeChipCount;

    const QString style = ui::chipStyle(color);
    if (chip->property("atlasChipStyle").toString() != style) {
        chip->setProperty("atlasChipStyle", style);
        chip->setStyleSheet(style);
    }
    chip->setText(text);
    chip->setToolTip(text);
    chip->setVisible(true);
    // 自定义布局需要重算换行高度
    m_chipLayout->invalidate();
}

void MapInstanceBar::clearChips()
{
    for (int i = 0; i < m_activeChipCount && i < m_chipPool.size(); ++i)
        m_chipPool.at(i)->setVisible(false);
    m_activeChipCount = 0;
    m_chipLayout->invalidate();
}

void MapInstanceBar::setRow(const QString& key, const QString& value, const QString& tooltip, bool optional)
{
    RowWidgets entry;
    if (m_activeRowCount < m_rowPool.size()) {
        entry = m_rowPool.at(m_activeRowCount);
    } else {
        const int row = static_cast<int>(m_rowPool.size());
        entry.key = new QLabel(m_rowsBox);
        entry.key->setEnabled(false);
        entry.value = new QLabel(m_rowsBox);
        // 这里都是短值（时间 / 体积 / 数量），不换行：换行会让 minimumSizeHint 变成 0，
        // 侧栏高度不够时网格就把行压扁，字的下半截被切掉（2026-11-04 真机截图）
        entry.value->setWordWrap(false);
        entry.value->setTextInteractionFlags(Qt::TextSelectableByMouse);

        const int lineHeight = std::max(entry.key->fontMetrics().lineSpacing(), entry.value->fontMetrics().lineSpacing());
        entry.key->setMinimumHeight(lineHeight);
        entry.value->setMinimumHeight(lineHeight);
        entry.key->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        entry.value->setAlignment(Qt::AlignTop | Qt::AlignLeft);

        m_rows->addWidget(entry.key, row, 0, Qt::AlignTop);
        m_rows->addWidget(entry.value, row, 1, Qt::AlignTop);
        m_rowPool.append(entry);
    }

    entry.key->setText(key);
    entry.value->setText(value);
    entry.value->setToolTip(tooltip);
    entry.optional = optional;
    entry.active = true;
    const bool visible = !optional || !m_compact;
    entry.key->setVisible(visible);
    entry.value->setVisible(visible);
    m_rowPool[m_activeRowCount] = entry;
    ++m_activeRowCount;
}

void MapInstanceBar::clearRows()
{
    for (int i = 0; i < m_activeRowCount && i < m_rowPool.size(); ++i) {
        m_rowPool[i].active = false;
        m_rowPool[i].key->setVisible(false);
        m_rowPool[i].value->setVisible(false);
    }
    m_activeRowCount = 0;
}

void MapInstanceBar::updateNoteHeight()
{
    if (m_note == nullptr)
        return;

    // 笔记区固定占 4 行（紧凑态 3 行）：高度不随笔记长短变，「详情」的起始位置才稳，
    // 换实例时整块不上下跳（2026-12-02 维护者要求）。没有笔记时同样留满这块空白。
    const int lines = m_compact ? 3 : 4;
    const int lineHeight = std::max(1, m_note->fontMetrics().lineSpacing());
    m_note->setFixedHeight(lineHeight * lines + 4);
}

void MapInstanceBar::updateNotePreview()
{
    if (m_note == nullptr)
        return;

    updateNoteHeight();

    if (m_noteRaw.isEmpty()) {
        m_note->clear();
        m_note->setEnabled(false);
        m_note->setToolTip({});
        return;
    }

    text::setMarkdownDocument(m_note->document(), m_noteRaw, true);
    if (auto* bar = m_note->verticalScrollBar())
        bar->setValue(0);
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
    for (int i = 0; i < m_activeRowCount && i < m_rowPool.size(); ++i) {
        if (!m_rowPool.at(i).optional)
            continue;
        m_rowPool.at(i).key->setVisible(!compact);
        m_rowPool.at(i).value->setVisible(!compact);
    }
    updateNoteHeight();
}

void MapInstanceBar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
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

    setUpdatesEnabled(false);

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

    setUpdatesEnabled(true);
}

bool MapInstanceBar::updateInstance(MinecraftInstance* instance)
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

    if (instance == nullptr)
        return false;

    const QString root = instance->instanceRoot();
    const bool isMapInstance = QFile::exists(FS::PathCombine(root, MapMeta::fileName()));
    const bool archived = archive::isArchived(root);
    // 地图实例的主世界直接来自 map.json，点击卡片时不必重复遍历 saves/ 目录
    const QStringList worlds = isMapInstance ? QStringList() : scanWorldFolders(root);

    // 既不是导入出来的地图、又一个存档都没有 —— 不打扰原生操作栏。
    // 已归档的**整合包**也走这里：它没有 map.json、内容又被清空，卡片上没有可用信息，
    // 「重新安装」交给原侧栏（2026-12-01 维护者要求）。已归档的**地图**仍有 map.json，
    // 照常显示卡片。
    if (!isMapInstance && worlds.isEmpty())
        return false;

    setUpdatesEnabled(false);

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
    setUpdatesEnabled(true);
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

    // 我的记录：评分 + 笔记 Markdown 预览
    m_stars->setValue(notes.rating);
    m_ratingValue->setText(notes.rating > 0 ? notes.ratingText() : tr("未评分"));
    m_noteRaw = notes.note.trimmed();
    updateNotePreview();

    // 详情：KV 行。只留玩家日常会看的 —— 玩了多久、上次什么时候、多大、什么时候导入的，
    // 以及关联大厅后才有的作者 / 系列。
    // 存档数 / 版本判定置信度 / 上次退出状态 2026-12-02 起不再显示：这三项是"导入时的一次性
    // 结论"，要查去实例「地图」页的简介，摆在这里只占高度、还让每张卡的行数不一样。
    const auto& stats = meta.stats;
    // 每一行都写出来，缺值用「—」占位：详情区的行数必须恒定，
    // 否则换实例时整块内容是"长了还是短了"全看有没有作者/系列（2026-12-02 维护者要求）。
    // 归档实例多一行「归档于」，这是唯一允许的行数差异（它本来就不是普通卡片）。
    setRow(tr("游玩"), formatPlayTime(playSeconds(instance, meta)), tr("累计游玩时长（与实例页、状态栏同一份账）"));
    setRow(tr("上次"), formatWhen(stats.lastPlayed));
    if (m_archived) {
        const auto info = archive::readInfo(instance->instanceRoot());
        if (info.archivedAt.isValid())
            setRow(tr("归档于"), formatWhen(info.archivedAt), tr("内容已清理，记录与本地库包保留"));
    }
    setRow(tr("包体积"),
           meta.archive.size > 0 ? QStringLiteral("%1 MB").arg(meta.archive.size / 1024.0 / 1024.0, 0, 'f', 1) : kDash,
           meta.archive.size > 0 ? meta.archive.path : tr("记录里没有原始包大小"));
    setRow(tr("导入于"),
           meta.importedAt.isValid() ? meta.importedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd")) : kDash,
           meta.importedAt.isValid() ? QString() : tr("记录里没有导入时间"));

    // 已关联 CTM 地图：作者 / 系列从本地大厅库补（hall-link.json + hall-cache.json）。
    // 只读本地缓存、不联网 —— 侧栏刷新是同步的，不能在这里等网络。
    // 没关联或站上没填的作者/系列一律显示「—」，与上面几行同一口径。
    const MapHallLink link = MapHallLink::load(instance->instanceRoot());
    QString author;
    QString series;
    if (link.isValid()) {
        const QJsonObject row = HallCache::findListRow(link.slug);
        author = creatorText(row.value(QStringLiteral("creators_array")));
        series = row.value(QStringLiteral("series")).toString().trimmed();
    }
    const QString hallTip = link.isValid() ? tr("来自 CTM 地图库") : tr("这张图还没有关联到 CTM 地图库");
    setRow(tr("作者"), author.isEmpty() ? kDash : author, hallTip, true);
    setRow(tr("系列"), series.isEmpty() ? kDash : series, hallTip, true);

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

    // 详情只留「游玩」：非地图实例没有 map.json，也就没有判定的置信度 / 退出状态；
    // 存档数从 2026-12-02 起在侧栏不再显示（与地图卡片同一口径）。
    setRow(tr("游玩"), formatPlayTime(playSeconds(instance, entry.meta)),
           tr("累计游玩时长（与实例页、状态栏同一份账）"));

    // 符号表覆盖 / 置信度属于「版本细节」，只在导入确认与实例「地图」页出现，侧栏不提醒
}

}  // namespace maps
