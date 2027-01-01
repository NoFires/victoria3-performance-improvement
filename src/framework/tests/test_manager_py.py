"""
V3ModFramework Test 5: Real End-to-End Unit Tests for tools/v3mf_manager.py

SPDX-License-Identifier: MIT

直接调用 tools.v3mf_manager 的全部核心公开函数（零假回退分支）：
1. is_safe_rel_path 路径穿越拦截；
2. parse_pe_summary 解析真实编译产物 (v3mod_framework.dll, version.dll, hello_tick.dll)；
3. install_framework / uninstall_framework 在 V3Performance chain 共存沙盒与 standalone 沙盒的完整安装、幂等重装与无痕还原；
4. list_mods 只读打开 launcher-v2.sqlite (?mode=ro) 与中文 UTF-8 content_load.json；
5. list_plugins / toggle_plugin 校验 plugin.json、DAG 依赖拓扑排序与 framework.ini [plugins] disabled 启停。
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools import v3mf_manager as mgr


class TestV3MFManagerReal(unittest.TestCase):
    def test_is_safe_rel_path(self) -> None:
        self.assertTrue(mgr.is_safe_rel_path("hello_tick.dll"))
        self.assertTrue(mgr.is_safe_rel_path("sub/my_plugin.dll"))
        self.assertFalse(mgr.is_safe_rel_path(""))
        self.assertFalse(mgr.is_safe_rel_path("../evil.dll"))
        self.assertFalse(mgr.is_safe_rel_path("sub/../../evil.dll"))
        self.assertFalse(mgr.is_safe_rel_path("C:\\Windows\\System32\\cmd.exe"))
        self.assertFalse(mgr.is_safe_rel_path("/abs/path.dll"))

    def test_parse_pe_summary_on_real_artifacts(self) -> None:
        host_dll = ROOT / "dist" / "v3mod_framework.dll"
        ver_dll = ROOT / "dist" / "version.dll"
        sample_dll = ROOT / "examples" / "01_hello_tick_c" / "hello_tick.dll"

        self.assertTrue(host_dll.is_file(), f"Missing {host_dll}")
        self.assertTrue(ver_dll.is_file(), f"Missing {ver_dll}")
        self.assertTrue(sample_dll.is_file(), f"Missing {sample_dll}")

        host_info = mgr.parse_pe_summary(host_dll)
        self.assertIn("v3mf_get_api", host_info["exports"])
        self.assertNotIn("GetFileVersionInfoA", host_info["exports"])
        self.assertRegex(host_info["build_id"], r"^[0-9a-f]{8}-[0-9a-f]+$")

        ver_info = mgr.parse_pe_summary(ver_dll)
        self.assertIn("v3mf_get_api", ver_info["exports"])
        self.assertIn("GetFileVersionInfoA", ver_info["exports"])
        self.assertIn("VerQueryValueW", ver_info["exports"])

        sample_info = mgr.parse_pe_summary(sample_dll)
        self.assertIn("v3mf_plugin_load", sample_info["exports"])
        self.assertIsNotNone(sample_info["manifest"])
        self.assertEqual(sample_info["manifest"]["id"], "example.hello_tick")

    def test_v3performance_chain_install_idempotent_and_uninstall(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_v3p_") as td:
            game_dir = Path(td) / "Victoria 3"
            binaries = game_dir / "binaries"
            v3p_dir = binaries / "V3Performance"
            v3p_dir.mkdir(parents=True)

            # 模拟已安装 V3Performance v0.5.4 且原先已有第三方 chain_dll.txt
            fake_v3p_version = binaries / "version.dll"
            fake_v3p_version.write_bytes(b"V3PERF_ORIGINAL_VERSION_DLL")
            (v3p_dir / "V3Performance.dll").write_bytes(b"V3PERF_CORE")
            (v3p_dir / "Play.exe").write_bytes(b"V3PERF_PLAY")
            chain_txt = v3p_dir / "chain_dll.txt"
            chain_txt.write_text("other_overlay.dll\n", encoding="utf-8")

            receipt1 = mgr.install_framework(game_dir, mode="auto", dist_dir=ROOT / "dist")
            self.assertEqual(receipt1["mode"], "chain")
            self.assertEqual(fake_v3p_version.read_bytes(), b"V3PERF_ORIGINAL_VERSION_DLL")
            self.assertTrue((binaries / "v3mod_framework.dll").is_file())
            self.assertEqual(chain_txt.read_text(encoding="utf-8").strip(), "v3mod_framework.dll")

            ini_text = (binaries / "V3ModFramework" / "framework.ini").read_text(encoding="utf-8")
            self.assertIn("next_dll = other_overlay.dll", ini_text)

            # 重复安装必须保留最初的 previous_chain_dll_txt
            receipt2 = mgr.install_framework(game_dir, mode="auto", dist_dir=ROOT / "dist")
            self.assertEqual(receipt2["previous_chain_dll_txt"], "other_overlay.dll")

            # 无痕卸载还原
            un_res = mgr.uninstall_framework(game_dir)
            self.assertTrue(un_res["ok"])
            self.assertFalse((binaries / "v3mod_framework.dll").exists())
            self.assertEqual(chain_txt.read_text(encoding="utf-8").strip(), "other_overlay.dll")
            self.assertEqual(fake_v3p_version.read_bytes(), b"V3PERF_ORIGINAL_VERSION_DLL")

    def test_standalone_install_and_uninstall_backup_restore(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_sa_") as td:
            game_dir = Path(td) / "Victoria 3"
            binaries = game_dir / "binaries"
            binaries.mkdir(parents=True)
            third_party_ver = binaries / "version.dll"
            third_party_ver.write_bytes(b"LEGACY_THIRD_PARTY_DLL")

            receipt = mgr.install_framework(game_dir, mode="auto", dist_dir=ROOT / "dist")
            self.assertEqual(receipt["mode"], "standalone")
            self.assertTrue(receipt["backed_up_version_orig"])
            self.assertEqual((binaries / "version_orig.dll").read_bytes(), b"LEGACY_THIRD_PARTY_DLL")

            mgr.uninstall_framework(game_dir)
            self.assertEqual((binaries / "version.dll").read_bytes(), b"LEGACY_THIRD_PARTY_DLL")
            self.assertFalse((binaries / "version_orig.dll").exists())

    def test_list_mods_readonly_sqlite_and_chinese_content_load(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_ud_") as td:
            user_dir = Path(td)
            mod_dir = user_dir / "mod" / "铁轨上的世纪_测试"
            (mod_dir / "native").mkdir(parents=True)
            shutil.copy2(
                ROOT / "examples" / "01_hello_tick_c" / "hello_tick.dll",
                mod_dir / "native" / "hello_tick.dll",
            )

            (user_dir / "content_load.json").write_text(
                json.dumps({"enabledMods": [{"path": str(mod_dir)}]}, ensure_ascii=False),
                encoding="utf-8",
            )

            db_path = user_dir / "launcher-v2.sqlite"
            con = sqlite3.connect(str(db_path))
            try:
                con.execute("CREATE TABLE playsets (id TEXT PRIMARY KEY, name TEXT, isActive INTEGER)")
                con.execute("CREATE TABLE mods (id TEXT PRIMARY KEY, displayName TEXT, dirPath TEXT)")
                con.execute("CREATE TABLE playsets_mods (playsetId TEXT, modId TEXT, enabled INTEGER, position INTEGER)")
                con.execute("INSERT INTO playsets VALUES ('ps1', '主力联机播放集', 1)")
                con.execute("INSERT INTO mods VALUES ('m1', '铁轨上的世纪', ?)", (str(mod_dir),))
                con.execute("INSERT INTO playsets_mods VALUES ('ps1', 'm1', 1, 0)")
                con.commit()
            finally:
                con.close()

            res = mgr.list_mods(user_dir)
            self.assertIsNotNone(res["active_playset"])
            self.assertEqual(res["active_playset"]["name"], "主力联机播放集")
            self.assertEqual(len(res["enabled_mods"]), 1)
            self.assertEqual(res["enabled_mods"][0]["name"], "铁轨上的世纪")
            self.assertTrue(res["enabled_mods"][0]["has_native_dll"])
            self.assertIn(str(mod_dir), res["content_load_enabled_paths"])

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="")
    def test_list_plugins_toggle_and_scaffold(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_pl_") as td:
            game_dir = Path(td) / "Victoria 3"
            os.environ["V3MF_USER_DIR"] = str(game_dir / "user")
            plugins_dir = game_dir / "binaries" / "V3ModFramework" / "plugins" / "hello"
            plugins_dir.mkdir(parents=True)
            example = ROOT / "examples" / "01_hello_tick_c"
            dll = shutil.copy2(example / "hello_tick.dll", plugins_dir / "hello_tick.dll")
            manifest = json.loads((example / "plugin.json").read_text(encoding="utf-8"))
            plugin_json = plugins_dir / "plugin.json"
            manifest["dll_sha256"] = "0" * 64
            plugin_json.write_text(json.dumps(manifest), encoding="utf-8")
            rejected = mgr.list_plugins(game_dir)
            self.assertEqual(rejected["plugins"][0]["disabled_reason"], "sha256_mismatch")
            self.assertFalse(rejected["plugins"][0]["enabled"])
            self.assertEqual(rejected["load_order"], [])

            # CI builds examples with --no-update-manifest. Bind only this sandbox to its DLL.
            manifest["dll_sha256"] = hashlib.sha256(Path(dll).read_bytes()).hexdigest()
            plugin_json.write_text(json.dumps(manifest), encoding="utf-8")
            listing1 = mgr.list_plugins(game_dir)
            self.assertEqual(len(listing1["plugins"]), 1)
            self.assertTrue(listing1["plugins"][0]["enabled"])
            self.assertEqual(listing1["load_order"], ["example.hello_tick"])

            mgr.toggle_plugin(game_dir, "example.hello_tick", enable=False)
            listing2 = mgr.list_plugins(game_dir)
            self.assertFalse(listing2["plugins"][0]["enabled"])

            mgr.toggle_plugin(game_dir, "example.hello_tick", enable=True)
            listing3 = mgr.list_plugins(game_dir)
            self.assertTrue(listing3["plugins"][0]["enabled"])

            out_scaf = Path(td) / "new_cpp_mod"
            scaf = mgr.scaffold_new_mod("author.demo_scaf", out_scaf, lang="cpp", with_paradox_mod=True)
            self.assertTrue(scaf["ok"])
            manifest = Path(scaf["mod_root"]) / "native" / "plugin.json"
            self.assertEqual(json.loads(manifest.read_text(encoding="utf-8"))["capabilities"], ["hook"])
            for file in Path(scaf["mod_root"]).rglob("*.cpp"):
                self.assertNotIn('"hook script"', file.read_text(encoding="utf-8"))
            yml_files = list(Path(scaf["mod_root"]).rglob("*.yml"))
            self.assertTrue(yml_files)
            self.assertTrue(yml_files[0].read_bytes().startswith(b"\xef\xbb\xbf"))


def _build_min_pe64_dll(
    *,
    exports: list[str] | None = None,
    manifest_id: str | None = None,
    manifest_version: str = "1.0.0",
    manifest_deps: str | None = None,
    manifest_min_api: int = 1,
    manifest_struct_size: int = 72,
    manifest_flags: int = 0,
    manifest_builds: str | None = "*",
    forwarded: bool = False,
) -> bytes:
    """Build a minimal deterministic PE32+ DLL image for offline manager/doctor tests."""
    image_base = 0x180000000
    text_rva = 0x1000
    buf = bytearray(0x800)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, 0x40)
    pe_off = 0x40
    buf[pe_off:pe_off + 4] = b"PE\x00\x00"
    # COFF header: AMD64, 1 section, timestamp=0x65000000, SizeOfOptionalHeader=0xF0
    struct.pack_into("<HHIIIHH", buf, pe_off + 4, 0x8664, 1, 0x65000000, 0, 0, 0xF0, 0x2022)
    opt_off = pe_off + 24
    struct.pack_into("<H", buf, opt_off, 0x20B)
    struct.pack_into("<Q", buf, opt_off + 24, image_base)
    struct.pack_into("<I", buf, opt_off + 56, 0x2000)  # SizeOfImage
    struct.pack_into("<I", buf, opt_off + 108, 16)     # NumberOfRvaAndSizes
    sec_off = opt_off + 0xF0
    buf[sec_off:sec_off + 8] = b".rdata\x00\x00"
    # VirtualSize=0x1000, VA=0x1000, RawSize=0x600, RawPtr=0x200
    struct.pack_into("<IIII", buf, sec_off + 8, 0x1000, text_rva, 0x600, 0x200)

    exp_names = list(exports or [])
    if manifest_id is not None and "v3mf_plugin_manifest" not in exp_names:
        exp_names.append("v3mf_plugin_manifest")
    if not exp_names:
        return bytes(buf)

    exp_names.sort()
    raw_base = 0x200
    # Reserve the mock entry RVA (+0x10) outside the export directory even
    # for manifest-free DLLs, unless the fixture deliberately tests forwarding.
    cursor = raw_base if forwarded else raw_base + 0x20

    def alloc_cstr(text: str | None) -> int:
        nonlocal cursor
        if text is None:
            return 0
        encoded = text.encode("utf-8") + b"\x00"
        va = image_base + text_rva + (cursor - raw_base)
        buf[cursor:cursor + len(encoded)] = encoded
        cursor += (len(encoded) + 3) & ~3
        return va

    # Optional V3MF_PluginManifest
    sym_rvas: dict[str, int] = {}
    if manifest_id is not None:
        id_va = alloc_cstr(manifest_id)
        ver_va = alloc_cstr(manifest_version)
        author_va = alloc_cstr("TestAuthor")
        desc_va = alloc_cstr("Synthetic test plugin")
        builds_va = alloc_cstr(manifest_builds) if manifest_struct_size >= 56 else (0x180001000 if manifest_builds else 0)
        deps_va = alloc_cstr(manifest_deps) if manifest_struct_size >= 64 else (0x180001000 if manifest_deps else 0)
        caps_va = alloc_cstr("hook") if manifest_struct_size >= 72 else 0
        cursor = (cursor + 7) & ~7
        m_off = cursor
        struct.pack_into(
            "<IIIIQQQQQQQ",
            buf,
            m_off,
            manifest_struct_size,
            manifest_flags,
            manifest_min_api,
            0,
            id_va,
            ver_va,
            author_va,
            desc_va,
            builds_va,
            deps_va,
            caps_va,
        )
        sym_rvas["v3mf_plugin_manifest"] = text_rva + (m_off - raw_base)
        cursor += 72

    for name in exp_names:
        sym_rvas.setdefault(name, text_rva + 0x10)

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

    # Export directory entry in OptionalHeader DataDirectory[0]
    struct.pack_into("<II", buf, opt_off + 112, exp_dir_rva, max(40, sc - exp_dir_off))
    return bytes(buf)


class TestV3MFHostParityAndDoctor(unittest.TestCase):
    def _make_game(self, root: Path, *, bundled: bool = True) -> Path:
        game = root / "Victoria 3"
        binaries = game / "binaries"
        v3p = binaries / "V3Performance"
        v3p.mkdir(parents=True)
        (binaries / "victoria3.exe").write_bytes(_build_min_pe64_dll())
        (binaries / "version.dll").write_bytes(_build_min_pe64_dll())
        (v3p / "V3Performance.dll").write_bytes(b"core")
        (v3p / "Play.exe").write_bytes(b"play")
        if bundled:
            (v3p / "V3ModFramework.dll").write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api"]))
        (game / "caligula_branch.txt").write_text("release/1.15.3\n", encoding="utf-8")
        return game

    def test_forwarded_entry_is_rejected_by_inventory_and_doctor(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            game = self._make_game(Path(td))
            plugins = game / "binaries" / "V3Performance" / "plugins"
            plugins.mkdir()
            for entry in ("V3NL_PluginInit", "v3mf_plugin_load"):
                with self.subTest(entry=entry):
                    (plugins / "demo.dll").write_bytes(
                        _build_min_pe64_dll(exports=[entry], forwarded=True))
                    listing = mgr.list_plugins(game)
                    self.assertEqual(listing["load_order"], [])
                    self.assertEqual(listing["plugins"][0]["disabled_reason"], "pe_invalid")
                    self.assertIn(entry, listing["rejected"][0]["pe_error"])
                    report = mgr.run_doctor(game, check_process=False)
                    self.assertEqual(next(c for c in report["checks"] if c["id"] == "D004")["status"], "PROBLEM")

    def test_primary_v3performance_plugins_discovered_and_override_legacy(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_parity_") as td:
            game = self._make_game(Path(td), bundled=True)
            primary = game / "binaries" / "V3Performance" / "plugins" / "hello"
            legacy = game / "binaries" / "V3ModFramework" / "plugins" / "hello"
            too_deep = game / "binaries" / "V3Performance" / "plugins" / "a" / "b"
            primary.mkdir(parents=True)
            legacy.mkdir(parents=True)
            too_deep.mkdir(parents=True)

            # Same plugin ID in both legacy and primary: primary MUST win (matching host_core.c).
            (legacy / "hello_old.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.hello", manifest_version="1.0.0")
            )
            (legacy / "other.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.other")
            )
            (primary / "hello_new.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.hello", manifest_version="2.0.0")
            )
            # Nested depth >= 2 MUST be ignored (host_core.c scans depth 0 and 1 only).
            (too_deep / "deep.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.deep")
            )

            # Invalid DLL lacking entrypoints must NOT shadow a valid plugin of the same ID.
            (primary / "hello_bad.dll").write_bytes(
                _build_min_pe64_dll(exports=[], manifest_id="demo.hello", manifest_version="9.9.9")
            )
            listing = mgr.list_plugins(game)
            active_hello = [p for p in listing["plugins"] if p["id"] == "demo.hello" and p["enabled"]]
            bad_hello = [p for p in listing["plugins"] if p["id"] == "demo.hello" and not p["enabled"]]
            self.assertEqual(len(active_hello), 1)
            self.assertEqual(active_hello[0]["version"], "2.0.0")
            self.assertEqual(active_hello[0]["source"], "primary_plugins")
            self.assertTrue(active_hello[0]["disk_present"])
            self.assertIsNone(active_hello[0]["runtime_loaded"])
            self.assertEqual(active_hello[0]["runtime_status"], "disk_only")
            self.assertEqual(len(bad_hello), 1)
            self.assertEqual(bad_hello[0]["disabled_reason"], "missing_entrypoint")
            self.assertNotIn("demo.deep", {p["id"] for p in listing["plugins"]})
            self.assertEqual(len(listing["overridden"]), 1)
            self.assertEqual(listing["overridden"][0]["source"], "legacy_plugins")
            self.assertEqual(listing["load_order"], ["demo.other", "demo.hello"])

    def test_toposort_case_insensitive_and_missing_dep_pruning(self) -> None:
        plugins = [
            {"id": "Core.Lib", "dependencies": []},
            {"id": "App.Mod", "dependencies": ["core.lib"]},
            {"id": "Mid.Broken", "dependencies": ["No.Such.Dep"]},
            {"id": "Top.Broken", "dependencies": ["mid.broken"]},
        ]
        order, issues = mgr.toposort_plugins(plugins)
        self.assertEqual(order, ["Core.Lib", "App.Mod"])
        self.assertTrue(any("Mid.Broken" in s for s in issues))
        self.assertTrue(any("Top.Broken" in s for s in issues))

    def test_ready_plugins_keep_host_discovery_priority(self) -> None:
        plugins = [{"id": "Z"}, {"id": "B", "dependencies": ["z"]}, {"id": "C"}]
        self.assertEqual(mgr.toposort_plugins(plugins), (["Z", "B", "C"], []))

    def test_build_filter_host_wildcards(self) -> None:
        self.assertTrue(mgr._build_filter_matches("1.1?.3", "1.15.3", None))
        self.assertTrue(mgr._build_filter_matches("other;AB*9", "", "abc9"))
        self.assertFalse(mgr._build_filter_matches("1.1?.3", "1.105.3", None))
        self.assertFalse(mgr._build_filter_matches("a[bc]", "ab", None))

    def test_content_load_mod_native_and_disable_formats(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_mods_") as td:
            root = Path(td)
            game = self._make_game(root, bundled=False)
            user_dir = root / "user"
            mod_a = user_dir / "mod" / "mod_a"
            mod_b = user_dir / "mod" / "mod_b"
            (mod_a / "native").mkdir(parents=True)
            (mod_b / "native").mkdir(parents=True)
            (mod_a / "native" / "a.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="mod.shared", manifest_version="1.0.0")
            )
            (mod_b / "native" / "b.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="mod.shared", manifest_version="1.5.0")
            )
            (mod_b / "native" / "legacy.dll").write_bytes(
                _build_min_pe64_dll(exports=["V3NL_PluginInit"])
            )
            # host_core.c scans <mod>/native/ to max_depth=1 (sub/ discovered, sub/deep/ ignored).
            (mod_b / "native" / "sub").mkdir(parents=True)
            (mod_b / "native" / "sub" / "sub_ok.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="mod.sub_ok")
            )
            (mod_b / "native" / "sub" / "deep").mkdir(parents=True)
            (mod_b / "native" / "sub" / "deep" / "too_deep.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="mod.too_deep")
            )
            (user_dir / "content_load.json").write_text(
                json.dumps({"enabledMods": [{"path": str(mod_a)}, {"path": str(mod_b)}]}),
                encoding="utf-8",
            )
            # Manual `[plugins] legacy = 0` disables legacy.dll (host_core.c supports both formats).
            fw_dir = game / "binaries" / "V3ModFramework"
            fw_dir.mkdir(parents=True, exist_ok=True)
            (fw_dir / "framework.ini").write_text("[plugins]\nlegacy = 0\n", encoding="utf-8")

            listing = mgr.list_plugins(game, user_dir=user_dir)
            by_id = {p["id"]: p for p in listing["plugins"]}
            self.assertEqual(by_id["mod.shared"]["version"], "1.5.0")
            self.assertEqual(by_id["mod.shared"]["source"], "mod_native")
            self.assertTrue(by_id["mod.shared"]["enabled"])
            self.assertFalse(by_id["legacy"]["enabled"])
            self.assertEqual(by_id["legacy"]["disabled_reason"], "ini_plugin_key")
            self.assertTrue(by_id["legacy"]["has_v3nl_init"])
            self.assertIn("mod.sub_ok", by_id)
            self.assertNotIn("mod.too_deep", by_id)

            # Bundled mode defaults scan_enabled_mods=False unless opted in via framework.ini.
            game_bundled = self._make_game(root / "b", bundled=True)
            listing_b = mgr.list_plugins(game_bundled, user_dir=user_dir)
            self.assertFalse(listing_b["scan_enabled_mods"])
            self.assertEqual(listing_b["plugins"], [])

            # Re-enable `legacy` via toggle_plugin clears manual `[plugins] legacy = 0`.
            mgr.toggle_plugin(game, "legacy", enable=True)
            listing_re = mgr.list_plugins(game, user_dir=user_dir)
            by_id_re = {p["id"]: p for p in listing_re["plugins"]}
            self.assertTrue(by_id_re["legacy"]["enabled"])

    def test_primary_only_hello_plugin(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_prim_") as td:
            game = self._make_game(Path(td), bundled=True)
            hello = game / "binaries" / "V3Performance" / "plugins" / "hello"
            hello.mkdir(parents=True)
            (hello / "hello.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.only_primary")
            )
            listing = mgr.list_plugins(game)
            self.assertEqual(len(listing["plugins"]), 1)
            self.assertEqual(listing["plugins"][0]["id"], "demo.only_primary")
            self.assertEqual(listing["plugins"][0]["source"], "primary_plugins")

            ini = game / "binaries" / "V3ModFramework" / "framework.ini"
            ini.parent.mkdir(exist_ok=True)
            ini.write_text("[general]\nenabled = 0\n", encoding="utf-8")
            disabled = mgr.list_plugins(game)
            self.assertEqual(disabled["load_order"], [])
            self.assertFalse(disabled["plugins"][0]["enabled"])
            self.assertEqual(disabled["plugins"][0]["disabled_reason"], "framework_disabled")

    def test_ini_switches_follow_host_comments_quotes_and_last_key(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_ini_") as td:
            game = self._make_game(Path(td))
            fw = game / "binaries" / "V3ModFramework"
            plugins = fw / "plugins"
            plugins.mkdir(parents=True)
            (plugins / "demo.dll").write_bytes(_build_min_pe64_dll(exports=["V3NL_PluginInit"]))
            ini = fw / "framework.ini"
            for value, enabled in (
                ("off ; note", False), ("'no' # note", False), ('"0"', False),
                ("'off '", True), ("off#suffix", True),
            ):
                with self.subTest(value=value):
                    ini.write_text(f"[plugins] # test\nDemo = {value}\n", encoding="utf-8-sig")
                    self.assertEqual(mgr.list_plugins(game)["plugins"][0]["enabled"], enabled)

            ini.write_text(
                "[general]\nenabled = yes\nEnabled = 'off' ; note\n"
                "[discovery] # test\nscan_enabled_mods = \"yes\" # note\n",
                encoding="utf-8",
            )
            listing = mgr.list_plugins(game)
            self.assertEqual(listing["plugins"][0]["disabled_reason"], "framework_disabled")
            self.assertTrue(listing["scan_enabled_mods"])

    def test_toggle_updates_last_effective_plugin_settings(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_ini_") as td:
            game = self._make_game(Path(td))
            fw = game / "binaries" / "V3ModFramework"
            plugins = fw / "plugins"
            plugins.mkdir(parents=True)
            (plugins / "demo.dll").write_bytes(_build_min_pe64_dll(exports=["V3NL_PluginInit"]))
            ini = fw / "framework.ini"
            first = "[plugins]\ndisabled = earlier\ndemo = 1\n"
            ini.write_text(
                first + "[ Plugins ] ; more\nDisabled = left;DEMO,right # keep list\n"
                "demo = 1\nDEMO = 'false' ; keep switch\n",
                encoding="utf-8",
            )
            self.assertEqual(mgr.list_plugins(game)["plugins"][0]["disabled_reason"], "ini_disabled_list")
            result = mgr.toggle_plugin(game, "demo", enable=True)
            self.assertEqual(result["disabled_list"], "left,right")
            self.assertEqual(mgr.list_plugins(game)["load_order"], ["demo"])
            updated = ini.read_text(encoding="utf-8")
            self.assertTrue(updated.startswith(first))
            self.assertIn("# keep list", updated)
            self.assertIn("; keep switch", updated)
            mgr.toggle_plugin(game, "demo", enable=False)
            self.assertEqual(mgr.list_plugins(game)["load_order"], [])

    def test_legacy_48byte_manifest_parsing(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_leg48_") as td:
            game = self._make_game(Path(td))
            plugins = game / "binaries" / "V3Performance" / "plugins"
            plugins.mkdir()
            dll = plugins / "old.dll"
            dll.write_bytes(
                _build_min_pe64_dll(
                    exports=["v3mf_plugin_load"],
                    manifest_id="legacy.v0",
                    manifest_version="0.9.0",
                    manifest_struct_size=48,
                    manifest_builds="should_not_read",
                    manifest_deps="should_not_read",
                )
            )
            info = mgr.parse_pe_summary(dll)
            self.assertEqual(info["manifest"]["id"], "legacy.v0")
            self.assertEqual(info["manifest"]["struct_size"], 48)
            self.assertIsNone(info["manifest"]["game_builds"])
            self.assertIsNone(info["manifest"]["dependencies"])
            listing = mgr.list_plugins(game)
            self.assertEqual(listing["load_order"], [])
            self.assertEqual(listing["plugins"][0]["disabled_reason"], "manifest_too_small")
            report = mgr.run_doctor(game, user_dir=Path(td) / "user")
            d004 = next(c for c in report["checks"] if c["id"] == "D004")
            self.assertEqual(d004["status"], "PROBLEM")
            self.assertIn("struct_size=48", d004["message"])

            # An incompatible DLL must not mask a valid plugin found earlier.
            legacy = game / "binaries" / "V3ModFramework" / "plugins"
            legacy.mkdir(parents=True)
            (legacy / "valid.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="legacy.v0")
            )
            listing = mgr.list_plugins(game)
            self.assertEqual(listing["load_order"], ["legacy.v0"])
            self.assertEqual(listing["overridden"], [])
            self.assertEqual([p["source"] for p in listing["plugins"] if p["enabled"]], ["legacy_plugins"])

    def test_doctor_reports_health_logs_and_redacts_user_paths(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_doc_") as td:
            root = Path(td)
            game = self._make_game(root, bundled=True)
            user_dir = root / "user"
            (user_dir / "oos").mkdir(parents=True)
            (user_dir / "oos" / "dump_1").mkdir()

            primary = game / "binaries" / "V3Performance" / "plugins" / "bad"
            primary.mkdir(parents=True)
            (primary / "bad.dll").write_bytes(
                _build_min_pe64_dll(
                    exports=["v3mf_plugin_load"],
                    manifest_id="demo.bad",
                    manifest_min_api=99,
                )
            )
            (primary / "dep_bad.dll").write_bytes(
                _build_min_pe64_dll(
                    exports=["v3mf_plugin_load"],
                    manifest_id="demo.dep_bad",
                    manifest_deps="missing.dep",
                )
            )
            fw_dir = game / "binaries" / "V3ModFramework"
            fw_dir.mkdir(parents=True, exist_ok=True)
            (fw_dir / ".crash_guard").write_text("demo.bad\n", encoding="utf-8")
            (fw_dir / "framework.ini").write_text(
                "[plugins]\nghost.plugin = 0\nmalformed line without equals\n",
                encoding="utf-8",
            )
            # Foreign proxy next to victoria3.exe
            (game / "binaries" / "dxgi.dll").write_bytes(b"proxy")
            # Sample sanitized v3perf_error.log
            (game / "binaries" / "V3Performance" / "v3perf_error.log").write_text(
                "===== V3Performance Runtime Session (v0.5.4) =====\n"
                "pid=12\nstage=runtime\nreason=session_active\n"
                "===== V3Performance Mod Framework (v0.5.4) =====\n"
                "pid=12\nstage=mod_framework\nreason=framework_loaded\n"
                "oos_diff: [55:MilitaryFormations 1!=2]\n",
                encoding="utf-8",
            )

            report = mgr.run_doctor(game, user_dir=user_dir)
            by_id = {c["id"]: c for c in report["checks"]}
            self.assertEqual(by_id["D003"]["status"], "WARN")       # foreign proxy dxgi.dll
            self.assertEqual(by_id["D004"]["status"], "PROBLEM")    # min_api_version=99 > 1
            self.assertEqual(by_id["D006"]["status"], "PROBLEM")    # missing.dep
            self.assertEqual(by_id["D007"]["status"], "WARN")       # malformed INI + ghost plugin
            self.assertEqual(by_id["D008"]["status"], "WARN")       # .crash_guard still intact!
            self.assertTrue((fw_dir / ".crash_guard").is_file())    # doctor is read-only!
            self.assertIn("v0.5.4", by_id["D009"]["message"])
            self.assertIn("framework_loaded", by_id["D009"]["message"])
            self.assertEqual(by_id["D010"]["status"], "WARN")       # oos dump present
            self.assertIn("disk_only", by_id["D005"]["message"])

            txt = mgr.format_doctor_text(report)
            self.assertIn("D004", txt)
            self.assertIn("D008", txt)
            home_str = str(Path.home())
            if len(home_str) > 3:
                self.assertNotIn(home_str, txt)
                # Ensure JSON doctor report also redacts home paths inside report["plugins"].
                fake_home = game.parent
                with mock.patch.object(mgr.Path, "home", return_value=fake_home):
                    redacted_report = mgr.run_doctor(game, user_dir=user_dir)
                self.assertNotIn(str(fake_home), json.dumps(redacted_report, ensure_ascii=False))
                self.assertIn("%USERPROFILE%", json.dumps(redacted_report, ensure_ascii=False))
                # Verify D004 flags missing_entrypoint and legacy struct_size < 72.
                (primary / "no_entry.dll").write_bytes(_build_min_pe64_dll(exports=[], manifest_id="demo.no_entry"))
                (primary / "legacy48.dll").write_bytes(
                    _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.leg48", manifest_struct_size=48)
                )
                r2 = mgr.run_doctor(game, user_dir=user_dir)
                d004 = {c["id"]: c for c in r2["checks"]}["D004"]
                self.assertEqual(d004["status"], "PROBLEM")
                self.assertIn("missing v3mf_plugin_load", d004["message"])
                self.assertIn("struct_size=48", d004["message"])


class TestPluginDiscovery(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.game = Path(temp.name)
        self.bin = self.game / "binaries"
        self.fw = self.bin / "V3ModFramework"
        self.user = self.game / "用户"
        self.primary = self.bin / "V3Performance" / "plugins"
        self.legacy = self.fw / "plugins"
        self.ini = self.fw / "framework.ini"
        self.hello = ROOT / "examples" / "01_hello_tick_c" / "hello_tick.dll"
        for folder in (self.legacy, self.primary, self.user):
            folder.mkdir(parents=True)
        self.host = self.primary.parent / "V3ModFramework.dll"
        shutil.copy2(ROOT / "dist" / "v3mod_framework.dll", self.host)
        env = mock.patch.dict(os.environ, V3MF_USER_DIR=str(self.user), V3MF_FRAMEWORK_DIR="",
                              V3PERF_MOD_FRAMEWORK="1")
        env.start()
        self.addCleanup(env.stop)

    def test_legacy_primary_override_and_playset(self):
        for name in ["first", "last", "off"]:
            folder = self.user / name / "native"
            folder.mkdir(parents=True)
            shutil.copy2(self.hello, folder / f"{name}.dll")
        (self.user / "content_load.json").write_text(json.dumps({"enabledMods": [
            "first", {"path": str(self.user / "last"), "enabled": True}, {"enabled": False, "path": "off"},
        ]}), encoding="utf-8-sig")
        self.assertEqual(mgr.list_plugins(self.game)["plugins"], [])
        legacy = mgr.list_plugins(self.game, bundled=False)
        self.assertEqual(len(legacy["shadowed"]), 1)
        self.assertTrue(legacy["plugins"][0]["dll_path"].endswith("last.dll"))
        custom = self.game / "custom"
        os.environ["V3MF_FRAMEWORK_DIR"] = str(custom)
        (custom / "plugins").mkdir(parents=True)
        (custom / "framework.ini").write_text("[discovery]\nscan_enabled_mods=yes", encoding="utf-8")
        for folder in (self.legacy, custom / "plugins", self.primary):
            shutil.copy2(self.hello, folder / "a.dll")
        data = mgr.list_plugins(self.game)
        self.assertEqual([p["host_source"] for p in data["plugins"]], ["primary"])
        self.assertEqual([p["host_source"] for p in data["shadowed"]], ["legacy", "override", "mod", "mod"])
        self.assertTrue(all(p["overridden_by"] == str(self.primary / "a.dll") for p in data["shadowed"]))
        self.assertEqual(mgr.install_framework(self.game)["mode"], "bundled")
        self.assertFalse((self.primary.parent / "chain_dll.txt").exists())

    def test_ini_and_guard_roundtrip(self):
        shutil.copy2(self.hello, self.primary / "y.dll")
        self.ini.write_text("[plugins]\nexample.hello_tick = 1\n[PLUGINS] ; repeated\n"
                            "disabled = 'ex.one;EXAMPLE.HELLO_TICK' # keep\n"
                            "EXAMPLE.HELLO_TICK = off ; comment\n", encoding="utf-8-sig")
        listing = mgr.list_plugins(self.game)
        self.assertFalse(listing["plugins"][0]["enabled"])
        self.assertEqual(listing["load_order"], [])
        mgr.toggle_plugin(self.game, "Example.Hello_Tick", True)
        self.assertEqual(mgr.list_plugins(self.game)["load_order"], ["example.hello_tick"])
        self.assertEqual(mgr._get_ini_key(self.ini, "plugins", "disabled"), "ex.one")
        self.assertIn("; comment", self.ini.read_text(encoding="utf-8-sig"))
        guard = self.fw / ".crash_guard"
        guard.write_text("EXAMPLE.HELLO_TICK\n", encoding="utf-8")
        self.assertEqual(mgr.list_plugins(self.game)["plugins"][0]["skip_reason"], "crash_guard")
        self.assertTrue(guard.is_file())
        guard.unlink()
        self.ini.write_text("[general]\nenabled=false\n", encoding="utf-8")
        self.assertEqual(mgr.list_plugins(self.game)["load_order"], [])
        with self.assertRaises(ValueError):
            mgr.toggle_plugin(self.game, "other\n[general]", False)

    def test_manifest_scope_depth_and_integrity(self):
        folder = self.primary / "child"
        (folder / "deeper").mkdir(parents=True)
        for path in (folder / "deeper" / "unseen.dll", folder / "named.dll", self.legacy / "good.dll"):
            shutil.copy2(self.hello, path)
        (self.primary / "plugin.json").write_text(json.dumps({
            "dll": "child/named.dll", "dll_sha256": "0" * 64,
        }), encoding="utf-8")
        (self.primary / "not_plugin.dll").write_bytes(b"not a PE")
        data = mgr.list_plugins(self.game)
        self.assertEqual(len(data["rejected"]), 2)
        self.assertFalse(data["shadowed"])
        self.assertEqual(data["plugins"][0]["host_source"], "legacy")
        (self.primary / "plugin.json").write_text(json.dumps({
            "dll": "child/named.dll", "dependencies": ["Miss", "MISS"],
        }), encoding="utf-8")
        data = mgr.list_plugins(self.game)
        self.assertEqual(data["plugins"][0]["dependencies"], ["Miss"])
        self.assertEqual(data["load_order"], [])
        self.assertEqual(data["plugins"][0]["blocked_by"], "Miss")
        (folder / "named.dll").rename(folder / "named.dll.disabled")
        self.assertEqual(mgr.list_plugins(self.game)["plugins"][0]["host_source"], "legacy")

    def test_version_dependency_limits_and_disabled_file(self):
        # 只有设置 REQUIRE_BUILD 的导出清单才会强制限定游戏版本。
        hook = self.primary / "stats.dll"
        shutil.copy2(ROOT / "examples/03_hook_stats_c/hook_stats.dll", hook)
        shutil.copy2(self.hello, self.primary / "hello.dll")
        data = mgr.list_plugins(self.game)
        self.assertEqual(data["load_order"], ["example.hello_tick"])
        self.assertTrue(any(p["skip_reason"] == "build" for p in data["plugins"]))
        self.game.joinpath("caligula_branch.txt").write_text("release/1.15.3\n", encoding="utf-8")
        meta = self.primary / "plugin.json"
        meta.write_text(json.dumps({"dll": "hello.dll", "dependencies": [f"dep{i}" for i in range(17)]}),
                        encoding="utf-8")
        data = mgr.list_plugins(self.game)
        self.assertEqual(data["load_order"], ["example.hook_stats"])
        self.assertEqual(data["plugins"][0]["skip_reason"], "dependency_limit")
        hook.rename(hook.with_suffix(".dll.disabled"))
        self.assertFalse(mgr.list_plugins(self.game)["load_order"])
        self.assertTrue(mgr._build_matches("foo;RELEASE/1.1?.*", "release/1.15.3", None))

    def test_dag_excludes_unavailable_and_preserves_discovery_order(self):
        def p(pid, deps="", enabled=True):
            return {"id": pid, "dependencies": deps.split(), "enabled": enabled}
        plugins = [p("Z", "A"), p("a"), p("C", "b"), p("B", "missing"),
                   p("F", "D"), p("D", enabled=False), p("x", "Y"), p("Y", "X"), p("E", "X"), p("q")]
        order, issues = mgr.toposort_plugins(plugins)
        self.assertEqual(order, ["a", "Z", "q"])
        self.assertTrue(any("循环" in msg for msg in issues))

    @unittest.skipUnless((ROOT / ".local/build_tests/test_chain_and_discovery.exe").is_file(),
                         "requires native test harness built by v3mf_build.py --all")
    def test_compare_offline_and_real_startup(self):
        # 复用原生子进程，不在管理器进程中加载任何插件。脚本关闭时示例会在入口返回错误。
        child = self.bin / "child.exe"
        shutil.copy2(ROOT / ".local/build_tests/test_chain_and_discovery.exe", child)
        (self.game / "caligula_branch.txt").write_text("release/1.15.3\n", encoding="utf-8")
        (self.primary.parent / "chain_dll.txt").write_text("v3mod_framework.dll\n", encoding="utf-8")
        (self.user / "content_load.json").write_text('{"enabledMods":["mod1", "mod2"]}', encoding="utf-8")
        for mod in ("mod1", "mod2"):
            directory = self.user / mod / "native"
            directory.mkdir(parents=True)
            shutil.copy2(ROOT / "examples/04_script_c/script_demo.dll", directory / "script.dll")
        shutil.copy2(self.hello, self.primary / "hello.dll")
        shutil.copy2(self.hello, self.legacy / "ignored.dll")
        self.primary.joinpath("plugin.json").write_text(
            '{"dll":"hello.dll","dependencies":["EXAMPLE.script"]}', encoding="utf-8")
        shutil.copy2(ROOT / "examples/03_hook_stats_c/hook_stats.dll", self.primary / "independent.dll")
        self.ini.write_text("[discovery]\nscan_enabled_mods = true\n", encoding="utf-8")

        def start():
            env = dict(os.environ, V3MF_HOST_DLL=r"V3Performance\V3ModFramework.dll", V3MF_CONSOLE="0")
            subprocess.run([str(child), "--child-discovery"], cwd=self.bin, env=env, check=True, timeout=15)

        plan = mgr.list_plugins(self.game)
        self.assertEqual(set(plan["load_order"]), {"example.hello_tick", "example.hook_stats", "example.script"})
        self.assertTrue(all(p["last_state"] is None for p in plan["plugins"]))
        start()
        rows = {p["id"]: p for p in mgr.list_plugins(self.game)["plugins"]}
        self.assertEqual(rows["example.script"]["last_state"], "FAILED")
        self.assertEqual(rows["example.hello_tick"]["last_state"], "SKIPPED")
        self.assertEqual(rows["example.hello_tick"]["last_blocked_by"], "EXAMPLE.script")
        self.assertEqual(rows["example.hook_stats"]["last_state"], "LOADED")
        self.assertNotIn(str(self.game), (self.fw / "plugins.last.tsv").read_text(encoding="utf-8"))
        (self.user / "content_load.json").write_text('{"enabledMods":["mod1"]}', encoding="utf-8")
        with (self.primary / "independent.dll").open("ab") as dll:
            dll.write(b"replaced")
        rows = {p["id"]: p for p in mgr.list_plugins(self.game)["plugins"]}
        self.assertIsNone(rows["example.script"]["last_state"])
        self.assertIsNone(rows["example.hook_stats"]["last_state"])
        self.ini.write_text("[general]\nenabled = false\n", encoding="utf-8")
        start()
        self.assertTrue(all(p["last_state"] is None for p in mgr.list_plugins(self.game)["plugins"]))


if __name__ == "__main__":
    unittest.main()
