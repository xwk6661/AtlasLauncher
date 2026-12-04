#!/usr/bin/env python3
"""逐套件统计 ctest 结果 —— 取代"人工数 Totals 行再手抄进文档"。

为什么需要它（整改 T3）：`04` 里 472 → 489 的 17 项差额里有 16 项至今没查明来源，
根因不是代码，而是**数字靠人工汇总**：漏跑一个套件、跳过一条用例，从文档上看不出来。

**为什么不用 `ctest -V` 的输出**：测试 exe 是 Windows GUI 子系统程序，stdout 被重定向时
QtTest 一个字都写不出来（`ctest` 的 `LastTest.log` 里是 `<end of output>`），所以
`ctest -V` 抓不到 `Totals:`。可靠的办法是给每个套件传 `-o <文件>,txt` 让它把结果写进文件，
本脚本正是这么做的 —— 套件清单与命令行来自 `ctest --show-only=json-v1`，
工作目录、`-C` 配置都跟 ctest 一致，因此"套件集合"不会和 ctest 漂移。

用法：
    python tools/ctest_summary.py                       # 跑一遍并打印逐套件表
    python tools/ctest_summary.py --config Release
    python tools/ctest_summary.py --repeat 5            # 连续跑 5 轮，全绿才算过
    python tools/ctest_summary.py --json out.json       # 机器可读（CI 上传用）
    python tools/ctest_summary.py --save-baseline       # 把当前结果写进基线文件
    python tools/ctest_summary.py --check               # 与基线比对，漂移即 exit 1
    python tools/ctest_summary.py --markdown            # 输出可直接贴进 04/05 的表格

基线文件默认是 `tools/ctest-baseline.json`。**改测试就更新基线**：
`--save-baseline` 之后把 `04 §1` / `05 §2` 的表格同步成 `--markdown` 的输出。

环境变量（都可省）：
    ATLAS_CTEST        ctest.exe 的路径（否则用 PATH / vswhere 找）
    ATLAS_QT_BIN       测试进程要加载的 Qt bin（不设就试 QT_ROOT/bin）
    ATLAS_VCPKG_BIN    vcpkg 的 bin（有的话一起前置到 PATH）
    PRISM_MAP_FIXTURES 真实夹具目录，没设时相关用例自己跳过
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD_DIR = ROOT / "build" / "win-local"
BASELINE_PATH = ROOT / "tools" / "ctest-baseline.json"

TOTALS_RE = re.compile(r"Totals:\s*(\d+)\s+passed,\s*(\d+)\s+failed,\s*(\d+)\s+skipped")


def find_ctest(explicit: str | None) -> str:
    """ctest 定位顺序：参数 → ATLAS_CTEST → PATH → VS 自带（vswhere）。"""
    if explicit:
        return explicit
    env = os.environ.get("ATLAS_CTEST")
    if env:
        return env
    found = shutil.which("ctest")
    if found:
        return found
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / \
        "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        out = subprocess.run(
            [str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
            capture_output=True, text=True,
        )
        for line in out.stdout.splitlines():
            candidate = Path(line.strip()) / "Common7" / "IDE" / "CommonExtensions" / \
                "Microsoft" / "CMake" / "CMake" / "bin" / "ctest.exe"
            if candidate.is_file():
                return str(candidate)
    raise SystemExit("找不到 ctest：用 --ctest 指定，或设 ATLAS_CTEST，或把 cmake 加进 PATH")


def child_env() -> dict[str, str]:
    """子进程环境：把 Qt / vcpkg 的 bin 目录前置到 PATH。

    测试 exe 是动态链接的，PATH 里没有 Qt 的 bin 会直接启动失败 —— 而启动失败
    是**没有 `Totals:` 行**的，看起来就像"一条用例都没跑"。
    """
    env = os.environ.copy()
    extra: list[str] = []
    qt_bin = os.environ.get("ATLAS_QT_BIN")
    if not qt_bin:
        qt_root = os.environ.get("QT_ROOT")
        if qt_root:
            qt_bin = str(Path(qt_root) / "bin")
    if qt_bin and Path(qt_bin).is_dir():
        extra.append(qt_bin)
    vcpkg_bin = os.environ.get("ATLAS_VCPKG_BIN")
    if vcpkg_bin and Path(vcpkg_bin).is_dir():
        extra.append(vcpkg_bin)
    if extra:
        env["PATH"] = os.pathsep.join(extra + [env.get("PATH", "")])
    return env


def list_tests(ctest: str, build_dir: Path, config: str) -> list[dict]:
    """从 `ctest --show-only=json-v1` 取套件清单（名字 / 命令行 / 工作目录）。"""
    proc = subprocess.run(
        [ctest, "-C", config, "--show-only=json-v1"],
        cwd=str(build_dir), capture_output=True, text=True,
        encoding="utf-8", errors="replace", env=child_env(),
    )
    if proc.returncode != 0:
        raise SystemExit(f"ctest --show-only 失败（exit {proc.returncode}）：{proc.stderr[:400]}")
    data = json.loads(proc.stdout)
    tests = []
    for entry in data.get("tests", []):
        workdir = str(build_dir)
        for prop in entry.get("properties", []):
            if prop.get("name") == "WORKING_DIRECTORY":
                workdir = prop.get("value") or workdir
        tests.append({"name": entry["name"], "command": entry["command"], "workdir": workdir})
    return tests


def run_suite(test: dict, env: dict) -> dict[str, int]:
    """跑一个套件，让它把 QtTest 结果写进临时文件，再从文件里读 Totals。"""
    with tempfile.TemporaryDirectory(prefix="ctest-summary-") as tmp:
        out_file = Path(tmp) / "result.txt"
        cmd = list(test["command"]) + ["-o", f"{out_file},txt"]
        proc = subprocess.run(
            cmd, cwd=test["workdir"], capture_output=True, text=True,
            encoding="utf-8", errors="replace", env=env,
        )
        text = ""
        if out_file.is_file():
            text = out_file.read_text(encoding="utf-8", errors="replace")

    match = TOTALS_RE.search(text)
    if not match:
        # 没打印 Totals：崩了 / 起不来 / 不是 QtTest。一律记一条失败，别静默当 0。
        return {"passed": 0, "failed": 1, "skipped": 0, "total": 1,
                "rc": proc.returncode, "error": (proc.stderr or "").strip()[:200]}

    passed, failed, skipped = (int(x) for x in match.groups())
    total = passed + failed + skipped
    # QtTest 的退出码和 Totals 有时不一致（例如 initTestCase 失败），以较严的为准
    if proc.returncode != 0 and failed == 0:
        failed, total = 1, total + 1
    return {"passed": passed, "failed": failed, "skipped": skipped, "total": total,
            "rc": proc.returncode}


def summarize(suites: dict[str, dict[str, int]]) -> dict[str, int]:
    total = {"suites": len(suites), "passed": 0, "failed": 0, "skipped": 0, "total": 0}
    for row in suites.values():
        total["passed"] += row["passed"]
        total["failed"] += row["failed"]
        total["skipped"] += row["skipped"]
        total["total"] += row["total"]
    return total


def print_table(suites: dict[str, dict[str, int]], totals: dict[str, int]) -> None:
    width = max([len(n) for n in suites] + [8])
    print(f"{'suite':<{width}}  passed  failed  skipped  total")
    print(f"{'-' * width}  ------  ------  -------  -----")
    for name in sorted(suites, key=str.lower):
        row = suites[name]
        print(f"{name:<{width}}  {row['passed']:>6}  {row['failed']:>6}  "
              f"{row['skipped']:>7}  {row['total']:>5}")
    print(f"{'-' * width}  ------  ------  -------  -----")
    print(f"{'TOTAL':<{width}}  {totals['passed']:>6}  {totals['failed']:>6}  "
          f"{totals['skipped']:>7}  {totals['total']:>5}")
    print(f"\n套件 {totals['suites']} 个；用例 {totals['total']} 条"
          f"（{totals['passed']} 通过 / {totals['failed']} 失败 / {totals['skipped']} 跳过）")


def markdown(suites: dict[str, dict[str, int]], totals: dict[str, int]) -> str:
    lines = ["| 套件 | 通过 | 失败 | 跳过 | 合计 |", "| --- | ---: | ---: | ---: | ---: |"]
    for name in sorted(suites, key=str.lower):
        row = suites[name]
        lines.append(f"| `{name}` | {row['passed']} | {row['failed']} | {row['skipped']} | {row['total']} |")
    lines.append(f"| **合计（{totals['suites']} 套件）** | **{totals['passed']}** | "
                 f"**{totals['failed']}** | **{totals['skipped']}** | **{totals['total']}** |")
    return "\n".join(lines)


def compare_baseline(suites: dict[str, dict[str, int]], baseline_path: Path) -> int:
    if not baseline_path.is_file():
        print(f"没有基线文件 {baseline_path}：先跑 --save-baseline 建立一份")
        return 2
    baseline = json.loads(baseline_path.read_text(encoding="utf-8"))
    base_suites: dict = baseline.get("suites", {})
    problems: list[str] = []
    warnings: list[str] = []

    for name in sorted(set(base_suites) | set(suites)):
        if name not in suites:
            problems.append(f"{name}: 基线里有，这次没跑")
            continue
        if name not in base_suites:
            problems.append(f"{name}: 基线里没有（新增套件，确认后 --save-baseline）")
            continue
        want, got = base_suites[name], suites[name]
        if want["total"] != got["total"]:
            problems.append(f"{name}: 用例数 {want['total']} -> {got['total']}")
        if got["failed"]:
            problems.append(f"{name}: {got['failed']} 条失败")
        if want["skipped"] != got["skipped"]:
            # 跳过数是**环境**属性（符号链接权限、有没有真实夹具），不是代码属性：
            # 同一份代码在开发者机器与 CI runner 上本来就会不同。只提示，不判红。
            warnings.append(f"{name}: 跳过数 {want['skipped']} -> {got['skipped']}（环境差异，不计入失败）")

    if warnings:
        print("跳过数与本机基线不同（环境差异，仅供参考）：")
        for w in warnings:
            print(f"  ~ {w}")

    if problems:
        print(f"与基线不一致（{baseline_path.relative_to(ROOT)}）：")
        for p in problems:
            print(f"  - {p}")
        return 1
    print(f"与基线一致（{baseline_path.relative_to(ROOT)}，{len(suites)} 套件 / "
          f"{sum(r['total'] for r in suites.values())} 条用例）")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="逐套件统计 ctest 结果")
    ap.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD_DIR)
    ap.add_argument("--config", default="Debug", choices=["Debug", "Release", "RelWithDebInfo"])
    ap.add_argument("--ctest", default=None, help="ctest.exe 的完整路径")
    ap.add_argument("--repeat", type=int, default=1, help="连续跑 N 轮，任一轮红灯即停")
    ap.add_argument("--json", type=Path, default=None, help="把结果写成 JSON")
    ap.add_argument("--markdown", action="store_true", help="输出可贴进文档的 Markdown 表")
    ap.add_argument("--save-baseline", action="store_true", help=f"写 {BASELINE_PATH.name}")
    ap.add_argument("--check", action="store_true", help="与基线比对，漂移即 exit 1")
    ap.add_argument("--filter", default=None, help="只跑名字匹配该正则的套件（同 ctest -R）")
    args = ap.parse_args()

    if not (args.build_dir / "CTestTestfile.cmake").is_file():
        raise SystemExit(f"{args.build_dir} 不像构建目录（没有 CTestTestfile.cmake）")

    ctest = find_ctest(args.ctest)
    tests = list_tests(ctest, args.build_dir, args.config)
    if args.filter:
        pattern = re.compile(args.filter)
        tests = [t for t in tests if pattern.search(t["name"])]
    if not tests:
        raise SystemExit("没有匹配的套件")

    env = child_env()
    suites: dict[str, dict[str, int]] = {}
    exit_code = 0

    for round_no in range(1, args.repeat + 1):
        suites = {}
        round_failed: list[str] = []
        for test in tests:
            row = run_suite(test, env)
            suites[test["name"]] = row
            if row["failed"]:
                round_failed.append(test["name"])
                detail = row.get("error")
                print(f"  [FAIL] {test['name']}（rc={row.get('rc')}）"
                      + (f" {detail}" if detail else ""))

        totals = summarize(suites)
        label = f"第 {round_no}/{args.repeat} 轮" if args.repeat > 1 else "一轮"
        print(f"== {label}：{totals['suites']} 套件 / {totals['total']} 条用例 / "
              f"{totals['failed']} 失败 / {totals['skipped']} 跳过")
        if round_failed:
            exit_code = 1
            print(f"   红灯，停止压测（第 {round_no} 轮）：{', '.join(round_failed)}")
            break

    totals = summarize(suites)
    if args.repeat == 1 or exit_code == 0:
        print()
        print_table(suites, totals)

    if args.markdown:
        print()
        print(markdown(suites, totals))

    payload = {"config": args.config, "suites": suites, "totals": totals}
    if args.json:
        args.json.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"\n已写 {args.json}")

    if args.save_baseline:
        BASELINE_PATH.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"已写基线 {BASELINE_PATH.relative_to(ROOT)}")

    if args.check:
        if compare_baseline(suites, BASELINE_PATH) != 0:
            exit_code = 1

    return exit_code


if __name__ == "__main__":
    sys.exit(main())
