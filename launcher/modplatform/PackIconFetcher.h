// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Atlas Launcher - 以地图为中心的 Minecraft 启动器
 *  Copyright (c) 2026 Atlas contributors
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

class BaseInstance;
class QNetworkReply;

/**
 * 从 Modrinth / CurseForge 给实例抓一张真正的图标。
 *
 * 两条路，先走能确定的：
 *   1. **按关联**：实例里有 `ManagedPackID`（导入时记下的工程 id）就直接查工程；
 *   2. **按名字**：没有 id 就搜（只认标题与实例名/包名**完全一致**的结果，
 *      宁可抓不到也不抓错一张图 —— 抓错比没有更让人困惑）。
 *
 * 抓到后交给 `IconList::installIcon`：webp 会被解码并存成 PNG，键名 `AtlasPack_<名字>`，
 * 写进 `instance.cfg` 的 `iconKey`。
 *
 * 全程跑在调用者线程（主线程）的异步请求上，不阻塞界面。用法：
 *     auto* fetcher = new PackIconFetcher(instance, parent);
 *     connect(fetcher, &PackIconFetcher::finished, ...);
 *     fetcher->start();
 */
class PackIconFetcher : public QObject {
    Q_OBJECT

   public:
    explicit PackIconFetcher(BaseInstance* instance, QObject* parent = nullptr);

    /// 值得自动抓的实例：有平台关联、且当前不是平台给的图标（`modrinth_*` / `curseforge_*`）。
    static bool isCandidate(const BaseInstance* instance);

    void start();

   signals:
    /// 阶段提示（查工程 / 下载 / 处理），给进度对话框更新文案用
    void progress(const QString& message);
    void finished(bool ok, const QString& message);

   private:
    void fetchModrinthProject(const QString& projectId);
    void searchModrinth();
    void fetchFlameProject(const QString& projectId);
    void searchFlame();
    void downloadIcon(const QUrl& url);
    void applyIcon(const QByteArray& data, const QString& suffix);
    void fail(const QString& message);
    void succeed(const QString& message);

    QNetworkReply* get(const QUrl& url, bool flameApi = false);

    BaseInstance* m_instance = nullptr;
    QString m_source;   // "Modrinth" / "CurseForge"，只用于提示
    QString m_title;
    bool m_fallbackToFlame = false;   // 没有平台关联时：Modrinth 搜不到再试 CurseForge
};
