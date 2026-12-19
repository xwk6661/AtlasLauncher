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

QString MapLibraryPanel::groupTitleFor(const QList<LibraryItem>& list) const
{
    if (list.isEmpty())
        return {};

    // 改名是「整组写」的，所以组里任意一条带 title 就是这张图现在的名字；
    // 全都空着才回落到自动推断。这一条必须排在站上标准名之前 ——
    // 否则关联了大厅的组怎么改都改不动（站上的名字会一直盖住玩家的选择）。
    for (const auto& item : list) {
        if (!item.title.isEmpty())
            return item.title;
    }

    int headIndex = 0;
    for (int i = 0; i < list.size(); ++i) {
        if (list.at(i).variant.isDefault) {
            headIndex = i;
            break;
        }
    }
    const auto& head = list.at(headIndex);

    QString groupTitle = head.displayName();
    if (!head.hallSlug.isEmpty()) {
        const auto hallRow = HallCache::findListRow(head.hallSlug);
        const QString hallName = hallRow.value(QStringLiteral("name")).toString();
        if (!hallName.isEmpty())
            groupTitle = hallName;
    }
    static const QRegularExpression bySuffix(QStringLiteral("\\s*[-–—]\\s*by\\s+.*$"),
                                            QRegularExpression::CaseInsensitiveOption);
    groupTitle.remove(bySuffix);
    return groupTitle.isEmpty() ? head.displayName() : groupTitle;
}

void MapLibraryPanel::renameGroup(const QString& groupKey, const QString& currentTitle)
{
    const auto list = m_library.groupItems(groupKey);
    if (list.isEmpty())
        return;

    bool ok = false;
    const QString text = QInputDialog::getText(this, tr("重命名这张图"),
                                               tr("它在地图库里叫什么（留空 = 恢复自动推断）。\n"
                                                  "只改显示名：不动文件名、不动分组，同组的几个语言版本也不会被拆开。"),
                                               QLineEdit::Normal, currentTitle, &ok);
    if (!ok)
        return;

    QStringList files;
    for (const auto& item : list)
        files << item.file;
    if (!m_library.setTitleForItems(files, text)) {
        QMessageBox::warning(this, tr("重命名失败"),
                             tr("无法写入地图库索引：%1").arg(QDir::toNativeSeparators(MapLibrary::indexPath())));
    }
}

void MapLibraryPanel::renameItem(const QString& file)
{
    LibraryItem item;
    bool found = false;
    for (const auto& candidate : m_library.items()) {
        if (candidate.file == file) {
            item = candidate;
            found = true;
            break;
        }
    }
    if (!found)
        return;

    bool ok = false;
    const QString text = QInputDialog::getText(this, tr("重命名这张图"),
                                               tr("它在地图库里叫什么（留空 = 恢复自动推断）。\n"
                                                  "只改显示名：不动文件名，也不影响识别出来的版本与语言。"),
                                               QLineEdit::Normal, item.displayName(), &ok);
    if (!ok)
        return;
    if (!m_library.setTitle(file, text)) {
        QMessageBox::warning(this, tr("重命名失败"),
                             tr("无法写入地图库索引：%1").arg(QDir::toNativeSeparators(MapLibrary::indexPath())));
    }
}

void MapLibraryPanel::showItemContextMenu(const QPoint& pos)
{
    // `customContextMenuRequested` 给的坐标**已经是视口坐标**（和 itemAt / indexAt 同一套）。
    // 之前又按"表格坐标"映射了一次，于是整体上移一个表头（32px）：右键 A 行会弹出 A 上一行
    // 的菜单 —— 组标题与子行的菜单不同，表现出来就是"点了这个、管的是那个"。
    const QPoint viewportPos = pos;
    const QPoint globalPos = m_table->viewport()->mapToGlobal(viewportPos);

    // 用 indexAt 而不是 itemAt：组标题只有 0/3/4 三列有 item，右键点在「版本」列
    // 这种空格子上时 itemAt 会是 nullptr，菜单就"点了没反应"
    const QModelIndex index = m_table->indexAt(viewportPos);
    if (!index.isValid())
        return;
    auto* first = m_table->item(index.row(), 0);
    if (first == nullptr)
        return;

    // 系列行：只有展开/收起与打开目录，别把地图那一套操作套到系列上
    const QString series = first->data(kSeriesRole).toString();
    if (!series.isEmpty()) {
        showSeriesContextMenu(series, globalPos);
        return;
    }

    const QString groupKey = first->data(kGroupKeyRole).toString();
    if (!groupKey.isEmpty()) {
        showGroupContextMenu(groupKey, globalPos);
        return;
    }

    const QString file = first->data(Qt::UserRole).toString();
    if (file.isEmpty())
        return;

    showStandaloneMenu(file, globalPos);
}

