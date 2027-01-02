"""Transactional directory-unification and legacy migration engine for Victoria 3.

Implements a strict 5-phase persisted state machine:
  S0_PREFLIGHT -> S1_BACKUP -> S2_STAGE_AND_COPY -> S3_COMMIT_ENTRY -> S4_VERIFY_AND_CLEANUP
with full reverse rollback (S4R_ROLLBACK), resumable execution, and idempotent re-runs.

Exit codes (stable CLI contract for v3mf_manager.py and deploy.ps1):
  0 = ok (clean completion, ready plan, idempotent no-op, or clean rollback)
  1 = error (runtime failure, invalid arguments, or failed/rolled-back apply)
  2 = conflict_preserved (same-name different-content files kept on both sides; old root preserved)
  3 = preflight_blocked (running game, reparse point, unverified legacy directory/loader, etc.)
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import stat
import sys
import tempfile
from typing import Any, Callable

# ---------------------------------------------------------------------------
# Public constants (SSOT for release layout, reserved chain names, exit codes)
# ---------------------------------------------------------------------------

SCHEMA_VERSION = 1

EXIT_OK = 0
EXIT_ERROR = 1
EXIT_CONFLICT_PRESERVED = 2
EXIT_PREFLIGHT_BLOCKED = 3

CURRENT_ROOT = "V3Performance"
FRAMEWORK_ROOT = "V3ModFramework"
VALID_ROOTS = (CURRENT_ROOT, FRAMEWORK_ROOT)

ENTRY_FILE = "version.dll"
LEGACY_CHAIN_ENTRY = "v3mod_framework.dll"
LEGACY_LOADER_REL = "plugins/V3PerformanceLoader.dll"
RECEIPT_NAME = "install_receipt.json"
CHAIN_CONFIG_NAME = "chain_dll.txt"
STATE_FILE_NAME = ".migration_state.json"
BACKUP_MANIFEST_NAME = "backup_manifest.json"
PROTECTED_FREIGHT_DIR = "freight"

OFFICIAL_PLUGINS = (
    "v3_scheduler",
    "v3_memory",
    "v3_simulation",
    "v3_rendering",
    "v3_diagnostics",
)

RETIRED_DLL_RELATIVE = frozenset({
    "V3Performance.dll",
    "V3Memory.dll",
    "V3Scheduler.dll",
})

RETIRED_RELATIVE = RETIRED_DLL_RELATIVE | frozenset({
    "MinHook-LICENSE.txt",
})

STEAM_SCRIPT_NAMES = (
    "设置Steam一键启动.cmd",
    "Setup_Steam_Launch.cmd",
    "setup_steam_launch.ps1",
)

SETTINGS_PACK_RELATIVE = frozenset({
    "content_packs/v3mf.settings/gui/V3MFSettings.gui",
    "content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml",
    "content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml",
})

LEGACY_PRE_STEAM_RELATIVE = RETIRED_DLL_RELATIVE | frozenset({
    "Play.exe",
    "V3TaskQueue.dll",
})

LEGACY_PRE_STEAM_WITH_LICENSE_RELATIVE = LEGACY_PRE_STEAM_RELATIVE | frozenset({
    "MinHook-LICENSE.txt",
})

BASE_RELATIVE = RETIRED_DLL_RELATIVE | frozenset({
    "Play.exe",
    "V3TaskQueue.dll",
    *STEAM_SCRIPT_NAMES,
})

WITH_HOST_RELATIVE = BASE_RELATIVE | frozenset({"V3ModFramework.dll"})
WITH_MENU_RELATIVE = WITH_HOST_RELATIVE | SETTINGS_PACK_RELATIVE

# Known top-level entries for v0.5.5-v0.5.7 built-in pure-data V3ModFramework/ dirs.
DATA_ONLY_TOP_FILES = frozenset({
    "v3mf.log",
    "v3mf.prev.log",
    "framework.ini",
    "plugins.last.tsv",
    ".crash_guard",
    "updater.log",
})
DATA_ONLY_TOP_DIRS = frozenset({
    "trust",
    "plugins",
    "logs",
    "generated",
})
DATA_ONLY_TOP_SUFFIXES = (".bak", ".conflict")
DATA_ONLY_FORBIDDEN_FILES = frozenset({"play.exe", "v3taskqueue.dll", "v3modframework.dll"})
TRUST_CAP_VALID_MASK = 0x1ff
TRUST_VALID_SOURCES = frozenset({"primary", "legacy", "override", "mod"})

OFFICIAL_PLUGIN_RELATIVE = frozenset({
    f"plugins/{plugin}/{fname}"
    for plugin in OFFICIAL_PLUGINS
    for fname in (f"{plugin}.dll", "plugin.json")
})

FULL_ROOT_RELATIVE = (WITH_MENU_RELATIVE - RETIRED_RELATIVE) | OFFICIAL_PLUGIN_RELATIVE

# Exact 14 reserved DLL filenames (case-insensitive) shared across version_chain.hpp,
# deploy.ps1, v3mf_manager.py, rehearse_upgrade.py, and v3_migrate.py.
RESERVED_CHAIN_NAMES = frozenset({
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

# Binaries that prove a V3ModFramework directory is NOT a historical standalone host.
CURRENT_INSTALL_MARKERS = frozenset({"play.exe", "v3taskqueue.dll"})

IN_PROGRESS_PHASES = frozenset({
    "S1_BACKUP",
    "S2_STAGE_AND_COPY",
    "S3_COMMIT_ENTRY",
    "S4_VERIFY_AND_CLEANUP",
    "S4R_ROLLBACK",
})

TEMP_SUFFIX = ".v3mig.tmp"


def release_members_for_root(root: str) -> frozenset[str]:
    """Return the exact 20 managed release paths for the given install root."""
    if root not in VALID_ROOTS:
        raise ValueError(f"Unsupported install root: {root}")
    return frozenset({ENTRY_FILE, *(f"{root}/{rel}" for rel in FULL_ROOT_RELATIVE)})


# ---------------------------------------------------------------------------
# Exceptions
# ---------------------------------------------------------------------------

class PreflightError(Exception):
    """Raised during S0_PREFLIGHT; always maps to EXIT_PREFLIGHT_BLOCKED (3)."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


