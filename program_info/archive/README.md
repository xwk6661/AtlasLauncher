# 图标档案

Atlas 应用图标的所有版本与候选原稿都收在这里：**用于翻旧账、回滚、以及挑下一版**。
当前构建用的是哪一份，看 `../README.md` 的「图标」一节；这里的任何文件都**不参与构建**。

![版本与候选对照](../../docs/atlas/images/icon-history.png)

---

## 1. 用过的四版

| 目录 | 设计 | 用过的日期 | 原始形态 | 状态 |
| --- | --- | --- | --- | --- |
| [`icon-2026-11-25/`](icon-2026-11-25/) | 地图瓦片 + 等距立方体 + 罗盘 | 11-25 18:20 → 11-26 20:43 | 矢量（512 viewBox SVG，6 个文件） | 已归档 |
| [`icon-2026-11-26-hex-tile/`](icon-2026-11-26-hex-tile/) | 六边形瓦片 + 立方体 + 罗盘 | 11-26 22:23 → 11-27 18:22 | 位图（1024 RGBA 母图） | 已归档 |
| [`icon-2026-11-26-letter-a/`](icon-2026-11-26-letter-a/) | 六边形 + 3D 字母 A | 11-26 21:45 → 22:21（半小时） | 矢量（512 viewBox SVG） | 已归档 |
| **当前** | 六边形三分色 + 八芒星 | 11-27 18:22 → 现在 | 位图（1024 RGBA 母图，无矢量版） | **在用** |

> 表里没有 11-25 之前的：那之前沿用上游 Prism 的图标，仓库里只剩一份旁证
> `../org.atlas.Atlas.Social.svg`（上游 Prism logo 的社交预览图，不参与构建）。

每个目录都有 `README.md`（这一版是什么、怎么回滚）；两个矢量版另有 `preview.png`
（512 px 渲染结果，方便直接在资源管理器里看，不用装 SVG 预览器）。

## 2. 候选原稿（还没用过的）

| 目录 | 内容 |
| --- | --- |
| [`source-2026-11-26/`](source-2026-11-26/) | 11-26 的两张 2048 候选：`candidate-a-hex-tile.png`（采用，成了上面第二版）、`candidate-b-letter-a.png`（未采用） |
| [`source-2026-11-27/`](source-2026-11-27/) | 11-27 的三张 2048 候选：`candidate-a-map-cube-2048.jpeg`（地图立方体 + 罗盘针，未采用）、`candidate-b-hex-star-2048.jpeg`（**当前这版的原稿**）、`candidate-c-terrain-cube-2048.jpeg`（分层地形 + 白方块 + 红箭头，未采用） |

原稿是 2048×2048 的 AI 生成渲染（维护者提供），**不入库**（4 MB 级，`.gitignore` 已挡住），
目录与 README 入库。

## 3. 挑一张换上（三步）

任何一张 2048 渲染稿都能走同一条流水线，口径写在 [`../../docs/atlas/06-变更记录.md`](../../docs/atlas/06-变更记录.md) §143：

```bash
cd program_info

# 1) 去背 + 裁边 + 留 6%，产出 1024 RGBA 母图（先看一眼预览图再决定）
python prepare_icon.py archive/source-2026-11-27/candidate-a-map-cube-2048.jpeg \
    --preview "$TEMP/atlas-icon-preview.png"

# 2) 由母图派生 atlas.ico / atlas.icns / _256.png / .icon.png
python genicons.py

# 3) 主题里那个小图标是 .icon.png 的副本，改图后必须再拷一次
cp org.atlas.Atlas.icon.png ../launcher/resources/multimc/scalable/launcher.png
```

然后 `tools/deploy-local.ps1`（构建 → 打包 → 装机）。想把**当前**这版留档，先把
`org.atlas.Atlas.png` 复制进一个新目录（`icon-YYYY-MM-DD-<主题>/`）并补 README。

`prepare_icon.py` 的默认行为是**连投影一起去掉**；要保留投影加 `--keep-shadow`
（会还原成半透明黑，浅色背景的场景图更合适，深色任务栏上会有一圈淡影）。

## 4. 一句提醒

同一个时间点仓库里**只允许一套**图标在构建（`Application::logo()` + `atlas.rc` + `atlas.qrc.in`）。
定稿换版时：新版进 `program_info/`，旧版进这里，别留两套并行 —— 否则下一个人分不清哪套在生效。
