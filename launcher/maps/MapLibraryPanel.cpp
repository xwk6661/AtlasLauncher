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
#include "MapLibraryPanel.h"
#include "MapLibraryDialogs.h"
#include "MapLinkService.h"
#include "MapLibraryWidgets.h"
#include "HallMapPickerDialog.h"

#include "MapTheme.h"
#include "MapStyle.h"
#include "MapReveal.h"
#include "DataVersionTable.h"
#include "FileSystem.h"
#include "HallCache.h"
#include "HallMatcher.h"
#include "MapPackAttach.h"
#include "SeriesNames.h"
#include "MapMeta.h"

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"

#include <QAbstractItemView>
#include <QAction>
#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QRegularExpression>
#include <QLineEdit>
#include <QDesktopServices>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QPainter>
#include <QPolygonF>
#include <QPixmap>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace maps {

using namespace maps::library_ui;

MapLibraryPanel::MapLibraryPanel(QWidget* parent) : QWidget(parent)
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(ui::kSpaceS);

    auto* header = new QHBoxLayout;
    header->setSpacing(ui::kSpaceS);
    auto* title = new QLabel(tr("本地地图库"), this);
    title->setFont(ui::cardTitleFont(title->font()));
    header->addWidget(title);

    m_summary = new QLabel(this);
    m_summary->setEnabled(false);
    m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_summary->setMinimumWidth(0);
    header->addWidget(m_summary, 1);

    auto* openButton = new QPushButton(tr("目录"), this);
    openButton->setToolTip(tr("打开地图库目录（重装用的备份就放在这里）"));
    ui::applySecondaryButton(openButton);
    header->addWidget(openButton);

    auto* refreshButton = new QPushButton(tr("刷新"), this);
    ui::applySecondaryButton(refreshButton);
    header->addWidget(refreshButton);

    m_importButton = new QPushButton(tr("导入选中"), this);
    m_importButton->setEnabled(false);
    ui::applySecondaryButton(m_importButton);
    header->addWidget(m_importButton);

    root->addLayout(header);

    auto* body = new QHBoxLayout;
    body->setSpacing(ui::kSpaceM);

    // 左侧分类栏容器：固定宽度（8.1）。分类名都在 3~8 个字符内，132px 纯属浪费表格的地方，
    // 收到 92px：等宽字体下「MiniGame (  2)」正好放得下，右边表格多出 40px 给地图名。
    auto* catContainer = new QWidget(this);
    catContainer->setFixedWidth(kCategoryBarWidth);
    auto* catLayout = new QVBoxLayout(catContainer);
    catLayout->setContentsMargins(0, 0, 0, 0);
    catLayout->setSpacing(4);

    m_categories = new CategoryList(this);
    m_categories->setFixedWidth(kCategoryBarWidth);
    // 与右侧表格一样去掉原生边框：两者并排时，一个有线一个没线会显得歪
    m_categories->setFrameShape(QFrame::NoFrame);
    // 等宽字体 + 整数号：分类名长短不一，比例字体下每一行的计数永远对不齐（「CTM (9)」vs「MiniGame (2)」）
    m_categories->setFont(categoryFont(font()));
    m_categories->setAcceptDrops(true);
    m_categories->setDragDropMode(QAbstractItemView::DropOnly);
    m_categories->setSelectionMode(QAbstractItemView::SingleSelection);
    // 窄栏里放不下就省略，别让一条横向滚动条吃掉分类栏的高度
    m_categories->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_categories->setTextElideMode(Qt::ElideRight);
    m_categories->setContextMenuPolicy(Qt::CustomContextMenu);
    m_categories->setToolTip(tr("把右边的地图拖到分类上即可归类；右键可新建、重命名或删除分类"));
    static_cast<CategoryList*>(m_categories)->onDropFile = [this](const QString& file, const QString& categoryId) {
        applyCategory(file, categoryId);
    };
    catLayout->addWidget(m_categories, 1);

    auto* catBtnLayout = new QHBoxLayout;
    catBtnLayout->setContentsMargins(0, 0, 0, 0);
    catBtnLayout->setSpacing(4);

    m_addCategoryBtn = new QPushButton(QStringLiteral("+"), this);
    m_addCategoryBtn->setToolTip(tr("新建分类"));
    m_addCategoryBtn->setFixedWidth(44);

    m_delCategoryBtn = new QPushButton(QStringLiteral("-"), this);
    m_delCategoryBtn->setToolTip(tr("删除选中分类（其下地图将移至 Other）"));
    m_delCategoryBtn->setFixedWidth(44);
    m_delCategoryBtn->setEnabled(false);

    catBtnLayout->addWidget(m_addCategoryBtn);
    catBtnLayout->addWidget(m_delCategoryBtn);
    catLayout->addLayout(catBtnLayout);

    body->addWidget(catContainer);

    m_table = new LibraryTable(this);
    m_table->setColumnCount(5);
    m_table->setHorizontalHeaderLabels({ tr("地图"), tr("版本"), tr("语言"), tr("分类"), tr("状态") });
    m_table->verticalHeader()->setVisible(false);
    // 五列都可拖：玩家按自己的屏幕拖宽度，别替他固定死（Stretch / ResizeToContents 都拖不动）
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setMinimumSectionSize(56);
    // 列宽本身可拖，拖动结果记在设置里（不然每次重开对话框都回到默认值）
    restoreColumnState();
    m_columnSaveTimer = new QTimer(this);
    m_columnSaveTimer->setSingleShot(true);
    m_columnSaveTimer->setInterval(400);
    connect(m_columnSaveTimer, &QTimer::timeout, this, &MapLibraryPanel::saveColumnState);
    connect(m_table->horizontalHeader(), &QHeaderView::sectionResized, this, [this] {
        if (m_columnSaveTimer != nullptr)
            m_columnSaveTimer->start();
    });

    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->setShowGrid(false);
    m_table->setDragEnabled(true);
    m_table->setDragDropMode(QAbstractItemView::DragOnly);
    m_table->setMinimumHeight(220);
    m_table->setMinimumWidth(0);
    m_table->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_table->setToolTip(tr("拖动行到左侧分类即可归类；双击导入；点系列行展开/收起；右键改这张图"));
    // 图标位与行同高：折号的竖线要跨行接上（见 kMarkerHeight）
    m_table->setIconSize(QSize(kMarkerWidth, kMarkerHeight));
    ui::tuneTable(m_table, kDefaultRowHeight);
    // 子行要压到 16px：垂直表头的最小高度默认按字体算（约 20），不放开就会被静默钳回 20
    m_table->verticalHeader()->setMinimumSectionSize(kChildRowHeight - 2);
    body->addWidget(m_table, 1);

    root->addLayout(body, 1);

    connect(refreshButton, &QPushButton::clicked, this, &MapLibraryPanel::refresh);
    connect(openButton, &QPushButton::clicked, this, [this] {
        const QString dir = MapLibrary::libraryDir();
        if (!QDir().mkpath(dir)) {
            QMessageBox::warning(this, tr("打开库目录"), tr("无法创建地图库目录：%1").arg(dir));
            return;
        }
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    connect(m_importButton, &QPushButton::clicked, this, [this] {
        const auto selected = m_table->selectionModel()->selectedRows();
        if (selected.isEmpty())
            return;
        auto* first = m_table->item(selected.first().row(), 0);
        if (first == nullptr)
            return;
        // 系列行没有分组键；地图行一律按"这张图"导入（多版本先让玩家挑）
        const QString groupKey = first->data(kGroupKeyRole).toString();
        if (!groupKey.isEmpty())
            importGroup(groupKey);
    });

    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        bool actionable = false;
        for (const auto& index : m_table->selectionModel()->selectedRows()) {
            auto* first = m_table->item(index.row(), 0);
            if (first != nullptr && !first->data(kGroupKeyRole).toString().isEmpty()) {
                actionable = true;
                break;
            }
        }
        m_importButton->setEnabled(actionable);
    });
    connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int) {
        auto* first = m_table->item(row, 0);
        const QString series = first != nullptr ? first->data(kSeriesRole).toString() : QString();
        if (!series.isEmpty())
            toggleSeries(series);
    });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        auto* first = m_table->item(row, 0);
        if (first == nullptr)
            return;
        const QString series = first->data(kSeriesRole).toString();
        if (!series.isEmpty()) {
            // 双击 = 两次 cellClicked（已经切了两个来回）+ 一次这里：再切一次等于"只切一次"
            toggleSeries(series);
            return;
        }
        const QString groupKey = first->data(kGroupKeyRole).toString();
        if (!groupKey.isEmpty())
            importGroup(groupKey);
    });

    connect(m_categories, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || row >= m_categories->count()) {
            m_delCategoryBtn->setEnabled(false);
            return;
        }
        const QString catId = m_categories->item(row)->data(Qt::UserRole).toString();
        m_showAll = catId.isEmpty();
        m_filterCategoryId = catId;
        m_delCategoryBtn->setEnabled(!m_showAll && catId != QLatin1String("other"));
        rebuildTable();
    });

    connect(m_addCategoryBtn, &QPushButton::clicked, this, &MapLibraryPanel::onAddCategoryClicked);
    connect(m_delCategoryBtn, &QPushButton::clicked, this, &MapLibraryPanel::onDeleteCategoryClicked);
    connect(m_categories, &QWidget::customContextMenuRequested, this, &MapLibraryPanel::showCategoryContextMenu);

    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QWidget::customContextMenuRequested, this, &MapLibraryPanel::showItemContextMenu);

    connect(&m_library, &MapLibrary::changed, this, [this] {
        rebuildCategories();
        rebuildTable();
    }, Qt::QueuedConnection);

    /**
     * 别人（实例页 / 导入任务）通过 MapLinkService 改了关联：本页手里的 m_items 是旧快照，
     * 必须重新读盘再重建，否则会出现"库说未确认、实例页说已关联"（[06 §162] 三·3）。
     */
    connect(MapLinkService::instance(), &MapLinkService::changed, this, [this] {
        m_library.reload();
        rebuildCategories();
        rebuildTable();
    }, Qt::QueuedConnection);

    refresh();
}

