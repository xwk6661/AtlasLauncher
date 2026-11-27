# 图标留档 · 2026-11-26（位图候选 A）

这是 Atlas 上一版应用图标：**六边形地图瓦片 + 等距立方体 + 罗盘指针**的 3D 渲染稿，
2026-11-26 22:23 定稿（位图母图），2026-11-27 换成新的一套（六边形三分色 + 八芒星）后归档。

| 文件 | 原来的用途 |
| --- | --- |
| `org.atlas.Atlas.png` | 1024 RGBA 母图；派生 `atlas.ico` / `atlas.icns` / `_256.png` / `.icon.png` |

**为什么留档**：这一版是唯一一版"渲染稿直接当母图"的定稿，回滚时不必再找原始 2048 素材；
原始候选图在 [`../source-2026-11-26/`](../source-2026-11-26/)。

## 回滚到这一版

1. 把本目录的 `org.atlas.Atlas.png` 复制回 `../../org.atlas.Atlas.png`；
2. `launcher/resources/multimc/scalable/launcher.png` 用回滚后重新生成的 `.icon.png` 覆盖；
3. `cd program_info && python genicons.py`（位图优先，不需要浏览器）；
4. 重新构建 → 打包 → 装机（`tools/deploy-local.ps1`）。

> 图标只有一个入口（`Application::logo()` + `atlas.rc` + `atlas.qrc.in`），仓库里同时只留一套，
> 其余一律进 `archive/`。
