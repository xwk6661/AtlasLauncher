# Atlas Program Info

Atlas 的品牌与打包元数据（应用名、app id `org.atlas.Atlas`、图标、桌面文件、
AppStream 元数据、Windows 资源、man page、安装器脚本）。这里决定「装出来长什么样」，
与 `launcher/` 里的功能代码无关。

## Atlas 自己的

- 应用名 `Atlas`、app id `org.atlas.Atlas`、可执行文件名 `atlas`
- `atlas.rc.in` / `atlas.manifest.in` / `atlas.6.scd.in` / `win_install.nsi.in`
- `org.atlas.Atlas.{desktop,metainfo,mime}.*`、`org.atlas.Atlas*.svg`
- URL 协议 `atlas://`（与上游的 `prismlauncher://` 分开，两个启动器可共存）

## 沿用的（技术必需，不是耦合）

| 项 | 原因 |
| --- | --- |
| `Launcher_META_URL` = `meta.prismlauncher.org` | Atlas 不自建版本清单服务，改了就没有版本可装 |
| `org.prismlauncher.EntryPoint` | 游戏 jar 里的 Java 主类名，写死在 jar 内 |
| `x-prismlauncher-*`（packwiz） | 包格式规范的字段名 |

完整清单与「为什么不能改」见 `docs/atlas/07-发布清单.md` §7.1。

## 图标

![图标在 16–256 px 与深色背景下的效果](../docs/atlas/images/atlas-icon-sizes.png)

应用图标现在是**位图母图**：`org.atlas.Atlas.png`（1024 RGBA，六边形三分色瓦片 + 八芒星）。
它由 2048 的渲染稿去背（背景 + 投影一起去掉）、裁到内容、四周留 6% 后降采样而来；qrc 直接引用这份 PNG。
**仓库里没有矢量原稿**，位图就是唯一标准。用过的四版与所有候选原稿都在
[`archive/`](archive/README.md)：那是**唯一一份图标档案**（含对照图、每版 README、回滚步骤），
本文件不重复列。一句话版：11-25 矢量 → 11-26 位图 → 11-26 字母 A（半小时）→ 11-27 现在这版。

| 文件 | 谁在用 |
| --- | --- |
| `org.atlas.Atlas.png` | **原稿**（1024 RGBA，带 6% 留白）；生成 ico/icns 的大尺寸档与 `_256.png` |
| `org.atlas.Atlas.icon.png` | 由母图按实心边界铺满（`tight()`，2% 留白）的 256 版；**编进 Qt 资源**（`atlas.qrc.in`），当窗口 / 关于页 / 快捷方式图标 |
| `atlas.ico` | `atlas.rc.in` 嵌进 `atlas.exe`（16/24/32/48/64/128/256，小于 256 用 BMP、256 用 PNG）；**16–48 用铺满母图**，64+ 用原母图 |
| `atlas.icns` | macOS 包（16–1024，画布 80% 留白） |
| `org.atlas.Atlas_256.png` | README 顶部与文档用的 256 px 位图 |
| `../launcher/resources/multimc/scalable/launcher.png` | 主题图标（「导出为 Atlas (zip)」那个动作），**是 `.icon.png` 的副本**，2026-11-27 从 SVG 换成位图 |

改图之后**必须重新生成**二进制：

```bash
python prepare_icon.py <源图>   # 换图时：去背 / 裁边 / 留 6% → 1024 RGBA 母图（可加 --preview）
python genicons.py              # 派生 atlas.ico / atlas.icns / _256.png / .icon.png
cp org.atlas.Atlas.icon.png ../launcher/resources/multimc/scalable/launcher.png
```

只想重新生成二进制（母图没变）就只跑第二、三条。

> `genicons.py` **位图优先**：直接读 `org.atlas.Atlas.png`，逐尺寸 LANCZOS 降采样，组装 ICO
> （<256 用 BMP、256 用 PNG）与 ICNS（7 槽 PNG）。只有 PNG 缺失、同时放了 `org.atlas.Atlas.svg`
> 才会退回无头浏览器渲染 —— 防止仓库里的旧 SVG 悄悄顶掉定稿。生成结果提交进仓库，
> **构建本身不需要任何渲染工具**。
> **小尺寸的取舍**：16–48 px 用 `tight()` 裁到实心边界（瓦片占约 95%），否则在任务栏里只剩中间一小块。
> 许可与署名见仓库根 `THIRD-PARTY-NOTICES.md` 的「品牌与图标」节。

## 待办

- `../launcher/resources/multimc/scalable/launcher.png` 是 `.icon.png` 的副本，**改图时要手动再拷一次**
  （两处必须是同一份字节，否则菜单里那个小图标会跟窗口图标不一致）。
- `instance_icons.svg`（实例占位图）与 `org.atlas.Atlas.Social.svg`（社交预览图）仍是上游素材，
  署名保留在 `THIRD-PARTY-NOTICES.md`；换成自绘素材时一并替换。
