#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
V3ModFramework (V3MF) 一键免 VS 编译器与 PE 合规静态门禁。

零第三方 pip 依赖，自动优先使用项目内置便携 Zig Clang (`.local/py_zig`)，
编译宿主双产物 (`v3mod_framework.dll` / `version.dll`)、示例 DLL、任意插件与测试，
并在纯 Python 中校验 PE 导出表与导入表，确保零非系统运行时 DLL 依赖。
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from typing import Any

# Windows 10/11 标准 version.dll 全部 17 个导出函数名
VERSION_DLL_EXPORTS: tuple[str, ...] = (
    "GetFileVersionInfoA",
    "GetFileVersionInfoByHandle",
    "GetFileVersionInfoExA",
    "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA",
    "GetFileVersionInfoSizeExA",
    "GetFileVersionInfoSizeExW",
    "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",
    "VerFindFileA",
    "VerFindFileW",
    "VerInstallFileA",
    "VerInstallFileW",
    "VerLanguageNameA",
    "VerLanguageNameW",
    "VerQueryValueA",
    "VerQueryValueW",
)

HOST_REQUIRED_EXPORTS: tuple[str, ...] = (
    "v3mf_get_api",
    "v3mf_host_init_sync",
)

# 明确禁止出现的非系统运行时依赖 DLL（小写）
FORBIDDEN_RUNTIME_DLLS: frozenset[str] = frozenset({
    "libgcc_s_seh-1.dll",
    "libgcc_s_dw2-1.dll",
    "libgcc_s_sjlj-1.dll",
    "libstdc++-6.dll",
    "libwinpthread-1.dll",
    "libc++.dll",
    "libunwind.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "msvcp140.dll",
})

# 允许的 Windows 系统导入 DLL 白名单（小写）
ALLOWED_SYSTEM_DLLS: frozenset[str] = frozenset({
    "kernel32.dll",
    "kernelbase.dll",
    "user32.dll",
    "gdi32.dll",
    "advapi32.dll",
    "shell32.dll",
    "shlwapi.dll",
    "ntdll.dll",
    "msvcrt.dll",
    "ucrtbase.dll",
    "ole32.dll",
    "oleaut32.dll",
    "psapi.dll",
    "version.dll",
    "ws2_32.dll",
    "winmm.dll",
    "bcrypt.dll",
    "crypt32.dll",
    "comdlg32.dll",
    "comctl32.dll",
    "imm32.dll",
    "dbghelp.dll",
    "setupapi.dll",
    "userenv.dll",
    "rpcrt4.dll",
    "secur32.dll",
})


def _repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _is_safe_rel_path(rel_path: str) -> bool:
    if not rel_path or rel_path.startswith(("/", "\\")):
        return False
    for ch in rel_path:
        code = ord(ch)
        if code < 0x20 or ch in ':*?"<>|':
            return False
    for seg in re.split(r"[\\/]+", rel_path):
        if seg in (".", ".."):
            return False
    return True


def _is_allowed_system_dll(name: str) -> bool:
    low = name.strip().lower()
    if low in FORBIDDEN_RUNTIME_DLLS:
        return False
    if low in ALLOWED_SYSTEM_DLLS:
        return True
    if low.startswith("api-ms-win-crt-") and low.endswith(".dll"):
        return True
    if low.startswith("api-ms-win-core-") and low.endswith(".dll"):
        return True
    if low.startswith("ext-ms-win-") and low.endswith(".dll"):
        return True
    return False


# ---------------------------------------------------------------------------
# 纯 Python PE64 解析器（导出表 / 导入表）
# ---------------------------------------------------------------------------

def _rva_to_offset(rva: int, sections: list[tuple[int, int, int, int]], data_len: int) -> int | None:
    for va, vsize, raw_ptr, raw_size in sections:
        span = max(vsize, raw_size)
        if va <= rva < va + span:
            delta = rva - va
            if delta < raw_size and raw_ptr + delta < data_len:
                return raw_ptr + delta
            return None
    return None


def _read_cstr(data: bytes, offset: int, max_len: int = 512) -> str:
    if offset < 0 or offset >= len(data):
        return ""
    end = data.find(b"\x00", offset, min(len(data), offset + max_len))
    if end == -1:
        end = min(len(data), offset + max_len)
    return data[offset:end].decode("utf-8", errors="replace")


