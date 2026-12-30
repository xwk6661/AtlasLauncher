// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
 *  Copyright (c) 2022 Lenny McLennington <lenny@sneed.church>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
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
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "APIPage.h"
#include "ui_APIPage.h"

#include <QComboBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTabBar>
#include <QValidator>
#include <QVariant>

#include "Application.h"
#include "BuildConfig.h"
#include "net/DownloadSource.h"
#include "ui/dialogs/DownloadSourceTestDialog.h"
#include "net/PasteUpload.h"
#include "settings/SettingsObject.h"
#include "tools/BaseProfiler.h"

APIPage::APIPage(QWidget* parent) : QWidget(parent), ui(new Ui::APIPage)
{
    // This is here so you can reorder the entries in the combobox without messing stuff up
    auto comboBoxEntries = { static_cast<int>(PasteUpload::Type::Mclogs), static_cast<int>(PasteUpload::Type::NullPointer),
                             static_cast<int>(PasteUpload::Type::PasteGG), static_cast<int>(PasteUpload::Type::Hastebin) };

    static const QRegularExpression s_validUrlRegExp("https?://.+");
    static const QRegularExpression s_validMSAClientID(
        QRegularExpression::anchoredPattern("[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}"));

    ui->setupUi(this);

    for (auto pasteType : comboBoxEntries) {
        ui->pasteTypeComboBox->addItem(PasteUpload::Type(pasteType).toString(), pasteType);
    }

    void (QComboBox::*currentIndexChangedSignal)(int)(&QComboBox::currentIndexChanged);
    connect(ui->pasteTypeComboBox, currentIndexChangedSignal, this, &APIPage::updateBaseURLPlaceholder);
    // This function needs to be called even when the ComboBox's index is still in its default state.
    updateBaseURLPlaceholder(ui->pasteTypeComboBox->currentIndex());
    // NOTE: this allows http://, but we replace that with https later anyway
    ui->metaURL->setValidator(new QRegularExpressionValidator(s_validUrlRegExp, ui->metaURL));
    ui->resourceURL->setValidator(new QRegularExpressionValidator(s_validUrlRegExp, ui->resourceURL));
    ui->baseURLEntry->setValidator(new QRegularExpressionValidator(s_validUrlRegExp, ui->baseURLEntry));
    ui->legacyFMLLibsURL->setValidator(new QRegularExpressionValidator(s_validUrlRegExp, ui->legacyFMLLibsURL));
    ui->msaClientID->setValidator(new QRegularExpressionValidator(s_validMSAClientID, ui->msaClientID));

    ui->metaURL->setPlaceholderText(BuildConfig.META_URL);
    ui->resourceURL->setPlaceholderText(BuildConfig.DEFAULT_RESOURCE_BASE);
    ui->legacyFMLLibsURL->setPlaceholderText(BuildConfig.LEGACY_FMLLIBS_BASE_URL);
    ui->userAgentLineEdit->setPlaceholderText(BuildConfig.USER_AGENT);

    // 下载源：全局默认 + 分通道覆写（支持例如全局官方、仅 NeoForge 走 BMCLAPI）
    ui->downloadSourceCombo->addItem(tr("官方（默认）"), QString::fromLatin1(Net::DownloadSource::OFFICIAL));
    ui->downloadSourceCombo->addItem(tr("BMCLAPI 镜像（国内加速，直连）"), QString::fromLatin1(Net::DownloadSource::BMCLAPI));
    connect(ui->downloadSourceCombo, currentIndexChangedSignal, this, [this](int) { updateDownloadSourceState(); });
    connect(ui->downloadSourceTestButton, &QPushButton::clicked, this, &APIPage::runDownloadSourceTest);

    {
        auto* channelGrid = new QGridLayout();
        channelGrid->setContentsMargins(0, 4, 0, 4);
        channelGrid->setHorizontalSpacing(10);
        channelGrid->setVerticalSpacing(4);

        struct ChannelRow {
            Net::DownloadSource::Channel channel;
            QString label;
            QString mirrorLabel;
        };
        const QList<ChannelRow> rows = {
            { Net::DownloadSource::Channel::Mojang, tr("Mojang 资源与库"), tr("BMCLAPI 镜像") },
            { Net::DownloadSource::Channel::NeoForge, tr("NeoForge"), tr("BMCLAPI 镜像") },
            { Net::DownloadSource::Channel::Forge, tr("Forge"), tr("BMCLAPI 镜像") },
            { Net::DownloadSource::Channel::FabricQuilt, tr("Fabric / Quilt"), tr("BMCLAPI 镜像") },
            { Net::DownloadSource::Channel::Mods, tr("模组源（Modrinth / CurseForge）"), tr("MCIM 镜像") },
        };

        for (int i = 0; i < rows.size(); ++i) {
            const auto& row = rows.at(i);
            auto* lbl = new QLabel(row.label, ui->groupBox_downloadSource);
            auto* combo = new QComboBox(ui->groupBox_downloadSource);
            combo->addItem(tr("跟随全局"), QString::fromLatin1(Net::DownloadSource::INHERIT));
            combo->addItem(tr("官方源"), QString::fromLatin1(Net::DownloadSource::OFFICIAL));
            combo->addItem(row.mirrorLabel, QString::fromLatin1(Net::DownloadSource::BMCLAPI));
            connect(combo, currentIndexChangedSignal, this, [this](int) { updateDownloadSourceState(); });
            channelGrid->addWidget(lbl, i, 0);
            channelGrid->addWidget(combo, i, 1);
            m_channelLabels.insert(row.channel, lbl);
            m_channelCombos.insert(row.channel, combo);
        }
        channelGrid->setColumnStretch(1, 1);

        // 插在提示文字（downloadSourceHint）之前
        const int hintIndex = ui->verticalLayout_downloadSource->indexOf(ui->downloadSourceHint);
        if (hintIndex >= 0)
            ui->verticalLayout_downloadSource->insertLayout(hintIndex, channelGrid);
        else
            ui->verticalLayout_downloadSource->addLayout(channelGrid);
    }

    loadSettings();

    resetBaseURLNote();
    connect(ui->pasteTypeComboBox, currentIndexChangedSignal, this, &APIPage::updateBaseURLNote);
    connect(ui->baseURLEntry, &QLineEdit::textEdited, this, &APIPage::resetBaseURLNote);
}

