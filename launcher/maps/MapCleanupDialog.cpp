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
#include "MapCleanupDialog.h"

#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFont>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>
#include <QVariantMap>
#include <QtConcurrent>

#include "FileSystem.h"
#include "MapMeta.h"
#include "MapProjectArchive.h"
#include "MapStyle.h"
#include "MapTheme.h"
#include "minecraft/MinecraftInstance.h"

namespace maps {
namespace {

QString humanBytes(qint64 bytes)
{
    if (bytes <= 0)
        return QStringLiteral("0 B");

    constexpr qint64 kKiB = 1024;
    constexpr qint64 kMiB = 1024 * kKiB;
    constexpr qint64 kGiB = 1024 * kMiB;

    if (bytes >= kGiB)
        return QStringLiteral("%1 GiB").arg(QString::number(double(bytes) / kGiB, 'f', 2));
    if (bytes >= kMiB)
        return QStringLiteral("%1 MiB").arg(QString::number(double(bytes) / kMiB, 'f', 1));
    if (bytes >= kKiB)
        return QStringLiteral("%1 KiB").arg(QString::number(double(bytes) / kKiB, 'f', 1));
    return QStringLiteral("%1 B").arg(bytes);
}

}  // namespace

MapCleanupDialog::MapCleanupDialog(MinecraftInstance* instance, QWidget* parent) : QDialog(parent), m_instance(instance)
{
    const QString root = instance != nullptr ? instance->instanceRoot() : QString();
    m_map = QFileInfo::exists(FS::PathCombine(root, MapMeta::fileName()));

    buildUi();
    setWindowTitle(tr("归档实例"));
    setMinimumWidth(560);

    /**
     * 体积统计放到后台：目录里可能有几万个文件，逐个 stat 放在构造函数里
     * 会让"点菜单 → 弹窗"之间空等好几秒（维护者 11-30 反馈）。
     * 先把窗口显示出来，统计算完再回填；结果只用来写标签，不参与任何决定。
     */
    const QString game = archive::gameRoot(instance);
    const bool isMap = m_map;
    auto* watcher = new QFutureWatcher<QVariantMap>(this);
    connect(watcher, &QFutureWatcher<QVariantMap>::finished, this, [this, watcher] {
        const auto data = watcher->result();
        watcher->deleteLater();

        m_freedBytes = data.value(QStringLiteral("freed")).toLongLong();
        m_keptBytes = data.value(QStringLiteral("kept")).toLongLong();
        m_limited = data.value(QStringLiteral("limited")).toBool();

        if (m_freedBytes > 0) {
            m_summary->setText(tr("将释放 %1，保留 %2。").arg(humanBytes(m_freedBytes), humanBytes(m_keptBytes)));
        } else {
            m_summary->setText(tr("这个项目目前没有可释放的内容。"));
        }

        if (m_limited) {
            m_detail->setText(tr("没有可用的下载清单，只能清理日志与崩溃报告；存档、配置与模组都会保留。"));
            m_warning->setText(tr("这次只能释放很少的空间。"));
            m_warning->setVisible(true);
        }
    });
    watcher->setFuture(QtConcurrent::run([root, game, isMap] {
        const auto estimate = archive::measure(root, game, isMap);
        QVariantMap data;
        data.insert(QStringLiteral("freed"), static_cast<qint64>(estimate.freedBytes));
        data.insert(QStringLiteral("kept"), static_cast<qint64>(estimate.keptBytes));
        data.insert(QStringLiteral("limited"), estimate.limited);
        return data;
    }));
}

void MapCleanupDialog::buildUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kSpaceL, ui::kSpaceL, ui::kSpaceL, ui::kSpaceL);
    layout->setSpacing(ui::kSpaceM);

    auto* title = new QLabel(tr("归档「%1」").arg(m_instance != nullptr ? m_instance->name() : QString()), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 1.0);
    title->setFont(titleFont);
    layout->addWidget(title);

    m_summary = new QLabel(tr("正在统计占用…"), this);
    m_summary->setStyleSheet(QStringLiteral("color: %1;").arg(ui::mutedTextColor().name()));
    layout->addWidget(m_summary);

    auto* box = new QGroupBox(tr("归档会做什么"), this);
    auto* boxLayout = new QVBoxLayout(box);
    boxLayout->setContentsMargins(ui::kSpaceM, ui::kSpaceM, ui::kSpaceM, ui::kSpaceM);
    boxLayout->setSpacing(ui::kSpaceS);

    m_archive = new QRadioButton(tr("归档（推荐）"), box);
    m_archive->setChecked(true);
    boxLayout->addWidget(m_archive);

    m_detail = new QLabel(box);
    m_detail->setWordWrap(true);
    m_detail->setContentsMargins(ui::kSpaceXL, 0, 0, 0);
    if (m_map) {
        m_detail->setText(tr("删除存档、日志与崩溃报告；评分、笔记、游玩时长与关联都会保留。\n"
                             "重新安装时从这张图的初始存档开始。"));
    } else {
        m_detail->setText(tr("删除可重新下载的官方/托管模组（支持 Modrinth 与 CurseForge）；存档、配置、自装模组与资源包都会保留。\n"
                             "重新安装时自动把模组下回来。"));
    }
    boxLayout->addWidget(m_detail);

    m_warning = new QLabel(box);
    m_warning->setWordWrap(true);
    m_warning->setContentsMargins(ui::kSpaceXL, 0, 0, 0);
    m_warning->setStyleSheet(QStringLiteral("color: %1;").arg(ui::noticeColorName()));
    m_warning->hide();
    boxLayout->addWidget(m_warning);
    layout->addWidget(box);

    auto* footnote = new QLabel(tr("本地库里的压缩包不会被动。"), this);
    footnote->setStyleSheet(QStringLiteral("color: %1;").arg(ui::mutedTextColor().name()));
    layout->addWidget(footnote);

    layout->addStretch(1);

    auto* bottom = new QHBoxLayout();
    auto* deleteButton = new QPushButton(tr("删除项目…"), this);
    deleteButton->setFlat(true);
    deleteButton->setToolTip(tr("连同评分、笔记与游玩时长一起删除，不可恢复"));
    bottom->addWidget(deleteButton);
    bottom->addStretch(1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto* archiveButton = buttons->addButton(tr("归档"), QDialogButtonBox::AcceptRole);
    ui::applyPrimaryButton(archiveButton);
    if (auto* cancelButton = buttons->button(QDialogButtonBox::Cancel)) {
        cancelButton->setText(tr("取消"));
        ui::applySecondaryButton(cancelButton);
    }
    bottom->addWidget(buttons);
    layout->addLayout(bottom);

    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        m_choice = Choice::Archive;
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(deleteButton, &QPushButton::clicked, this, &MapCleanupDialog::confirmDelete);
}

void MapCleanupDialog::confirmDelete()
{
    const QString name = m_instance != nullptr ? m_instance->name() : QString();

    QMessageBox box(QMessageBox::Warning, tr("彻底删除项目"),
                    tr("要彻底删除「%1」吗？\n\n"
                       "会一起删掉：存档与全部实例内容、评分、笔记、游玩时长、关联与设置。\n"
                       "这一步不可恢复；只想腾空间请用「归档」。")
                        .arg(name),
                    QMessageBox::NoButton, this);
    auto* deleteButton = box.addButton(tr("彻底删除"), QMessageBox::DestructiveRole);
    auto* cancelButton = box.addButton(tr("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(cancelButton);
    box.exec();

    if (box.clickedButton() != deleteButton)
        return;

    m_choice = Choice::Delete;
    accept();
}

}  // namespace maps
