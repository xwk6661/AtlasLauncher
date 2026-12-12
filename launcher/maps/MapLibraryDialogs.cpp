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
#include "MapLibraryDialogs.h"

#include "HallMapPickerDialog.h"
#include "HallMatcher.h"
#include "MapLibrary.h"
#include "MapLinkService.h"
#include "MapMeta.h"
#include "MapPackAttach.h"
#include "MapStyle.h"
#include "MapTheme.h"

#include "Application.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "minecraft/MinecraftInstance.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QVBoxLayout>

namespace maps::library_dialogs {

bool attachResourcePack(QWidget* parent, MapLibrary& library, const QString& file, const QString& path)
{
    QStringList labels;
    QStringList roots;
    auto* instances = APPLICATION != nullptr ? APPLICATION->instances() : nullptr;
    if (instances != nullptr) {
        for (int i = 0; i < instances->count(); ++i) {
            auto* instance = instances->at(i);
            if (instance == nullptr)
                continue;
            const QString root = instance->instanceRoot();
            // 没启动过的实例没有 options.txt，挂上去也会在第一次启动时被整份重写
            if (!QFileInfo::exists(FS::PathCombine(root, QStringLiteral(".minecraft/options.txt"))))
                continue;
            labels << instance->name();
            roots << root;
        }
    }
    if (labels.isEmpty()) {
        QMessageBox::information(parent, QCoreApplication::translate("maps::MapLibraryPanel", "没有可挂的实例"),
                                 QCoreApplication::translate("maps::MapLibraryPanel", "至少要有一个启动过一次的实例（它才会有 options.txt）。\n"
                                       "先把汉化整包当普通地图导入并进一次游戏，再回来挂资源包。"));
        return false;
    }

    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        parent, QCoreApplication::translate("maps::MapLibraryPanel", "挂到哪个实例"),
        QCoreApplication::translate("maps::MapLibraryPanel", "资源包会放进该实例的 resourcepacks/ 并自动启用。不建实例、不动存档。可以先挂到原版实例上对照。"),
        labels, 0, false, &ok);
    if (!ok)
        return false;

    const QString instanceRoot = roots.at(labels.indexOf(chosen));
    const auto attached = MapPackAttach::attach(path, instanceRoot);
    if (!attached) {
        QMessageBox::warning(parent, QCoreApplication::translate("maps::MapLibraryPanel", "挂载失败"), attached.error());
        return false;
    }

    // 索引里标清楚"这是资源包、依附在哪个整包上"，分组才不会把它当成独立一张图
    for (const auto& item : library.items()) {
        if (item.file != file)
            continue;
        auto info = item.variant;
        info.delivery = variant::Delivery::ResourcePack;
        const auto meta = MapMeta::load(instanceRoot);
        const QString basedOn = QFileInfo(meta.archive.libraryCopy).fileName();
        info.basedOn = basedOn;
        library.setVariant(file, info);

        // 依附的原版若已关联大厅，就继承同一个 slug（同图不同语言）
        for (const auto& other : library.items()) {
            if (other.file == basedOn && !other.hallSlug.isEmpty()) {
                library.setHallLink(file, other.hallSlug, false);
                break;
            }
        }
        break;
    }

    QMessageBox::information(parent, QCoreApplication::translate("maps::MapLibraryPanel", "已挂上"),
                             QCoreApplication::translate("maps::MapLibraryPanel", "已写入 %1 并启用。\n\n撤销：删掉该实例 resourcepacks 下的这个文件，\n"
                                   "再把 options.txt 的 resourcePacks 里对应那一项去掉。")
                                 .arg(*attached));
    return true;
}

