"""Offline verification for Mod Settings menu visibility rules and bilingual localization.

SPDX-License-Identifier: MIT
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

FRAMEWORK_ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = FRAMEWORK_ROOT.parents[1]
if str(FRAMEWORK_ROOT) not in sys.path:
    sys.path.insert(0, str(FRAMEWORK_ROOT))

from tools import v3mf_manager as mgr

SETTINGS_PACK = FRAMEWORK_ROOT / "content_packs" / "v3mf.settings"
GUI_FILE = SETTINGS_PACK / "gui" / "V3MFSettings.gui"
LOC_EN = SETTINGS_PACK / "localization" / "english" / "v3mf_settings_l_english.yml"
LOC_ZH = SETTINGS_PACK / "localization" / "simp_chinese" / "v3mf_settings_l_simp_chinese.yml"
CONFIG_H = FRAMEWORK_ROOT / "src" / "config.h"
CONFIG_C = FRAMEWORK_ROOT / "src" / "config.c"
CONFIG_MENU_H = FRAMEWORK_ROOT / "src" / "config_menu.h"

REQUIRED_NEW_FAILURE_KEYS = (
    "V3MF_CFG_BUNDLE",
    "V3MF_CFG_FW_OFF",
    "V3MF_CFG_BAD_CAPS",
    "V3MF_CFG_NO_BUILD",
)

REQUIRED_PERF_SETTING_BASES = (
    "V3MF_PERF_PACE_MS",
    "V3MF_PERF_PACE_MAX_MS",
    "V3MF_PERF_MP_PACE_MS",
    "V3MF_PERF_LOW_MEM",
    "V3MF_PERF_STREAM_SAVE",
    "V3MF_PERF_AUTO_THREADS",
)


def _parse_pdx_loc(path: Path, expected_header: str) -> dict[str, str]:
    raw = path.read_bytes()
    if not raw.startswith(b"\xef\xbb\xbf"):
        raise AssertionError(f"{path.name} missing UTF-8 BOM")
    text = raw.decode("utf-8-sig")
    lines = [line.rstrip("\r\n") for line in text.splitlines() if line.strip()]
    if not lines or lines[0].strip() != expected_header:
        raise AssertionError(f"{path.name} expected header {expected_header!r}, got {lines[0] if lines else None!r}")
    entries: dict[str, str] = {}
    pat = re.compile(r'^\s+([A-Za-z0-9_]+):(?:\d+)?\s+"(.*)"\s*$')
    for idx, line in enumerate(lines[1:], start=2):
        stripped = line.lstrip()
        if stripped.startswith("#"):
            continue
        m = pat.match(line)
        if not m:
            raise AssertionError(f"{path.name}:{idx}: malformed localization line: {line!r}")
        key, val = m.group(1), m.group(2)
        if key in entries:
            raise AssertionError(f"{path.name}:{idx}: duplicate key {key}")
        if not val:
            raise AssertionError(f"{path.name}:{idx}: empty value for key {key}")
        entries[key] = val
    return entries


def _build_min_pe64_plugin(
    plugin_id: str,
    *,
    version: str = "1.0.0",
    author: str = "ThirdParty",
    builds: str = "*",
    deps: str | None = None,
    caps: str = "",
    min_api: int = 2,
    flags: int = mgr.V3MF_FLAG_EARLY_INIT,
) -> bytes:
    """Build a minimal deterministic PE32+ plugin DLL for offline selection tests."""
    image_base = 0x180000000
    text_rva = 0x1000
    buf = bytearray(0x800)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, 0x40)
    pe_off = 0x40
    buf[pe_off:pe_off + 4] = b"PE\x00\x00"
    struct.pack_into("<HHIIIHH", buf, pe_off + 4, 0x8664, 1, 0x65000000, 0, 0, 0xF0, 0x2022)
    opt_off = pe_off + 24
    struct.pack_into("<H", buf, opt_off, 0x20B)
    struct.pack_into("<Q", buf, opt_off + 24, image_base)
    struct.pack_into("<I", buf, opt_off + 56, 0x2000)
    struct.pack_into("<I", buf, opt_off + 108, 16)
    sec_off = opt_off + 0xF0
    buf[sec_off:sec_off + 8] = b".rdata\x00\x00"
    struct.pack_into("<IIII", buf, sec_off + 8, 0x1000, text_rva, 0x600, 0x200)

    exp_names = sorted(["v3mf_plugin_load", "v3mf_plugin_manifest"])
    raw_base = 0x200
    cursor = raw_base + 0x20

    def alloc_cstr(text: str | None) -> int:
        nonlocal cursor
        if text is None:
            return 0
        encoded = text.encode("utf-8") + b"\x00"
        va = image_base + text_rva + (cursor - raw_base)
        buf[cursor:cursor + len(encoded)] = encoded
        cursor += (len(encoded) + 3) & ~3
        return va

    id_va = alloc_cstr(plugin_id)
    ver_va = alloc_cstr(version)
    author_va = alloc_cstr(author)
    desc_va = alloc_cstr("Synthetic visibility test plugin")
    builds_va = alloc_cstr(builds)
    deps_va = alloc_cstr(deps)
    caps_va = alloc_cstr(caps)
    cursor = (cursor + 7) & ~7
    m_off = cursor
    struct.pack_into(
        "<IIIIQQQQQQQ",
        buf,
        m_off,
        mgr.HOST_MANIFEST_SIZE,
        flags,
        min_api,
        0,
        id_va,
        ver_va,
        author_va,
        desc_va,
        builds_va,
        deps_va,
        caps_va,
    )
    cursor += 72

    sym_rvas = {
        "v3mf_plugin_manifest": text_rva + (m_off - raw_base),
        "v3mf_plugin_load": text_rva + 0x10,
    }

    exp_dir_off = (cursor + 3) & ~3
    exp_dir_rva = text_rva + (exp_dir_off - raw_base)
    n = len(exp_names)
    funcs_off = exp_dir_off + 40
    names_off = funcs_off + 4 * n
    ords_off = names_off + 4 * n
    str_off = ords_off + 2 * n
    struct.pack_into(
        "<IIIII",
        buf,
        exp_dir_off + 20,
        n,
        n,
        text_rva + (funcs_off - raw_base),
        text_rva + (names_off - raw_base),
        text_rva + (ords_off - raw_base),
    )
    sc = str_off
    for idx, name in enumerate(exp_names):
        struct.pack_into("<I", buf, funcs_off + 4 * idx, sym_rvas[name])
        struct.pack_into("<I", buf, names_off + 4 * idx, text_rva + (sc - raw_base))
        struct.pack_into("<H", buf, ords_off + 2 * idx, idx)
        enc = name.encode("ascii") + b"\x00"
        buf[sc:sc + len(enc)] = enc
        sc += len(enc)

    struct.pack_into("<II", buf, opt_off + 112, exp_dir_rva, max(40, sc - exp_dir_off))
    return bytes(buf)


def _ini_bool(ini_text: str, section: str, key: str, default: bool) -> bool:
    sec_low, key_low = section.lower(), key.lower()
    raw: str | None = None
    for _, sec, k, val, _ in mgr._ini_entries(ini_text.splitlines()):
        if sec == sec_low and k == key_low:
            raw = val
    if raw is None:
        return default
    low = raw.strip().lower()
    if low in ("1", "true", "yes", "on"):
        return True
    if low in ("0", "false", "no", "off"):
        return False
    return default


def _eval_settings_menu_enabled(ini_text: str, third_party: bool) -> bool:
    """Mirror config.c:v3mf_config_menu_enabled(ini, len, third_party)."""
    return (
        third_party
        and _ini_bool(ini_text, "config", "enabled", True)
        and _ini_bool(ini_text, "config", "menu", True)
        and _ini_bool(ini_text, "gui", "enabled", True)
        and _ini_bool(ini_text, "content", "enabled", True)
    )


def _write_bundled_fixtures(plugins_dir: Path) -> dict[str, tuple[str, str]]:
    """Populate 5 synthetic bundled plugins and return their verified bundle table."""
    core_dir = plugins_dir.parent
    core_dir.mkdir(parents=True, exist_ok=True)
    host_dll = core_dir / "V3ModFramework.dll"
    if not host_dll.exists():
        host_dll.write_bytes(b"MZ")
    bundle_table: dict[str, tuple[str, str]] = {}
    for pid in mgr.BUNDLED_PLUGIN_IDS:
        pdir = plugins_dir / pid
        pdir.mkdir(parents=True, exist_ok=True)
        dll_bytes = _build_min_pe64_plugin(pid, author="V3Performance", caps="")
        dll_path = pdir / f"{pid}.dll"
        dll_path.write_bytes(dll_bytes)
        dll_sha = hashlib.sha256(dll_bytes).hexdigest()
        meta = {
            "id": pid,
            "name": pid,
            "author": "V3Performance",
            "version": "1.0.0",
            "description": "Bundled test fixture",
            "min_api_version": 2,
            "early_init": True,
            "require_build": False,
            "game_builds": "*",
            "dll": f"{pid}.dll",
            "dll_sha256": dll_sha,
            "dependencies": [],
            "capabilities": [],
        }
        meta_bytes = (json.dumps(meta, indent=2) + "\n").encode("utf-8")
        meta_path = pdir / "plugin.json"
        meta_path.write_bytes(meta_bytes)
        bundle_table[pid] = (dll_sha, hashlib.sha256(meta_bytes).hexdigest())
    return bundle_table


class TestSettingsLocalizationAndContracts(unittest.TestCase):
    def test_localization_bom_and_key_symmetry(self) -> None:
        en = _parse_pdx_loc(LOC_EN, "l_english:")
        zh = _parse_pdx_loc(LOC_ZH, "l_simp_chinese:")

        self.assertEqual(set(en.keys()), set(zh.keys()), "EN and ZH localization keys diverged")

        for key in REQUIRED_NEW_FAILURE_KEYS:
            self.assertIn(key, en, f"Missing failure reason key in EN: {key}")
            self.assertIn(key, zh, f"Missing failure reason key in ZH: {key}")

        for base in REQUIRED_PERF_SETTING_BASES:
            for key in (base, f"{base}_DESC"):
                self.assertIn(key, en, f"Missing built-in performance key in EN: {key}")
                self.assertIn(key, zh, f"Missing built-in performance key in ZH: {key}")

        # 48 original keys + 4 failure reason keys + 12 built-in perf keys = 64 keys minimum.
        self.assertGreaterEqual(len(en), 64)

    def test_gui_and_c_source_key_and_binding_alignment(self) -> None:
        en = _parse_pdx_loc(LOC_EN, "l_english:")
        zh = _parse_pdx_loc(LOC_ZH, "l_simp_chinese:")

        gui_text = GUI_FILE.read_text(encoding="utf-8")
        config_h_text = CONFIG_H.read_text(encoding="utf-8")
        config_c_text = CONFIG_C.read_text(encoding="utf-8")
        config_menu_text = CONFIG_MENU_H.read_text(encoding="utf-8")

        referenced_keys = set(
            re.findall(r"\bV3MF_CFG_[A-Z0-9_]+\b", gui_text + "\n" + config_c_text + "\n" + config_menu_text)
        )
        self.assertTrue(referenced_keys)
        for key in sorted(referenced_keys):
            self.assertIn(key, en, f"Referenced key {key} missing from English localization")
            self.assertIn(key, zh, f"Referenced key {key} missing from Chinese localization")

        # Verify all 100 V3MFSettings* bindings from CFG_BINDINGS match V3MFSettings.gui 1-to-1.
        macro_entries = re.findall(r"X\(([A-Za-z0-9_]+),([ABT]),(\d+)\)", config_menu_text)
        expected_bindings: set[str] = set()
        for name, _kind, count_str in macro_entries:
            count = int(count_str)
            if count == 1:
                expected_bindings.add(f"V3MFSettings{name}")
            else:
                for i in range(count):
                    expected_bindings.add(f"V3MFSettings{name}{i}")
        self.assertEqual(len(expected_bindings), 100)

        gui_bindings = set(re.findall(r"\bV3MFSettings[A-Za-z0-9_]+\b", gui_text)) - {"V3MFSettingsTypes", "V3MFSettingsDialog"}
        self.assertEqual(gui_bindings, expected_bindings)

        # C2, C4, C6 source contracts.
        self.assertIn("void v3mf_config_set_default(const char *id, int default_enabled);", config_h_text)
        self.assertIn("case UI_Empty: return !p || p->fault || (!p->count && !cfg.ui.custom);", config_menu_text)
        self.assertIn("v3perf_gui_get(cfg.api)", config_c_text)
        self.assertIn("mark_gui_dirty()", config_c_text)
        for reason in ("bundle_mismatch", "framework_disabled", "invalid_capabilities", "unknown_build"):
            self.assertIn(f'"{reason}"', config_c_text)


class TestSettingsVisibilityRulesOffline(unittest.TestCase):
    def _discover_third_party(
        self,
        sources: list[tuple[str, Path]],
        plugins_dir: Path,
        bundle_table: dict[str, tuple[str, str]],
        ini_text: str = "",
    ) -> tuple[bool, bool, list[dict], list[dict]]:
        allow_third_party = _ini_bool(ini_text, "general", "enabled", True)
        selected, _shadowed, rejected = mgr._select_plugins(sources, [], plugins_dir, bundle_table)
        # Mirror host_core.c:2499-2508: bundled plugins with verified bundle_table do not set
        # third_party; any non-official plugin sets third_party when [general] enabled=1.
        third_party = allow_third_party and any(not p.get("official", False) for p in selected)
        menu_on = _eval_settings_menu_enabled(ini_text, third_party)
        return third_party, menu_on, selected, rejected

    def test_five_menu_visibility_cases_offline(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_vis_") as td:
            root = Path(td)
            core = root / "binaries" / "V3Performance"
            plugins_dir = core / "plugins"
            bundle_table = _write_bundled_fixtures(plugins_dir)

            # Case 1: Only the 5 official bundled plugins -> third_party=False, menu hidden.
            tp, menu_on, selected, rejected = self._discover_third_party(
                [("primary", plugins_dir)], plugins_dir, bundle_table
            )
            self.assertFalse(rejected)
            self.assertEqual(len(selected), 5)
            self.assertTrue(all(p["official"] for p in selected))
            self.assertFalse(tp)
            self.assertFalse(menu_on)

            # Case 2: Ordinary Workshop mod (no native/ DLLs) -> third_party=False, menu hidden.
            workshop_mod = root / "workshop_mod"
            (workshop_mod / "common" / "defines").mkdir(parents=True)
            (workshop_mod / "common" / "defines" / "00_test.txt").write_text("NTest = {}\n", encoding="utf-8")
            (workshop_mod / "gui").mkdir(parents=True)
            (workshop_mod / "gui" / "mod.gui").write_text("# pure script/gui mod\n", encoding="utf-8")
            tp, menu_on, selected, rejected = self._discover_third_party(
                [("primary", plugins_dir), ("mod:workshop_mod", workshop_mod / "native")],
                plugins_dir,
                bundle_table,
            )
            self.assertFalse(rejected)
            self.assertFalse(tp)
            self.assertFalse(menu_on)

            # Case 3a: Third-party plugin using a colliding v3_ prefix -> NOT official -> menu visible.
            tp_dir = plugins_dir / "v3_thirdparty"
            tp_dir.mkdir(parents=True)
            tp_dll = tp_dir / "v3_thirdparty.dll"
            tp_bytes = _build_min_pe64_plugin("v3_thirdparty", author="Community", caps="config")
            tp_dll.write_bytes(tp_bytes)
            tp, menu_on, selected, _ = self._discover_third_party(
                [("primary", plugins_dir)], plugins_dir, bundle_table
            )
            by_id = {p["id"]: p for p in selected}
            self.assertIn("v3_thirdparty", by_id)
            self.assertFalse(by_id["v3_thirdparty"]["official"])
            self.assertTrue(tp)
            self.assertTrue(menu_on)

            # Case 3b: Even when the third-party plugin is disabled in framework.ini, menu stays visible.
            disabled_ini = "[plugins]\ndisabled = v3_thirdparty\n"
            tp, menu_on, _, _ = self._discover_third_party(
                [("primary", plugins_dir)], plugins_dir, bundle_table, ini_text=disabled_ini
            )
            self.assertTrue(tp)
            self.assertTrue(menu_on)

            # Case 3c (RFC §3.2 row 4): Third-party plugin that fails to load (untrusted /
            # quarantined / missing required dependency) still keeps the settings menu visible
            # so users can inspect the failure reason and toggle the plugin.
            shutil.rmtree(tp_dir)
            broken_dir = plugins_dir / "third_broken"
            broken_dir.mkdir(parents=True)
            (broken_dir / "third_broken.dll").write_bytes(
                _build_min_pe64_plugin(
                    "third.broken",
                    author="Community",
                    deps="missing.upstream",
                    caps="config",
                )
            )
            tp, menu_on, selected_broken, _ = self._discover_third_party(
                [("primary", plugins_dir)], plugins_dir, bundle_table
            )
            by_id_broken = {p["id"]: p for p in selected_broken}
            self.assertIn("third.broken", by_id_broken)
            self.assertFalse(by_id_broken["third.broken"]["official"])
            # Confirm it fails DAG resolution (missing_dependency) and has no trust allow grant.
            order, blocked = mgr._plan_plugins(selected_broken)
            self.assertNotIn("third.broken", order)
            self.assertTrue(any("third.broken" in msg for msg in blocked), blocked)
            self.assertFalse((core / "trust").exists())
            self.assertTrue(tp)
            self.assertTrue(menu_on)
            shutil.rmtree(broken_dir)

            # Restore v3_thirdparty for explicit opt-out and uninstall checks.
            tp_dir.mkdir(parents=True)
            tp_dll.write_bytes(tp_bytes)

            # Case 5: Third-party plugin present, but explicit menu/config/gui/content=0 hides the menu.
            for off_ini in (
                "[config]\nmenu=0\n",
                "[config]\nenabled=0\n",
                "[gui]\nenabled=0\n",
                "[content]\nenabled=0\n",
                "[general]\nenabled=0\n",
            ):
                tp, menu_on, _, _ = self._discover_third_party(
                    [("primary", plugins_dir)], plugins_dir, bundle_table, ini_text=off_ini
                )
                self.assertFalse(menu_on, f"Menu should be hidden for INI: {off_ini!r}")

            # Case 4: After uninstalling the third-party plugin, stale framework.ini and generated/
            # cache do NOT falsely trigger the settings menu.
            shutil.rmtree(tp_dir)
            stale_ini = (
                "[config]\nenabled=1\nmenu=1\n"
                "[gui]\nenabled=1\n[content]\nenabled=1\n"
                "[plugins]\ndisabled=v3_thirdparty\n"
            )
            (core / "framework.ini").write_text(stale_ini, encoding="utf-8")
            (core / "generated").mkdir(parents=True, exist_ok=True)
            (core / "generated" / "stale_cache.txt").write_text("stale\n", encoding="utf-8")
            tp, menu_on, selected, rejected = self._discover_third_party(
                [("primary", plugins_dir)], plugins_dir, bundle_table, ini_text=stale_ini
            )
            self.assertFalse(rejected)
            self.assertEqual(len(selected), 5)
            self.assertFalse(tp)
            self.assertFalse(menu_on)

            # Tampering a bundled plugin manifest triggers bundle_mismatch rejection (mapped to V3MF_CFG_BUNDLE).
            tampered_manifest = plugins_dir / "v3_memory" / "plugin.json"
            original_manifest = tampered_manifest.read_bytes()
            tampered_manifest.write_bytes(original_manifest + b" ")
            try:
                _, _, _, rejected_tamper = self._discover_third_party(
                    [("primary", plugins_dir)], plugins_dir, bundle_table
                )
                self.assertEqual(
                    [(p["id"], p["reason"]) for p in rejected_tamper],
                    [("v3_memory", "bundle_mismatch")],
                )
            finally:
                tampered_manifest.write_bytes(original_manifest)


@unittest.skipUnless(os.name == "nt", "Win64 bundled host checks")
class TestSettingsVisibilityRealHost(unittest.TestCase):
    def test_real_bundled_host_visibility_if_built(self) -> None:
        dist_core = REPO_ROOT / "dist" / "V3Performance"
        required = (
            dist_core / "V3TaskQueue.dll",
            dist_core / "V3ModFramework.dll",
            REPO_ROOT / ".local" / "bootstrap_test.exe",
            REPO_ROOT / ".local" / "native" / "hook-service" / "observer.dll",
        )
        missing = [str(p.relative_to(REPO_ROOT)) for p in required if not p.is_file()]
        if missing:
            self.skipTest(
                "Skipping real bundled host subprocess checks (artifacts not built yet): "
                + ", ".join(missing)
            )

        def run_host(*, ini: str = "", add_third_party: bool = False, stale_generated: bool = False) -> str:
            with tempfile.TemporaryDirectory(prefix="v3mf_real_vis_") as td:
                root = Path(td)
                core = shutil.copytree(dist_core, root / "V3Performance")
                if ini:
                    (core / "framework.ini").write_text(ini, encoding="utf-8")
                if stale_generated:
                    (core / "generated").mkdir(parents=True, exist_ok=True)
                    (core / "generated" / "stale.gui").write_text("# stale\n", encoding="utf-8")
                if add_third_party:
                    shutil.copyfile(
                        REPO_ROOT / ".local" / "native" / "hook-service" / "observer.dll",
                        core / "plugins" / "v3_thirdparty_observer.dll",
                    )
                exe = root / "bootstrap_test.exe"
                shutil.copyfile(REPO_ROOT / ".local" / "bootstrap_test.exe", exe)
                env = dict(
                    os.environ,
                    V3MF_ALLOW_HOST="1",
                    V3MF_USER_DIR=str(root),
                    V3PERF_PACE_MS="63",
                    V3PERF_PACE_MAX_MS="100",
                    V3PERF_MP_PACE_MS="invalid",
                )
                for key in ("V3MF_FRAMEWORK_DIR", "V3PERF_MOD_FRAMEWORK", "V3PERF_TEST_TRACE"):
                    env.pop(key, None)
                subprocess.run([str(exe), "services", "v3_diagnostics"], cwd=root, env=env, timeout=20, check=True)
                log_path = core / "v3mf.log"
                return log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else ""

        # Case 1: Only official bundled plugins -> config subsystem stays dormant (no menu attempt, no [config] plugins=).
        log_bundled = run_host()
        self.assertNotIn("menu unavailable, check gui and content", log_bundled)
        self.assertNotIn("plugins=", log_bundled)

        # Case 4: Stale framework.ini + generated/ without third-party -> never attempts menu
        # (no "menu unavailable" and no [config] plugins= when [config] enabled is not forced on).
        log_stale = run_host(
            ini="[config]\nmenu=1\n[plugins]\ndisabled=test.observer\n",
            stale_generated=True,
        )
        self.assertNotIn("menu unavailable, check gui and content", log_stale)
        self.assertNotIn("plugins=", log_stale)
        log_stale_enabled = run_host(
            ini="[config]\nenabled=1\nmenu=1\n[plugins]\ndisabled=test.observer\n",
            stale_generated=True,
        )
        self.assertNotIn("menu unavailable, check gui and content", log_stale_enabled)
        self.assertIn("plugins=5", log_stale_enabled)
        self.assertIn("menu=0", log_stale_enabled)

        # Case 3 (enabled + disabled third-party): enters menu branch on non-game fixture
        # ("menu unavailable, check gui and content") and tracks all 6 plugins.
        log_tp = run_host(add_third_party=True)
        self.assertIn("menu unavailable, check gui and content", log_tp)
        self.assertIn("plugins=6", log_tp)

        log_tp_disabled = run_host(
            ini="[plugins]\ndisabled=test.observer\n",
            add_third_party=True,
        )
        self.assertIn("menu unavailable, check gui and content", log_tp_disabled)
        self.assertIn("plugins=6", log_tp_disabled)

        # Case 5: Third-party plugin present with [config] menu=0 -> tracks 6 plugins with menu=0
        # and never enters the menu registration branch.
        log_off = run_host(ini="[config]\nmenu=0\n", add_third_party=True)
        self.assertIn("plugins=6", log_off)
        self.assertIn("menu=0", log_off)
        self.assertNotIn("menu unavailable, check gui and content", log_off)


if __name__ == "__main__":
    unittest.main()
