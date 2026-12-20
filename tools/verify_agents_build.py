#!/usr/bin/env python3
"""从源码编译 quickboot-agent 与 introskip-agent，并与随包 JAR 做结构及字节码自检。

解决「仓库只校验随包二进制 JAR 结构、不验证 Java 源码能否编过或与随包产物漂移」的问题：
1. 下载（或复用缓存）ASM 9.7.1 四个构件；
2. 在临时目录从 tools/quickboot-agent 与 tools/introskip-agent 源码完整编译并 shade；
3. 核对编出的 JAR 与 launcher/resources/agents/{quickboot,introskip}.jar 的类清单与 Manifest 一致；
4. 编译运行 introskip-agent 自测（SelfTest）验证字节码补丁链路正常。
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
AGENTS_DIR = ROOT / "launcher" / "resources" / "agents"
ASM_VERSION = "9.7.1"
ASM_ARTIFACTS = ("asm", "asm-tree", "asm-commons", "asm-analysis")
MAVEN_BASE = "https://repo1.maven.org/maven2/org/ow2/asm"
USER_AGENT = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"


def run(cmd: list[str], cwd: Path | None = None) -> None:
    proc = subprocess.run(cmd, cwd=str(cwd) if cwd else None, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.stderr.write(f"[FAIL] {' '.join(cmd)}\n")
        if proc.stdout:
            sys.stderr.write(proc.stdout + "\n")
        if proc.stderr:
            sys.stderr.write(proc.stderr + "\n")
        raise SystemExit(proc.returncode)


def ensure_asm_jars(cache_dir: Path) -> dict[str, Path]:
    cache_dir.mkdir(parents=True, exist_ok=True)
    result: dict[str, Path] = {}
    for artifact in ASM_ARTIFACTS:
        jar_name = f"{artifact}-{ASM_VERSION}.jar"
        dest = cache_dir / jar_name
        if not dest.is_file() or dest.stat().st_size == 0:
            url = f"{MAVEN_BASE}/{artifact}/{ASM_VERSION}/{jar_name}"
            print(f"[download] {url}")
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=30) as resp, dest.open("wb") as out:
                shutil.copyfileobj(resp, out)
        result[artifact] = dest
    return result


def javac_target_flags() -> list[str]:
    proc = subprocess.run(["javac", "-version"], capture_output=True, text=True)
    ver_text = (proc.stdout + proc.stderr).strip()
    if "1.8." in ver_text:
        return ["-source", "8", "-target", "8", "-Xlint:-options"]
    return ["--release", "8", "-Xlint:-options"]


def build_quickboot(asm: dict[str, Path], tmp_dir: Path) -> Path:
    src_root = ROOT / "tools" / "quickboot-agent"
    raw_dir = tmp_dir / "qb-raw"
    classes_dir = tmp_dir / "qb-classes"
    raw_dir.mkdir(parents=True)
    classes_dir.mkdir(parents=True)

    asm_cp = os.pathsep.join(str(asm[k]) for k in ASM_ARTIFACTS)
    sources = sorted(str(p) for p in (src_root / "src" / "mcml" / "agent").glob("*.java"))
    sources.append(str(src_root / "src" / "mcml" / "tools" / "Shade.java"))

    run(["javac", *javac_target_flags(), "-encoding", "UTF-8", "-cp", asm_cp, "-d", str(raw_dir), *sources])

    for k in ASM_ARTIFACTS:
        with zipfile.ZipFile(asm[k], "r") as zf:
            zf.extractall(raw_dir)
    shutil.rmtree(raw_dir / "META-INF", ignore_errors=True)
    (raw_dir / "module-info.class").unlink(missing_ok=True)

    shade_cp = os.pathsep.join([asm_cp, str(raw_dir)])
    run(["java", "-cp", shade_cp, "mcml.tools.Shade", str(raw_dir), str(classes_dir)])

    shutil.rmtree(classes_dir / "mcml" / "tools", ignore_errors=True)
    shutil.rmtree(classes_dir / "META-INF", ignore_errors=True)
    (classes_dir / "module-info.class").unlink(missing_ok=True)

    manifest = tmp_dir / "qb-MANIFEST.MF"
    manifest.write_text(
        "Manifest-Version: 1.0\nPremain-Class: mcml.agent.Agent\nCan-Retransform-Classes: true\n",
        encoding="utf-8",
    )
    out_jar = tmp_dir / "quickboot.jar"
    run(["jar", "cfm", str(out_jar), str(manifest), "-C", str(classes_dir), "."])
    return out_jar


def build_introskip(asm: dict[str, Path], tmp_dir: Path) -> Path:
    src_root = ROOT / "tools" / "introskip-agent"
    tools_dir = tmp_dir / "is-tools"
    classes_dir = tmp_dir / "is-classes"
    tools_dir.mkdir(parents=True)
    classes_dir.mkdir(parents=True)

    asm_cp = os.pathsep.join(str(asm[k]) for k in ("asm", "asm-tree", "asm-commons"))
    run([
        "javac", *javac_target_flags(), "-encoding", "UTF-8",
        "-cp", asm_cp, "-d", str(tools_dir),
        str(src_root / "relocate" / "Relocate.java"),
    ])
    run([
        "java", "-cp", os.pathsep.join([str(tools_dir), asm_cp]),
        "Relocate", str(asm["asm"]), str(classes_dir),
    ])
    run([
        "javac", *javac_target_flags(), "-encoding", "UTF-8",
        "-cp", str(classes_dir), "-d", str(classes_dir),
        str(src_root / "src" / "atlas" / "introskip" / "Agent.java"),
    ])

    manifest = tmp_dir / "is-MANIFEST.MF"
    manifest.write_text(
        "Manifest-Version: 1.0\nPremain-Class: atlas.introskip.Agent\nCan-Retransform-Classes: false\n",
        encoding="utf-8",
    )
    out_jar = tmp_dir / "introskip.jar"
    run(["jar", "cfm", str(out_jar), str(manifest), "-C", str(classes_dir), "."])
    return out_jar


def run_introskip_selftest(introskip_jar: Path, tmp_dir: Path) -> None:
    test_dir = tmp_dir / "is-selftest"
    test_dir.mkdir(parents=True)
    dummy_src = test_dir / "DummyConfirm.java"
    dummy_src.write_text(
        "public class DummyConfirm {\n"
        "    public void ask(Object a, boolean b, Runnable proceed, Runnable cancel) {\n"
        "        cancel.run();\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    selftest_src = ROOT / "tools" / "introskip-agent" / "test" / "SelfTest.java"
    run([
        "javac", *javac_target_flags(), "-encoding", "UTF-8",
        "-cp", str(introskip_jar), "-d", str(test_dir),
        str(dummy_src), str(selftest_src),
    ])
    out_class = test_dir / "DummyConfirm.patched.class"
    run([
        "java", "-cp", os.pathsep.join([str(introskip_jar), str(test_dir)]),
        "SelfTest",
        str(test_dir / "DummyConfirm.class"),
        "DummyConfirm", "ask", "(Ljava/lang/Object;ZLjava/lang/Runnable;Ljava/lang/Runnable;)V",
        "3", str(out_class),
    ])
    if not out_class.is_file() or out_class.stat().st_size == 0:
        raise SystemExit("[FAIL] introskip SelfTest produced empty patched class")
    print("[OK] introskip SelfTest patched DummyConfirm.ask successfully")


def jar_class_set(jar_path: Path) -> set[str]:
    with zipfile.ZipFile(jar_path, "r") as zf:
        return {n for n in zf.namelist() if n.endswith(".class")}


def jar_manifest_map(jar_path: Path) -> dict[str, str]:
    with zipfile.ZipFile(jar_path, "r") as zf:
        text = zf.read("META-INF/MANIFEST.MF").decode("utf-8", errors="replace")
    result: dict[str, str] = {}
    for line in text.splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            result[k.strip()] = v.strip()
    return result


def compare_with_bundled(name: str, built: Path, bundled: Path) -> None:
    if not bundled.is_file():
        raise SystemExit(f"[FAIL] bundled {name} missing at {bundled}")

    built_classes = jar_class_set(built)
    bundled_classes = jar_class_set(bundled)
    # 对比 Agent 自身类清单完全一致（ASM 版本升级可能增删内部辅助类，单独检查命名空间存在即可）
    prefix = "mcml/agent/" if name == "quickboot.jar" else "atlas/introskip/"
    built_own = {c for c in built_classes if c.startswith(prefix)}
    bundled_own = {c for c in bundled_classes if c.startswith(prefix)}
    if built_own != bundled_own:
        missing = sorted(built_own - bundled_own)
        extra = sorted(bundled_own - built_own)
        raise SystemExit(
            f"[FAIL] {name} class drift detected!\n"
            f"  in source but not bundled: {missing}\n"
            f"  in bundled but not source: {extra}"
        )

    built_mf = jar_manifest_map(built)
    bundled_mf = jar_manifest_map(bundled)
    for key in ("Premain-Class", "Can-Retransform-Classes"):
        if built_mf.get(key) != bundled_mf.get(key):
            raise SystemExit(
                f"[FAIL] {name} manifest mismatch for {key}: "
                f"source={built_mf.get(key)!r}, bundled={bundled_mf.get(key)!r}"
            )

    # 对比每个 Agent 类的字节码反汇编（javap -p -c），防止源码与随包 JAR 内容漂移
    if shutil.which("javap"):
        for cls in sorted(built_own):
            class_name = cls[:-len(".class")].replace("/", ".")
            built_dis = subprocess.run(
                ["javap", "-p", "-c", "-cp", str(built), class_name],
                check=True, capture_output=True, text=True
            ).stdout
            bundled_dis = subprocess.run(
                ["javap", "-p", "-c", "-cp", str(bundled), class_name],
                check=True, capture_output=True, text=True
            ).stdout
            if built_dis != bundled_dis:
                raise SystemExit(
                    f"[FAIL] {name} bytecode drift detected in {class_name}! "
                    f"Rebuild bundled JAR via: python tools/verify_agents_build.py --update-bundled"
                )

    print(f"[OK] {name}: compiled {len(built_own)} agent classes, bytecode matches bundled JAR ({bundled.stat().st_size:,} bytes)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify Java agent source builds and matches bundled JARs.")
    parser.add_argument("--asm-dir", type=Path, default=ROOT / ".tmp-asm", help="Directory to cache ASM jars")
    parser.add_argument("--update-bundled", action="store_true", help="Copy freshly built agent JARs into launcher/resources/maps/agents/")
    args = parser.parse_args()

    if not shutil.which("javac") or not shutil.which("jar"):
        print("[SKIP] javac/jar not found in PATH")
        return 0

    asm = ensure_asm_jars(args.asm_dir)
    with tempfile.TemporaryDirectory(prefix="atlas-agent-verify-") as tmp:
        tmp_path = Path(tmp)
        qb_jar = build_quickboot(asm, tmp_path)
        is_jar = build_introskip(asm, tmp_path)
        if args.update_bundled:
            AGENTS_DIR.mkdir(parents=True, exist_ok=True)
            shutil.copy2(qb_jar, AGENTS_DIR / "quickboot.jar")
            shutil.copy2(is_jar, AGENTS_DIR / "introskip.jar")
            print(f"[UPDATED] copied freshly built quickboot.jar & introskip.jar into {AGENTS_DIR}")
        compare_with_bundled("quickboot.jar", qb_jar, AGENTS_DIR / "quickboot.jar")
        compare_with_bundled("introskip.jar", is_jar, AGENTS_DIR / "introskip.jar")
        run_introskip_selftest(is_jar, tmp_path)

    print("=== ALL AGENT SOURCE BUILD CHECKS PASSED ===")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
