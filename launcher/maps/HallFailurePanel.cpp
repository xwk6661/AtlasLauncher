// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - Minecraft Launcher fork with a map-first workflow
 *  Copyright (C) 2026 Atlas contributors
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
#include "HallFailurePanel.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "MapStyle.h"
#include "MapTheme.h"

namespace maps {

HallFailurePanel::HallFailurePanel(QWidget* parent) : QWidget(parent)
{
    auto* failLayout = new QVBoxLayout(this);
    failLayout->setContentsMargins(ui::kSpaceL, ui::kSpaceL, ui::kSpaceL, ui::kSpaceL);
    failLayout->setSpacing(ui::kSpaceM);
    failLayout->setAlignment(Qt::AlignTop);

    m_title = new QLabel(this);
    m_title->setWordWrap(true);
    m_title->setFont(ui::pageTitleFont(m_title->font()));
    failLayout->addWidget(m_title);

    m_meta = ui::makeMuted(QString(), this);
    m_meta->setMaximumWidth(640);
    failLayout->addWidget(m_meta);

    m_tips = new QLabel(this);
    m_tips->setWordWrap(true);
    m_tips->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    m_tips->setTextFormat(Qt::RichText);
    m_tips->setMaximumWidth(640);
    m_tips->setTextInteractionFlags(Qt::TextSelectableByMouse);
    failLayout->addWidget(m_tips);

    auto* failActions = new QHBoxLayout();
    failActions->setSpacing(ui::kSpaceS);

    auto* retryButton = ui::makePrimaryButton(tr("重试"), this);
    retryButton->setDefault(true);
    auto* probeButton = new QPushButton(tr("出网诊断"), this);
    auto* siteButton = new QPushButton(tr("打开原站"), this);
    ui::applySecondaryButton(probeButton);
    ui::applySecondaryButton(siteButton);

    auto* moreButton = new QToolButton(this);
    moreButton->setText(tr("更多"));
    moreButton->setPopupMode(QToolButton::InstantPopup);
    auto* moreMenu = new QMenu(moreButton);
    auto* netAction = moreMenu->addAction(tr("网络设置…"));
    netAction->setToolTip(tr("大厅通道与代理都在「设置 → 地图」里"));
    m_relayAction = moreMenu->addAction(tr("反代模板…"));
    m_relayAction->setVisible(false);
    moreButton->setMenu(moreMenu);
    moreButton->setMinimumHeight(28);

    failActions->addWidget(retryButton);
    failActions->addWidget(probeButton);
    failActions->addWidget(siteButton);
    failActions->addWidget(moreButton);
    failActions->addStretch(1);
    failLayout->addLayout(failActions);

    m_probeResult = ui::makeMuted(QString(), this);
    m_probeResult->setMaximumWidth(640);
    m_probeResult->setVisible(false);
    failLayout->addWidget(m_probeResult);

    m_detailToggle = new QToolButton(this);
    m_detailToggle->setText(tr("技术细节"));
    m_detailToggle->setCheckable(true);
    m_detailToggle->setAutoRaise(true);
    m_detailToggle->setArrowType(Qt::RightArrow);
    m_detailToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    failLayout->addWidget(m_detailToggle);

    m_detail = new QLabel(this);
    m_detail->setWordWrap(true);
    m_detail->setMaximumWidth(640);
    m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_detail->setFont(ui::metaFont(m_detail->font()));
    m_detail->setStyleSheet(QStringLiteral("color: %1;").arg(ui::mutedTextColor().name()));
    m_detail->setVisible(false);
    failLayout->addWidget(m_detail);

    connect(m_detailToggle, &QToolButton::toggled, this, [this](bool on) {
        m_detail->setVisible(on);
        m_detailToggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    });
    connect(retryButton, &QPushButton::clicked, this, &HallFailurePanel::retryRequested);
    connect(probeButton, &QPushButton::clicked, this, &HallFailurePanel::probeRequested);
    connect(siteButton, &QPushButton::clicked, this, &HallFailurePanel::openSiteRequested);
    connect(netAction, &QAction::triggered, this, &HallFailurePanel::networkSettingsRequested);
    connect(m_relayAction, &QAction::triggered, this, &HallFailurePanel::showRelayHelp);
}

void HallFailurePanel::showFailure(HallError kind,
                                   const QString& reason,
                                   const QString& detail,
                                   const QString& endpoint,
                                   const QString& providerSource,
                                   const QString& transportNote)
{
    QString title = tr("连不上 CTMMaps");
    QString meta;
    QString why;
    QStringList steps;

    switch (kind) {
        case HallError::Tls:
            title = tr("连接被重置");
            meta = tr("TCP 通了，TLS 握手被打断 —— 这条线路对数据域名有阻断。");
            why = tr("浏览器走 QUIC/ECH，握手内容里看不出目标域名；启动器的 Qt 只有 TCP，"
                     "SNI 是明文，于是「网页能打开、程序不行」。");
            steps = { tr("点「重试」——链路有时探一次才通"),
                      tr("换一条网络（例如手机热点）确认是不是本机线路"),
                      tr("在「更多 → 网络设置」里填一个能到数据主机的代理") };
            break;
        case HallError::Blocked:
            title = tr("连接被掐断");
            meta = tr("域名解析正常、TCP 也连上了，但一个完整的 HTTP 请求都没发出去。");
            why = tr("这条线路阻断的是数据域名的 TLS 握手（SNI），www.ctmmaps.com 本身能开，"
                     "所以是「网页能看、列表刷不出来」。浏览器走 HTTP/3（QUIC + ECH）能绕过去；"
                     "Qt 没有 HTTP/3，只能改走浏览器通道或代理。");
            steps = { tr("点「重试」——会自动改用本机浏览器重发，不需要代理"),
                      tr("仍不行就「打开原站」挑图，下载完用「选择已下载的文件…」导入（完全离线）"),
                      tr("有代理时在「更多 → 网络设置」里把通道改成「只用网络」，比浏览器通道快") };
            break;
        case HallError::Timeout:
            title = tr("没有响应");
            meta = tr("请求发出去了，限定时间内没有任何回音 —— 多半是线路拥塞或代理失联。");
            why = tr("Qt 的传输超时到了就会中断请求；同一秒重试往往就通。");
            steps = { tr("重试一次（瞬时拥塞很常见）"),
                      tr("确认「网络设置」里的代理还活着"),
                      tr("换一条网络再试") };
            break;
        case HallError::Dns:
            title = tr("域名解析失败");
            meta = tr("解析不出数据地址里的主机名。");
            why = tr("这一步还没到 TLS，纯 DNS 问题：系统 DNS 出错、或者自建反代域名已失效。");
            steps = { tr("检查系统 DNS（可临时换成 223.5.5.5 / 1.1.1.1）"),
                      tr("用的是自建反代地址时，确认它还能解析"),
                      tr("改完 DNS 点「重试」") };
            break;
        case HallError::Http:
            title = tr("CTMMaps 拒绝了这次请求");
            meta = tr("网络是通的，是对方返回了错误状态码。");
            why = tr("常见原因：anon key 轮换了，或站点临时限制了读取频率。");
            steps = { tr("过一会儿再点「重试」"),
                      tr("展开「技术细节」看状态码，反馈时一起带上"),
                      tr("换了代理出口的话，换回直连试试") };
            break;
        case HallError::AuthChanged:
            title = tr("CTMMaps 拒绝了访问密钥");
            meta = tr("网络是通的，站点返回 401/403 —— 公开 anon key 可能已轮换，或读取权限被收紧。");
            why = tr("大厅用的是站点前端的公开 anon key（受 RLS 约束）。站方轮换 key 后，"
                     "随包的那份就会失效；这种情况重试多少次都一样，换 key 才能恢复。");
            steps = { tr("在「更多 → 网络设置…」里填新的数据地址 / 访问密钥，或更新 hall-provider.override.json"),
                      tr("点「重试」验证新密钥"),
                      tr("暂时先用「打开原站」+「选择已下载的文件…」导入（完全离线）") };
            break;
        case HallError::BlockedByWaf:
            title = tr("被站点防火墙拦下");
            meta = tr("站点前面的 Cloudflare 对这次请求发起了质询（HTTP 403），不是断网，也不是 key 失效。");
            why = tr("质询页要求执行一段脚本或点一次验证，Qt 网络栈不会执行它；"
                     "浏览器通道通常能过一次，但也可能被更严格的规则挡住。");
            steps = { tr("点「重试」——自动模式会改走本机浏览器再试一次"),
                      tr("换一条网络或代理出口"),
                      tr("打开原站挑图，下载后用「选择已下载的文件…」导入") };
            break;
        case HallError::SchemaChanged:
            title = tr("CTMMaps 的数据格式变了");
            meta = tr("返回的是合法 JSON，但关键字段（slug / name）不见了 —— 站方改版了接口。");
            why = tr("程序按旧结构解析会拿到一堆空标题；这一版先停下，不把坏数据写进本地缓存。");
            steps = { tr("点「重试」看是否只是某一次异常返回"),
                      tr("把「技术细节」里的原文反馈给维护者"),
                      tr("先用「打开原站」+「选择已下载的文件…」导入") };
            break;
        case HallError::Parse:
            title = tr("CTMMaps 返回的数据看不懂");
            meta = tr("网络是通的，但返回的内容不是预期的 JSON —— 站方可能改了接口。");
            why = tr("接口字段变了，程序按旧结构解析会拿不到列表。");
            steps = { tr("过一会儿再点「重试」"),
                      tr("把「技术细节」里的原文记下来反馈") };
            break;
        default:
            title = tr("连不上 CTMMaps");
            meta = tr("没有取到数据。");
            steps = { tr("重试一次"), tr("用「出网诊断」看卡在哪一步") };
            break;
    }

    m_title->setText(title);
    m_meta->setText(tr("%1 · 当前通道：%2").arg(meta, transportNote));

    QStringList lines;
    for (int i = 0; i < steps.size(); ++i) {
        lines.append(QStringLiteral("<p style='margin:0 0 6px 0'>%1&nbsp;%2</p>")
                         .arg(QStringLiteral("<span style=\"color:%1\">%2</span>")
                                  .arg(ui::accentColor().name(), QString(QChar(0x2460 + i))),
                              steps.at(i).toHtmlEscaped()));
    }
    m_tips->setText(lines.join(QString()));

    QString detailText =
        tr("数据地址：%1（来源：%2）\n失败原因：%3\n当前通道：%4")
            .arg(endpoint,
                 providerSource,
                 detail.isEmpty() ? reason : QStringLiteral("%1（%2）").arg(reason, detail),
                 transportNote);
    if (!why.isEmpty())
        detailText += QStringLiteral("\n\n") + why;
    m_detail->setText(detailText);
    m_detail->setVisible(m_detailToggle->isChecked());
    m_probeResult->setVisible(false);
    if (m_relayAction != nullptr) {
        m_relayAction->setVisible(kind == HallError::Blocked || kind == HallError::Tls ||
                                  kind == HallError::Timeout || kind == HallError::BlockedByWaf);
    }
}

void HallFailurePanel::setProbeRunning()
{
    m_probeResult->setVisible(true);
    m_probeResult->setEnabled(false);
    m_probeResult->setText(tr("诊断中…"));
}

void HallFailurePanel::setProbeResult(bool ok, int elapsedMs, const QString& detail)
{
    m_probeResult->setVisible(true);
    m_probeResult->setEnabled(true);
    m_probeResult->setText(ok ? tr("✓ 出网正常（%1 ms） · %2").arg(elapsedMs).arg(detail)
                              : tr("✗ 出网失败（%1 ms） · %2").arg(elapsedMs).arg(detail));
}

void HallFailurePanel::showRelayHelp()
{
    const QString code = QStringLiteral(
        "// Cloudflare Workers → 新建 Worker，粘贴这段，部署后得到 https://xxx.workers.dev\n"
        "const UPSTREAM = 'https://qtxjbukjyuylqjgiphxs.supabase.co';\n"
        "\n"
        "export default {\n"
        "  async fetch(request) {\n"
        "    if (request.method !== 'GET' && request.method !== 'HEAD') {\n"
        "      return new Response('Method Not Allowed', { status: 405 });\n"
        "    }\n"
        "    const url = new URL(request.url);\n"
        "    if (!url.pathname.startsWith('/rest/v1/')) {\n"
        "      return new Response('Forbidden', { status: 403 });\n"
        "    }\n"
        "    const target = UPSTREAM + url.pathname + url.search;\n"
        "    const headers = new Headers();\n"
        "    for (const k of ['apikey', 'authorization', 'accept', 'prefer', 'range']) {\n"
        "      const v = request.headers.get(k);\n"
        "      if (v) headers.set(k, v);\n"
        "    }\n"
        "    const response = await fetch(target, { method: request.method, headers });\n"
        "    const out = new Response(response.body, response);\n"
        "    out.headers.set('Access-Control-Allow-Origin', '*');\n"
        "    return out;\n"
        "  },\n"
        "};\n");

    QDialog dialog(this);
    dialog.setWindowTitle(tr("反代模板（Cloudflare Workers）"));
    dialog.resize(680, 460);
    auto* layout = new QVBoxLayout(&dialog);

    auto* steps = new QLabel(tr(
                                 "① 打开 dash.cloudflare.com → Workers & Pages → Create → Worker；\n"
                                 "② 把下面的代码整体粘贴进去，Deploy；\n"
                                 "③ 复制它给的 https://<名字>.<账号>.workers.dev；\n"
                                 "④ 回到「地图设置 → 大厅数据地址」填这个域名（不要带 /rest/v1），保存。\n"
                                 "之后大厅、封面、评论全部走你的 Worker，不再受本机线路影响。"),
                             &dialog);
    steps->setWordWrap(true);
    steps->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(steps);

    auto* codeView = new QPlainTextEdit(&dialog);
    codeView->setPlainText(code);
    codeView->setReadOnly(true);
    codeView->setLineWrapMode(QPlainTextEdit::NoWrap);
    layout->addWidget(codeView, 1);

    auto* buttons = new QHBoxLayout();
    auto* copy = new QPushButton(tr("复制代码"), &dialog);
    auto* openDash = new QPushButton(tr("打开 Cloudflare 控制台"), &dialog);
    auto* close = new QPushButton(tr("关闭"), &dialog);
    buttons->addWidget(copy);
    buttons->addWidget(openDash);
    buttons->addStretch(1);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(copy, &QPushButton::clicked, &dialog, [code, copy] {
        QApplication::clipboard()->setText(code);
        copy->setText(tr("已复制 ✓"));
    });
    connect(openDash, &QPushButton::clicked, &dialog, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://dash.cloudflare.com/?to=/:account/workers-and-pages")));
    });
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    dialog.exec();
}

}  // namespace maps