APIPage::~APIPage()
{
    delete ui;
}

void APIPage::resetBaseURLNote()
{
    ui->baseURLNote->hide();
    baseURLPasteType = ui->pasteTypeComboBox->currentIndex();
}

void APIPage::updateBaseURLNote(int index)
{
    if (baseURLPasteType == index) {
        ui->baseURLNote->hide();
    } else if (!ui->baseURLEntry->text().isEmpty()) {
        ui->baseURLNote->show();
    }
}

void APIPage::updateBaseURLPlaceholder(int index)
{
    int pasteType = ui->pasteTypeComboBox->itemData(index).toInt();
    QString pasteDefaultURL = PasteUpload::Type(pasteType).defaultBase();
    ui->baseURLEntry->setPlaceholderText(pasteDefaultURL);
}

void APIPage::loadSettings()
{
    auto* s = APPLICATION->settings();

    int pasteType = s->get("PastebinType").toInt();
    QString pastebinURL = s->get("PastebinCustomAPIBase").toString();

    ui->baseURLEntry->setText(pastebinURL);
    int pasteTypeIndex = ui->pasteTypeComboBox->findData(pasteType);
    if (pasteTypeIndex == -1) {
        pasteTypeIndex = ui->pasteTypeComboBox->findData(static_cast<int>(PasteUpload::Type::Mclogs));
        ui->baseURLEntry->clear();
    }

    ui->pasteTypeComboBox->setCurrentIndex(pasteTypeIndex);

    if (bool fallbackMRBlockedMods = s->get("FallbackMRBlockedMods").toBool()) {
        ui->FallbackMRBlockedMods->setChecked(fallbackMRBlockedMods);
    }

    QString msaClientID = s->get("MSAClientIDOverride").toString();
    ui->msaClientID->setText(msaClientID);
    QString metaURL = s->get("MetaURLOverride").toString();
    ui->metaURL->setText(metaURL);
    ui->metaRefreshOnLaunchCB->setCheckState(s->get("MetaRefreshOnLaunch").toBool() ? Qt::Checked : Qt::Unchecked);
    QString resourceURL = s->get("ResourceURLOverride").toString();
    ui->resourceURL->setText(resourceURL);
    QString fmlLibsURL = s->get("LegacyFMLLibsURLOverride").toString();
    ui->legacyFMLLibsURL->setText(fmlLibsURL);
    QString flameKey = s->get("FlameKeyOverride").toString();
    ui->flameKey->setText(flameKey);
    QString modrinthToken = s->get("ModrinthToken").toString();
    ui->modrinthToken->setText(modrinthToken);
    QString customUserAgent = s->get("UserAgentOverride").toString();
    ui->userAgentLineEdit->setText(customUserAgent);
    ui->technicClientID->setText(s->get("TechnicClientID").toString());

    const QString downloadSource = s->get("DownloadSource").toString();
    const int sourceIndex = ui->downloadSourceCombo->findData(downloadSource);
    ui->downloadSourceCombo->setCurrentIndex(sourceIndex < 0 ? 0 : sourceIndex);
    for (auto it = m_channelCombos.cbegin(); it != m_channelCombos.cend(); ++it) {
        const QString val = s->get(Net::DownloadSource::settingKeyFor(it.key())).toString();
        const int idx = it.value()->findData(val);
        it.value()->setCurrentIndex(idx < 0 ? 0 : idx);
    }
    updateDownloadSourceState();
}

