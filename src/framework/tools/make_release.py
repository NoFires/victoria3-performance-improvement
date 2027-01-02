#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
V3ModFramework 一键发布打包器 (make_release.py)

全量构建和测试通过后，仅生成运行包和 SHA256SUMS.txt。插件开发使用仓库源码。
"""

from __future__ import annotations

import hashlib
from pathlib import Path
import subprocess
import sys
import zipfile

VERSION = "v1.0.0"
GAME_TAG = "v3-1.15.3"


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
        zf.write(repo / "tools" / "v3mf_error_log.py", "tools/v3mf_error_log.py")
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
        for name in (".metadata/metadata.json", "common/scripted_effects/v3mf_demo_effects.txt",
                     "localization/simp_chinese/v3mf_demo_l_simp_chinese.yml",
                     "native/mod_companion.dll", "native/plugin.json"):
            zf.write(ex2_dir / name, f"optional_examples/02_mod_with_dll_cpp/{name}")


def write_release(repo: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    runtime = out_dir / f"V3ModFramework-{VERSION}-win64-{GAME_TAG}-runtime.zip"
    build_runtime_zip(repo, runtime)
    digest = sha256_file(runtime)
    (out_dir / "SHA256SUMS.txt").write_text(f"{digest}  {runtime.name}\n", encoding="utf-8")
    print(f"[完成] {runtime.name}  sha256={digest}")


def main() -> int:
    repo = Path(__file__).resolve().parent.parent
    print("[1/2] 正在运行全量 -Werror 构建与测试门禁...")
    proc = subprocess.run(
        [sys.executable, str(repo / "tools" / "v3mf_build.py"), "--all", "--werror"],
        cwd=str(repo),
        check=False,
    )
    if proc.returncode != 0:
        print("[失败] 构建或测试未通过，中止打包！", file=sys.stderr)
        return proc.returncode

    print("[2/2] 正在打包运行文件并生成校验单...")
    write_release(repo, repo / "release_out")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
