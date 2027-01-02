#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
V3ModFramework (V3MF) 图形界面 / CLI 全功能管理器与 DLL Mod 脚手架工具。

零第三方 pip 依赖：
- 无参数运行：启动全中文 Tkinter/ttk 图形管理器
- 带子命令运行：作为无头 CLI 执行（status / install / uninstall / migrate / list-mods / list-plugins / toggle-plugin / new-mod / inject）

严格红线：
- 打开 launcher-v2.sqlite 强制只读 URI (`?mode=ro`)，失败回退临时副本，绝不在用户目录产生写锁。
- 检测到内置宿主 V3Performance/V3ModFramework.dll 时，无论安装模式为何一律禁止写入第二宿主 v3mod_framework.dll；旧版 V3Performance 自动使用链式共存，绝不覆盖原有 binaries/version.dll 或 V3Performance 文件。
- 远程注入器动态定位 LoadLibraryW 所属真实模块（kernel32.dll / kernelbase.dll），
  使用 CreateToolhelp32Snapshot 校验 64 位模块基址，并在超时时严禁 VirtualFreeEx。
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import hashlib
from fnmatch import fnmatchcase
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import stat
import struct
import subprocess
import sys
import tempfile
from typing import Any

if sys.platform == "win32":
    import winreg


FRAMEWORK_DLL_NAME = "v3mod_framework.dll"
VERSION_PROXY_NAME = "version.dll"
VERSION_ORIG_NAME = "version_orig.dll"
RECEIPT_FILE = "install_receipt.json"
HOST_API_VERSION = 2
HOST_MANIFEST_SIZE = 72  # sizeof(V3MF_PluginManifest) on x64, checked in pe_inspect.c
V3MF_FLAG_REQUIRE_BUILD = 1
V3MF_FLAG_EARLY_INIT = 1 << 2
BUNDLED_PLUGIN_IDS = ("v3_scheduler", "v3_memory", "v3_simulation", "v3_rendering", "v3_diagnostics")
# Exact 14 reserved DLL filenames (case-insensitive) synchronized across
# version_chain.hpp, deploy.ps1, updater.cpp, v3_migrate.py, rehearse_upgrade.py,
# install_runtime.ps1, and v3mf_manager.py.
RESERVED_CHAIN_NAMES: frozenset[str] = frozenset({
    "version.dll",
    "v3performance.dll",
    "v3scheduler.dll",
    "v3taskqueue.dll",
    "v3memory.dll",
    "v3modframework.dll",
    "v3mod_framework.dll",
    "v3performanceloader.dll",
    "v3_scheduler.dll",
    "v3_memory.dll",
    "v3_simulation.dll",
    "v3_rendering.dll",
    "v3_diagnostics.dll",
    "steam_api64.dll",
})
FOREIGN_PROXY_NAMES = (
    "dinput8.dll",
    "dxgi.dll",
    "winmm.dll",
    "d3d11.dll",
    "dbghelp.dll",
    "dsound.dll",
    "winhttp.dll",
)
DEFAULT_STEAM_GAME_DIR = Path(r"D:\SteamLibrary\steamapps\common\Victoria 3")
MOD_ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{1,63}$")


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


def is_safe_rel_path(rel_path: str) -> bool:
    """严格拒绝绝对路径、盘符、控制字符、通配符与 `.` / `..` 路径穿越。"""
    if not rel_path or rel_path.startswith(("/", "\\")):
        return False
    for ch in rel_path:
        if ord(ch) < 0x20 or ch in ':*?"<>|':
            return False
    for seg in re.split(r"[\\/]+", rel_path):
        if seg in (".", ".."):
            return False
    return True


def _utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


# ---------------------------------------------------------------------------
# PE64 静态解析（Build ID / 导出符号 / v3mf_plugin_manifest）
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


def _va_to_offset(va_abs: int, image_base: int, sections: list[tuple[int, int, int, int]], data_len: int) -> int | None:
    if va_abs == 0 or va_abs < image_base:
        return None
    rva = va_abs - image_base
    if rva >= 0x40000000:
        return None
    return _rva_to_offset(rva, sections, data_len)


