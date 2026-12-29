<!--
  覆盖：产品定位、核心能力、快速上手、版本支持与已知限制、下载校验、构建入口与许可声明（面向外部用户；开发文档入口在 docs/atlas/README.md）。
  **状态**：现行
  最后核对：2026-12-29（以 1.0.0 发布准备为基准，同步分通道下载源与 MCIM 镜像说明；动态统计与测试基线统一以 docs/atlas/04-进度与待办.md 为准）。
-->

<p align="center">
  <img alt="Atlas" src="program_info/org.atlas.Atlas_256.png" width="128" height="128">
</p>

<h1 align="center">Atlas Launcher</h1>

<p align="center">
  <b>以地图为中心的 Minecraft 启动器</b><br />
  点一张地图，直接落进它的世界。
</p>

<p align="center">
  <a href="https://github.com/xwk6661/AtlasLauncher/releases"><img alt="Release" src="https://img.shields.io/github/v/release/xwk6661/AtlasLauncher?include_prereleases&label=Release&color=orange"></a>
  <a href="https://github.com/xwk6661/AtlasLauncher/actions/workflows/ci-windows.yml"><img alt="CI" src="https://img.shields.io/github/actions/workflow/status/xwk6661/AtlasLauncher/ci-windows.yml?branch=main&label=CI"></a>
  <img alt="Platform" src="https://img.shields.io/badge/platform-Windows%20x64-lightgrey">
  <img alt="Qt" src="https://img.shields.io/badge/Qt-6.8-41cd52">
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-GPL--3.0--only-blue"></a>
</p>

