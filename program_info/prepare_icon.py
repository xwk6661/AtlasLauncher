#!/usr/bin/env python3
"""把一张渲染稿处理成 1024 RGBA 母图（去背 / 裁边 / 留白），供 genicons.py 派生全部二进制。

用法：
    python prepare_icon.py <源图> [--out 目标.png] [--keep-shadow] [--preview 目录]

口径（与 docs/atlas/06 §143 一致，改口径要同步那份文档）：
    1. 背景色 = 四边 8 px 环的中位色（图有轻微渐变，不能全图色键）
    2. 从四边泛洪：与背景色差 < 16，或「彩度 ≤ 26 且亮度 150–239」（中性灰投影）都算外部
    3. 只保留最大连通块（投影碎片与 JPEG 噪点会变成孤岛）
    4. alpha 腐蚀 1 px + 高斯羽化 0.8（去掉与浅底混色的那一圈）
    5. 裁到 alpha > 8 的包围盒，补 6% 透明边，LANCZOS 降到 1024

默认**把投影也去掉**：浅灰投影在深色任务栏上是一圈脏边，小尺寸下只会糊成一团。
`--keep-shadow` 保留投影（按 `1 - 亮度/背景亮度` 把它还原成半透明黑），适合浅色背景的场景图。

处理完必须再跑 `python genicons.py` 重新生成 ico / icns / _256 / .icon.png，
并把新的 `.icon.png` 复制成 `../launcher/resources/multimc/scalable/launcher.png`。
"""

from __future__ import annotations

import argparse
import sys
from collections import deque
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

HERE = Path(__file__).resolve().parent
MASTER = HERE / "org.atlas.Atlas.png"
PAD_RATIO = 0.06
BG_TOLERANCE = 16
SAT_LIMIT = 26
SHADOW_MIN_LUM = 150
SHADOW_MAX_LUM = 239


def remove_background(image: Image.Image, keep_shadow: bool) -> Image.Image:
    rgb = image.convert("RGB")
    a = np.asarray(rgb).astype(np.int16)
    h, w, _ = a.shape

    ring = np.concatenate(
        [a[:8].reshape(-1, 3), a[-8:].reshape(-1, 3), a[:, :8].reshape(-1, 3), a[:, -8:].reshape(-1, 3)]
    )
    bg = np.median(ring, axis=0)
    sat = a.max(axis=2) - a.min(axis=2)
    lum = a.mean(axis=2)
    dist = np.abs(a - bg).max(axis=2)

    def outside_at(y: int, x: int) -> bool:
        if dist[y, x] < BG_TOLERANCE:
            return True
        # 中性灰、比背景暗、又不至于暗到是主体：按投影处理
        return sat[y, x] <= SAT_LIMIT and SHADOW_MIN_LUM <= lum[y, x] <= SHADOW_MAX_LUM

    outside = np.zeros((h, w), bool)
    queue: deque[tuple[int, int]] = deque()
    for x in range(w):
        for y in (0, h - 1):
            if not outside[y, x] and outside_at(y, x):
                outside[y, x] = True
                queue.append((y, x))
    for y in range(h):
        for x in (0, w - 1):
            if not outside[y, x] and outside_at(y, x):
                outside[y, x] = True
                queue.append((y, x))
    while queue:
        y, x = queue.popleft()
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < h and 0 <= nx < w and not outside[ny, nx] and outside_at(ny, nx):
                outside[ny, nx] = True
                queue.append((ny, nx))

    subject = ~outside

    # 只留最大连通块
    seen = np.zeros((h, w), bool)
    best: list[tuple[int, int]] = []
    step = 16  # 网格抽样找种子，够用且快
    for sy in range(0, h, step):
        for sx in range(0, w, step):
            if not subject[sy, sx] or seen[sy, sx]:
                continue
            comp: list[tuple[int, int]] = []
            q = deque([(sy, sx)])
            seen[sy, sx] = True
            while q:
                y, x = q.popleft()
                comp.append((y, x))
                for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    ny, nx = y + dy, x + dx
                    if 0 <= ny < h and 0 <= nx < w and subject[ny, nx] and not seen[ny, nx]:
                        seen[ny, nx] = True
                        q.append((ny, nx))
            if len(comp) > len(best):
                best = comp
    keep = np.zeros((h, w), bool)
    if best:
        ys = np.fromiter((p[0] for p in best), int, len(best))
        xs = np.fromiter((p[1] for p in best), int, len(best))
        keep[ys, xs] = True
    dropped = int(subject.sum() - keep.sum())
    subject = keep

    alpha = np.where(subject, 255, 0).astype(np.uint8)

    if keep_shadow:
        # 投影还原成半透明黑：原图 = 黑 × a 叠在白底上，反解 a = 1 - 亮度/背景亮度
        shadow = outside & (sat <= SAT_LIMIT) & (lum < lum_of(bg) - 2)
        a_sh = np.clip(1.0 - lum / max(lum_of(bg), 1e-6), 0.0, 1.0)
        alpha[shadow] = (a_sh[shadow] * 255).astype(np.uint8)
        out_rgb = np.asarray(rgb).copy()
        out_rgb[shadow] = 0
        out = Image.fromarray(out_rgb).convert("RGBA")
    else:
        out = rgb.convert("RGBA")

    mask = Image.fromarray(alpha, "L")
    mask = mask.filter(ImageFilter.MinFilter(3))  # 腐蚀 1 px
    mask = mask.filter(ImageFilter.GaussianBlur(0.8))
    out.putalpha(mask)
    print(f"背景 {bg.astype(int).tolist()}；丢掉 {dropped} px 的孤立碎片")
    return out