def _read_cstr(data: bytes, offset: int | None, max_len: int = 512) -> str | None:
    if offset is None or offset < 0 or offset >= len(data):
        return None
    end = data.find(b"\x00", offset, min(len(data), offset + max_len))
    if end == -1:
        end = min(len(data), offset + max_len)
    return data[offset:end].decode("utf-8", errors="replace")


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
BASE_ALLOWED_SYSTEM_DLLS: frozenset[str] = frozenset({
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


CAPABILITY_SYSTEM_DLLS = {
    "gfx": frozenset({"d3d11.dll", "dxgi.dll", "d3dcompiler_47.dll", "dwmapi.dll"}),
}


def _is_allowed_system_dll(name: str) -> bool:
    low = name.strip().lower()
    if low in FORBIDDEN_RUNTIME_DLLS:
        return False
    if low in BASE_ALLOWED_SYSTEM_DLLS:
        return True
    if low.startswith("api-ms-win-crt-") and low.endswith(".dll"):
        return True
    if low.startswith("api-ms-win-core-") and low.endswith(".dll"):
        return True
    if low.startswith("ext-ms-win-") and low.endswith(".dll"):
        return True
    return False


def check_imports(info: dict[str, Any], meta: dict[str, Any] | None, *, strict: bool = True) -> list[str]:
    """The host and a bare DLL have no author-supplied graphics grants."""
    errors = []
    extra: set[str] = set()
    if isinstance(meta, dict) and "v3mf_plugin_load" in info["exports"]:
        try:
            native = _cap_names(_cap_mask((info.get("manifest") or {}).get("capabilities") or "", declaration=True))
            file = _cap_names(_cap_mask(meta.get("capabilities", ""), declaration=True))
            for cap, libs in CAPABILITY_SYSTEM_DLLS.items():
                if (cap in native) != (cap in file):
                    errors.append(f"{cap} 需要 DLL 和 plugin.json 同时声明")
                elif cap in native:
                    extra.update(libs)
        except ValueError as exc:
            errors.append(str(exc))
    for name in info["imports"]:
        low = name.lower()
        if low in FORBIDDEN_RUNTIME_DLLS:
            errors.append(f"禁止的动态运行库 {name}")
        elif any(low in libs for libs in CAPABILITY_SYSTEM_DLLS.values()) and low not in extra:
            errors.append(f"未同时声明 gfx 的图形导入 {name}")
        elif strict and low not in extra and not _is_allowed_system_dll(name):
            errors.append(f"不在系统白名单内的 DLL {name}")
    return errors


def is_bundled_manifest(pe: dict[str, Any], plugin_id: str) -> bool:
    """The release builder and the manager enforce the host's exact manifest contract."""
    required = dict(id=plugin_id, version="1.0.0", author="V3Performance", game_builds="*",
                    flags=V3MF_FLAG_EARLY_INIT, min_api_version=2, struct_size=HOST_MANIFEST_SIZE)
    raw_caps = pe.get("capabilities")
    if raw_caps is None or raw_caps == "":
        caps_ok = True
    elif isinstance(raw_caps, str):
        caps_ok = raw_caps == "config"
    elif isinstance(raw_caps, list):
        caps_ok = raw_caps in ([], ["config"])
    else:
        caps_ok = False
    return (plugin_id in BUNDLED_PLUGIN_IDS and all(pe.get(key) == value for key, value in required.items())
            and not pe.get("dependencies") and caps_ok)


def _parse_bundle_table(data: bytes, offset: int | None) -> dict[str, tuple[str, str]]:
    """Read only the fixed-size data export. An invalid table grants nothing."""
    if offset is None or not data.startswith(b"V3MF_BUNDLE_V1\n", offset):
        return {}
    offset += len(b"V3MF_BUNDLE_V1\n")
    table = {}
    for name in BUNDLED_PLUGIN_IDS:
        row = re.compile(name.encode() + rb"\t([0-9a-f]{64})\t([0-9a-f]{64})\n").match(data, offset)
        if not row:
            return {}
        table[name] = row[1].decode(), row[2].decode()
        offset = row.end()
    return table if data.startswith(b"V3MF_BUNDLE_END\n\0", offset) else {}


def parse_pe_summary(pe_path: Path, *, plugin: bool = False) -> dict[str, Any]:
    """解析 PE64 的 Build ID、导出列表与可选的 v3mf_plugin_manifest。"""
    if plugin and pe_path.stat().st_size > 128 * 1024 * 1024:
        raise ValueError("DLL 超出宿主大小上限")
    data = pe_path.read_bytes()
    data_len = len(data)
    if data_len < 0x100 or data[0:2] != b"MZ":
        raise ValueError(f"不是有效的 PE 文件: {pe_path}")

    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew < 0x40 or e_lfanew + 24 > data_len or data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        raise ValueError(f"无效 PE 头: {pe_path}")

    file_hdr_off = e_lfanew + 4
    machine, num_sections, time_date_stamp, _, _, size_opt_hdr, flags = struct.unpack_from(
        "<HHIIIHH", data, file_hdr_off
    )
    if plugin and (machine != 0x8664 or not flags & 0x2000 or not 1 <= num_sections <= 96):
        raise ValueError("无效的 Windows x64 DLL")
    opt_off = file_hdr_off + 20
    if opt_off + size_opt_hdr > data_len:
        raise ValueError(f"OptionalHeader 越界: {pe_path}")

    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x20B:
        raise ValueError(f"仅支持 64 位 PE32+: {pe_path}")

    image_base = struct.unpack_from("<Q", data, opt_off + 24)[0]
    size_of_image = struct.unpack_from("<I", data, opt_off + 56)[0]
    num_rva_and_sizes = struct.unpack_from("<I", data, opt_off + 108)[0]
    data_dirs_off = opt_off + 112

    sec_off = opt_off + size_opt_hdr
    if plugin and sec_off + num_sections * 40 > data_len:
        raise ValueError("PE 节表被截断")
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        entry = sec_off + i * 40
        if entry + 40 > data_len:
            break
        vsize, va, raw_size, raw_ptr = struct.unpack_from("<IIII", data, entry + 8)
        sections.append((va, vsize, raw_ptr, raw_size))

    imports: list[str] = []
    if num_rva_and_sizes >= 2 and data_dirs_off + 16 <= sec_off:
        rva, size = struct.unpack_from("<II", data, data_dirs_off + 8)
        if rva:
            start = _rva_to_offset(rva, sections, data_len)
            if start is None or size < 20:
                raise ValueError("无效 PE 导入表")
            for index in range(min(size // 20, 4096)):
                off = start + index * 20
                if off + 20 > data_len:
                    raise ValueError("PE 导入表被截断")
                fields = struct.unpack_from("<IIIII", data, off)
                if not any(fields):
                    break
                dll = _read_cstr(data, _rva_to_offset(fields[3], sections, data_len), 256)
                if not dll:
                    raise ValueError("无效的 PE 导入名称")
                imports.append(dll)
            else:
                raise ValueError("PE 导入表缺少结束项")

    exports: dict[str, int] = {}
    if num_rva_and_sizes >= 1 and data_dirs_off + 8 <= data_len:
        exp_rva, exp_size = struct.unpack_from("<II", data, data_dirs_off)
        if exp_rva != 0 and exp_size >= 40:
            exp_off = _rva_to_offset(exp_rva, sections, data_len)
            if exp_off is not None and exp_off + 40 <= data_len:
                num_funcs = struct.unpack_from("<I", data, exp_off + 20)[0]
                num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
                addr_funcs_rva = struct.unpack_from("<I", data, exp_off + 28)[0]
                addr_names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
                addr_ords_rva = struct.unpack_from("<I", data, exp_off + 36)[0]

                funcs_off = _rva_to_offset(addr_funcs_rva, sections, data_len)
                names_off = _rva_to_offset(addr_names_rva, sections, data_len)
                ords_off = _rva_to_offset(addr_ords_rva, sections, data_len)
                if funcs_off is not None and names_off is not None and ords_off is not None:
                    for i in range(min(num_names, 65536)):
                        if names_off + (i + 1) * 4 > data_len or ords_off + (i + 1) * 2 > data_len:
                            break
                        name_rva = struct.unpack_from("<I", data, names_off + i * 4)[0]
                        ord_idx = struct.unpack_from("<H", data, ords_off + i * 2)[0]
                        if ord_idx >= num_funcs or funcs_off + (ord_idx + 1) * 4 > data_len:
                            continue
                        sym_rva = struct.unpack_from("<I", data, funcs_off + ord_idx * 4)[0]
                        name = _read_cstr(data, _rva_to_offset(name_rva, sections, data_len), 256)
                        if name:
                            if (plugin and name in ("v3mf_plugin_load", "V3NL_PluginInit", "v3mf_plugin_manifest")
                                    and exp_rva <= sym_rva < exp_rva + exp_size):
                                raise ValueError(f"宿主拒绝转发导出 {name}")
                            exports[name] = sym_rva

    bundle = None
    if not plugin and "v3mf_bundled_plugins_v1" in exports:
        sym = exports["v3mf_bundled_plugins_v1"]
        bundle = {}
        if machine == 0x8664 and flags & 0x2000 and not exp_rva <= sym < exp_rva + exp_size:
            bundle = _parse_bundle_table(data, _rva_to_offset(sym, sections, data_len))
    manifest: dict[str, Any] | None = None
    if "v3mf_plugin_manifest" in exports:
        m_off = _rva_to_offset(exports["v3mf_plugin_manifest"], sections, data_len)
        if m_off is not None and m_off + 48 <= data_len:
            (
                struct_size,
                flags,
                min_api,
                _reserved,
                id_va,
                ver_va,
                author_va,
                desc_va,
            ) = struct.unpack_from("<IIIIQQQQ", data, m_off)
            if struct_size >= 48:
                builds_va = (
                    struct.unpack_from("<Q", data, m_off + 48)[0]
                    if struct_size >= 56 and m_off + 56 <= data_len
                    else 0
                )
                deps_va = (
                    struct.unpack_from("<Q", data, m_off + 56)[0]
                    if struct_size >= 64 and m_off + 64 <= data_len
                    else 0
                )
                caps_va = (
                    struct.unpack_from("<Q", data, m_off + 64)[0]
                    if struct_size >= 72 and m_off + 72 <= data_len
                    else 0
                )

                def field(va: int, size: int) -> str | None:
                    if not va:
                        return None
                    offset = _va_to_offset(va, image_base, sections, data_len)
                    if offset is None or va - image_base >= size_of_image:
                        raise ValueError("清单字符串指针越界")
                    end = data.find(b"\x00", offset, offset + 512)
                    if end == -1:
                        raise ValueError("清单字符串被截断")
                    return data[offset:min(end, offset + size - 1)].decode("utf-8", errors="replace")

                manifest = {
                    "struct_size": struct_size,
                    "flags": flags,
                    "min_api_version": min_api,
                    "id": field(id_va, 128),
                    "version": field(ver_va, 64),
                    "author": field(author_va, 128),
                    "description": field(desc_va, 256),
                    "game_builds": field(builds_va, 512),
                    "dependencies": field(deps_va, 512),
                    "capabilities": field(caps_va, 256),
                }
        if plugin and not manifest:
            raise ValueError("无效的 v3mf_plugin_manifest")

    return {
        "sha256": hashlib.sha256(data).hexdigest() if plugin else None,
        "time_date_stamp": time_date_stamp,
        "size_of_image": size_of_image,
        "build_id": f"{time_date_stamp:08x}-{size_of_image:x}",
        "machine": machine,
        "imports": imports,
        "exports": list(exports.keys()),
        "manifest": manifest,
        "bundle": bundle,
    }


def parse_pe_build_id_fast(exe_path: Path) -> str | None:
    """只读文件头提取 PE Build ID，避免把上百 MB 游戏 exe 全部读入内存。"""
    try:
        with exe_path.open("rb") as f:
            dos = f.read(0x40)
            if len(dos) < 0x40 or dos[0:2] != b"MZ":
                return None
            e_lfanew = struct.unpack_from("<I", dos, 0x3C)[0]
            f.seek(e_lfanew)
            pe_hdr = f.read(24 + 64)
            if len(pe_hdr) < 24 + 60 or pe_hdr[0:4] != b"PE\x00\x00":
                return None
            time_date_stamp = struct.unpack_from("<I", pe_hdr, 8)[0]
            magic = struct.unpack_from("<H", pe_hdr, 24)[0]
            if magic != 0x20B:
                return None
            size_of_image = struct.unpack_from("<I", pe_hdr, 24 + 56)[0]
            return f"{time_date_stamp:08x}-{size_of_image:x}"
    except OSError:
        return None


# ---------------------------------------------------------------------------
# 游戏目录与用户目录探测
# ---------------------------------------------------------------------------

def _parse_steam_library_folders(vdf_path: Path) -> list[Path]:
    paths: list[Path] = []
    try:
        text = vdf_path.read_text(encoding="utf-8", errors="ignore")
    except OSError:
        return paths
    for match in re.finditer(r'"path"\s+"([^"]+)"', text):
        raw = match.group(1).replace("\\\\", "\\")
        p = Path(raw)
        if p.is_dir():
            paths.append(p)
    return paths


def find_game_dir(override: str | None = None) -> Path | None:
    if override:
        return Path(override)
    candidates: list[Path] = []
    env_dir = os.environ.get("VIC3_DIR")
    if env_dir:
        candidates.append(Path(env_dir))
    candidates.append(DEFAULT_STEAM_GAME_DIR)

    if sys.platform == "win32":
        steam_roots: list[Path] = []
        for root_key, sub_key, val_name in (
            (winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Valve\Steam", "InstallPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Valve\Steam", "InstallPath"),
        ):
            try:
                with winreg.OpenKey(root_key, sub_key) as key:
                    val, _ = winreg.QueryValueEx(key, val_name)
                    if isinstance(val, str) and val:
                        steam_roots.append(Path(val))
            except OSError:
                continue

        for steam_root in steam_roots:
            candidates.append(steam_root / "steamapps" / "common" / "Victoria 3")
            vdf = steam_root / "steamapps" / "libraryfolders.vdf"
            if vdf.is_file():
                for lib in _parse_steam_library_folders(vdf):
                    candidates.append(lib / "steamapps" / "common" / "Victoria 3")

    seen: set[str] = set()
    for c in candidates:
        key = str(c).lower()
        if key in seen:
            continue
        seen.add(key)
        if (c / "binaries" / "victoria3.exe").is_file():
            return c
    return None


def find_user_dir(override: str | None = None) -> Path:
    if override:
        return Path(override)
    env_dir = os.environ.get("V3MF_USER_DIR") or os.environ.get("VIC3_USER_DIR")
    if env_dir:
        return Path(env_dir)
    return Path.home() / "Documents" / "Paradox Interactive" / "Victoria 3"


def _framework_dir(game_dir: Path) -> Path:
    override = os.environ.get("V3MF_FRAMEWORK_DIR")
    if override:
        return Path(override)
    legacy = game_dir / "binaries" / "V3ModFramework"
    core = game_dir / "binaries" / "V3Performance"
    # Keep existing grants, quarantine and config together. Never migrate on read.
    try:
        legacy.lstat()
    except FileNotFoundError:
        if (core / "V3ModFramework.dll").is_file():
            return core
    except OSError:
        pass  # The old path may exist but be inaccessible.
    return legacy


def _game_version(game_dir: Path) -> str:
    for folder in (game_dir, game_dir / "game", game_dir / "binaries"):
        try:
            with (folder / "caligula_branch.txt").open(encoding="utf-8", errors="replace") as f:
                return f.readline(4096).rstrip("\r\n \t")[:127]
        except OSError:
            continue
    return "unknown"


def _read_first_chain_line(path: Path) -> str:
    """Read the first non-empty, non-comment UTF-8 line from chain_dll.txt."""
    with path.open("rb") as stream:
        raw = stream.read(4097)
    if len(raw) > 4096 or b"\0" in raw:
        raise ValueError("invalid chain_dll.txt")
    for line in raw.removeprefix(b"\xef\xbb\xbf").split(b"\n"):
        line = line.removesuffix(b"\r").strip(b" \t")
        if not line or line.startswith(b"#"):
            continue
        return line.decode("utf-8")
    return ""


def _chain_partner(path: Path) -> str:
    """Match version_chain.hpp: one safe non-reserved DLL basename on the first non-comment line."""
    name = _read_first_chain_line(path)
    if not name:
        return ""
    if (not is_safe_rel_path(name) or "/" in name or "\\" in name or ".." in name or
            len(name.encode("utf-16-le")) > 256 or len(name) <= 4 or
            not name.lower().endswith(".dll") or name.lower() in RESERVED_CHAIN_NAMES):
        raise ValueError("invalid partner filename")
    return name


def detect_v3performance(game_dir: Path) -> dict[str, Any]:
    binaries = game_dir / "binaries"
    v3p_dir = binaries / "V3Performance"
    has_dll = (v3p_dir / "V3Performance.dll").is_file()
    has_play = (v3p_dir / "Play.exe").is_file()
    chain_txt = v3p_dir / "chain_dll.txt"
    chain_val = ""
    invalid_chain = False
    legacy_chain_host = False
    try:
        chain_val = _chain_partner(chain_txt)
    except FileNotFoundError:
        pass
    except (OSError, ValueError):
        invalid_chain = True
        try:
            legacy_chain_host = _read_first_chain_line(chain_txt).lower() == FRAMEWORK_DLL_NAME
        except (OSError, ValueError):
            legacy_chain_host = False
    return {
        "installed": has_dll or has_play or (v3p_dir / "V3TaskQueue.dll").is_file(),
        "bundled": (v3p_dir / "V3ModFramework.dll").is_file(),
        "dir": str(v3p_dir),
        "has_v3p_dll": has_dll,
        "has_play_exe": has_play,
        "chain_dll_txt": chain_val,
        "invalid_chain": invalid_chain,
        "legacy_chain_host": legacy_chain_host,
        "chain_dll_txt_exists": chain_txt.is_file(),
    }


def detect_environment(game_dir_override: str | None = None, calc_sha256: bool = True) -> dict[str, Any]:
    game_dir = find_game_dir(game_dir_override)
    if game_dir is None:
        return {
            "found": False,
            "error": "未自动检测到《维多利亚 3》安装目录，请使用 --game-dir 指定。",
        }

    binaries = game_dir / "binaries"
    exe_path = binaries / "victoria3.exe"
    # Only the standalone/chain installer owns a receipt, regardless of the active data root.
    receipt_path = binaries / "V3ModFramework" / RECEIPT_FILE

    game_version = _game_version(game_dir)
    build_id = parse_pe_build_id_fast(exe_path) if exe_path.is_file() else None
    exe_sha256 = _sha256_file(exe_path) if (exe_path.is_file() and calc_sha256) else None
    v3p = detect_v3performance(game_dir)

    receipt: dict[str, Any] | None = None
    if receipt_path.is_file():
        try:
            receipt = json.loads(receipt_path.read_text(encoding="utf-8-sig"))
        except (OSError, json.JSONDecodeError):
            receipt = None

    return {
        "found": True,
        "game_dir": str(game_dir),
        "binaries_dir": str(binaries),
        "framework_dir": str(_framework_dir(game_dir)),
        "exe_exists": exe_path.is_file(),
        "game_version": game_version,
        "build_id": build_id,
        "exe_sha256": exe_sha256,
        "v3performance": v3p,
        "framework_dll_installed": v3p["bundled"] or (binaries / FRAMEWORK_DLL_NAME).is_file(),
        "version_dll_exists": (binaries / VERSION_PROXY_NAME).is_file(),
        "version_orig_exists": (binaries / VERSION_ORIG_NAME).is_file(),
        "install_receipt": receipt,
        "recommended_mode": "bundled" if v3p["bundled"] else ("chain" if v3p["installed"] else "standalone"),
    }


# ---------------------------------------------------------------------------
# INI 安全更新助手
# ---------------------------------------------------------------------------

def _ini_entries(lines: list[str]):
    """匹配 sdk/v3mf_ini.h 的节名、引号和行内注释，保留原行用于就地改值。"""
    section = ""
    for i, line in enumerate(lines):
        entry = line.strip()
        if not entry or entry.startswith(("#", ";")):
            continue
        if entry.startswith("["):
            if "]" in entry:
                section = entry[1:entry.index("]")].strip().lower()
                yield i, section, "", "", ""
            continue
        key, eq, value = entry.partition("=")
        if not eq or not key.strip():
            continue
        value = value.lstrip()
        if value.startswith(("'", '"')):
            value, _, tail = value[1:].partition(value[0])
        else:
            comment = re.search(r"(?:^|\s)[#;]", value)
            end = comment.start() if comment else len(value)
            value, tail = value[:end].rstrip(), value[end:]
        yield i, section, key.strip().lower(), value, tail.strip()


def _parse_ini_diagnostics(ini_path: Path) -> tuple[list[str], dict[str, dict[str, str]]]:
    """Return warnings and the same effective settings used by discovery."""
    warnings: list[str] = []
    settings: dict[str, dict[str, str]] = {}
    if ini_path.is_file():
        if ini_path.stat().st_size > 512 * 1024:
            return ["framework.ini exceeds host size limit"], settings
        for num, line in enumerate(ini_path.read_text(encoding="utf-8-sig", errors="replace").splitlines(), 1):
            entry = line.strip()
            if not entry or entry.startswith(("#", ";")):
                continue
            if entry.startswith("["):
                if "]" not in entry:
                    warnings.append(f"framework.ini:{num} section header missing ']': {entry[:60]}")
            elif "=" not in entry:
                warnings.append(f"framework.ini:{num} ignored line without '=': {entry[:60]}")
        for (section, key), value in _read_ini(ini_path).items():
            settings.setdefault(section, {})[key] = value
    return warnings, settings


def _read_ini(ini_path: Path) -> dict[tuple[str, str], str]:
    if not ini_path.is_file() or ini_path.stat().st_size > 512 * 1024:
        return {}
    lines = ini_path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    return {(sec, key): value.encode()[:511].decode(errors="ignore")
            for _, sec, key, value, _ in _ini_entries(lines) if key}


def _get_ini_key(ini_path: Path, section: str, key: str, default: str = "") -> str:
    return _read_ini(ini_path).get((section.lower(), key.lower()), default)


def _bool_value(value: str, default: bool = True) -> bool:
    if value.lower() in ("1", "true", "yes", "on"):
        return True
    if value.lower() in ("0", "false", "no", "off"):
        return False
    return default


def _set_ini_key(ini_path: Path, section: str, key: str, value: str) -> None:
    raw = ini_path.read_bytes() if ini_path.is_file() else b""
    lines = raw.decode("utf-8-sig").splitlines()
    insert_at = None
    match = None
    for i, sec, name, _, tail in _ini_entries(lines):
        if sec == section.lower():
            insert_at = i + 1
            if name == key.lower():
                match = (i, tail)
    entry = f"{key} = {value}"
    if match is not None:
        i, tail = match
        lines[i] = entry + (f"  {tail}" if tail else "")
    elif insert_at is not None:
        lines.insert(insert_at, entry)
    else:
        lines.extend(["", f"[{section}]", entry])
    newline = "\r\n" if b"\r\n" in raw else "\n"
    encoding = "utf-8-sig" if raw.startswith(b"\xef\xbb\xbf") else "utf-8"
    content = (newline.join(lines) + newline).encode(encoding)
    if len(content) > 512 * 1024 or len(value.encode()) > 511:
        raise ValueError("超过 framework.ini 宿主读取上限")
    ini_path.parent.mkdir(parents=True, exist_ok=True)
    f = tempfile.NamedTemporaryFile(dir=ini_path.parent, delete=False)
    temp = Path(f.name)
    try:
        with f:
            f.write(content)
        temp.replace(ini_path)
    finally:
        temp.unlink(missing_ok=True)


def _ensure_default_framework_ini(ini_path: Path, next_dll: str = "") -> None:
    if not ini_path.is_file():
        content = (
            "; V3ModFramework 默认配置文件\n"
            "[general]\n"
            "enabled = true\n"
            "log_level = info\n"
            "console = false\n"
            "\n"
            "[chain]\n"
            f"next_dll = {next_dll}\n"
            "\n"
            "[plugins]\n"
            "disabled = \n"
        )
        ini_path.parent.mkdir(parents=True, exist_ok=True)
        ini_path.write_text(content, encoding="utf-8")
    elif next_dll:
        _set_ini_key(ini_path, "chain", "next_dll", next_dll)


def _dll_has_v3mf_api(dll_path: Path, export: str = "v3mf_get_api") -> bool:
    try:
        info = parse_pe_summary(dll_path)
        return export in info["exports"]
    except Exception:
        return False


# ---------------------------------------------------------------------------
# 智能共存安装与无痕卸载
# ---------------------------------------------------------------------------

def install_framework(
    game_dir: Path,
    mode: str = "auto",
    dist_dir: Path | None = None,
) -> dict[str, Any]:
    if dist_dir is None:
        dist_dir = _repo_root() / "dist"
    binaries = game_dir / "binaries"
    if not binaries.is_dir():
        raise FileNotFoundError(f"目标游戏 binaries 目录不存在: {binaries}")

    if mode not in ("auto", "chain", "standalone"):
        raise ValueError(f"未知安装模式: {mode}")

    v3p = detect_v3performance(game_dir)
    if v3p["bundled"]:
        # Regardless of mode (auto/chain/standalone), never write a second host
        # (binaries/v3mod_framework.dll or standalone version.dll) alongside the bundled host.
        if mode == "auto":
            return {"mode": "bundled", "installed_dll": str(binaries / "V3Performance" / "V3ModFramework.dll"),
                    "already_installed": True}
        raise ValueError(
            f"检测到内置宿主 V3Performance/V3ModFramework.dll，禁止以 --mode {mode} 写入第二宿主 "
            f"{FRAMEWORK_DLL_NAME} 或覆盖入口。请随 V3Performance 更新，或运行 migrate 迁移旧目录。"
        )
    chosen_mode = ("chain" if v3p["installed"] else "standalone") if mode == "auto" else mode

    fw_dir = binaries / "V3ModFramework"
    plugins_dir = fw_dir / "plugins"
    ini_path = fw_dir / "framework.ini"
    receipt_path = fw_dir / RECEIPT_FILE
    plugins_dir.mkdir(parents=True, exist_ok=True)

    # 若之前已有安装收据且非同模式重复覆盖，保留最初备份记录
    prev_receipt: dict[str, Any] | None = None
    if receipt_path.is_file():
        try:
            prev_receipt = json.loads(receipt_path.read_text(encoding="utf-8-sig"))
        except (OSError, json.JSONDecodeError):
            prev_receipt = None

    if chosen_mode == "chain":
        src_dll = dist_dir / FRAMEWORK_DLL_NAME
        if not src_dll.is_file():
            raise FileNotFoundError(
                f"找不到宿主产物 {src_dll}，请先运行 v3mf_build.py --host 编译！"
            )
        v3p_dir = binaries / "V3Performance"
        if not v3p_dir.is_dir():
            raise FileNotFoundError(
                f"选择了 chain 共存模式，但未检测到 {v3p_dir}。"
            )

        dst_dll = binaries / FRAMEWORK_DLL_NAME
        shutil.copy2(src_dll, dst_dll)

        chain_txt = v3p_dir / "chain_dll.txt"
        had_chain_txt = chain_txt.is_file()
        prev_chain_val = ""
        if had_chain_txt:
            prev_chain_val = chain_txt.read_text(encoding="utf-8-sig", errors="ignore").strip()

        # 如果重复安装，保留首次记录的原始 chain_dll.txt
        if prev_receipt and prev_receipt.get("mode") == "chain":
            orig_had_chain_txt = bool(prev_receipt.get("had_chain_dll_txt", False))
            orig_chain_val = str(prev_receipt.get("previous_chain_dll_txt", ""))
        else:
            orig_had_chain_txt = had_chain_txt
            orig_chain_val = prev_chain_val

        next_dll = ""
        if prev_chain_val and prev_chain_val.lower() != FRAMEWORK_DLL_NAME.lower():
            next_dll = prev_chain_val
            backup_chain = fw_dir / "chain_dll.prev.txt"
            backup_chain.write_text(prev_chain_val + "\n", encoding="utf-8")
        elif (binaries / VERSION_ORIG_NAME).is_file() and not _dll_has_v3mf_api(binaries / VERSION_ORIG_NAME):
            # 仅记录但不擅自修改 V3Performance 原有 version_orig.dll
            next_dll = _get_ini_key(ini_path, "chain", "next_dll", "")

        _ensure_default_framework_ini(ini_path, next_dll=next_dll)
        chain_txt.write_text(FRAMEWORK_DLL_NAME + "\n", encoding="utf-8")

        receipt = {
            "schema_version": 1,
            "mode": "chain",
            "installed_at": _utc_now_iso(),
            "game_dir": str(game_dir),
            "installed_dll": str(dst_dll),
            "installed_dll_name": FRAMEWORK_DLL_NAME,
            "installed_dll_sha256": _sha256_file(dst_dll),
            "had_chain_dll_txt": orig_had_chain_txt,
            "previous_chain_dll_txt": orig_chain_val,
            "had_version_orig_dll": (binaries / VERSION_ORIG_NAME).is_file(),
            "chained_next_dll": next_dll,
        }
        receipt_path.write_text(json.dumps(receipt, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        return receipt

    # standalone 模式
    src_dll = dist_dir / VERSION_PROXY_NAME
    if not src_dll.is_file():
        raise FileNotFoundError(
            f"找不到独立代理产物 {src_dll}，请先运行 v3mf_build.py --host 编译！"
        )

    dst_version = binaries / VERSION_PROXY_NAME
    version_orig = binaries / VERSION_ORIG_NAME
    backed_up_orig = False
    backup_filename = ""
    next_dll = ""

    if prev_receipt and prev_receipt.get("mode") == "standalone":
        backed_up_orig = bool(prev_receipt.get("backed_up_version_orig", False))
        backup_filename = str(prev_receipt.get("backup_version_orig_name", ""))
        next_dll = str(prev_receipt.get("chained_next_dll", ""))
    elif dst_version.is_file() and not _dll_has_v3mf_api(dst_version):
        if version_orig.is_file():
            ts = datetime.now(timezone.utc).strftime("%Y%m%d%H%M%S")
            backup_path = binaries / f"version_orig.bak_{ts}.dll"
        else:
            backup_path = version_orig
        dst_version.rename(backup_path)
        backed_up_orig = True
        backup_filename = backup_path.name
        next_dll = backup_path.name

    shutil.copy2(src_dll, dst_version)
    _ensure_default_framework_ini(ini_path, next_dll=next_dll)

    receipt = {
        "schema_version": 1,
        "mode": "standalone",
        "installed_at": _utc_now_iso(),
        "game_dir": str(game_dir),
        "installed_dll": str(dst_version),
        "installed_dll_name": VERSION_PROXY_NAME,
        "installed_dll_sha256": _sha256_file(dst_version),
        "backed_up_version_orig": backed_up_orig,
        "backup_version_orig_name": backup_filename,
        "chained_next_dll": next_dll,
    }
    receipt_path.write_text(json.dumps(receipt, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return receipt


def uninstall_framework(game_dir: Path) -> dict[str, Any]:
    binaries = game_dir / "binaries"
    fw_dir = binaries / "V3ModFramework"
    receipt_path = fw_dir / RECEIPT_FILE
    if not receipt_path.is_file():
        raise FileNotFoundError(f"未找到安装收据 {receipt_path}，拒绝盲目删除文件。")

    receipt = json.loads(receipt_path.read_text(encoding="utf-8-sig"))
    mode = receipt.get("mode")
    actions: list[str] = []

    if mode == "chain":
        fw_dll = binaries / FRAMEWORK_DLL_NAME
        if fw_dll.is_file():
            fw_dll.unlink()
            actions.append(f"已移除 {FRAMEWORK_DLL_NAME}")

        chain_txt = binaries / "V3Performance" / "chain_dll.txt"
        had_chain_txt = bool(receipt.get("had_chain_dll_txt", False))
        prev_val = str(receipt.get("previous_chain_dll_txt", ""))
        if had_chain_txt:
            chain_txt.parent.mkdir(parents=True, exist_ok=True)
            chain_txt.write_text(prev_val + ("\n" if prev_val else ""), encoding="utf-8")
            actions.append(f"已还原 V3Performance/chain_dll.txt -> {prev_val!r}")
        else:
            if chain_txt.is_file():
                cur_val = chain_txt.read_text(encoding="utf-8-sig", errors="ignore").strip()
                if cur_val.lower() == FRAMEWORK_DLL_NAME.lower():
                    chain_txt.unlink()
                    actions.append("已移除新建的 V3Performance/chain_dll.txt")

        backup_chain = fw_dir / "chain_dll.prev.txt"
        if backup_chain.is_file():
            backup_chain.unlink()

    elif mode == "standalone":
        dst_version = binaries / VERSION_PROXY_NAME
        expected_sha = str(receipt.get("installed_dll_sha256", "")).lower()
        if dst_version.is_file():
            cur_sha = _sha256_file(dst_version).lower()
            if (expected_sha and cur_sha == expected_sha) or _dll_has_v3mf_api(dst_version):
                dst_version.unlink()
                actions.append(f"已移除本框架安装的 {VERSION_PROXY_NAME}")
            else:
                actions.append(f"保留被外部替换的 {VERSION_PROXY_NAME}（SHA-256 不匹配）")

        if receipt.get("backed_up_version_orig"):
            bak_name = str(receipt.get("backup_version_orig_name", VERSION_ORIG_NAME))
            if is_safe_rel_path(bak_name):
                bak_path = binaries / bak_name
                if bak_path.is_file() and not dst_version.exists():
                    bak_path.rename(dst_version)
                    actions.append(f"已还原原版备份 {bak_name} -> {VERSION_PROXY_NAME}")
    else:
        raise ValueError(f"收据中的安装模式无效: {mode!r}")

    receipt_path.unlink()
    actions.append(f"已清理 {RECEIPT_FILE}（已保留 plugins/ 与自定义 framework.ini）")
    return {"ok": True, "mode": mode, "actions": actions}


# ---------------------------------------------------------------------------
# 播放集只读解析与双通道插件 DAG 管理
# ---------------------------------------------------------------------------

def _open_sqlite_readonly(db_path: Path) -> tuple[sqlite3.Connection, tempfile.TemporaryDirectory[str] | None]:
    posix_uri = db_path.resolve().as_uri()
    ro_uri = f"{posix_uri}?mode=ro"
    try:
        conn = sqlite3.connect(ro_uri, uri=True, timeout=3.0)
        # 做一次轻量只读探测确认没有锁死
        conn.execute("SELECT name FROM sqlite_master LIMIT 1").fetchall()
        return conn, None
    except sqlite3.Error:
        tmp = tempfile.TemporaryDirectory(prefix="v3mf_ro_")
        dst = Path(tmp.name) / db_path.name
        shutil.copy2(db_path, dst)
        for suffix in ("-wal", "-shm"):
            side = db_path.with_name(db_path.name + suffix)
            if side.is_file():
                shutil.copy2(side, Path(tmp.name) / side.name)
        conn = sqlite3.connect(f"{dst.resolve().as_uri()}?mode=ro", uri=True)
        return conn, tmp


def _json_object(path: Path, limit: int, issues: list[str]) -> tuple[dict[str, Any], bytes]:
    """Retain the exact bytes parsed so release identity never depends on a second read."""
    try:
        if not path.is_file():
            return {}, b""
        with path.open("rb") as stream:
            raw = stream.read(limit + 1)
        if len(raw) > limit:
            raise ValueError("文件超过宿主大小上限")
        obj = json.loads(raw.decode("utf-8-sig"))
        if isinstance(obj, dict):
            return obj, raw
        raise ValueError("需要 JSON 对象")
    except (OSError, ValueError, RecursionError) as exc:
        issues.append(f"无法解析 {path}，{exc}")
        return {}, b""


def _enabled_mod_paths(user_dir: Path, issues: list[str]) -> list[str]:
    data, _ = _json_object(user_dir / "content_load.json", 8 * 1024 * 1024, issues)
    paths = []
    items = data.get("enabledMods")
    if isinstance(items, list):
        for item in items:
            if isinstance(item, dict):
                if item.get("enabled", True) not in (True, 1):
                    continue
                item = item.get("path")
            if isinstance(item, str) and item and "\0" not in item:
                paths.append(item)
    return paths


def list_mods(user_dir: Path) -> dict[str, Any]:
    db_path = user_dir / "launcher-v2.sqlite"
    result: dict[str, Any] = {
        "user_dir": str(user_dir),
        "active_playset": None,
        "playsets": [],
        "enabled_mods": [],
        "content_load_enabled_paths": _enabled_mod_paths(user_dir, []),
    }

    if not db_path.is_file():
        return result

    conn, tmp_dir = _open_sqlite_readonly(db_path)
    try:
        cur = conn.cursor()
        tables = {row[0] for row in cur.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall()}
        if "playsets" in tables:
            for row in cur.execute("SELECT id, name, isActive FROM playsets"):
                ps = {"id": row[0], "name": row[1], "is_active": bool(row[2])}
                result["playsets"].append(ps)
                if ps["is_active"]:
                    result["active_playset"] = ps

        if {"playsets_mods", "mods"}.issubset(tables) and result["active_playset"]:
            active_id = result["active_playset"]["id"]
            cols = {r[1] for r in cur.execute("PRAGMA table_info(mods)").fetchall()}
            dir_col = "dirPath" if "dirPath" in cols else ("gameRegistryId" if "gameRegistryId" in cols else "''")
            name_col = "displayName" if "displayName" in cols else "name"
            sql = (
                f"SELECT m.id, m.{name_col}, m.{dir_col}, pm.enabled "
                f"FROM playsets_mods pm JOIN mods m ON pm.modId = m.id "
                f"WHERE pm.playsetId = ? ORDER BY pm.position ASC"
            )
            for mod_id, name, dir_path, enabled in cur.execute(sql, (active_id,)).fetchall():
                if not enabled:
                    continue
                native_dlls: list[str] = []
                if isinstance(dir_path, str) and dir_path:
                    native_dir = user_dir / dir_path / "native"
                    native_dlls = [dll.name for dll, _, _ in _scan_directory(native_dir, [])
                                   if dll.suffix.lower() == ".dll"]
                result["enabled_mods"].append({
                    "id": mod_id,
                    "name": name,
                    "dir_path": dir_path,
                    "has_native_dll": bool(native_dlls),
                    "native_dlls": native_dlls,
                })
    finally:
        conn.close()
        if tmp_dir is not None:
            tmp_dir.cleanup()

    return result


def _split_deps(raw: Any) -> list[str]:
    if isinstance(raw, list):
        return [x for x in raw if isinstance(x, str) and x]
    return [x for x in re.split(r"[;,\t ]+", raw) if x] if isinstance(raw, str) else []


def _check_load_metadata(pe: dict[str, Any], meta: dict[str, Any], errors: list[str]) -> list[str]:
    """PE sets the actual API/phase. Soft ordering hints are JSON-only."""
    if "min_api_version" in meta and (type(meta["min_api_version"]) is not int or
                                      meta["min_api_version"] != pe.get("min_api_version")):
        errors.append("min_api_version 与 DLL 导出清单不一致")
    early = bool(pe.get("flags", 0) & V3MF_FLAG_EARLY_INIT)
    if "early_init" in meta and meta["early_init"] is not early:
        errors.append("early_init 与 DLL 导出清单不一致")
    raw = meta.get("optional_dependencies", [])
    if not isinstance(raw, (str, list)) or (isinstance(raw, list) and
                                           any(not isinstance(item, str) or not item for item in raw)):
        errors.append("optional_dependencies 须为字符串或非空名称组成的数组")
    optional = {}
    for dep in _split_deps(raw):
        optional.setdefault(dep.lower(), dep)
    if len(optional) > 16:
        errors.append("optional_dependencies 超过 16 项")
    return list(optional.values())[:16]


def _redact_text(text: str) -> str:
    """Mask local user folder and username before presenting diagnostic text."""
    out = text
    home = str(Path.home())
    if len(home) > 3:
        out = re.sub(re.escape(home), "%USERPROFILE%", out, flags=re.IGNORECASE)
        user_name = Path.home().name
        if len(user_name) >= 3:
            out = re.sub(rf"(?i)(Users[\\/]){re.escape(user_name)}", r"\1<user>", out)
    return out


def _redact_obj(obj: Any) -> Any:
    if isinstance(obj, str):
        return _redact_text(obj)
    if isinstance(obj, list):
        return [_redact_obj(x) for x in obj]
    if isinstance(obj, tuple):
        return tuple(_redact_obj(x) for x in obj)
    if isinstance(obj, dict):
        return {k: _redact_obj(v) for k, v in obj.items()}
    return obj


_SOURCE_NAMES = {"primary": "primary_plugins", "legacy": "legacy_plugins",
                 "override": "override_plugins", "mod": "mod_native"}


_REASONS = {
    "disabled": "已禁用", "file_disabled": "文件已停用", "host_disabled": "框架已关闭",
    "crash_guard": "上次启动中断，跳过一次", "api_version": "需要新版 API",
    "build": "游戏版本不匹配", "dependency_limit": "依赖超过 16 个",
    "missing_dependency": "缺少可用前置", "cycle": "受循环依赖阻塞",
    "load_library": "DLL 加载失败", "init": "入口返回失败", "exception": "插件异常",
    "dependency_failed": "前置加载失败",
    "untrusted": "等待玩家授权", "trust_changed": "文件、来源、构建或权限有变，需重新审核",
    "trust_invalid": "授权记录无效", "unknown_build": "无法确认游戏构建",
    "quarantined": "已隔离", "guard_unavailable": "无法建立启动保护",
    "gfx_not_granted": "图形权限未授予",
    "invalid_capabilities": "权限声明无效", "trusted": "已授权",
    "official": "官方发行清单已验证", "bundle_mismatch": "与官方发行清单不符",
    "framework_disabled": "第三方插件已关闭",
}


def _plan_plugins(plugins: list[dict[str, Any]], *, early: bool = True) -> tuple[list[str], list[str]]:
    """与宿主一样先反复剔除缺失依赖，再按发现顺序选出可加载节点。"""
    issues = []
    active = {}
    for p in plugins:
        reason = p.get("skip_reason") or ("" if p.get("enabled", True) else "disabled")
        p.update(predicted_status="SKIPPED" if reason else "READY", skip_reason=reason,
                 blocked_by="", planned_phase=None)
        if not reason:
            active[p["id"].lower()] = p
        elif reason not in ("disabled", "file_disabled", "host_disabled", "framework_disabled"):
            issues.append(f"{p['id']} {_REASONS.get(reason, reason)}")

    while True:
        before = len(active)
        for key, p in list(active.items()):
            for dep in p.get("dependencies", []):
                if dep.lower() not in active:
                    p.update(predicted_status="SKIPPED", skip_reason="missing_dependency", blocked_by=dep)
                    issues.append(f"插件 {p['id']} 缺少可用前置依赖 {dep}")
                    del active[key]
                    break
        if len(active) == before:
            break

    order = []
    # 剔除缺失依赖时按原槽位遍历。覆盖不会改变槽位，但会改变同时就绪时的优先级。
    pending = sorted(active, key=lambda key: active[key].get("order_index", 0))
    remaining = {key: {d.lower() for d in active[key].get("dependencies", [])} for key in pending}
    while remaining:
        candidates = [key for key, deps in remaining.items() if not deps]
        if not candidates:
            for key in remaining:
                active[key].update(predicted_status="SKIPPED", skip_reason="cycle")
            issues.append("循环依赖及其下游插件 " + ", ".join(active[k]["id"] for k in remaining))
            break
        if early:
            first = [k for k in candidates if active[k].get("early_init")]
            early = bool(first)
            if early:
                candidates = first
        # Only consider ready peers in the same phase. Break soft cycles by discovery order.
        peers = set(candidates)
        ready = next((k for k in candidates if not any(
            d.lower() in peers for d in active[k].get("optional_dependencies", []))), candidates[0])
        active[ready]["planned_phase"] = "early" if early else "main"
        order.append(active[ready]["id"])
        del remaining[ready]
        for deps in remaining.values():
            deps.discard(ready)
    return order, issues


def toposort_plugins(plugins: list[dict[str, Any]]) -> tuple[list[str], list[str]]:
    return _plan_plugins([dict(p) for p in plugins if p.get("id")])


def _scan_directory(folder: Path, issues: list[str], *, child: bool = False, seen: Path | None = None):
    """复用 Windows 目录枚举顺序。先处理清单点名的文件，再扫描散装文件和一层子目录。"""
    if not folder.is_dir():
        return
    meta, raw = _json_object(folder / "plugin.json", 256 * 1024, issues)
    rel = meta.get("dll")
    target = None
    if isinstance(rel, str) and rel:
        if not is_safe_rel_path(rel):
            issues.append(f"拒绝不安全的清单路径 {folder / 'plugin.json'} → {rel!r}")
        else:
            target = folder / rel.replace("\\", "/")
            if target != seen and target.suffix.lower() == ".dll" and target.is_file():
                yield target, meta, raw if target.parent == folder else b""
            elif not target.is_file():
                issues.append(f"清单指定的 DLL 不存在 {target}")
        meta, raw = {}, b""
    try:
        for path in folder.iterdir():
            if path.is_dir():
                if not child:
                    yield from _scan_directory(path, issues, child=True, seen=target)
            elif path != seen and path != target and path.name.lower().endswith((".dll", ".dll.disabled")):
                yield path, meta, raw
    except OSError as exc:
        issues.append(f"无法枚举 {folder}，{exc}")


# Bit order is part of the cross-language on-disk format. None of these
# permissions can constrain code a DLL executes directly in the game process.
_CAPS = {
    "hook": "安装或移除函数挂钩", "patch": "写入内存补丁", "exec": "执行框架命令",
    "script": "调用游戏脚本和注册关键词", "content": "申请挂载内容包",
    "gui": "注册界面动作和文本", "data": "读取战局数据", "config": "读写本插件的配置",
    "gfx": "使用图形系统库",
}


def _cap_mask(raw: Any, *, declaration: bool = False) -> int:
    if isinstance(raw, list) and all(isinstance(item, str) and item for item in raw):
        raw = ",".join(raw) or "none"
    if not isinstance(raw, str) or len(raw.encode()) >= 256:
        raise ValueError("权限声明格式不正确")
    if (declaration and not raw) or raw.lower() == "none":
        return 0
    tokens = set(re.split(r"[ \t,;]+", raw.lower())) - {""}
    known = set(_CAPS) | ({"all", "*"} if declaration else set())
    if not tokens or tokens - known:
        raise ValueError("请指定权限名称或 none，授权时不能使用通配符")
    if tokens & {"all", "*"}:
        tokens.update(set(_CAPS) - {"gfx"})
    return sum(1 << i for i, name in enumerate(_CAPS) if name in tokens)


def _cap_names(mask: int) -> list[str]:
    return [name for i, name in enumerate(_CAPS) if mask & (1 << i)]


def _inspect_plugin_candidate(
    dll: Path,
    pj_meta: dict[str, Any] | None,
    source: str,
    warnings: list[str],
) -> dict[str, Any]:
    meta = pj_meta if isinstance(pj_meta, dict) else {}
    pe_manifest: dict[str, Any] | None = None
    pe_exports: list[str] = []
    import_errors: list[str] = []
    pe_error: str | None = None
    actual_sha = ""
    try:
        pe_summary = parse_pe_summary(dll, plugin=True)
        actual_sha = pe_summary["sha256"]
        pe_manifest = pe_summary.get("manifest")
        pe_exports = list(pe_summary.get("exports") or [])
        import_errors = check_imports(pe_summary, meta)
    except (OSError, ValueError, struct.error) as exc:
        pe_error = str(exc)
        warnings.append(f"无法解析 PE {dll.name}: {exc}")

    manifest = pe_manifest or {}
    name = re.sub(r"\.disabled$", "", dll.name, flags=re.I)
    fallback = re.sub(rb"[^a-z0-9._-]", b"_", name[:-4].encode().lower())[:127].decode()
    json_id = meta.get("id") if isinstance(meta.get("id"), str) else None
    pid = manifest.get("id") or json_id or fallback or "unnamed_plugin"
    deps = {}
    for dep in _split_deps(manifest.get("dependencies")) + _split_deps(meta.get("dependencies")):
        deps.setdefault(dep.lower(), dep)
    expected_sha = meta.get("dll_sha256")
    sha_ok = not isinstance(expected_sha, str) or not expected_sha or expected_sha.lower() == actual_sha
    min_api = int(manifest.get("min_api_version") or 0)
    manifest_struct_size = int(manifest.get("struct_size") or 0)
    flags = int(manifest.get("flags") or 0)
    has_v3mf_load = "v3mf_plugin_load" in pe_exports
    has_v3nl_init = "V3NL_PluginInit" in pe_exports
    metadata_errors: list[str] = []
    optional = _check_load_metadata(manifest, meta, metadata_errors)
    file_disabled = dll.name.lower().endswith(".dll.disabled")
    try:
        requested = []
        if has_v3mf_load:
            raw = manifest.get("capabilities") or ""
            binary_caps = _cap_names(_cap_mask(raw, declaration=True))
            file_caps = _cap_names(_cap_mask(meta.get("capabilities", ""), declaration=True))
            if ("gfx" in binary_caps) != ("gfx" in file_caps):
                raise ValueError("gfx 需要两份清单同时声明")
            requested = binary_caps if raw else file_caps
    except ValueError:
        requested = None

    enabled = True
    disabled_reason: str | None = None
    if file_disabled:
        enabled = False
        disabled_reason = "file_disabled"
    elif pe_error is not None:
        enabled = False
        disabled_reason = "pe_invalid"
    elif not sha_ok:
        enabled = False
        disabled_reason = "sha256_mismatch"
    elif not has_v3mf_load and not has_v3nl_init:
        enabled = False
        disabled_reason = "missing_entrypoint"
    elif "v3mf_plugin_manifest" in pe_exports and manifest_struct_size < HOST_MANIFEST_SIZE:
        enabled = False
        disabled_reason = "manifest_too_small"

    return {
        "id": str(pid),
        "version": manifest.get("version") or meta.get("version") or "unknown",
        "author": manifest.get("author") or meta.get("author") or "",
        "description": manifest.get("description") or meta.get("description") or "",
        "game_builds": manifest.get("game_builds") or "*",
        "dependencies": list(deps.values()),
        "optional_dependencies": optional,
        "early_init": bool(flags & V3MF_FLAG_EARLY_INIT),
        "metadata_errors": metadata_errors,
        "dll_path": str(dll),
        "source": _SOURCE_NAMES[source],
        "host_source": source,
        "from_global": source != "mod",
        "legacy_api": not has_v3mf_load and has_v3nl_init,
        "require_build": bool(flags & V3MF_FLAG_REQUIRE_BUILD),
        "sha256": actual_sha,
        "sha256_ok": sha_ok,
        "enabled": enabled,
        "disabled_reason": disabled_reason,
        "requested_capabilities": requested,
        "has_pe_manifest": pe_manifest is not None,
        "has_bundle_manifest": has_v3mf_load and not has_v3nl_init and is_bundled_manifest(manifest, pid),
        "official": False,
        "manifest_struct_size": manifest_struct_size,
        "has_v3mf_load": has_v3mf_load,
        "has_v3nl_init": has_v3nl_init,
        "min_api_version": min_api,
        "manifest_flags": flags,
        "pe_error": pe_error,
        "import_errors": import_errors,
        "disk_present": True,
        "runtime_loaded": None,
        "runtime_status": "disk_only",
    }


def _matches_bundle(dll: Path, p: dict[str, Any], raw: bytes,
                    hashes: tuple[str, str] | None) -> bool:
    if not raw or not p["has_bundle_manifest"] or (p["sha256"], hashlib.sha256(raw).hexdigest()) != hashes:
        return False
    folder = dll.parent
    core = folder.parent.parent
    manifest = folder / "plugin.json"
    try:
        for path in (core, core / "V3ModFramework.dll", folder.parent, folder, dll, manifest):
            attrs = path.lstat()
            if stat.S_ISLNK(attrs.st_mode) or getattr(attrs, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                return False
        return True
    except OSError:
        return False


def _select_plugins(roots: list[tuple[str, Path]], issues: list[str], primary: Path | None = None,
                    bundle: dict[str, tuple[str, str]] | None = None):
    winners, shadowed, rejected, inactive = {}, [], [], []
    reserved = {primary / name / f"{name}.dll": name for name in BUNDLED_PLUGIN_IDS} if primary else {}
    sequence = 0
    for source, folder in roots:
        for dll, meta, raw in _scan_directory(folder, issues):
            p = _inspect_plugin_candidate(dll, meta, source, issues)
            key = p["id"].lower()
            reason = p["disabled_reason"]
            if reason == "file_disabled":
                inactive.append(p)
                continue
            if bundle is not None and (key in BUNDLED_PLUGIN_IDS or dll in reserved):
                p["official"] = (not reason and source == "primary" and reserved.get(dll) == key and
                                 _matches_bundle(dll, p, raw, bundle.get(key)))
                if not p["official"]:
                    reason = "bundle_mismatch"
                    p.update(enabled=False, disabled_reason=reason)
            if reason:
                if reason == "sha256_mismatch":
                    issues.append(f"SHA-256 不匹配，已拒绝 {dll}")
                rejected.append(dict(p, reason="sha256" if reason == "sha256_mismatch" else reason))
                continue
            p["order_index"] = sequence
            sequence += 1
            previous = winners.get(key)
            if previous:
                if source == "mod" and previous["from_global"]:
                    shadowed.append(p)
                    continue
                shadowed.append(previous)
            elif len(winners) >= 128:
                rejected.append(dict(p, enabled=False, disabled_reason="plugin_limit", reason="plugin_limit"))
                issues.append(f"插件数量已达 128，跳过 {dll}")
                continue
            winners[key] = p

    for p in shadowed:
        p["overridden_by"] = winners[p["id"].lower()]["dll_path"]
    return list(winners.values()) + inactive, shadowed, rejected


def _path_key(path: str) -> str:
    # 与宿主一致，只有 ASCII 字母转为小写，避免误认不同 Mod 中内容相同的 DLL。
    normalized = os.path.abspath(path).replace("/", "\\")
    normalized = re.sub("[A-Z]", lambda m: m[0].lower(), normalized)
    return hashlib.sha256(normalized.encode("utf-16-le")).hexdigest()


def _grant_prefix(p: dict[str, Any]) -> bytes:
    return ("V3MF1\t{}\t{}\t{}\t{}\t{}\t{:02x}\t".format(
        p["path_key"], p["host_source"], p["id"], p["sha256"], p["build_id"],
        _cap_mask(p["requested_capabilities"]))).encode("utf-8")


def _policy_files(fw_dir: Path, p: dict[str, Any]) -> tuple[Path, Path, Path]:
    store = fw_dir / "trust"
    key = p["path_key"]
    binary = hashlib.sha256(f"{key}-{p['sha256']}".encode("ascii")).hexdigest()
    return store / f"{key}.allow", store / f"{binary}.fault", store / f"{binary}.pending"


def _load_policy(fw_dir: Path, p: dict[str, Any], build: str | None) -> str:
    p.update(path_key=_path_key(p["dll_path"]), build_id=build,
             granted_capabilities=[], quarantine=None, authorized=False)
    allow, fault, pending = _policy_files(fw_dir, p)
    try:
        # stat() propagates access failures on all supported Python versions.
        fault.stat()
        with fault.open("rb") as stream:
            data = stream.read(97)
        m = re.fullmatch(rb"([A-Za-z0-9_]{1,64})\t([0-9a-f]{8})\n", data)
        p["quarantine"] = {"stage": m[1].decode(), "code": m[2].decode()} if m else {"stage": "unknown"}
    except FileNotFoundError:
        try:
            pending.stat()
            p["quarantine"] = {"stage": "startup"}
        except FileNotFoundError:
            pass
        except OSError:
            p["quarantine"] = {"stage": "unknown"}
    except OSError:
        p["quarantine"] = {"stage": "unknown"}
    if p["requested_capabilities"] is None:
        return "invalid_capabilities"
    if not build or build in ("00000000-00000000", "00000000-0"):
        return "unknown_build"
    if not p["id"] or re.search(r"[\t\r\n\x00]", p["id"]) or len(p["id"].encode()) >= 128:
        return "trust_invalid"
    if p["official"] and set(p["requested_capabilities"]).issubset({"config"}):
        p["authorized"] = True
        p["granted_capabilities"] = list(p["requested_capabilities"])
        return "official"
    try:
        if allow.is_symlink():
            return "trust_invalid"
        with allow.open("rb") as stream:
            record = stream.read(512)
    except FileNotFoundError:
        return "untrusted"
    except OSError:
        return "trust_invalid"
    prefix, _, field = record.rpartition(b"\t")
    if len(record) >= 512 or b"\0" in record or not re.fullmatch(rb"1?[0-9a-f]{2}\n", field):
        return "trust_invalid"
    if prefix + b"\t" != _grant_prefix(p):
        return "trust_changed"
    granted = int(field, 16)
    if granted & ~_cap_mask(p["requested_capabilities"]):
        return "trust_invalid"
    if "gfx" in p["requested_capabilities"] and "gfx" not in _cap_names(granted):
        return "gfx_not_granted"
    p.update(authorized=True, granted_capabilities=_cap_names(granted))
    return "trusted"


def _write_grant(fw_dir: Path, p: dict[str, Any], mask: int) -> None:
    if mask & ~_cap_mask(p["requested_capabilities"]):
        raise ValueError("不能授予插件未申请的权限")
    if "gfx" in p["requested_capabilities"] and "gfx" not in _cap_names(mask):
        raise ValueError("图形插件在映射前需要显式授予 gfx")
    allow, _, _ = _policy_files(fw_dir, p)
    allow.parent.mkdir(parents=True, exist_ok=True)
    data = _grant_prefix(p) + f"{mask:02x}\n".encode()
    stream = tempfile.NamedTemporaryFile(dir=allow.parent, delete=False)
    tmp = Path(stream.name)
    try:
        with stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(tmp, allow)
    finally:
        tmp.unlink(missing_ok=True)


def plugin_decision(game_dir: Path, plugin_id: str, action: str, sha256: str, *,
                    allow: str | None = None, user_dir: Path | None = None,
                    reviewed: dict[str, Any] | None = None, bundled: bool | None = None) -> dict[str, Any]:
    """Re-scan the winning DLL before persisting a user's explicit decision."""
    listing = list_plugins(game_dir, user_dir, bundled=bundled)
    matches = [p for p in listing["plugins"] if p["id"].lower() == plugin_id.lower()
               and "order_index" in p and "reason" not in p]
    if len(matches) != 1:
        raise ValueError("找不到可操作的候选插件，请先检查目录、文件和清单")
    p = matches[0]
    if p["official"] and action != "clear-quarantine":
        raise ValueError("官方插件按发行清单授权，请用插件开关启停")
    if p["sha256"] != sha256.lower() or (reviewed and any(
            p[key] != reviewed[key] for key in ("id", "host_source", "path_key", "build_id",
                                                "requested_capabilities", "quarantine"))):
        raise ValueError("插件、权限或游戏构建已变化，请刷新并再次审核")
    fw_dir = Path(listing["framework_dir"])
    grant, fault, pending = _policy_files(fw_dir, p)
    if action == "trust-plugin":
        if p["trust"] in ("invalid_capabilities", "unknown_build") or (
                not p["id"] or len(p["id"].encode()) >= 128 or re.search(r"[\t\r\n\x00]", p["id"])):
            raise ValueError("无法确认插件身份、权限或游戏构建，拒绝授权")
        _write_grant(fw_dir, p, _cap_mask(allow))
    elif action == "revoke-plugin":
        grant.unlink(missing_ok=True)
    elif action == "clear-quarantine":
        pending.unlink(missing_ok=True)
        fault.unlink(missing_ok=True)
    else:
        raise ValueError("未知操作")
    return {"id": p["id"], "action": action, "sha256": p["sha256"], "restart_required": True}


def _last_startup(fw_dir: Path) -> dict[tuple[str, str, str, str], tuple[str, str, str]]:
    """仅匹配同一来源、同一 ID 和同一 DLL 内容的上次结果。"""
    report = fw_dir / "plugins.last.tsv"
    result = {}
    try:
        if not report.is_file() or report.stat().st_size > 128 * 512 + 128:
            return result
        lines = report.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeError):
        return result
    if not lines or lines[0] != "source\tsha256\tpath_key\tstate\treason\tid\tblocked_by":
        return result
    for line in lines[1:]:
        fields = line.split("\t")
        if len(fields) == 7:
            source, sha, path_key, state, reason, pid, dep = fields
            result[source, sha, path_key, pid.lower()] = state, reason, dep
    return result


def _build_filter_matches(build_list: str, game_version: str, build_id: str | None) -> bool:
    if not build_list or build_list.strip() == "*":
        return True
    for raw_tok in re.split(r"[;,\s]+", build_list):
        tok = raw_tok.strip()
        if not tok:
            continue
        # The host recognizes * and ? only. Treat [ literally, even in a glob.
        pattern = tok[:127].lower().replace("[", "[[]")
        for candidate in (game_version, build_id or ""):
            if candidate and fnmatchcase(candidate.lower(), pattern):
                return True
    return False


_build_matches = _build_filter_matches


def list_plugins(game_dir: Path, user_dir: Path | None = None, *, bundled: bool | None = None) -> dict[str, Any]:
    binaries = game_dir / "binaries"
    fw_dir = _framework_dir(game_dir)
    bundled_host = binaries / "V3Performance" / "V3ModFramework.dll"
    if bundled is None:
        bundled = bundled_host.is_file()
    legacy = binaries / "V3ModFramework" / "plugins"
    primary = binaries / "V3Performance" / "plugins"
    roots = [("legacy", legacy)]
    if fw_dir / "plugins" not in (legacy, primary):
        roots.append(("override", fw_dir / "plugins"))
    roots.append(("primary", primary))

    issues: list[str] = []
    ini = _read_ini(fw_dir / "framework.ini")
    host = {}
    if bundled and bundled_host.is_file():
        try:
            host = parse_pe_summary(bundled_host)
        except (OSError, ValueError, struct.error) as exc:
            issues.append(f"无法解析宿主 PE {exc}")
    bundle = host.get("bundle")
    recording = bool(os.environ.get("V3PERF_TEST_TRACE"))
    third_party = _bool_value(ini.get(("general", "enabled"), ""))
    if bundled:
        mode = os.environ.get("V3PERF_MOD_FRAMEWORK")
        third_party = third_party and mode != "0" and (bundle is None or not recording or mode == "1")
    host_enabled = bundle is not None or third_party
    scan = _bool_value(ini.get(("discovery", "scan_enabled_mods"), ""), not bundled)
    if scan:
        ud = user_dir or find_user_dir()
        for path in _enabled_mod_paths(ud, issues):
            roots.append(("mod", ud / path.replace("\\", "/") / "native"))
    plugins, shadowed, rejected = _select_plugins(roots, issues, primary, bundle)
    disabled = {x.lower() for x in _split_deps(ini.get(("plugins", "disabled")))}
    try:
        with (fw_dir / ".crash_guard").open("rb") as guard:
            crash_id = guard.read(1024).decode("utf-8-sig", errors="replace").rstrip()
    except OSError:
        crash_id = ""

    history = _last_startup(fw_dir)
    version = _game_version(game_dir)
    build_id = parse_pe_build_id_fast(binaries / "victoria3.exe")
    for p in plugins:
        key = p["id"].lower()
        p["trust"] = _load_policy(fw_dir, p, build_id)
        default_on = not (p["official"] and key == "v3_diagnostics") or recording
        key_enabled = _bool_value(ini.get(("plugins", key), ""), default_on)
        p["configured_enabled"] = key not in disabled and key_enabled
        if p["disabled_reason"] == "file_disabled":
            reason, detail = "file_disabled", "file_disabled"
        elif not third_party and not p["official"]:
            reason = detail = "framework_disabled"
        elif key == crash_id.lower():
            reason = detail = "crash_guard"
        elif not p["configured_enabled"]:
            reason = "disabled"
            detail = "ini_disabled_list" if key in disabled else "ini_plugin_key"
        elif len(p["dependencies"]) > 16:
            reason = detail = "dependency_limit"
        elif p["min_api_version"] > HOST_API_VERSION:
            reason, detail = "api_version", "min_api_version"
        elif p["require_build"] and not _build_filter_matches(p["game_builds"], version, build_id):
            reason, detail = "build", "build_mismatch"
        elif p["quarantine"]:
            reason = detail = "quarantined"
        elif not p["authorized"]:
            reason = detail = p["trust"]
        else:
            reason, detail = "", None
        p.update(enabled=not reason, disabled_reason=detail, skip_reason=reason)
        p["last_state"], p["last_reason"], p["last_blocked_by"] = history.get(
            (p["host_source"], p["sha256"], _path_key(p["dll_path"]), key), (None, "", ""))

    early_missing = (bundled and any(p["early_init"] for p in plugins)
                     and "v3mf_host_init_early_sync" not in host.get("exports", []))
    load_order, dag_issues = _plan_plugins(plugins, early=bundled and not early_missing)
    # Disabled or untrusted native candidates still need the menu. Files ending
    # in .dll.disabled and rejected DLLs do not receive an order_index.
    installed = third_party and any("order_index" in p and not p["official"] for p in plugins)
    config = _bool_value(ini.get(("config", "enabled"), ""), installed)
    menu = installed and config and _bool_value(ini.get(("config", "menu"), ""))
    menu = menu and all(_bool_value(ini.get((key, "enabled"), "")) for key in ("content", "gui"))
    content = menu or any(p["planned_phase"] and "content" in p["granted_capabilities"] for p in plugins)
    gui_needed = menu or any(p["planned_phase"] and "gui" in p["granted_capabilities"] for p in plugins)
    defaults = dict(config=config, gui=gui_needed, content=content, lifecycle=False, data=False, script=False)
    switches = {key: host_enabled and _bool_value(ini.get((key, "enabled"), ""), default)
                for key, default in defaults.items()}
    switches["menu"] = host_enabled and menu
    plugins.sort(key=lambda p: p.get("order_index", 1 << 30))
    return {
        "framework_dir": str(fw_dir),
        "plugins_dir": str(primary if primary.is_dir() or bundled else fw_dir / "plugins"),
        "scan_dirs": [str(path) for _, path in roots if path.is_dir()],
        "crash_guard_plugin": crash_id or None,
        "runtime_status": "disk_only",
        "overridden": shadowed,
        "plugins_dirs": [{"source": name, "path": str(path)} for name, path in roots],
        "bundled": bundled, "early_export_missing": early_missing, "host_enabled": host_enabled,
        "third_party_enabled": third_party, "bundle_present": bundle is not None,
        "scan_enabled_mods": scan, "switches": switches,
        # Public inventory includes rejected DLLs. Only selected candidates enter the DAG.
        "plugins": plugins + rejected, "shadowed": shadowed, "rejected": rejected,
        "load_order": load_order, "issues": issues + dag_issues,
    }


def debug_plugin(game_dir: Path, plugin_id: str, *, user_dir: Path | None = None,
                 dll: Path | None = None, log_lines: int = 0) -> dict[str, Any]:
    """Match the selected file, its policy and its last startup. Never execute a DLL."""
    if not 0 <= log_lines <= 100:
        raise ValueError("--log-lines 应在 0 到 100 之间")
    key = plugin_id.strip().lower()
    if not key:
        raise ValueError("插件 ID 不能为空")
    inventory = list_plugins(game_dir, user_dir)
    matches = [p for p in inventory["plugins"] if p["id"].lower() == key]
    matches += [p for p in inventory["shadowed"] if p["id"].lower() == key]
    if not matches:
        raise ValueError("未发现该插件，请检查安装目录和播放集")
    fw = Path(inventory["framework_dir"])
    switches = inventory["switches"]
    digest = _sha256_file(dll) if dll else None
    copies = []
    selected = None
    for p in matches:
        state = p.get("reason") or ("shadowed" if p.get("overridden_by") else
                                    "file_disabled" if p.get("skip_reason") == "file_disabled" else "selected")
        row = {"source": p["host_source"], "sha256": p["sha256"], "state": state}
        if digest:
            row["matches_build"] = p["sha256"] == digest
        copies.append(row)
        if state == "selected":
            selected = p
    report = {"id": key, "runtime_status": "disk_only", "host_enabled": inventory["host_enabled"],
              "switches": switches, "copies": copies, "selected": None}
    if selected:
        summary = {k: selected[k] for k in (
            "host_source", "official", "sha256", "trust", "requested_capabilities", "granted_capabilities",
            "min_api_version", "early_init", "planned_phase", "optional_dependencies",
            "quarantine", "predicted_status", "skip_reason", "blocked_by", "last_state",
            "last_reason", "last_blocked_by")}
        requested = selected["requested_capabilities"] or []
        summary["not_granted"] = [c for c in requested if c not in selected["granted_capabilities"]]
        summary["services_off"] = [c for c in requested if c in switches and not switches[c]]
        if digest:
            summary["matches_build"] = selected["sha256"] == digest
        report["selected"] = summary
    if log_lines:
        # Tagged text is historical. It may come from another build or contain
        # private game data, so keep it separate and strictly opt-in.
        path = fw / "v3mf.log"
        lines = []
        if path.is_file():
            with path.open("rb") as f:
                start = max(0, f.seek(0, os.SEEK_END) - 256 * 1024)
                f.seek(start)
                tail = f.read(256 * 1024).decode("utf-8", "replace").splitlines()
            for line in tail[1 if start else 0:]:
                lower = line.lower()
                if f"[{key}]" in lower or f"plugin '{key}'" in lower:
                    lines.append(_redact_text(line[:2048]))
        report["recent_by_id"] = lines[-log_lines:]
    return report


def toggle_plugin(game_dir: Path, plugin_id: str, enable: bool) -> dict[str, Any]:
    if not re.fullmatch(r"[a-zA-Z0-9._-]{1,127}", plugin_id):
        raise ValueError("无效的插件 ID")
    ini_path = _framework_dir(game_dir) / "framework.ini"
    _ensure_default_framework_ini(ini_path)
    ini = _read_ini(ini_path)
    items = {x.lower(): x for x in _split_deps(ini.get(("plugins", "disabled")))}
    key = plugin_id.lower()
    if enable:
        items.pop(key, None)
    else:
        items[key] = plugin_id
    value = ",".join(sorted(items.values()))
    if len(value.encode()) > 511 and not enable and key != "disabled":
        # 长禁用列表改用单独的布尔项，避免宿主截断后误启用其它插件。
        _set_ini_key(ini_path, "plugins", plugin_id, "0")
        value = ini.get(("plugins", "disabled"), "")
    else:
        _set_ini_key(ini_path, "plugins", "disabled", value)
    if enable and key != "disabled" and (key == "v3_diagnostics" or not _bool_value(ini.get(("plugins", key), ""))):
        _set_ini_key(ini_path, "plugins", plugin_id, "1")
    return {"ok": True, "plugin_id": plugin_id, "enabled": enable, "disabled_list": value}


# ---------------------------------------------------------------------------
# 离线健康诊断（doctor，纯只读，零个人路径泄露）
# ---------------------------------------------------------------------------

def _is_game_process_running() -> bool | None:
    if sys.platform != "win32":
        return None
    try:
        proc = subprocess.run(
            ["tasklist", "/FI", "IMAGENAME eq victoria3.exe", "/NH"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            encoding="utf-8",
            errors="ignore",
            timeout=5,
            check=False,
        )
        return "victoria3.exe" in (proc.stdout or "").lower()
    except OSError:
        return None


def _summarize_v3perf_log(log_path: Path) -> dict[str, Any]:
    info: dict[str, Any] = {
        "present": log_path.is_file(),
        "last_session_version": None,
        "last_chain_reason": None,
        "last_framework_reason": None,
        "oos_lines": 0,
        "discon_lines": 0,
        "crash_warnings": 0,
    }
    if not log_path.is_file():
        return info
    text = log_path.read_text(encoding="utf-8", errors="replace")
    for block in re.split(r"(?m)^=====", text):
        lines = [ln.strip() for ln in block.splitlines() if ln.strip()]
        if not lines:
            continue
        hdr = lines[0]
        kv: dict[str, str] = {}
        for ln in lines[1:]:
            if "=" in ln and not ln.startswith("["):
                k, _, v = ln.partition("=")
                kv[k.strip()] = v.strip()
        if kv.get("stage") == "runtime" and kv.get("reason") == "session_active":
            m = re.search(r"Runtime Session \((v[^)\s]+)\)", hdr)
            info["last_session_version"] = m.group(1) if m else "unknown"
        elif kv.get("stage") == "version_chain":
            info["last_chain_reason"] = kv.get("reason")
        elif kv.get("stage") == "mod_framework":
            info["last_framework_reason"] = kv.get("reason")
        elif kv.get("reason") in ("unhandled_exception", "process_exit_after_crash"):
            info["crash_warnings"] += 1
        for ln in lines:
            if ln.startswith("oos_diff:"):
                info["oos_lines"] += 1
            elif "discon" in ln.lower() and "=" in ln:
                info["discon_lines"] += 1
    return info


def run_doctor(
    game_dir: Path,
    *,
    user_dir: Path | None = None,
    check_process: bool = True,
) -> dict[str, Any]:
    """Run read-only offline health diagnostics (D001..D014)."""
    checks: list[dict[str, str]] = []

    def add(cid: str, name: str, status: str, message: str, hint: str = "") -> None:
        checks.append({
            "id": cid,
            "name": name,
            "status": status,
            "message": _redact_text(message),
            "hint": _redact_text(hint),
        })

    binaries = game_dir / "binaries"
    exe_path = binaries / "victoria3.exe"
    v3p = detect_v3performance(game_dir)
    fw_dir = _framework_dir(game_dir)
    ini_path = fw_dir / "framework.ini"
    game_ver = _game_version(game_dir)
    build_id = parse_pe_build_id_fast(exe_path) if exe_path.is_file() else None

    # D001: game install
    if exe_path.is_file():
        add("D001", "game_install", "OK", f"version={game_ver}, build_id={build_id or 'unknown'}")
    else:
        add("D001", "game_install", "PROBLEM", "binaries/victoria3.exe missing", "Verify --game-dir.")

    # D002: entry and layout
    listing = list_plugins(game_dir, user_dir=user_dir)
    plugins = listing["plugins"]
    loader = "plugins/V3PerformanceLoader.dll"
    chain_val = v3p["chain_dll_txt"]
    partner = chain_val or VERSION_ORIG_NAME
    legacy_fw_dir = binaries / "V3ModFramework"
    has_legacy_dir = False
    has_legacy_receipt = False
    has_legacy_trust = False
    has_legacy_plugins = False
    has_legacy_ini = False
    try:
        has_legacy_dir = legacy_fw_dir.is_dir()
        if has_legacy_dir:
            has_legacy_receipt = (legacy_fw_dir / RECEIPT_FILE).is_file()
            has_legacy_ini = (legacy_fw_dir / "framework.ini").is_file()
            legacy_trust_dir = legacy_fw_dir / "trust"
            if legacy_trust_dir.is_dir():
                has_legacy_trust = any(legacy_trust_dir.glob("*.allow"))
            legacy_plugins_dir = legacy_fw_dir / "plugins"
            if legacy_plugins_dir.is_dir():
                has_legacy_plugins = any(legacy_plugins_dir.iterdir())
    except OSError:
        pass
    dual_roots = v3p["installed"] and has_legacy_dir
    trust_reapproval_hint = (
        " Migrating third-party plugins between roots changes path keys and host_source, "
        "invalidating existing trust/*.allow grants; review and re-approve migrated plugins in trust/ after migration."
    )
    if v3p["bundled"] and (
        v3p.get("legacy_chain_host")
        or partner.lower() == FRAMEWORK_DLL_NAME
        or ((binaries / partner).is_file() and _dll_has_v3mf_api(binaries / partner))
    ):
        offending = FRAMEWORK_DLL_NAME if v3p.get("legacy_chain_host") else partner
        add("D002", "entry_and_layout", "PROBLEM",
            f"{offending} can preempt bundled V3Performance/V3ModFramework.dll"
            + ("; dual roots detected (V3Performance + V3ModFramework)" if dual_roots else ""),
            "Verify the existing chain and its install receipt, then run 'v3mf_manager.py migrate' "
            "before switching to the bundled host." + trust_reapproval_hint)
    elif v3p["invalid_chain"]:
        add("D002", "entry_and_layout", "PROBLEM", "Invalid or unreadable V3Performance/chain_dll.txt",
            "Use a single UTF-8 partner DLL filename with no path separators or reserved names.")
    elif chain_val and not (binaries / chain_val).is_file():
        add("D002", "entry_and_layout", "PROBLEM", f"V3Performance/chain_dll.txt partner missing: {chain_val}",
            "Check the custom -ChainName and restore the matching partner DLL.")
    elif listing["early_export_missing"]:
        add("D002", "entry_and_layout", "WARN", "Bundled host lacks v3mf_host_init_early_sync",
            "Update the bundled host. The compatibility entry cannot guarantee pre-VFS initialization.")
    elif v3p["installed"]:
        layout = "bundled" if v3p["bundled"] else ("chained" if chain_val else "v3perf_no_fw")
        version = (binaries / VERSION_PROXY_NAME).is_file()
        if dual_roots:
            detail = (
                f"v3perf=yes, layout={layout}, version_dll={version}, -ChainName={chain_val or 'default'}, "
                "dual_roots=yes (V3Performance + V3ModFramework"
                + (", legacy install_receipt.json present" if has_legacy_receipt else "")
                + ")"
            )
            add("D002", "entry_and_layout", "WARN", detail,
                "Both binaries/V3Performance and binaries/V3ModFramework exist; active data root stays on "
                "V3ModFramework until unified via 'v3mf_manager.py migrate'." + trust_reapproval_hint)
        else:
            status = "OK" if version or (binaries / loader).is_file() else "WARN"
            add("D002", "entry_and_layout", status,
                f"v3perf=yes, layout={layout}, version_dll={version}, -ChainName={chain_val or 'default'}")
    elif (binaries / FRAMEWORK_DLL_NAME).is_file() or (fw_dir / RECEIPT_FILE).is_file():
        add("D002", "entry_and_layout", "OK", "standalone V3ModFramework detected")
    else:
        add("D002", "entry_and_layout", "WARN", "no V3Performance or V3ModFramework entry detected",
            "Install V3Performance (recommended) or run v3mf_manager.py install.")

    # D003: report potential competing entries without changing user files.
    entries = (*FOREIGN_PROXY_NAMES, "chain_dll.txt", "V3ModFramework/chain_dll.txt", "V3Performance/.chain-install",
               VERSION_ORIG_NAME, loader)
    foreign = [n for n in entries if (binaries / n).is_file()]
    if v3p["bundled"] and (binaries / FRAMEWORK_DLL_NAME).is_file():
        foreign.append(FRAMEWORK_DLL_NAME)
    if dual_roots:
        if has_legacy_receipt:
            foreign.append("V3ModFramework/install_receipt.json")
        if has_legacy_receipt or has_legacy_plugins or has_legacy_trust or has_legacy_ini:
            foreign.append("dual_roots(V3Performance+V3ModFramework)")
    for p in listing["shadowed"]:
        if p["host_source"] == "legacy":
            foreign.append(f"V3ModFramework/plugins duplicate ID {p['id']}")
    if foreign:
        hint = "Confirm the active entry in the startup log. Back up custom partners and plugins before migration."
        if dual_roots or has_legacy_trust or has_legacy_plugins or (binaries / FRAMEWORK_DLL_NAME).is_file():
            hint += trust_reapproval_hint
        add("D003", "foreign_proxies", "WARN", f"Check installed proxies and legacy entries: {', '.join(foreign)}", hint)
    else:
        add("D003", "foreign_proxies", "OK", "no other common proxy DLLs next to victoria3.exe")

    # D004: plugin manifests & hashes
    manifest_problems: list[str] = []
    manifest_warns: list[str] = []
    if listing["bundle_present"]:
        missing = set(BUNDLED_PLUGIN_IDS) - {p["id"] for p in plugins if p["official"]}
        if missing:
            manifest_problems.append("missing or invalid bundled plugins: " + ", ".join(sorted(missing)))
    for p in plugins:
        if p["disabled_reason"] == "bundle_mismatch":
            manifest_problems.append(f"{p['id']}: bundle_mismatch")
        if p["pe_error"]:
            manifest_problems.append(f"{p['id']}: PE error")
        elif p["disabled_reason"] == "missing_entrypoint":
            manifest_problems.append(f"{p['id']}: missing v3mf_plugin_load / V3NL_PluginInit entrypoint")
        for problem in p["import_errors"] + p["metadata_errors"]:
            manifest_problems.append(f"{p['id']}: {problem}")
        if p["requested_capabilities"] is None:
            manifest_problems.append(f"{p['id']}: invalid capabilities or inconsistent gfx declarations")
        if not p["sha256_ok"]:
            manifest_problems.append(f"{p['id']}: sha256 mismatch")
        if p["min_api_version"] > HOST_API_VERSION:
            manifest_problems.append(f"{p['id']}: requires API v{p['min_api_version']} > v{HOST_API_VERSION}")
        elif p["disabled_reason"] == "build_mismatch":
            manifest_warns.append(f"{p['id']}: build mismatch ({p['game_builds']})")
        if p["disabled_reason"] == "manifest_too_small":
            manifest_problems.append(
                f"{p['id']}: manifest struct_size={p['manifest_struct_size']} (< {HOST_MANIFEST_SIZE} required at runtime)"
            )
    for w in listing["issues"]:
        if "plugin.json" in w or "PE " in w:
            manifest_problems.append(w)
    if manifest_problems:
        add("D004", "plugin_manifests", "PROBLEM", "; ".join(manifest_problems + manifest_warns),
            "Update, rebuild, or disable offending plugins.")
    elif manifest_warns:
        add("D004", "plugin_manifests", "WARN", "; ".join(manifest_warns),
            "Check plugin game_builds compatibility.")
    else:
        early = sum(p["early_init"] for p in plugins)
        add("D004", "plugin_manifests", "OK",
            f"checked {len(plugins)} plugin(s), manifests valid, early_init={early}")

    # D005: plugin inventory (explicitly disk_only!)
    by_src: dict[str, int] = {}
    for p in plugins:
        by_src[p["source"]] = by_src.get(p["source"], 0) + 1
    disabled_cnt = sum(1 for p in plugins if not p["enabled"])
    v3nl_cnt = sum(1 for p in plugins if p["has_v3nl_init"] and not p["has_v3mf_load"])
    add("D005", "plugin_inventory", "OK",
        f"disk_only total={len(plugins)} enabled={len(plugins)-disabled_cnt} "
        f"official={sum(p['official'] for p in plugins)} third_party_enabled={int(listing['third_party_enabled'])} "
        f"disabled={disabled_cnt} overridden={len(listing['overridden'])} "
        f"v3nl_compat={v3nl_cnt} menu={int(listing['switches']['menu'])} sources={by_src}",
        "Offline scan checks disk only; verify runtime loading in v3perf_error.log / console.")

    # D006: DAG dependencies
    dag_issues = [i for i in listing["issues"] if "依赖" in i or "dependency" in i.lower()]
    if dag_issues:
        add("D006", "plugin_dependencies", "PROBLEM", "; ".join(dag_issues),
            "Install missing dependencies or break dependency cycles.")
    else:
        add("D006", "plugin_dependencies", "OK", f"DAG valid ({len(listing['load_order'])} enabled)")

    # D007: framework.ini syntax & stale plugin entries
    ini_label = "V3MF_FRAMEWORK_DIR/framework.ini" if os.environ.get("V3MF_FRAMEWORK_DIR") else (
        f"binaries/{fw_dir.name}/framework.ini")
    ini_warns, settings = _parse_ini_diagnostics(ini_path)
    known_ids = {p["id"].lower() for p in plugins}
    stale = sorted(k for k in settings.get("plugins", {}) if k != "disabled" and k not in known_ids)
    if stale:
        ini_warns.append(f"stale [plugins] entries without DLL: {', '.join(stale)}")
    if ini_warns:
        add("D007", "ini_syntax", "WARN", "; ".join(ini_warns),
            f"Review {ini_label}.")
    else:
        add("D007", "ini_syntax", "OK", f"{ini_label} clean or absent")

    # D008: crash guard (read-only!)
    cg = listing["crash_guard_plugin"]
    if cg:
        add("D008", "crash_guard", "WARN", f".crash_guard names plugin '{cg}'",
            "Disable this plugin if startup crashed; doctor does not delete .crash_guard.")
    else:
        add("D008", "crash_guard", "OK", "no .crash_guard marker present")

    # D009: v3perf_error.log summary
    log_info = _summarize_v3perf_log(binaries / "V3Performance" / "v3perf_error.log")
    if not log_info["present"]:
        add("D009", "v3perf_logs", "OK", "no v3perf_error.log yet")
    else:
        st = "WARN" if (log_info["crash_warnings"] or log_info["oos_lines"]) else "OK"
        add("D009", "v3perf_logs", st,
            f"session={log_info['last_session_version']} chain={log_info['last_chain_reason']} "
            f"framework={log_info['last_framework_reason']} oos={log_info['oos_lines']} "
            f"discon={log_info['discon_lines']} crashes={log_info['crash_warnings']}",
            "Attach sanitized v3perf_error.log when reporting issues." if st == "WARN" else "")

    # D010: OOS dumps in user_dir
    if user_dir is not None and (user_dir / "oos").is_dir():
        dumps = sum(1 for _ in (user_dir / "oos").iterdir())
        add("D010", "oos_dumps", "WARN" if dumps else "OK", f"oos_entries={dumps}",
            "Attach oos/ dumps if reporting multiplayer desync." if dumps else "")
    else:
        add("D010", "oos_dumps", "OK", "no oos directory checked or empty")

    # D011: disk free space
    try:
        probe = game_dir if game_dir.exists() else Path(".")
        free_gib = shutil.disk_usage(probe).free / (1024 ** 3)
        st = "PROBLEM" if free_gib < 1.0 else ("WARN" if free_gib < 5.0 else "OK")
        add("D011", "host_resources", st, f"game_drive_free_gib={free_gib:.2f}")
    except OSError:
        add("D011", "host_resources", "WARN", "unable to query disk space")

    # D012: disk vs runtime distinction
    running = _is_game_process_running() if check_process else None
    if running is True:
        add("D012", "disk_vs_runtime", "WARN", "victoria3.exe is running; plugin status above is disk_only",
            "Close the game before changing files; inspect runtime logs for actual load status.")
    elif running is False:
        add("D012", "disk_vs_runtime", "OK", "game is not running; plugin status is disk_only")
    else:
        add("D012", "disk_vs_runtime", "OK", "process check skipped; plugin status is disk_only")

    active = {p["id"].lower(): p for p in plugins if "order_index" in p}
    waiting = [f"{p['id']} ({p['trust']})" for p in active.values()
               if p["configured_enabled"] and not p["authorized"] and p["skip_reason"] != "framework_disabled"]
    add("D013", "plugin_trust", "WARN" if waiting else "OK",
        ", ".join(waiting) or "No active DLLs awaiting a trust decision",
        "Review the selected DLL, game build and capabilities before granting access." if waiting else "")

    failures = []
    for item in active.values():
        p = item
        chain = [p["id"]]
        seen = {p["id"].lower()}
        while p["blocked_by"] and p["blocked_by"].lower() in active:
            key = p["blocked_by"].lower()
            if key in seen:
                break
            seen.add(key)
            p = active[key]
            chain.append(p["id"])
        if p["quarantine"]:
            q = p["quarantine"]
            failures.append(" -> ".join(chain) + f" ({q['stage']} {q.get('code', '')})")
    add("D014", "plugin_quarantine", "WARN" if failures else "OK",
        "; ".join(failures) or "No quarantined DLLs in the current selection",
        "Inspect the root fault before clearing quarantine. Enabling a plugin does not clear it."
        if failures else "")

    counts = {
        "ok": sum(1 for c in checks if c["status"] == "OK"),
        "warn": sum(1 for c in checks if c["status"] == "WARN"),
        "problem": sum(1 for c in checks if c["status"] == "PROBLEM"),
    }
    return {
        "ok": counts["problem"] == 0,
        "summary": counts,
        "checks": _redact_obj(checks),
        # Export only diagnostic fields, not author-controlled descriptions or local paths.
        "plugins": _redact_obj({
            "load_order": listing["load_order"],
            "plugins": [{k: p.get(k) for k in (
                "id", "host_source", "official", "sha256", "trust", "requested_capabilities", "granted_capabilities",
                "quarantine", "skip_reason", "blocked_by", "last_state", "last_reason", "last_blocked_by",
                "disabled_reason", "min_api_version", "early_init", "planned_phase")} for p in plugins],
        }),
    }


def format_doctor_text(report: dict[str, Any]) -> str:
    s = report["summary"]
    lines = [
        f"V3ModFramework Doctor: {s['ok']} OK, {s['warn']} WARN, {s['problem']} PROBLEM"
    ]
    for c in report["checks"]:
        lines.append(f"[{c['status']:7s}] {c['id']} {c['name']}: {c['message']}")
        if c["hint"]:
            lines.append(f"          hint: {c['hint']}")
    return _redact_text("\n".join(lines) + "\n")


# ---------------------------------------------------------------------------
# 一键新建 DLL Mod 脚手架
# ---------------------------------------------------------------------------

# Display name, minimum requested capabilities, required framework sections.
_TEMPLATES = {
    "basic": ("基础命令", (), ()),
    "lifecycle": ("读档与保存事件", (), ("lifecycle",)),
    "objects": ("读取玩家国家", ("data",), ("data",)),
    "script": ("州作用域 Trigger", ("data", "script"), ("data", "script")),
    "config": ("布尔配置项", ("config",), ("config",)),
    "gui": ("本地化主菜单按钮", ("gui", "content"), ("gui", "content")),
    "service": ("版本化服务", (), ()),
    "gfx": ("图形调试覆盖层 (D3D11/ImGui 宿主接口)", ("gfx",), ()),
}


def _template_code(kind: str, stem: str, token: str) -> tuple[str, str, str]:
    """Shared C11/C++20 source. Return (extra_includes, declarations, setup_body)."""
    if kind == "lifecycle":
        return "", """
static void on_save(const char *name, void *data, void *user) {
    (void)name; (void)user;
    const V3MF_LifecycleEvent *ev = (const V3MF_LifecycleEvent *)data;
    if (ev && ev->struct_size >= sizeof(*ev))
        host->log(V3MF_LOG_INFO, TAG, "save status=%u generation=%llu", ev->status,
                  (unsigned long long)ev->generation);
}
""", """    if (!v3mf_lifecycle_get(api)) return unavailable("lifecycle");
    return api->on_event(V3MF_EVENT_SAVE_END, on_save, NULL);"""
    if kind in ("objects", "script"):
        scoped = kind == "script"
        prefix = (f'#define KEY "v3mf_{token.lower()}_state"\n' + """
static int is_state(const V3MF_ScriptScope *root, const char *value, void *user) {
    (void)user;
    return root->type == V3MF_SCRIPT_STATE && !strcmp(value, "yes");
}
""") if scoped else ""
        read = """    V3MF_ObjectRef state;
    int result = 0;
    if (!rc) rc = objects->state_at(&player, 0, &state);
    if (!rc) rc = objects->eval_trigger(&state, KEY " = yes", &result, NULL, 0);
    if (!rc) host->log(V3MF_LOG_INFO, TAG, "state trigger=%d", result);""" if scoped else """    char country[256];
    if (!rc) rc = objects->read(&player, "Country.GetNameNoFormatting", country, sizeof(country));
    if (!rc) host->log(V3MF_LOG_INFO, TAG, "country=%s", country);"""
        setup = """    const V3MF_Script *script = v3mf_script_get(api);
    if (!script) return unavailable("script");
    {
        int s_rc = script->register_trigger(KEY, is_state, NULL);
        if (s_rc) return s_rc;
    }
""" if scoped else ""
        return "", prefix + """
static const V3MF_Objects *objects;
static void read_once(void *user) {
    static ULONGLONG next;
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 500;
    V3MF_ObjectRef player;
    int rc = objects->player(&player);
""" + read + """
    if (rc == V3MF_DATA_ESTATE || rc == V3MF_SCRIPT_ESTATE || rc == V3MF_EBUSY) return;
    host->off_frame(read_once, user);
    if (rc) host->log(V3MF_LOG_WARN, TAG, "read rc=%d %s", rc, v3mf_result_name(rc));
}
""", """    objects = v3mf_objects_get(api);
    if (!objects) return unavailable("data/objects");
    if (!V3MF_HAS(api, on_frame) || !V3MF_HAS(api, off_frame)) return V3MF_ENOTFOUND;
""" + setup + "    return api->on_frame(read_once, NULL);"
    if kind == "config":
        return "", """
static void report_setting(const char *event, void *data, void *user) {
    (void)event; (void)data; (void)user;
    int32_t active = 0;
    const V3MF_Config *config = v3mf_config_get(host);
    if (config && !config->get("enabled", &active))
        host->log(V3MF_LOG_INFO, TAG, "enabled=%d", (int)active);
}
""", """    const V3MF_Config *config = v3mf_config_get(api);
    if (!config) return unavailable("config");
    V3MF_Option option;
    memset(&option, 0, sizeof(option));
    option.struct_size = sizeof(option);
    option.kind = V3MF_CONFIG_BOOL;
    option.key = "enabled";
    option.label = "V3MF_""" + token + """_ENABLED";
    option.initial = 1;
    {
        int c_rc = config->define(&option);
        if (c_rc) return c_rc;
    }
    report_setting(NULL, NULL, NULL);
    return api->on_event(V3MF_EVENT_CONFIG_CHANGED, report_setting, NULL);"""
    if kind == "gui":
        return "", f'#define WIDGET "V3MF{token}Panel"\n#define ACTION "V3MF{token}Click"\n' + """
static void click(void *user) {
    (void)user;
    host->log(V3MF_LOG_INFO, TAG, "button clicked");
}
static void mount(const char *event, void *data, void *user) {
    (void)event; (void)data; (void)user;
    const V3MF_Gui *gui = v3mf_gui_get(host);
    if (!gui || !gui->is_registered(ACTION)) return;
    int rc = gui->request_menu_pack(TAG, WIDGET);
    if (rc) host->log(V3MF_LOG_WARN, TAG, "menu rc=%d %s", rc, v3mf_result_name(rc));
}
""", """    const V3MF_Gui *gui = v3mf_gui_get(api);
    if (!gui || !v3mf_content_get(api)) return unavailable("gui/content");
    {
        int g_rc = gui->register_action(ACTION, click, NULL);
        if (g_rc) return g_rc;
    }
    return api->on_event(V3MF_EVENT_VFS_READY, mount, NULL);"""
    if kind == "service":
        return f'#include "{stem}_api.h"\n', """
static int answer(void) { return 42; }
static const DemoService service = {sizeof(DemoService), 1u, answer};
""", """    if (!V3MF_HAS(api, register_service)) return V3MF_ENOTFOUND;
    return api->register_service(DEMO_SERVICE, &service);"""
    if kind == "gfx":
        return '#include "v3mf_gfx.h"\n', """
static int gfx_overlay_visible = 1;
static int gfx_subscribed = 0;

static void on_present(const V3MF_GfxFrame *frame, void *user) {
    (void)user;
    if (!frame || frame->struct_size < sizeof(*frame) || !gfx_overlay_visible) return;
    /* Borrowed D3D11/DXGI handles: frame->device, frame->device_context, frame->swap_chain, frame->hwnd.
     * Keep any ImGuiContext* private to this DLL (never share across DLL boundaries).
     * Enable -DV3MF_WITH_IMGUI=ON in CMakeLists.txt after placing ImGui sources under third_party/imgui/. */
}

static void on_resize(uint32_t width, uint32_t height, int is_before, void *user) {
    (void)width; (void)height; (void)is_before; (void)user;
    /* Release back-buffer RTVs when is_before != 0; recreate lazily after resize completes. */
}

static void on_device_reset(int is_lost, void *user) {
    (void)user;
    if (is_lost) {
        /* Release plugin-owned D3D11/ImGui resources only; never release borrowed host COM pointers. */
    }
}

static void on_wndproc(void *hwnd, uint32_t msg, uintptr_t wparam, intptr_t lparam,
                       V3MF_GfxInputResult *result, void *user) {
    (void)hwnd; (void)msg; (void)wparam; (void)lparam; (void)user;
    if (!result || !gfx_overlay_visible) return;
    /* Set result->want_capture_mouse / want_capture_keyboard / consumed when your UI owns input. */
}

static int on_hotkey(uint32_t vk, uint32_t modifiers, int is_down, void *user) {
    (void)vk; (void)modifiers; (void)user;
    if (is_down) {
        gfx_overlay_visible = !gfx_overlay_visible;
        host->log(V3MF_LOG_INFO, TAG, "overlay visible=%d", gfx_overlay_visible);
        return 1;
    }
    return 0;
}

static void gfx_unsubscribe_all(const V3MF_API *api) {
    if (!gfx_subscribed) return;
    gfx_subscribed = 0;
    const V3MF_Gfx *gfx = v3mf_gfx_get(api);
    if (!gfx) return;
    gfx->unregister_hotkey(VK_F8, V3MF_GFX_MOD_ALT, on_hotkey, NULL);
    gfx->unsubscribe_wndproc(on_wndproc, NULL);
    gfx->unsubscribe_device_reset(on_device_reset, NULL);
    gfx->unsubscribe_resize(on_resize, NULL);
    gfx->unsubscribe_present(on_present, NULL);
}

static void on_gfx_service_removed(const char *event, void *data, void *user) {
    (void)event; (void)user;
    const V3MF_ServiceRemoved *ev = (const V3MF_ServiceRemoved *)data;
    if (ev && ev->struct_size >= sizeof(*ev) && strcmp(ev->name, V3MF_GFX_SERVICE) == 0) {
        gfx_subscribed = 0;
        host->log(V3MF_LOG_WARN, TAG, "v3mf.gfx.v1 removed, overlay detached");
    }
}

static void on_gfx_exit(const char *event, void *data, void *user) {
    (void)event; (void)data; (void)user;
    gfx_unsubscribe_all(host);
}
""", """    const V3MF_Gfx *gfx = v3mf_gfx_get(api);
    if (!gfx) return unavailable("gfx");
    {
        int g_rc = gfx->subscribe_present(on_present, NULL, 0, V3MF_GFX_PHASE_POST);
        if (!g_rc) g_rc = gfx->subscribe_resize(on_resize, NULL);
        if (!g_rc) g_rc = gfx->subscribe_device_reset(on_device_reset, NULL);
        if (!g_rc) g_rc = gfx->subscribe_wndproc(on_wndproc, NULL, 0);
        if (!g_rc) g_rc = gfx->register_hotkey(VK_F8, V3MF_GFX_MOD_ALT, on_hotkey, NULL);
        if (g_rc) {
            gfx_subscribed = 1;
            gfx_unsubscribe_all(api);
            return g_rc;
        }
        gfx_subscribed = 1;
    }
    api->on_event(V3MF_EVENT_SERVICE_REMOVED, on_gfx_service_removed, NULL);
    api->on_event(V3MF_EVENT_PROCESS_EXIT, on_gfx_exit, NULL);
    return V3MF_OK;"""
    return "", "", "    return V3MF_OK;"


def _rc_ascii_escape(value: str, fallback: str) -> str:
    cleaned = "".join(ch if 0x20 <= ord(ch) <= 0x7E else "_" for ch in value).strip("_ ")
    if not cleaned:
        cleaned = fallback
    return cleaned.replace("\\", "\\\\").replace('"', '""')


def _resource_rc(mod_id: str, stem: str, title: str, author: str) -> str:
    safe_id = _rc_ascii_escape(mod_id, stem)
    safe_desc = _rc_ascii_escape(title, safe_id)
    safe_author = _rc_ascii_escape(author, "ModAuthor")
    return f"""#include <winver.h>

VS_VERSION_INFO VERSIONINFO
 FILEVERSION 1,0,0,0
 PRODUCTVERSION 1,0,0,0
 FILEFLAGSMASK 0x3fL
 FILEFLAGS 0x0L
 FILEOS VOS__WINDOWS32
 FILETYPE VFT_DLL
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "CompanyName", "{safe_author}\\0"
            VALUE "FileDescription", "{safe_desc}\\0"
            VALUE "FileVersion", "1.0.0.0\\0"
            VALUE "InternalName", "{safe_id}\\0"
            VALUE "OriginalFilename", "{stem}.dll\\0"
            VALUE "ProductName", "{safe_id}\\0"
            VALUE "ProductVersion", "1.0.0.0\\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
"""


def _project_files(mod_id: str, stem: str, title: str, author: str, kind: str,
                   lang: str, with_mod: bool, *, min_api_version: int = 1,
                   early_init: bool = False, profile: str = "lite") -> dict[str, str]:
    _, caps, sections = _TEMPLATES[kind]
    token = hashlib.sha256(mod_id.encode()).hexdigest()[:12].upper()
    command = (stem if len(stem) <= 56 else stem[:42] + "_" + token.lower()) + ".status"
    build = "release/1.15.3" if sections else "*"
    flag_parts: list[str] = []
    if sections:
        flag_parts.append("V3MF_FLAG_REQUIRE_BUILD")
    if early_init:
        flag_parts.append("V3MF_FLAG_EARLY_INIT")
    flags = " | ".join(flag_parts) if flag_parts else "V3MF_FLAG_NONE"

    def literal(value: str) -> str:
        return json.dumps(value, ensure_ascii=False)

    extra_includes, declarations, setup_body = _template_code(kind, stem, token)
    if sections or kind == "gfx":
        declarations += """
static int unavailable(const char *name) {
    host->log(V3MF_LOG_WARN, TAG, "missing service=%s, check framework.ini and grants", name);
    return V3MF_OK; /* Keep the diagnostic command usable. */
}
"""
    if early_init:
        declarations += f"""
static int setup_runtime_services(const V3MF_API *api) {{
    (void)api;
{setup_body}
}}

static void on_main_ready(const char *event, void *data, void *user) {{
    (void)event; (void)data; (void)user;
    int s_rc = setup_runtime_services(host);
    if (s_rc) host->log(V3MF_LOG_WARN, TAG, "main_ready setup rc=%d %s", s_rc, v3mf_result_name(s_rc));
}}
"""
        load = """    if (V3MF_HAS(api, is_early_init_phase) && api->is_early_init_phase()) {
        return api->on_event(V3MF_EVENT_MAIN_READY, on_main_ready, NULL);
    }
    return setup_runtime_services(api);"""
    else:
        load = setup_body

    log = ('v3mf::Context(api, TAG).info("services=0x%x", v3mf_sdk_services(api));' if lang == "cpp"
           else 'api->log(V3MF_LOG_INFO, TAG, "services=0x%x", v3mf_sdk_services(api));')
    src = f"""#include <windows.h>
#include "v3mf_sdk.h"
{extra_includes}
#define TAG "{mod_id}"
#define STATUS "{command}"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", {literal(author)}, {literal(title)},
                        "{build}", NULL, "{' '.join(caps) or 'none'}", {flags}, {min_api_version}u);

static const V3MF_API *host;
static void status(const char *args, void *user) {{
    (void)args; (void)user;
    host->print("%s template={kind}", TAG);
}}
{declarations}
V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {{
    if (!V3MF_HAS(api, log) || !V3MF_HAS(api, print) || !V3MF_HAS(api, register_command) ||
        !V3MF_HAS(api, on_event) || api->api_version < {min_api_version}u) return V3MF_EARG;
    host = api;
    {log}
    int rc = api->register_command(STATUS, "Plugin status", status, NULL);
    if (rc) return rc;
{load}
}}
"""
    files = {f"native/{stem}.{lang}": src}
    meta: dict[str, Any] = {
        "id": mod_id,
        "version": "1.0.0",
        "name": title,
        "author": author,
        "description": title,
        "dll": stem + ".dll",
        "dll_sha256": "",
        "game_builds": build,
        "dependencies": [],
        "capabilities": list(caps),
    }
    if min_api_version >= 2 or early_init or profile == "heavy":
        meta["min_api_version"] = min_api_version
        meta["early_init"] = bool(early_init)
    files["native/plugin.json"] = json.dumps(meta, ensure_ascii=False, indent=2) + "\n"
    if profile == "heavy" and kind == "gfx":
        files["native/plugin.rc"] = _resource_rc(mod_id, stem, title, author)
    test_include = extra_test = ""
    if kind == "service":
        files[f"native/{stem}_api.h"] = f"""#pragma once
#include "v3mf_sdk.h"
#define DEMO_SERVICE "{mod_id}.v1"
typedef struct DemoService {{
    uint32_t struct_size, abi_version;
    int (*answer)(void);
}} DemoService;
static inline const DemoService *demo_service(const V3MF_API *api) {{
    return (const DemoService *)v3mf_service_checked(api, DEMO_SERVICE, 1, sizeof(DemoService));
}}
"""
        test_include = f'#include "{stem}_api.h"\n'
        extra_test = """    const DemoService *s = demo_service(api);
    if (!s || !s->answer || s->answer() != 42) return 1;
#ifdef __cplusplus
    if (v3mf::service<DemoService>(v3mf::Context(api, "test"), DEMO_SERVICE, 1) != s) return 1;
    if (v3mf::service<DemoService>(v3mf::Context(api, "test"), DEMO_SERVICE, 2)) return 1;
#endif
    if (api->unregister_service(DEMO_SERVICE) || demo_service(api)) return 1;
"""
    if kind == "gui":
        pack = f"native/content_packs/{mod_id}"
        files[f"{pack}/gui/V3MF{token}Panel.gui"] = f"""types V3MF{token}Types {{
    type V3MF{token}Panel = widget {{
        size = {{ 304 96 }}
        using = Window_Background_Popup
        button_primary_big = {{
            parentanchor = center
            text = "V3MF_{token}_CLICK"
            onclick = "[V3MF{token}Click]"
        }}
    }}
}}
"""
        for locale, text in (("english", "Test button"), ("simp_chinese", "测试按钮")):
            files[f"{pack}/localization/{locale}/{stem}_l_{locale}.yml"] = (
                f'l_{locale}:\n V3MF_{token}_CLICK:0 "{text}"\n')
    if with_mod:
        metadata = {"name": title, "id": mod_id, "version": "1.0.0", "supported_game_version": "1.15.*",
                    "short_description": title, "tags": ["Utilities"], "relationships": [],
                    "game_custom_data": {"multiplayer_synchronized": False}}
        files[".metadata/metadata.json"] = json.dumps(metadata, ensure_ascii=False, indent=2) + "\n"
        files["common/README.txt"] = "在此目录放置配套的游戏脚本。\n"
        for locale, text in (("english", "Enabled"), ("simp_chinese", "启用")):
            files[f"localization/{locale}/{stem}_l_{locale}.yml"] = (
                f'l_{locale}:\n {stem}_mod_name:0 {literal(title)}\n V3MF_{token}_ENABLED:0 "{text}"\n')

    early_emit = "    if (v3mf_testkit_emit(V3MF_EVENT_MAIN_READY, NULL)) return 1;\n" if early_init else ""
    files[f"tests/test_{stem}.{lang}"] = f"""#include "v3mf_testkit.h"
#include "v3mf_sdk.h"
{test_include}
#ifdef __cplusplus
extern "C"
#endif
int v3mf_plugin_load(const V3MF_API *api);

static void capture(const char *text, void *user) {{
    if (strstr(text, "{mod_id} template={kind}")) *(int *)user = 1;
}}

int main(void) {{
    const V3MF_API *api = v3mf_testkit_open_env(0);
    if (!api) return 1;
    V3MF_API compatible = *api;
    compatible.api_version = {min_api_version - 1}u;
    if (v3mf_plugin_load(&compatible) != V3MF_EARG) return 1;
    compatible.api_version = 2u;
    int rc = v3mf_plugin_load(&compatible);
    if (rc) {{
        fprintf(stderr, "load rc=%d %s\\n", rc, v3mf_result_name(rc));
        return 1;
    }}
    int seen = 0;
{early_emit}    if (v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, NULL) || v3mf_testkit_step() ||
        api->exec_capture("{command}", capture, &seen) || !seen) return 1;
{extra_test}    printf("PASS {mod_id} entry / dispatch / status (%s)\\n", api->game_build_id());
    v3mf_testkit_close();
    return 0;
}}
"""
    return files


def _cmake_project(stem: str, lang: str, *, template: str = "basic") -> str:
    gfx_block = ""
    if template == "gfx":
        gfx_block = """
option(V3MF_WITH_IMGUI "Compile optional local ImGui + D3D11 overlay sources under third_party/imgui" OFF)
if(V3MF_WITH_IMGUI)
    # Place upstream Dear ImGui sources (imgui.cpp, imgui_draw.cpp, imgui_tables.cpp,
    # imgui_widgets.cpp, backends/imgui_impl_win32.cpp, backends/imgui_impl_dx11.cpp)
    # in third_party/imgui/ and keep ImGuiContext* strictly private to this DLL.
    set(_imgui_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
    if(NOT EXISTS "${_imgui_dir}/imgui.cpp")
        message(FATAL_ERROR "V3MF_WITH_IMGUI=ON requires Dear ImGui sources in ${_imgui_dir}")
    endif()
    target_sources(plugin PRIVATE
        "${_imgui_dir}/imgui.cpp"
        "${_imgui_dir}/imgui_draw.cpp"
        "${_imgui_dir}/imgui_tables.cpp"
        "${_imgui_dir}/imgui_widgets.cpp"
        "${_imgui_dir}/backends/imgui_impl_win32.cpp"
        "${_imgui_dir}/backends/imgui_impl_dx11.cpp"
    )
    target_include_directories(plugin PRIVATE "${_imgui_dir}" "${_imgui_dir}/backends")
    target_compile_definitions(plugin PRIVATE V3MF_WITH_IMGUI=1)
    # Allowed only when both PE manifest and plugin.json declare the "gfx" capability:
    target_link_libraries(plugin PRIVATE d3d11 dxgi)
endif()
"""
    return """cmake_minimum_required(VERSION 3.20)
project(v3mf_plugin LANGUAGES @LANG@)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Select a Win64 toolchain")
endif()
find_package(V3mfSdk 1.0 CONFIG REQUIRED HINTS "$ENV{V3MF_SDK}/cmake")
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
add_library(plugin SHARED native/@STEM@.@EXT@)
target_link_libraries(plugin PRIVATE V3MF::SDK)
target_compile_features(plugin PRIVATE @STD@)
set_target_properties(plugin PROPERTIES PREFIX "" OUTPUT_NAME "@STEM@"
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/plugin>")
if(MSVC)
    set_property(TARGET plugin PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_compile_options(plugin PRIVATE /utf-8 /W4 /WX)
else()
    target_compile_options(plugin PRIVATE -Wall -Wextra -Werror)
    if(MINGW)
        target_link_options(plugin PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.rc")
    # Uses MSVC rc.exe on Visual Studio toolchains or windres on MinGW/UCRT64 toolchains.
    enable_language(RC)
    target_sources(plugin PRIVATE native/plugin.rc)
endif()@GFX_BLOCK@
if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/native/content_packs")
    add_custom_target(content ALL COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/native/content_packs" "$<TARGET_FILE_DIR:plugin>/content_packs" VERBATIM)
endif()
add_custom_target(check_plugin ALL
    COMMAND "${CMAKE_COMMAND}" "-DDLL=$<TARGET_FILE:plugin>"
            "-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.json"
            -P "${V3mfSdk_DIR}/V3mfSdkManifest.cmake"
    COMMAND "${Python3_EXECUTABLE}" -B -X utf8 "${V3mfSdk_DIR}/../tools/v3mf_build.py"
            --check-plugin "$<TARGET_FILE_DIR:plugin>"
    DEPENDS plugin VERBATIM)

enable_testing()
add_executable(test_@STEM@ tests/test_@STEM@.@EXT@ native/@STEM@.@EXT@)
target_link_libraries(test_@STEM@ PRIVATE V3MF::SDK)
target_compile_features(test_@STEM@ PRIVATE @STD@)
if(MSVC)
    set_property(TARGET test_@STEM@ PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_compile_options(test_@STEM@ PRIVATE /utf-8 /W4 /WX)
else()
    target_compile_options(test_@STEM@ PRIVATE -Wall -Wextra -Werror)
    if(MINGW)
        target_link_options(test_@STEM@ PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
add_test(NAME @STEM@_offline COMMAND $<TARGET_FILE:test_@STEM@>)
""".replace("@STEM@", stem).replace("@EXT@", lang).replace(
        "@LANG@", "CXX" if lang == "cpp" else "C").replace(
        "@STD@", "cxx_std_20" if lang == "cpp" else "c_std_11").replace(
        "@GFX_BLOCK@", gfx_block)


def scaffold_new_mod(
    mod_id: str,
    out_dir: Path,
    *,
    lang: str = "c",
    with_paradox_mod: bool = False,
    author: str = "ModAuthor",
    display_name: str | None = None,
    template: str = "basic",
    profile: str = "lite",
    min_api_version: int | None = None,
    early_init: bool = False,
) -> dict[str, Any]:
    mod_id = mod_id.strip().lower()
    if not MOD_ID_RE.fullmatch(mod_id) or mod_id.endswith("."):
        raise ValueError("插件 ID 须为 2 至 64 位字母、数字、点、下划线或短横线，首位为字母或数字，末尾不能是点")
    if lang not in ("c", "cpp") or template not in _TEMPLATES:
        raise ValueError("未知的插件语言或工程模板")
    if profile not in ("lite", "heavy"):
        raise ValueError("未知编译档位")
    if min_api_version is None:
        resolved_min_api = 2 if (profile == "heavy" or early_init or template == "gfx") else 1
    else:
        if type(min_api_version) is not int or min_api_version not in (1, 2):
            raise ValueError("min_api_version 仅支持 1 或 2")
        resolved_min_api = min_api_version
    if early_init and resolved_min_api < 2:
        raise ValueError("early_init 依赖 API v2，min_api_version 必须为 2")
    stem = re.sub(r"[.-]", "_", mod_id)
    if re.fullmatch(r"con|prn|aux|nul|com[1-9]|lpt[1-9]", stem):
        raise ValueError("请避开 Windows 保留文件名")
    if template == "gui" and (len(mod_id) > 63 or
                              re.fullmatch(r"con|prn|aux|nul|com[1-9]|lpt[1-9]", mod_id.split(".")[0])):
        raise ValueError("GUI 内容包 ID 最多 63 个字符，且不能是保留文件名")
    title = (display_name or "").strip() or mod_id
    author = author.strip() or "ModAuthor"
    for name, value, limit in (("显示名称", title, 255), ("作者", author, 127)):
        if not value.isprintable() or len(value.encode()) > limit:
            raise ValueError(f"{name}含控制字符或超过 {limit} 个 UTF-8 字节")
    parent = out_dir.resolve()
    root = parent / stem
    if os.path.lexists(root):
        raise FileExistsError(f"工程路径已存在，未覆盖任何文件。请更换 ID 或输出目录。{root}")
    files = _project_files(
        mod_id, stem, title, author, template, lang, with_paradox_mod,
        min_api_version=resolved_min_api, early_init=bool(early_init), profile=profile,
    )
    label, caps, sections = _TEMPLATES[template]
    tasks = []
    for name, action in (("Build", "--plugin"), ("Check", "--check-project"),
                         ("Test", "--test-plugin"), ("Debug", "--prepare-debug")):
        tasks.append({"label": "V3MF " + name, "type": "process", "command": "python",
                      "args": ["-B", "-X", "utf8", "${env:V3MF_SDK}/tools/v3mf_build.py",
                               action, "${workspaceFolder}", "--werror"], "problemMatcher": []})
    if profile == "heavy":
        files["CMakeLists.txt"] = _cmake_project(stem, lang, template=template)
        tasks[:3] = [
            {"label": "V3MF Configure", "type": "process", "command": "cmake",
             "args": ["-S", ".", "-B", ".local/build", "-DCMAKE_BUILD_TYPE=Release"]},
            {"label": "V3MF Build", "type": "process", "command": "cmake", "dependsOn": "V3MF Configure",
             "args": ["--build", ".local/build", "--config", "Release"]},
            {"label": "V3MF Check", "type": "process", "command": "python",
             "args": ["-B", "-X", "utf8", "${env:V3MF_SDK}/tools/v3mf_build.py", "--check-plugin",
                      ".local/build/plugin"]},
            {"label": "V3MF CTest", "type": "process", "command": "ctest", "dependsOn": "V3MF Build",
             "args": ["--test-dir", ".local/build", "-C", "Release", "--output-on-failure"]},
        ]
    files[".vscode/tasks.json"] = json.dumps({"version": "2.0.0", "tasks": tasks}, indent=2) + "\n"
    files[".vscode/launch.json"] = json.dumps({"version": "0.2.0", "configurations": [{
        "type": "cppvsdbg", "request": "launch", "name": "V3MF offline", "preLaunchTask": "V3MF Debug",
        "program": "${workspaceFolder}/.local/debug/test_plugin.exe", "cwd": "${workspaceFolder}",
    }]}, indent=2) + "\n"
    files[".vscode/c_cpp_properties.json"] = json.dumps({"version": 4, "configurations": [{
        "name": "V3MF", "includePath": ["${env:V3MF_SDK}/include", "${env:V3MF_SDK}/sdk", "${workspaceFolder}/native"],
        "cStandard": "c11", "cppStandard": "c++20",
    }]}, indent=2) + "\n"
    files[".gitignore"] = ".local/\n*.dll\n*.pdb\n*.obj\n*.lib\n*.exp\n"
    setup = "、".join(f"`[{x}] enabled=1`" for x in sections) or "无需额外服务"
    build_steps = ("""cmake -S . -B .local/build -DCMAKE_BUILD_TYPE=Release
cmake --build .local/build --config Release
ctest --test-dir .local/build -C Release --output-on-failure""" if profile == "heavy" else
                   """python -B -X utf8 "$env:V3MF_SDK/tools/v3mf_build.py" --plugin . --werror""")
    package = ".local/build/plugin" if profile == "heavy" else "native"
    files["README_CN.md"] = f"""# {title}

`{mod_id}` 使用{label}模板（最低 API v{resolved_min_api}，early_init={'是' if early_init else '否'}）。申请的接口权限为 {', '.join(caps) or '无'}。{setup}。在游戏中加载 DLL 仍需单独审核授权。
在克隆仓库的 `src/framework/` 目录设置 `$env:V3MF_SDK = (Get-Location).Path`，进入本工程目录后执行下列命令。

```powershell
{build_steps}
python -B -X utf8 "$env:V3MF_SDK/tools/v3mf_build.py" --check-plugin {package}
python -B -X utf8 "$env:V3MF_SDK/tools/v3mf_build.py" --test-plugin . --werror
```

仅对可信源码运行测试。离线测试会执行本工程的入口和状态命令，不启动游戏。可在测试入口中注册模拟服务。
VS Code 继承 `V3MF_SDK` 后，安装 C/C++ 扩展，用 F5 调试离线入口。发布时带上 `{package}/` 下的 DLL、plugin.json 和相关内容包，省略测试与调试产物。更新 DLL 后重新审核。
"""
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent) as staging:
        project = Path(staging) / stem
        for rel, text in files.items():
            path = project / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8-sig" if rel.endswith(".yml") else "utf-8", newline="\n")
        project.rename(root)
    return {
        "ok": True,
        "mod_id": mod_id,
        "profile": profile,
        "mod_root": str(root),
        "lang": lang,
        "template": template,
        "min_api_version": resolved_min_api,
        "early_init": bool(early_init),
        "capabilities": list(caps),
        "services": list(sections),
        "with_paradox_mod": with_paradox_mod,
        "created_files": [str(root / name) for name in files],
    }


# ---------------------------------------------------------------------------
# 延迟加载事务性目录迁移引擎（稀疏检出防护：严禁顶层 import v3_migrate）
# ---------------------------------------------------------------------------

def _locate_v3_migrate_script(script_path: Path | None = None) -> Path:
    if script_path is not None:
        candidate = Path(script_path)
    else:
        env_path = os.environ.get("V3MF_MIGRATE_SCRIPT")
        if env_path:
            candidate = Path(env_path)
        else:
            candidate = _repo_root().parent.parent / "scripts" / "v3_migrate.py"
    try:
        info = candidate.lstat()
    except OSError as exc:
        raise FileNotFoundError(
            f"未找到迁移引擎 scripts/v3_migrate.py（探测路径: {candidate}）。"
            "当前可能处于 src/framework 稀疏检出或独立运行包环境，请使用完整仓库执行 migrate；"
            "status / list-plugins / doctor / new-mod / GUI 等其他命令不受影响。"
        ) from exc
    reparse_flag = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x0400)
    if stat.S_ISLNK(info.st_mode) or (getattr(info, "st_file_attributes", 0) & reparse_flag) or not stat.S_ISREG(info.st_mode):
        raise FileNotFoundError(f"迁移引擎路径不是常规文件或为重解析点，已拒绝加载: {candidate}")
    return candidate


def _load_v3_migrate_module(script_path: Path | None = None):
    import importlib.util

    located = _locate_v3_migrate_script(script_path)
    spec = importlib.util.spec_from_file_location("v3_migrate_lazy", located)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"无法为迁移引擎创建模块加载规格: {located}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def run_migrate(
    action: str,
    *,
    game_dir: Path | None = None,
    binaries: Path | None = None,
    target_root: str | None = None,
    package_dir: Path | None = None,
    previous_sums: Path | None = None,
    legacy_loader_sha256: list[str] | None = None,
    legacy_loader_sums: Path | None = None,
    backup_root: Path | None = None,
    preserve_version_dll_as: str | None = None,
    state_file: Path | None = None,
    script_path: Path | None = None,
) -> dict[str, Any]:
    if action not in ("plan", "apply", "resume", "rollback", "status"):
        raise ValueError(f"未知 migrate 子动作: {action!r}")
    mod = _load_v3_migrate_module(script_path=script_path)
    resolved_bins = mod.resolve_binaries_dir(game_dir, binaries)
    if action == "plan":
        return mod.run_plan(
            resolved_bins,
            target_root=target_root,
            package_dir=package_dir,
            previous_sums=previous_sums,
            legacy_loader_sha256=legacy_loader_sha256,
            legacy_loader_sums=legacy_loader_sums,
            backup_root=backup_root,
            preserve_version_dll_as=preserve_version_dll_as,
            state_file=state_file,
        )
    if action == "apply":
        return mod.run_apply(
            resolved_bins,
            target_root=target_root,
            package_dir=package_dir,
            previous_sums=previous_sums,
            legacy_loader_sha256=legacy_loader_sha256,
            legacy_loader_sums=legacy_loader_sums,
            backup_root=backup_root,
            preserve_version_dll_as=preserve_version_dll_as,
            state_file=state_file,
        )
    if action == "resume":
        return mod.run_resume(resolved_bins, target_root=target_root, state_file=state_file)
    if action == "rollback":
        return mod.run_rollback(resolved_bins, target_root=target_root, state_file=state_file)
    return mod.run_status(resolved_bins, target_root=target_root, state_file=state_file)


def format_migrate_text(result: dict[str, Any]) -> str:
    lines = [
        f"[migrate {result.get('command', '?')}] status={result.get('status')} "
        f"phase={result.get('phase')} exit_code={result.get('exit_code')}"
    ]
    if result.get("target_root"):
        lines.append(f"  target_root: {result['target_root']}")
    if result.get("backup_dir"):
        lines.append(f"  backup_dir: {result['backup_dir']}")
    conflicts = result.get("conflicts") or []
    if conflicts:
        lines.append(f"  unresolved_conflicts ({len(conflicts)}):")
        for c in conflicts:
            lines.append(f"    - {c.get('relative_path')} -> {c.get('conflict_copy_path')}")
    reapprove = result.get("reapproval_required") or []
    if reapprove:
        lines.append(
            f"  reapproval_required ({len(reapprove)}) — 请迁移后通过 trust-plugin 或管理器 GUI 重新审核 trust/ 授权:"
        )
        for item in reapprove:
            label = item.get("plugin_id") or item.get("relative_path")
            lines.append(f"    - {label} ({item.get('reason')})")
    for err in result.get("errors") or []:
        lines.append(f"  error [{err.get('code')}]: {err.get('message')}")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# 外部远程注入器（64 位安全实现，解决 kernelbase/kernel32 偏移与 UAF 防护）
# ---------------------------------------------------------------------------

PROCESS_CREATE_THREAD = 0x0002
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_OPERATION = 0x0008
PROCESS_VM_WRITE = 0x0020
PROCESS_VM_READ = 0x0010
MEM_COMMIT = 0x1000
MEM_RESERVE = 0x2000
MEM_RELEASE = 0x8000
PAGE_READWRITE = 0x04
WAIT_OBJECT_0 = 0x00000000
WAIT_TIMEOUT = 0x00000102
TH32CS_SNAPMODULE = 0x00000008
TH32CS_SNAPMODULE32 = 0x00000010
GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT = 0x00000002
GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 0x00000004


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD),
        ("th32ModuleID", wintypes.DWORD),
        ("th32ProcessID", wintypes.DWORD),
        ("GlblcntUsage", wintypes.DWORD),
        ("ProccntUsage", wintypes.DWORD),
        ("modBaseAddr", ctypes.c_void_p),
        ("modBaseSize", wintypes.DWORD),
        ("hModule", wintypes.HMODULE),
        ("szModule", wintypes.WCHAR * 256),
        ("szExePath", wintypes.WCHAR * 260),
    ]


def _snapshot_modules(pid: int) -> dict[str, tuple[int, str]]:
    """返回 {小写模块名: (64位基址, 完整路径)}。"""
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    k32.Module32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
    k32.Module32FirstW.restype = wintypes.BOOL
    k32.Module32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
    k32.Module32NextW.restype = wintypes.BOOL
    k32.CloseHandle.argtypes = [wintypes.HANDLE]

    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    if snap == wintypes.HANDLE(-1).value or not snap:
        err = ctypes.get_last_error()
        raise OSError(f"CreateToolhelp32Snapshot 失败 (PID={pid}, WinError={err})")
    modules: dict[str, tuple[int, str]] = {}
    try:
        me = MODULEENTRY32W()
        me.dwSize = ctypes.sizeof(MODULEENTRY32W)
        ok = k32.Module32FirstW(snap, ctypes.byref(me))
        while ok:
            base = int(me.modBaseAddr or 0)
            name = me.szModule.lower()
            modules[name] = (base, me.szExePath)
            ok = k32.Module32NextW(snap, ctypes.byref(me))
    finally:
        k32.CloseHandle(snap)
    return modules


def inject_dll(pid: int, dll_path: Path | None = None, timeout_ms: int = 15000) -> dict[str, Any]:
    """向正在运行的 64 位 victoria3.exe 安全注入宿主 DLL。"""
    if sys.platform != "win32":
        raise RuntimeError("远程注入仅支持 Windows 平台。")
    if ctypes.sizeof(ctypes.c_void_p) != 8:
        raise RuntimeError("必须使用 64 位 Python 执行远程注入。")

    if dll_path is None:
        dll_path = _repo_root() / "dist" / FRAMEWORK_DLL_NAME
    dll_path = dll_path.resolve()
    if not dll_path.is_file():
        raise FileNotFoundError(f"找不到要注入的 DLL: {dll_path}")

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    k32.OpenProcess.restype = wintypes.HANDLE
    k32.QueryFullProcessImageNameW.argtypes = [
        wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)
    ]
    k32.QueryFullProcessImageNameW.restype = wintypes.BOOL
    k32.IsWow64Process.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.BOOL)]
    k32.IsWow64Process.restype = wintypes.BOOL
    k32.GetModuleHandleW.argtypes = [wintypes.LPCWSTR]
    k32.GetModuleHandleW.restype = wintypes.HMODULE
    k32.GetProcAddress.argtypes = [wintypes.HMODULE, ctypes.c_char_p]
    k32.GetProcAddress.restype = ctypes.c_void_p
    k32.GetModuleHandleExW.argtypes = [wintypes.DWORD, ctypes.c_void_p, ctypes.POINTER(wintypes.HMODULE)]
    k32.GetModuleHandleExW.restype = wintypes.BOOL
    k32.GetModuleFileNameW.argtypes = [wintypes.HMODULE, wintypes.LPWSTR, wintypes.DWORD]
    k32.GetModuleFileNameW.restype = wintypes.DWORD
    k32.VirtualAllocEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wintypes.DWORD, wintypes.DWORD]
    k32.VirtualAllocEx.restype = ctypes.c_void_p
    k32.VirtualFreeEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wintypes.DWORD]
    k32.VirtualFreeEx.restype = wintypes.BOOL
    k32.WriteProcessMemory.argtypes = [
        wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)
    ]
    k32.WriteProcessMemory.restype = wintypes.BOOL
    k32.CreateRemoteThread.argtypes = [
        wintypes.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
        ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)
    ]
    k32.CreateRemoteThread.restype = wintypes.HANDLE
    k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    k32.WaitForSingleObject.restype = wintypes.DWORD
    k32.CloseHandle.argtypes = [wintypes.HANDLE]

    access = (
        PROCESS_CREATE_THREAD
        | PROCESS_QUERY_INFORMATION
        | PROCESS_VM_OPERATION
        | PROCESS_VM_WRITE
        | PROCESS_VM_READ
    )
    h_proc = k32.OpenProcess(access, False, pid)
    if not h_proc:
        raise OSError(f"OpenProcess 失败 (PID={pid}, WinError={ctypes.get_last_error()})")

    try:
        # 校验为 64 位进程
        is_wow64 = wintypes.BOOL(False)
        if not k32.IsWow64Process(h_proc, ctypes.byref(is_wow64)):
            raise OSError(f"IsWow64Process 失败 (WinError={ctypes.get_last_error()})")
        if is_wow64.value:
            raise RuntimeError("目标进程是 32 位 WOW64 进程，拒绝注入。")

        # 校验进程映像名为 victoria3.exe
        img_buf = ctypes.create_unicode_buffer(1024)
        img_len = wintypes.DWORD(len(img_buf))
        if not k32.QueryFullProcessImageNameW(h_proc, 0, img_buf, ctypes.byref(img_len)):
            raise OSError(f"QueryFullProcessImageNameW 失败 (WinError={ctypes.get_last_error()})")
        if Path(img_buf.value).name.lower() != "victoria3.exe":
            raise RuntimeError(f"目标进程不是 victoria3.exe，而是 {img_buf.value}")

        remote_mods = _snapshot_modules(pid)
        target_dll_name = dll_path.name.lower()
        if target_dll_name in remote_mods:
            base, full = remote_mods[target_dll_name]
            return {
                "ok": True,
                "already_loaded": True,
                "pid": pid,
                "dll": str(dll_path),
                "remote_base": f"0x{base:x}",
                "remote_path": full,
            }

        # 动态解析 LoadLibraryW 真实所属模块（kernel32.dll 或 kernelbase.dll）
        local_k32 = k32.GetModuleHandleW("kernel32.dll")
        if not local_k32:
            raise OSError("本地 GetModuleHandleW(kernel32.dll) 失败")
        local_loadlib = k32.GetProcAddress(local_k32, b"LoadLibraryW")
        if not local_loadlib:
            raise OSError("本地 GetProcAddress(LoadLibraryW) 失败")

        owner_hmod = wintypes.HMODULE()
        if not k32.GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            ctypes.c_void_p(local_loadlib),
            ctypes.byref(owner_hmod),
        ):
            raise OSError(f"GetModuleHandleExW 定位 LoadLibraryW 所属模块失败 (WinError={ctypes.get_last_error()})")

        owner_buf = ctypes.create_unicode_buffer(512)
        k32.GetModuleFileNameW(owner_hmod, owner_buf, len(owner_buf))
        owner_name = Path(owner_buf.value).name.lower()
        offset = int(local_loadlib) - int(owner_hmod.value)

        if owner_name not in remote_mods:
            raise RuntimeError(f"目标进程缺少 {owner_name}，无法计算远端 LoadLibraryW 地址。")
        remote_owner_base = remote_mods[owner_name][0]
        remote_loadlib = remote_owner_base + offset

        payload = (str(dll_path) + "\x00").encode("utf-16le")
        remote_mem = k32.VirtualAllocEx(h_proc, None, len(payload), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)
        if not remote_mem:
            raise OSError(f"VirtualAllocEx 失败 (WinError={ctypes.get_last_error()})")

        can_free_remote_mem = True
        h_thread = None
        try:
            written = ctypes.c_size_t(0)
            if not k32.WriteProcessMemory(h_proc, remote_mem, payload, len(payload), ctypes.byref(written)) or written.value != len(payload):
                raise OSError(f"WriteProcessMemory 失败 (WinError={ctypes.get_last_error()})")

            tid = wintypes.DWORD(0)
            h_thread = k32.CreateRemoteThread(
                h_proc,
                None,
                0,
                ctypes.c_void_p(remote_loadlib),
                remote_mem,
                0,
                ctypes.byref(tid),
            )
            if not h_thread:
                raise OSError(f"CreateRemoteThread 失败 (WinError={ctypes.get_last_error()})")

            wait_rc = k32.WaitForSingleObject(h_thread, timeout_ms)
            if wait_rc != WAIT_OBJECT_0:
                # 关键安全护栏：超时或失败时绝不释放远端内存，防止远端线程醒来后 UAF！
                can_free_remote_mem = False
                if wait_rc == WAIT_TIMEOUT:
                    raise TimeoutError(
                        f"等待远端 LoadLibraryW 线程超时 ({timeout_ms}ms)。为防止 UAF，已故意保留远端参数缓冲。"
                    )
                raise RuntimeError(f"WaitForSingleObject 返回异常状态 0x{wait_rc:x}，已跳过 VirtualFreeEx。")
        finally:
            if h_thread:
                k32.CloseHandle(h_thread)
            if can_free_remote_mem and remote_mem:
                k32.VirtualFreeEx(h_proc, remote_mem, 0, MEM_RELEASE)

        # 使用 Toolhelp32 快照确认 64 位模块基址（绝不使用截断的 32 位 GetExitCodeThread）
        after_mods = _snapshot_modules(pid)
        if target_dll_name not in after_mods:
            raise RuntimeError(f"远端线程已结束，但快照中未发现已加载的 {dll_path.name}（可能被杀软拦截或 DllMain 返回 FALSE）。")
        base, full = after_mods[target_dll_name]
        return {
            "ok": True,
            "already_loaded": False,
            "pid": pid,
            "dll": str(dll_path),
            "loadlib_owner": owner_name,
            "remote_base": f"0x{base:x}",
            "remote_path": full,
        }
    finally:
        k32.CloseHandle(h_proc)


