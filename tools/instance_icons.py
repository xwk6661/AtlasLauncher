#!/usr/bin/env python3
"""一次性：把已有实例的图标补上，并把 Qt 读不了的 webp 图标转成 PNG。

背景（docs/atlas/06 §145）：
  * 网格图标只认 instance.cfg 的 `iconKey`；地图导入只把世界 icon.png 当"封面"写进实例根目录，
    从没把它设成图标 —— 所以 12 个地图实例全显示默认的草方块；
  * 整合包的图标常常只躺在 `minecraft/icon.png`，导入任务搜的三处都没有它；
  * 这台 Qt 没有 imageformats/qwebp.dll，`modrinth_*.webp` 解不出来，界面静默回落成草方块。

本脚本做两件事（都不碰存档 / mods）：
  1. `icons/*.webp` → 同名 `.png`，转完删 webp（键名不变，图标立刻可见）；
  2. 给图标还是 "default"（或没写）的实例设一个图标：
     优先实例根目录 `icon.png`（地图封面）→ 键 `AtlasMap_<名字>`；
     否则 `minecraft/icon.png`（整合包自带）→ 键 `AtlasPack_<名字>`。

用法：
    python tools/instance_icons.py                 # 只打印计划（dry-run）
    python tools/instance_icons.py --apply         # 真的写盘
    python tools/instance_icons.py --only webp     # 只转 webp
    python tools/instance_icons.py --only map      # 只回填实例图标
    python tools/instance_icons.py --root "D:/Games/Atlas"

写盘前会拒绝在启动器运行时执行（否则退出时 instance.cfg 会被内存里的旧值覆盖）。
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image

DEFAULT_ROOT = None  # 见 resolve_root()：仓库公开，作者便携根不写进来（整改 T2）
INVALID = '<>:"/\\|?*'
# 已有自定义图标的前缀：这些是玩家/平台自己挑的，不动
KEEP_PREFIXES = ("atlasmap_", "atlaspack_", "modrinth_", "curseforge_", "ftb_", "technic_", "atl_")


def sanitize(name: str) -> str:
    """与 Qt 侧 FS::DirNameFromString 对齐：非法字符换成 '-'，去掉首尾空白与结尾的点。"""
    out = "".join("-" if (c in INVALID or ord(c) < 32) else c for c in name)
    return out.strip().rstrip(".")


def launcher_running() -> bool:
    """tasklist 在中文 Windows 上输出 GBK，按字节读再宽松解码，别让解码把检查搞崩。"""
    try:
        r = subprocess.run(["tasklist", "/FI", "IMAGENAME eq atlas.exe", "/NH"],
                           capture_output=True, timeout=15)
    except (OSError, subprocess.SubprocessError):
        return False
    out = (r.stdout or b"").decode("mbcs", errors="ignore")
    return "atlas.exe" in out.lower()


def read_cfg(path: Path) -> dict[str, str]:
    data: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if "=" in line and not line.lstrip().startswith(("#", ";")):
            k, v = line.split("=", 1)
            data.setdefault(k.strip(), v.strip())
    return data


def set_icon_key(cfg: Path, key: str) -> None:
    """改 iconKey，其余内容（顺序、注释、行尾风格）原样保留。

    新键必须落在 `[General]` 段里：instance.cfg 是 INI，`[UI]` 之类段里的同名键
    不算实例设置。踩过 —— 直接 append 到文件尾，图标就永远读不到（06 §146）。
    """
    raw = cfg.read_text(encoding="utf-8", errors="replace")
    eol = "\r\n" if "\r\n" in raw else "\n"
    lines = raw.splitlines()

    for i, line in enumerate(lines):
        if line.split("=", 1)[0].strip() == "iconKey":
            lines[i] = f"iconKey={key}"
            cfg.write_text(eol.join(lines) + eol, encoding="utf-8")
            return

    # 没有这一行：插在 [General] 段的首行之后；没有 [General] 才退回文件头
    insert_at = 0
    for i, line in enumerate(lines):
        if line.strip() == "[General]":
            insert_at = i + 1
            break
    lines.insert(insert_at, f"iconKey={key}")
    cfg.write_text(eol.join(lines) + eol, encoding="utf-8")


def convert_webp(icons_dir: Path, apply: bool) -> list[str]:
    report: list[str] = []
    for webp in sorted(icons_dir.glob("*.webp")):
        png = webp.with_suffix(".png")
        if png.exists():
            # 已经有 PNG 就别再转；但 webp 留着会和 png 争同一个键名（按文件名排序时
            # png 在前才安全），顺手删掉更干净 —— icons/ 已整体备份过。
            if apply:
                webp.unlink()
                report.append(f"  已有 PNG，删除残留 webp  {webp.name}")
            else:
                report.append(f"  已有 PNG，将删除残留 webp  {webp.name}")
            continue
        try:
            with Image.open(webp) as im:
                im.convert("RGBA").save(png)
        except OSError as exc:
            report.append(f"  失败（{exc}）  {webp.name}")
            continue
        if apply:
            webp.unlink()
            report.append(f"  已转 PNG 并删除 webp  {webp.name} -> {png.name}")
        else:
            report.append(f"  将转 PNG 并删除 webp  {webp.name} -> {png.name}")
    return report


def plan_instances(root: Path, apply: bool) -> list[str]:
    report: list[str] = []
    icons_dir = root / "icons"
    for cfg in sorted((root / "instances").glob("*/instance.cfg")):
        inst = cfg.parent
        data = read_cfg(cfg)
        key = data.get("iconKey", "")
        name = data.get("name", inst.name)
        lowered = key.lower()

        if any(lowered.startswith(p) for p in KEEP_PREFIXES):
            report.append(f"  保持    {inst.name:<32} iconKey={key}")
            continue

        cover = inst / "icon.png"
        pack_icon = inst / "minecraft" / "icon.png"
        is_map = (inst / "map.json").exists()
        if cover.exists() and is_map:
            prefix, src = "AtlasMap", cover
        elif pack_icon.exists():
            prefix, src = "AtlasPack", pack_icon
        elif cover.exists():
            prefix, src = "AtlasPack", cover
        else:
            report.append(f"  无图可设  {inst.name:<32} (iconKey={key or '未写'})")
            continue

        new_key = f"{prefix}_{sanitize(name)}"
        target = icons_dir / f"{new_key}.png"
        verb = "设置" if apply else "将设置"
        report.append(f"  {verb}  {inst.name:<32} iconKey={key or '未写'} -> {new_key}"
                      f"   (源 {src.relative_to(inst).as_posix()})")
        if apply:
            icons_dir.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, target)
            set_icon_key(cfg, new_key)
    return report


def resolve_root(cli_root: Path | None) -> Path:
    """数据根：--root 优先，其次 ATLAS_INSTALL_DIR；都没有就报错，不猜。"""
    if cli_root is not None:
        return cli_root
    env = os.environ.get("ATLAS_INSTALL_DIR", "").strip()
    if env:
        return Path(env)
    raise SystemExit(
        "error: 没有数据根。传 --root <便携根>，或设环境变量 ATLAS_INSTALL_DIR。\n"
        "        （仓库是公开的，脚本里不内置作者本机的路径）"
    )


def main() -> int:
    ap = argparse.ArgumentParser(description="回填实例图标 / 转换 webp 图标")
    ap.add_argument("--root", type=Path, default=None, help="数据根（含 instances/ 与 icons/）；缺省读 ATLAS_INSTALL_DIR")
    ap.add_argument("--apply", action="store_true", help="真的写盘（默认只打印计划）")
    ap.add_argument("--only", choices=("webp", "map"), help="只做其中一件")
    args = ap.parse_args()

    root: Path = resolve_root(args.root)
    if not (root / "instances").is_dir():
        print(f"error: {root} 下没有 instances/", file=sys.stderr)
        return 1
    if args.apply and launcher_running():
        print("error: 启动器正在运行，先关掉再执行（否则退出时 instance.cfg 会被覆盖）", file=sys.stderr)
        return 1

    print(f"数据根：{root}")
    print(f"模式：{'APPLY（写盘）' if args.apply else 'DRY-RUN（只看计划）'}\n")

    if args.only in (None, "webp"):
        print("1) webp 图标转 PNG")
        for line in convert_webp(root / "icons", args.apply) or ["  （没有 webp 图标）"]:
            print(line)
        print()

    if args.only in (None, "map"):
        print("2) 实例图标回填")
        for line in plan_instances(root, args.apply):
            print(line)
        print()

    if not args.apply:
        print("这是 dry-run。确认无误后加 --apply 执行。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