def inspect_pe(pe_path: Path) -> dict[str, Any]:
    """解析 PE64 文件的导出符号名与导入 DLL 名（零第三方依赖）。"""
    data = pe_path.read_bytes()
    data_len = len(data)
    if data_len < 0x100:
        raise ValueError(f"PE 文件过小: {pe_path}")
    if data[0:2] != b"MZ":
        raise ValueError(f"缺少 MZ 头: {pe_path}")

    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew < 0x40 or e_lfanew + 24 > data_len:
        raise ValueError(f"无效 e_lfanew: {pe_path}")
    if data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        raise ValueError(f"缺少 PE 签名: {pe_path}")

    file_hdr_off = e_lfanew + 4
    machine, num_sections, time_date_stamp, _, _, size_opt_hdr, _ = struct.unpack_from(
        "<HHIIIHH", data, file_hdr_off
    )
    opt_off = file_hdr_off + 20
    if opt_off + size_opt_hdr > data_len:
        raise ValueError(f"OptionalHeader 越界: {pe_path}")

    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x20B:
        raise ValueError(f"仅支持 PE32+ (64位)，当前 Magic=0x{magic:x}: {pe_path}")

    size_of_image = struct.unpack_from("<I", data, opt_off + 56)[0]
    num_rva_and_sizes = struct.unpack_from("<I", data, opt_off + 108)[0]
    data_dirs_off = opt_off + 112

    sec_off = opt_off + size_opt_hdr
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        entry = sec_off + i * 40
        if entry + 40 > data_len:
            break
        vsize, va, raw_size, raw_ptr = struct.unpack_from("<IIII", data, entry + 8)
        sections.append((va, vsize, raw_ptr, raw_size))

    exports: list[str] = []
    if num_rva_and_sizes >= 1 and data_dirs_off + 8 <= data_len:
        exp_rva, exp_size = struct.unpack_from("<II", data, data_dirs_off)
        if exp_rva != 0 and exp_size >= 40:
            exp_off = _rva_to_offset(exp_rva, sections, data_len)
            if exp_off is not None and exp_off + 40 <= data_len:
                num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
                addr_names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
                names_off = _rva_to_offset(addr_names_rva, sections, data_len)
                if names_off is not None:
                    for i in range(min(num_names, 65536)):
                        if names_off + (i + 1) * 4 > data_len:
                            break
                        name_rva = struct.unpack_from("<I", data, names_off + i * 4)[0]
                        name_off = _rva_to_offset(name_rva, sections, data_len)
                        if name_off is not None:
                            exports.append(_read_cstr(data, name_off, 256))

    imports: list[str] = []
    if num_rva_and_sizes >= 2 and data_dirs_off + 16 <= data_len:
        imp_rva, imp_size = struct.unpack_from("<II", data, data_dirs_off + 8)
        if imp_rva != 0 and imp_size >= 20:
            imp_off = _rva_to_offset(imp_rva, sections, data_len)
            if imp_off is not None:
                idx = 0
                while imp_off + (idx + 1) * 20 <= data_len and idx < 4096:
                    orig_ft, _, _, name_rva, ft = struct.unpack_from(
                        "<IIIII", data, imp_off + idx * 20
                    )
                    if orig_ft == 0 and name_rva == 0 and ft == 0:
                        break
                    name_off = _rva_to_offset(name_rva, sections, data_len)
                    if name_off is not None:
                        dll_name = _read_cstr(data, name_off, 256)
                        if dll_name:
                            imports.append(dll_name)
                    idx += 1

    return {
        "machine": machine,
        "time_date_stamp": time_date_stamp,
        "size_of_image": size_of_image,
        "build_id": f"{time_date_stamp:08x}-{size_of_image:x}",
        "exports": exports,
        "imports": imports,
    }


def check_pe_compliance(
    dll_path: Path,
    *,
    is_host: bool = False,
    expect_version_proxy: bool = False,
    strict_imports: bool = True,
) -> list[str]:
    """检查 DLL 是否符合零额外运行时依赖与导出表契约。返回错误列表（空列表表示通过）。"""
    errors: list[str] = []
    info = inspect_pe(dll_path)
    exports_set = set(info["exports"])
    imports = info["imports"]

    bad_forbidden = [d for d in imports if d.lower() in FORBIDDEN_RUNTIME_DLLS]
    if bad_forbidden:
        errors.append(f"检测到禁止的非系统运行时 DLL 依赖: {', '.join(bad_forbidden)}")

    if strict_imports:
        non_sys = [d for d in imports if not _is_allowed_system_dll(d)]
        if non_sys:
            errors.append(f"检测到非 Windows 系统白名单 DLL 依赖: {', '.join(non_sys)}")

    if is_host:
        missing_host = [name for name in HOST_REQUIRED_EXPORTS if name not in exports_set]
        if missing_host:
            errors.append(f"宿主 DLL 缺少必选导出: {', '.join(missing_host)}")

        present_ver = [name for name in VERSION_DLL_EXPORTS if name in exports_set]
        if expect_version_proxy:
            missing_ver = [name for name in VERSION_DLL_EXPORTS if name not in exports_set]
            if missing_ver:
                errors.append(
                    f"version.dll 代理产物缺少 {len(missing_ver)} 个标准导出: {', '.join(missing_ver)}"
                )
        else:
            if present_ver:
                errors.append(
                    f"v3mod_framework.dll 严禁导出 version.dll 转发符号，但发现了: {', '.join(present_ver)}"
                )

    return errors


