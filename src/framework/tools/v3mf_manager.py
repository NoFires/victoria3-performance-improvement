#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
V3ModFramework (V3MF) 图形界面 / CLI 全功能管理器与 DLL Mod 脚手架工具。

零第三方 pip 依赖：
- 无参数运行：启动全中文 Tkinter/ttk 图形管理器
- 带子命令运行：作为无头 CLI 执行（status / install / uninstall / list-mods / list-plugins / toggle-plugin / new-mod / inject）

严格红线：
- 打开 launcher-v2.sqlite 强制只读 URI (`?mode=ro`)，失败回退临时副本，绝不在用户目录产生写锁。
- 检测到 V3Performance v0.5.4+ 时自动进入无缝共存模式，绝不覆盖 binaries/version.dll 或 V3Performance 文件。
- 远程注入器动态定位 LoadLibraryW 所属真实模块（kernel32.dll / kernelbase.dll），
  使用 CreateToolhelp32Snapshot 校验 64 位模块基址，并在超时时严禁 VirtualFreeEx。
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
from fnmatch import fnmatchcase
import hashlib
import heapq
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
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
HOST_API_VERSION = 1
HOST_MANIFEST_SIZE = 72  # sizeof(V3MF_PluginManifest) on x64, checked in pe_inspect.c
V3MF_FLAG_REQUIRE_BUILD = 1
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