class MigrationRuntimeError(Exception):
    """Raised during S1..S4; triggers automatic S4R_ROLLBACK and EXIT_ERROR (1)."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


class _SimulatedInterrupt(Exception):
    """Internal test-only hook to simulate a crash/power-loss without running rollback."""


# ---------------------------------------------------------------------------
# Low-level filesystem, hashing, process & safety helpers
# ---------------------------------------------------------------------------

def _utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _new_migration_id() -> str:
    return datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + secrets.token_hex(4)


def _norm_abs(path: Path) -> str:
    return os.path.normcase(os.path.abspath(str(path)))


def _is_within(child: Path, parent: Path) -> bool:
    c = _norm_abs(child)
    p = _norm_abs(parent)
    try:
        return os.path.commonpath([c, p]) == p
    except ValueError:
        return False


def _is_reparse_point(path: Path) -> bool:
    info = path.lstat()
    if stat.S_ISLNK(info.st_mode):
        return True
    attrs = getattr(info, "st_file_attributes", 0)
    reparse_flag = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x0400)
    return bool(attrs & reparse_flag)


def _assert_regular(path: Path, *, directory: bool = False) -> Path:
    try:
        info = path.lstat()
    except OSError as exc:
        raise PreflightError("path_missing_or_inaccessible", f"Cannot stat path: {path} ({exc})") from exc
    if _is_reparse_point(path):
        raise PreflightError("reparse_point_detected", f"Refusing reparse point / symlink: {path}")
    check = stat.S_ISDIR if directory else stat.S_ISREG
    if not check(info.st_mode):
        kind = "directory" if directory else "regular file"
        raise PreflightError("unexpected_file_type", f"Expected {kind}: {path}")
    return path


def _assert_no_reparse_in_tree(root: Path) -> None:
    """Walk an existing directory tree without following symlinks/junctions."""
    _assert_regular(root, directory=True)
    stack = [root]
    while stack:
        current = stack.pop()
        for entry in os.scandir(current):
            child = Path(entry.path)
            try:
                info = child.lstat()
            except OSError as exc:
                raise PreflightError("path_inaccessible", f"Cannot stat {child}: {exc}") from exc
            if _is_reparse_point(child):
                raise PreflightError("reparse_point_detected", f"Refusing reparse point / symlink: {child}")
            if stat.S_ISDIR(info.st_mode):
                stack.append(child)
            elif not stat.S_ISREG(info.st_mode):
                raise PreflightError("unexpected_file_type", f"Unsupported filesystem entry: {child}")


def _sha256_file(path: Path) -> str:
    _assert_regular(path, directory=False)
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest().lower()


def _v3mf_path_key(path: Path) -> str:
    """Match v3mf_manager.py / host_core.c ASCII-lowercase UTF-16LE SHA-256 path key."""
    normalized = os.path.abspath(str(path)).replace("/", "\\")
    normalized = re.sub("[A-Z]", lambda m: m[0].lower(), normalized)
    return hashlib.sha256(normalized.encode("utf-16-le")).hexdigest()


def _atomic_write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.parent / f"{path.name}.{os.getpid()}.{secrets.token_hex(4)}{TEMP_SUFFIX}"
    try:
        with tmp.open("wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            try:
                tmp.unlink()
            except OSError:
                pass


def _atomic_write_json(path: Path, payload: dict[str, Any]) -> None:
    encoded = (json.dumps(payload, ensure_ascii=False, indent=2) + "\n").encode("utf-8")
    _atomic_write_bytes(path, encoded)


def _atomic_copy_verified(source: Path, destination: Path, expected_sha256: str) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    tmp = destination.parent / f"{destination.name}.{os.getpid()}.{secrets.token_hex(4)}{TEMP_SUFFIX}"
    try:
        shutil.copyfile(source, tmp)
        actual = _sha256_file(tmp)
        if actual != expected_sha256.lower():
            raise MigrationRuntimeError(
                "copy_sha256_mismatch",
                f"SHA-256 mismatch while copying {source} -> {destination}: expected {expected_sha256}, got {actual}",
            )
        os.replace(tmp, destination)
        verified = _sha256_file(destination)
        if verified != expected_sha256.lower():
            raise MigrationRuntimeError(
                "post_replace_sha256_mismatch",
                f"Post-replace SHA-256 mismatch at {destination}",
            )
    finally:
        if tmp.exists():
            try:
                tmp.unlink()
            except OSError:
                pass


def _record_mkdirs(target_dir: Path, stop_at: Path, created_dirs: list[str]) -> None:
    """Create missing directories under stop_at and record newly created ones in creation order."""
    missing: list[Path] = []
    cur = target_dir
    stop_norm = _norm_abs(stop_at)
    while True:
        cur_norm = _norm_abs(cur)
        if cur.exists():
            _assert_regular(cur, directory=True)
            break
        missing.append(cur)
        if cur_norm == stop_norm or cur.parent == cur:
            break
        cur = cur.parent
    for folder in reversed(missing):
        folder.mkdir(exist_ok=True)
        norm = str(folder)
        if norm not in created_dirs:
            created_dirs.append(norm)


def is_victoria3_running(_binaries: Path | None = None) -> bool:
    """Return True if any victoria3.exe process is running on Windows (zero external deps)."""
    if os.name != "nt":
        return False

    TH32CS_SNAPPROCESS = 0x00000002
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
    ULONG_PTR = ctypes.c_size_t

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("th32DefaultHeapID", ULONG_PTR),
            ("th32ModuleID", wintypes.DWORD),
            ("cntThreads", wintypes.DWORD),
            ("th32ParentProcessID", wintypes.DWORD),
            ("pcPriClassBase", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
            ("szExeFile", ctypes.c_wchar * 260),
        ]

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    k32.CreateToolhelp32Snapshot.restype = ctypes.c_void_p
    k32.Process32FirstW.argtypes = [ctypes.c_void_p, ctypes.POINTER(PROCESSENTRY32W)]
    k32.Process32FirstW.restype = wintypes.BOOL
    k32.Process32NextW.argtypes = [ctypes.c_void_p, ctypes.POINTER(PROCESSENTRY32W)]
    k32.Process32NextW.restype = wintypes.BOOL
    k32.CloseHandle.argtypes = [ctypes.c_void_p]
    k32.CloseHandle.restype = wintypes.BOOL

    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == INVALID_HANDLE_VALUE:
        return False
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = k32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            if entry.szExeFile.lower() == "victoria3.exe":
                return True
            ok = k32.Process32NextW(snap, ctypes.byref(entry))
        return False
    finally:
        k32.CloseHandle(snap)


# ---------------------------------------------------------------------------
# Manifest, chain config, receipt, and path resolution helpers
# ---------------------------------------------------------------------------

def resolve_binaries_dir(game_dir: Path | None, binaries: Path | None) -> Path:
    if binaries is not None and game_dir is not None:
        raise ValueError("Specify either --binaries or --game-dir, not both.")
    raw = binaries if binaries is not None else game_dir
    if raw is None:
        raise ValueError("Either --binaries or --game-dir is required.")
    candidate = raw.expanduser()
    if (candidate / "binaries" / "victoria3.exe").exists():
        candidate = candidate / "binaries"
    return Path(os.path.abspath(str(candidate)))


def _is_safe_chain_name(name: str, *, allow_legacy_host: bool = False) -> bool:
    if not name or name != name.strip() or len(name) > 128 or len(name) <= 4:
        return False
    if ".." in name or not re.fullmatch(r'[^\\/:*?"<>|\x00-\x1f]{1,124}\.dll', name, re.I):
        return False
    lower = name.lower()
    if allow_legacy_host and lower == LEGACY_CHAIN_ENTRY:
        return True
    return lower not in RESERVED_CHAIN_NAMES


def _read_chain_config(path: Path) -> str | None:
    """Return the first active DLL entry in chain_dll.txt, or None if empty/comment-only."""
    info = _assert_regular(path, directory=False).stat()
    if info.st_size > 4096:
        raise PreflightError("invalid_chain_config", f"Oversized chain_dll.txt: {path}")
    raw = path.read_bytes()
    if b"\x00" in raw:
        raise PreflightError("invalid_chain_config", f"NUL byte in chain_dll.txt: {path}")
    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError as exc:
        raise PreflightError("invalid_chain_config", f"Non-UTF-8 chain_dll.txt: {path}") from exc
    for line in text.splitlines():
        item = line.strip()
        if not item or item.startswith("#"):
            continue
        return item
    return None


def parse_release_sums(sums_path: Path, *, historical: bool = False) -> tuple[str, dict[str, str]]:
    """Parse and validate a standard SHA256SUMS.txt file.

    Returns (install_root, {posix_rel_path: sha256_lower}).
    """
    _assert_regular(sums_path, directory=False)
    files: dict[str, str] = {}
    root: str | None = None
    root_members: set[str] = set()
    allowed_rel = FULL_ROOT_RELATIVE | RETIRED_RELATIVE
    for raw_line in sums_path.read_text(encoding="utf-8-sig").splitlines():
        line = raw_line.strip()
        if not line:
            continue
        digest, sep, name = raw_line.partition("  ")
        if not sep:
            digest, sep, name = raw_line.partition(" *")
        if not sep or not re.fullmatch(r"[a-fA-F0-9]{64}", digest):
            raise PreflightError("invalid_sha256sums", f"Invalid SHA256SUMS.txt line in {sums_path}")
        if re.fullmatch(r"[^\\/]+\.zip", name):
            continue
        if name == LEGACY_LOADER_REL and historical:
            # Optional plugin-mode entry in historical manifests; tracked separately.
            continue
        if name != ENTRY_FILE:
            folder, slash, relative = name.partition("/")
            if not slash or folder not in VALID_ROOTS:
                raise PreflightError("invalid_release_path", f"Invalid release path: {name}")
            if root is not None and folder != root:
                raise PreflightError("mixed_release_roots", f"Mixed roots in manifest: {root} vs {folder}")
            if relative not in allowed_rel:
                raise PreflightError("invalid_release_path", f"Unallowlisted release path: {name}")
            root = folder
            root_members.add(relative)
        if name in files:
            raise PreflightError("duplicate_release_path", f"Duplicate release path: {name}")
        files[name] = digest.lower()

    if root is None or ENTRY_FILE not in files:
        raise PreflightError("incomplete_release", f"Incomplete release manifest: {sums_path}")
    valid_layouts = (
        (
            LEGACY_PRE_STEAM_WITH_LICENSE_RELATIVE,
            LEGACY_PRE_STEAM_RELATIVE,
            BASE_RELATIVE,
            WITH_HOST_RELATIVE,
            WITH_MENU_RELATIVE,
            FULL_ROOT_RELATIVE,
        )
        if (historical and root == CURRENT_ROOT)
        else (FULL_ROOT_RELATIVE,)
    )
    if root_members not in valid_layouts:
        raise PreflightError("incomplete_release", f"Release layout mismatch in {sums_path}")
    return root, files


def parse_loader_hashes_from_sums(sums_path: Path) -> set[str]:
    """Extract trusted SHA-256 hashes for plugins/V3PerformanceLoader.dll from a SHA256SUMS.txt."""
    _assert_regular(sums_path, directory=False)
    hashes: set[str] = set()
    for raw_line in sums_path.read_text(encoding="utf-8-sig").splitlines():
        digest, sep, name = raw_line.partition("  ")
        if not sep:
            digest, sep, name = raw_line.partition(" *")
        if not sep or not re.fullmatch(r"[a-fA-F0-9]{64}", digest):
            continue
        norm_name = name.replace("\\", "/").strip()
        if norm_name.lower() == LEGACY_LOADER_REL.lower():
            hashes.add(digest.lower())
    return hashes


def _verify_package_files(package_dir: Path, expected_root: str | None) -> tuple[str, dict[str, str]]:
    _assert_regular(package_dir, directory=True)
    sums_path = package_dir / "SHA256SUMS.txt"
    root, manifest = parse_release_sums(sums_path, historical=False)
    if expected_root is not None and root != expected_root:
        raise PreflightError(
            "package_root_mismatch",
            f"Package root '{root}' does not match requested target root '{expected_root}'.",
        )
    for rel, expected_sha in manifest.items():
        path = package_dir / Path(rel)
        for parent in reversed(Path(rel).parents):
            if str(parent) not in ("", "."):
                _assert_regular(package_dir / parent, directory=True)
        _assert_regular(path, directory=False)
        if path.stat().st_size == 0:
            raise PreflightError("empty_release_file", f"Empty release file in package: {rel}")
        actual = _sha256_file(path)
        if actual != expected_sha:
            raise PreflightError(
                "package_checksum_mismatch",
                f"Package checksum mismatch for {rel}: expected {expected_sha}, got {actual}",
            )
    return root, manifest


def _trust_guard_key(path_key: str, sha256: str) -> str:
    return hashlib.sha256(f"{path_key.lower()}-{sha256.lower()}".encode("ascii")).hexdigest()


def _parse_trust_allow_file(path: Path) -> dict[str, Any] | None:
    """Strictly parse a single canonical 8-field V3MF1 trust/*.allow record."""
    try:
        info = path.lstat()
    except OSError:
        return None
    if _is_reparse_point(path) or not stat.S_ISREG(info.st_mode):
        return None
    if info.st_size < 10 or info.st_size >= 512:
        return None
    try:
        raw = path.read_bytes()
    except OSError:
        return None
    if b"\x00" in raw or not raw.endswith(b"\n"):
        return None
    body = raw[:-1]
    if b"\n" in body or b"\r" in body:
        return None
    try:
        text = body.decode("ascii")
    except UnicodeDecodeError:
        return None
    parts = text.split("\t")
    if len(parts) != 8:
        return None
    magic, path_key, source, plugin_id, sha, build, req_hex, granted_hex = parts
    if magic != "V3MF1":
        return None
    if not re.fullmatch(r"[0-9a-f]{64}", path_key):
        return None
    if path.stem.lower() != path_key or path.name.lower() != f"{path_key}.allow":
        return None
    if source not in TRUST_VALID_SOURCES:
        return None
    if not plugin_id or any(ch in plugin_id for ch in "\t\r\n"):
        return None
    if not re.fullmatch(r"[0-9a-f]{64}", sha):
        return None
    if not build or build in ("00000000-00000000", "00000000-0"):
        return None
    if not re.fullmatch(r"[0-9a-f]{2,3}", req_hex) or not re.fullmatch(r"[0-9a-f]{2,3}", granted_hex):
        return None
    requested = int(req_hex, 16)
    granted = int(granted_hex, 16)
    if f"{requested:02x}" != req_hex or f"{granted:02x}" != granted_hex:
        return None
    if (requested & ~TRUST_CAP_VALID_MASK) != 0:
        return None
    if (granted & ~requested) != 0:
        return None
    return {
        "raw": raw,
        "path_key": path_key,
        "source": source,
        "plugin_id": plugin_id,
        "sha": sha,
        "build": build,
        "requested": requested,
        "granted": granted,
        "req_hex": req_hex,
        "granted_hex": granted_hex,
    }


def _is_quarantined(trust_dir: Path | None, path_key: str, sha256: str) -> bool:
    if trust_dir is None or not trust_dir.exists() or _is_reparse_point(trust_dir) or not trust_dir.is_dir():
        return False
    gkey = _trust_guard_key(path_key, sha256)
    for suffix in (".fault", ".pending"):
        marker = trust_dir / f"{gkey}{suffix}"
        if marker.exists():
            return True
    return False


def _is_verified_data_only_v3mf(binaries: Path, legacy_dir: Path) -> bool:
    """Recognize a pure-data binaries/V3ModFramework/ directory created by v0.5.5-v0.5.7.

    Requires:
      - No install_receipt.json and no binaries/v3mod_framework.dll
      - No Play.exe / V3TaskQueue.dll / V3ModFramework.dll conflict
      - No reparse points (already checked by caller)
      - Every top-level entry is a known framework data item
      - At least one positive framework signature (or an empty directory)
    """
    if (binaries / LEGACY_CHAIN_ENTRY).exists() or (legacy_dir / RECEIPT_NAME).exists():
        return False
    entries = list(legacy_dir.iterdir())
    for item in entries:
        low = item.name.lower()
        if low in DATA_ONLY_FORBIDDEN_FILES:
            return False
        if item.is_dir():
            if low not in DATA_ONLY_TOP_DIRS:
                return False
        elif item.is_file():
            if low not in DATA_ONLY_TOP_FILES and not low.endswith(DATA_ONLY_TOP_SUFFIXES):
                return False
        else:
            return False

    if not entries:
        return True

    for log_name in ("v3mf.log", "v3mf.prev.log"):
        log_path = legacy_dir / log_name
        if log_path.is_file():
            try:
                with log_path.open("rb") as stream:
                    if b"V3ModFramework " in stream.read(512):
                        return True
            except OSError:
                return False

    if (legacy_dir / "plugins.last.tsv").is_file():
        return True
    if (legacy_dir / ".crash_guard").is_file():
        return True

    trust_dir = legacy_dir / "trust"
    if trust_dir.is_dir():
        for tf in trust_dir.iterdir():
            if tf.is_file() and tf.suffix.lower() == ".allow":
                if _parse_trust_allow_file(tf) is not None:
                    return True

    ini_path = legacy_dir / "framework.ini"
    if ini_path.is_file():
        try:
            data = ini_path.read_bytes()[:4096]
        except OSError:
            return False
        if data.startswith(b"\xef\xbb\xbf"):
            data = data[3:]
        if b"\x00" not in data and re.search(rb"(?m)^[ \t]*\[[A-Za-z0-9_.-]+\][ \t]*\r?$", data):
            return True

    return False


def _verify_legacy_v3mf(
    binaries: Path,
    legacy_dir: Path,
    target_root: str,
    *,
    has_current_install: bool,
    existing_backup_hashes: dict[str, str] | None = None,
) -> dict[str, Any]:
    """Strictly verify whether binaries/V3ModFramework is a known legacy host or v0.5.5-v0.5.7 data dir.

    Never relies on directory name alone:
      1. Rejects if Play.exe or V3TaskQueue.dll is present (could be next-phase unified root).
      2. If install_receipt.json is absent, accepts only a strictly verified pure-data dir.
      3. Otherwise requires valid install_receipt.json (schema_version==1, mode in chain/standalone).
      4. Verifies installed entry DLL SHA-256 against disk (or verified S1 backup during resume).
      5. Validates chain partner safety against RESERVED_CHAIN_NAMES.
    """
    _assert_no_reparse_in_tree(legacy_dir)

    for item in legacy_dir.iterdir():
        if item.name.lower() in CURRENT_INSTALL_MARKERS:
            raise PreflightError(
                "v3mf_contains_current_binaries",
                f"Refusing to treat {legacy_dir} as legacy V3ModFramework: contains '{item.name}'. "
                "Both directories preserved.",
            )

    receipt_path = legacy_dir / RECEIPT_NAME
    if not receipt_path.exists():
        if _is_verified_data_only_v3mf(binaries, legacy_dir):
            return {
                "mode": "data_only",
                "entry_name": None,
                "entry_sha256": None,
                "partner_dll": None,
                "receipt": None,
            }
        raise PreflightError(
            "unverified_legacy_v3mf",
            f"Unidentified V3ModFramework directory (missing {RECEIPT_NAME}); refusing removal.",
        )
    _assert_regular(receipt_path, directory=False)
    try:
        receipt = json.loads(receipt_path.read_text(encoding="utf-8-sig"))
    except (OSError, json.JSONDecodeError) as exc:
        raise PreflightError(
            "unverified_legacy_v3mf",
            f"Invalid {RECEIPT_NAME} in {legacy_dir}: {exc}",
        ) from exc

    if not isinstance(receipt, dict) or receipt.get("schema_version") != 1:
        raise PreflightError("unverified_legacy_v3mf", "Unsupported or malformed install_receipt.json.")

    mode = receipt.get("mode")
    if mode not in ("chain", "standalone"):
        raise PreflightError("unverified_legacy_v3mf", f"Unsupported legacy receipt mode: {mode!r}")

    expected_entry = LEGACY_CHAIN_ENTRY if mode == "chain" else ENTRY_FILE
    if receipt.get("installed_dll_name") != expected_entry:
        raise PreflightError(
            "unverified_legacy_v3mf",
            f"Receipt installed_dll_name mismatch: expected {expected_entry!r}, got {receipt.get('installed_dll_name')!r}",
        )
    expected_sha = receipt.get("installed_dll_sha256")
    if not isinstance(expected_sha, str) or not re.fullmatch(r"[a-fA-F0-9]{64}", expected_sha):
        raise PreflightError("unverified_legacy_v3mf", "Receipt missing valid installed_dll_sha256.")
    expected_sha = expected_sha.lower()

    # During fresh preflight, verify entry binary directly on disk; during resume after S3,
    # fall back to the verified S1 backup hash for the moved entry.
    entry_path = binaries / expected_entry
    entry_verified = False
    if entry_path.exists():
        actual_sha = _sha256_file(entry_path)
        if actual_sha == expected_sha:
            entry_verified = True
        elif existing_backup_hashes and existing_backup_hashes.get(expected_entry) == expected_sha:
            entry_verified = True
    elif existing_backup_hashes and existing_backup_hashes.get(expected_entry) == expected_sha:
        entry_verified = True

    if not entry_verified:
        raise PreflightError(
            "legacy_entry_sha256_mismatch",
            f"Legacy entry '{expected_entry}' missing or SHA-256 does not match {RECEIPT_NAME}.",
        )

    # In chain mode with existing V3Performance/chain_dll.txt, ensure the user did not redirect chain elsewhere.
    if mode == "chain" and has_current_install and existing_backup_hashes is None:
        chain_path = binaries / CURRENT_ROOT / CHAIN_CONFIG_NAME
        if chain_path.exists():
            active = _read_chain_config(chain_path)
            if not active or active.lower() != LEGACY_CHAIN_ENTRY:
                raise PreflightError(
                    "legacy_chain_modified",
                    f"Existing {chain_path} no longer points to {LEGACY_CHAIN_ENTRY} (points to {active!r}).",
                )

    partner = receipt.get("chained_next_dll") or receipt.get("previous_chain_dll_txt") or None
    if receipt.get("backed_up_version_orig"):
        backup_orig = receipt.get("backup_version_orig_name")
        if not partner or partner != backup_orig:
            raise PreflightError("unverified_legacy_backup", "Receipt backup_version_orig_name mismatch.")

    if partner is not None:
        if not isinstance(partner, str) or "\n" in partner or not _is_safe_chain_name(partner):
            raise PreflightError("invalid_legacy_partner", f"Unsafe legacy chain partner: {partner!r}")
        partner_path = binaries / partner
        if not partner_path.exists():
            raise PreflightError("missing_legacy_partner", f"Legacy chain partner missing: {partner_path}")
        _assert_regular(partner_path, directory=False)

    return {
        "mode": mode,
        "entry_name": expected_entry,
        "entry_sha256": expected_sha,
        "partner_dll": partner,
        "receipt": receipt,
    }


def _collect_protected_paths(binaries: Path, *, loader_verified: bool) -> list[str]:
    protected: list[str] = []
    freight_dir = binaries / PROTECTED_FREIGHT_DIR
    if freight_dir.exists():
        protected.append(str(freight_dir))
    plugins_dir = binaries / "plugins"
    if plugins_dir.exists() and not _is_reparse_point(plugins_dir) and plugins_dir.is_dir():
        for entry in sorted(plugins_dir.iterdir(), key=lambda p: p.name.lower()):
            if entry.name.lower() == "v3performanceloader.dll" and loader_verified:
                continue
            protected.append(str(entry))
    # Any non-project directories directly under binaries/ are explicitly protected.
    known_dirs = {CURRENT_ROOT.lower(), FRAMEWORK_ROOT.lower(), "plugins", PROTECTED_FREIGHT_DIR}
    for entry in sorted(binaries.iterdir(), key=lambda p: p.name.lower()):
        if entry.is_dir() and entry.name.lower() not in known_dirs:
            protected.append(str(entry))
    return protected


def _default_backup_root(binaries: Path) -> Path:
    base = Path(os.environ.get("LOCALAPPDATA") or tempfile.gettempdir())
    root = base / "V3Performance" / "migration_backups"
    game_root = binaries.parent if binaries.name.lower() == "binaries" else binaries
    if _is_within(root, binaries) or _is_within(root, game_root):
        root = Path(tempfile.gettempdir()) / "v3_migrate_backups"
    return root


def _validate_backup_root(backup_root: Path, binaries: Path) -> Path:
    resolved = Path(os.path.abspath(str(backup_root.expanduser())))
    game_root = binaries.parent if binaries.name.lower() == "binaries" else binaries
    if _is_within(resolved, binaries) or _is_within(resolved, game_root):
        raise PreflightError(
            "backup_inside_game_dir",
            f"Backup root must be outside the game directory: {resolved}",
        )
    if resolved.exists():
        _assert_regular(resolved, directory=True)
    return resolved


def _is_official_plugin_rel(rel_posix: str) -> bool:
    parts = rel_posix.split("/")
    return len(parts) >= 2 and parts[0].lower() == "plugins" and parts[1].lower() in OFFICIAL_PLUGINS


def _is_trust_rel(rel_posix: str) -> bool:
    parts = rel_posix.split("/")
    return len(parts) >= 1 and parts[0].lower() == "trust"


def _discover_third_party_plugins_and_trust(
    source_root_dir: Path,
    target_root_dir: Path,
    backup_dir: Path | None,
    source_root_name: str,
) -> list[dict[str, Any]]:
    """Identify third-party plugins migrated out of source_root_dir and legacy trust files.

    Never forges or elevates trust/*.allow; caller uses SHA-256 verification before renewing.
    """
    records: list[dict[str, Any]] = []
    trust_dir = source_root_dir / "trust"
    trust_files: dict[str, Path] = {}
    if trust_dir.exists() and not _is_reparse_point(trust_dir) and trust_dir.is_dir():
        for tf in sorted(trust_dir.rglob("*"), key=lambda p: str(p).lower()):
            if tf.is_file() and not _is_reparse_point(tf):
                trust_files[tf.name.lower()] = tf

    matched_trust_names: set[str] = set()
    plugins_dir = source_root_dir / "plugins"
    if plugins_dir.exists() and not _is_reparse_point(plugins_dir) and plugins_dir.is_dir():
        for item in sorted(plugins_dir.iterdir(), key=lambda p: p.name.lower()):
            if _is_reparse_point(item):
                continue
            if item.is_dir():
                if item.name.lower() in OFFICIAL_PLUGINS:
                    continue
                plugin_id = item.name
                manifest_dlls: list[Path] = []
                manifest_path = item / "plugin.json"
                if manifest_path.is_file() and not _is_reparse_point(manifest_path):
                    try:
                        mdata = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
                        if isinstance(mdata, dict):
                            if isinstance(mdata.get("id"), str) and mdata["id"].strip():
                                plugin_id = mdata["id"].strip()
                            dll_rel = mdata.get("dll")
                            if isinstance(dll_rel, str) and dll_rel.strip():
                                cand = item / dll_rel.strip()
                                if cand.is_file() and not _is_reparse_point(cand):
                                    manifest_dlls.append(cand)
                    except (OSError, json.JSONDecodeError):
                        pass
                dll_list = manifest_dlls or [
                    f for f in sorted(item.rglob("*.dll"), key=lambda p: str(p).lower())
                    if f.is_file() and not _is_reparse_point(f)
                ]
                for dll in dll_list:
                    rel = dll.relative_to(source_root_dir).as_posix()
                    new_dll = target_root_dir / Path(rel)
                    old_key = _v3mf_path_key(dll)
                    new_key = _v3mf_path_key(new_dll)
                    allow_name = f"{old_key}.allow"
                    old_trust_paths: list[str] = []
                    backup_trust_paths: list[str] = []
                    if allow_name in trust_files:
                        matched_trust_names.add(allow_name)
                        tf = trust_files[allow_name]
                        old_trust_paths.append(str(tf))
                        if backup_dir is not None:
                            backup_trust_paths.append(
                                str(backup_dir / source_root_name / tf.relative_to(source_root_dir))
                            )
                    records.append({
                        "kind": "migrated_plugin",
                        "plugin_id": plugin_id,
                        "relative_path": rel,
                        "old_dll_path": str(dll),
                        "new_dll_path": str(new_dll),
                        "dll_sha256": _sha256_file(dll),
                        "old_path_key": old_key,
                        "new_path_key": new_key,
                        "had_legacy_grant": bool(old_trust_paths),
                        "old_trust_files": old_trust_paths,
                        "backup_trust_files": backup_trust_paths,
                        "reason": "plugin_path_or_host_source_changed",
                    })
            elif item.is_file() and item.suffix.lower() == ".dll":
                rel = item.relative_to(source_root_dir).as_posix()
                new_dll = target_root_dir / Path(rel)
                old_key = _v3mf_path_key(item)
                new_key = _v3mf_path_key(new_dll)
                allow_name = f"{old_key}.allow"
                old_trust_paths = []
                backup_trust_paths = []
                if allow_name in trust_files:
                    matched_trust_names.add(allow_name)
                    tf = trust_files[allow_name]
                    old_trust_paths.append(str(tf))
                    if backup_dir is not None:
                        backup_trust_paths.append(
                            str(backup_dir / source_root_name / tf.relative_to(source_root_dir))
                        )
                records.append({
                    "kind": "migrated_plugin",
                    "plugin_id": item.stem,
                    "relative_path": rel,
                    "old_dll_path": str(item),
                    "new_dll_path": str(new_dll),
                    "dll_sha256": _sha256_file(item),
                    "old_path_key": old_key,
                    "new_path_key": new_key,
                    "had_legacy_grant": bool(old_trust_paths),
                    "old_trust_files": old_trust_paths,
                    "backup_trust_files": backup_trust_paths,
                    "reason": "plugin_path_or_host_source_changed",
                })

    # Report any remaining legacy trust/*.allow grants (e.g. external mod plugins bound to host_source=legacy).
    for lower_name, tf in sorted(trust_files.items()):
        if lower_name in matched_trust_names or not lower_name.endswith(".allow"):
            continue
        backup_tf = (
            [str(backup_dir / source_root_name / tf.relative_to(source_root_dir))]
            if backup_dir is not None
            else []
        )
        records.append({
            "kind": "legacy_trust_grant",
            "plugin_id": None,
            "relative_path": tf.relative_to(source_root_dir).as_posix(),
            "old_dll_path": None,
            "new_dll_path": None,
            "dll_sha256": None,
            "old_path_key": tf.stem,
            "new_path_key": None,
            "had_legacy_grant": True,
            "old_trust_files": [str(tf)],
            "backup_trust_files": backup_tf,
            "reason": "legacy_host_source_grant_not_ported",
        })

    return records


def _preserve_quarantine_markers(
    src_trust: Path,
    dst_trust: Path,
    *,
    binaries: Path,
    state: dict[str, Any],
    existing_copied_dsts: set[str],
) -> None:
    """Copy .fault/.pending quarantine markers from src_trust into live dst_trust without overwriting."""
    if _norm_abs(src_trust) == _norm_abs(dst_trust):
        return
    if not src_trust.exists() or _is_reparse_point(src_trust) or not src_trust.is_dir():
        return
    for entry in sorted(src_trust.iterdir(), key=lambda p: p.name.lower()):
        if _is_reparse_point(entry) or not entry.is_file():
            continue
        if entry.suffix.lower() not in (".fault", ".pending"):
            continue
        dst = dst_trust / entry.name
        if dst.exists():
            continue
        _record_mkdirs(dst.parent, binaries, state["created_dirs"])
        sha = _sha256_file(entry)
        _atomic_copy_verified(entry, dst, sha)
        dst_norm = _norm_abs(dst)
        if dst_norm not in existing_copied_dsts:
            state["copied"].append({
                "src": str(entry),
                "dst": str(dst),
                "sha256": sha,
                "kind": "quarantine_marker",
            })
            existing_copied_dsts.add(dst_norm)


def _renew_trust_grants(
    records: list[dict[str, Any]],
    *,
    source_root_dir: Path,
    target_root_dir: Path,
    extra_quarantine_dirs: list[Path] | None = None,
    binaries: Path,
    state: dict[str, Any],
    existing_copied_dsts: set[str],
    existing_conflict_rels: set[str],
) -> list[dict[str, Any]]:
    """Renew SHA-256-verified trust/*.allow grants and return items still needing re-approval.

    Rules (matching updater.cpp):
      - Migrated third-party plugin grant: must be canonical 8-field V3MF1, match old path_key,
        plugin_id, and actual on-disk target DLL SHA-256, have zero .fault/.pending quarantine
        markers on old or new identity across source, target, and backup trust dirs, no
        privilege escalation, and no unresolved conflict on the plugin DLL. Rewritten with new
        path_key and host_source='primary'.
      - Remaining external 'mod' grant: must be canonical 8-field V3MF1, match filename stem,
        source=='mod', no .fault/.pending quarantine, and no privilege escalation. Preserved.
      - Original trust/ stays intact inside the S1 backup directory.
    """
    src_trust = source_root_dir / "trust"
    dst_trust = target_root_dir / "trust"
    quarantine_dirs: list[Path] = [src_trust, dst_trust, *(extra_quarantine_dirs or [])]
    renewed_paths: list[str] = state.setdefault("renewed_trust_paths", [])
    renewed_norm = {_norm_abs(Path(p)) for p in renewed_paths}
    remaining: list[dict[str, Any]] = []

    def _is_any_quarantined(pkey: str, sha: str) -> bool:
        return any(_is_quarantined(qdir, pkey, sha) for qdir in quarantine_dirs)

    def _pick_source_allow(rec: dict[str, Any]) -> Path | None:
        # Prefer the immutable S1 backup copy so interrupted resume is idempotent.
        for candidate_list in (rec.get("backup_trust_files") or [], rec.get("old_trust_files") or []):
            for raw in candidate_list:
                p = Path(raw)
                if p.exists():
                    return p
        return None

    for rec in records:
        if not rec.get("had_legacy_grant"):
            remaining.append(rec)
            continue
        allow_src = _pick_source_allow(rec)
        parsed = _parse_trust_allow_file(allow_src) if allow_src is not None else None
        if parsed is None:
            remaining.append(rec)
            continue

        if rec["kind"] == "migrated_plugin":
            rel_low = rec["relative_path"].lower()
            if rel_low in existing_conflict_rels:
                remaining.append(rec)
                continue
            old_key = (rec.get("old_path_key") or "").lower()
            new_key = (rec.get("new_path_key") or "").lower()
            new_dll_raw = rec.get("new_dll_path")
            if not old_key or not new_key or not new_dll_raw:
                remaining.append(rec)
                continue
            if parsed["path_key"] != old_key:
                remaining.append(rec)
                continue
            if parsed["plugin_id"].lower() != (rec.get("plugin_id") or "").lower():
                remaining.append(rec)
                continue
            new_dll = Path(new_dll_raw)
            if not new_dll.exists() or _is_reparse_point(new_dll) or not new_dll.is_file():
                remaining.append(rec)
                continue
            actual_sha = _sha256_file(new_dll)
            if actual_sha != parsed["sha"]:
                remaining.append(rec)
                continue
            if _is_any_quarantined(old_key, actual_sha) or _is_any_quarantined(new_key, actual_sha):
                remaining.append(rec)
                continue
            renewed_bytes = (
                f"V3MF1\t{new_key}\tprimary\t{parsed['plugin_id']}\t{actual_sha}\t"
                f"{parsed['build']}\t{parsed['req_hex']}\t{parsed['granted_hex']}\n"
            ).encode("ascii")
            dst_allow = dst_trust / f"{new_key}.allow"
        elif rec["kind"] == "legacy_trust_grant":
            if parsed["source"] != "mod":
                remaining.append(rec)
                continue
            pkey = parsed["path_key"]
            sha = parsed["sha"]
            if _is_any_quarantined(pkey, sha):
                remaining.append(rec)
                continue
            renewed_bytes = parsed["raw"]
            dst_allow = dst_trust / f"{pkey}.allow"
        else:
            remaining.append(rec)
            continue

        dst_norm = _norm_abs(dst_allow)
        same_root = _norm_abs(source_root_dir) == _norm_abs(target_root_dir)
        if dst_allow.exists() and dst_norm not in renewed_norm:
            if _is_reparse_point(dst_allow) or not dst_allow.is_file():
                remaining.append(rec)
                continue
            # Do not clobber an unrelated target grant with different content.
            if dst_allow.read_bytes() != renewed_bytes and not (
                same_root and allow_src is not None and _norm_abs(dst_allow) == _norm_abs(Path(rec["old_trust_files"][0]))
            ):
                remaining.append(rec)
                continue

        _record_mkdirs(dst_allow.parent, binaries, state["created_dirs"])
        expected_sha = hashlib.sha256(renewed_bytes).hexdigest()
        _atomic_write_bytes(dst_allow, renewed_bytes)
        if _sha256_file(dst_allow) != expected_sha:
            raise MigrationRuntimeError("trust_renew_verify_failed", f"Renewed trust grant failed verification: {dst_allow}")
        if dst_norm not in existing_copied_dsts and not (same_root and dst_allow.exists() and dst_norm in {_norm_abs(Path(p)) for p in rec.get("old_trust_files") or []}):
            state["copied"].append({
                "src": str(allow_src),
                "dst": str(dst_allow),
                "sha256": expected_sha,
                "kind": "renewed_trust",
            })
            existing_copied_dsts.add(dst_norm)
        if dst_norm not in renewed_norm:
            renewed_paths.append(str(dst_allow))
            renewed_norm.add(dst_norm)
            state["trust_grants_renewed"] = int(state.get("trust_grants_renewed", 0)) + 1

    return remaining


def _conflict_destination(target_file: Path, source_sha256: str) -> Path:
    base = target_file.parent / f"{target_file.name}.legacy_v3mf.{source_sha256[:8]}.conflict"
    if not base.exists():
        return base
    if base.is_file() and not _is_reparse_point(base) and _sha256_file(base) == source_sha256:
        return base
    # Rare 8-hex collision with different content: widen hash prefix without overwriting.
    for length in (16, 32, 64):
        cand = target_file.parent / f"{target_file.name}.legacy_v3mf.{source_sha256[:length]}.conflict"
        if not cand.exists() or (cand.is_file() and not _is_reparse_point(cand) and _sha256_file(cand) == source_sha256):
            return cand
    idx = 1
    while True:
        cand = target_file.parent / f"{target_file.name}.legacy_v3mf.{source_sha256[:8]}.{idx}.conflict"
        if not cand.exists():
            return cand
        idx += 1


def _verify_existing_target_standard_entry(binaries: Path, target_root: str) -> bool:
    """Check whether binaries/version.dll + binaries/<target_root> already hold a complete 20-file standard layout."""
    for rel in release_members_for_root(target_root):
        path = binaries / Path(rel)
        if not path.exists():
            return False
        _assert_regular(path, directory=False)
        if path.stat().st_size == 0:
            return False
    return True


def _verify_backup_manifest(backup_dir: Path) -> dict[str, Any]:
    _assert_regular(backup_dir, directory=True)
    manifest_path = backup_dir / BACKUP_MANIFEST_NAME
    _assert_regular(manifest_path, directory=False)
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise PreflightError("corrupt_backup_manifest", f"Cannot read backup manifest: {exc}") from exc
    if not isinstance(manifest, dict) or manifest.get("schema_version") != SCHEMA_VERSION:
        raise PreflightError("corrupt_backup_manifest", "Invalid backup manifest schema.")
    files = manifest.get("files")
    if not isinstance(files, list):
        raise PreflightError("corrupt_backup_manifest", "Backup manifest missing files list.")
    for entry in files:
        bpath = backup_dir / Path(entry["backup_rel"])
        if not bpath.exists():
            raise PreflightError("missing_backup_file", f"Missing backup file: {bpath}")
        if _sha256_file(bpath) != entry["sha256"].lower():
            raise PreflightError("corrupt_backup_file", f"Backup SHA-256 mismatch: {bpath}")
    return manifest


def _enumerate_user_files(
    source_root_dir: Path,
    *,
    managed_rel_paths: set[str],
    skip_receipt: bool,
    skip_chain_config: bool,
) -> list[tuple[str, Path]]:
    """Collect regular user files under source_root_dir to migrate (excluding managed/trust/state)."""
    results: list[tuple[str, Path]] = []
    if not source_root_dir.exists():
        return results
    for path in sorted(source_root_dir.rglob("*"), key=lambda p: p.as_posix().lower()):
        if _is_reparse_point(path):
            raise PreflightError("reparse_point_detected", f"Refusing reparse point: {path}")
        if not path.is_file():
            continue
        rel = path.relative_to(source_root_dir).as_posix()
        rel_low = rel.lower()
        if rel_low == STATE_FILE_NAME.lower() or rel_low.endswith(TEMP_SUFFIX):
            continue
        if skip_receipt and rel_low == RECEIPT_NAME.lower():
            continue
        if skip_chain_config and rel_low == CHAIN_CONFIG_NAME.lower():
            continue
        if _is_trust_rel(rel):
            # Trust grants are backed up and reported in reapproval_required, never ported/forged.
            continue
        if rel_low in managed_rel_paths:
            continue
        results.append((rel, path))
    return results


# ---------------------------------------------------------------------------
# Core State Machine Operations
# ---------------------------------------------------------------------------

def _default_state_file(binaries: Path, target_root: str, override: Path | None = None) -> Path:
    if override is not None:
        return Path(os.path.abspath(str(override.expanduser())))
    return binaries / target_root / STATE_FILE_NAME


def _infer_target_root(target_root: str | None, package_dir: Path | None) -> str:
    """Resolve effective target_root before loading state so cross-root apply finds V3ModFramework/.migration_state.json."""
    if target_root is not None:
        return target_root
    if package_dir is not None:
        sums_path = package_dir / "SHA256SUMS.txt"
        if sums_path.exists():
            pkg_root, _ = parse_release_sums(sums_path, historical=False)
            return pkg_root
    return CURRENT_ROOT


def _load_state_file(path: Path) -> dict[str, Any] | None:
    if not path.exists():
        return None
    _assert_regular(path, directory=False)
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise PreflightError("corrupt_state_file", f"Corrupt migration state file {path}: {exc}") from exc
    if not isinstance(data, dict) or data.get("schema_version") != SCHEMA_VERSION:
        raise PreflightError("corrupt_state_file", f"Unsupported migration state schema in {path}")
    return data


def _format_response(
    command: str,
    exit_code: int,
    status_label: str,
    binaries: Path,
    target_root: str,
    state_file: Path,
    state: dict[str, Any] | None = None,
    *,
    errors: list[dict[str, str]] | None = None,
    warnings: list[str] | None = None,
    extra: dict[str, Any] | None = None,
) -> dict[str, Any]:
    st = state or {}
    payload: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "command": command,
        "ok": exit_code in (EXIT_OK, EXIT_CONFLICT_PRESERVED),
        "exit_code": exit_code,
        "status": status_label,
        "phase": st.get("phase", "NONE"),
        "binaries_dir": str(binaries),
        "target_root": target_root,
        "state_file": str(state_file),
        "backup_dir": st.get("backup_dir"),
        "has_unresolved_conflicts": bool(st.get("has_unresolved_conflicts", False)),
        "conflicts": list(st.get("conflicts", [])),
        "reapproval_required": list(st.get("reapproval_required", [])),
        "trust_grants_renewed": int(st.get("trust_grants_renewed", 0)),
        "protected_paths": list(st.get("protected_paths", [])),
        "legacy_v3mf": {
            "detected": bool(st.get("legacy_v3mf_detected", False)),
            "verified": bool(st.get("legacy_v3mf_verified", False)),
            "mode": st.get("legacy_v3mf_mode"),
            "partner_dll": st.get("legacy_partner_dll"),
            "removed": bool(st.get("legacy_v3mf_removed", False)),
        },
        "legacy_loader": {
            "detected": bool(st.get("legacy_loader_detected", False)),
            "verified": bool(st.get("legacy_loader_verified", False)),
            "removed": bool(st.get("legacy_loader_removed", False)),
            "plugins_dir_removed": bool(st.get("plugins_dir_removed", False)),
        },
        "errors": list(errors if errors is not None else st.get("errors", [])),
        "warnings": list(warnings if warnings is not None else st.get("warnings", [])),
    }
    if extra:
        payload.update(extra)
    return payload


def _analyze_preflight(
    binaries: Path,
    target_root: str | None,
    package_dir: Path | None,
    previous_sums: Path | None,
    legacy_loader_sha256: list[str] | None,
    legacy_loader_sums: Path | None,
    backup_root: Path | None,
    preserve_version_dll_as: str | None,
    state_file_override: Path | None,
    *,
    process_checker: Callable[[Path], bool] = is_victoria3_running,
    existing_state: dict[str, Any] | None = None,
    existing_backup_hashes: dict[str, str] | None = None,
) -> dict[str, Any]:
    """Run S0_PREFLIGHT checks and assemble an immutable execution plan (read-only)."""
    if process_checker(binaries):
        raise PreflightError("victoria3_running", "victoria3.exe is currently running. Close the game first.")

    _assert_regular(binaries, directory=True)
    for top in (CURRENT_ROOT, FRAMEWORK_ROOT, "plugins", PROTECTED_FREIGHT_DIR):
        p = binaries / top
        if p.exists():
            _assert_regular(p, directory=True)

    package_manifest: dict[str, str] | None = None
    resolved_target = target_root
    if package_dir is not None:
        pkg_root, package_manifest = _verify_package_files(package_dir, target_root)
        resolved_target = pkg_root
    elif resolved_target is None:
        resolved_target = CURRENT_ROOT

    if resolved_target not in VALID_ROOTS:
        raise PreflightError("invalid_target_root", f"Unsupported target root: {resolved_target}")

    # Validate previous release manifest if provided.
    previous_root: str | None = None
    previous_manifest: dict[str, str] = {}
    settings_rel_low = {s.lower() for s in SETTINGS_PACK_RELATIVE}
    if previous_sums is not None:
        previous_root, previous_manifest = parse_release_sums(previous_sums, historical=True)
        # During resume after S3, some files may already have been replaced; verify against disk or backup.
        for rel, digest in previous_manifest.items():
            live = binaries / Path(rel)
            rel_in_prev = rel.partition("/")[2].lower() if "/" in rel else ""
            if live.exists():
                actual = _sha256_file(live)
                if actual != digest:
                    backup_ok = bool(existing_backup_hashes and existing_backup_hashes.get(rel) == digest)
                    pkg_ok = bool(package_manifest and package_manifest.get(rel) == actual)
                    if rel_in_prev in settings_rel_low:
                        # Player-edited menu GUI/localization assets are preserved as .<sha256>.bak.
                        continue
                    if not (backup_ok or pkg_ok):
                        raise PreflightError(
                            "installed_release_modified",
                            f"Installed release file modified: {rel}",
                        )
            else:
                # Allow missing optional framework/settings files from older mixed upgrades only if recorded in backup.
                if not (existing_backup_hashes and existing_backup_hashes.get(rel) == digest):
                    raise PreflightError("installed_release_missing", f"Expected previous release file missing: {rel}")

    if previous_root == FRAMEWORK_ROOT and (binaries / FRAMEWORK_ROOT / RECEIPT_NAME).exists():
        raise PreflightError("ambiguous_install", "Ambiguous current and legacy V3ModFramework installation.")

    # Validate backup root lies outside game directory.
    resolved_backup_root = _validate_backup_root(
        backup_root if backup_root is not None else _default_backup_root(binaries),
        binaries,
    )

    # Detect and verify legacy V3ModFramework directory when present and not the current previous_root.
    # During cross-root resume (V3Performance -> V3ModFramework), a newly created V3ModFramework/
    # that did not exist before the migration MUST NOT be misclassified as an unverified legacy host;
    # similarly, a pre-existing v0.5.5-v0.5.7 data_only dir now holds S3 binaries on resume.
    legacy_dir = binaries / FRAMEWORK_ROOT
    if existing_state is not None and resolved_target == FRAMEWORK_ROOT and not existing_state.get("legacy_v3mf_detected", False):
        legacy_detected = False
        legacy_info: dict[str, Any] | None = None
    elif (existing_state is not None and existing_backup_hashes is not None
          and resolved_target == FRAMEWORK_ROOT
          and existing_state.get("legacy_v3mf_mode") == "data_only"):
        legacy_detected = True
        legacy_info = {
            "mode": "data_only",
            "entry_name": None,
            "entry_sha256": None,
            "partner_dll": None,
            "receipt": None,
        }
    else:
        legacy_detected = legacy_dir.exists() and previous_root != FRAMEWORK_ROOT
        legacy_info = None
    has_current_install = previous_root == CURRENT_ROOT or (binaries / CURRENT_ROOT / "V3ModFramework.dll").exists()
    if legacy_detected and legacy_info is None:
        legacy_info = _verify_legacy_v3mf(
            binaries,
            legacy_dir,
            resolved_target,
            has_current_install=has_current_install,
            existing_backup_hashes=existing_backup_hashes,
        )

    # Detect and verify legacy plugins/V3PerformanceLoader.dll.
    loader_path = binaries / Path(LEGACY_LOADER_REL)
    loader_detected = loader_path.exists() or bool(
        existing_backup_hashes and LEGACY_LOADER_REL in existing_backup_hashes
    )
    loader_verified = False
    loader_sha256: str | None = None
    allowed_loader_hashes: set[str] = set()
    for h in legacy_loader_sha256 or []:
        for part in h.split(","):
            token = part.strip().lower()
            if token:
                if not re.fullmatch(r"[a-f0-9]{64}", token):
                    raise PreflightError("invalid_loader_hash", f"Invalid SHA-256 value: {token}")
                allowed_loader_hashes.add(token)
    if legacy_loader_sums is not None:
        allowed_loader_hashes |= parse_loader_hashes_from_sums(legacy_loader_sums)
    if previous_sums is not None:
        allowed_loader_hashes |= parse_loader_hashes_from_sums(previous_sums)

    if loader_detected:
        if loader_path.exists():
            loader_sha256 = _sha256_file(loader_path)
        elif existing_backup_hashes and LEGACY_LOADER_REL in existing_backup_hashes:
            loader_sha256 = existing_backup_hashes[LEGACY_LOADER_REL]
        if not allowed_loader_hashes or loader_sha256 not in allowed_loader_hashes:
            raise PreflightError(
                "unverified_legacy_loader",
                "Found binaries/plugins/V3PerformanceLoader.dll without matching legacy release SHA-256. "
                "Pass --legacy-loader-sha256 or --legacy-loader-sums to verify ownership.",
            )
        loader_verified = True

    # Validate replacement standard entry availability & ownership of existing version.dll.
    preserve_partner: str | None = None
    if preserve_version_dll_as is not None:
        if not _is_safe_chain_name(preserve_version_dll_as):
            raise PreflightError(
                "invalid_chain_partner",
                f"Unsafe or reserved --preserve-version-dll-as name: {preserve_version_dll_as!r}",
            )
        if (binaries / preserve_version_dll_as).exists() and existing_backup_hashes is None:
            raise PreflightError(
                "chain_partner_exists",
                f"Chain target already exists: {binaries / preserve_version_dll_as}",
            )
        preserve_partner = preserve_version_dll_as

    version_path = binaries / ENTRY_FILE
    if package_manifest is None:
        # In-place migration without a new package requires an already-present 20-file standard root.
        if not _verify_existing_target_standard_entry(binaries, resolved_target):
            raise PreflightError(
                "missing_replacement_standard_entry",
                f"Target '{resolved_target}' does not have a complete 20-file standard entry and no --package was given.",
            )
        if legacy_info and legacy_info["mode"] == "standalone":
            raise PreflightError(
                "standalone_needs_package",
                "Migrating from standalone V3ModFramework (version.dll) requires --package to install the new standard entry.",
            )
    else:
        # When installing a new package, ensure existing version.dll is owned or explicitly chained.
        if version_path.exists() and existing_backup_hashes is None:
            cur_ver_sha = _sha256_file(version_path)
            owned_by_previous = previous_manifest.get(ENTRY_FILE) == cur_ver_sha
            owned_by_legacy_standalone = (
                legacy_info is not None
                and legacy_info["mode"] == "standalone"
                and legacy_info["entry_sha256"] == cur_ver_sha
            )
            already_new_entry = package_manifest[ENTRY_FILE] == cur_ver_sha
            if not (owned_by_previous or owned_by_legacy_standalone or already_new_entry):
                if preserve_partner is None:
                    raise PreflightError(
                        "unknown_version_dll",
                        "Existing binaries/version.dll is not a verified project build. "
                        "Provide --previous-sums or --preserve-version-dll-as <partner.dll>.",
                    )

    # Check target_root directory tree for reparse points if it already exists.
    target_dir = binaries / resolved_target
    if target_dir.exists():
        _assert_no_reparse_in_tree(target_dir)

    # Check existing source_root when doing cross-root (e.g. V3Performance -> V3ModFramework).
    cross_source_root: str | None = None
    if previous_root is not None and previous_root != resolved_target:
        cross_source_root = previous_root
        if (binaries / cross_source_root).exists():
            _assert_no_reparse_in_tree(binaries / cross_source_root)
    elif previous_root is None and resolved_target == FRAMEWORK_ROOT and (binaries / CURRENT_ROOT).exists():
        raise PreflightError(
            "unverified_v3performance",
            "Existing V3Performance directory requires --previous-sums to verify ownership.",
        )

    # Validate any existing non-legacy chain_dll.txt in target or cross-source.
    for check_root in filter(None, {resolved_target, cross_source_root}):
        cpath = binaries / check_root / CHAIN_CONFIG_NAME
        if cpath.exists():
            active = _read_chain_config(cpath)
            if active:
                allow_legacy = legacy_info is not None and legacy_info["mode"] == "chain"
                if not _is_safe_chain_name(active, allow_legacy_host=allow_legacy):
                    raise PreflightError(
                        "invalid_chain_target",
                        f"Reserved or invalid chain_dll.txt target '{active}' in {cpath}.",
                    )
                if active.lower() != LEGACY_CHAIN_ENTRY:
                    partner_path = binaries / active
                    if not partner_path.exists():
                        raise PreflightError("missing_chain_partner", f"Chain target missing: {partner_path}")
                    _assert_regular(partner_path, directory=False)

    # Plan user file copies & detect prospective conflicts without mutating disk.
    planned_copies: list[dict[str, Any]] = []
    planned_conflicts: list[dict[str, Any]] = []
    reapproval: list[dict[str, Any]] = []
    settings_to_preserve: list[dict[str, str]] = []

    target_managed_rel = {rel.lower() for rel in FULL_ROOT_RELATIVE}
    if package_manifest is not None:
        package_hashes_in_target = {
            rel[len(resolved_target) + 1:].lower(): sha
            for rel, sha in package_manifest.items()
            if rel.startswith(resolved_target + "/")
        }
    else:
        package_hashes_in_target = {}

    # Protect existing files in target_root against silent overwrite when installing --package.
    if package_manifest is not None and not (legacy_info is not None and resolved_target == FRAMEWORK_ROOT):
        for rel, pkg_sha in sorted(package_manifest.items()):
            if rel == ENTRY_FILE:
                continue
            live = binaries / Path(rel)
            if not live.exists():
                continue
            live_sha = _sha256_file(live)
            if live_sha == pkg_sha:
                continue
            rel_in_target = rel[len(resolved_target) + 1:]
            owned_by_previous = previous_manifest.get(rel) == live_sha
            owned_in_backup = bool(existing_backup_hashes and existing_backup_hashes.get(rel) == live_sha)
            if rel_in_target.lower() in settings_rel_low:
                # Preserve player-edited menu assets as <target_root>/<filename>.<sha256>.bak before overwrite.
                bak_path = target_dir / f"{live.name}.{live_sha}.bak"
                if bak_path.exists():
                    if _is_reparse_point(bak_path) or not bak_path.is_file() or _sha256_file(bak_path) != live_sha:
                        raise PreflightError(
                            "resource_backup_conflict",
                            f"Refusing to overwrite existing resource backup with different content: {bak_path}",
                        )
                if not owned_by_previous:
                    # Emit a .bak whenever the settings asset differs from both previous stock and incoming package.
                    settings_to_preserve.append({
                        "relative_path": rel_in_target,
                        "source_path": str(live),
                        "backup_path": str(bak_path),
                        "sha256": live_sha,
                    })
                continue
            if not (owned_by_previous or owned_in_backup):
                raise PreflightError(
                    "unowned_target_file",
                    f"Existing target file '{rel}' differs from incoming package and is not verified by --previous-sums.",
                )

    # Also check player-edited menu assets in cross_source_root when doing cross-root upgrade.
    if package_manifest is not None and cross_source_root is not None:
        for srel in sorted(SETTINGS_PACK_RELATIVE):
            src_rel_full = f"{cross_source_root}/{srel}"
            src_live = binaries / Path(src_rel_full)
            if not src_live.exists():
                continue
            src_sha = _sha256_file(src_live)
            pkg_sha = package_hashes_in_target.get(srel.lower())
            prev_sha = previous_manifest.get(src_rel_full)
            if pkg_sha and src_sha != pkg_sha and src_sha != prev_sha:
                bak_path = target_dir / f"{src_live.name}.{src_sha}.bak"
                if bak_path.exists():
                    if _is_reparse_point(bak_path) or not bak_path.is_file() or _sha256_file(bak_path) != src_sha:
                        raise PreflightError(
                            "resource_backup_conflict",
                            f"Refusing to overwrite existing resource backup with different content: {bak_path}",
                        )
                settings_to_preserve.append({
                    "relative_path": srel,
                    "source_path": str(src_live),
                    "backup_path": str(bak_path),
                    "sha256": src_sha,
                })

    def _plan_from_source(src_root_name: str, managed_skip: set[str], skip_receipt: bool, skip_chain: bool) -> None:
        src_dir = binaries / src_root_name
        if not src_dir.exists() or src_root_name == resolved_target:
            return
        for rel, src_path in _enumerate_user_files(
            src_dir,
            managed_rel_paths=managed_skip,
            skip_receipt=skip_receipt,
            skip_chain_config=skip_chain,
        ):
            src_sha = _sha256_file(src_path)
            dst_path = target_dir / Path(rel)
            rel_low = rel.lower()
            if rel_low in package_hashes_in_target:
                pkg_sha = package_hashes_in_target[rel_low]
                if src_sha != pkg_sha:
                    planned_conflicts.append({
                        "relative_path": rel,
                        "source_path": str(src_path),
                        "target_path": str(dst_path),
                        "conflict_copy_path": str(_conflict_destination(dst_path, src_sha)),
                        "source_sha256": src_sha,
                        "target_sha256": pkg_sha,
                    })
            elif dst_path.exists():
                dst_sha = _sha256_file(dst_path)
                if src_sha != dst_sha:
                    planned_conflicts.append({
                        "relative_path": rel,
                        "source_path": str(src_path),
                        "target_path": str(dst_path),
                        "conflict_copy_path": str(_conflict_destination(dst_path, src_sha)),
                        "source_sha256": src_sha,
                        "target_sha256": dst_sha,
                    })
            else:
                planned_copies.append({
                    "relative_path": rel,
                    "source_path": str(src_path),
                    "target_path": str(dst_path),
                    "sha256": src_sha,
                })
        reapproval.extend(
            _discover_third_party_plugins_and_trust(src_dir, target_dir, None, src_root_name)
        )

    if legacy_info is not None:
        if resolved_target != FRAMEWORK_ROOT:
            _plan_from_source(FRAMEWORK_ROOT, set(), skip_receipt=True, skip_chain=True)
        else:
            # Target is V3ModFramework and it already contains a verified legacy standalone/chain install.
            reapproval.extend(
                _discover_third_party_plugins_and_trust(legacy_dir, target_dir, None, FRAMEWORK_ROOT)
            )
            # Check for legacy user files colliding with incoming 20-file release paths.
            for rel, src_path in _enumerate_user_files(
                legacy_dir,
                managed_rel_paths=set(),
                skip_receipt=True,
                skip_chain_config=True,
            ):
                rel_low = rel.lower()
                if rel_low in package_hashes_in_target:
                    src_sha = _sha256_file(src_path)
                    if src_sha != package_hashes_in_target[rel_low]:
                        planned_conflicts.append({
                            "relative_path": rel,
                            "source_path": str(src_path),
                            "target_path": str(src_path),
                            "conflict_copy_path": str(_conflict_destination(src_path, src_sha)),
                            "source_sha256": src_sha,
                            "target_sha256": package_hashes_in_target[rel_low],
                        })

    if cross_source_root is not None:
        prev_managed_in_src = {
            rel[len(cross_source_root) + 1:].lower()
            for rel in previous_manifest
            if rel.startswith(cross_source_root + "/")
        }
        prev_managed_in_src |= {name.lower() for name in RETIRED_RELATIVE}
        skip_chain_cross = legacy_info is not None and legacy_info["mode"] == "chain"
        _plan_from_source(cross_source_root, prev_managed_in_src, skip_receipt=False, skip_chain=skip_chain_cross)

    protected = _collect_protected_paths(binaries, loader_verified=loader_verified)
    state_file = _default_state_file(binaries, resolved_target, state_file_override)

    return {
        "binaries": binaries,
        "target_root": resolved_target,
        "package_dir": package_dir,
        "package_manifest": package_manifest,
        "previous_sums": previous_sums,
        "previous_root": previous_root,
        "previous_manifest": previous_manifest,
        "cross_source_root": cross_source_root,
        "backup_root": resolved_backup_root,
        "state_file": state_file,
        "legacy_detected": legacy_detected,
        "legacy_info": legacy_info,
        "loader_detected": loader_detected,
        "loader_verified": loader_verified,
        "loader_sha256": loader_sha256,
        "preserve_partner": preserve_partner,
        "protected_paths": protected,
        "planned_copies": planned_copies,
        "planned_conflicts": planned_conflicts,
        "reapproval_required": reapproval,
        "settings_to_preserve": settings_to_preserve,
        "target_managed_rel": target_managed_rel,
    }


def _collect_backup_targets(plan: dict[str, Any]) -> list[tuple[str, Path]]:
    """Build deterministic list of (relative_posix_under_binaries, absolute_path) to back up in S1."""
    binaries: Path = plan["binaries"]
    target_root: str = plan["target_root"]
    items: dict[str, Path] = {}

    def _add_file(path: Path) -> None:
        if path.exists() and not _is_reparse_point(path) and path.is_file():
            rel = path.relative_to(binaries).as_posix()
            items[rel] = path

    def _add_tree(folder: Path) -> None:
        if not folder.exists():
            return
        _assert_no_reparse_in_tree(folder)
        for f in sorted(folder.rglob("*"), key=lambda p: p.as_posix().lower()):
            if f.is_file():
                rel = f.relative_to(binaries).as_posix()
                if f.name == STATE_FILE_NAME or f.name.endswith(TEMP_SUFFIX):
                    continue
                items[rel] = f

    _add_file(binaries / ENTRY_FILE)
    if plan["legacy_info"] is not None:
        if plan["legacy_info"]["mode"] == "chain":
            _add_file(binaries / LEGACY_CHAIN_ENTRY)
        _add_tree(binaries / FRAMEWORK_ROOT)

    if plan["loader_verified"]:
        _add_file(binaries / Path(LEGACY_LOADER_REL))

    if plan["cross_source_root"]:
        _add_tree(binaries / plan["cross_source_root"])

    # Back up existing target files that may be replaced, modified, or retired.
    _add_file(binaries / target_root / CHAIN_CONFIG_NAME)
    if plan["package_manifest"] is not None:
        for rel in plan["package_manifest"]:
            _add_file(binaries / Path(rel))
    if plan["previous_manifest"]:
        for rel in plan["previous_manifest"]:
            _add_file(binaries / Path(rel))
    if target_root == CURRENT_ROOT:
        for rdll in RETIRED_RELATIVE:
            _add_file(binaries / CURRENT_ROOT / rdll)

    return sorted(items.items(), key=lambda pair: pair[0].lower())


def _rollback_from_state(state: dict[str, Any], state_file: Path) -> dict[str, Any]:
    """Execute S4R_ROLLBACK: remove newly created files, restore all backed-up files, remove new empty dirs."""
    binaries = Path(state["binaries_dir"])
    backup_dir_raw = state.get("backup_dir")
    if not backup_dir_raw:
        raise MigrationRuntimeError("missing_backup_dir", "State file has no backup_dir for rollback.")
    backup_dir = Path(backup_dir_raw)
    manifest = _verify_backup_manifest(backup_dir)

    state["phase"] = "S4R_ROLLBACK"
    state["updated_at"] = _utc_now()
    if state_file.parent.exists():
        _atomic_write_json(state_file, state)

    backed_up_rel = {entry["relative_path"].lower(): entry for entry in manifest["files"]}

    # 1. Remove any newly created files (reverse order) that did not exist in the backup.
    for record in reversed(state.get("copied", [])):
        dst = Path(record["dst"])
        try:
            rel = dst.relative_to(binaries).as_posix().lower()
        except ValueError:
            continue
        if rel not in backed_up_rel and dst.exists() and not _is_reparse_point(dst) and dst.is_file():
            dst.unlink()

    # Also remove any stray temp files under binaries/target_root or binaries root.
    for folder in (binaries, binaries / state["target_root"]):
        if folder.exists() and folder.is_dir() and not _is_reparse_point(folder):
            for tmp in folder.glob(f"*{TEMP_SUFFIX}"):
                if tmp.is_file() and not _is_reparse_point(tmp):
                    tmp.unlink()

    # Also remove preserved partner file if we moved version.dll into it.
    preserved_partner = state.get("preserved_partner_dll")
    if preserved_partner:
        ppath = binaries / preserved_partner
        if ppath.relative_to(binaries).as_posix().lower() not in backed_up_rel and ppath.exists():
            ppath.unlink()

    # 2. Restore backed-up files: non-entry files first, entry DLLs last for atomic consistency.
    entry_names_low = {ENTRY_FILE.lower(), LEGACY_CHAIN_ENTRY.lower(), LEGACY_LOADER_REL.lower()}
    non_entries = [e for e in manifest["files"] if e["relative_path"].lower() not in entry_names_low]
    entries = [e for e in manifest["files"] if e["relative_path"].lower() in entry_names_low]

    for entry in non_entries + entries:
        src = backup_dir / Path(entry["backup_rel"])
        dst = binaries / Path(entry["relative_path"])
        _atomic_copy_verified(src, dst, entry["sha256"])

    # 3. Record ROLLED_BACK in backup_dir and remove newly created empty directories.
    state["phase"] = "ROLLED_BACK"
    state["updated_at"] = _utc_now()
    _atomic_write_json(backup_dir / "rollback_state.json", state)

    target_root_was_created = _norm_abs(binaries / state["target_root"]) in {
        _norm_abs(Path(d)) for d in state.get("created_dirs", [])
    }
    if target_root_was_created and state_file.exists():
        state_file.unlink()
    elif state_file.parent.exists():
        _atomic_write_json(state_file, state)

    for folder_str in reversed(state.get("created_dirs", [])):
        folder = Path(folder_str)
        if folder.exists() and not _is_reparse_point(folder) and folder.is_dir():
            if not any(folder.iterdir()):
                folder.rmdir()

    return state


def _remove_regular_tree_safely(
    root: Path,
    *,
    expected_files: set[str] | None = None,
    reject_current_markers: bool = True,
) -> list[str]:
    """Delete regular files and empty subdirs inside root without following reparse points."""
    _assert_no_reparse_in_tree(root)
    removed: list[str] = []
    # Double-check current install markers right before removal when cleaning legacy V3ModFramework/.
    if reject_current_markers:
        for item in root.iterdir():
            if item.name.lower() in CURRENT_INSTALL_MARKERS:
                raise MigrationRuntimeError(
                    "v3mf_contains_current_binaries",
                    f"Aborting removal of {root}: found '{item.name}'.",
                )
    all_entries = sorted(root.rglob("*"), key=lambda p: len(p.parts), reverse=True)
    for entry in all_entries:
        if _is_reparse_point(entry):
            raise MigrationRuntimeError("reparse_point_detected", f"Refusing to remove reparse point: {entry}")
        if entry.is_file():
            entry.unlink()
            removed.append(str(entry))
        elif entry.is_dir():
            if not any(entry.iterdir()):
                entry.rmdir()
    if root.exists() and not any(root.iterdir()):
        root.rmdir()
        removed.append(str(root))
    return removed


def _execute_phases(
    plan: dict[str, Any],
    state: dict[str, Any],
    *,
    start_phase: str,
    fault_hook: Callable[[str, dict[str, Any]], None] | None = None,
) -> tuple[int, str, dict[str, Any]]:
    """Run S1 -> S2 -> S3 -> S4 with persistence and automatic S4R_ROLLBACK on error."""
    binaries: Path = plan["binaries"]
    target_root: str = plan["target_root"]
    target_dir = binaries / target_root
    state_file: Path = plan["state_file"]
    phase_order = ["S1_BACKUP", "S2_STAGE_AND_COPY", "S3_COMMIT_ENTRY", "S4_VERIFY_AND_CLEANUP"]
    start_idx = phase_order.index(start_phase)

    def _save_state() -> None:
        state["updated_at"] = _utc_now()
        _record_mkdirs(state_file.parent, binaries, state["created_dirs"])
        _atomic_write_json(state_file, state)

    def _maybe_fault(point: str) -> None:
        if fault_hook is not None:
            fault_hook(point, state)

    try:
        # ------------------------------------------------------------------
        # S1_BACKUP: Create backup tree + SHA-256 manifest outside game dir.
        # ------------------------------------------------------------------
        if start_idx <= 0:
            state["phase"] = "S1_BACKUP"
            backup_dir = plan["backup_root"] / f"v3_migrate_{state['migration_id']}"
            backup_dir.mkdir(parents=True, exist_ok=True)
            backup_files: list[dict[str, Any]] = []
            for rel, src_path in _collect_backup_targets(plan):
                sha = _sha256_file(src_path)
                dst_backup = backup_dir / "files" / Path(rel)
                _atomic_copy_verified(src_path, dst_backup, sha)
                backup_files.append({
                    "relative_path": rel,
                    "backup_rel": (Path("files") / Path(rel)).as_posix(),
                    "sha256": sha,
                    "size": src_path.stat().st_size,
                })
            manifest_path = backup_dir / BACKUP_MANIFEST_NAME
            _atomic_write_json(
                manifest_path,
                {
                    "schema_version": SCHEMA_VERSION,
                    "migration_id": state["migration_id"],
                    "binaries_dir": str(binaries),
                    "target_root": target_root,
                    "created_at": _utc_now(),
                    "files": backup_files,
                },
            )
            state["backup_dir"] = str(backup_dir)
            state["backup_manifest_path"] = str(manifest_path)
            _save_state()
            _maybe_fault("after_S1_BACKUP")

        backup_dir = Path(state["backup_dir"])
        backup_manifest = _verify_backup_manifest(backup_dir)
        backup_index = {e["relative_path"].lower(): e for e in backup_manifest["files"]}

        # ------------------------------------------------------------------
        # S2_STAGE_AND_COPY: Lossless user-data migration + conflict handling.
        # ------------------------------------------------------------------
        if start_idx <= 1:
            state["phase"] = "S2_STAGE_AND_COPY"
            _save_state()
            _maybe_fault("before_S2_COPY")

            package_manifest: dict[str, str] | None = plan["package_manifest"]
            package_hashes_in_target = (
                {
                    rel[len(target_root) + 1:].lower(): sha
                    for rel, sha in package_manifest.items()
                    if rel.startswith(target_root + "/")
                }
                if package_manifest is not None
                else {}
            )

            existing_conflict_keys = {
                (c["relative_path"].lower(), c["source_sha256"].lower())
                for c in state.get("conflicts", [])
            }
            existing_copied_dsts = {_norm_abs(Path(c["dst"])) for c in state.get("copied", [])}
            reapproval_items: list[dict[str, Any]] = []

            extra_q_dirs: list[Path] = []
            for rname in (FRAMEWORK_ROOT, plan["cross_source_root"]):
                if rname:
                    extra_q_dirs.append(backup_dir / "files" / rname / "trust")

            def _migrate_source_tree(
                src_root_name: str,
                managed_skip: set[str],
                skip_receipt: bool,
                skip_chain: bool,
            ) -> None:
                src_dir = binaries / src_root_name
                if not src_dir.exists():
                    return
                _preserve_quarantine_markers(
                    backup_dir / "files" / src_root_name / "trust",
                    target_dir / "trust",
                    binaries=binaries,
                    state=state,
                    existing_copied_dsts=existing_copied_dsts,
                )
                discovered_reapp = _discover_third_party_plugins_and_trust(
                    src_dir, target_dir, backup_dir / "files", src_root_name
                )
                if src_root_name == target_root:
                    # Target is same directory as legacy V3ModFramework: check collisions with incoming package.
                    for rel, src_path in _enumerate_user_files(
                        src_dir,
                        managed_rel_paths=managed_skip,
                        skip_receipt=skip_receipt,
                        skip_chain_config=skip_chain,
                    ):
                        rel_low = rel.lower()
                        if rel_low in package_hashes_in_target:
                            src_sha = _sha256_file(src_path)
                            if src_sha != package_hashes_in_target[rel_low]:
                                conflict_dst = _conflict_destination(src_path, src_sha)
                                _record_mkdirs(conflict_dst.parent, binaries, state["created_dirs"])
                                _atomic_copy_verified(src_path, conflict_dst, src_sha)
                                if _norm_abs(conflict_dst) not in existing_copied_dsts:
                                    state["copied"].append({
                                        "src": str(src_path),
                                        "dst": str(conflict_dst),
                                        "sha256": src_sha,
                                        "kind": "conflict_copy",
                                    })
                                    existing_copied_dsts.add(_norm_abs(conflict_dst))
                                key = (rel_low, src_sha)
                                if key not in existing_conflict_keys:
                                    state["conflicts"].append({
                                        "relative_path": rel,
                                        "source_path": str(src_path),
                                        "target_path": str(src_path),
                                        "conflict_copy_path": str(conflict_dst),
                                        "source_sha256": src_sha,
                                        "target_sha256": package_hashes_in_target[rel_low],
                                    })
                                    existing_conflict_keys.add(key)
                                state["has_unresolved_conflicts"] = True
                    conflict_rels = {c["relative_path"].lower() for c in state.get("conflicts", [])}
                    reapproval_items.extend(
                        _renew_trust_grants(
                            discovered_reapp,
                            source_root_dir=src_dir,
                            target_root_dir=target_dir,
                            extra_quarantine_dirs=extra_q_dirs,
                            binaries=binaries,
                            state=state,
                            existing_copied_dsts=existing_copied_dsts,
                            existing_conflict_rels=conflict_rels,
                        )
                    )
                    return

                for rel, src_path in _enumerate_user_files(
                    src_dir,
                    managed_rel_paths=managed_skip,
                    skip_receipt=skip_receipt,
                    skip_chain_config=skip_chain,
                ):
                    _maybe_fault(f"during_S2_COPY:{rel}")
                    src_sha = _sha256_file(src_path)
                    dst_path = target_dir / Path(rel)
                    rel_low = rel.lower()

                    if rel_low in package_hashes_in_target:
                        pkg_sha = package_hashes_in_target[rel_low]
                        if src_sha == pkg_sha:
                            continue
                        conflict_dst = _conflict_destination(dst_path, src_sha)
                        _record_mkdirs(conflict_dst.parent, binaries, state["created_dirs"])
                        _atomic_copy_verified(src_path, conflict_dst, src_sha)
                        if _norm_abs(conflict_dst) not in existing_copied_dsts:
                            state["copied"].append({
                                "src": str(src_path),
                                "dst": str(conflict_dst),
                                "sha256": src_sha,
                                "kind": "conflict_copy",
                            })
                            existing_copied_dsts.add(_norm_abs(conflict_dst))
                        key = (rel_low, src_sha)
                        if key not in existing_conflict_keys:
                            state["conflicts"].append({
                                "relative_path": rel,
                                "source_path": str(src_path),
                                "target_path": str(dst_path),
                                "conflict_copy_path": str(conflict_dst),
                                "source_sha256": src_sha,
                                "target_sha256": pkg_sha,
                            })
                            existing_conflict_keys.add(key)
                        state["has_unresolved_conflicts"] = True
                        _save_state()
                        continue

                    if dst_path.exists():
                        dst_sha = _sha256_file(dst_path)
                        if src_sha == dst_sha:
                            # Same name & same content -> deduplicate cleanly.
                            continue
                        # Same name & different content -> keep both; target stays untouched.
                        conflict_dst = _conflict_destination(dst_path, src_sha)
                        _record_mkdirs(conflict_dst.parent, binaries, state["created_dirs"])
                        _atomic_copy_verified(src_path, conflict_dst, src_sha)
                        if _norm_abs(conflict_dst) not in existing_copied_dsts:
                            state["copied"].append({
                                "src": str(src_path),
                                "dst": str(conflict_dst),
                                "sha256": src_sha,
                                "kind": "conflict_copy",
                            })
                            existing_copied_dsts.add(_norm_abs(conflict_dst))
                        key = (rel_low, src_sha)
                        if key not in existing_conflict_keys:
                            state["conflicts"].append({
                                "relative_path": rel,
                                "source_path": str(src_path),
                                "target_path": str(dst_path),
                                "conflict_copy_path": str(conflict_dst),
                                "source_sha256": src_sha,
                                "target_sha256": dst_sha,
                            })
                            existing_conflict_keys.add(key)
                        state["has_unresolved_conflicts"] = True
                        _save_state()
                        continue

                    _record_mkdirs(dst_path.parent, binaries, state["created_dirs"])
                    _atomic_copy_verified(src_path, dst_path, src_sha)
                    if _norm_abs(dst_path) not in existing_copied_dsts:
                        state["copied"].append({
                            "src": str(src_path),
                            "dst": str(dst_path),
                            "sha256": src_sha,
                            "kind": "user_data",
                        })
                        existing_copied_dsts.add(_norm_abs(dst_path))
                    _save_state()

                conflict_rels = {c["relative_path"].lower() for c in state.get("conflicts", [])}
                reapproval_items.extend(
                    _renew_trust_grants(
                        discovered_reapp,
                        source_root_dir=src_dir,
                        target_root_dir=target_dir,
                        extra_quarantine_dirs=extra_q_dirs,
                        binaries=binaries,
                        state=state,
                        existing_copied_dsts=existing_copied_dsts,
                        existing_conflict_rels=conflict_rels,
                    )
                )

            if plan["legacy_info"] is not None:
                _migrate_source_tree(FRAMEWORK_ROOT, set(), skip_receipt=True, skip_chain=True)
            if plan["cross_source_root"] is not None:
                prev_managed = {
                    rel[len(plan["cross_source_root"]) + 1:].lower()
                    for rel in plan["previous_manifest"]
                    if rel.startswith(plan["cross_source_root"] + "/")
                }
                prev_managed |= {name.lower() for name in RETIRED_RELATIVE}
                skip_chain_cross = plan["legacy_info"] is not None and plan["legacy_info"]["mode"] == "chain"
                _migrate_source_tree(
                    plan["cross_source_root"],
                    prev_managed,
                    skip_receipt=False,
                    skip_chain=skip_chain_cross,
                )

            # Deduplicate reapproval_required list stably.
            seen_reapp: set[tuple[Any, ...]] = set()
            merged_reapp: list[dict[str, Any]] = []
            for item in state.get("reapproval_required", []) + reapproval_items:
                k = (item.get("kind"), item.get("relative_path"), item.get("old_path_key"))
                if k not in seen_reapp:
                    seen_reapp.add(k)
                    merged_reapp.append(item)
            state["reapproval_required"] = merged_reapp
            _save_state()
            _maybe_fault("after_S2_STAGE_AND_COPY")

        # ------------------------------------------------------------------
        # S3_COMMIT_ENTRY: Install 20 release files, atomic swap version.dll,
        # repair chain_dll.txt, remove verified legacy entries & loader.
        # ------------------------------------------------------------------
        if start_idx <= 2:
            state["phase"] = "S3_COMMIT_ENTRY"
            _save_state()
            _maybe_fault("before_S3_COMMIT_ENTRY")

            existing_copied_dsts = {_norm_abs(Path(c["dst"])) for c in state.get("copied", [])}
            existing_moved_srcs = {m["src"].lower() for m in state.get("moved", [])}

            package_manifest = plan["package_manifest"]
            package_dir: Path | None = plan["package_dir"]

            # Preserve third-party version.dll as chain partner if explicitly requested.
            if plan["preserve_partner"] and (binaries / ENTRY_FILE).exists():
                partner_dst = binaries / plan["preserve_partner"]
                if not partner_dst.exists():
                    orig_entry = backup_index.get(ENTRY_FILE.lower())
                    if orig_entry:
                        _atomic_copy_verified(
                            backup_dir / Path(orig_entry["backup_rel"]),
                            partner_dst,
                            orig_entry["sha256"],
                        )
                        state["preserved_partner_dll"] = plan["preserve_partner"]
                        _save_state()

            # 1. Preserve player-edited menu assets (<target_root>/<name>.<sha256>.bak) before installing release files.
            for item in plan.get("settings_to_preserve", []):
                src = Path(item["source_path"])
                bak = Path(item["backup_path"])
                sha = item["sha256"]
                if not bak.exists():
                    # If resuming after the live file was already replaced, read from verified S1 backup.
                    effective_src = src
                    if not effective_src.exists() or _sha256_file(effective_src) != sha:
                        rel_under_bin = src.relative_to(binaries).as_posix().lower()
                        bentry = backup_index.get(rel_under_bin)
                        if bentry is None:
                            raise MigrationRuntimeError("resource_backup_source_missing", f"Missing source for resource backup: {src}")
                        effective_src = backup_dir / Path(bentry["backup_rel"])
                    _record_mkdirs(bak.parent, binaries, state["created_dirs"])
                    _atomic_copy_verified(effective_src, bak, sha)
                    if _norm_abs(bak) not in existing_copied_dsts:
                        state["copied"].append({
                            "src": str(src),
                            "dst": str(bak),
                            "sha256": sha,
                            "kind": "preserved_resource",
                        })
                        existing_copied_dsts.add(_norm_abs(bak))
                preserved_list = state.setdefault("preserved_resources", [])
                if str(bak) not in preserved_list:
                    preserved_list.append(str(bak))

            # 2. Install the 19 non-entry release files under target_root first.
            if package_manifest is not None and package_dir is not None:
                for rel, digest in sorted(package_manifest.items()):
                    if rel == ENTRY_FILE:
                        continue
                    _maybe_fault(f"during_S3_RELEASE:{rel}")
                    src = package_dir / Path(rel)
                    dst = binaries / Path(rel)
                    _record_mkdirs(dst.parent, binaries, state["created_dirs"])
                    _atomic_copy_verified(src, dst, digest)
                    if _norm_abs(dst) not in existing_copied_dsts:
                        state["copied"].append({
                            "src": str(src),
                            "dst": str(dst),
                            "sha256": digest,
                            "kind": "release",
                        })
                        existing_copied_dsts.add(_norm_abs(dst))

                # Retire obsolete 3 DLLs in V3Performance/ if verified via previous_sums.
                if target_root == CURRENT_ROOT:
                    for rdll in sorted(RETIRED_RELATIVE):
                        rel = f"{CURRENT_ROOT}/{rdll}"
                        live = binaries / Path(rel)
                        if live.exists() and rel in plan["previous_manifest"]:
                            _maybe_fault(f"during_S3_RETIRE:{rel}")
                            live.unlink()
                            if rel.lower() not in existing_moved_srcs:
                                bentry = backup_index.get(rel.lower(), {})
                                state["moved"].append({
                                    "src": rel,
                                    "backup": str(backup_dir / Path(bentry.get("backup_rel", rel))),
                                    "sha256": bentry.get("sha256", ""),
                                    "kind": "retired_dll",
                                })
                                existing_moved_srcs.add(rel.lower())

                # 2. Atomically replace binaries/version.dll via .tmp + os.replace.
                _maybe_fault("before_S3_VERSION_DLL")
                ver_src = package_dir / ENTRY_FILE
                ver_dst = binaries / ENTRY_FILE
                ver_sha = package_manifest[ENTRY_FILE]
                _atomic_copy_verified(ver_src, ver_dst, ver_sha)
                if _norm_abs(ver_dst) not in existing_copied_dsts:
                    state["copied"].append({
                        "src": str(ver_src),
                        "dst": str(ver_dst),
                        "sha256": ver_sha,
                        "kind": "release_entry",
                    })
                    existing_copied_dsts.add(_norm_abs(ver_dst))
                _save_state()

            # 3. Clean/restore chain_dll.txt so it never points to v3mod_framework.dll.
            target_chain = target_dir / CHAIN_CONFIG_NAME
            desired_partner: str | None = plan["preserve_partner"]
            if desired_partner is None and plan["legacy_info"] is not None:
                desired_partner = plan["legacy_info"].get("partner_dll")

            if target_chain.exists():
                active_chain = _read_chain_config(target_chain)
                if active_chain and active_chain.lower() == LEGACY_CHAIN_ENTRY:
                    if desired_partner:
                        _atomic_write_bytes(target_chain, (desired_partner + "\n").encode("utf-8"))
                    else:
                        target_chain.unlink()
                        rel = f"{target_root}/{CHAIN_CONFIG_NAME}"
                        if rel.lower() not in existing_moved_srcs:
                            bentry = backup_index.get(rel.lower(), {})
                            state["moved"].append({
                                "src": rel,
                                "backup": str(backup_dir / Path(bentry.get("backup_rel", rel))),
                                "sha256": bentry.get("sha256", ""),
                                "kind": "old_chain",
                            })
                            existing_moved_srcs.add(rel.lower())
                elif desired_partner and active_chain and active_chain.lower() != desired_partner.lower():
                    # Target already chains to a different valid partner; preserve both as conflict.
                    partner_bytes = (desired_partner + "\n").encode("utf-8")
                    psha = hashlib.sha256(partner_bytes).hexdigest()
                    cdst = _conflict_destination(target_chain, psha)
                    _atomic_write_bytes(cdst, partner_bytes)
                    state["copied"].append({
                        "src": str(binaries / FRAMEWORK_ROOT / RECEIPT_NAME),
                        "dst": str(cdst),
                        "sha256": psha,
                        "kind": "conflict_copy",
                    })
                    state["conflicts"].append({
                        "relative_path": CHAIN_CONFIG_NAME,
                        "source_path": str(binaries / FRAMEWORK_ROOT / RECEIPT_NAME),
                        "target_path": str(target_chain),
                        "conflict_copy_path": str(cdst),
                        "source_sha256": psha,
                        "target_sha256": _sha256_file(target_chain),
                    })
                    state["has_unresolved_conflicts"] = True
            elif desired_partner:
                _record_mkdirs(target_chain.parent, binaries, state["created_dirs"])
                _atomic_write_bytes(target_chain, (desired_partner + "\n").encode("utf-8"))
                if _norm_abs(target_chain) not in existing_copied_dsts:
                    state["copied"].append({
                        "src": "receipt_chain_restore",
                        "dst": str(target_chain),
                        "sha256": _sha256_file(target_chain),
                        "kind": "chain_config",
                    })
                    existing_copied_dsts.add(_norm_abs(target_chain))

            # 4. Remove verified legacy v3mod_framework.dll (already backed up in S1).
            if plan["legacy_info"] is not None and plan["legacy_info"]["mode"] == "chain":
                legacy_dll = binaries / LEGACY_CHAIN_ENTRY
                if legacy_dll.exists():
                    _maybe_fault("during_S3_REMOVE_LEGACY_DLL")
                    if _sha256_file(legacy_dll) != plan["legacy_info"]["entry_sha256"]:
                        raise MigrationRuntimeError(
                            "legacy_dll_changed_mid_migration",
                            f"{legacy_dll} changed before removal.",
                        )
                    legacy_dll.unlink()
                    if LEGACY_CHAIN_ENTRY.lower() not in existing_moved_srcs:
                        bentry = backup_index.get(LEGACY_CHAIN_ENTRY.lower(), {})
                        state["moved"].append({
                            "src": LEGACY_CHAIN_ENTRY,
                            "backup": str(backup_dir / Path(bentry.get("backup_rel", LEGACY_CHAIN_ENTRY))),
                            "sha256": bentry.get("sha256", ""),
                            "kind": "legacy_entry",
                        })
                        existing_moved_srcs.add(LEGACY_CHAIN_ENTRY.lower())

            # 5. Remove verified plugins/V3PerformanceLoader.dll ONLY AFTER verifying replacement standard entry.
            if plan["loader_verified"]:
                if not _verify_existing_target_standard_entry(binaries, target_root):
                    raise MigrationRuntimeError(
                        "replacement_entry_not_verified",
                        "Refusing to remove plugins/V3PerformanceLoader.dll: replacement standard entry incomplete.",
                    )
                if package_manifest is not None:
                    if _sha256_file(binaries / ENTRY_FILE) != package_manifest[ENTRY_FILE]:
                        raise MigrationRuntimeError(
                            "replacement_entry_hash_mismatch",
                            "Replacement version.dll SHA-256 verification failed.",
                        )
                loader_live = binaries / Path(LEGACY_LOADER_REL)
                if loader_live.exists():
                    _maybe_fault("during_S3_REMOVE_LOADER")
                    if _sha256_file(loader_live) != plan["loader_sha256"]:
                        raise MigrationRuntimeError(
                            "legacy_loader_changed_mid_migration",
                            "plugins/V3PerformanceLoader.dll changed before removal.",
                        )
                    loader_live.unlink()
                    state["legacy_loader_removed"] = True
                    if LEGACY_LOADER_REL.lower() not in existing_moved_srcs:
                        bentry = backup_index.get(LEGACY_LOADER_REL.lower(), {})
                        state["moved"].append({
                            "src": LEGACY_LOADER_REL,
                            "backup": str(backup_dir / Path(bentry.get("backup_rel", LEGACY_LOADER_REL))),
                            "sha256": bentry.get("sha256", ""),
                            "kind": "legacy_loader",
                        })
                        existing_moved_srcs.add(LEGACY_LOADER_REL.lower())
                else:
                    state["legacy_loader_removed"] = True

            _save_state()
            _maybe_fault("after_S3_COMMIT_ENTRY")

        # ------------------------------------------------------------------
        # S4_VERIFY_AND_CLEANUP: Verify single host + integrity; clean old
        # roots ONLY when has_unresolved_conflicts == False & no missed files.
        # ------------------------------------------------------------------
        state["phase"] = "S4_VERIFY_AND_CLEANUP"
        _save_state()
        _maybe_fault("before_S4_VERIFY")

        # Verify single host and all 20 standard files.
        if not _verify_existing_target_standard_entry(binaries, target_root):
            raise MigrationRuntimeError("verify_incomplete_target", f"Target {target_root} failed 20-file check.")
        if plan["package_manifest"] is not None:
            for rel, digest in plan["package_manifest"].items():
                if _sha256_file(binaries / Path(rel)) != digest:
                    raise MigrationRuntimeError("verify_release_sha_mismatch", f"Release SHA-256 mismatch at {rel}")
        if plan["legacy_info"] is not None and plan["legacy_info"]["mode"] == "chain":
            if (binaries / LEGACY_CHAIN_ENTRY).exists():
                raise MigrationRuntimeError("verify_dual_host_remains", "v3mod_framework.dll still exists.")
        target_chain = target_dir / CHAIN_CONFIG_NAME
        if target_chain.exists():
            active = _read_chain_config(target_chain)
            if active and not _is_safe_chain_name(active, allow_legacy_host=False):
                raise MigrationRuntimeError("verify_reserved_chain", f"Target chain_dll.txt points to reserved '{active}'.")
            if active and not (binaries / active).exists():
                raise MigrationRuntimeError("verify_missing_chain_partner", f"Chain partner missing: {active}")

        # Verify zero missed user files in legacy V3ModFramework/ (and cross_source_root if any).
        def _verify_all_user_files_accounted(src_root_name: str, managed_skip: set[str], skip_receipt: bool, skip_chain: bool) -> None:
            src_dir = binaries / src_root_name
            if not src_dir.exists() or src_root_name == target_root:
                return
            for rel, src_path in _enumerate_user_files(
                src_dir,
                managed_rel_paths=managed_skip,
                skip_receipt=skip_receipt,
                skip_chain_config=skip_chain,
            ):
                src_sha = _sha256_file(src_path)
                dst_path = target_dir / Path(rel)
                if dst_path.exists() and not _is_reparse_point(dst_path) and _sha256_file(dst_path) == src_sha:
                    continue
                # Otherwise a matching verified conflict copy must exist.
                matched_conflict = False
                for conflict in state.get("conflicts", []):
                    if conflict["relative_path"].lower() == rel.lower():
                        cpath = Path(conflict["conflict_copy_path"])
                        if cpath.exists() and not _is_reparse_point(cpath) and _sha256_file(cpath) == src_sha:
                            matched_conflict = True
                            break
                if not matched_conflict:
                    raise MigrationRuntimeError(
                        "missed_user_file",
                        f"User file not verified in target or conflict copy: {src_path}",
                    )

        if plan["legacy_info"] is not None:
            _verify_all_user_files_accounted(FRAMEWORK_ROOT, set(), skip_receipt=True, skip_chain=True)
        if plan["cross_source_root"] is not None:
            prev_managed = {
                rel[len(plan["cross_source_root"]) + 1:].lower()
                for rel in plan["previous_manifest"]
                if rel.startswith(plan["cross_source_root"] + "/")
            }
            prev_managed |= {name.lower() for name in RETIRED_RELATIVE}
            skip_chain_cross = plan["legacy_info"] is not None and plan["legacy_info"]["mode"] == "chain"
            _verify_all_user_files_accounted(
                plan["cross_source_root"], prev_managed, skip_receipt=False, skip_chain=skip_chain_cross
            )

        # Conditional cleanup: ONLY remove old binaries/V3ModFramework/ when zero unresolved conflicts.
        if not state["has_unresolved_conflicts"]:
            if plan["legacy_info"] is not None and target_root != FRAMEWORK_ROOT:
                legacy_dir = binaries / FRAMEWORK_ROOT
                if legacy_dir.exists():
                    removed = _remove_regular_tree_safely(legacy_dir)
                    state["removed_legacy_paths"].extend(removed)
                    state["legacy_v3mf_removed"] = True
            elif plan["legacy_info"] is not None and target_root == FRAMEWORK_ROOT:
                # Target itself became V3ModFramework: remove legacy receipt & stale
                # unrenewed trust/*.allow files while keeping verified renewed grants
                # (and quarantine markers) live; full original trust/ stays in S1 backup.
                receipt_live = binaries / FRAMEWORK_ROOT / RECEIPT_NAME
                if receipt_live.exists():
                    receipt_live.unlink()
                    state["removed_legacy_paths"].append(str(receipt_live))
                trust_live = binaries / FRAMEWORK_ROOT / "trust"
                if trust_live.exists() and not _is_reparse_point(trust_live) and trust_live.is_dir():
                    renewed_norm = {_norm_abs(Path(p)) for p in state.get("renewed_trust_paths", [])}
                    for entry in sorted(trust_live.rglob("*"), key=lambda p: len(p.parts), reverse=True):
                        if _is_reparse_point(entry):
                            raise MigrationRuntimeError("reparse_point_detected", f"Refusing to remove reparse point: {entry}")
                        if entry.is_file():
                            if _norm_abs(entry) in renewed_norm or entry.suffix.lower() in (".fault", ".pending"):
                                continue
                            entry.unlink()
                            state["removed_legacy_paths"].append(str(entry))
                        elif entry.is_dir() and not any(entry.iterdir()):
                            entry.rmdir()
                    if trust_live.exists() and not any(trust_live.iterdir()):
                        trust_live.rmdir()
                        state["removed_legacy_paths"].append(str(trust_live))
            if plan["cross_source_root"] is not None:
                cdir = binaries / plan["cross_source_root"]
                if cdir.exists():
                    state["removed_legacy_paths"].extend(
                        _remove_regular_tree_safely(cdir, reject_current_markers=False)
                    )

        # Remove binaries/plugins/ ONLY if we removed V3PerformanceLoader.dll AND plugins/ is completely empty.
        if state.get("legacy_loader_removed"):
            plugins_dir = binaries / "plugins"
            if plugins_dir.exists() and not _is_reparse_point(plugins_dir) and plugins_dir.is_dir():
                if not any(plugins_dir.iterdir()):
                    plugins_dir.rmdir()
                    state["plugins_dir_removed"] = True
                    state["removed_legacy_paths"].append(str(plugins_dir))

        if state["has_unresolved_conflicts"]:
            state["phase"] = "COMPLETED_WITH_CONFLICTS"
            _save_state()
            return EXIT_CONFLICT_PRESERVED, "completed_with_conflicts", state

        state["phase"] = "COMPLETED"
        _save_state()
        return EXIT_OK, "completed", state

    except _SimulatedInterrupt:
        # Test-only simulated crash: leave persisted state mid-phase without rolling back.
        raise
    except Exception as exc:
        code = getattr(exc, "code", "migration_failed")
        msg = getattr(exc, "message", str(exc))
        state.setdefault("errors", []).append({"code": code, "message": msg})
        if state.get("backup_dir"):
            try:
                _rollback_from_state(state, state_file)
            except Exception as rb_exc:
                state["errors"].append({"code": "rollback_failed", "message": str(rb_exc)})
                state["phase"] = "FAILED"
                if state_file.parent.exists():
                    _atomic_write_json(state_file, state)
        else:
            state["phase"] = "FAILED"
        return EXIT_ERROR, "rolled_back" if state.get("phase") == "ROLLED_BACK" else "error", state


# ---------------------------------------------------------------------------
# High-level public API (for Python callers, tests, rehearse_upgrade, manager)
# ---------------------------------------------------------------------------

def run_plan(
    binaries: Path,
    *,
    target_root: str | None = None,
    package_dir: Path | None = None,
    previous_sums: Path | None = None,
    legacy_loader_sha256: list[str] | None = None,
    legacy_loader_sums: Path | None = None,
    backup_root: Path | None = None,
    preserve_version_dll_as: str | None = None,
    state_file: Path | None = None,
    process_checker: Callable[[Path], bool] = is_victoria3_running,
) -> dict[str, Any]:
    resolved_target = target_root or CURRENT_ROOT
    sfile = _default_state_file(binaries, resolved_target, state_file)
    try:
        resolved_target = _infer_target_root(target_root, package_dir)
        sfile = _default_state_file(binaries, resolved_target, state_file)
        plan = _analyze_preflight(
            binaries,
            target_root,
            package_dir,
            previous_sums,
            legacy_loader_sha256,
            legacy_loader_sums,
            backup_root,
            preserve_version_dll_as,
            state_file,
            process_checker=process_checker,
        )
        sfile = plan["state_file"]
        resolved_target = plan["target_root"]
        existing = _load_state_file(sfile)
        has_conflicts = bool(plan["planned_conflicts"])
        if existing and existing.get("phase") == "COMPLETED_WITH_CONFLICTS":
            has_conflicts = has_conflicts or bool(existing.get("has_unresolved_conflicts"))
        pseudo_state = {
            "phase": "S0_PREFLIGHT",
            "backup_dir": None,
            "has_unresolved_conflicts": has_conflicts,
            "conflicts": plan["planned_conflicts"],
            "reapproval_required": plan["reapproval_required"],
            "protected_paths": plan["protected_paths"],
            "legacy_v3mf_detected": plan["legacy_detected"],
            "legacy_v3mf_verified": plan["legacy_info"] is not None,
            "legacy_v3mf_mode": plan["legacy_info"]["mode"] if plan["legacy_info"] else None,
            "legacy_partner_dll": plan["legacy_info"]["partner_dll"] if plan["legacy_info"] else None,
            "legacy_loader_detected": plan["loader_detected"],
            "legacy_loader_verified": plan["loader_verified"],
        }
        code = EXIT_CONFLICT_PRESERVED if has_conflicts else EXIT_OK
        label = "ready_with_conflicts" if has_conflicts else "ready"
        return _format_response(
            "plan",
            code,
            label,
            binaries,
            resolved_target,
            sfile,
            pseudo_state,
            extra={
                "planned_copies_count": len(plan["planned_copies"]),
                "pending_resume": bool(existing and existing.get("phase") in IN_PROGRESS_PHASES),
                "existing_state_phase": existing.get("phase") if existing else None,
            },
        )
    except PreflightError as exc:
        return _format_response(
            "plan",
            EXIT_PREFLIGHT_BLOCKED,
            "preflight_blocked",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": exc.code, "message": exc.message}],
        )
    except Exception as exc:
        return _format_response(
            "plan",
            EXIT_ERROR,
            "error",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": "plan_error", "message": str(exc)}],
        )


def run_apply(
    binaries: Path,
    *,
    target_root: str | None = None,
    package_dir: Path | None = None,
    previous_sums: Path | None = None,
    legacy_loader_sha256: list[str] | None = None,
    legacy_loader_sums: Path | None = None,
    backup_root: Path | None = None,
    preserve_version_dll_as: str | None = None,
    state_file: Path | None = None,
    process_checker: Callable[[Path], bool] = is_victoria3_running,
    fault_hook: Callable[[str, dict[str, Any]], None] | None = None,
) -> dict[str, Any]:
    resolved_target = target_root or CURRENT_ROOT
    sfile = _default_state_file(binaries, resolved_target, state_file)
    try:
        resolved_target = _infer_target_root(target_root, package_dir)
        sfile = _default_state_file(binaries, resolved_target, state_file)
        # Check for an existing in-progress state first so apply can safely resume an interrupted run.
        existing = _load_state_file(sfile)
        if existing and existing.get("phase") in IN_PROGRESS_PHASES:
            return run_resume(
                binaries,
                target_root=existing.get("target_root", resolved_target),
                state_file=sfile,
                process_checker=process_checker,
                fault_hook=fault_hook,
            )

        existing_backup_hashes: dict[str, str] | None = None
        if existing and existing.get("phase") == "COMPLETED_WITH_CONFLICTS":
            # Verify backup manifest if present so repeat apply remains idempotent even after S3 moved legacy DLLs.
            if existing.get("backup_dir") and Path(existing["backup_dir"]).exists():
                bmanifest = _verify_backup_manifest(Path(existing["backup_dir"]))
                existing_backup_hashes = {e["relative_path"]: e["sha256"] for e in bmanifest["files"]}
            still_conflicting = False
            for c in existing.get("conflicts", []):
                cpath = Path(c["conflict_copy_path"])
                src_path = Path(c["source_path"])
                tgt_path = Path(c["target_path"])
                if cpath.exists() or (
                    src_path.exists() and tgt_path.exists() and _sha256_file(src_path) != _sha256_file(tgt_path)
                ):
                    still_conflicting = True
                    break
            if still_conflicting:
                if process_checker(binaries):
                    raise PreflightError("victoria3_running", "victoria3.exe is currently running. Close the game first.")
                return _format_response(
                    "apply",
                    EXIT_CONFLICT_PRESERVED,
                    "completed_with_conflicts",
                    binaries,
                    existing.get("target_root", resolved_target),
                    sfile,
                    existing,
                    extra={"idempotent": True},
                )

        plan = _analyze_preflight(
            binaries,
            target_root,
            package_dir,
            previous_sums,
            legacy_loader_sha256,
            legacy_loader_sums,
            backup_root,
            preserve_version_dll_as,
            state_file,
            process_checker=process_checker,
            existing_state=existing,
            existing_backup_hashes=existing_backup_hashes,
        )
        sfile = plan["state_file"]
        resolved_target = plan["target_root"]
        existing = _load_state_file(sfile)

        # Idempotent re-run checks.
        if existing and existing.get("phase") == "COMPLETED":
            nothing_to_migrate = (
                plan["legacy_info"] is None
                and not plan["loader_verified"]
                and plan["cross_source_root"] is None
            )
            package_already_applied = True
            if plan["package_manifest"] is not None:
                for rel, digest in plan["package_manifest"].items():
                    live = binaries / Path(rel)
                    if not live.exists() or _sha256_file(live) != digest:
                        package_already_applied = False
                        break
            if nothing_to_migrate and package_already_applied:
                return _format_response(
                    "apply",
                    EXIT_OK,
                    "idempotent",
                    binaries,
                    resolved_target,
                    sfile,
                    existing,
                    extra={"idempotent": True},
                )

        state: dict[str, Any] = {
            "schema_version": SCHEMA_VERSION,
            "migration_id": _new_migration_id(),
            "phase": "S0_PREFLIGHT",
            "binaries_dir": str(binaries),
            "target_root": resolved_target,
            "source_root": FRAMEWORK_ROOT if plan["legacy_info"] else plan["cross_source_root"],
            "backup_dir": None,
            "backup_manifest_path": None,
            "backup_root": str(plan["backup_root"]),
            "package_dir": str(package_dir) if package_dir is not None else None,
            "previous_sums_path": str(previous_sums) if previous_sums is not None else None,
            "legacy_loader_sha256": list(legacy_loader_sha256 or []),
            "legacy_loader_sums_path": str(legacy_loader_sums) if legacy_loader_sums is not None else None,
            "preserve_version_dll_as": preserve_version_dll_as,
            "legacy_v3mf_detected": plan["legacy_detected"],
            "legacy_v3mf_verified": plan["legacy_info"] is not None,
            "legacy_v3mf_mode": plan["legacy_info"]["mode"] if plan["legacy_info"] else None,
            "legacy_partner_dll": plan["legacy_info"]["partner_dll"] if plan["legacy_info"] else None,
            "legacy_v3mf_removed": False,
            "legacy_loader_detected": plan["loader_detected"],
            "legacy_loader_verified": plan["loader_verified"],
            "legacy_loader_removed": False,
            "plugins_dir_removed": False,
            "has_unresolved_conflicts": False,
            "protected_paths": plan["protected_paths"],
            "copied": [],
            "created_dirs": [],
            "moved": [],
            "conflicts": [],
            "reapproval_required": [],
            "renewed_trust_paths": [],
            "trust_grants_renewed": 0,
            "removed_legacy_paths": [],
            "errors": [],
            "warnings": [],
            "updated_at": _utc_now(),
        }

        code, label, final_state = _execute_phases(plan, state, start_phase="S1_BACKUP", fault_hook=fault_hook)
        return _format_response("apply", code, label, binaries, resolved_target, sfile, final_state)

    except PreflightError as exc:
        return _format_response(
            "apply",
            EXIT_PREFLIGHT_BLOCKED,
            "preflight_blocked",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": exc.code, "message": exc.message}],
        )
    except _SimulatedInterrupt:
        raise
    except Exception as exc:
        return _format_response(
            "apply",
            EXIT_ERROR,
            "error",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": "apply_error", "message": str(exc)}],
        )


def run_resume(
    binaries: Path,
    *,
    target_root: str | None = None,
    state_file: Path | None = None,
    process_checker: Callable[[Path], bool] = is_victoria3_running,
    fault_hook: Callable[[str, dict[str, Any]], None] | None = None,
) -> dict[str, Any]:
    resolved_target = target_root or CURRENT_ROOT
    sfile = _default_state_file(binaries, resolved_target, state_file)
    try:
        if process_checker(binaries):
            raise PreflightError("victoria3_running", "victoria3.exe is currently running. Close the game first.")

        state = _load_state_file(sfile)
        if state is None:
            raise PreflightError("no_state_to_resume", f"No migration state file found at {sfile}.")
        resolved_target = state.get("target_root", resolved_target)
        phase = state.get("phase")

        if phase == "COMPLETED":
            return _format_response("resume", EXIT_OK, "idempotent", binaries, resolved_target, sfile, state)
        if phase == "COMPLETED_WITH_CONFLICTS":
            return _format_response(
                "resume", EXIT_CONFLICT_PRESERVED, "completed_with_conflicts", binaries, resolved_target, sfile, state
            )
        if phase == "S4R_ROLLBACK":
            rolled = _rollback_from_state(state, sfile)
            return _format_response("resume", EXIT_OK, "rolled_back", binaries, resolved_target, sfile, rolled)
        if phase not in ("S1_BACKUP", "S2_STAGE_AND_COPY", "S3_COMMIT_ENTRY", "S4_VERIFY_AND_CLEANUP"):
            raise PreflightError("state_not_resumable", f"State phase '{phase}' cannot be resumed.")

        backup_dir_raw = state.get("backup_dir")
        if not backup_dir_raw:
            raise PreflightError("missing_backup_dir", "Interrupted state has no verified S1 backup directory.")
        backup_manifest = _verify_backup_manifest(Path(backup_dir_raw))
        backup_hashes = {e["relative_path"]: e["sha256"] for e in backup_manifest["files"]}

        plan = _analyze_preflight(
            binaries,
            resolved_target,
            Path(state["package_dir"]) if state.get("package_dir") else None,
            Path(state["previous_sums_path"]) if state.get("previous_sums_path") else None,
            state.get("legacy_loader_sha256") or [],
            Path(state["legacy_loader_sums_path"]) if state.get("legacy_loader_sums_path") else None,
            Path(state["backup_root"]) if state.get("backup_root") else None,
            state.get("preserve_version_dll_as"),
            sfile,
            process_checker=process_checker,
            existing_state=state,
            existing_backup_hashes=backup_hashes,
        )

        next_phase = "S2_STAGE_AND_COPY" if phase == "S1_BACKUP" else phase
        code, label, final_state = _execute_phases(plan, state, start_phase=next_phase, fault_hook=fault_hook)
        return _format_response("resume", code, label, binaries, resolved_target, sfile, final_state)

    except PreflightError as exc:
        return _format_response(
            "resume",
            EXIT_PREFLIGHT_BLOCKED,
            "preflight_blocked",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": exc.code, "message": exc.message}],
        )
    except _SimulatedInterrupt:
        raise
    except Exception as exc:
        return _format_response(
            "resume",
            EXIT_ERROR,
            "error",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": "resume_error", "message": str(exc)}],
        )


def run_rollback(
    binaries: Path,
    *,
    target_root: str | None = None,
    state_file: Path | None = None,
    process_checker: Callable[[Path], bool] = is_victoria3_running,
) -> dict[str, Any]:
    resolved_target = target_root or CURRENT_ROOT
    sfile = _default_state_file(binaries, resolved_target, state_file)
    try:
        if process_checker(binaries):
            raise PreflightError("victoria3_running", "victoria3.exe is currently running. Close the game first.")
        state = _load_state_file(sfile)
        if state is None:
            raise PreflightError("no_state_to_rollback", f"No migration state file found at {sfile}.")
        resolved_target = state.get("target_root", resolved_target)
        if state.get("phase") == "ROLLED_BACK":
            return _format_response("rollback", EXIT_OK, "rolled_back", binaries, resolved_target, sfile, state)
        rolled = _rollback_from_state(state, sfile)
        return _format_response("rollback", EXIT_OK, "rolled_back", binaries, resolved_target, sfile, rolled)
    except PreflightError as exc:
        return _format_response(
            "rollback",
            EXIT_PREFLIGHT_BLOCKED,
            "preflight_blocked",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": exc.code, "message": exc.message}],
        )
    except Exception as exc:
        return _format_response(
            "rollback",
            EXIT_ERROR,
            "error",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": "rollback_error", "message": str(exc)}],
        )


def run_status(
    binaries: Path,
    *,
    target_root: str | None = None,
    state_file: Path | None = None,
) -> dict[str, Any]:
    resolved_target = target_root or CURRENT_ROOT
    sfile = _default_state_file(binaries, resolved_target, state_file)
    try:
        _assert_regular(binaries, directory=True)
        state = _load_state_file(sfile)
        protected = _collect_protected_paths(binaries, loader_verified=False)
        if state is None:
            return _format_response(
                "status",
                EXIT_OK,
                "no_state",
                binaries,
                resolved_target,
                sfile,
                {"phase": "NONE", "protected_paths": protected},
            )
        resolved_target = state.get("target_root", resolved_target)
        has_conflicts = bool(state.get("has_unresolved_conflicts", False))
        code = EXIT_CONFLICT_PRESERVED if has_conflicts else EXIT_OK
        label = state.get("phase", "UNKNOWN").lower()
        return _format_response("status", code, label, binaries, resolved_target, sfile, state)
    except PreflightError as exc:
        return _format_response(
            "status",
            EXIT_PREFLIGHT_BLOCKED,
            "preflight_blocked",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": exc.code, "message": exc.message}],
        )
    except Exception as exc:
        return _format_response(
            "status",
            EXIT_ERROR,
            "error",
            binaries,
            resolved_target,
            sfile,
            errors=[{"code": "status_error", "message": str(exc)}],
        )


# ---------------------------------------------------------------------------
# CLI entrypoint (locked contract for Wave 2 coder-7 and Wave 3 builder)
# ---------------------------------------------------------------------------

def _build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--binaries", type=Path, default=None, help="Path to Victoria 3 binaries/ directory")
    common.add_argument("--game-dir", type=Path, default=None, help="Path to Victoria 3 game root or binaries/")
    common.add_argument("--target-root", choices=VALID_ROOTS, default=None, help="Target install root name")
    common.add_argument("--state-file", type=Path, default=None, help="Override .migration_state.json path")
    common.add_argument("--json", action="store_true", dest="as_json", help="Emit machine-readable JSON output")

    migration_opts = argparse.ArgumentParser(add_help=False)
    migration_opts.add_argument("--package", type=Path, default=None, help="Unpacked release directory with SHA256SUMS.txt")
    migration_opts.add_argument("--previous-sums", type=Path, default=None, help="Installed release SHA256SUMS.txt")
    migration_opts.add_argument(
        "--legacy-loader-sha256",
        action="append",
        default=[],
        help="Trusted legacy SHA-256 hex for plugins/V3PerformanceLoader.dll (repeatable or comma-separated)",
    )
    migration_opts.add_argument(
        "--legacy-loader-sums",
        type=Path,
        default=None,
        help="Historical SHA256SUMS.txt listing plugins/V3PerformanceLoader.dll",
    )
    migration_opts.add_argument(
        "--backup-root",
        type=Path,
        default=None,
        help="Directory outside the game folder for S1 backups",
    )
    migration_opts.add_argument(
        "--preserve-version-dll-as",
        type=str,
        default=None,
        help="Rename an existing third-party version.dll to this safe partner name and chain to it",
    )

    parser = argparse.ArgumentParser(
        prog="v3_migrate.py",
        description="Transactional directory-unification and legacy migration engine for Victoria 3.",
    )
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("plan", parents=[common, migration_opts], help="Read-only preflight & conflict analysis")
    sub.add_parser("apply", parents=[common, migration_opts], help="Execute 5-phase transactional migration")
    sub.add_parser("resume", parents=[common], help="Resume an interrupted migration from .migration_state.json")
    sub.add_parser("rollback", parents=[common], help="Roll back from backup manifest via S4R_ROLLBACK")
    sub.add_parser("status", parents=[common], help="Show current persisted migration status")
    return parser


def _print_human(result: dict[str, Any]) -> None:
    print(f"[{result['command']}] status={result['status']} phase={result['phase']} exit_code={result['exit_code']}")
    if result.get("backup_dir"):
        print(f"  backup_dir: {result['backup_dir']}")
    if result.get("conflicts"):
        print(f"  unresolved_conflicts ({len(result['conflicts'])}):")
        for c in result["conflicts"]:
            print(f"    - {c['relative_path']} -> preserved as {c['conflict_copy_path']}")
    if result.get("reapproval_required"):
        print(f"  reapproval_required ({len(result['reapproval_required'])}):")
        for r in result["reapproval_required"]:
            label = r.get("plugin_id") or r.get("relative_path")
            print(f"    - {label} ({r.get('reason')})")
    for err in result.get("errors", []):
        print(f"  error [{err.get('code')}]: {err.get('message')}", file=sys.stderr)


def main(argv: list[str] | None = None) -> int:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except Exception:
                pass
    parser = _build_parser()
    args = parser.parse_args(argv)
    try:
        binaries = resolve_binaries_dir(args.game_dir, args.binaries)
    except ValueError as exc:
        if args.as_json:
            print(json.dumps({
                "schema_version": SCHEMA_VERSION,
                "command": args.command,
                "ok": False,
                "exit_code": EXIT_ERROR,
                "status": "error",
                "errors": [{"code": "invalid_arguments", "message": str(exc)}],
            }, ensure_ascii=False, indent=2))
        else:
            print(f"error: {exc}", file=sys.stderr)
        return EXIT_ERROR

    if args.command == "plan":
        result = run_plan(
            binaries,
            target_root=args.target_root,
            package_dir=args.package,
            previous_sums=args.previous_sums,
            legacy_loader_sha256=args.legacy_loader_sha256,
            legacy_loader_sums=args.legacy_loader_sums,
            backup_root=args.backup_root,
            preserve_version_dll_as=args.preserve_version_dll_as,
            state_file=args.state_file,
        )
    elif args.command == "apply":
        result = run_apply(
            binaries,
            target_root=args.target_root,
            package_dir=args.package,
            previous_sums=args.previous_sums,
            legacy_loader_sha256=args.legacy_loader_sha256,
            legacy_loader_sums=args.legacy_loader_sums,
            backup_root=args.backup_root,
            preserve_version_dll_as=args.preserve_version_dll_as,
            state_file=args.state_file,
        )
    elif args.command == "resume":
        result = run_resume(
            binaries,
            target_root=args.target_root,
            state_file=args.state_file,
        )
    elif args.command == "rollback":
        result = run_rollback(
            binaries,
            target_root=args.target_root,
            state_file=args.state_file,
        )
    elif args.command == "status":
        result = run_status(
            binaries,
            target_root=args.target_root,
            state_file=args.state_file,
        )
    else:
        return EXIT_ERROR

    if args.as_json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        _print_human(result)
    return int(result["exit_code"])


if __name__ == "__main__":
    raise SystemExit(main())