QHash<Net::DownloadSource::Channel, QString> APIPage::currentChannelOverrides() const
{
    QHash<Net::DownloadSource::Channel, QString> overrides;
    for (auto it = m_channelCombos.cbegin(); it != m_channelCombos.cend(); ++it) {
        const QString val = it.value()->currentData().toString();
        overrides.insert(it.key(), val.isEmpty() ? QString::fromLatin1(Net::DownloadSource::INHERIT) : val);
    }
    return overrides;
}

void APIPage::updateDownloadSourceState()
{
    const bool globalMirror = ui->downloadSourceCombo->currentData().toString() == QLatin1String(Net::DownloadSource::BMCLAPI);
    const auto overrides = currentChannelOverrides();
    const QString mojangMode = overrides.value(Net::DownloadSource::Channel::Mojang, QString::fromLatin1(Net::DownloadSource::INHERIT));
    const bool mojangMirror = mojangMode == QLatin1String(Net::DownloadSource::BMCLAPI) ||
                              (mojangMode != QLatin1String(Net::DownloadSource::OFFICIAL) && globalMirror);

    bool hasOverride = false;
    for (const auto& val : overrides) {
        if (val != QLatin1String(Net::DownloadSource::INHERIT)) {
            hasOverride = true;
            break;
        }
    }

    // Mojang 通道走镜像时资源地址由镜像接管：`AssetUpdateTask::resourceUrl()` 会无视这里的自定义值。
    ui->resourceURL->setEnabled(!mojangMirror);
    ui->resourceURL->setToolTip(mojangMirror ? tr("当前由下载源接管：Mojang 镜像模式会忽略这里填的地址（设置值会保留）。") : QString());
    ui->label_7->setEnabled(!mojangMirror);

    if (hasOverride) {
        ui->downloadSourceHint->setText(
            tr("已启用分通道自定义设置：未单独指定的通道跟随全局（当前全局：%1），单独指定的通道按上方选择生效。")
                .arg(globalMirror ? tr("BMCLAPI 镜像") : tr("官方源")));
    } else {
        ui->downloadSourceHint->setText(
            globalMirror
                ? tr("已启用镜像：Minecraft 资源、依赖库、版本清单走 BMCLAPI，Modrinth / CurseForge 模组走 MCIM，均直连不走代理，镜像缺失时自动回落官方。"
                     "下面的「资源服务器」会被忽略；元数据服务器与旧版 FML 库服务器不受影响。")
                : tr("当前使用官方服务器。如果仅某个源（如 NeoForge）超时，可只为该通道单独切到镜像。"));
    }
}

void APIPage::runDownloadSourceTest()
{
    const bool mirror = ui->downloadSourceCombo->currentData().toString() == QLatin1String(Net::DownloadSource::BMCLAPI);
    DownloadSourceTestDialog dialog(mirror, currentChannelOverrides(), this);
    dialog.exec();
}

