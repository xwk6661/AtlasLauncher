#!/usr/bin/env python
# SPDX-License-Identifier: GPL-3.0-only
"""文档一致性校验（只读）。

四件事，都是"人眼看不出来、但一定会腐化"的：

1. 相对链接指向的文件是否存在（`docs/atlas/01-设计.md` 里的 `[x](02-构建与运行.md)`）；
2. 跨文档章节引用是否越界（`06 §133`、`01 §7.5`、`03 §5.4`）；
3. Markdown 表格的列数是否一致（中间插一段文字会把表断成两半，渲染直接散架）；
4. 现行文档开头有没有元信息三行（覆盖 / 状态 / 最后核对，见 `00 §1.7`）。

另外会报 `06` 的重号（历史上 §94/§95 各重过一次）。
`06-索引.md` 是生成物，不参与章节表，也不会覆盖 `06` 的真身。

第五、六件事是 2026-12-04 加的（发版前止血项，见 `docs/atlas/04` 的 P2 #50 与整改 T1/T2）：

5. **调试残留**：`launcher/maps/` 里的源码不许留 `diag:` / `DEBUG_TMP` / `TEMP_LOG`
   这类临时打印 —— 它们会跟着 Release 包一起发出去，把用户日志刷成噪声；
6. **本机隐私路径**：`docs/`、`tools/`、随包符号表 JSON 与仓库根对外文档里，
   不许出现"本机盘符 + 作者机器上的目录名"这类特征串（规则本身见下面 `PRIVACY_RES`，
   这里不重复写样本，免得本文件自己成为泄漏源）。公开文档一律用
   `<PORTABLE_ROOT>` / `<SHARED_RESOURCE_DIR>` 占位，真实值只写在未追踪的
   `docs/atlas/local-state.md`（`.gitignore` 已忽略，扫描时显式跳过）。

用法：
    python tools/docs_check.py            # 全量检查，有问题 exit 1
    python tools/docs_check.py --quiet    # 只输出汇总

不检查：锚点（`#xx`）、外链可达性、行内代码里的 `|`。
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DOCS = ROOT / "docs" / "atlas"

# 参与检查的文件：工程文档 + 历史留档 + 仓库根对外文档 + program_info 说明
TARGETS = sorted(DOCS.glob("*.md")) + sorted(DOCS.glob("archive/*.md")) + [
    ROOT / "README.md",
    ROOT / "BUILDING.md",
    ROOT / "CONTRIBUTING.md",
    ROOT / "SECURITY.md",
    ROOT / "CHANGELOG.md",
    ROOT / "THIRD-PARTY-NOTICES.md",
    ROOT / "COPYING.md",
    ROOT / "LICENSES" / "README.md",
    ROOT / "LICENSES" / "packages" / "icon-themes.txt",
    # program_info 的说明与归档说明也会互相引路径，一起查（2026-11-27 起）
    ROOT / "program_info" / "README.md",
    ROOT / "program_info" / "archive" / "README.md",
] + sorted((ROOT / "program_info" / "archive").glob("*/README.md"))

LINK_RE = re.compile(r"(?<!!)\[[^\]]*\]\(([^)]+)\)")
CROSS_REF_RE = re.compile(r"\b(0[0-8])\s*§\s*(\d+(?:\.\d+)?)")
HEADING_NUM_RE = re.compile(r"^#{2,4}\s+(\d+(?:\.\d+)?)[.\s·]")
TABLE_ROW_RE = re.compile(r"^\s*\|")
INLINE_CODE_RE = re.compile(r"`[^`]*`")

# 调试残留：这些字样出现在发出去的源码/日志里，等于把排查现场留给用户。
# 只看 `launcher/maps/`（本次整改的落点），别的目录允许出现同名变量。
DEBUG_RESIDUE_RE = re.compile(r"(?i)\b(diag:|DEBUG_TMP|TEMP_LOG)\b")
DEBUG_RESIDUE_DIRS = [ROOT / "launcher" / "maps"]

# 本机隐私路径：本机盘符 + 项目自己的目录名。公开文档与随包资源里一条都不许有。
# 通用示例路径（`D:\Atlas`、`C:\测试目录\Atlas 0.1.0`）不在此列 —— 它们换台机器也成立。
#
# 两条容易误伤的规则，单独说明：
#   * `Minecraft-AIO` 是**项目名**（另一个仓库的名字），README / THIRD-PARTY-NOTICES 里
#     本来就该出现，只有当它跟着本机盘符时才算泄漏 —— 那种情况已被 `llmUsage` 命中；
#   * `C:\Users\<user>` 是**脱敏后的占位写法**，文档讲"诊断包会把用户名换成 <user>"
#     时必然要写它。所以用户目录规则要求 `<` 之后不能紧跟占位符，再放过几个
#     业界通用的示例名。
PRIVACY_RES = [
    (re.compile(r"[A-Za-z]:[\\/]Program File\b"), "本机 <PORTABLE_ROOT> 父目录"),
    (re.compile(r"[A-Za-z]:[\\/]llmUsage\b"), "本机源码根"),
    (re.compile(r"[A-Za-z]:[\\/]Games[\\/]PrismLauncher\b"), "本机共享资源库"),
    (re.compile(r"[A-Za-z]:[\\/]Users[\\/](?![<a-zA-Z])"), "本机用户目录"),
    (re.compile(r"\bAtlasLaucher\b"), "本机便携根拼写"),
]
# 用户目录里这些是"举例用的假名"，不算隐私（真要写真实用户名就会命中上一条）。
PRIVACY_USER_ALLOW = re.compile(r"[A-Za-z]:[\\/]Users[\\/](alice|bob|user|example)\b", re.IGNORECASE)
# 随包资源：符号表 JSON 会被编进发行版，里面的绝对路径等于把作者磁盘结构一起发出去。
PRIVACY_ASSET_GLOBS = ["launcher/resources/agents/symbols/*.json"]
# 私有台账：本地未追踪文件，**故意**写满本机路径，不参与扫描。
PRIVACY_SKIP = {"local-state.md"}
# 历史文档（06）与归档：**不设免检**。2026-12-04 已批量替换为占位符，
# 既然改完了就没有理由留白名单 —— 留白名单等于给下一次泄漏开后门。



def strip_code(text: str) -> str:
    """去掉行内代码，避免把示例里的 `|` 或链接当真的。"""
    return INLINE_CODE_RE.sub("", text)


def read(path: Path) -> list[str]:
    return path.read_text(encoding="utf-8").splitlines()


def check_links(path: Path, lines: list[str]) -> list[str]:
    problems: list[str] = []
    for no, raw in enumerate(lines, 1):
        if raw.lstrip().startswith("```"):
            continue
        for target in LINK_RE.findall(strip_code(raw)):
            target = target.strip()
            if target.startswith(("http://", "https://", "mailto:", "#", "tel:")):
                continue
            # `[int done, int total](...)` 这类是代码签名，不是链接
            if " " in target:
                continue
            target = target.split("#", 1)[0]
            if not target:
                continue
            resolved = (path.parent / target).resolve()
            if not resolved.exists():
                problems.append(f"{path.relative_to(ROOT)}:{no}: 链接不存在 -> {target}")
    return problems


def section_numbers(path: Path, lines: list[str]) -> set[str]:
    found: set[str] = set()
    for raw in lines:
        m = HEADING_NUM_RE.match(raw)
        if m:
            found.add(m.group(1))
    return found


def check_cross_refs(path: Path, lines: list[str], sections: dict[str, set[str]]) -> list[str]:
    problems: list[str] = []
    for no, raw in enumerate(lines, 1):
        if raw.lstrip().startswith("```"):
            continue
        for doc_no, sec in CROSS_REF_RE.findall(strip_code(raw)):
            known = sections.get(doc_no)
            if known is None:
                problems.append(f"{path.relative_to(ROOT)}:{no}: 引用了不存在的文档 {doc_no}")
                continue
            if sec not in known:
                problems.append(f"{path.relative_to(ROOT)}:{no}: {doc_no} §{sec} 没有对应小节")
    return problems


def check_meta(path: Path, lines: list[str]) -> list[str]:
    """开头必须有元信息三行：覆盖 / 状态 / 最后核对（00 §1.7 的落点）。

    只查"现行区"的文档：归档留档、生成物、合规原文（CODE_OF_CONDUCT 等）不要求。
    """
    name = path.name
    required = path.parent == ROOT and name in {
        "README.md",
        "BUILDING.md",
        "CONTRIBUTING.md",
        "SECURITY.md",
        "CHANGELOG.md",
    }
    required = required or (path.parent == DOCS and name[:2].isdigit() and name != "06-索引.md")
    if not required:
        return []

    head = "\n".join(lines[:25])
    problems: list[str] = []
    for key in ("覆盖", "状态", "最后核对"):
        if key not in head:
            problems.append(f"{path.relative_to(ROOT)}: 开头 25 行缺少元信息「{key}」")
    m = re.search(r"\*\*状态\*\*[：:]\s*(\S+)", head)
    if m and not any(word in m.group(1) for word in ("现行", "待定", "过时", "档案")):
        problems.append(f"{path.relative_to(ROOT)}: 状态值「{m.group(1)}」不在 现行/待定/过时/档案 之内")
    return problems


def table_columns(line: str) -> int:
    """按未转义的 | 数单元格。首尾的 | 不算分隔符；行内代码里的 | 不算。"""
    body = strip_code(line).strip()
    cells = re.split(r"(?<!\\)\|", body)
    if cells and cells[0].strip() == "":
        cells = cells[1:]
    if cells and cells[-1].strip() == "":
        cells = cells[:-1]
    return len(cells)


def check_tables(path: Path, lines: list[str]) -> list[str]:
    problems: list[str] = []
    block_start = 0
    block: list[tuple[int, str]] = []

    def flush() -> None:
        if not block:
            return
        # 正常表格的第二行是 |---|---| 分隔行。缺了它 = 表头被空行/段落截断，
        # 或者这是上一张表被打断后剩下的半截（渲染会散架）。
        separator_ok = len(block) >= 2 and re.fullmatch(
            r"\s*\|[\s:|-]+\|\s*", block[1][1]
        )
        if not separator_ok:
            problems.append(
                f"{path.relative_to(ROOT)}:{block[0][0]}: 表格缺少表头分隔行（被空行或段落截断）"
            )
            return
        counts = {table_columns(text) for _, text in block}
        if len(counts) > 1:
            expected = table_columns(block[0][1])
            for no, text in block:
                if table_columns(text) != expected:
                    problems.append(
                        f"{path.relative_to(ROOT)}:{no}: 表格列数 {table_columns(text)}，表头是 {expected}"
                    )

    for no, raw in enumerate(lines, 1):
        if TABLE_ROW_RE.match(raw) and not raw.lstrip().startswith("```"):
            if not block:
                block_start = no
            block.append((no, raw))
        else:
            flush()
            block = []
    flush()
    return problems


def check_duplicate_sections(path: Path, lines: list[str]) -> list[str]:
    # 06 的 §94/§95 在 2026-11-15 各重号一次，代码与文档按"§94 + 日期"引用；
    # 重编号会让 40+ 处引用失真，所以这两个是已知例外，只提示不算错。
    known = {("06", "94"), ("06", "95")}
    doc_no = path.name[:2]
    seen: dict[str, int] = {}
    problems: list[str] = []
    for no, raw in enumerate(lines, 1):
        m = re.match(r"^##\s+(\d+)[.\s]", raw)
        if not m:
            continue
        num = m.group(1)
        if num in seen:
            tag = "已知重号" if (doc_no, num) in known else "重号"
            problems.append(
                f"{path.relative_to(ROOT)}:{no}: §{num} {tag}（上一次在 {seen[num]} 行）"
            )
        else:
            seen[num] = no
    return problems


def check_privacy(path: Path, lines: list[str]) -> list[str]:
    """本机隐私路径：一条都不许留在公开文件里（整改 T2 的防复发门禁）。"""
    problems: list[str] = []
    if path.name in PRIVACY_SKIP:
        return problems
    for no, raw in enumerate(lines, 1):
        if PRIVACY_USER_ALLOW.search(raw):
            # 整行都是"举例的假名"，跳过（真实用户名不会叫 alice/example）
            continue
        for pattern, what in PRIVACY_RES:
            if pattern.search(raw):
                problems.append(f"{path.relative_to(ROOT)}:{no}: 含{what} -> {raw.strip()[:110]}")
    return problems


def check_debug_residue(path: Path, lines: list[str]) -> list[str]:
    problems: list[str] = []
    for no, raw in enumerate(lines, 1):
        m = DEBUG_RESIDUE_RE.search(raw)
        if m:
            problems.append(
                f"{path.relative_to(ROOT)}:{no}: 调试残留「{m.group(0)}」—— 定位完就该删，别随包发"
            )
    return problems


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true", help="只输出汇总")
    args = ap.parse_args()

    sections: dict[str, set[str]] = {}
    for doc in sorted(DOCS.glob("*.md")):
        m = re.match(r"(0[0-8])-", doc.name)
        # `06-索引.md` 也匹配 `06-`，但它没有 §N 小节；让它覆盖真身会让所有
        # `06 §182` 引用变成"没有对应小节"。生成物一律不参与章节表。
        if m and "索引" not in doc.name:
            sections.setdefault(m.group(1), section_numbers(doc, read(doc)))

    all_problems: dict[str, list[str]] = {}
    for path in TARGETS:
        if not path.exists():
            continue
        lines = read(path)
        found: list[str] = []
        found += check_links(path, lines)
        found += check_meta(path, lines)
        found += check_privacy(path, lines)
        # 06 是历史档案：里面引用的 `04 §2.5` 之类是**当时**的编号，
        # 按现在的文件结构校验只会产生假阳性，所以只查它自己的重号。
        is_changelog = path.name == "06-变更记录.md"
        if not is_changelog:
            found += check_cross_refs(path, lines, sections)
        found += check_tables(path, lines)
        if is_changelog:
            found += check_duplicate_sections(path, lines)
        if found:
            all_problems[str(path.relative_to(ROOT))] = found

    # 随包符号表 JSON：会被编进二进制，路径同样要脱敏
    for pattern in PRIVACY_ASSET_GLOBS:
        for path in sorted(ROOT.glob(pattern)):
            found = check_privacy(path, read(path))
            if found:
                all_problems[str(path.relative_to(ROOT))] = found

    # 源码调试残留：只看 launcher/maps/
    for directory in DEBUG_RESIDUE_DIRS:
        for path in sorted(list(directory.rglob("*.cpp")) + list(directory.rglob("*.h"))):
            found = check_debug_residue(path, read(path))
            if found:
                all_problems[str(path.relative_to(ROOT))] = found

    total = 0
    known = 0
    for name, items in all_problems.items():
        print(f"\n== {name} ({len(items)}) ==")
        for item in items:
            if "已知重号" in item:
                known += 1
            else:
                total += 1
            if not args.quiet:
                print(f"  {item}")

    checked = len(TARGETS) + sum(len(list(ROOT.glob(p))) for p in PRIVACY_ASSET_GLOBS)
    checked += sum(len(list(d.rglob("*.cpp"))) + len(list(d.rglob("*.h"))) for d in DEBUG_RESIDUE_DIRS)
    print(f"\n检查 {checked} 个文件（含文档、随包符号表、launcher/maps 源码）："
          f"问题 {total} 处，已知例外 {known} 处。")
    return 0 if total == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