void MapLibraryPanel::showGroupContextMenu(const QString& groupKey, const QPoint& globalPos)
{
    const auto list = m_library.groupItems(groupKey);
    if (list.isEmpty())
        return;

    // 默认版本：玩家标过 default 的就是它，否则按组内顺序（原版在前）
    const LibraryItem* defaultItem = &list.first();
    for (const auto& item : list) {
        if (item.variant.isDefault) {
            defaultItem = &item;
            break;
        }
    }

    int installed = 0;
    qint64 bytes = 0;
    QStringList files;
    for (const auto& item : list) {
        files << item.file;
        bytes += item.bytes;
        if (item.installed)
            ++installed;
    }

    QMenu menu(this);
    auto* info = menu.addAction(tr("%1 · %2 个版本 · %3 · 已装 %4")
                                    .arg(defaultItem->displayName())
                                    .arg(list.size())
                                    .arg(humanBytes(bytes))
                                    .arg(installed));
    info->setEnabled(false);
    menu.addSeparator();

    QAction* importAction = menu.addAction(tr("导入"));
    connect(importAction, &QAction::triggered, this, [this, groupKey] { importGroup(groupKey); });

    QAction* renameAction = menu.addAction(tr("重命名…"));
    connect(renameAction, &QAction::triggered, this,
            [this, groupKey, current = groupTitleFor(list)] { renameGroup(groupKey, current); });

    /**
     * 语言标签与地图版本是**每个包**的属性。一张图一行之后，组里的几个语言版本没有
     * 自己的行了，"独立图"那套菜单能改、组里这两项却够不着（11-22 改版漏的，[06 §113]）。
     * 组里只有一个包就直连（多数情况），两个以上先选**哪个包** —— 子菜单里写字**文件名**，
     * 不写 `v1.0 简中`：那个标签是"版本 + 语言"，同组的两个汉化包会完全相同（用户看到
     * 两个一模一样的条目，以为在选语言/版本，其实是在选包，[06 §115]）。
     */
    const auto addPerFileEditor = [&](const QString& label, void (MapLibraryPanel::*editor)(const QString&)) {
        if (list.size() == 1) {
            QAction* action = menu.addAction(label);
            connect(action, &QAction::triggered, this, [this, file = list.first().file, editor] { (this->*editor)(file); });
            return;
        }
        QMenu* perFile = menu.addMenu(label);
        for (const auto& item : list) {
            QAction* action = perFile->addAction(item.file);
            connect(action, &QAction::triggered, this, [this, file = item.file, editor] { (this->*editor)(file); });
        }
    };
    addPerFileEditor(tr("语言标签…"), &MapLibraryPanel::editVariant);
    addPerFileEditor(tr("地图版本…"), &MapLibraryPanel::editMapVersion);

    // 整组改分类：组标题上只有一份分类，子行改分类没有意义（会立刻变「混合」）
    QMenu* categoryMenu = menu.addMenu(tr("类别"));
    for (const auto& category : m_library.categories()) {
        QAction* action = categoryMenu->addAction(category.name);
        action->setCheckable(true);
        action->setChecked(defaultItem->category == category.id);
        connect(action, &QAction::triggered, this,
                [this, groupKey, id = category.id] { applyCategoryToGroup(groupKey, id); });
    }

    if (defaultItem->hallSlug.isEmpty()) {
        QAction* link = menu.addAction(tr("关联到 CTM 地图条目…"));
        connect(link, &QAction::triggered, this, [this, files] { pickHallMap(files); });
    } else {
        QAction* relink = menu.addAction(tr("更换 CTM 地图关联…"));
        connect(relink, &QAction::triggered, this, [this, files] { pickHallMap(files); });
        QAction* unlink = menu.addAction(tr("解除 CTM 地图关联"));
        connect(unlink, &QAction::triggered, this, [this, files] { MapLinkService::instance()->unlinkLibraryFiles(files); });
    }

    menu.addSeparator();

    QAction* openAction = menu.addAction(tr("打开所在目录"));
    connect(openAction, &QAction::triggered, this, [this, defaultItem] {
        revealInExplorer(QFileInfo(QDir(MapLibrary::libraryDir()), defaultItem->file).absoluteFilePath());
    });

    QAction* deleteAction = menu.addAction(tr("删除全部版本…"));
    menu.insertSeparator(deleteAction);
    connect(deleteAction, &QAction::triggered, this, [this, files] { deleteMaps(files); });

    menu.exec(globalPos);
}