def parse_pe_summary(pe_path: Path) -> dict[str, Any]:
    """解析 PE64 的 Build ID、导出列表与可选的 v3mf_plugin_manifest。"""
    data = pe_path.read_bytes()
    data_len = len(data)
    if data_len < 0x100 or data[0:2] != b"MZ":
        raise ValueError(f"不是有效的 PE 文件: {pe_path}")

    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew < 0x40 or e_lfanew + 24 > data_len or data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        raise ValueError(f"无效 PE 头: {pe_path}")

    file_hdr_off = e_lfanew + 4
    _, num_sections, time_date_stamp, _, _, size_opt_hdr, _ = struct.unpack_from(
        "<HHIIIHH", data, file_hdr_off
    )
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
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        entry = sec_off + i * 40
        if entry + 40 > data_len:
            break
        vsize, va, raw_size, raw_ptr = struct.unpack_from("<IIII", data, entry + 8)
        sections.append((va, vsize, raw_ptr, raw_size))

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
                            exports[name] = sym_rva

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
                manifest = {
                    "struct_size": struct_size,
                    "flags": flags,
                    "min_api_version": min_api,
                    "id": _read_cstr(data, _va_to_offset(id_va, image_base, sections, data_len), 128),
                    "version": _read_cstr(data, _va_to_offset(ver_va, image_base, sections, data_len), 64),
                    "author": _read_cstr(data, _va_to_offset(author_va, image_base, sections, data_len), 128),
                    "description": _read_cstr(data, _va_to_offset(desc_va, image_base, sections, data_len), 512),
                    "game_builds": _read_cstr(data, _va_to_offset(builds_va, image_base, sections, data_len), 256)
                    if builds_va
                    else None,
                    "dependencies": _read_cstr(data, _va_to_offset(deps_va, image_base, sections, data_len), 256)
                    if deps_va
                    else None,
                    "capabilities": _read_cstr(data, _va_to_offset(caps_va, image_base, sections, data_len), 128)
                    if caps_va
                    else None,
                }

    return {
        "time_date_stamp": time_date_stamp,
        "size_of_image": size_of_image,
        "build_id": f"{time_date_stamp:08x}-{size_of_image:x}",
        "exports": list(exports.keys()),
        "manifest": manifest,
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
    candidates: list[Path] = []
    if override:
        candidates.append(Path(override))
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
    if override:
        return Path(override)
    return None


def find_user_dir(override: str | None = None) -> Path:
    if override:
        return Path(override)
    env_dir = os.environ.get("VIC3_USER_DIR")
    if env_dir:
        return Path(env_dir)
    return Path.home() / "Documents" / "Paradox Interactive" / "Victoria 3"


def detect_v3performance(game_dir: Path) -> dict[str, Any]:
    binaries = game_dir / "binaries"
    v3p_dir = binaries / "V3Performance"
    has_dll = (v3p_dir / "V3Performance.dll").is_file()
    has_play = (v3p_dir / "Play.exe").is_file()
    chain_txt = v3p_dir / "chain_dll.txt"
    chain_val = ""
    if chain_txt.is_file():
        chain_val = chain_txt.read_text(encoding="utf-8-sig", errors="ignore").strip()
    return {
        "installed": has_dll or has_play,
        "dir": str(v3p_dir),
        "has_v3p_dll": has_dll,
        "has_play_exe": has_play,
        "chain_dll_txt": chain_val,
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
    branch_file = game_dir / "caligula_branch.txt"
    fw_dir = binaries / "V3ModFramework"
    receipt_path = fw_dir / RECEIPT_FILE

    game_version = "unknown"
    if branch_file.is_file():
        game_version = branch_file.read_text(encoding="utf-8-sig", errors="ignore").strip()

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
        "exe_exists": exe_path.is_file(),
        "game_version": game_version,
        "build_id": build_id,
        "exe_sha256": exe_sha256,
        "v3performance": v3p,
        "framework_dll_installed": (binaries / FRAMEWORK_DLL_NAME).is_file(),
        "version_dll_exists": (binaries / VERSION_PROXY_NAME).is_file(),
        "version_orig_exists": (binaries / VERSION_ORIG_NAME).is_file(),
        "install_receipt": receipt,
        "recommended_mode": "chain" if v3p["installed"] else "standalone",
    }


# ---------------------------------------------------------------------------
# INI 安全更新助手
# ---------------------------------------------------------------------------

def _ini_value_and_comment(raw: str) -> tuple[str, str]:
    """Match sdk/v3mf_ini.h: quotes protect delimiters, unquoted comments follow whitespace."""
    raw = raw.strip(" \t")
    if raw.startswith(("'", '"')):
        value, _, tail = raw[1:].partition(raw[0])
        tail = tail.lstrip(" \t")
        return value, tail if tail.startswith(("#", ";")) else ""
    comment = re.search(r"(?:^|[ \t])[;#]", raw)
    if comment:
        return raw[:comment.start()].rstrip(" \t"), raw[comment.start():].lstrip(" \t")
    return raw, ""


def _set_ini_key(ini_path: Path, section: str, key: str, value: str) -> None:
    lines: list[str] = []
    if ini_path.is_file():
        lines = ini_path.read_text(encoding="utf-8-sig", errors="replace").splitlines()

    sec_header = f"[{section}]"
    # The host reads the last plugin setting, while proxy_version.c reads the first chain key.
    plugins = section.lower() == "plugins"
    in_section = False
    sec_end = -1
    match = -1
    for idx, line in enumerate(lines):
        stripped = line.strip()
        if plugins and stripped.startswith("[") and "]" in stripped:
            in_section = stripped[1:stripped.index("]")].strip().lower() == "plugins"
        elif not plugins and stripped.startswith("[") and stripped.endswith("]"):
            if in_section:
                break
            in_section = stripped.lower() == sec_header.lower()
        if not in_section:
            continue
        sec_end = idx + 1
        if stripped.startswith(("[", "#", ";")) or "=" not in stripped:
            continue
        if stripped.split("=", 1)[0].strip().lower() == key.lower():
            match = idx
            if not plugins:
                break

    new_entry = f"{key} = {value}"
    if match != -1:
        if plugins:
            _, comment = _ini_value_and_comment(lines[match].split("=", 1)[1])
            if comment:
                new_entry += " " + comment
        lines[match] = new_entry
    elif sec_end == -1:
        if lines and lines[-1].strip():
            lines.append("")
        lines.append(sec_header)
        lines.append(new_entry)
    else:
        lines.insert(sec_end, new_entry)

    ini_path.parent.mkdir(parents=True, exist_ok=True)
    ini_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _get_ini_key(ini_path: Path, section: str, key: str, default: str = "") -> str:
    if not ini_path.is_file():
        return default
    cur_sec = ""
    for line in ini_path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith(("#", ";")):
            continue
        if stripped.startswith("[") and stripped.endswith("]"):
            cur_sec = stripped[1:-1].strip()
            continue
        if cur_sec.lower() == section.lower() and "=" in stripped:
            k_part, v_part = stripped.split("=", 1)
            if k_part.strip().lower() == key.lower():
                return v_part.strip()
    return default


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


def _dll_has_v3mf_api(dll_path: Path) -> bool:
    try:
        info = parse_pe_summary(dll_path)
        return "v3mf_get_api" in info["exports"]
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

    v3p = detect_v3performance(game_dir)
    if mode == "auto":
        chosen_mode = "chain" if v3p["installed"] else "standalone"
    elif mode in ("chain", "standalone"):
        chosen_mode = mode
    else:
        raise ValueError(f"未知安装模式: {mode}")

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


def list_mods(user_dir: Path) -> dict[str, Any]:
    db_path = user_dir / "launcher-v2.sqlite"
    content_load_path = user_dir / "content_load.json"
    result: dict[str, Any] = {
        "user_dir": str(user_dir),
        "active_playset": None,
        "playsets": [],
        "enabled_mods": [],
        "content_load_enabled_paths": [],
    }

    if content_load_path.is_file():
        try:
            cl = json.loads(content_load_path.read_text(encoding="utf-8-sig"))
            for item in cl.get("enabledMods", []):
                p = item.get("path") if isinstance(item, dict) else None
                if isinstance(p, str):
                    result["content_load_enabled_paths"].append(p)
        except (OSError, json.JSONDecodeError):
            pass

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
                    native_dir = Path(dir_path) / "native"
                    if native_dir.is_dir():
                        native_dlls = [p.name for p in sorted(native_dir.glob("*.dll"))]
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
    if not raw:
        return []
    if isinstance(raw, list):
        return [str(x).strip() for x in raw if str(x).strip()]
    if isinstance(raw, str):
        return [x.strip() for x in re.split(r"[;,\s]+", raw) if x.strip()]
    return []


def toposort_plugins(plugins: list[dict[str, Any]]) -> tuple[list[str], list[str]]:
    """对插件执行 DAG 依赖拓扑排序（大小写不敏感匹配并迭代剪枝缺失依赖，对齐 host_core.c）。"""
    by_key: dict[str, dict[str, Any]] = {p["id"].lower(): p for p in plugins if p.get("id")}
    active_keys: set[str] = set(by_key.keys())
    issues: list[str] = []

    # Iterative fixed-point pruning of plugins with missing dependencies (matches host_core.c).
    changed = True
    while changed:
        changed = False
        for key in sorted(list(active_keys)):
            p = by_key[key]
            for dep in p.get("dependencies", []):
                dep_key = dep.lower()
                if dep_key not in active_keys:
                    issues.append(f"插件 {p['id']} 缺少前置依赖: {dep}")
                    active_keys.remove(key)
                    changed = True
                    break

    in_deg: dict[str, int] = {k: 0 for k in active_keys}
    adj: dict[str, list[str]] = {k: [] for k in active_keys}
    for key in sorted(active_keys):
        seen_deps: set[str] = set()
        for dep in by_key[key].get("dependencies", []):
            dep_key = dep.lower()
            if dep_key in seen_deps:
                continue
            seen_deps.add(dep_key)
            adj[dep_key].append(key)
            in_deg[key] += 1

    # Like host_core.c, reconsider the earliest discovered ready candidate after every load.
    priority = {key: i for i, key in enumerate(by_key)}
    queue = [(priority[k], k) for k, deg in in_deg.items() if deg == 0]
    heapq.heapify(queue)
    order_keys: list[str] = []
    while queue:
        _, cur = heapq.heappop(queue)
        order_keys.append(cur)
        for nxt in adj[cur]:
            in_deg[nxt] -= 1
            if in_deg[nxt] == 0:
                heapq.heappush(queue, (priority[nxt], nxt))

    if len(order_keys) != len(active_keys):
        cycle_nodes = sorted(by_key[k]["id"] for k in (active_keys - set(order_keys)))
        issues.append(f"检测到循环依赖: {', '.join(cycle_nodes)}")

    return [by_key[k]["id"] for k in order_keys], issues


def _ini_bool(raw: str, default: bool) -> bool:
    low = raw.lower()
    if low in ("1", "true", "yes", "on"):
        return True
    if low in ("0", "false", "no", "off"):
        return False
    return default


def _parse_ini_diagnostics(ini_path: Path) -> tuple[list[str], dict[str, dict[str, str]]]:
    """Return syntax warnings and the effective host settings for framework.ini."""
    warnings: list[str] = []
    settings: dict[str, dict[str, str]] = {}
    if not ini_path.is_file():
        return warnings, settings
    cur_sec = ""
    for line_no, raw_line in enumerate(
        ini_path.read_text(encoding="utf-8-sig", errors="replace").splitlines(), 1
    ):
        stripped = raw_line.strip()
        if not stripped or stripped.startswith(("#", ";")):
            continue
        if stripped.startswith("["):
            if "]" not in stripped:
                warnings.append(f"framework.ini:{line_no} section header missing ']': {stripped[:60]}")
                continue
            cur_sec = stripped[1:stripped.index("]")].strip().lower()
            continue
        if "=" not in stripped:
            warnings.append(f"framework.ini:{line_no} ignored line without '=': {stripped[:60]}")
            continue
        k_part, v_part = stripped.split("=", 1)
        if k_part.strip():
            settings.setdefault(cur_sec, {})[k_part.strip().lower()] = _ini_value_and_comment(v_part)[0]
    return warnings, settings


def _build_filter_matches(build_list: str, game_version: str, build_id: str | None) -> bool:
    if not build_list or build_list.strip() == "*":
        return True
    for raw_tok in re.split(r"[;,\s]+", build_list):
        tok = raw_tok.strip()
        if not tok:
            continue
        # The host recognizes * and ? only. Treat [ literally, even in a glob.
        pattern = tok.lower().replace("[", "[[]")
        for candidate in (game_version, build_id or ""):
            if candidate and fnmatchcase(candidate.lower(), pattern):
                return True
    return False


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


def _derive_plugin_id(dll_path: Path) -> str:
    stem = dll_path.name
    for suffix in (".dll.disabled", ".dll"):
        if stem.lower().endswith(suffix):
            stem = stem[: -len(suffix)]
            break
    out = re.sub(r"[^a-z0-9._-]", "_", stem.lower())
    return out or "unnamed_plugin"


def _inspect_plugin_candidate(
    dll: Path,
    pj_meta: dict[str, Any] | None,
    source: str,
    from_global: bool,
    warnings: list[str],
) -> dict[str, Any]:
    meta = pj_meta if isinstance(pj_meta, dict) else {}
    pe_manifest: dict[str, Any] | None = None
    pe_exports: list[str] = []
    pe_error: str | None = None
    try:
        pe_summary = parse_pe_summary(dll)
        pe_manifest = pe_summary.get("manifest")
        pe_exports = list(pe_summary.get("exports") or [])
    except Exception as exc:
        pe_error = str(exc)
        warnings.append(f"无法解析 PE {dll.name}: {exc}")

    pid = (
        (pe_manifest or {}).get("id")
        or meta.get("id")
        or _derive_plugin_id(dll)
    )
    deps = _split_deps((pe_manifest or {}).get("dependencies"))
    for extra_dep in _split_deps(meta.get("dependencies")):
        if extra_dep.lower() not in {d.lower() for d in deps}:
            deps.append(extra_dep)

    expected_sha = str(meta.get("dll_sha256", "")).lower().strip()
    actual_sha = _sha256_file(dll).lower()
    sha_ok = (not expected_sha) or (expected_sha == actual_sha)
    min_api = int((pe_manifest or {}).get("min_api_version") or 0)
    manifest_struct_size = int((pe_manifest or {}).get("struct_size") or 0)
    flags = int((pe_manifest or {}).get("flags") or 0)
    has_v3mf_load = "v3mf_plugin_load" in pe_exports
    has_v3nl_init = "V3NL_PluginInit" in pe_exports
    file_disabled = dll.name.lower().endswith(".dll.disabled")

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
        "version": (pe_manifest or {}).get("version") or meta.get("version") or "unknown",
        "author": (pe_manifest or {}).get("author") or meta.get("author") or "",
        "description": (pe_manifest or {}).get("description") or meta.get("description") or "",
        "game_builds": (pe_manifest or {}).get("game_builds") or meta.get("game_builds") or "*",
        "dependencies": deps,
        "dll_path": str(dll),
        "source": source,
        "from_global": from_global,
        "sha256": actual_sha,
        "sha256_ok": sha_ok,
        "enabled": enabled,
        "disabled_reason": disabled_reason,
        "has_pe_manifest": pe_manifest is not None,
        "manifest_struct_size": manifest_struct_size,
        "has_v3mf_load": has_v3mf_load,
        "has_v3nl_init": has_v3nl_init,
        "min_api_version": min_api,
        "manifest_flags": flags,
        "pe_error": pe_error,
        "disk_present": True,
        "runtime_loaded": None,
        "runtime_status": "disk_only",
    }