# ---------------------------------------------------------------------------
# 全中文 Tkinter/ttk 图形界面
# ---------------------------------------------------------------------------

def _error_log_tool():
    if __package__:
        from . import v3mf_error_log
    else:
        import v3mf_error_log
    return v3mf_error_log


def launch_gui() -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    root = tk.Tk()
    root.title("V3ModFramework 管理器 v1.0")
    root.geometry("990x690")
    root.minsize(860, 580)

    style = ttk.Style(root)
    try:
        style.theme_use("vista")
    except tk.TclError:
        pass

    game_dir_var = tk.StringVar(value="")
    detected = find_game_dir()
    if detected:
        game_dir_var.set(str(detected))
    status_text_var = tk.StringVar(value="等待探测环境...")
    mode_var = tk.StringVar(value="auto")

    new_id_var = tk.StringVar(value="author.my_v3_mod")
    new_name_var = tk.StringVar(value="我的原生插件")
    new_author_var = tk.StringVar(value="ModAuthor")
    new_lang_var = tk.StringVar(value="cpp")
    new_profile_var = tk.StringVar(value="lite")
    new_early_var = tk.BooleanVar(value=False)
    new_out_var = tk.StringVar(value=str(_repo_root() / ".local" / "mods"))
    new_with_pdx_var = tk.BooleanVar(value=True)
    inject_pid_var = tk.StringVar(value="")

    # 顶部路径与状态条
    top_frame = ttk.Frame(root, padding=10)
    top_frame.pack(fill="x")
    ttk.Label(top_frame, text="游戏目录:").pack(side="left")
    ttk.Entry(top_frame, textvariable=game_dir_var).pack(side="left", fill="x", expand=True, padx=6)

    def browse_game_dir() -> None:
        chosen = filedialog.askdirectory(title="选择《维多利亚 3》安装根目录")
        if chosen:
            game_dir_var.set(chosen)
            refresh_status()

    ttk.Button(top_frame, text="浏览...", command=browse_game_dir).pack(side="left", padx=2)
    ttk.Button(top_frame, text="刷新状态", command=lambda: refresh_status()).pack(side="left", padx=2)

    status_banner = ttk.Label(root, textvariable=status_text_var, padding=(12, 4), relief="groove")
    status_banner.pack(fill="x", padx=10, pady=(0, 6))

    notebook = ttk.Notebook(root)
    notebook.pack(fill="both", expand=True, padx=10, pady=4)

    # 日志输出区
    log_frame = ttk.LabelFrame(root, text="操作日志", padding=6)
    log_frame.pack(fill="x", padx=10, pady=(0, 10))
    log_box = tk.Text(log_frame, height=8, wrap="word")
    log_box.pack(fill="x")

    def append_log(msg: str) -> None:
        log_box.insert("end", msg + "\n")
        log_box.see("end")

    # Tab 1: 安装与卸载
    tab_install = ttk.Frame(notebook, padding=12)
    notebook.add(tab_install, text="安装与卸载")

    ttk.Label(tab_install, text="自动检测优先沿用内置框架。旧版 V3Performance 使用链式安装。").pack(anchor="w")
    mode_row = ttk.Frame(tab_install, padding=(0, 8))
    mode_row.pack(anchor="w")
    ttk.Radiobutton(mode_row, text="自动检测 (推荐)", variable=mode_var, value="auto").pack(side="left", padx=8)
    ttk.Radiobutton(mode_row, text="V3Performance 共存链式模式 (chain)", variable=mode_var, value="chain").pack(side="left", padx=8)
    ttk.Radiobutton(mode_row, text="独立代理直启模式 (standalone)", variable=mode_var, value="standalone").pack(side="left", padx=8)

    btn_row = ttk.Frame(tab_install, padding=(0, 12))
    btn_row.pack(anchor="w")

    def do_install() -> None:
        gdir = Path(game_dir_var.get().strip())
        try:
            receipt = install_framework(gdir, mode=mode_var.get())
            if receipt.get("already_installed"):
                messagebox.showinfo("内置框架", "已检测到标准包内置框架，可以直接管理插件。")
                refresh_status()
                return
            append_log(f"[安装成功] 模式={receipt['mode']}，目标={receipt['installed_dll']}")
            messagebox.showinfo("安装完成", f"已按 {receipt['mode']} 模式安装成功！")
            refresh_status()
        except Exception as exc:
            append_log(f"[安装失败] {exc}")
            messagebox.showerror("安装失败", str(exc))

    def do_uninstall() -> None:
        gdir = Path(game_dir_var.get().strip())
        if not messagebox.askyesno("确认卸载", "确定无痕卸载 V3ModFramework 并还原安装前配置吗？（不会删除插件与存档）"):
            return
        try:
            res = uninstall_framework(gdir)
            for act in res["actions"]:
                append_log(f"[卸载] {act}")
            messagebox.showinfo("卸载完成", "\n".join(res["actions"]))
            refresh_status()
        except Exception as exc:
            append_log(f"[卸载失败] {exc}")
            messagebox.showerror("卸载失败", str(exc))

    ttk.Button(btn_row, text="一键安装框架", command=do_install).pack(side="left", padx=6)
    ttk.Button(btn_row, text="无痕卸载还原", command=do_uninstall).pack(side="left", padx=6)

    # Tab 2: 插件与播放集
    tab_plugins = ttk.Frame(notebook, padding=10)
    notebook.add(tab_plugins, text="插件与播放集")

    mod_scan = tk.BooleanVar()
    summary = tk.StringVar()
    plugin_rows: dict[str, dict[str, Any]] = {}
    game_when_scanned = ""
    sources = {"primary": "标准目录", "legacy": "旧目录", "override": "自定义目录", "mod": "播放集"}
    states = {"READY": "可加载", "LOADED": "成功", "SKIPPED": "跳过", "FAILED": "失败", "FAULTED": "异常"}

    def status_name(state: str | None, reason: str, dep: str) -> str:
        label = states.get(state, "无记录")
        if reason:
            label = _REASONS.get(reason, reason)
        return f"{label} · {dep}" if dep else label

    ttk.Label(tab_plugins, textvariable=summary).pack(anchor="w", pady=(0, 5))
    table = ttk.Frame(tab_plugins)
    table.pack(fill="both", expand=True)
    columns = (("id", "插件 ID", 188), ("ver", "版本", 72), ("source", "来源", 92),
               ("enabled", "开关", 55), ("next", "下次预计", 210), ("last", "最近记录", 220))
    plugin_tree = ttk.Treeview(table, columns=[c[0] for c in columns], show="headings",
                               selectmode="browse", height=7)
    for col, title, width in columns:
        plugin_tree.heading(col, text=title)
        plugin_tree.column(col, width=width, anchor="w")
    scroll = ttk.Scrollbar(table, orient="vertical", command=plugin_tree.yview)
    plugin_tree.configure(yscrollcommand=scroll.set)
    scroll.pack(side="right", fill="y")
    plugin_tree.pack(fill="both", expand=True)
    plugin_tree.tag_configure("problem", foreground="#A13620")
    plugin_tree.tag_configure("inactive", foreground="#626262")

    def refresh_plugins() -> None:
        nonlocal game_when_scanned
        game_when_scanned = ""
        plugin_tree.delete(*plugin_tree.get_children())
        plugin_rows.clear()
        gdir_str = game_dir_var.get().strip()
        if not gdir_str:
            summary.set("请选择游戏目录")
            return
        try:
            data = list_plugins(Path(gdir_str))
        except OSError as exc:
            summary.set(f"读取插件配置失败，{exc}")
            return
        game_when_scanned = gdir_str
        mod_scan.set(data["scan_enabled_mods"])
        mode = "内置" if data["bundled"] else "独立 / 链式"
        state = "已启用" if data["host_enabled"] else "已关闭"
        if data["bundle_present"] and not data["third_party_enabled"]:
            state = "仅启用官方插件"
        summary.set(f"{mode}框架{state}    "
                    f"预计加载 {len(data['load_order'])} / {len(data['plugins'])}    "
                    f"同名覆盖 {len(data['shadowed'])}    拒绝 {len(data['rejected'])}    "
                    "双击查看文件、依赖和原因。更改在重启游戏后生效。")
        order = {pid: i for i, pid in enumerate(data["load_order"], 1)}
        for p in data["plugins"]:
            if "reason" in p:  # Rejected DLLs have a separate, read-only row below.
                continue
            upcoming = status_name(p["predicted_status"], p["skip_reason"], p["blocked_by"])
            if not p["skip_reason"] and p["id"] in order:
                upcoming = f"{order[p['id']]}. {upcoming}"
            last = status_name(p["last_state"], p["last_reason"], p["last_blocked_by"])
            phase = {"early": "早期", "main": "常规", None: "跳过"}[p["planned_phase"]]
            p["details"] = [
                p["dll_path"], f"下次预计  {upcoming}", f"最近记录  {last}",
                f"依赖  {', '.join(p['dependencies']) or '无'}",
                f"可选前置  {', '.join(p['optional_dependencies']) or '无'}",
                f"预计初始化  {phase}    最低 API  {p['min_api_version']}",
                f"游戏版本  {p['game_builds']}", f"SHA-256  {p['sha256']}",
                f"授权  {_REASONS[p['trust']]}    构建  {p['build_id'] or '未知'}",
                f"申请  {', '.join(p['requested_capabilities'] or []) or '无'}",
                f"已授予  {', '.join(p['granted_capabilities']) or '无'}",
                f"隔离  {p['quarantine'] or '无'}",
            ]
            tag = "problem" if p["last_state"] in ("FAILED", "FAULTED") else (
                "inactive" if p["skip_reason"] else "")
            row = plugin_tree.insert("", "end", values=(
                p["id"], p["version"], sources[p["host_source"]], "开" if p["configured_enabled"] else "关", upcoming, last,
            ), tags=(tag,))
            plugin_rows[row] = p
        for p in data["shadowed"] + data["rejected"]:
            reason = p.get("reason")
            label = ("被同名覆盖" if not reason else "校验失败" if reason == "sha256" else "拒绝加载")
            p["details"] = [p["dll_path"], label, str(reason or p.get("overridden_by"))]
            row = plugin_tree.insert("", "end", values=(
                p.get("id") or Path(p["dll_path"]).name, p.get("version", ""), sources[p["host_source"]],
                "—", label, "—",
            ), tags=("problem" if reason else "inactive",))
            plugin_rows[row] = p
        for issue in data["issues"]:
            append_log(f"[插件警告] {issue}")

    def plugin_details(event=None) -> None:
        sel = plugin_tree.selection()
        if sel:
            p = plugin_rows[sel[0]]
            messagebox.showinfo(p.get("id", "插件详情"), "\n".join(p["details"]))

    def toggle_selected(enable: bool) -> None:
        sel = plugin_tree.selection()
        if game_when_scanned != game_dir_var.get().strip():
            refresh_plugins()
            return
        if not sel:
            return
        p = plugin_rows[sel[0]]
        if "configured_enabled" not in p or p["skip_reason"] == "file_disabled":
            plugin_details()
            return
        try:
            toggle_plugin(Path(game_when_scanned), p["id"], enable)
            append_log(f"[插件] 已{'启用' if enable else '禁用'} {p['id']}，重启游戏生效")
            refresh_plugins()
        except (OSError, ValueError) as exc:
            messagebox.showerror("操作失败", str(exc))

    def edit_trust() -> None:
        selected = plugin_tree.selection()
        if game_when_scanned != game_dir_var.get().strip():
            refresh_plugins()
            return
        if not selected:
            messagebox.showinfo("插件授权", "请先选择要审核的 DLL。")
            return
        p = plugin_rows[selected[0]]
        if "order_index" not in p or "trust" not in p:
            plugin_details()
            return
        dialog = tk.Toplevel(root)
        dialog.title("权限与信任")
        dialog.transient(root)
        dialog.resizable(False, False)
        panel = ttk.Frame(dialog, padding=16)
        panel.pack(fill="both", expand=True)
        ttk.Label(panel, text=f"{p['id']}   {p['version']}   {sources[p['host_source']]}",
                  wraplength=540).pack(anchor="w")
        ttk.Label(panel, text=p["dll_path"], wraplength=540).pack(anchor="w", pady=(4, 0))
        ttk.Label(panel, text=f"游戏构建  {p['build_id'] or '未知'}    {_REASONS[p['trust']]}").pack(anchor="w")
        digest = ttk.Entry(panel, width=68)
        digest.insert(0, p["sha256"])
        digest.configure(state="readonly")
        digest.pack(fill="x", pady=6)
        ttk.Label(panel, foreground="#A13620", wraplength=540, text=(
            "授权允许这份 DLL 在游戏进程中运行。即使不勾选任何权限，它仍能执行原生代码。"
            "下列选项仅限制框架接口，请先独立核对文件来源和 SHA-256。")).pack(anchor="w")
        choices = {}
        for name in p["requested_capabilities"] or []:
            var = tk.BooleanVar(dialog, name in p["granted_capabilities"])
            choices[name] = var
            ttk.Checkbutton(panel, text=f"{name}    {_CAPS[name]}", variable=var).pack(anchor="w")
        if not choices:
            ttk.Label(panel, text="未申请受控接口" if p["requested_capabilities"] == [] else "声明无效").pack(anchor="w")
        if p["quarantine"]:
            q = p["quarantine"]
            stage = "加载期间进程中断或仍在加载" if q["stage"] == "startup" else q["stage"]
            ttk.Label(panel, text=f"已隔离    {stage}   {q.get('code', '')}", foreground="#A13620").pack(anchor="w")

        def decide(action: str) -> None:
            caps = ",".join(k for k, v in choices.items() if v.get()) or "none"
            prompt = {
                "trust-plugin": f"确认允许此 DLL 执行并授予 {caps} 权限？已有隔离会保留。",
                "revoke-plugin": "撤销当前路径上的授权？已在运行的 DLL 需退出游戏后才会停止。",
                "clear-quarantine": "仅解除这份 DLL 的隔离？若有有效授权，下次启动将再次尝试加载。",
            }[action]
            if not messagebox.askyesno("确认操作", prompt, parent=dialog, default="no"):
                return
            try:
                plugin_decision(Path(game_when_scanned), p["id"], action, p["sha256"],
                                allow=caps, reviewed=p)
                append_log(f"[插件] {p['id']} {action}，重启生效")
            except (OSError, ValueError) as exc:
                messagebox.showerror("未更改授权", str(exc), parent=dialog)
            dialog.destroy()
            refresh_plugins()

        buttons = ttk.Frame(panel)
        buttons.pack(fill="x", pady=(12, 0))
        for label, action in (("授权所选权限", "trust-plugin"), ("撤销授权", "revoke-plugin"),
                              ("解除隔离", "clear-quarantine")):
            button = ttk.Button(buttons, text=label, command=lambda a=action: decide(a))
            if (p["official"] and action != "clear-quarantine") or (
                    action == "clear-quarantine" and not p["quarantine"]) or (
                    action == "trust-plugin" and p["trust"] in ("unknown_build", "invalid_capabilities")):
                button.state(["disabled"])
            button.pack(side="left", padx=(0, 6))
        ttk.Button(buttons, text="取消", command=dialog.destroy).pack(side="right")
        dialog.grab_set()

    def change_mod_scan() -> None:
        if game_when_scanned and game_when_scanned == game_dir_var.get().strip():
            try:
                ini = _framework_dir(Path(game_when_scanned)) / "framework.ini"
                _set_ini_key(ini, "discovery", "scan_enabled_mods", "1" if mod_scan.get() else "0")
            except (OSError, ValueError) as exc:
                messagebox.showerror("操作失败", str(exc))
        refresh_plugins()

    plugin_tree.bind("<Double-1>", plugin_details)
    plugin_tree.bind("<Return>", plugin_details)
    pbtn_row = ttk.Frame(tab_plugins, padding=(0, 6))
    pbtn_row.pack(fill="x")
    ttk.Button(pbtn_row, text="刷新", command=refresh_plugins).pack(side="left")
    ttk.Button(pbtn_row, text="详情", command=plugin_details).pack(side="left", padx=4)
    ttk.Button(pbtn_row, text="启用选中", command=lambda: toggle_selected(True)).pack(side="left")
    ttk.Button(pbtn_row, text="禁用选中", command=lambda: toggle_selected(False)).pack(side="left", padx=4)
    ttk.Button(pbtn_row, text="权限与信任…", command=edit_trust).pack(side="left", padx=4)
    ttk.Checkbutton(pbtn_row, text="扫描已启用 Mod 的原生 DLL", variable=mod_scan,
                    command=change_mod_scan).pack(side="left", padx=4)

    def show_mods_popup() -> None:
        info = list_mods(find_user_dir())
        active = info["active_playset"]["name"] if info["active_playset"] else "未检测到"
        paths = info["content_load_enabled_paths"]
        lines = [f"启动清单 content_load.json 中有 {len(paths)} 个已启用 Mod",
                 "插件发现以此清单和播放集扫描开关为准。"]
        lines.extend(f"- {path}" for path in paths)
        lines.extend(["", f"启动器数据库中的播放集  {active}，已启用 {len(info['enabled_mods'])} 个 Mod"])
        for m in info["enabled_mods"]:
            tag = " [含原生DLL]" if m["has_native_dll"] else ""
            lines.append(f"- {m['name']}{tag}")
        messagebox.showinfo("播放集 Mod 列表（只读）", "\n".join(lines))

    ttk.Button(pbtn_row, text="查看当前播放集 (只读)", command=show_mods_popup).pack(side="right", padx=4)

    try:
        _error_log_tool().add_tab(notebook, find_user_dir() / "logs")
    except ImportError:
        append_log("脚本错误分析模块不可用，请检查 tools/v3mf_error_log.py。")

    # Tab 3: 新建 Mod 脚手架
    tab_new = ttk.Frame(notebook, padding=12)
    notebook.add(tab_new, text="新建 Mod 脚手架")

    grid = ttk.Frame(tab_new)
    grid.pack(fill="x")
    fields = [
        ("插件 ID (如 author.my_mod):", new_id_var),
        ("显示名称:", new_name_var),
        ("作者:", new_author_var),
        ("输出父目录:", new_out_var),
    ]
    for r, (label, var) in enumerate(fields):
        ttk.Label(grid, text=label).grid(row=r, column=0, sticky="w", pady=4)
        ttk.Entry(grid, textvariable=var, width=52).grid(row=r, column=1, sticky="we", padx=8, pady=4)
    grid.columnconfigure(1, weight=1)

    opt_row = ttk.Frame(tab_new, padding=(0, 8))
    opt_row.pack(anchor="w")
    ttk.Label(opt_row, text="语言:").pack(side="left")
    ttk.Radiobutton(opt_row, text="C++20", variable=new_lang_var, value="cpp").pack(side="left", padx=8)
    ttk.Radiobutton(opt_row, text="C11", variable=new_lang_var, value="c").pack(side="left", padx=8)
    ttk.Label(opt_row, text="档位:").pack(side="left", padx=(12, 0))
    ttk.Radiobutton(opt_row, text="Lite (Zig)", variable=new_profile_var, value="lite").pack(side="left", padx=6)
    ttk.Radiobutton(opt_row, text="Heavy (CMake/CTest)", variable=new_profile_var, value="heavy").pack(side="left", padx=6)
    ttk.Checkbutton(opt_row, text="早期初始化 (API v2)", variable=new_early_var).pack(side="left", padx=8)
    ttk.Checkbutton(opt_row, text="同时生成配套 P 社普通 Mod 目录结构", variable=new_with_pdx_var).pack(side="left", padx=8)

    template_row = ttk.Frame(tab_new)
    template_row.pack(anchor="w", pady=4)
    ttk.Label(template_row, text="工程模板").pack(side="left")
    template_choice = ttk.Combobox(template_row, state="readonly", width=42, values=[
        f"{name} · {label}（权限 {', '.join(caps) or '无'}）"
        for name, (label, caps, _) in _TEMPLATES.items()])
    template_choice.current(0)
    template_choice.pack(side="left", padx=8)

    def do_scaffold() -> None:
        try:
            res = scaffold_new_mod(
                new_id_var.get(),
                Path(new_out_var.get()),
                lang=new_lang_var.get(),
                profile=new_profile_var.get(),
                template=template_choice.get().split()[0],
                early_init=new_early_var.get(),
                with_paradox_mod=new_with_pdx_var.get(),
                author=new_author_var.get(),
                display_name=new_name_var.get(),
            )
            append_log(f"[脚手架] 已生成 {len(res['created_files'])} 个文件到: {res['mod_root']}")
            messagebox.showinfo("生成成功", f"已创建 Mod 工程:\n{res['mod_root']}")
        except Exception as exc:
            append_log(f"[脚手架失败] {exc}")
            messagebox.showerror("生成失败", str(exc))

    ttk.Button(tab_new, text="一键生成 DLL Mod 模板", command=do_scaffold).pack(anchor="w", pady=8)

    # Tab 4: 编译与远程注入
    tab_tools = ttk.Frame(notebook, padding=12)
    notebook.add(tab_tools, text="编译与远程注入")

    def run_build_all() -> None:
        script = _repo_root() / "tools" / "v3mf_build.py"
        append_log("[编译] 正在启动 v3mf_build.py --all ...")
        proc = subprocess.run(
            [sys.executable, str(script), "--all"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        append_log(proc.stdout.strip() or f"(退出码={proc.returncode})")

    ttk.Button(tab_tools, text="一键编译宿主、示例并运行测试", command=run_build_all).pack(anchor="w", pady=6)

    inj_row = ttk.Frame(tab_tools, padding=(0, 12))
    inj_row.pack(anchor="w")
    ttk.Label(inj_row, text="victoria3.exe PID:").pack(side="left")
    ttk.Entry(inj_row, textvariable=inject_pid_var, width=16).pack(side="left", padx=6)

    def do_inject() -> None:
        try:
            pid = int(inject_pid_var.get().strip())
            res = inject_dll(pid)
            append_log(f"[注入成功] PID={pid}, 基址={res['remote_base']}")
            messagebox.showinfo("注入成功", f"已加载到基址 {res['remote_base']}")
        except Exception as exc:
            append_log(f"[注入失败] {exc}")
            messagebox.showerror("注入失败", str(exc))

    ttk.Button(inj_row, text="远程注入宿主 DLL", command=do_inject).pack(side="left", padx=6)

    def refresh_status() -> None:
        env = detect_environment(game_dir_var.get().strip() or None, calc_sha256=False)
        if not env.get("found"):
            status_text_var.set(env.get("error", "未检测到游戏"))
            refresh_plugins()
            return
        v3p_str = "已检测到 V3Performance（推荐共存模式）" if env["v3performance"]["installed"] else "未检测到 V3Performance（独立代理模式）"
        if env["v3performance"]["bundled"]:
            v3p_str = "V3Performance 内置框架"
        fw_str = "已安装" if (env["framework_dll_installed"] or env["install_receipt"]) else "未安装"
        status_text_var.set(
            f"版本: {env['game_version']}  |  Build ID: {env['build_id'] or '未知'}  |  {v3p_str}  |  框架: {fw_str}"
        )
        refresh_plugins()

    refresh_status()
    root.mainloop()
    return 0


# ---------------------------------------------------------------------------
# CLI 入口
# ---------------------------------------------------------------------------

def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="v3mf_manager.py",
        description="V3ModFramework 图形/CLI 全功能管理器与 DLL Mod 脚手架工具",
    )
    sub = parser.add_subparsers(dest="command")

    p_status = sub.add_parser("status", help="探测游戏版本、Build ID、V3Performance 与框架安装状态")
    p_status.add_argument("--game-dir", type=str, default=None)
    p_status.add_argument("--no-sha256", action="store_true")

    p_install = sub.add_parser("install", help="安装 V3ModFramework（自动检测 V3Performance 共存）")
    p_install.add_argument("--game-dir", type=str, required=True)
    p_install.add_argument("--mode", choices=["auto", "chain", "standalone"], default="auto")
    p_install.add_argument("--dist-dir", type=str, default=None)

    p_uninstall = sub.add_parser("uninstall", help="根据 install_receipt.json 无痕卸载并还原")
    p_uninstall.add_argument("--game-dir", type=str, required=True)

    p_migrate = sub.add_parser("migrate", help="延迟调用 scripts/v3_migrate.py 执行事务性目录迁移/演练/恢复/回滚")
    p_migrate.add_argument("action", choices=["plan", "apply", "resume", "rollback", "status"])
    p_migrate.add_argument("--game-dir", type=Path, default=None, help="Victoria 3 游戏根目录或 binaries/ 目录")
    p_migrate.add_argument("--binaries", type=Path, default=None, help="Victoria 3 binaries/ 目录（与 --game-dir 二选一）")
    p_migrate.add_argument("--target-root", choices=["V3Performance", "V3ModFramework"], default=None)
    p_migrate.add_argument("--package", type=Path, default=None, help="解压后的标准发行包根目录（含 SHA256SUMS.txt）")
    p_migrate.add_argument("--previous-sums", type=Path, default=None, help="旧安装对应的 SHA256SUMS.txt")
    p_migrate.add_argument("--legacy-loader-sha256", action="append", default=[], help="可信旧版 V3PerformanceLoader.dll SHA-256")
    p_migrate.add_argument("--legacy-loader-sums", type=Path, default=None, help="含 V3PerformanceLoader.dll 的历史 SHA256SUMS.txt")
    p_migrate.add_argument("--backup-root", type=Path, default=None, help="游戏目录外的 S1 备份目录")
    p_migrate.add_argument("--preserve-version-dll-as", type=str, default=None, help="保留现有第三方 version.dll 的安全伙伴文件名")
    p_migrate.add_argument("--state-file", type=Path, default=None, help="覆盖 .migration_state.json 路径")
    p_migrate.add_argument("--format", choices=["json", "text"], default="json")
    p_migrate.add_argument("--json", action="store_true", dest="as_json", help="输出机器可读 JSON（等同 --format json）")

    p_mods = sub.add_parser("list-mods", help="只读读取 launcher-v2.sqlite 播放集与已启用 Mod")
    p_mods.add_argument("--user-dir", type=str, default=None)

    errors = sub.add_parser("script-errors", help="离线分析日志，输出脱敏的错误统计和条目")
    source = errors.add_mutually_exclusive_group()
    source.add_argument("--user-dir", help="游戏用户目录，默认使用现有用户目录探测规则")
    source.add_argument("--logs-dir", type=Path, help="包含 error.log 及轮转段的目录")
    source.add_argument("--log", type=Path, help="单独分析一份已关闭的 .log 文件")
    errors.add_argument("--format", choices=("json", "markdown"), default="json", help="脱敏报告格式")
    errors.add_argument("--report", type=Path, help="同时写入指定的新文件，不覆盖已有内容")

    p_plugins = sub.add_parser("list-plugins", help="列出框架插件并执行安全检查与 DAG 依赖拓扑排序")
    p_plugins.add_argument("--game-dir", type=str, required=True)
    p_plugins.add_argument("--user-dir", help="游戏 -userdir 指向的目录")
    p_plugins.add_argument("--mode", choices=("auto", "bundled", "standalone", "chain"), default="auto")

    p_debug = sub.add_parser("debug-plugin", help="只读检查插件副本、授权、服务和上次启动状态")
    p_debug.add_argument("plugin_id")
    p_debug.add_argument("--game-dir", type=Path, required=True)
    p_debug.add_argument("--user-dir", type=Path)
    p_debug.add_argument("--dll", type=Path, help="比对本地编译产物的 SHA-256")
    p_debug.add_argument("--log-lines", type=int, default=0, help="可选，显示最近 1 至 100 条同 ID 历史日志，仅限本机查看")

    p_doctor = sub.add_parser("doctor", help="只读离线健康诊断（D001..D014）")
    p_doctor.add_argument("--game-dir", type=str, required=True)
    p_doctor.add_argument("--user-dir", type=str, default=None)
    p_doctor.add_argument("--format", choices=["json", "text"], default="text")
    p_doctor.add_argument("--report", type=str, default=None)

    for name, help_text in (("trust-plugin", "审核并授权指定 DLL"),
                            ("revoke-plugin", "撤销当前插件文件的授权"),
                            ("clear-quarantine", "解除故障隔离，保留授权状态")):
        decision = sub.add_parser(name, help=help_text)
        decision.add_argument("plugin_id")
        decision.add_argument("--game-dir", required=True)
        decision.add_argument("--user-dir")
        decision.add_argument("--mode", choices=("auto", "bundled", "standalone", "chain"), default="auto")
        decision.add_argument("--sha256", required=True, help="已核对的完整 DLL SHA-256")
        if name == "trust-plugin":
            decision.add_argument("--allow", required=True, help="以逗号分隔的权限列表，或 none")

    p_toggle = sub.add_parser("toggle-plugin", help="启用或禁用指定插件")
    p_toggle.add_argument("plugin_id", type=str)
    p_toggle.add_argument("--game-dir", type=str, required=True)
    grp = p_toggle.add_mutually_exclusive_group(required=True)
    grp.add_argument("--enable", action="store_true")
    grp.add_argument("--disable", action="store_true")

    p_new = sub.add_parser("new-mod", help="一键新建开箱即用的 DLL Mod 工程脚手架")
    p_new.add_argument("mod_id", nargs="?", default=None, type=str)
    p_new.add_argument("--id", dest="mod_id_opt", type=str, default=None)
    p_new.add_argument("--out", type=str, required=True)
    p_new.add_argument("--profile", choices=["lite", "heavy"], default="lite")
    p_new.add_argument("--lang", choices=["c", "cpp"], default="c")
    p_new.add_argument("--with-paradox-mod", action="store_true")
    p_new.add_argument("--template", choices=list(_TEMPLATES), default="basic")
    p_new.add_argument("--min-api-version", type=int, choices=[1, 2], default=None,
                       help="最低宿主 API 版本（1 或 2；heavy 档位、gfx 模板与 --early-init 默认为 2）")
    p_new.add_argument("--early-init", action="store_true",
                       help="声明 V3MF_FLAG_EARLY_INIT（两阶段早期初始化，要求 API v2）")
    p_new.add_argument("--author", type=str, default="ModAuthor")
    p_new.add_argument("--name", type=str, default=None)

    p_inj = sub.add_parser("inject", help="向正在运行的 64 位 victoria3.exe 安全注入宿主 DLL")
    p_inj.add_argument("--pid", type=int, required=True)
    p_inj.add_argument("--dll", type=str, default=None)
    p_inj.add_argument("--timeout-ms", type=int, default=15000)

    return parser


def main(argv: list[str] | None = None) -> int:
    raw_argv = sys.argv[1:] if argv is None else argv
    if not raw_argv:
        return launch_gui()

    parser = build_parser()
    args = parser.parse_args(raw_argv)

    try:
        if args.command == "status":
            res = detect_environment(args.game_dir, calc_sha256=not args.no_sha256)
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0 if res.get("found") else 1

        if args.command == "install":
            res = install_framework(
                Path(args.game_dir),
                mode=args.mode,
                dist_dir=Path(args.dist_dir) if args.dist_dir else None,
            )
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "uninstall":
            res = uninstall_framework(Path(args.game_dir))
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "migrate":
            res = run_migrate(
                args.action,
                game_dir=args.game_dir,
                binaries=args.binaries,
                target_root=args.target_root,
                package_dir=args.package,
                previous_sums=args.previous_sums,
                legacy_loader_sha256=args.legacy_loader_sha256,
                legacy_loader_sums=args.legacy_loader_sums,
                backup_root=args.backup_root,
                preserve_version_dll_as=args.preserve_version_dll_as,
                state_file=args.state_file,
            )
            use_json = args.as_json or args.format == "json"
            if use_json:
                print(json.dumps(res, ensure_ascii=False, indent=2))
            else:
                print(format_migrate_text(res), end="")
            return int(res.get("exit_code", 1))

        if args.command == "list-mods":
            res = list_mods(find_user_dir(args.user_dir))
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "script-errors":
            analyzer = _error_log_tool()
            source = args.log or args.logs_dir or find_user_dir(args.user_dir) / "logs"
            analysis = analyzer.analyze(source, single=args.log is not None)
            rendered = analysis.render(args.format)
            if args.report:
                analyzer.save_report(args.report, rendered)
            print(rendered, end="")
            return 0

        if args.command == "list-plugins":
            bundled = None if args.mode == "auto" else args.mode == "bundled"
            res = list_plugins(Path(args.game_dir), find_user_dir(args.user_dir), bundled=bundled)
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "debug-plugin":
            report = debug_plugin(args.game_dir, args.plugin_id, user_dir=args.user_dir,
                                  dll=args.dll, log_lines=args.log_lines)
            print(json.dumps(report, ensure_ascii=False, indent=2))
            chosen = report["selected"]
            return 0 if chosen and chosen.get("matches_build", True) else 1

        if args.command == "doctor":
            ud = Path(args.user_dir) if args.user_dir else None
            report = run_doctor(Path(args.game_dir), user_dir=ud)
            rendered = (
                json.dumps(report, ensure_ascii=False, indent=2) + "\n"
                if args.format == "json"
                else format_doctor_text(report)
            )
            if args.report:
                Path(args.report).write_text(rendered, encoding="utf-8")
            print(rendered, end="")
            return 0 if report["ok"] else 1

        if args.command in ("trust-plugin", "revoke-plugin", "clear-quarantine"):
            res = plugin_decision(Path(args.game_dir), args.plugin_id, args.command, args.sha256,
                                  allow=getattr(args, "allow", None), user_dir=find_user_dir(args.user_dir),
                                  bundled=None if args.mode == "auto" else args.mode == "bundled")
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "toggle-plugin":
            res = toggle_plugin(Path(args.game_dir), args.plugin_id, enable=bool(args.enable))
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "new-mod":
            chosen_id = args.mod_id or args.mod_id_opt
            if not chosen_id:
                raise ValueError("new-mod 需要指定 mod_id（位置参数或 --id）")
            res = scaffold_new_mod(
                chosen_id,
                Path(args.out),
                lang=args.lang,
                template=args.template,
                profile=args.profile,
                min_api_version=args.min_api_version,
                early_init=bool(args.early_init),
                with_paradox_mod=bool(args.with_paradox_mod),
                author=args.author,
                display_name=args.name,
            )
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "inject":
            res = inject_dll(
                args.pid,
                dll_path=Path(args.dll) if args.dll else None,
                timeout_ms=args.timeout_ms,
            )
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        parser.print_help()
        return 1
    except Exception as exc:
        print(json.dumps({"ok": False, "error": str(exc)}, ensure_ascii=False, indent=2), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