void MapLibraryPanel::editMapVersion(const QString& file)
{
    QString current;
    for (const auto& item : m_library.items()) {
        if (item.file == file) {
            current = item.mapVersion;
            break;
        }
    }

    bool ok = false;
    const QString text = QInputDialog::getText(this, tr("地图版本"),
                                               tr("这张图自己的版本号（例如 1.0、1.2.3）。\n"
                                                  "留空 = 按 1.0 显示。"),
                                               QLineEdit::Normal,
                                               current.isEmpty() ? QStringLiteral("1.0") : current, &ok);
    if (!ok)
        return;
    if (!m_library.setMapVersion(file, text)) {
        QMessageBox::warning(this, tr("改版本失败"),
                             tr("无法写入地图库索引：%1").arg(QDir::toNativeSeparators(MapLibrary::indexPath())));
    }
}

void MapLibraryPanel::showStandaloneMenu(const QString& file, const QPoint& globalPos)
{
    LibraryItem item;
    bool found = false;
    for (const auto& candidate : m_library.items()) {
        if (candidate.file == file) {
            item = candidate;
            found = true;
            break;
        }
    }
    if (!found)
        return;

    const QString path = QFileInfo(QDir(MapLibrary::libraryDir()), file).absoluteFilePath();

    QMenu menu(this);
    QAction* importAction = menu.addAction(tr("导入"));
    menu.addSeparator();

    QAction* renameAction = menu.addAction(tr("重命名…"));
    QAction* variantAction = menu.addAction(tr("语言标签…"));
    QAction* versionAction = menu.addAction(tr("地图版本…"));

    // 类别：直接在这里改，不用把行拖到左边
    QMenu* categoryMenu = menu.addMenu(tr("类别"));
    for (const auto& category : m_library.categories()) {
        QAction* action = categoryMenu->addAction(category.name);
        action->setCheckable(true);
        action->setChecked(category.id == item.category);
        connect(action, &QAction::triggered, this, [this, file, id = category.id] { applyCategory(file, id); });
    }

    // 所属图：这张包算到哪张图下面（空 = 独立成图）
    QMenu* groupMenu = menu.addMenu(tr("所属图"));
    QAction* standalone = groupMenu->addAction(tr("独立成图（不关联）"));
    standalone->setCheckable(true);
    standalone->setChecked(item.hallSlug.isEmpty());
    connect(standalone, &QAction::triggered, this, [this, file] { MapLinkService::instance()->unlinkLibraryFiles({ file }); });

    groupMenu->addSeparator();
    // 现有图组：有大厅关联的按 slug 挂，没有的按英文名（本地分组）合
    QHash<QString, QString> slugNames;     // slug -> 显示名
    QHash<QString, QString> localNames;    // englishName -> 显示名
    for (const auto& candidate : m_library.items()) {
        if (!candidate.hallSlug.isEmpty()) {
            if (!slugNames.contains(candidate.hallSlug))
                slugNames.insert(candidate.hallSlug, candidate.displayName());
        } else if (!candidate.englishName.isEmpty()) {
            if (!localNames.contains(candidate.englishName))
                localNames.insert(candidate.englishName, candidate.displayName());
        }
    }

    QList<QString> slugs = slugNames.keys();
    std::sort(slugs.begin(), slugs.end(), [&slugNames](const QString& left, const QString& right) {
        return slugNames.value(left).localeAwareCompare(slugNames.value(right)) < 0;
    });
    for (const auto& slug : slugs) {
        QAction* action = groupMenu->addAction(tr("%1（%2）").arg(slugNames.value(slug), slug));
        action->setCheckable(true);
        action->setChecked(slug == item.hallSlug);
        connect(action, &QAction::triggered, this,
                [this, file, slug] { MapLinkService::instance()->linkLibraryFiles({ file }, slug); });
    }

    QList<QString> locals = localNames.keys();
    std::sort(locals.begin(), locals.end(), [&localNames](const QString& left, const QString& right) {
        return localNames.value(left).localeAwareCompare(localNames.value(right)) < 0;
    });
    for (const auto& name : locals) {
        QAction* action = groupMenu->addAction(tr("%1（本地分组）").arg(localNames.value(name)));
        connect(action, &QAction::triggered, this, [this, file, name] {
            // 本地分组的键是英文名：先解除大厅关联，再把英文名对齐，两条命令都走原子写
            MapLinkService::instance()->unlinkLibraryFiles({ file });
            m_library.setEnglishName(file, name);
        });
    }

    /**
     * CTM 地图站关联放在**顶层**，不再藏进「所属图」。
     *
     * 对 CTM 这类图来说，"它对应站上的哪一条"是最常做的一件事；
     * 关联之后子菜单里那几条「现有分组」依然可用（那是本地合并，不是站上关联）。
     */
    menu.addSeparator();
    QAction* hallLinkAction = menu.addAction(item.hallSlug.isEmpty() ? tr("关联到 CTM 地图条目…")
                                                                    : tr("更换 CTM 地图关联…"));
    connect(hallLinkAction, &QAction::triggered, this, [this, file] { pickHallMap({ file }); });
    if (!item.hallSlug.isEmpty()) {
        QAction* unlinkAction = menu.addAction(tr("解除 CTM 地图关联"));
        connect(unlinkAction, &QAction::triggered, this,
                [this, file] { MapLinkService::instance()->unlinkLibraryFiles({ file }); });
    }

    menu.addSeparator();

    QAction* openAction = menu.addAction(tr("打开目录"));

    // 资源包没有世界，不能走导入 —— 只能挂到已装实例上
    const auto probe = MapPackAttach::inspect(path);
    QAction* attachAction = menu.addAction(tr("作为资源包挂到实例…"));
    attachAction->setEnabled(probe.valid);
    attachAction->setToolTip(probe.valid ? tr("放进实例的 resourcepacks/ 并启用；不建实例、不动存档")
                                        : probe.reason);

    QAction* deleteAction = menu.addAction(tr("删除…"));
    menu.insertSeparator(deleteAction);

    QAction* chosen = menu.exec(globalPos);
    if (chosen == importAction) {
        emit importRequested(path);
    } else if (chosen == openAction) {
        revealInExplorer(path);
    } else if (chosen == attachAction) {
        attachResourcePack(file, path);
    } else if (chosen == renameAction) {
        renameItem(file);
    } else if (chosen == variantAction) {
        editVariant(file);
    } else if (chosen == versionAction) {
        editMapVersion(file);
    } else if (chosen == deleteAction) {
        deleteMaps({ file });
    }
}