MapLibraryPanel::~MapLibraryPanel()
{
    // 关窗口时定时器可能还在等那 400ms：这里同步落一次，否则"拖完列宽马上关掉"会丢
    saveColumnState();
}

void MapLibraryPanel::refresh()
{
    m_library.reload();
    rebuildCategories();
    rebuildTable();
}

int MapLibraryPanel::orphanLinkCount() const
{
    // 缓存里没有这张图了 = 站上下架或改了 slug；只在缓存已同步时才算（否则全库都像孤儿）
    return MapLinkService::orphanLinks(m_library.items()).size();
}

int MapLibraryPanel::autoLinkUnassigned()
{
    const int linked = m_library.autoLinkUnassigned();
    if (linked > 0)
        qInfo() << "Map library: 自动关联了" << linked << "个包到 CTM 条目（未确认）";
    return linked;
}

int MapLibraryPanel::normalizeNames(QString* error)
{
    const int changed = m_library.normalizeFileNames(error);
    if (changed > 0)
        refresh();
    return changed;
}

void MapLibraryPanel::restoreColumnState()
{
    auto* header = m_table->horizontalHeader();

    QString saved;
    if (APPLICATION != nullptr && APPLICATION->settings() != nullptr)
        saved = APPLICATION->settings()->get("MapLibraryColumnState").toString();

    if (!saved.isEmpty()) {
        const QByteArray state = QByteArray::fromBase64(saved.toLatin1());
        // restoreState 在列数/版本对不上时返回 false：那就退回默认值，别留下半套宽度
        if (!state.isEmpty() && header->restoreState(state))
            return;
    }

    // 默认宽度按导入对话框的常见宽度配（约 640px 内放得下）：五列加起来 616，
    // 再宽就会一进来就有横向滚动条 —— 玩家拖过一次之后按他的来（存在设置里）
    m_table->setColumnWidth(0, 260);  // 地图（名字最长，给宽一点）
    m_table->setColumnWidth(1, 110);  // 版本
    m_table->setColumnWidth(2, 110);  // 语言 / 来源
    m_table->setColumnWidth(3, 72);   // 分类
    m_table->setColumnWidth(4, 64);   // 状态
}