def _scan_plugin_dir(
    base_dir: Path,
    source: str,
    from_global: bool,
    depth: int,
    max_depth: int,
    out_active: list[dict[str, Any]],
    out_disabled_files: list[dict[str, Any]],
    out_overridden: list[dict[str, Any]],
    warnings: list[str],
) -> None:
    """Scan plugin directories matching host_core.c depth and deduplication rules."""
    if not base_dir.is_dir():
        return

    pj_path = base_dir / "plugin.json"
    pj_meta: dict[str, Any] | None = None
    json_dll_resolved: Path | None = None
    if pj_path.is_file():
        try:
            loaded = json.loads(pj_path.read_text(encoding="utf-8-sig"))
            if isinstance(loaded, dict):
                pj_meta = loaded
                rel_dll = pj_meta.get("dll")
                if isinstance(rel_dll, str) and rel_dll:
                    if not is_safe_rel_path(rel_dll):
                        warnings.append(f"拒绝不安全 plugin.json dll 路径: {pj_path} -> {rel_dll!r}")
                        pj_meta = None
                    else:
                        candidate = (base_dir / rel_dll.replace("\\", "/")).resolve()
                        if not candidate.is_relative_to(base_dir.resolve()):
                            warnings.append(f"拒绝越界 plugin.json dll 路径: {pj_path} -> {rel_dll!r}")
                            pj_meta = None
                        elif candidate.is_file() and candidate.name.lower().endswith((".dll", ".dll.disabled")):
                            json_dll_resolved = candidate
                            item = _inspect_plugin_candidate(candidate, pj_meta, source, from_global, warnings)
                            _register_discovered(item, out_active, out_disabled_files, out_overridden)
        except (OSError, json.JSONDecodeError) as exc:
            warnings.append(f"无法解析 {pj_path}: {exc}")

    try:
        entries = sorted(base_dir.iterdir(), key=lambda p: p.name.lower())
    except OSError as exc:
        warnings.append(f"无法读取插件目录 {base_dir}: {exc}")
        return

    for entry in entries:
        if entry.is_dir():
            if depth < max_depth:
                _scan_plugin_dir(
                    entry, source, from_global, depth + 1, max_depth,
                    out_active, out_disabled_files, out_overridden, warnings,
                )
            continue
        low_name = entry.name.lower()
        if not (low_name.endswith(".dll") or low_name.endswith(".dll.disabled")):
            continue
        if json_dll_resolved is not None and entry.resolve() == json_dll_resolved:
            continue
        use_meta = pj_meta if (pj_meta is not None and not pj_meta.get("dll")) else None
        item = _inspect_plugin_candidate(entry, use_meta, source, from_global, warnings)
        _register_discovered(item, out_active, out_disabled_files, out_overridden)


