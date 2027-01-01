#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
v3_hist_smart_ai 离线编译、PE 合规门禁、Paradox 脚本静态校验与真机只读映射单测执行器。

零外部依赖，绝不启动 victoria3.exe 游戏进程！
"""

from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys


def _plugin_root() -> Path:
    return Path(__file__).resolve().parent.parent


def _framework_root() -> Path:
    return _plugin_root().parent.parent


def _check_paradox_scripts(plugin_root: Path) -> list[str]:
    errors: list[str] = []

    # 1) .metadata/metadata.json 必须无 BOM
    meta_json = plugin_root / ".metadata" / "metadata.json"
    if not meta_json.is_file():
        errors.append("缺少 .metadata/metadata.json")
    else:
        raw = meta_json.read_bytes()
        if raw.startswith(b"\xef\xbb\xbf"):
            errors.append(".metadata/metadata.json 严禁包含 UTF-8 BOM")

    # 2) localization/*/*.yml 必须带 UTF-8 BOM 且双语 Key 对等
    loc_en = plugin_root / "localization" / "english" / "v3_hist_smart_ai_l_english.yml"
    loc_zh = plugin_root / "localization" / "simp_chinese" / "v3_hist_smart_ai_l_simp_chinese.yml"
    for lp in (loc_en, loc_zh):
        if not lp.is_file():
            errors.append(f"缺少本地化文件: {lp.name}")
        elif not lp.read_bytes().startswith(b"\xef\xbb\xbf"):
            errors.append(f"本地化文件缺少 UTF-8 BOM: {lp.name}")

    # 3) common/**/*.txt 与 events/**/*.txt 大括号平衡与禁作弊 modifier 扫描
    forbidden_cheats = (
        "country_construction_add",
        "building_throughput_add",
        "state_infrastructure_add",
        "country_minting_add",
        "country_minting_mult",
        "add_treasury",
    )
    for folder in ("common", "events"):
        base = plugin_root / folder
        if not base.is_dir():
            continue
        for txt in sorted(base.rglob("*.txt")):
            raw_b = txt.read_bytes()
            if not raw_b.startswith(b"\xef\xbb\xbf"):
                errors.append(f"Paradox 脚本缺少 UTF-8 BOM: {txt.relative_to(plugin_root)}")
            content = txt.read_text(encoding="utf-8-sig")
            if "is_triggered_only" in content:
                errors.append(f"检测到旧引擎废弃关键字 is_triggered_only: {txt.relative_to(plugin_root)}")
            if "[TimeKeeper." in content:
                errors.append(f"检测到模拟线程禁用的 UI DataFunction [TimeKeeper.: {txt.relative_to(plugin_root)}")
            for cheat in forbidden_cheats:
                if cheat in content:
                    errors.append(f"检测到禁止的经济数值修改词条 '{cheat}': {txt.relative_to(plugin_root)}")
            depth = 0
            in_quote = False
            in_comment = False
            for ch in content:
                if in_comment:
                    if ch == "\n":
                        in_comment = False
                    continue
                if ch == "#" and not in_quote:
                    in_comment = True
                    continue
                if ch == '"':
                    in_quote = not in_quote
                    continue
                if not in_quote:
                    if ch == "{":
                        depth += 1
                    elif ch == "}":
                        depth -= 1
                        if depth < 0:
                            errors.append(f"大括号提前闭合 (<0): {txt.relative_to(plugin_root)}")
                            break
            if depth != 0:
                errors.append(f"大括号未成对闭合 (depth={depth}): {txt.relative_to(plugin_root)}")

    return errors


def _check_binary_privacy_and_imports(fw_root: Path, dll_path: Path) -> list[str]:
    sys.path.insert(0, str(fw_root / "tools"))
    import v3mf_build  # type: ignore

    errors = v3mf_build.check_pe_compliance(dll_path, is_host=False, strict_imports=True)
    info = v3mf_build.inspect_pe(dll_path)

    # 要求严格仅依赖 KERNEL32.dll 与系统 UCRT (api-ms-win-crt-*)
    for imp in info["imports"]:
        low = imp.lower()
        if low != "kernel32.dll" and not (low.startswith("api-ms-win-crt-") and low.endswith(".dll")):
            errors.append(f"导入表含超范围 DLL '{imp}'（仅允许 KERNEL32.dll 与系统 UCRT）")

    raw_bytes = dll_path.read_bytes().lower()
    dynamic_tokens: list[bytes] = [str(fw_root).lower().encode("utf-8")]
    home_str = str(Path.home()).lower()
    if len(home_str) >= 4:
        dynamic_tokens.append(home_str.encode("utf-8"))
    for leak_token in dynamic_tokens:
        if leak_token and leak_token in raw_bytes:
            errors.append(f"编译产物二进制包含本机工作区路径字节串 (len={len(leak_token)})")

    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description="Run v3_hist_smart_ai offline verification gate")
    parser.add_argument("--werror", action="store_true", help="Compile test binary with -Werror")
    parser.add_argument(
        "--update-manifest",
        action="store_true",
        help="Write compiled DLL SHA-256 back into native/plugin.json (default: False for clean CI worktree)",
    )
    args = parser.parse_args()

    plugin_root = _plugin_root()
    fw_root = _framework_root()
    sys.path.insert(0, str(fw_root / "tools"))
    import v3mf_build  # type: ignore

    tc = v3mf_build.detect_toolchain(fw_root, bootstrap_zig=False)
    dll_path = v3mf_build.compile_plugin_target(
        fw_root,
        tc,
        plugin_root / "native",
        werror=args.werror,
        strict_imports=True,
        update_manifest=args.update_manifest,
    )

    errs = _check_paradox_scripts(plugin_root)
    errs.extend(_check_binary_privacy_and_imports(fw_root, dll_path))
    if errs:
        for e in errs:
            print(f"[门禁失败] {e}", file=sys.stderr)
        return 1
    print("[通过] Paradox 脚本语法/零作弊检查 + PE 仅 KERNEL32/UCRT 导入表 + 二进制零隐私泄漏全部通过。")

    build_dir = fw_root / ".local" / "build_plugin_tests"
    build_dir.mkdir(parents=True, exist_ok=True)
    for unit in ("test_engine_bridge", "test_pm_bridge", "test_runtime"):
        target = build_dir / f"{unit}.exe"
        cmd = [
            *tc.cxx_cmd, "-std=c++20", "-fms-extensions", "-O2", "-Wall", "-Wextra",
            "-fno-exceptions", "-fno-rtti", "-DWIN32_LEAN_AND_MEAN",
            "-U_WIN32_WINNT", "-D_WIN32_WINNT=0x0A00",
            "-I", str(fw_root / "include"), "-I", str(fw_root / "sdk"),
            str(plugin_root / "tests" / f"{unit}.cpp"), "-o", str(target), "-lkernel32", "-luser32",
        ]
        if args.werror:
            cmd.append("-Werror")
        v3mf_build._run_compiler(cmd, tc.env, unit)
        subprocess.run([str(target)], cwd=fw_root, env=tc.env, check=True)

    test_src = plugin_root / "tests" / "test_v3_hist_smart_ai.c"
    out_exe = build_dir / "test_v3_hist_smart_ai.exe"

    cmd = [
        *tc.cc_cmd,
        "-std=c11",
        "-fms-extensions",
        "-O2",
        "-Wall",
        "-Wextra",
        "-DWIN32_LEAN_AND_MEAN",
        "-U_WIN32_WINNT",
        "-D_WIN32_WINNT=0x0A00",
        "-I", str(fw_root / "include"),
        "-I", str(fw_root / "sdk"),
        "-o", str(out_exe),
        str(test_src),
        "-lkernel32",
        "-ladvapi32",
    ]
    if args.werror:
        cmd.append("-Werror")

    v3mf_build._run_compiler(cmd, tc.env, "插件离线测试 test_v3_hist_smart_ai.c")
    run_env = tc.env.copy()
    run_env["V3AI_PLUGIN_DLL"] = str(dll_path)
    proc = subprocess.run([str(out_exe)], cwd=str(fw_root), env=run_env, check=False)
    return proc.returncode


if __name__ == "__main__":
    raise SystemExit(main())