void MapLibraryPanel::saveColumnState()
{
    if (APPLICATION == nullptr || APPLICATION->settings() == nullptr)
        return;
    const QByteArray state = m_table->horizontalHeader()->saveState().toBase64();
    if (!state.isEmpty())
        APPLICATION->settings()->set("MapLibraryColumnState", QString::fromLatin1(state));
}

void MapLibraryPanel::onAddCategoryClicked()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("新建分类"), tr("分类名称："), QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;

    const QString id = m_library.addCategory(name.trimmed());
    if (id.isEmpty()) {
        QMessageBox::warning(this, tr("新建分类失败"), tr("分类名称无效或已存在同名分类。"));
        return;
    }
}

void MapLibraryPanel::onRenameCategoryClicked()
{
    auto* item = m_categories->currentItem();
    if (item == nullptr)
        return;
    const QString catId = item->data(Qt::UserRole).toString();
    if (catId.isEmpty())
        return;

    const QString oldName = m_library.categoryName(catId);
    bool ok = false;
    const QString newName = QInputDialog::getText(this, tr("重命名分类"), tr("新分类名称："), QLineEdit::Normal, oldName, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName.trimmed() == oldName)
        return;

    if (!m_library.renameCategory(catId, newName.trimmed())) {
        QMessageBox::warning(this, tr("重命名失败"), tr("无法更新分类名称。"));
    }
}

