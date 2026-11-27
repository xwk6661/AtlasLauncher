# 图标原始素材 · 2026-11-27

2026-11-27 一次性给了三张 2048×2048 的 AI 生成渲染稿（维护者提供，浅灰底、无 alpha、带柔和投影）。
**只有候选 B 被采用**，另外两张留在这里备选 —— 想换的时候按 [`../README.md`](../README.md) §3 走三步即可。

| 文件 | 设计 | 结果 |
| --- | --- | --- |
| `candidate-a-map-cube-2048.jpeg` | 蓝色立方框 + 白色方块 + 绿金缎带 + 罗盘针 | 未采用 |
| `candidate-b-hex-star-2048.jpeg` | 六边形三分色瓦片（绿 / 蓝 / 橙）+ 八芒星（银白 + 红色顶针） | **采用**：去背后生成 `../../org.atlas.Atlas.png` |
| `candidate-c-terrain-cube-2048.jpeg` | 橙 / 绿 / 蓝三层地形 + 白色方块 + 红色箭头 | 未采用 |

三张都验过能被同一套口径干净去背（`python ../../prepare_icon.py <图>`）：泛洪吃掉背景与投影，
主体是饱和色，边界不会漏。横向对比见 [`docs/atlas/images/icon-history.png`](../../../docs/atlas/images/icon-history.png)。

**不是构建输入**：图本身不入库（`.gitignore` 挡了本目录的 `*.jpeg`），目录与这份说明入库。

## 处理口径

写在脚本里，不靠人记：[`../../prepare_icon.py`](../../prepare_icon.py)。摘要：

1. 背景色取四边 8 px 环的中位色（这张图约 `#f0f1f5`，有轻微渐变，不能全图色键）；
2. 从四边泛洪，把「色差 < 16」或「彩度 ≤ 26 且亮度 150–239」（中性灰投影）的连通区域标为外部；
3. 只留最大连通块（投影碎片与 JPEG 噪点会变成孤岛）；
4. alpha 腐蚀 1 px + 高斯羽化 0.8，去掉与浅底混色的那一圈；
5. 裁到 `alpha > 8`（这张约 1135×1267），补 6% 透明边，LANCZOS 降到 1024。

产出的母图是 `../../org.atlas.Atlas.png`，再由 `python ../../genicons.py` 派生
`atlas.ico` / `atlas.icns` / `_256.png` / `.icon.png`。口径出处：[`06 §143`](../../../docs/atlas/06-变更记录.md)。