def _register_discovered(
    item: dict[str, Any],
    out_active: list[dict[str, Any]],
    out_disabled_files: list[dict[str, Any]],
    out_overridden: list[dict[str, Any]],
) -> None:
    # Rejected/disabled DLLs must never shadow a valid plugin of the same ID (matches pe_inspect/host_core).
    if not item["enabled"]:
        out_disabled_files.append(item)
        return
    key = item["id"].lower()
    for idx, existing in enumerate(out_active):
        if existing["id"].lower() != key:
            continue
        # host_core.c rule: global plugins/ > mod native/; later > earlier within same channel.
        if existing["from_global"] and not item["from_global"]:
            out_overridden.append({
                "id": item["id"],
                "dll_path": item["dll_path"],
                "source": item["source"],
                "overridden_by": existing["dll_path"],
            })
            return
        out_overridden.append({
            "id": existing["id"],
            "dll_path": existing["dll_path"],
            "source": existing["source"],
            "overridden_by": item["dll_path"],
        })
        # The replacement gets its own, later order_index in the host.
        out_active.pop(idx)
        out_active.append(item)
        return
    out_active.append(item)


def list_plugins(game_dir: Path, *, user_dir: Path | None = None) -> dict[str, Any]:
    """Discover plugins using the exact host_core.c precedence, depth, and disable rules."""
    binaries = game_dir / "binaries"
    fw_dir = binaries / "V3ModFramework"
    legacy_plugins_dir = fw_dir / "plugins"
    primary_plugins_dir = binaries / "V3Performance" / "plugins"
    ini_path = fw_dir / "framework.ini"
    bundled = (binaries / "V3Performance" / "V3ModFramework.dll").is_file()
    _, settings = _parse_ini_diagnostics(ini_path)
    framework_enabled = _ini_bool(settings.get("general", {}).get("enabled", ""), True)
    scan_enabled_mods = _ini_bool(settings.get("discovery", {}).get("scan_enabled_mods", ""), not bundled)

    plugin_ini_keys = settings.get("plugins", {})
    disabled_raw = plugin_ini_keys.get("disabled", "")
    disabled_set = {x.strip().lower() for x in re.split(r"[;,\s]+", disabled_raw) if x.strip()}

    crash_guard_path = fw_dir / ".crash_guard"
    crash_skip_id = ""
    if crash_guard_path.is_file():
        try:
            crash_skip_id = crash_guard_path.read_text(encoding="utf-8-sig", errors="replace").strip()
        except OSError:
            crash_skip_id = ""

    branch_file = game_dir / "caligula_branch.txt"
    game_version = (
        branch_file.read_text(encoding="utf-8-sig", errors="ignore").strip()
        if branch_file.is_file()
        else ""
    )
    exe_path = binaries / "victoria3.exe"
    build_id = parse_pe_build_id_fast(exe_path) if exe_path.is_file() else None

    active_cands: list[dict[str, Any]] = []
    disabled_files: list[dict[str, Any]] = []
    overridden: list[dict[str, Any]] = []
    security_warnings: list[str] = []
    scan_dirs: list[str] = []

    # Channel 1: legacy first, primary last so primary wins deduplication (matches host_core.c).
    for dir_path, source in (
        (legacy_plugins_dir, "legacy_plugins"),
        (primary_plugins_dir, "primary_plugins"),
    ):
        if dir_path.is_dir():
            scan_dirs.append(str(dir_path))
            _scan_plugin_dir(
                dir_path, source, True, 0, 1,
                active_cands, disabled_files, overridden, security_warnings,
            )

    # Channel 2: enabledMods from <user_dir>/content_load.json -> <mod>/native/ (depth 0 only).
    if user_dir is not None and scan_enabled_mods:
        cl_path = user_dir / "content_load.json"
        if cl_path.is_file():
            try:
                cl_data = json.loads(cl_path.read_text(encoding="utf-8-sig"))
                for item in cl_data.get("enabledMods", []) if isinstance(cl_data, dict) else []:
                    raw_mod = item.get("path") if isinstance(item, dict) else (item if isinstance(item, str) else None)
                    if not isinstance(raw_mod, str) or not raw_mod.strip():
                        continue
                    mod_path = Path(raw_mod)
                    if not mod_path.is_absolute():
                        mod_path = user_dir / raw_mod
                    native_dir = mod_path / "native"
                    if native_dir.is_dir():
                        scan_dirs.append(str(native_dir))
                        # host_core.c calls scan_dir_for_plugins(native_w, 0, depth=0), recursing once.
                        _scan_plugin_dir(
                            native_dir, "mod_native", False, 0, 1,
                            active_cands, disabled_files, overridden, security_warnings,
                        )
            except (OSError, json.JSONDecodeError) as exc:
                security_warnings.append(f"无法解析 {cl_path}: {exc}")

    # Apply read-only host_core.c pre-load gating checks.
    for p in active_cands:
        pid_low = p["id"].lower()
        key_disabled = not _ini_bool(plugin_ini_keys.get(pid_low, ""), True)
        if not framework_enabled:
            p["enabled"] = False
            p["disabled_reason"] = "framework_disabled"
        elif crash_skip_id and pid_low == crash_skip_id.lower():
            p["enabled"] = False
            p["disabled_reason"] = "crash_guard"
        elif pid_low in disabled_set:
            p["enabled"] = False
            p["disabled_reason"] = "ini_disabled_list"
        elif key_disabled:
            p["enabled"] = False
            p["disabled_reason"] = "ini_plugin_key"
        elif p["min_api_version"] > HOST_API_VERSION:
            p["enabled"] = False
            p["disabled_reason"] = "min_api_version"
        elif (p["manifest_flags"] & V3MF_FLAG_REQUIRE_BUILD) and (game_version or build_id):
            if not _build_filter_matches(p["game_builds"], game_version, build_id):
                p["enabled"] = False
                p["disabled_reason"] = "build_mismatch"

    plugins = active_cands + disabled_files
    enabled_for_dag = [p for p in plugins if p["enabled"]]
    load_order, dag_issues = toposort_plugins(enabled_for_dag)
    return {
        "plugins_dir": str(primary_plugins_dir if primary_plugins_dir.is_dir() else legacy_plugins_dir),
        "scan_dirs": scan_dirs,
        "scan_enabled_mods": scan_enabled_mods,
        "crash_guard_plugin": crash_skip_id or None,
        "runtime_status": "disk_only",
        "plugins": plugins,
        "overridden": overridden,
        "load_order": load_order,
        "issues": security_warnings + dag_issues,
    }