void APIPage::applySettings()
{
    auto* s = APPLICATION->settings();

    s->set("PastebinType", ui->pasteTypeComboBox->currentData().toInt());
    s->set("PastebinCustomAPIBase", ui->baseURLEntry->text());

    QString msaClientID = ui->msaClientID->text();
    s->set("MSAClientIDOverride", msaClientID);
    QUrl metaURL(ui->metaURL->text());
    QUrl resourceURL(ui->resourceURL->text());
    QUrl fmlLibsURL(ui->legacyFMLLibsURL->text());

    auto addRequiredTrailingSlash = [](QUrl& url) {
        if (!url.isEmpty() && !url.path().endsWith('/')) {
            QString path = url.path();
            path.append('/');
            url.setPath(path);
        }
    };
    addRequiredTrailingSlash(metaURL);
    addRequiredTrailingSlash(resourceURL);
    addRequiredTrailingSlash(fmlLibsURL);

    auto isLocalhost = [](const QUrl& url) { return url.host() == "localhost" || url.host() == "127.0.0.1" || url.host() == "::1"; };
    auto isUnsafe = [isLocalhost](const QUrl& url) { return !url.isEmpty() && url.scheme() == "http" && !isLocalhost(url); };
    auto upgradeToHTTPS = [isUnsafe](QUrl& url) {
        if (isUnsafe(url)) {
            url.setScheme("https");
        }
    };

    upgradeToHTTPS(metaURL);
    upgradeToHTTPS(resourceURL);
    upgradeToHTTPS(fmlLibsURL);

    s->set("FallbackMRBlockedMods", ui->FallbackMRBlockedMods->checkState());
    s->set("MetaURLOverride", metaURL.toString());
    s->set("MetaRefreshOnLaunch", ui->metaRefreshOnLaunchCB->checkState() == Qt::Checked);
    s->set("ResourceURLOverride", resourceURL.toString());
    s->set("LegacyFMLLibsURLOverride", fmlLibsURL.toString());
    QString flameKey = ui->flameKey->text();
    s->set("FlameKeyOverride", flameKey);
    QString modrinthToken = ui->modrinthToken->text();
    s->set("ModrinthToken", modrinthToken);
    s->set("UserAgentOverride", ui->userAgentLineEdit->text());
    s->set("TechnicClientID", ui->technicClientID->text());

    const QString downloadSource = ui->downloadSourceCombo->currentData().toString();
    s->set("DownloadSource", downloadSource.isEmpty() ? QString::fromLatin1(Net::DownloadSource::OFFICIAL) : downloadSource);
    const auto overrides = currentChannelOverrides();
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
        s->set(Net::DownloadSource::settingKeyFor(it.key()), it.value());
    }
}

bool APIPage::apply()
{
    applySettings();
    return true;
}

void APIPage::retranslateDownloadSource()
{
    if (ui->downloadSourceCombo->count() >= 2) {
        ui->downloadSourceCombo->setItemText(0, tr("官方（默认）"));
        ui->downloadSourceCombo->setItemText(1, tr("BMCLAPI 镜像（国内加速，直连）"));
    }

    struct ChannelText {
        Net::DownloadSource::Channel channel;
        QString label;
        QString mirrorLabel;
    };
    const QList<ChannelText> rows = {
        { Net::DownloadSource::Channel::Mojang, tr("Mojang 资源与库"), tr("BMCLAPI 镜像") },
        { Net::DownloadSource::Channel::NeoForge, tr("NeoForge"), tr("BMCLAPI 镜像") },
        { Net::DownloadSource::Channel::Forge, tr("Forge"), tr("BMCLAPI 镜像") },
        { Net::DownloadSource::Channel::FabricQuilt, tr("Fabric / Quilt"), tr("BMCLAPI 镜像") },
        { Net::DownloadSource::Channel::Mods, tr("模组源（Modrinth / CurseForge）"), tr("MCIM 镜像") },
    };
    for (const auto& row : rows) {
        if (auto* lbl = m_channelLabels.value(row.channel))
            lbl->setText(row.label);
        if (auto* combo = m_channelCombos.value(row.channel); combo && combo->count() >= 3) {
            combo->setItemText(0, tr("跟随全局"));
            combo->setItemText(1, tr("官方源"));
            combo->setItemText(2, row.mirrorLabel);
        }
    }
    updateDownloadSourceState();
}

void APIPage::retranslate()
{
    ui->retranslateUi(this);
    retranslateDownloadSource();
}