def lum_of(color) -> float:
    return float(np.mean(color))


def normalize(image: Image.Image, size: int = 1024) -> Image.Image:
    bbox = image.getchannel("A").point(lambda v: 255 if v > 8 else 0).getbbox()
    if bbox:
        image = image.crop(bbox)
    side = max(image.size)
    pad = int(side * PAD_RATIO)
    canvas = Image.new("RGBA", (side + 2 * pad, side + 2 * pad), (0, 0, 0, 0))
    canvas.paste(image, ((canvas.width - image.width) // 2, (canvas.height - image.height) // 2))
    return canvas.resize((size, size), Image.LANCZOS)


def check_corners(image: Image.Image) -> None:
    w, h = image.size
    corners = [image.getpixel(p)[3] for p in ((0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1))]
    if any(corners):
        sys.exit(f"error: 四角不透明（{corners}）—— 背景没去干净，先调阈值")


def main() -> None:
    ap = argparse.ArgumentParser(description="把渲染稿处理成 1024 RGBA 母图")
    ap.add_argument("source", type=Path)
    ap.add_argument("--out", type=Path, default=MASTER)
    ap.add_argument("--keep-shadow", action="store_true", help="保留投影（还原成半透明黑）")
    ap.add_argument("--preview", type=Path, help="额外输出一张深/浅底对照图")
    args = ap.parse_args()

    image = Image.open(args.source)
    print(f"源图：{args.source.name} {image.size} {image.mode}")

    result = normalize(remove_background(image, args.keep_shadow))
    check_corners(result)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    result.save(args.out)
    print(f"写出：{args.out}（{args.out.stat().st_size} 字节）")

    if args.preview:
        sheet = Image.new("RGBA", (620, 320), (28, 28, 30, 255))
        sheet.alpha_composite(Image.new("RGBA", (300, 320), (245, 245, 247, 255)), (320, 0))
        for x0 in (10, 330):
            x = x0
            for size in (16, 24, 32, 48, 64):
                tile = result.resize((size, size), Image.LANCZOS)
                sheet.alpha_composite(tile, (x, 20))
                x += size + 14
            big = result.resize((256, 256), Image.LANCZOS)
            sheet.alpha_composite(big, (x0, 60))
        args.preview.parent.mkdir(parents=True, exist_ok=True)
        sheet.save(args.preview)
        print(f"预览：{args.preview}")


if __name__ == "__main__":
    main()