void MapLibraryPanel::onDeleteCategoryClicked()
{
    auto* item = m_categories->currentItem();
    if (item == nullptr)
        return;
    const QString catId = item->data(Qt::UserRole).toString();
    if (catId.isEmpty() || catId == QLatin1String("other"))
        return;

    const QString catName = m_library.categoryName(catId);
    const int count = m_library.count(catId);
    const auto res = QMessageBox::question(
        this, tr("删除分类"),
        tr("确定要删除分类「%1」吗？\n该分类下的 %2 张地图将被移至「Other」分类。").arg(catName).arg(count),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (res != QMessageBox::Yes)
        return;

    if (!m_library.deleteCategory(catId)) {
        QMessageBox::warning(this, tr("删除分类失败"), tr("无法删除该分类。"));
    }
}

void MapLibraryPanel::showCategoryContextMenu(const QPoint& pos)
{
    auto* item = m_categories->itemAt(pos);
    QMenu menu(this);

    auto* addAction = menu.addAction(tr("新建分类..."));
    connect(addAction, &QAction::triggered, this, &MapLibraryPanel::onAddCategoryClicked);

    if (item != nullptr) {
        const QString catId = item->data(Qt::UserRole).toString();
        if (!catId.isEmpty()) {
            auto* renameAction = menu.addAction(tr("重命名分类..."));
            connect(renameAction, &QAction::triggered, this, &MapLibraryPanel::onRenameCategoryClicked);

            if (catId != QLatin1String("other")) {
                auto* delAction = menu.addAction(tr("删除分类"));
                connect(delAction, &QAction::triggered, this, &MapLibraryPanel::onDeleteCategoryClicked);
            }
        }
    }

    menu.exec(m_categories->mapToGlobal(pos));
}

void MapLibraryPanel::rebuildCategories()
{
    const QString previousCat = (m_categories->currentItem() != nullptr)
                                    ? m_categories->currentItem()->data(Qt::UserRole).toString()
                                    : (m_showAll ? QString() : m_filterCategoryId);
    QSignalBlocker blocker(m_categories);
    m_categories->clear();

    // 等宽字体下按「格」对齐：名字左对齐到同一格，计数右对齐到三位 —— 比例字体里做不到，
    // 而这一栏本来就是"扫一眼看每类有几个"，对不齐就只能一行行读。
    // 「全部」写 `ALL`：它是这一列的"第 0 项"，用两个汉字的宽度会永远比下面的英文名宽一截。
    const QString allName = QStringLiteral("ALL");
    int nameCells = displayCells(allName);
    for (const auto& cat : m_library.categories())
        nameCells = qMax(nameCells, displayCells(cat.name));

    const auto makeLabel = [nameCells](const QString& name, int count) {
        return QStringLiteral("%1 (%2)").arg(padToCells(name, nameCells), QString::number(count).rightJustified(3));
    };

    auto* all = new QListWidgetItem(makeLabel(allName, m_library.items().size()), m_categories);
    all->setData(Qt::UserRole, QString());

    int selectedRow = 0;
    int rowIdx = 1;
    for (const auto& cat : m_library.categories()) {
        auto* item = new QListWidgetItem(makeLabel(cat.name, m_library.count(cat.id)), m_categories);
        item->setData(Qt::UserRole, cat.id);
        if (!m_showAll && cat.id == previousCat)
            selectedRow = rowIdx;
        rowIdx++;
    }

    if (selectedRow >= m_categories->count())
        selectedRow = 0;

    m_categories->setCurrentRow(selectedRow);
    const QString currentCatId = m_categories->currentItem() ? m_categories->currentItem()->data(Qt::UserRole).toString() : QString();
    m_showAll = currentCatId.isEmpty();
    m_filterCategoryId = currentCatId;
    m_delCategoryBtn->setEnabled(!currentCatId.isEmpty() && currentCatId != QLatin1String("other"));
}

void MapLibraryPanel::toggleSeries(const QString& series)
{
    if (series.isEmpty())
        return;
    if (m_expandedSeries.contains(series))
        m_expandedSeries.remove(series);
    else
        m_expandedSeries.insert(series);

    // 收起时把选中清掉：被选中的地图行马上要消失，不清会留下一个空选中
    m_table->clearSelection();
    m_table->setCurrentCell(-1, -1);
    rebuildTable();
}

void MapLibraryPanel::rebuildTable()
{
    const auto items = m_showAll ? m_library.items() : m_library.items(m_filterCategoryId);

    m_table->setUpdatesEnabled(false);
    const QSignalBlocker tableBlocker(m_table);

    QString previousFile;
    if (auto* current = m_table->currentItem())
        previousFile = current->data(Qt::UserRole).toString();

    // ── 按「图」归组：同一张图的原版/简中/繁中排在一起 ──
    // 分组键是 MapLibrary::groupKey()：关联了大厅就是 slug，否则是归一化图名。
    // 所以改名不会把同一张图拆成两组；没关联的仍靠名字兜底。
    QStringList order;
    QHash<QString, QList<LibraryItem>> groups;
    for (const auto& item : items) {
        const QString key = item.groupKey();
        if (!groups.contains(key))
            order << key;
        groups[key].append(item);
    }

    const auto groupInstalled = [](const QList<LibraryItem>& list) {
        int count = 0;
        for (const auto& item : list) {
            if (item.installed)
                ++count;
        }
        return count;
    };

    std::sort(order.begin(), order.end(), [&groups, &groupInstalled](const QString& left, const QString& right) {
        const bool leftInstalled = groupInstalled(groups.value(left)) > 0;
        const bool rightInstalled = groupInstalled(groups.value(right)) > 0;
        if (leftInstalled != rightInstalled)
            return leftInstalled;
        const auto& leftItems = groups.value(left);
        const auto& rightItems = groups.value(right);
        const QString leftName = leftItems.isEmpty() ? left : leftItems.first().displayName();
        const QString rightName = rightItems.isEmpty() ? right : rightItems.first().displayName();
        return leftName.localeAwareCompare(rightName) < 0;
    });

    /**
     * 行只有两层：**系列**（可折叠）→ **地图**。
     *
     * 不再铺开「原版 / 简中 / 繁中 / v1.0 / v1.2」这些版本行：那是**导入时**该做的选择
     * （`MapImportDialog` 本来就会问世界、关联与语言），摆在库里只会把一张图撑成四行，
     * 真正要找"我有哪几张图"时反而看不清。所以每张图一行，版本列只写 MC 版本，
     * 语言列只写"中文"或"英文"（二选一：图里只要有一版是中文就写中文，来源进 tooltip）。
     */
    const auto& seriesIndex = hallSeriesIndex();

    QStringList seriesOrder;
    QHash<QString, QStringList> seriesGroups;
    QStringList plainGroups;
    for (const auto& key : order) {
        const QString series = seriesNameFor(groups.value(key), seriesIndex);
        if (series.isEmpty()) {
            plainGroups << key;
            continue;
        }
        if (!seriesGroups.contains(series))
            seriesOrder << series;
        seriesGroups[series] << key;
    }

    const auto seriesInstalled = [&groups, &groupInstalled](const QStringList& members) {
        for (const auto& key : members) {
            if (groupInstalled(groups.value(key)) > 0)
                return true;
        }
        return false;
    };

    std::sort(seriesOrder.begin(), seriesOrder.end(), [&](const QString& left, const QString& right) {
        const bool leftInstalled = seriesInstalled(seriesGroups.value(left));
        const bool rightInstalled = seriesInstalled(seriesGroups.value(right));
        if (leftInstalled != rightInstalled)
            return leftInstalled;
        return left.localeAwareCompare(right) < 0;
    });

    int rowCount = plainGroups.size();
    for (const auto& series : seriesOrder) {
        ++rowCount;  // 系列标题
        if (m_expandedSeries.contains(series))
            rowCount += seriesGroups.value(series).size();
    }

    // 先清空再重建：上一轮的文本留在原地会看起来像"这一行也有那些列"
    m_table->setRowCount(0);
    m_table->clearSpans();
    m_table->setRowCount(rowCount);

    int row = 0;

    /// 一张图一行。`UserRole` 记主条目的文件名（兼容"选中行恢复"），`kGroupKeyRole` 记分组键
    const auto addMapRow = [&](int row, const QString& groupKey, const QList<LibraryItem>& rawList, const QString& series,
                               bool lastInSeries) {
        auto list = rawList;
        std::sort(list.begin(), list.end(), [](const LibraryItem& left, const LibraryItem& right) {
            if (left.variant.isDefault != right.variant.isDefault)
                return left.variant.isDefault;
            const bool leftOriginal = left.variant.kind == variant::Kind::Original;
            const bool rightOriginal = right.variant.kind == variant::Kind::Original;
            if (leftOriginal != rightOriginal)
                return leftOriginal;
            return left.displayName().localeAwareCompare(right.displayName()) < 0;
        });
        const auto& head = list.first();

        QString title = groupTitleFor(list);
        if (!series.isEmpty()) {
            const auto it = seriesIndex.constFind(head.hallSlug);
            const int number = it != seriesIndex.constEnd() ? it->number : 0;
            const QString abbrev = seriesAbbrev(series, number);
            if (!abbrev.isEmpty())
                title = QStringLiteral("[%1] %2").arg(abbrev, title);
        }

        qint64 bytes = 0;
        QStringList installedInstances;
        for (const auto& one : list) {
            bytes += one.bytes;
            installedInstances << one.installedInstances;
        }
        const int installed = groupInstalled(list);

        auto* name = new QTableWidgetItem(title);
        // 与系列行同一个图标位：同组中间几张画「├」，最后一张画「└」，一组图在视觉上
        // 连成一棵树；没有系列的图用空白图标占位，保证各行的"地图名"起点始终对齐
        QPixmap marker = blankPixmap();
        if (!series.isEmpty())
            marker = lastInSeries ? elbowPixmap(ui::mutedTextColor()) : teePixmap(ui::mutedTextColor());
        name->setData(Qt::DecorationRole, marker);
        name->setFont(ui::cardTitleFont(name->font()));
        name->setData(kGroupKeyRole, groupKey);
        name->setData(Qt::UserRole, head.file);
        QString tip = head.path;
        tip += QLatin1String("\n") + tr("%1 个语言版本 · 共 %2").arg(list.size()).arg(humanBytes(bytes));
        if (installed > 0)
            tip += QLatin1String("\n") + tr("已安装 %1 个").arg(installed);
        if (!series.isEmpty())
            tip += QLatin1String("\n") + tr("系列：%1").arg(seriesDisplayName(series));
        name->setToolTip(tip);
        m_table->setItem(row, 0, name);

        // 版本列只写 MC 版本：地图版本属于"导入时选哪个包"，不是列表要回答的问题
        QStringList versions;
        for (const auto& one : list) {
            if (!one.mcVersion.isEmpty() && !versions.contains(one.mcVersion))
                versions << one.mcVersion;
        }
        std::sort(versions.begin(), versions.end(), [](const QString& left, const QString& right) {
            return DataVersionTable::instance().dataVersionFor(left) < DataVersionTable::instance().dataVersionFor(right);
        });
        QString versionText = versions.isEmpty() ? QStringLiteral("—") : versions.mid(0, 2).join(QStringLiteral(" / "));
        if (versions.size() > 2)
            versionText += QStringLiteral(" …");
        auto* versionItem = new QTableWidgetItem(versionText);
        versionItem->setToolTip(versions.isEmpty() ? tr("没有解析出 MC 版本") : tr("MC 版本：%1").arg(versions.join(QStringLiteral("、"))));
        m_table->setItem(row, 1, versionItem);

        // 语言列只回答"有没有中文"：汉化、官中都算中文；来源与包形态进 tooltip
        auto* languageItem = new QTableWidgetItem(groupHasChinese(list) ? tr("中文") : tr("英文"));
        QStringList languageDetail;
        for (const auto& one : list)
            languageDetail << one.variantSummary();
        languageItem->setToolTip(languageDetail.join(QLatin1String("\n")));
        m_table->setItem(row, 2, languageItem);

        QSet<QString> categories;
        for (const auto& one : list)
            categories.insert(one.category);
        auto* categoryItem =
            new QTableWidgetItem(categories.size() == 1 ? m_library.categoryName(head.category) : tr("混合"));
        m_table->setItem(row, 3, categoryItem);

        auto* stateItem = new QTableWidgetItem(installed > 1 ? tr("已装 %1").arg(installed)
                                                             : (installed == 1 ? tr("已安装") : QStringLiteral("—")));
        if (installed > 0) {
            stateItem->setForeground(ui::confidenceColor(Confidence::High));
            stateItem->setToolTip(tr("已安装为实例：%1").arg(installedInstances.join(QStringLiteral("、"))));
        }
        m_table->setItem(row, 4, stateItem);
        m_table->setRowHeight(row, kDefaultRowHeight);
    };

    // ── 系列标题 + 系列内地图 ──
    for (const auto& series : seriesOrder) {
        const auto& members = seriesGroups.value(series);
        const bool expanded = m_expandedSeries.contains(series);

        int installedInSeries = 0;
        for (const auto& key : members)
            installedInSeries += groupInstalled(groups.value(key));

        const QString tip = tr("%1\n%2 张图 · 已装 %3\n点一下%4；右键可整组操作")
                                .arg(seriesDisplayName(series))
                                .arg(members.size())
                                .arg(installedInSeries)
                                .arg(expanded ? tr("收起") : tr("展开"));

        auto* title = new QTableWidgetItem(seriesDisplayName(series));
        title->setData(Qt::DecorationRole, arrowPixmap(expanded, ui::bodyTextColor()));
        title->setFont(ui::cardTitleFont(title->font()));
        title->setFlags(Qt::ItemIsEnabled);
        title->setData(kSeriesRole, series);
        title->setToolTip(tip);
        m_table->setItem(row, 0, title);
        m_table->setRowHeight(row, kDefaultRowHeight);

        /**
         * 系列行是**聚合行**，四列都要填满（只写"1 张"会让整张表看起来缺了半行），
         * 但版本与语言不能写具体值：一个系列常横跨好几个 MC 版本、也常有中英两版，
         * 写其中一两个会让人以为整个系列就是这个版本 / 只有这一种语言。
         * 所以两列都只写「~」，具体值进 tooltip —— 想看单张图的版本，展开就是。
         */
        QStringList seriesVersions;
        QSet<QString> seriesCategories;
        bool seriesHasZh = false;
        bool seriesHasEn = false;
        qint64 seriesBytes = 0;
        for (const auto& key : members) {
            for (const auto& item : groups.value(key)) {
                if (!item.mcVersion.isEmpty() && !seriesVersions.contains(item.mcVersion))
                    seriesVersions << item.mcVersion;
                seriesCategories.insert(item.category);
                if (item.variant.language == variant::Language::SimplifiedChinese ||
                    item.variant.language == variant::Language::TraditionalChinese)
                    seriesHasZh = true;
                else
                    seriesHasEn = true;
                seriesBytes += item.bytes;
            }
        }
        std::sort(seriesVersions.begin(), seriesVersions.end(), [](const QString& left, const QString& right) {
            return DataVersionTable::instance().dataVersionFor(left) < DataVersionTable::instance().dataVersionFor(right);
        });

        auto* seriesVersion = new QTableWidgetItem(seriesVersions.isEmpty() ? QStringLiteral("—") : QStringLiteral("~"));
        seriesVersion->setFlags(Qt::ItemIsEnabled);
        seriesVersion->setForeground(ui::mutedTextColor());
        seriesVersion->setToolTip(seriesVersions.isEmpty() ? tr("这个系列没有解析出 MC 版本")
                                                          : tr("系列内各图用到的 MC 版本：%1")
                                                                .arg(seriesVersions.join(QStringLiteral("、"))));
        m_table->setItem(row, 1, seriesVersion);

        auto* seriesLangItem = new QTableWidgetItem(seriesHasZh || seriesHasEn ? QStringLiteral("~") : QStringLiteral("—"));
        seriesLangItem->setFlags(Qt::ItemIsEnabled);
        seriesLangItem->setForeground(ui::mutedTextColor());
        QStringList languageKinds;
        if (seriesHasZh)
            languageKinds << tr("中文版本");
        if (seriesHasEn)
            languageKinds << tr("英文版本");
        seriesLangItem->setToolTip(languageKinds.isEmpty() ? tr("这个系列没有可判定的语言")
                                                           : tr("系列内含：%1").arg(languageKinds.join(QStringLiteral("、"))));
        m_table->setItem(row, 2, seriesLangItem);

        auto* seriesCategory = new QTableWidgetItem(seriesCategories.size() == 1
                                                        ? m_library.categoryName(*seriesCategories.constBegin())
                                                        : tr("混合"));
        seriesCategory->setFlags(Qt::ItemIsEnabled);
        seriesCategory->setForeground(ui::mutedTextColor());
        m_table->setItem(row, 3, seriesCategory);

        auto* seriesState = new QTableWidgetItem(installedInSeries > 0
                                                     ? tr("已装 %1 · %2 张").arg(installedInSeries).arg(members.size())
                                                     : tr("%1 张").arg(members.size()));
        seriesState->setFlags(Qt::ItemIsEnabled);
        seriesState->setForeground(installedInSeries > 0 ? ui::confidenceColor(Confidence::High) : ui::mutedTextColor());
        seriesState->setToolTip(tr("系列共 %1 张图 · %2 · 已装 %3")
                                    .arg(members.size())
                                    .arg(humanBytes(seriesBytes))
                                    .arg(installedInSeries));
        m_table->setItem(row, 4, seriesState);
        ++row;

        if (!expanded)
            continue;

        for (int index = 0; index < members.size(); ++index) {
            addMapRow(row, members.at(index), groups.value(members.at(index)), series, index + 1 == members.size());
            ++row;
        }
    }

    // ── 不属于任何系列的图，照旧一行一张 ──
    for (const auto& key : plainGroups) {
        addMapRow(row, key, groups.value(key), QString(), true);
        ++row;
    }

    bool restoredSelection = false;
    if (!previousFile.isEmpty()) {
        for (int candidate = 0; candidate < m_table->rowCount(); ++candidate) {
            auto* first = m_table->item(candidate, 0);
            if (first != nullptr && first->data(Qt::UserRole).toString() == previousFile) {
                m_table->selectRow(candidate);
                m_table->setCurrentCell(candidate, 0);
                restoredSelection = true;
                break;
            }
        }
    }

    qint64 total = 0;
    int installed = 0;
    for (const auto& item : items) {
        total += item.bytes;
        if (item.installed)
            ++installed;
    }

    m_summary->setText(tr("%1 个包 · %2 张图 · %3 · 已安装 %4")
                           .arg(items.size())
                           .arg(order.size())
                           .arg(humanBytes(total))
                           .arg(installed));
    m_summary->setToolTip(tr("%1 个压缩包，归为 %2 张图、%3 个系列，共 %4，已安装 %5 个版本\n库目录：%6")
                              .arg(items.size())
                              .arg(order.size())
                              .arg(seriesOrder.size())
                              .arg(humanBytes(total))
                              .arg(installed)
                              .arg(QDir::toNativeSeparators(MapLibrary::libraryDir())));

    m_table->setUpdatesEnabled(true);
    m_importButton->setEnabled(restoredSelection);
}

void MapLibraryPanel::applyCategory(const QString& file, const QString& categoryId)
{
    const bool ok = m_library.setCategory(file, categoryId);
    if (!ok) {
        QMessageBox::warning(this, tr("改分类失败"),
                             tr("无法写入地图库索引：%1").arg(QDir::toNativeSeparators(MapLibrary::indexPath())));
    }
    QTimer::singleShot(0, this, [this] {
        rebuildCategories();
        rebuildTable();
    });
}

void MapLibraryPanel::applyCategoryToGroup(const QString& groupKey, const QString& categoryId)
{
    QStringList files;
    for (const auto& item : m_library.groupItems(groupKey))
        files << item.file;
    if (files.isEmpty())
        return;

    if (!m_library.setCategoryForItems(files, categoryId)) {
        QMessageBox::warning(this, tr("改分类失败"),
                             tr("无法写入地图库索引：%1").arg(QDir::toNativeSeparators(MapLibrary::indexPath())));
        return;
    }
    QTimer::singleShot(0, this, [this] {
        rebuildCategories();
        rebuildTable();
    });
}

}  // namespace maps