# ---------------------------------------------------------------------------
# 编译器探测与自举
# ---------------------------------------------------------------------------

class Toolchain:
    def __init__(
        self,
        kind: str,
        cc_cmd: list[str],
        cxx_cmd: list[str],
        env: dict[str, str],
        desc: str,
    ) -> None:
        self.kind = kind
        self.cc_cmd = cc_cmd
        self.cxx_cmd = cxx_cmd
        self.env = env
        self.desc = desc


def _build_env_with_pythonpath(py_zig_dir: Path) -> dict[str, str]:
    env = os.environ.copy()
    existing = env.get("PYTHONPATH", "")
    new_entry = str(py_zig_dir)
    if existing:
        parts = [p for p in existing.split(os.pathsep) if p]
        if new_entry not in parts:
            env["PYTHONPATH"] = os.pathsep.join([new_entry, *parts])
    else:
        env["PYTHONPATH"] = new_entry
    return env


def _probe_cmd(cmd: list[str], env: dict[str, str]) -> bool:
    try:
        proc = subprocess.run(
            cmd,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=20,
            check=False,
        )
        return proc.returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


def bootstrap_py_zig(repo_root: Path) -> bool:
    target_dir = repo_root / ".local" / "py_zig"
    target_dir.mkdir(parents=True, exist_ok=True)
    print(f"[信息] 正在安装便携 Zig Clang 到: {target_dir}")
    cmd = [sys.executable, "-m", "pip", "install", "--target", str(target_dir), "ziglang"]
    proc = subprocess.run(cmd, check=False)
    return proc.returncode == 0


def detect_toolchain(repo_root: Path, bootstrap_zig: bool = False) -> Toolchain:
    py_zig_dir = repo_root / ".local" / "py_zig"

    def _try_detect() -> Toolchain | None:
        # 1) 项目内置便携 Zig Clang (.local/py_zig)
        if py_zig_dir.exists():
            env = _build_env_with_pythonpath(py_zig_dir)
            test_cmd = [sys.executable, "-m", "ziglang", "cc", "--version"]
            if _probe_cmd(test_cmd, env):
                return Toolchain(
                    kind="py_zig",
                    cc_cmd=[sys.executable, "-m", "ziglang", "cc", "-target", "x86_64-windows-gnu"],
                    cxx_cmd=[sys.executable, "-m", "ziglang", "c++", "-target", "x86_64-windows-gnu"],
                    env=env,
                    desc=f"便携 Zig Clang ({py_zig_dir})",
                )

        # 2) 系统已安装的 ziglang Python 包
        env_sys = os.environ.copy()
        if _probe_cmd([sys.executable, "-m", "ziglang", "cc", "--version"], env_sys):
            return Toolchain(
                kind="py_zig_sys",
                cc_cmd=[sys.executable, "-m", "ziglang", "cc", "-target", "x86_64-windows-gnu"],
                cxx_cmd=[sys.executable, "-m", "ziglang", "c++", "-target", "x86_64-windows-gnu"],
                env=env_sys,
                desc="系统 Python ziglang",
            )

        # 3) 系统 PATH 上的 zig
        zig_exe = shutil.which("zig")
        if zig_exe:
            return Toolchain(
                kind="zig",
                cc_cmd=[zig_exe, "cc", "-target", "x86_64-windows-gnu"],
                cxx_cmd=[zig_exe, "c++", "-target", "x86_64-windows-gnu"],
                env=env_sys,
                desc=f"系统 Zig ({zig_exe})",
            )

        # 4) 系统 PATH 上的 clang / clang++
        clang_exe = shutil.which("clang")
        clangxx_exe = shutil.which("clang++") or clang_exe
        if clang_exe and clangxx_exe:
            return Toolchain(
                kind="clang",
                cc_cmd=[clang_exe, "-target", "x86_64-windows-gnu"],
                cxx_cmd=[clangxx_exe, "-target", "x86_64-windows-gnu"],
                env=env_sys,
                desc=f"系统 Clang ({clang_exe})",
            )
        return None

    found = _try_detect()
    if found is not None:
        return found

    if bootstrap_zig:
        if not bootstrap_py_zig(repo_root):
            raise RuntimeError("自动安装 ziglang 到 .local/py_zig 失败。")
        found = _try_detect()
        if found is not None:
            return found

    raise RuntimeError(
        "未找到可用的 C/C++ 编译器！请安装 zig / clang，或传入 --bootstrap-zig 自动下载便携 Zig 到 .local/py_zig。"
    )


