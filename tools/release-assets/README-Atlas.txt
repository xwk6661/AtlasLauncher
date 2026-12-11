Atlas Launcher —— 以地图为中心的 Minecraft 启动器（1.0.0）
=========================================================

点一张地图，直接落进它的世界。基于 Prism Launcher（GPL-3.0-only，非官方）。
项目主页与官方发布：https://github.com/xwk6661/AtlasLauncher/releases


一、这是什么
------------

普通启动器是「先选版本 → 等主菜单 → 挑存档」，Atlas 把顺序反过来：
导入一个地图压缩包，它就替你建好一个隔离的实例，之后点卡片就能直接进图。

    · 一张地图 = 一个实例：只解这一个存档，材质包与随包模组就地装上，互不影响
    · 版本由存档推断：读 level.dat 与文本旁证，给出结论、置信度与证据；
      判不出来就拒绝导入，绝不猜（用高版本打开旧存档会不可逆地升级存档）
    · 点开就进图：1.20 及以上用官方 --quickPlaySingleplayer 并跳过实验性确认页；
      1.6.1–1.19.4（不含 1.17/1.18）用随包的 Java Agent
    · 退出即关：确认存档落盘后才结束游戏进程，不丢进度
    · Java 按版本自动选：1.16.5 及更早用 8、1.17 用 16、1.18–1.20.4 用 17、
      1.20.5 及以上用 21
    · 地图厅 / 整合厅分离：地图实例与整合包实例分开管理，支持归档释放空间与重新安装


二、第一次使用
--------------

1. 解压到一个【你有写权限】的目录（例如 D:\Games\Atlas）。
   不要放在 C:\Program Files —— 这是便携版，数据就写在 exe 旁边。
2. 双击 atlas.exe。中文界面已随包内置；首次运行若出现 Windows SmartScreen
   「未知发布者」提示（便携包未做代码签名），请点击「更多信息」→「仍要运行」。
3. 右上角头像 → 添加账号 → 用微软账号登录（需要正版 Minecraft: Java Edition）。
4. 左侧「添加实例」→「导入」→ 选一个地图 zip / rar / 7z，或直接把压缩包拖进窗口。
   导入前会让你确认版本、语言与九项游戏设置。
5. 选中实例 → 右侧出现地图卡片 → 点「启动」。
   第一次启动该版本需要联网下载核心、依赖与素材，视网速可能要几分钟。


三、数据都在哪
--------------

全部在 atlas.exe 所在的目录里（便携模式）：

    instances\        每个地图/整合包实例（存档、模组、笔记、设置）
    maps\             本地地图库索引与大厅缓存
    agents\           随包释放的 Java Agent（quickboot / introskip）
    assets\ libraries\ java\     跨实例共享的资源（可整体搬到别的盘）
    accounts.json     账号信息（请勿分享给他人）
    logs\             启动器日志

备份 = 复制整个目录。换机器 = 把目录搬到新机器再运行。
「设置 → 资源」里可以把 assets / libraries / java 迁到别的盘，不会重新下载。
不常玩的地图可右键「归档实例…」释放存档空间，评分、笔记与游玩时长都会保留。


四、已知限制
------------

· 只有 Windows x64 便携包，没有安装器，暂不支持 Linux / macOS。
· 未做代码签名，SmartScreen 会提示「未知发布者」；请只从官方 Releases 下载并核对 SHA-256。
· 界面以中文为主；少数未翻译条目会回落到英文。
· 1.17 / 1.18 无法自动进图（游戏没有对应的入口类），会停在主菜单。
· 26.x 新布局且存档内无版本号时会拒绝导入，避免误判成低版本导致不可逆降级。
· 不支持 RAR5 分卷包与加密头；遇到此类压缩包请先转为单个 zip。
· 大厅（发现地图）依赖第三方站点 CTM Maps，站点不可达时会退化成纯本地地图库；
  下载地图一律交给系统浏览器，启动器内不下载地图。

完整的功能状态与验证记录，见 GitHub 仓库的 docs/atlas/。


五、出问题了怎么办
------------------

推荐直接导出诊断包：
    打开「设置 → 地图 → 诊断 → 导出诊断包…」，会自动把脱敏后的环境报告、
    启动日志、各实例 map.json 和当前实例的 agent.log 打成一个 zip
    （不含账号与任何游戏内容），直接附在 Issue 里即可。

如需自行排查，可查看 logs\Atlas-0.log 并搜索以下关键字：

    Map launch plan:     这次走的是哪条轨道、为什么
    Map quit watcher:    退出看门狗有没有挂上、有没有关窗
    Map java:            选了哪个 Java、为什么
    introskip            这个版本有没有跳过「实验性设置」确认页

问题反馈（Bug）：https://github.com/xwk6661/AtlasLauncher/issues
使用讨论 / 建议：https://github.com/xwk6661/AtlasLauncher/discussions


六、许可与声明
--------------

GPL-3.0-only。完整文本见 LICENSE.txt；上游致谢见 COPYING.md；
第三方组件、数据来源与图标许可见 THIRD-PARTY-NOTICES.md。

完整许可文本在 LICENSES/ 目录（Qt 的 LGPL-3.0、图标主题的 Apache-2.0 / OFL-1.1、
各依赖自带的 copyright 都在里面），断网也能查。

图标与品牌素材不在 GPL 范围内，按 CC BY-SA 4.0 授权，全文见 LICENSE-branding.txt。

Atlas 不是 Mojang、Microsoft、Prism Launcher、PolyMC、MultiMC 或 ATLauncher
的官方产品，也未经其背书。本程序不包含任何 Minecraft 游戏文件，
使用前需要拥有正版 Minecraft: Java Edition 账号。