void MapLibraryPanel::deleteMaps(const QStringList& files)
{
    if (files.isEmpty())
        return;

    QStringList names;
    qint64 bytes = 0;
    bool anyInstalled = false;
    for (const auto& item : m_library.items()) {
        if (!files.contains(item.file))
            continue;
        names << item.file;
        bytes += item.bytes;
        anyInstalled = anyInstalled || item.installed;
    }
    if (names.isEmpty())
        return;

    // 清单超过 6 条就折叠，别让确认框变成一屏文件列表
    const QString listed = names.size() <= 6
                               ? names.join(QStringLiteral("\n"))
                               : names.mid(0, 6).join(QStringLiteral("\n")) + tr("\n… 另有 %1 个").arg(names.size() - 6);

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(tr("删除地图"));
    box.setText(tr("从库里删除 %1 个包（%2）？文件会一起删掉，不能撤销。").arg(names.size()).arg(humanBytes(bytes)));
    box.setInformativeText(listed);
    if (anyInstalled)
        box.setInformativeText(listed + tr("\n\n注意：其中有包已被实例使用，删除会被拒绝。"));
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Cancel);
    // 按钮用中文，别依赖 Qt 的默认翻译（中文 Windows 上没装 qt_zh_CN 就是英文）
    box.button(QMessageBox::Yes)->setText(tr("删除"));
    box.button(QMessageBox::Cancel)->setText(tr("取消"));
    if (box.exec() != QMessageBox::Yes)
        return;

    QString error;
    if (!m_library.removeItems(names, &error)) {
        QMessageBox::warning(this, tr("删除失败"), error);
        return;
    }
}

