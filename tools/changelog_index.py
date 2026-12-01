#!/usr/bin/env python3
"""生成 docs/atlas/06-索引.md —— 让 06-变更记录（7000+ 行）可以定点读。

06 只追加、编号即接口，所以它只会越来越长。任何"读文档了解现状"的人或 agent
都不该整篇读；这个索引给出每节的 §号、日期、行范围，配合 sed 只取需要的那几行。

用法：
    python tools/changelog_index.py            # 重新生成索引
    python tools/changelog_index.py --check     # 只校验索引是否最新（docs_check.py 会调）
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "docs" / "atlas" / "06-变更记录.md"
TARGET = ROOT / "docs" / "atlas" / "06-索引.md"

HEADING = re.compile(r"^## (\d+)\.\s*(.*)$")
DATED = re.compile(r"^(\d{4}-\d{2}-\d{2})\s*([^·・]*?)\s*[·・]\s*(.+)$")
# 早期小节把日期写在括号里：`专题 · 大厅封面通道（2026-11-02）`
PAREN_DATE = re.compile(r"[（(](\d{4}-\d{2}-\d{2})([^）)]*)[）)]")


def collect() -> list[dict]:
    lines = SOURCE.read_text(encoding="utf-8").splitlines()
    heads: list[tuple[int, int, str]] = []  # (行号, §号, 标题原文)
    for i, line in enumerate(lines, start=1):
        m = HEADING.match(line)
        if m:
            heads.append((i, int(m.group(1)), m.group(2).strip()))

    entries: list[dict] = []
    for idx, (line_no, number, title) in enumerate(heads):
        end = heads[idx + 1][0] - 1 if idx + 1 < len(heads) else len(lines)
        m = DATED.match(title)
        if m:
            date, clock, rest = m.group(1), m.group(2) or "", m.group(3).strip()
        else:
            p = PAREN_DATE.search(title)
            if p:
                date, clock, rest = p.group(1), p.group(2).strip(), PAREN_DATE.sub("", title).strip(" ·，,")
            else:
                date, clock, rest = "—", "", title
        entries.append(
            {
                "number": number,
                "date": date,
                "clock": clock,
                "title": rest.replace("|", "\\|"),
                "start": line_no,
                "end": end,
            }
        )
    return entries


def render(entries: list[dict]) -> str:
    out: list[str] = []
    out.append("# 06 · 索引（脚本生成，勿手改）")
    out.append("")
    out.append("> 覆盖：`06-变更记录.md` 全部章节的 §号、日期、行范围（主文件 7000+ 行，**不要整篇读**）。")
    out.append("> 状态：**现行**（生成物；改 06 后跑 `python tools/changelog_index.py`，`docs_check.py` 会校验是否最新）。")
    latest = max((e["date"] for e in entries if e["date"] != "—"), default="—")
    out.append(f"> 最后核对：源文件共 {len(entries)} 节，最新一节 {latest}（与 06 同源，改 06 后重新生成）。")
    out.append("")
    out.append("## 怎么用")
    out.append("")
    out.append("```bash")
    out.append("# 按行范围读一节（例如 §182）")
    out.append("sed -n '7157,7252p' docs/atlas/06-变更记录.md")
    out.append("")
    out.append("# 按关键词定位，再回到本表看它在哪一节")
    out.append("grep -n 'quickPlaySingleplayer' docs/atlas/06-变更记录.md")
    out.append("```")
    out.append("")
    out.append("查「某个行为是哪来的 / 为什么这么改」时才用 06；**现状看 04，证据看 05，决策看 03**。")
    out.append("")
    out.append("## 章节表（新 → 旧）")
    out.append("")
    out.append("| § | 日期 | 概括 | 行范围 |")
    out.append("| --- | --- | --- | --- |")
    for e in reversed(entries):
        when = f"{e['date']} {e['clock']}".strip() if e["clock"] else e["date"]
        out.append(f"| {e['number']} | {when} | {e['title']} | `{e['start']}–{e['end']}` |")
    out.append("")
    out.append("## 按月分布")
    out.append("")
    out.append("| 月份 | 节数 | § 范围 |")
    out.append("| --- | --- | --- |")
    by_month: dict[str, list[int]] = {}
    for e in entries:
        key = e["date"][:7] if e["date"] != "—" else "（无日期）"
        by_month.setdefault(key, []).append(e["number"])
    for month in sorted(by_month, reverse=True):
        nums = by_month[month]
        out.append(f"| {month} | {len(nums)} | §{min(nums)}–§{max(nums)} |")
    out.append("")
    out.append("> 本文件由 `tools/changelog_index.py` 生成；要加内容请改 `06-变更记录.md`，不要改这里。")
    out.append("")
    return "\n".join(out)


def main() -> int:
    if not SOURCE.exists():
        print(f"缺少源文件：{SOURCE}")
        return 1
    text = render(collect())
    if "--check" in sys.argv:
        current = TARGET.read_text(encoding="utf-8") if TARGET.exists() else ""
        if current != text:
            print("06-索引.md 已过期：跑 python tools/changelog_index.py 重新生成")
            return 1
        print("06-索引.md 是最新的")
        return 0
    TARGET.write_text(text, encoding="utf-8", newline="\n")
    print(f"已生成 {TARGET.relative_to(ROOT)}（{len(text.splitlines())} 行）")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