def _run_compiler(cmd: list[str], env: dict[str, str], label: str) -> None:
    print(f"[编译] {label}")
    proc = subprocess.run(
        cmd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.stdout.strip():
        print(proc.stdout.strip())
    if proc.stderr.strip():
        print(proc.stderr.strip(), file=sys.stderr if proc.returncode != 0 else sys.stdout)
    if proc.returncode != 0:
        raise RuntimeError(f"编译失败 ({label})，退出码={proc.returncode}")


# ---------------------------------------------------------------------------
# 构建目标实现
# ---------------------------------------------------------------------------

def _cleanup_link_artifacts(out_dll: Path) -> None:
    """清理编译器在 .dll 同目录下顺带生成的链接副产物（.pdb/.ilk/.exp/.lib）。"""
    for ext in (".pdb", ".ilk", ".exp", ".lib"):
        sidecar = out_dll.with_suffix(ext)
        if sidecar.is_file():
            try:
                sidecar.unlink()
            except OSError:
                pass


def _collect_minhook_sources(repo_root: Path) -> list[Path]:
    mh_src = repo_root / "third_party" / "minhook" / "src"
    if not mh_src.exists():
        return []
    candidates = [
        mh_src / "buffer.c",
        mh_src / "hook.c",
        mh_src / "trampoline.c",
        mh_src / "hde" / "hde64.c",
    ]
    return [p for p in candidates if p.exists()]


def build_host(repo_root: Path, tc: Toolchain, werror: bool = False) -> bool:
    src_dir = repo_root / "src"
    if not src_dir.exists():
        print("[跳过] 未找到 src/ 目录，宿主核心尚未就绪。")
        return False

    host_sources = sorted(p for p in src_dir.rglob("*.c") if p.is_file())
    if not host_sources:
        print("[跳过] src/ 目录下没有 .c 源文件。")
        return False

    mh_sources = _collect_minhook_sources(repo_root)

    dist_dir = repo_root / "dist"
    dist_dir.mkdir(parents=True, exist_ok=True)
    obj_dir = repo_root / ".local" / "build_host"
    obj_dir.mkdir(parents=True, exist_ok=True)

    inc_flags = [
        "-I", str(repo_root / "include"),
        "-I", str(repo_root / "sdk"),
    ]
    mh_inc = repo_root / "third_party" / "minhook" / "include"
    if mh_inc.exists():
        inc_flags.extend(["-I", str(mh_inc)])

    # 先将第三方 MinHook 单独编译为 .o（关闭第三方历史告警），确保我们自己的 src/*.c 严格执行 -Werror！
    mh_objects: list[Path] = []
    for mh_src in mh_sources:
        mh_obj = obj_dir / f"mh_{mh_src.stem}.o"
        mh_cmd = [
            *tc.cc_cmd,
            "-std=c11",
            "-O2",
            "-w",
            "-DWIN32_LEAN_AND_MEAN",
            "-U_WIN32_WINNT",
            "-D_WIN32_WINNT=0x0A00",
            *inc_flags,
            "-c", str(mh_src),
            "-o", str(mh_obj),
        ]
        _run_compiler(mh_cmd, tc.env, f"MinHook {mh_src.name}")
        mh_objects.append(mh_obj)

    common_flags = [
        "-std=c11",
        "-fms-extensions",
        "-O2",
        "-Wall",
        "-Wextra",
        "-DWIN32_LEAN_AND_MEAN",
        "-U_WIN32_WINNT",
        "-D_WIN32_WINNT=0x0A00",
    ]
    if werror:
        common_flags.append("-Werror")

    def_files = sorted(src_dir.glob("*.def"))

    targets = [
        ("v3mod_framework.dll", "0", False),
        ("version.dll", "1", True),
    ]

    link_libs = [
        "-shared",
        "-luser32",
        "-lkernel32",
        "-ladvapi32",
        "-lshell32",
        "-lntdll",
        "-lpsapi",
        "-lole32",
    ]

    for dll_name, proxy_flag, expect_proxy in targets:
        out_dll = dist_dir / dll_name
        cmd = [
            *tc.cc_cmd,
            *common_flags,
            *inc_flags,
            f"-DV3MF_BUILD_VERSION_PROXY={proxy_flag}",
            "-DV3MF_BUILDING_HOST=1",
            "-o", str(out_dll),
            *[str(p) for p in host_sources],
            *[str(o) for o in mh_objects],
            *[str(d) for d in def_files],
            *link_libs,
        ]
        _run_compiler(cmd, tc.env, f"宿主 {dll_name} (PROXY={proxy_flag})")
        _cleanup_link_artifacts(out_dll)

        errors = check_pe_compliance(
            out_dll,
            is_host=True,
            expect_version_proxy=expect_proxy,
            strict_imports=True,
        )
        if errors:
            detail = "\n  - ".join(errors)
            raise RuntimeError(f"PE 合规检查失败 ({dll_name}):\n  - {detail}")

        info = inspect_pe(out_dll)
        print(
            f"[通过] {out_dll.name}: 导出 {len(info['exports'])} 项，"
            f"导入 DLL={', '.join(info['imports'])}，SHA256={_sha256_file(out_dll)[:16]}..."
        )

    return True


def _find_plugin_json(start_dir: Path) -> Path | None:
    for candidate in (start_dir / "plugin.json", start_dir / "native" / "plugin.json", start_dir.parent / "plugin.json"):
        if candidate.is_file():
            return candidate
    return None


def _update_plugin_json_sha256(plugin_json: Path, dll_path: Path) -> None:
    try:
        raw = json.loads(plugin_json.read_text(encoding="utf-8-sig"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"[警告] 读取 plugin.json 失败 ({plugin_json}): {exc}")
        return
    if not isinstance(raw, dict):
        return
    digest = _sha256_file(dll_path)
    raw["dll_sha256"] = digest
    plugin_json.write_text(json.dumps(raw, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"[更新] 已回写 {plugin_json.name} 的 dll_sha256 = {digest[:16]}...")


def _collect_plugin_sources(target: Path) -> tuple[Path, list[Path], Path | None]:
    """返回 (工作根目录, 源码列表, 可能的 plugin.json)。"""
    if target.is_file():
        if target.suffix.lower() not in (".c", ".cpp", ".cc", ".cxx"):
            raise ValueError(f"不支持的源码扩展名: {target}")
        pj = _find_plugin_json(target.parent)
        return target.parent, [target], pj

    if not target.is_dir():
        raise FileNotFoundError(f"找不到插件目录或源文件: {target}")

    native_dir = target / "native"
    search_root = native_dir if native_dir.is_dir() else target
    pj = _find_plugin_json(target)

    sources: list[Path] = []
    for ext in ("*.c", "*.cpp", "*.cc", "*.cxx"):
        for f in sorted(search_root.glob(ext)):
            if not f.is_file():
                continue
            low = f.name.lower()
            if low.startswith("test_") or low.endswith("_test.c") or low.endswith("_test.cpp"):
                continue
            sources.append(f)

    if not sources:
        raise FileNotFoundError(f"在 {search_root} 下未找到任何可编译的 .c / .cpp 插件源文件。")

    return target, sources, pj


def _resolve_plugin_output_path(root_dir: Path, sources: list[Path], pj: Path | None) -> Path:
    if pj is not None:
        try:
            meta = json.loads(pj.read_text(encoding="utf-8-sig"))
            dll_rel = meta.get("dll") if isinstance(meta, dict) else None
            if isinstance(dll_rel, str) and dll_rel.strip():
                if not _is_safe_rel_path(dll_rel.strip()) or not dll_rel.strip().lower().endswith(".dll"):
                    raise ValueError(f"plugin.json 中 dll 字段存在不安全路径: {dll_rel!r}")
                out_candidate = (pj.parent / dll_rel.strip()).resolve()
                if not out_candidate.is_relative_to(pj.parent.resolve()):
                    raise ValueError(f"plugin.json 中 dll 字段越界: {dll_rel!r}")
                return out_candidate
        except json.JSONDecodeError:
            pass

    src_parent = sources[0].parent
    if len(sources) == 1:
        stem = sources[0].stem
    else:
        stem = root_dir.name if root_dir.name else sources[0].stem
    return src_parent / f"{stem}.dll"


def _plugin_command(repo_root: Path, tc: Toolchain, sources: list[Path], output: Path,
                    *, debug: bool, werror: bool) -> list[str]:
    cpp = any(p.suffix.lower() in (".cpp", ".cc", ".cxx") for p in sources)
    flags = [*tc.cxx_cmd, "-std=c++20", "-fno-exceptions", "-fno-rtti"] if cpp else [
        *tc.cc_cmd, "-std=c11"]
    flags += ["-fms-extensions", "-Wall", "-Wextra", "-DWIN32_LEAN_AND_MEAN",
              "-U_WIN32_WINNT", "-D_WIN32_WINNT=0x0A00", "-I", str(repo_root / "include"),
              "-I", str(repo_root / "sdk"), "-I", str(sources[0].parent)]
    flags += ["-O0", "-g", "-gcodeview"] if debug else ["-O2", "-shared"]
    if werror:
        flags.append("-Werror")
    return [*flags, "-o", str(output), *map(str, sources), "-lkernel32", "-luser32"]


def test_plugin(repo_root: Path, tc: Toolchain, project: Path, *, run: bool,
                werror: bool, game_exe: Path | None = None) -> Path:
    """Link the author's tests and plugin sources, never load a downloaded DLL."""
    root, sources, _ = _collect_plugin_sources(project.resolve())
    tests = [p for p in sorted((root / "tests").glob("test_*"))
             if p.is_file() and p.suffix.lower() in (".c", ".cpp", ".cc", ".cxx")]
    if len(tests) != 1:
        raise ValueError("请指定工程根目录，并在 tests/ 中提供一个 test_*.c 或 test_*.cpp 测试入口")
    if game_exe and not game_exe.is_file():
        raise FileNotFoundError("未找到指定的离线游戏映像")
    debug = (root / ".local" / "debug").resolve()
    if not debug.is_relative_to(root):
        raise ValueError("调试输出目录超出工程范围")
    debug.mkdir(parents=True, exist_ok=True)
    exe = debug / "test_plugin.exe"
    cmd = _plugin_command(repo_root, tc, sources + tests, exe, debug=True, werror=werror)
    _run_compiler(cmd, tc.env, "插件离线调试程序")
    print(f"[调试] {exe}")
    if run:
        env = tc.env.copy()
        env.pop("V3MF_TEST_EXE", None)
        if game_exe:
            env["V3MF_TEST_EXE"] = str(game_exe.resolve())
        proc = subprocess.run([str(exe)], cwd=root, env=env, timeout=45, check=False)
        if proc.returncode:
            raise RuntimeError(f"插件离线测试失败，退出码 0x{proc.returncode & 0xffffffff:08x}")
    return exe


def check_project(project: Path) -> dict[str, Any]:
    """Static checks only. Read the DLL with the same parser used for discovery."""
    if __package__:
        from . import v3mf_manager as mgr
    else:
        import v3mf_manager as mgr

    errors: list[str] = []
    report: dict[str, Any] = {"ok": False, "mode": "static", "errors": errors}
    try:
        root = project.resolve()
        native = root / "native" if (root / "native").is_dir() else root
        manifest = native / "plugin.json"
        if not manifest.is_file() or not manifest.resolve().is_relative_to(root):
            raise ValueError("未找到工程内的 plugin.json")
        meta = json.loads(manifest.read_text(encoding="utf-8-sig"))
        if not isinstance(meta, dict):
            raise ValueError("plugin.json 须为 JSON 对象")
        filename = meta.get("dll")
        if (not isinstance(filename, str) or not _is_safe_rel_path(filename) or
                Path(filename).name != filename or not filename.lower().endswith(".dll")):
            raise ValueError("dll 必须是同目录中的 DLL 文件名")
        dll = (native / filename).resolve()
        if dll.parent != native.resolve() or not dll.is_file():
            raise ValueError("找不到同目录的目标 DLL，请先编译")
        errors.extend(check_pe_compliance(dll, is_host=False, strict_imports=True))
        info = mgr.parse_pe_summary(dll, plugin=True)
        pe = info.get("manifest") or {}
        if "v3mf_plugin_load" not in info["exports"]:
            errors.append("缺少 v3mf_plugin_load")
        if int(pe.get("struct_size") or 0) < mgr.HOST_MANIFEST_SIZE:
            errors.append("缺少完整的 v3mf_plugin_manifest")
        if int(pe.get("min_api_version") or 0) > mgr.HOST_API_VERSION:
            errors.append("min_api_version 高于当前 SDK")
        if "min_api_version" in meta and meta["min_api_version"] != pe.get("min_api_version"):
            errors.append("min_api_version 与 DLL 导出清单不一致")
        if "require_build" in meta and meta["require_build"] != bool((pe.get("flags") or 0) & mgr.V3MF_FLAG_REQUIRE_BUILD):
            errors.append("require_build 与 DLL 导出清单不一致")
        if "game_builds" in meta:
            builds = meta["game_builds"]
            if isinstance(builds, str):
                builds = mgr._split_deps(builds)
            if (not isinstance(builds, list) or not all(isinstance(b, str) for b in builds)
                    or sorted(builds) != sorted(mgr._split_deps(pe.get("game_builds") or "*"))):
                errors.append("game_builds 与 DLL 导出清单不一致")
        for field in ("id", "version"):
            if field in meta and meta[field] != pe.get(field):
                errors.append(f"{field} 与 DLL 导出清单不一致")
        if not pe.get("id") or not pe.get("version"):
            errors.append("导出清单缺少插件 ID 或版本")
        if not isinstance(meta.get("dll_sha256"), str) or meta["dll_sha256"].lower() != info["sha256"]:
            errors.append("dll_sha256 缺失或与 DLL 不一致")
        requested = mgr._cap_mask(pe.get("capabilities") or "", declaration=True)
        if requested != mgr._cap_mask(meta.get("capabilities", []), declaration=True):
            errors.append("capabilities 与 DLL 导出清单不一致")
        deps = meta.get("dependencies", [])
        if not isinstance(deps, (str, list)) or (isinstance(deps, list) and
                any(not isinstance(item, str) or not item for item in deps)):
            raise ValueError("dependencies 须为字符串或非空名称组成的数组")
        dependencies = sorted({x.lower() for x in mgr._split_deps(pe.get("dependencies")) + mgr._split_deps(deps)})
        if len(dependencies) > 16 or (pe.get("id") or "").lower() in dependencies:
            errors.append("依赖项超过 16 个或存在自依赖")
        report.update(id=pe.get("id"), version=pe.get("version"), dll=filename, sha256=info["sha256"],
                      game_builds=pe.get("game_builds") or "*", dependencies=dependencies,
                      capabilities=mgr._cap_names(requested), ok=not errors)
    except (OSError, ValueError, struct.error) as exc:
        errors.append(str(exc))
    return report


def compile_plugin_target(
    repo_root: Path,
    tc: Toolchain,
    target_path: Path,
    *,
    werror: bool = False,
    strict_imports: bool = True,
    update_manifest: bool = True,
) -> Path:
    root_dir, sources, pj = _collect_plugin_sources(target_path.resolve())
    out_dll = _resolve_plugin_output_path(root_dir, sources, pj)
    out_dll.parent.mkdir(parents=True, exist_ok=True)

    # Keep linker sidecars away from existing files in the plugin directory.
    with TemporaryDirectory(dir=out_dll.parent) as tmp:
        built = Path(tmp) / out_dll.name
        cmd = _plugin_command(repo_root, tc, sources, built, debug=False, werror=werror)
        _run_compiler(cmd, tc.env, f"插件 {out_dll.name}")
        errors = check_pe_compliance(built, is_host=False, strict_imports=strict_imports)
        if errors:
            detail = "\n  - ".join(errors)
            raise RuntimeError(f"插件 PE 合规检查失败 ({out_dll.name}):\n  - {detail}")
        built.replace(out_dll)

    info = inspect_pe(out_dll)
    print(
        f"[通过] {out_dll}: 导入 DLL={', '.join(info['imports'])}，"
        f"导出={', '.join(info['exports'][:8])}"
    )

    if pj is not None and update_manifest:
        _update_plugin_json_sha256(pj, out_dll)

    return out_dll


def build_examples(
    repo_root: Path,
    tc: Toolchain,
    werror: bool = False,
    update_manifest: bool = True,
) -> int:
    examples_dir = repo_root / "examples"
    if not examples_dir.exists():
        print("[跳过] 未找到 examples/ 目录，示例尚未就绪。")
        return 0

    built = 0
    for child in sorted(examples_dir.iterdir()):
        if not child.is_dir():
            continue
        try:
            _collect_plugin_sources(child)
        except FileNotFoundError:
            continue
        compile_plugin_target(
            repo_root,
            tc,
            child,
            werror=werror,
            strict_imports=True,
            update_manifest=update_manifest,
        )
        built += 1

    if built == 0:
        print("[跳过] examples/ 下没有发现可编译的示例目录。")
    else:
        print(f"[完成] 共编译并通过检查 {built} 个示例插件。")
    return built


def run_tests(repo_root: Path, tc: Toolchain, werror: bool = False) -> bool:
    tests_dir = repo_root / "tests"
    if not tests_dir.exists():
        print("[跳过] 未找到 tests/ 目录，测试套件尚未就绪。")
        return False

    build_dir = repo_root / ".local" / "build_tests"
    build_dir.mkdir(parents=True, exist_ok=True)

    inc_flags = [
        "-I", str(repo_root / "include"),
        "-I", str(repo_root / "sdk"),
    ]
    mh_inc = repo_root / "third_party" / "minhook" / "include"
    if mh_inc.exists():
        inc_flags.extend(["-I", str(mh_inc)])

    c_tests = sorted(p for p in tests_dir.glob("test_*.c") if p.is_file())
    ran_any = False

    for test_src in c_tests:
        out_exe = build_dir / f"{test_src.stem}.exe"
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
            *inc_flags,
            "-o", str(out_exe),
            str(test_src),
            "-lkernel32",
            "-luser32",
            "-ladvapi32",
            "-lshell32",
        ]
        if werror:
            cmd.append("-Werror")
        _run_compiler(cmd, tc.env, f"测试 {test_src.name}")

        print(f"[运行] {out_exe.name}")
        proc = subprocess.run([str(out_exe)], cwd=str(repo_root), env=tc.env, check=False)
        if proc.returncode != 0:
            raise RuntimeError(f"原生测试失败: {test_src.name} (退出码={proc.returncode})")
        print(f"[通过] {test_src.name}")
        ran_any = True

    py_test = tests_dir / "test_manager_py.py"
    if py_test.is_file():
        print(f"[运行] {py_test.name}")
        proc = subprocess.run([sys.executable, str(py_test)], cwd=str(repo_root), check=False)
        if proc.returncode != 0:
            raise RuntimeError(f"Python 单元测试失败: {py_test.name} (退出码={proc.returncode})")
        print(f"[通过] {py_test.name}")
        ran_any = True

    if not ran_any:
        print("[跳过] tests/ 下未找到可执行的 test_*.c 或 test_manager_py.py。")
    return ran_any


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="v3mf_build.py",
        description="V3ModFramework 一键免 VS 编译工具与 PE 合规静态门禁",
    )
    parser.add_argument("--all", action="store_true", help="依次编译宿主、示例并运行测试")
    parser.add_argument("--host", action="store_true", help="仅编译 dist/v3mod_framework.dll 与 dist/version.dll")
    parser.add_argument("--examples", action="store_true", help="编译 examples/ 下所有示例 DLL")
    parser.add_argument("--plugin", type=str, default=None, help="编译指定插件目录或源文件，并更新 plugin.json SHA-256")
    parser.add_argument("--tests", action="store_true", help="编译并运行 tests/test_*.c 与 tests/test_manager_py.py")
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument("--check-project", type=Path, help="静态核对 plugin.json 和 DLL，输出 JSON，不执行插件")
    actions.add_argument("--test-plugin", type=Path, help="编译并运行可信工程的离线测试入口")
    actions.add_argument("--prepare-debug", type=Path, help="仅编译离线调试程序和符号")
    parser.add_argument("--game-exe", type=Path, help="配合 --test-plugin 只读映射游戏文件")
    parser.add_argument("--check-pe", type=str, default=None, help="仅对指定 DLL 执行 PE 导入/导出合规检查")
    parser.add_argument("--check-cli", action="store_true", help="仅检测工具链与环境就绪状态")
    parser.add_argument("--werror", action="store_true", help="将编译警告视为错误 (-Werror)")
    parser.add_argument("--no-update-manifest", action="store_true", help="编译插件/示例时不回写 plugin.json 的 dll_sha256")
    parser.add_argument("--bootstrap-zig", action="store_true", help="若未找到编译器，自动安装 ziglang 到 .local/py_zig")
    args = parser.parse_args(argv)

    repo_root = _repo_root()

    if args.game_exe and not args.test_plugin:
        parser.error("--game-exe 需要 --test-plugin")
    if args.check_project and any([args.all, args.plugin, args.check_cli, args.check_pe,
                                   args.host, args.examples, args.tests]):
        parser.error("--check-project 为只读检查，请与编译和其他操作分开执行")
    if args.check_project:
        report = check_project(args.check_project)
        print(json.dumps(report, ensure_ascii=False, indent=2))
        return 0 if report["ok"] else 1

    if args.check_pe:
        target = Path(args.check_pe).resolve()
        info = inspect_pe(target)
        errs = check_pe_compliance(target, is_host=False, strict_imports=True)
        print(json.dumps({
            "path": str(target),
            "build_id": info["build_id"],
            "exports": info["exports"],
            "imports": info["imports"],
            "errors": errs,
        }, ensure_ascii=False, indent=2))
        return 1 if errs else 0

    try:
        tc = detect_toolchain(repo_root, bootstrap_zig=args.bootstrap_zig)
    except Exception as exc:
        print(f"[错误] {exc}", file=sys.stderr)
        return 1

    print(f"[工具链] {tc.desc}")

    if args.check_cli:
        print(json.dumps({
            "ok": True,
            "toolchain": tc.kind,
            "desc": tc.desc,
            "repo_root": str(repo_root),
            "has_src": (repo_root / "src").is_dir(),
            "has_examples": (repo_root / "examples").is_dir(),
            "has_tests": (repo_root / "tests").is_dir(),
        }, ensure_ascii=False, indent=2))
        return 0

    if not any([args.all, args.host, args.examples, args.plugin, args.tests, args.test_plugin, args.prepare_debug]):
        parser.print_help()
        return 0

    try:
        update_manifest = not args.no_update_manifest
        if args.plugin:
            compile_plugin_target(
                repo_root,
                tc,
                Path(args.plugin),
                werror=args.werror,
                update_manifest=update_manifest,
            )
        if args.test_plugin or args.prepare_debug:
            test_plugin(repo_root, tc, args.test_plugin or args.prepare_debug, run=bool(args.test_plugin),
                        werror=args.werror, game_exe=args.game_exe)
        if args.all or args.host:
            build_host(repo_root, tc, werror=args.werror)
        if args.all or args.examples:
            build_examples(repo_root, tc, werror=args.werror, update_manifest=update_manifest)
        if args.all or args.tests:
            run_tests(repo_root, tc, werror=args.werror)
    except Exception as exc:
        print(f"[错误] {exc}", file=sys.stderr)
        return 1

    print("[完成] 所有请求的构建/检查任务已结束。")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