bool editVariant(QWidget* parent, MapLibrary& library, const QString& file)
{
    variant::Info info;
    bool found = false;
    for (const auto& item : library.items()) {
        if (item.file == file) {
            info = item.variant;
            found = true;
            break;
        }
    }
    if (!found)
        return false;

    QDialog dialog(parent);
    dialog.setWindowTitle(QCoreApplication::translate("maps::MapLibraryPanel", "语言标签"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    auto* language = new QComboBox(&dialog);
    language->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "原版（未标注语言）"));
    language->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "原版（英文）"));
    language->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "简中汉化"));
    language->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "繁中汉化"));
    language->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "官中（作者发布）"));
    language->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "其他语言"));

    auto* source = new QComboBox(&dialog);
    source->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "来源未知"));
    source->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "作者发布"));
    source->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "社区汉化"));
    source->addItem(QCoreApplication::translate("maps::MapLibraryPanel", "自译"));

    // 回填当前值
    if (info.kind == variant::Kind::Localized) {
        if (info.language == variant::Language::TraditionalChinese)
            language->setCurrentIndex(3);
        else if (info.source == variant::Source::Author)
            language->setCurrentIndex(4);
        else if (info.language == variant::Language::Other)
            language->setCurrentIndex(5);
        else
            language->setCurrentIndex(2);
        source->setCurrentIndex(int(info.source));
    } else {
        language->setCurrentIndex(info.language == variant::Language::English ? 1 : 0);
    }
    source->setEnabled(info.kind == variant::Kind::Localized);

    form->addRow(QCoreApplication::translate("maps::MapLibraryPanel", "语言"), language);
    form->addRow(QCoreApplication::translate("maps::MapLibraryPanel", "来源"), source);

    auto* hint = new QLabel(QCoreApplication::translate("maps::MapLibraryPanel", "载体：%1\n所属主：%2")
                                .arg(variant::deliveryLabel(info.delivery),
                                     info.basedOn.isEmpty() ? QCoreApplication::translate("maps::MapLibraryPanel", "按分组键算") : info.basedOn),
                            &dialog);
    hint->setWordWrap(true);
    hint->setFont(ui::metaFont(hint->font()));
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(ui::mutedTextColor().name()));
    form->addRow(hint);

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    // 官中 = 语言简中 + 来源作者，别再让玩家把来源改成"自译"
    QObject::connect(language, &QComboBox::currentIndexChanged, &dialog, [source](int index) {
        source->setEnabled(index >= 2 && index != 4);
        if (index == 4)
            source->setCurrentIndex(int(variant::Source::Author));
    });

    if (dialog.exec() != QDialog::Accepted)
        return false;

    variant::Info updated;
    switch (language->currentIndex()) {
        case 0:
            updated.kind = variant::Kind::Original;
            updated.language = variant::Language::Unknown;
            break;
        case 1:
            updated.kind = variant::Kind::Original;
            updated.language = variant::Language::English;
            break;
        case 2:
            updated.kind = variant::Kind::Localized;
            updated.language = variant::Language::SimplifiedChinese;
            break;
        case 3:
            updated.kind = variant::Kind::Localized;
            updated.language = variant::Language::TraditionalChinese;
            break;
        case 4:
            updated.kind = variant::Kind::Localized;
            updated.language = variant::Language::SimplifiedChinese;
            updated.source = variant::Source::Author;
            break;
        default:
            updated.kind = variant::Kind::Localized;
            updated.language = variant::Language::Other;
            break;
    }
    if (updated.kind == variant::Kind::Localized && language->currentIndex() != 4)
        updated.source = variant::Source(source->currentIndex());

    // 只改语言与来源，载体/依附/默认这些别动
    updated.delivery = info.delivery;
    updated.basedOn = info.basedOn;
    updated.isDefault = info.isDefault;
    if (updated.kind == variant::Kind::Localized) {
        updated.label = info.label.isEmpty() ? variant::languageLabel(updated.language) : info.label;
        // 原来写的是别的语言，就别继续挂旧标签（「简中汉化v1.0」不能贴在繁中包上）
        if (info.kind == variant::Kind::Localized && info.language != updated.language)
            updated.label = variant::languageLabel(updated.language);
    }

    library.setVariant(file, updated);
    return true;
}

void pickHallMap(QWidget* parent, const MapLibrary& library, const QStringList& files)
{
    if (files.isEmpty())
        return;

    LibraryItem primary;
    for (const auto& item : library.items()) {
        if (item.file == files.first()) {
            primary = item;
            break;
        }
    }

    HallMatchQuery query;
    query.englishName = primary.englishName;
    query.chineseName = primary.chineseName.isEmpty() ? primary.title : primary.chineseName;
    query.fileName = primary.file;
    query.mcVersion = primary.mcVersion;
    const auto suggestions = HallMatcher::suggest(query, 5);

    const QString hintText = files.size() > 1 ? QCoreApplication::translate("maps::MapLibraryPanel", "整组 %1 个语言版本会一起锚到同一条目上。").arg(files.size())
                                              : QCoreApplication::translate("maps::MapLibraryPanel", "「%1」对应站上的哪一张？").arg(primary.displayName());
    bool hadCache = false;
    const QString slug = HallMapPickerDialog::pickFromCache(parent, hintText, suggestions, primary.hallSlug, &hadCache);
    if (!hadCache) {
        QMessageBox::information(parent, QCoreApplication::translate("maps::MapLibraryPanel", "还没有大厅数据"),
                                 QCoreApplication::translate("maps::MapLibraryPanel", "先打开「添加实例 → CTM 地图」，点一次「更新数据」。\n"
                                       "关联要对着站上的真实条目挑，本地得先有那份清单。"));
        return;
    }
    if (slug.isEmpty())
        return;

    const auto result = MapLinkService::instance()->linkLibraryFiles(files, slug);
    if (!result.ok)
        QMessageBox::warning(parent, QCoreApplication::translate("maps::MapLibraryPanel", "关联失败"), result.error);
}

}  // namespace maps::library_dialogs