def toggle_plugin(game_dir: Path, plugin_id: str, enable: bool) -> dict[str, Any]:
    fw_dir = game_dir / "binaries" / "V3ModFramework"
    ini_path = fw_dir / "framework.ini"
    _ensure_default_framework_ini(ini_path)
    _, settings = _parse_ini_diagnostics(ini_path)
    plugin_ini_keys = settings.get("plugins", {})
    cur_raw = plugin_ini_keys.get("disabled", "")
    items = [x.strip() for x in re.split(r"[;,\s]+", cur_raw) if x.strip()]
    lower_map = {x.lower(): x for x in items}

    key_low = plugin_id.strip().lower()
    if enable:
        lower_map.pop(key_low, None)
        if not _ini_bool(plugin_ini_keys.get(key_low, ""), True):
            _set_ini_key(ini_path, "plugins", plugin_id.strip(), "1")
    else:
        lower_map[key_low] = plugin_id.strip()

    new_val = ",".join(sorted(lower_map.values()))
    _set_ini_key(ini_path, "plugins", "disabled", new_val)
    return {"ok": True, "plugin_id": plugin_id, "enabled": enable, "disabled_list": new_val}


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
    """Run read-only offline health diagnostics (D001..D012)."""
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
    fw_dir = binaries / "V3ModFramework"
    ini_path = fw_dir / "framework.ini"
    branch_file = game_dir / "caligula_branch.txt"
    game_ver = (
        branch_file.read_text(encoding="utf-8-sig", errors="ignore").strip()
        if branch_file.is_file()
        else "unknown"
    )
    build_id = parse_pe_build_id_fast(exe_path) if exe_path.is_file() else None

    # D001: game install
    if exe_path.is_file():
        add("D001", "game_install", "OK", f"version={game_ver}, build_id={build_id or 'unknown'}")
    else:
        add("D001", "game_install", "PROBLEM", "binaries/victoria3.exe missing", "Verify --game-dir.")

    # D002: entry and layout
    bundled_fw = binaries / "V3Performance" / "V3ModFramework.dll"
    chain_val = v3p["chain_dll_txt"]
    if v3p["installed"] and chain_val and not is_safe_rel_path(chain_val):
        add("D002", "entry_and_layout", "PROBLEM", f"unsafe chain_dll.txt entry: {chain_val!r}",
            "Use a single safe .dll filename with no path separators.")
    elif v3p["installed"]:
        layout = "bundled" if bundled_fw.is_file() else ("chained" if chain_val else "v3perf_no_fw")
        status = "OK" if (binaries / VERSION_PROXY_NAME).is_file() else "WARN"
        add("D002", "entry_and_layout", status,
            f"v3perf=yes, layout={layout}, version_dll={(binaries / VERSION_PROXY_NAME).is_file()}")
    elif (binaries / FRAMEWORK_DLL_NAME).is_file() or (fw_dir / RECEIPT_FILE).is_file():
        add("D002", "entry_and_layout", "OK", "standalone V3ModFramework detected")
    else:
        add("D002", "entry_and_layout", "WARN", "no V3Performance or V3ModFramework entry detected",
            "Install V3Performance (recommended) or run v3mf_manager.py install.")

    # D003: foreign proxy DLLs next to victoria3.exe
    foreign = [n for n in FOREIGN_PROXY_NAMES if (binaries / n).is_file()] if binaries.is_dir() else []
    if foreign:
        add("D003", "foreign_proxies", "WARN", f"other proxy DLLs present: {', '.join(foreign)}",
            "Check for hook conflicts if crashes occur.")
    else:
        add("D003", "foreign_proxies", "OK", "no other common proxy DLLs next to victoria3.exe")

    listing = list_plugins(game_dir, user_dir=user_dir)
    plugins = listing["plugins"]

    # D004: plugin manifests & hashes
    manifest_problems: list[str] = []
    manifest_warns: list[str] = []
    for p in plugins:
        if p["pe_error"]:
            manifest_problems.append(f"{p['id']}: PE error")
        elif p["disabled_reason"] == "missing_entrypoint":
            manifest_problems.append(f"{p['id']}: missing v3mf_plugin_load / V3NL_PluginInit entrypoint")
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
        add("D004", "plugin_manifests", "OK", f"checked {len(plugins)} plugin(s), manifests valid")

    # D005: plugin inventory (explicitly disk_only!)
    by_src: dict[str, int] = {}
    for p in plugins:
        by_src[p["source"]] = by_src.get(p["source"], 0) + 1
    disabled_cnt = sum(1 for p in plugins if not p["enabled"])
    v3nl_cnt = sum(1 for p in plugins if p["has_v3nl_init"] and not p["has_v3mf_load"])
    add("D005", "plugin_inventory", "OK",
        f"disk_only total={len(plugins)} enabled={len(plugins)-disabled_cnt} "
        f"disabled={disabled_cnt} overridden={len(listing['overridden'])} "
        f"v3nl_compat={v3nl_cnt} sources={by_src}",
        "Offline scan checks disk only; verify runtime loading in v3perf_error.log / console.")

    # D006: DAG dependencies
    dag_issues = [i for i in listing["issues"] if "依赖" in i or "dependency" in i.lower()]
    if dag_issues:
        add("D006", "plugin_dependencies", "PROBLEM", "; ".join(dag_issues),
            "Install missing dependencies or break dependency cycles.")
    else:
        add("D006", "plugin_dependencies", "OK", f"DAG valid ({len(listing['load_order'])} enabled)")

    # D007: framework.ini syntax & stale plugin entries
    ini_warns, settings = _parse_ini_diagnostics(ini_path)
    known_ids = {p["id"].lower() for p in plugins}
    stale = sorted(k for k in settings.get("plugins", {}) if k != "disabled" and k not in known_ids)
    if stale:
        ini_warns.append(f"stale [plugins] entries without DLL: {', '.join(stale)}")
    if ini_warns:
        add("D007", "ini_syntax", "WARN", "; ".join(ini_warns),
            "Review binaries/V3ModFramework/framework.ini.")
    else:
        add("D007", "ini_syntax", "OK", "framework.ini clean or absent")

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

    counts = {
        "ok": sum(1 for c in checks if c["status"] == "OK"),
        "warn": sum(1 for c in checks if c["status"] == "WARN"),
        "problem": sum(1 for c in checks if c["status"] == "PROBLEM"),
    }
    return {
        "ok": counts["problem"] == 0,
        "summary": counts,
        "checks": checks,
        "plugins": _redact_obj(listing),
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

def scaffold_new_mod(
    mod_id: str,
    out_dir: Path,
    *,
    lang: str = "c",
    with_paradox_mod: bool = False,
    author: str = "ModAuthor",
    display_name: str | None = None,
) -> dict[str, Any]:
    mod_id = mod_id.strip().lower()
    if not MOD_ID_RE.match(mod_id):
        raise ValueError(
            f"无效的 mod_id: {mod_id!r}（仅允许小写字母/数字/点/下划线/短横线，长度 2-64，且以字母或数字开头）"
        )
    if lang not in ("c", "cpp"):
        raise ValueError(f"不支持的语言: {lang!r}（仅支持 c 或 cpp）")

    safe_stem = re.sub(r"[^a-z0-9_]", "_", mod_id.replace(".", "_").replace("-", "_"))
    title = display_name.strip() if display_name and display_name.strip() else mod_id
    mod_root = out_dir.resolve() / safe_stem
    native_dir = mod_root / "native"
    tests_dir = mod_root / "tests"
    native_dir.mkdir(parents=True, exist_ok=True)
    tests_dir.mkdir(parents=True, exist_ok=True)

    created_files: list[str] = []

    if lang == "c":
        src_path = native_dir / f"{safe_stem}.c"
        src_content = f"""/*
 * {title} ({mod_id}) - V3ModFramework C11 原生插件模板
 *
 * 自动生成于 V3ModFramework 脚手架工具。
 * 编译命令: python tools/v3mf_build.py --plugin "{mod_root}"
 */
#include "v3mf.h"
#include "v3mf_anchor.h"
#include <stdint.h>

/* 导出的静态清单：宿主在 LoadLibraryW 之前会直接从磁盘 PE 静态读取 */
V3MF_PLUGIN_MANIFEST_EX(
    "{mod_id}",
    "1.0.0",
    "{author}",
    "{title} 原生插件",
    "*",                  /* 支持的游戏版本过滤，如 "release/1.15.3;release/1.15*" */
    (const char *)0,      /* 前置插件依赖 ID，多个用分号分隔 */
    "hook script",        /* 申请的最小能力集合 */
    V3MF_FLAG_NONE,
    V3MF_API_VERSION
);

static uint64_t g_frame_count = 0;

/* Fail-Closed 锚点示例：未匹配或出现多处歧义时会保持 resolved == NULL */
static V3mfAnchor g_sample_anchor = {{
    "sample_anchor",
    "Victoria 3",         /* 请替换为目标引擎字符串锚点 */
    (const char *)0,      /* 可选：函数序言 IDA 特征码 */
    V3MF_XREF_ALL_SAME_FN,
    0,
    (int (*)(const V3MF_API *, void *, void *))0,
    (void *)0,
    (void *)0,
    {{0}}
}};

static void on_main_frame(void *user) {{
    (void)user;
    g_frame_count++;
}}

static void on_status_cmd(const char *args, void *user) {{
    const V3MF_API *api = (const V3MF_API *)user;
    (void)args;
    if (V3MF_HAS(api, print)) {{
        api->print("[{mod_id}] 运行正常，已累计帧数: %llu", (unsigned long long)g_frame_count);
    }}
}}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {{
    if (!api || !V3MF_HAS(api, log)) {{
        return V3MF_EARG;
    }}

    api->log(V3MF_LOG_INFO, "{mod_id}", "正在加载插件，游戏版本=%s BuildID=%s",
             V3MF_HAS(api, game_version) ? api->game_version() : "unknown",
             V3MF_HAS(api, game_build_id) ? api->game_build_id() : "unknown");

    /* 示例：仅在离线验证或实际启用锚点时解析（不匹配也不会导致崩溃） */
    if (v3mf_anchor_resolve(api, &g_sample_anchor) == V3MF_OK) {{
        api->log(V3MF_LOG_INFO, "{mod_id}", "示例锚点命中: %p", g_sample_anchor.resolved);
    }} else {{
        api->log(V3MF_LOG_DEBUG, "{mod_id}", "示例锚点未命中（符合 Fail-Closed）: %s", g_sample_anchor.error);
    }}

    if (V3MF_HAS(api, on_frame)) {{
        api->on_frame(on_main_frame, (void *)0);
    }}
    if (V3MF_HAS(api, register_command)) {{
        api->register_command("{safe_stem}.status", "查看 {mod_id} 状态", on_status_cmd, (void *)api);
    }}
    return V3MF_OK;
}}
"""
        src_path.write_text(src_content, encoding="utf-8")
        created_files.append(str(src_path))
    else:
        src_path = native_dir / f"{safe_stem}.cpp"
        src_content = f"""/*
 * {title} ({mod_id}) - V3ModFramework C++20 原生插件模板
 *
 * 自动生成于 V3ModFramework 脚手架工具。
 * 编译命令: python tools/v3mf_build.py --plugin "{mod_root}"
 */
#include "v3mf.hpp"
#include "v3mf_anchor.h"
#include <cstdint>

/* 导出的静态清单：宿主在 LoadLibraryW 之前会直接从磁盘 PE 静态读取 */
V3MF_PLUGIN_MANIFEST_EX(
    "{mod_id}",
    "1.0.0",
    "{author}",
    "{title} 原生插件 (C++)",
    "*",                  /* 支持的游戏版本过滤，如 "release/1.15.3;release/1.15*" */
    nullptr,              /* 前置插件依赖 ID，多个用分号分隔 */
    "hook script",        /* 申请的最小能力集合 */
    V3MF_FLAG_NONE,
    V3MF_API_VERSION
);

namespace {{

v3mf::Context g_ctx;
uint64_t g_frame_count = 0;

/* Fail-Closed 锚点示例：未匹配或出现多处歧义时会保持 resolved == nullptr */
V3mfAnchor g_sample_anchor = {{
    "sample_anchor",
    "Victoria 3",         /* 请替换为目标引擎字符串锚点 */
    nullptr,              /* 可选：函数序言 IDA 特征码 */
    V3MF_XREF_ALL_SAME_FN,
    0,
    nullptr,
    nullptr,
    nullptr,
    {{0}}
}};

void on_main_frame(void * /*user*/) {{
    ++g_frame_count;
}}

void on_status_cmd(const char * /*args*/, void * /*user*/) {{
    g_ctx.print("[{mod_id}] 运行正常，已累计帧数: %llu", static_cast<unsigned long long>(g_frame_count));
}}

}} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {{
    g_ctx = v3mf::Context(api, "{mod_id}");
    if (!g_ctx.valid()) {{
        return V3MF_EARG;
    }}

    g_ctx.info("正在加载插件，游戏版本=%.*s BuildID=%.*s",
               static_cast<int>(g_ctx.game_version().size()), g_ctx.game_version().data(),
               static_cast<int>(g_ctx.game_build_id().size()), g_ctx.game_build_id().data());

    /* Fail-Closed 锚点校验示例 */
    if (v3mf_anchor_resolve(g_ctx.raw(), &g_sample_anchor) == V3MF_OK) {{
        g_ctx.info("示例锚点命中: %p", g_sample_anchor.resolved);
    }} else {{
        g_ctx.info("示例锚点跳过/未命中（Fail-Closed）: %s", g_sample_anchor.error);
    }}

    (void)g_ctx.on_frame(on_main_frame);
    (void)g_ctx.register_command("{safe_stem}.status", "查看 {mod_id} 状态", on_status_cmd);
    return V3MF_OK;
}}
"""
        src_path.write_text(src_content, encoding="utf-8")
        created_files.append(str(src_path))

    plugin_json_path = native_dir / "plugin.json"
    plugin_json = {
        "id": mod_id,
        "name": title,
        "version": "1.0.0",
        "author": author,
        "description": f"{title} 原生 DLL 插件",
        "dll": f"{safe_stem}.dll",
        "dll_sha256": "",
        "game_builds": "*",
        "dependencies": [],
        "capabilities": ["hook", "script"],
    }
    plugin_json_path.write_text(json.dumps(plugin_json, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    created_files.append(str(plugin_json_path))

    test_path = tests_dir / f"test_{safe_stem}.c"
    test_content = f"""/*
 * {mod_id} 离线验证测试脚本（基于 v3mf_testkit.h，绝不执行游戏代码）
 * 用法: 编译后传入 victoria3.exe 路径进行锚点与插件初始化验证。
 */
#include "v3mf_testkit.h"
#include <stdio.h>

int main(int argc, char **argv) {{
    if (argc < 2) {{
        printf("用法: %s <victoria3.exe 路径>\\n", argv[0]);
        return 0;
    }}
    const V3MF_API *api = v3mf_testkit_open_exe(argv[1], 0);
    if (!api) {{
        fprintf(stderr, "无法离线映射目标 PE: %s\\n", argv[1]);
        return 1;
    }}
    printf("已离线映射: version=%s build_id=%s\\n", api->game_version(), api->game_build_id());
    v3mf_testkit_close();
    return 0;
}}
"""
    test_path.write_text(test_content, encoding="utf-8")
    created_files.append(str(test_path))

    readme_path = mod_root / "README_CN.md"
    readme_content = (
        f"# {title} (`{mod_id}`)\n\n"
        f"- **语言**: {'C++20' if lang == 'cpp' else 'C11'}\n"
        f"- **源码目录**: `native/`\n"
        f"- **编译命令**:\n\n"
        f"```powershell\n"
        f"python tools\\v3mf_build.py --plugin \"{mod_root}\"\n"
        f"```\n\n"
        f"编译完成后，工具会自动把生成的 `{safe_stem}.dll` 的 SHA-256 回写到 `native/plugin.json`。\n"
    )
    readme_path.write_text(readme_content, encoding="utf-8")
    created_files.append(str(readme_path))

    if with_paradox_mod:
        meta_dir = mod_root / ".metadata"
        loc_dir = mod_root / "localization" / "simp_chinese"
        common_dir = mod_root / "common"
        meta_dir.mkdir(parents=True, exist_ok=True)
        loc_dir.mkdir(parents=True, exist_ok=True)
        common_dir.mkdir(parents=True, exist_ok=True)

        metadata = {
            "name": title,
            "id": mod_id,
            "version": "1.0.0",
            "supported_game_version": "1.15.*",
            "short_description": f"{title}（附带 V3ModFramework 原生 DLL 插件）",
            "tags": ["Utilities"],
            "relationships": [],
            "game_custom_data": {
                "multiplayer_synchronized": False,
            },
        }
        meta_path = meta_dir / "metadata.json"
        meta_path.write_text(json.dumps(metadata, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        created_files.append(str(meta_path))

        loc_path = loc_dir / f"{safe_stem}_l_simp_chinese.yml"
        loc_text = f"l_simp_chinese:\n {safe_stem}_mod_name:0 \"{title}\"\n"
        # Victoria 3 本地化文件必须使用 UTF-8 BOM
        loc_path.write_text(loc_text, encoding="utf-8-sig")
        created_files.append(str(loc_path))

        common_readme = common_dir / "README.txt"
        common_readme.write_text("在此目录放置配套的 Paradox Script 脚本文件。\n", encoding="utf-8")
        created_files.append(str(common_readme))

    return {
        "ok": True,
        "mod_id": mod_id,
        "mod_root": str(mod_root),
        "lang": lang,
        "with_paradox_mod": with_paradox_mod,
        "created_files": created_files,
    }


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

def launch_gui() -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    root = tk.Tk()
    root.title("V3ModFramework 管理器 v1.0")
    root.geometry("920x640")
    root.minsize(780, 520)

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
    new_out_var = tk.StringVar(value=str(_repo_root() / "examples"))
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

    ttk.Label(tab_install, text="安装模式（推荐保持自动检测，若已装 V3Performance 会自动进入无缝共存模式）：").pack(anchor="w")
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

    plugin_tree = ttk.Treeview(tab_plugins, columns=("id", "ver", "state", "builds", "sha"), show="headings", height=8)
    for col, title, w in (
        ("id", "插件 ID", 220),
        ("ver", "版本", 90),
        ("state", "状态", 80),
        ("builds", "支持版本", 160),
        ("sha", "校验", 80),
    ):
        plugin_tree.heading(col, text=title)
        plugin_tree.column(col, width=w, anchor="w")
    plugin_tree.pack(fill="both", expand=True)

    pbtn_row = ttk.Frame(tab_plugins, padding=(0, 6))
    pbtn_row.pack(fill="x")

    def refresh_plugins() -> None:
        plugin_tree.delete(*plugin_tree.get_children())
        gdir_str = game_dir_var.get().strip()
        if not gdir_str:
            return
        data = list_plugins(Path(gdir_str))
        for p in data["plugins"]:
            plugin_tree.insert(
                "",
                "end",
                values=(
                    p["id"],
                    p["version"],
                    "启用" if p["enabled"] else "禁用",
                    p["game_builds"],
                    "通过" if p["sha256_ok"] else "不匹配",
                ),
            )
        for iss in data["issues"]:
            append_log(f"[插件警告] {iss}")

    def toggle_selected(enable: bool) -> None:
        sel = plugin_tree.selection()
        if not sel:
            return
        pid = plugin_tree.item(sel[0], "values")[0]
        try:
            toggle_plugin(Path(game_dir_var.get().strip()), pid, enable)
            append_log(f"[插件] 已{'启用' if enable else '禁用'}: {pid}")
            refresh_plugins()
        except Exception as exc:
            messagebox.showerror("操作失败", str(exc))

    ttk.Button(pbtn_row, text="刷新插件列表", command=refresh_plugins).pack(side="left", padx=4)
    ttk.Button(pbtn_row, text="启用选中", command=lambda: toggle_selected(True)).pack(side="left", padx=4)
    ttk.Button(pbtn_row, text="禁用选中", command=lambda: toggle_selected(False)).pack(side="left", padx=4)

    def show_mods_popup() -> None:
        info = list_mods(find_user_dir())
        active = info["active_playset"]["name"] if info["active_playset"] else "未检测到"
        lines = [f"当前播放集: {active}", f"已启用 Mod 数: {len(info['enabled_mods'])}"]
        for m in info["enabled_mods"]:
            tag = " [含原生DLL]" if m["has_native_dll"] else ""
            lines.append(f"- {m['name']}{tag}")
        messagebox.showinfo("播放集 Mod 列表（只读）", "\n".join(lines))

    ttk.Button(pbtn_row, text="查看当前播放集 (只读)", command=show_mods_popup).pack(side="right", padx=4)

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
    ttk.Checkbutton(opt_row, text="同时生成配套 P 社普通 Mod 目录结构", variable=new_with_pdx_var).pack(side="left", padx=16)

    def do_scaffold() -> None:
        try:
            res = scaffold_new_mod(
                new_id_var.get(),
                Path(new_out_var.get()),
                lang=new_lang_var.get(),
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
            return
        v3p_str = "已检测到 V3Performance（推荐共存模式）" if env["v3performance"]["installed"] else "未检测到 V3Performance（独立代理模式）"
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

    p_mods = sub.add_parser("list-mods", help="只读读取 launcher-v2.sqlite 播放集与已启用 Mod")
    p_mods.add_argument("--user-dir", type=str, default=None)

    p_plugins = sub.add_parser("list-plugins", help="列出框架插件并执行安全检查与 DAG 依赖拓扑排序")
    p_plugins.add_argument("--game-dir", type=str, required=True)
    p_plugins.add_argument("--user-dir", type=str, default=None)

    p_doctor = sub.add_parser("doctor", help="只读离线健康诊断（D001..D012）")
    p_doctor.add_argument("--game-dir", type=str, required=True)
    p_doctor.add_argument("--user-dir", type=str, default=None)
    p_doctor.add_argument("--format", choices=["json", "text"], default="text")
    p_doctor.add_argument("--report", type=str, default=None)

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
    p_new.add_argument("--lang", choices=["c", "cpp"], default="c")
    p_new.add_argument("--with-paradox-mod", action="store_true")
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

        if args.command == "list-mods":
            res = list_mods(find_user_dir(args.user_dir))
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

        if args.command == "list-plugins":
            ud = Path(args.user_dir) if args.user_dir else None
            res = list_plugins(Path(args.game_dir), user_dir=ud)
            print(json.dumps(res, ensure_ascii=False, indent=2))
            return 0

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