> **平台与签名说明**：Atlas Launcher 当前提供 **Windows x64 便携版**（未做代码签名，首次运行可能触发 Windows SmartScreen 提示，请从官方 Releases 下载并核对 SHA-256）。欢迎通过 [Issues](https://github.com/xwk6661/AtlasLauncher/issues) 反馈问题。

## 为什么做 Atlas

普通启动器的流程是「先选版本 → 启动游戏 → 等主菜单 → 进单人游戏挑存档」。游玩 CTM / RPG / 解谜地图时，这会带来两个典型痛点：

1. **版本错配会不可逆毁档**：用高版本客户端打开旧版地图存档，游戏会自动单向升级存档结构，命令方块、红石时序和怪物 AI 往往直接失效。
2. **一图一实例容易撑爆硬盘**：为避免串档手动建几十个实例，又会重复占用大量资源与配置精力。

Atlas 把顺序反过来：**拖入一张地图压缩包，启动器自动推断它的原生版本、建好物理隔离的实例；之后点一下卡片，直接落在地图出生点。**

| 核心约束 | 实现方式 |
| --- | --- |
| **绝不盲猜毁档** | 直接嗅探压缩包内 `level.dat`（`Data.Version.Name` / `DataVersion`）并结合文本旁证做三级版本判定；无法确定版本时**拒绝导入**，跨主次版本强制人工确认 |
| **原生机制还原** | 每张地图运行在其原生 Minecraft 版本与对应加载器上，不做跨版本转换 |
| **存储空间可控** | 每个实例仅独立维护自己的 `--gameDir`，`assets` / `libraries` / `java` 全局共享且支持一键迁移至其他磁盘 |

## 核心功能

### 地图导入与直连游玩
- **一张地图 = 一个独立实例**：支持直接拖入 `zip` / `rar` / `7z` 地图包，免解压单趟嗅探，只解出目标存档并自动装好随包材质包与模组，实例之间完全隔离。
- **点开即进图**：
  - **1.20+**：调用官方 `--quickPlaySingleplayer`，并配合随包 `introskip` 跳过「实验性设置」二次确认页；
  - **1.6.1 – 1.19.4**：通过随包 Java Agent（内置 60 张版本符号表）直接从标题页切入目标存档。
- **退出即关，不丢进度**：监听存档落盘信号，确认区块保存完成后再结束游戏进程。
- **导入预设九项游戏设置**：导入时可一次性勾选语言、键位、全屏、云、自动跳跃、视角、视野、画面晃动、亮度，并按目标 MC 版本能力自动落地到 `options.txt`。
- **Java 按版本自动匹配**：`≤1.16.5 → Java 8`、`1.17 → Java 16`、`1.18–1.20.4 → Java 17`、`≥1.20.5 → Java 21`；仅在玩家未手动指定 Java 的实例上自动选择，绝不覆盖手动配置。

### 地图管理与日常体验
- **地图厅 / 整合厅分离**：地图实例与普通整合包实例自动分厅展示，工具栏一键切换，各自独立记忆选中项、分组折叠状态与排序方式。
- **归档实例清空间**：通关或暂不游玩的地图/整合包可右键「归档实例…」，清理存档、日志或可重下的官方模组以释放磁盘，同时保留评分、笔记、游玩时长与关联信息；日后点击「重新安装」即可装回。
- **本地地图库与 CTM 地图大厅**：
  - 本地库按「系列 → 地图」两层组织，支持重命名、分类归组、关联大厅条目与安全删除；
  - 地图大厅离线内置 CTM Maps 整库索引，支持搜索、筛选、查看简介与评论，并直观标注本地是否已入库（下载地图交由系统浏览器完成，启动器不内置第三方网盘下载）。
- **模组预设与下载容错**：支持按实例版本和加载器现查 Modrinth / CurseForge 并自动补全依赖；下载栈内置断点续传、慢速/空闲看门狗、多线程分片、官方源与 BMCLAPI / MCIM 镜像互备，并支持按通道（主资源 / NeoForge / Forge / Fabric / 模组源）独立切换下载源。
- **一键导出诊断包**：遇到问题时，在「设置 → 地图 → 诊断」点击「导出诊断包…」，即可自动打包脱敏环境报告、启动日志、实例元数据与 Agent 日志（**不包含账号与游戏内容**）。

## 快速上手

1. **下载并解压**：从本仓库 [Releases](https://github.com/xwk6661/AtlasLauncher/releases) 下载 `Atlas-<版本>-win64-release.zip`，解压到**任意可写目录**（例如 `D:\Games\Atlas`，请勿放在 `C:\Program Files`）。
2. **首次启动**：双击 `atlas.exe`（便携版已内置中文界面）。若 Windows SmartScreen 弹出「未知发布者」，点击「更多信息」→「仍要运行」。
3. **登录正版账号**：点击右上角头像 →「添加账号」，使用拥有正版 *Minecraft: Java Edition* 的微软账号登录。
4. **导入第一张地图**：点击「添加实例 → 导入」或直接将地图压缩包（`.zip` / `.rar` / `.7z`）拖入窗口，确认识别出的版本与游戏选项后完成导入。
5. **直接进图**：选中地图卡片点击「启动」。首次启动该 MC 版本需下载核心与素材文件，完成后将直接进入世界。

<details>
<summary>查看便携版目录结构（备份与迁移）</summary>

所有数据均保存在 `atlas.exe` 同级目录（由 `portable.txt` 触发便携模式）：

```text
Atlas/
├─ atlas.exe            启动器主程序
├─ portable.txt         便携模式标记文件
├─ accounts.json        账号信息（切勿公开分享）
├─ instances/           各实例独立目录（存档、模组、笔记与设置）
├─ maps/                本地地图库与大厅缓存
├─ assets/ libraries/ java/   全局共享资源（可在「设置 → 资源」一键迁至其他盘）
└─ logs/                启动器运行日志
```

备份或换机时，直接复制整个目录即可。

</details>

## 版本支持与已知限制

### 直连轨道支持矩阵

| Minecraft 版本 | 自动进图方式 | 说明 |
| --- | --- | --- |
| **1.20+** | 官方 `--quickPlaySingleplayer` + `introskip` | 已实机验证 1.21.1（Fabric）/ 1.21.9，自动跳过实验性设置确认页 |
| **1.6.1 – 1.19.4**（不含 1.17 / 1.18） | 随包 Java Agent（60 张符号表） | 已实机验证 1.8.9 / 1.9.4 / 1.12 Forge / 1.16.5 / 1.19.3 |
| **1.17 / 1.18** | 停在主菜单（需手动选档） | 这两个版本缺少 `WorldOpenFlows` 入口类，暂不支持自动进图 |

> 完整的功能验证档位（编译 / 单测 / 真实产物 / 真机实测）与当前测试基线，统一维护在 [`docs/atlas/04-进度与待办.md`](docs/atlas/04-进度与待办.md) 与 [`docs/atlas/05-验证记录.md`](docs/atlas/05-验证记录.md)。

### 已知限制

| 限制 | 说明 |
| --- | --- |
| **仅支持 Windows x64** | 暂未提供 Linux / macOS 构建与安装包 |
| **未做代码签名** | 首次运行会触发 Windows SmartScreen 提示，请务必核对官方 Releases 的 SHA-256 |
| **1.17 / 1.18 不支持自动进图** | 启动后停在主菜单，其余管理功能正常 |
| **26.x 新布局且无版本号** | 存档内缺失版本字段时会拒绝导入，避免误判低版本造成不可逆降级 |
| **不支持 RAR5 分卷与加密头** | 地图包默认按单包分发，遇到分卷或加密头请先转为单个 `.zip` |
| **大厅依赖第三方站点** | CTM Maps 不可达时自动降级为纯本地地图库 |
| **需要正版账号** | 本项目不包含、不分发任何 Minecraft 游戏文件 |

## 下载与校验

请**仅从本仓库的 [Releases](https://github.com/xwk6661/AtlasLauncher/releases) 页面**下载官方便携包，切勿使用来源不明的第三方转载包：

- `Atlas-<版本>-win64-release.zip`：解压即用，内置 VC++ 运行库、中文翻译、说明文档 `README-Atlas.txt` 与全部许可文本。
- `Atlas-<版本>-win64-release.zip.sha256`：完整性校验文件。

下载后建议在 PowerShell 中核对 SHA-256：

```powershell
Get-FileHash .\Atlas-1.0.0-win64-release.zip -Algorithm SHA256
Get-Content .\Atlas-1.0.0-win64-release.zip.sha256
```

## 常见问题与排障

- **点击启动后停在主菜单，没有自动进图？**
  先确认地图版本不是 `1.17` / `1.18`，然后检查 `logs\Atlas-0.log` 中的 `Map launch plan:` 日志行，或直接导出诊断包提交 Issue。
- **游戏内视角乱转或输入异常？**
  请先关闭或断开 ToDesk、向日葵等远程控制软件（其虚拟输入设备会影响旧版 Minecraft 视角）。
- **如何快速反馈问题？**
  在启动器内打开「设置 → 地图 → 诊断 → **导出诊断包…**」，将生成的 `.zip` 附在 [Bug Issue](https://github.com/xwk6661/AtlasLauncher/issues/new/choose) 中即可。

## 从源码构建

需要 Windows 10/11 x64 + Visual Studio 2022 **17.8+**（需支持 C++23 `std::expected`）+ Qt **6.8.x**（`msvc2022_64` + `qtnetworkauth`）+ CMake **3.28+** + Ninja + JDK 8。完整依赖与排错见 [`BUILDING.md`](BUILDING.md)。

```powershell
git clone --recursive https://github.com/xwk6661/AtlasLauncher.git
cd AtlasLauncher
Copy-Item CMakeUserPresets.json.example CMakeUserPresets.json   # 按本机修改 Qt / vcpkg / JDK 路径
cmake --preset win-local
cmake --build --preset win-local
```

## 文档与参与

| 入口 | 用途 |
| --- | --- |
| [`BUILDING.md`](BUILDING.md) | 干净 Windows 环境三步构建、运行测试与打包 |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | 提 Issue / PR 流程、验证档位、CI 门禁与代码约定 |
| [`CHANGELOG.md`](CHANGELOG.md) | 面向用户的版本变更记录 |
| [`SECURITY.md`](SECURITY.md) | 安全漏洞私密披露通道（请勿公开提交） |
| [`docs/atlas/README.md`](docs/atlas/README.md) | 完整工程文档索引（设计、决策、进度、验证、发布清单） |
| [Issues](https://github.com/xwk6661/AtlasLauncher/issues) / [Discussions](https://github.com/xwk6661/AtlasLauncher/discussions) | Bug 反馈与使用交流 |

## 许可与致谢

**Atlas 以 [GPL-3.0-only](LICENSE) 开源发布。**

本项目代码基于 [Prism Launcher](https://github.com/PrismLauncher/PrismLauncher)（上游为 PolyMC / MultiMC，GPL-3.0），原贡献者版权声明见 [`COPYING.md`](COPYING.md)。第三方依赖、数据来源与素材许可清单见 [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md)，完整许可文本收录在 [`LICENSES/`](LICENSES/README.md) 并随便携包一同分发。

> **免责声明**：Atlas 是独立、非官方的开源项目，与 Mojang、Microsoft、Prism Launcher、PolyMC、MultiMC 及 ATLauncher 均无隶属关系，也未获其背书。本项目不包含任何 Minecraft 游戏文件。
>
> Atlas is an independent, unofficial project. It is **not** affiliated with, endorsed by, or sponsored by Prism Launcher, PolyMC, MultiMC, Mojang, or Microsoft. Prism Launcher code is used under GPL-3.0; original authors are credited in [`COPYING.md`](COPYING.md) and the in-app credits.

- **品牌与图标**：应用图标（`program_info/org.atlas.Atlas.png`）按 **CC BY-SA 4.0** 授权（设计演进与历史归档见 [`program_info/archive/`](program_info/archive/README.md)）。
- **界面图标主题**：沿用 Breeze（LGPL-3.0+）、Material（Apache-2.0 / OFL-1.1）、Legacy（Apache-2.0）、Simple（GPL-3.0），详情见 [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md#品牌与图标) 与 [`LICENSES/packages/icon-themes.txt`](LICENSES/packages/icon-themes.txt)。
- **外部数据与服务**：仅通过公开只读接口访问，版权归各站点与作者所有，未建立正式合作关系：[CTM Maps](https://ctmmaps.com/)、[Modrinth](https://modrinth.com/)、[CurseForge](https://www.curseforge.com/)、[optifine.net](https://optifine.net/)、[BMCLAPI](https://bmclapi2.bangbang93.com/) 及 Mojang 官方清单服务。