void MapLibraryPanel::revealInExplorer(const QString& path)
{
    // 具体实现（DOpus / 资源管理器 / 回退）统一在 `MapReveal`，实例页的
    // 「打开压缩包」与这里共用同一条路径，免得两处行为慢慢漂开。
    maps::revealInFileManager(path);
}

void MapLibraryPanel::importGroup(const QString& groupKey)
{
    const auto list = m_library.groupItems(groupKey);
    if (list.isEmpty())
        return;

    const auto pathOf = [](const LibraryItem& item) {
        return QFileInfo(QDir(MapLibrary::libraryDir()), item.file).absoluteFilePath();
    };

    // 只有一个包：直接走导入（版本/语言在导入对话框里还能改）
    if (list.size() == 1) {
        emit importRequested(pathOf(list.first()));
        return;
    }

    /**
     * 多个包：**在这里挑**，因为列表里已经不展示版本行了。
     * 挑完仍旧走 `MapImportDialog` —— 世界、加载器、关联都在那里确认。
     */
    QMenu menu(this);
    QAction* header = menu.addAction(tr("这张图有 %1 个版本").arg(list.size()));
    header->setEnabled(false);
    menu.addSeparator();
    for (const auto& item : list) {
        QString label = item.variantSummary();
        if (label.isEmpty())
            label = tr("版本");
        if (!item.mapVersion.isEmpty())
            label += QStringLiteral(" · ") + item.mapVersion;
        if (!item.mcVersion.isEmpty())
            label += QStringLiteral(" · MC ") + item.mcVersion;
        if (item.installed)
            label += tr(" · 已安装");
        QAction* action = menu.addAction(label);
        connect(action, &QAction::triggered, this, [this, path = pathOf(item)] { emit importRequested(path); });
    }
    menu.exec(QCursor::pos());
}

void MapLibraryPanel::showSeriesContextMenu(const QString& series, const QPoint& globalPos)
{
    QMenu menu(this);
    auto* info = menu.addAction(seriesDisplayName(series));
    info->setEnabled(false);
    menu.addSeparator();

    const bool expanded = m_expandedSeries.contains(series);
    QAction* toggle = menu.addAction(expanded ? tr("收起") : tr("展开"));
    connect(toggle, &QAction::triggered, this, [this, series] { toggleSeries(series); });

    QAction* open = menu.addAction(tr("打开地图库目录"));
    connect(open, &QAction::triggered, this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(MapLibrary::libraryDir()));
    });

    menu.exec(globalPos);
}

void MapLibraryPanel::attachResourcePack(const QString& file, const QString& path)
{
    if (library_dialogs::attachResourcePack(this, m_library, file, path))
        refresh();
}

void MapLibraryPanel::editVariant(const QString& file)
{
    library_dialogs::editVariant(this, m_library, file);
}

void MapLibraryPanel::pickHallMap(const QStringList& files)
{
    library_dialogs::pickHallMap(this, m_library, files);
}

}  // namespace maps
