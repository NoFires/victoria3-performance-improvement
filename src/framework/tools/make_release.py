#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
V3ModFramework 一键发布打包器 (make_release.py)

自动执行全量 `-Werror` 构建与自动化测试门禁，通过后在 `release_out/` 下生成：
1. V3ModFramework-v1.0.0-win64-v3-1.15.3-runtime.zip （免 Python 玩家/实机测试即插即用包）
2. V3ModFramework-v1.0.0-source-sdk.zip              （剔除 .local 缓存的纯净完整源码 + SDK 交接包）
3. V3ModFramework-v1.0.0-author-sdk.zip              （插件作者开发包）
4. SHA256SUMS.txt                                    （标准 SHA-256 校验单）
"""

from __future__ import annotations

import hashlib
from pathlib import Path
import subprocess
import sys
import zipfile

VERSION = "v1.0.0"
GAME_TAG = "v3-1.15.3"

EXCLUDE_Top_DIRS = {".local", "dist", "build", "release_out", "__pycache__", ".git"}
EXCLUDE_SUFFIXES = {".pyc", ".pyo", ".o", ".obj", ".pdb", ".ilk", ".lib", ".exp", ".a", ".log", ".v3", ".dmp"}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def make_install_cmd_bytes() -> bytes:
    text = (
        "@echo off\r\n"
        "chcp 65001 >nul\r\n"
        "powershell -NoProfile -ExecutionPolicy Bypass -File \"%~dp0tools\\install_runtime.ps1\" %*\r\n"
        "if errorlevel 1 pause\r\n"
    )
    return text.encode("utf-8")


def build_runtime_zip(repo: Path, out_zip: Path) -> None:
    host_chain = repo / "dist" / "v3mod_framework.dll"
    host_proxy = repo / "dist" / "version.dll"
    ex1_dll = repo / "examples" / "01_hello_tick_c" / "hello_tick.dll"
    ex1_json = repo / "examples" / "01_hello_tick_c" / "plugin.json"
    ex2_dir = repo / "examples" / "02_mod_with_dll_cpp"

    for req in (host_chain, host_proxy, ex1_dll, ex1_json):
        if not req.is_file():
            raise FileNotFoundError(f"缺少构建产物: {req}")

    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        zf.writestr("安装或卸载框架.cmd", make_install_cmd_bytes())
        zf.write(repo / "tools" / "install_runtime.ps1", "tools/install_runtime.ps1")
        zf.write(repo / "tools" / "v3mf_manager.py", "tools/v3mf_manager.py")
        zf.write(repo / "一键打开管理器.cmd", "打开图形化管理器(需Python).cmd")
        zf.write(host_chain, "bin/v3mod_framework.dll")
        zf.write(host_proxy, "bin/version.dll")
        zf.write(repo / "README.md", "README.md")
        zf.write(repo / "HANDOFF_FOR_NOFIRES.md", "HANDOFF_FOR_NOFIRES.md")
        zf.write(repo / "LICENSE", "LICENSE")
        zf.write(repo / "third_party" / "minhook" / "LICENSE.txt", "third_party/minhook/LICENSE.txt")

        # 附带预编译好的两个可选示例（不自动塞入全局激活目录，放 optional_examples/ 供按需拷入实测）
        zf.write(ex1_dll, "optional_examples/01_hello_tick_c/hello_tick.dll")
        zf.write(ex1_json, "optional_examples/01_hello_tick_c/plugin.json")
        for p in sorted(ex2_dir.rglob("*")):
            if p.is_file() and p.suffix.lower() not in EXCLUDE_SUFFIXES:
                rel = p.relative_to(ex2_dir).as_posix()
                zf.write(p, f"optional_examples/02_mod_with_dll_cpp/{rel}")


def build_source_sdk_zip(repo: Path, out_zip: Path) -> None:
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for p in sorted(repo.rglob("*")):
            if not p.is_file():
                continue
            rel_parts = p.relative_to(repo).parts
            if any(part in EXCLUDE_Top_DIRS for part in rel_parts):
                continue
            if p.suffix.lower() in EXCLUDE_SUFFIXES:
                continue
            # 源码包内不打包编译生成的示例 .dll，保持 100% 纯文本源码树
            if p.suffix.lower() in (".dll", ".exe", ".zip", ".allow", ".disabled") or p.name.lower() == "dispatch.user.ini":
                continue
            arcname = f"V3ModFramework/{p.relative_to(repo).as_posix()}"
            zf.write(p, arcname)


def build_author_sdk_zip(repo: Path, out_zip: Path) -> None:
    """Portable plugin development kit. No host, toolchain, game or generated projects."""
    entries = [
        "LICENSE", "README.md", "一键打开管理器.cmd", "tools/v3mf_build.py",
        "cmake/V3mfSdkConfig.cmake", "cmake/V3mfSdkManifest.cmake",
        "tools/v3mf_manager.py", "docs/PLUGIN_DEVELOPER_GUIDE.md", "tests/live_objects.c",
    ]
    for path in (repo / "content_packs/v3mf.settings").rglob("*"):
        if path.is_file() and path.suffix in (".gui", ".yml"):
            entries.append(path.relative_to(repo).as_posix())
    for folder in ("include", "sdk"):
        entries.extend(p.relative_to(repo).as_posix() for p in (repo / folder).glob("v3mf*.h*")
                       if p.suffix in (".h", ".hpp"))
    for example in ("01_hello_tick_c", "02_mod_with_dll_cpp", "03_hook_stats_c",
                    "04_script_c", "05_lifecycle_c", "06_content_c", "07_gui_c",
                    "08_panels_c", "09_settings_c", "10_objects_c", "11_dispatch_cpp"):
        for p in (repo / "examples" / example).rglob("*"):
            rel = p.relative_to(repo)
            if p.is_file() and not any(part in EXCLUDE_Top_DIRS for part in rel.parts) and (
                    p.suffix in (".c", ".cpp", ".h", ".hpp", ".gui", ".yml")
                    or p.name in ("metadata.json", "plugin.json", "v3mf_pack_demo.txt", "v3mf_demo_effects.txt")
                    or (example == "11_dispatch_cpp" and p.name in ("CMakeLists.txt", "README.md"))):
                entries.append(rel.as_posix())
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for name in sorted(entries):
            src = repo / name
            if not src.resolve().is_relative_to(repo.resolve()):
                raise ValueError(f"SDK 文件不在源码目录内 {name}")
            arc = "V3ModFramework/" + name
            if src.suffix == ".md":
                # Full-host references require the separate source distribution.
                text = src.read_text(encoding="utf-8")
                for label, target in (("交接记录", "HANDOFF_FOR_NOFIRES.md"),
                                      ("管理器集成测试", "../tests/test_manager_py.py"),
                                      ("离线测试", "../tests/test_script.c")):
                    text = text.replace(f"[{label}]({target})", f"完整源码包中的{label} `{target.removeprefix('../')}`")
                zf.writestr(arc, text)
            else:
                zf.write(src, arc)


def main() -> int:
    repo = Path(__file__).resolve().parent.parent
    print("[1/3] 正在运行全量 -Werror 构建与测试门禁...")
    proc = subprocess.run(
        [sys.executable, str(repo / "tools" / "v3mf_build.py"), "--all", "--werror"],
        cwd=str(repo),
        check=False,
    )
    if proc.returncode != 0:
        print("[失败] 构建或测试未通过，中止打包！", file=sys.stderr)
        return proc.returncode

    out_dir = repo / "release_out"
    out_dir.mkdir(parents=True, exist_ok=True)

    runtime_zip = out_dir / f"V3ModFramework-{VERSION}-win64-{GAME_TAG}-runtime.zip"
    source_zip = out_dir / f"V3ModFramework-{VERSION}-source-sdk.zip"
    author_zip = out_dir / f"V3ModFramework-{VERSION}-author-sdk.zip"
    sums_txt = out_dir / "SHA256SUMS.txt"

    print(f"[2/3] 正在生成免 Python 运行包: {runtime_zip.name}")
    build_runtime_zip(repo, runtime_zip)

    print(f"[3/3] 正在生成纯净源码与 SDK 交接包: {source_zip.name}")
    build_source_sdk_zip(repo, source_zip)
    build_author_sdk_zip(repo, author_zip)

    lines = []
    for artifact in (runtime_zip, source_zip, author_zip):
        digest = sha256_file(artifact)
        size_kb = artifact.stat().st_size / 1024.0
        lines.append(f"{digest}  {artifact.name}")
        print(f"  -> {artifact.name} ({size_kb:.1f} KB)  sha256={digest}")

    sums_txt.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"[完成] 校验单已写入: {sums_txt}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
