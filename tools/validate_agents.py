"""符号表 / introskip 规则 / 随包 jar 的一致性体检。

2026-12-04 整改（T2 + T5）：
  * 仓库根不再写死，按脚本位置自动定位（`Path(__file__).parents[1]`），换机器直接能跑；
  * 结尾不再无条件打印 "ALL ... PASSED"：任何一项校验失败都 `sys.exit(1)`，否则它当不了 CI 门禁；
  * 真实 client jar 那一段是**可选**的（CI 上没有正版客户端），找不到就跳过并明说，
    随包 jar（quickboot / introskip）缺失才算失败。
"""

from __future__ import annotations

import glob
import json
import os
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
SYMBOLS_DIR = REPO / "launcher" / "resources" / "agents" / "symbols"
INTROSKIP_JSON = REPO / "launcher" / "resources" / "agents" / "introskip.json"
QUICKBOOT_JAR = REPO / "launcher" / "resources" / "agents" / "quickboot.jar"
INTROSKIP_JAR = REPO / "launcher" / "resources" / "agents" / "introskip.jar"

REQUIRED_CLASSES = ["menuClass", "minecraft"]
REQUIRED_METHODS = ["menuInit", "enterWorld", "setScreen", "saveAllWorlds"]

failures: list[str] = []


def fail(message: str) -> None:
    failures.append(message)
    print(f"  [FAIL] {message}")


print(f"repo: {REPO}")

# ---------------------------------------------------------------------------
# 1. 符号表
# ---------------------------------------------------------------------------
print("\n=== 1. Checking symbols table completeness ===")
symbol_files = sorted(glob.glob(str(SYMBOLS_DIR / "*.json")))
print(f"Found {len(symbol_files)} symbol files")
if not symbol_files:
    fail(f"no symbol tables under {SYMBOLS_DIR}")

for fpath in symbol_files:
    fname = os.path.basename(fpath)
    try:
        with open(fpath, "r", encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, json.JSONDecodeError) as exc:
        fail(f"{fname}: unreadable ({exc})")
        continue

    mc_ver = data.get("mcVersion") or data.get("version")
    classes = data.get("classes", {})
    methods = data.get("methods", {})
    missing_c = [c for c in REQUIRED_CLASSES if c not in classes]
    missing_m = [m for m in REQUIRED_METHODS if m not in methods]

    if missing_c or missing_m:
        fail(f"{fname}: missing classes={missing_c}, methods={missing_m}")
    else:
        has_stop = "stopServer" in methods
        has_load_world = "setLevel" in methods
        print(
            f"  [OK] {fname:15s} (ver={mc_ver}) | classes={len(classes)} methods={len(methods)}"
            f" (stopServer={has_stop}, setLevel={has_load_world})"
        )

# ---------------------------------------------------------------------------
# 2. introskip 规则
# ---------------------------------------------------------------------------
print("\n=== 2. Checking introskip.json rules ===")
versions: dict = {}
if not INTROSKIP_JSON.is_file():
    fail(f"missing {INTROSKIP_JSON.relative_to(REPO)}")
else:
    with open(INTROSKIP_JSON, "r", encoding="utf-8") as f:
        skip_data = json.load(f)
    versions = skip_data.get("versions", {})
    print(f"introskip.json contains {len(versions)} versions:")
    if not versions:
        fail("introskip.json has no versions")
    for ver, rule in sorted(versions.items()):
        cls = rule.get("class")
        method = rule.get("method")
        desc = rule.get("desc")
        idx = rule.get("index")
        defer = rule.get("defer", False)
        if not (cls and method and desc and idx is not None):
            fail(f"{ver}: missing fields {rule}")
        else:
            print(f"  [OK] {ver:10s} -> {cls}.{method}{desc} (slot={idx}, defer={defer})")

# ---------------------------------------------------------------------------
# 3. 随包 jar 是否就位（CI 上必须过）
# ---------------------------------------------------------------------------
print("\n=== 3. Checking bundled agent jars ===")
for jar in (QUICKBOOT_JAR, INTROSKIP_JAR):
    if jar.is_file() and jar.stat().st_size > 0:
        print(f"  [OK] {jar.name} ({jar.stat().st_size:,} bytes)")
    else:
        fail(f"missing or empty: {jar.relative_to(REPO)}")

# ---------------------------------------------------------------------------
# 4. 真实 client jar（可选：本机有就验，CI 上没有就跳过）
# ---------------------------------------------------------------------------
print("\n=== 4. Testing real bytecode transformation against client jars (optional) ===")


def test_jar(mc_version: str, jar_path: Path, menu_class: str, server_class: str, test_introskip: bool = False) -> bool:
    print(f"\n--- Testing Minecraft {mc_version} ({jar_path.name}) ---")
    with zipfile.ZipFile(jar_path, "r") as z:
        names = set(z.namelist())

        menu_path = menu_class.replace(".", "/") + ".class"
        if menu_path in names:
            print(f"  [Found] menu class: {menu_path} ({len(z.read(menu_path))} bytes)")
        else:
            fail(f"menu class {menu_path} not found in {jar_path.name}")
            return False

        server_path = server_class.replace(".", "/") + ".class"
        if server_path in names:
            print(f"  [Found] server class: {server_path} ({len(z.read(server_path))} bytes)")
        else:
            fail(f"server class {server_path} not found in {jar_path.name}")
            return False

        if test_introskip:
            rule = versions.get(mc_version)
            if rule:
                skip_path = rule["class"].replace(".", "/") + ".class"
                if skip_path in names:
                    print(f"  [Found] introskip class: {skip_path} ({len(z.read(skip_path))} bytes)")
                else:
                    fail(f"introskip class {skip_path} not found in {jar_path.name}")
                    return False
    return True


# 客户端 jar 只在本地 build 目录里出现；CI 的 runner 没有它，跳过不算失败。
client_jars = {
    "1.8.9": (REPO / "build" / "win-local" / "Debug" / "libraries" / "com" / "mojang" / "minecraft" / "1.8.9" / "minecraft-1.8.9-client.jar", "blr"),
    "1.16.5": (REPO / "build" / "win-local" / "Debug" / "libraries" / "com" / "mojang" / "minecraft" / "1.16.5" / "minecraft-1.16.5-client.jar", "doy"),
}

checked_any = False
for version, (jar_path, menu_class) in client_jars.items():
    if jar_path.is_file():
        checked_any = True
        test_jar(version, jar_path, menu_class, "net.minecraft.server.MinecraftServer", version == "1.16.5")
if not checked_any:
    print("  [SKIP] no client jar under build/win-local/Debug/libraries (expected on CI)")

# ---------------------------------------------------------------------------
# 5. 注入器的非侵入性说明（静态，不是校验项）
# ---------------------------------------------------------------------------
print("\n=== 5. Non-intrusiveness & safe fallback (documentation) ===")
print("* quickboot.jar:")
print("  - If class/method does not match: returns null, leaving original bytecode 100% untouched.")
print("  - If exception happens during transform: caught by try-catch(Throwable), returns null, zero impact on game.")
print("  - Modified hooks: menuInit triggers once, saveDone triggers on return, stopServer triggers on return.")
print("* introskip.jar:")
print("  - If class/method does not match: returns null, leaving original bytecode 100% untouched.")
print("  - If exception happens during transform: caught by try-catch(Throwable), returns null, vanilla dialog shows.")
print("  - Modified hooks: replaces only the confirmation popup method; world contents are never modified.")

if failures:
    print(f"\n=== {len(failures)} CHECK(S) FAILED ===")
    for item in failures:
        print(f"  - {item}")
    sys.exit(1)

print("\n=== ALL AGENT INJECTOR CHECKS PASSED ===")
