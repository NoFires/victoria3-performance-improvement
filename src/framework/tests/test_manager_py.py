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

_HAS_NATIVE_DIST = (
    (ROOT / "dist" / "v3mod_framework.dll").is_file()
    and (ROOT / "dist" / "version.dll").is_file()
    and (ROOT / "examples" / "01_hello_tick_c" / "hello_tick.dll").is_file()
)


def _approve_fixtures(game, user=None):
    """Explicitly authorize the selected test DLLs without skipping host policy."""
    for p in mgr.list_plugins(game, user)["plugins"]:
        if "order_index" in p and "reason" not in p:
            mgr.plugin_decision(game, p["id"], "trust-plugin", p["sha256"], user_dir=user,
                                allow=",".join(p["requested_capabilities"]) or "none")


class TestV3MFManagerReal(unittest.TestCase):
    def test_is_safe_rel_path(self) -> None:
        self.assertTrue(mgr.is_safe_rel_path("hello_tick.dll"))
        self.assertTrue(mgr.is_safe_rel_path("sub/my_plugin.dll"))
        self.assertFalse(mgr.is_safe_rel_path(""))
        self.assertFalse(mgr.is_safe_rel_path("../evil.dll"))
        self.assertFalse(mgr.is_safe_rel_path("sub/../../evil.dll"))
        self.assertFalse(mgr.is_safe_rel_path("C:\\Windows\\System32\\cmd.exe"))
        self.assertFalse(mgr.is_safe_rel_path("/abs/path.dll"))

    @unittest.skipUnless(_HAS_NATIVE_DIST, "requires native build (v3mf_build.py --host --examples)")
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

    @unittest.skipUnless(_HAS_NATIVE_DIST, "requires native build (v3mf_build.py --host --examples)")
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

    @unittest.skipUnless(_HAS_NATIVE_DIST, "requires native build (v3mf_build.py --host --examples)")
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

    @unittest.skipUnless(_HAS_NATIVE_DIST, "requires native build (v3mf_build.py --host --examples)")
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

    @unittest.skipUnless(_HAS_NATIVE_DIST, "requires native build (v3mf_build.py --host --examples)")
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
            shutil.copy2(sys.executable, game_dir / "binaries/victoria3.exe")
            _approve_fixtures(game_dir)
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
            self.assertEqual(json.loads(manifest.read_text(encoding="utf-8"))["capabilities"], [])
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
    manifest_author: str = "TestAuthor",
    manifest_deps: str | None = None,
    manifest_caps: str = "hook",
    import_dll: str | None = None,
    manifest_min_api: int = 1,
    manifest_struct_size: int = 72,
    manifest_flags: int = 0,
    manifest_builds: str | None = "*",
    bundle: str | None = None,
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

    if import_dll:
        struct.pack_into("<II", buf, opt_off + 120, text_rva + 0x500, 40)
        struct.pack_into("<IIIII", buf, 0x700, 0, 0, 0, text_rva + 0x540, text_rva + 0x580)
        buf[0x740:0x740 + len(import_dll)] = import_dll.encode("ascii")

    exp_names = list(exports or [])
    if bundle is not None:
        exp_names.append("v3mf_bundled_plugins_v1")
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
    if bundle is not None:
        sym_rvas["v3mf_bundled_plugins_v1"] = alloc_cstr(bundle) - image_base
    if manifest_id is not None:
        id_va = alloc_cstr(manifest_id)
        ver_va = alloc_cstr(manifest_version)
        author_va = alloc_cstr(manifest_author)
        desc_va = alloc_cstr("Synthetic test plugin")
        builds_va = alloc_cstr(manifest_builds) if manifest_struct_size >= 56 else (0x180001000 if manifest_builds else 0)
        deps_va = alloc_cstr(manifest_deps) if manifest_struct_size >= 64 else (0x180001000 if manifest_deps else 0)
        caps_va = alloc_cstr(manifest_caps) if manifest_struct_size >= 72 else 0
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
        (v3p / ("V3TaskQueue.dll" if bundled else "V3Performance.dll")).write_bytes(b"core")
        (v3p / "Play.exe").write_bytes(b"play")
        if bundled:
            (v3p / "V3ModFramework.dll").write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api"]))
        (game / "caligula_branch.txt").write_text("release/1.15.3\n", encoding="utf-8")
        return game

    def _official_game(self, root):
        game = self._make_game(root)
        core = game / "binaries/V3Performance"
        table = "V3MF_BUNDLE_V1\n"
        for name in ("v3_scheduler", "v3_memory", "v3_simulation", "v3_rendering", "v3_diagnostics"):
            folder = core / "plugins" / name
            folder.mkdir(parents=True)
            dll = folder / (name + ".dll")
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id=name,
                                               manifest_author="V3Performance", manifest_caps="",
                                               manifest_min_api=2, manifest_flags=4))
            digest = mgr._sha256_file(dll)
            meta = folder / "plugin.json"
            meta.write_text(json.dumps({"id": name, "dll": dll.name, "dll_sha256": digest}))
            table += f"{name}\t{digest}\t{mgr._sha256_file(meta)}\n"
        host = core / "V3ModFramework.dll"
        host.write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api", "v3mf_host_init_early_sync"],
                                            bundle=table + "V3MF_BUNDLE_END\n"))
        return game, core

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_TEST_TRACE="", V3PERF_MOD_FRAMEWORK="1")
    def test_official_defaults_switches_and_quarantine(self):
        with tempfile.TemporaryDirectory() as td:
            game, core = self._official_game(Path(td))
            listing = mgr.list_plugins(game)
            self.assertEqual(set(listing["load_order"]),
                             {"v3_scheduler", "v3_memory", "v3_simulation", "v3_rendering"})
            self.assertFalse(listing["switches"]["menu"])
            self.assertTrue(all(p["official"] and p["authorized"] for p in listing["plugins"]))
            self.assertFalse((core / "trust").exists())
            report = mgr.run_doctor(game, check_process=False)
            self.assertEqual(next(c for c in report["checks"] if c["id"] == "D004")["status"], "OK")
            mgr.toggle_plugin(game, "v3_diagnostics", True)
            self.assertIn("v3_diagnostics", mgr.list_plugins(game)["load_order"])
            mgr.toggle_plugin(game, "v3_diagnostics", False)
            os.environ["V3PERF_TEST_TRACE"] = "1"
            self.assertNotIn("v3_diagnostics", mgr.list_plugins(game)["load_order"])
            p = next(p for p in listing["plugins"] if p["id"] == "v3_memory")
            with self.assertRaises(ValueError):
                mgr.plugin_decision(game, p["id"], "revoke-plugin", p["sha256"])
            _, fault, _ = mgr._policy_files(core, p)
            fault.parent.mkdir(exist_ok=True)
            fault.write_bytes(b"event_handler\te0012345\n")
            self.assertEqual(mgr.debug_plugin(game, p["id"])["selected"]["skip_reason"], "quarantined")
            mgr.plugin_decision(game, p["id"], "clear-quarantine", p["sha256"])
            self.assertIn(p["id"], mgr.list_plugins(game)["load_order"])

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_TEST_TRACE="", V3PERF_MOD_FRAMEWORK="1")
    def test_bundled_benchmark_only_disables_third_party(self):
        with tempfile.TemporaryDirectory() as td:
            game, core = self._official_game(Path(td))
            dll = core / "plugins/extra.dll"
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="extra"))
            mgr.plugin_decision(game, "extra", "trust-plugin", mgr._sha256_file(dll), allow="hook")
            for trace, mode, general, extra in (("", "1", "1", True), ("", "0", "1", False),
                                                 ("record", "", "1", False), ("record", "1", "1", True),
                                                 ("", "1", "0", False)):
                os.environ.update(V3PERF_TEST_TRACE=trace, V3PERF_MOD_FRAMEWORK=mode)
                (core / "framework.ini").write_text(f"[general]\nenabled={general}\n")
                plan = mgr.list_plugins(game)
                self.assertIn("v3_scheduler", plan["load_order"])
                self.assertEqual("extra" in plan["load_order"], extra)
                self.assertEqual(plan["switches"]["menu"], extra)
                self.assertEqual("v3_diagnostics" in plan["load_order"], bool(trace))

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_TEST_TRACE="", V3PERF_MOD_FRAMEWORK="1")
    def test_official_identity_requires_host_entry_path_and_both_hashes(self):
        with tempfile.TemporaryDirectory() as td:
            game, core = self._official_game(Path(td))
            folder = core / "plugins/v3_scheduler"
            dll = folder / "v3_scheduler.dll"
            copy = core / "plugins/z_same_id"
            shutil.copytree(folder, copy)
            listing = mgr.list_plugins(game)
            self.assertIn("v3_scheduler", listing["load_order"])
            self.assertEqual(listing["rejected"][0]["reason"], "bundle_mismatch")
            self.assertFalse(listing["switches"]["menu"])
            for file in (folder / "plugin.json", dll):
                original = file.read_bytes()
                file.write_bytes(original + b" ")
                plan = mgr.list_plugins(game)
                self.assertNotIn("v3_scheduler", plan["load_order"])
                self.assertFalse(plan["switches"]["menu"])
                self.assertEqual(len(plan["rejected"]), 2)
                self.assertTrue(all(p["reason"] == "bundle_mismatch" for p in plan["rejected"]))
                file.write_bytes(original)
            report = mgr.run_doctor(game, check_process=False)
            self.assertIn("bundle_mismatch", next(c for c in report["checks"] if c["id"] == "D004")["message"])
            # A plain host, even with the table appended as unrelated bytes, grants nothing.
            host = core / "V3ModFramework.dll"
            host.write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api"]) + host.read_bytes())
            ordinary = mgr.list_plugins(game)
            self.assertFalse(ordinary["load_order"])
            self.assertTrue(ordinary["switches"]["menu"])
            self.assertFalse(any(p["official"] for p in ordinary["plugins"]))

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_TEST_TRACE="", V3PERF_MOD_FRAMEWORK="1")
    def test_bundled_plugins_reject_reparse_points_and_parent_metadata(self):
        with tempfile.TemporaryDirectory() as td:
            game, core = self._official_game(Path(td))
            folder = core / "plugins/v3_memory"
            dll, meta = folder / "v3_memory.dll", folder / "plugin.json"
            real_stat = Path.lstat
            for blocked in (core, core / "V3ModFramework.dll", folder.parent, folder, dll, meta):
                def lstat(path):
                    result = real_stat(path)
                    return mock.Mock(st_mode=result.st_mode, st_file_attributes=0x400) if path == blocked else result
                with mock.patch.object(Path, "lstat", lstat):
                    self.assertNotIn("v3_memory", mgr.list_plugins(game)["load_order"], blocked)
            (folder.parent / "plugin.json").write_text(json.dumps({"dll": "v3_memory/v3_memory.dll"}))
            self.assertNotIn("v3_memory", mgr.list_plugins(game)["load_order"])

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
            _approve_fixtures(game)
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
            checks = mgr.run_doctor(game, check_process=False)["checks"]
            self.assertIn("V3ModFramework/plugins duplicate ID demo.hello",
                          next(c for c in checks if c["id"] == "D003")["message"])

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_MOD_FRAMEWORK="1")
    def test_menu_requires_a_native_candidate_even_if_disabled(self):
        with tempfile.TemporaryDirectory() as td:
            game = self._make_game(Path(td))
            folder = game / "binaries/V3Performance/plugins"
            folder.mkdir()
            ini = game / "binaries/V3ModFramework/framework.ini"
            ini.parent.mkdir()
            ini.write_text("[discovery]\nscan_enabled_mods=1\n")
            (game / "content_load.json").write_text('{"enabledMods":["ordinary"]}')
            (game / "ordinary").mkdir()
            dll = folder / "demo.dll.disabled"
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo",
                                               manifest_caps="content"))
            (folder / "other.dll").write_bytes(_build_min_pe64_dll())
            self.assertFalse(mgr.list_plugins(game, user_dir=game)["switches"]["menu"])
            dll.rename(folder / "demo.dll")
            for override, menu, config in (("", True, True), ("[config]\nmenu=0", False, True),
                                            ("[config]\nenabled=0", False, False),
                                            ("[gui]\nenabled=0", False, True),
                                            ("[content]\nenabled=0", False, True)):
                ini.write_text("[plugins]\ndisabled=demo\n" + override)
                report = mgr.debug_plugin(game, "demo")
                self.assertEqual(report["selected"]["skip_reason"], "disabled")
                switches = report["switches"]
                self.assertEqual((switches["menu"], switches["config"]), (menu, config))
                self.assertEqual((switches["gui"], switches["content"]), (menu, menu))
            ini.write_text("[config]\nmenu=0\n")
            _approve_fixtures(game)
            report = mgr.debug_plugin(game, "demo")
            self.assertFalse(report["switches"]["menu"])
            self.assertTrue(report["switches"]["content"])
            self.assertFalse(report["selected"]["services_off"])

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

    def test_optional_order_respects_phase_and_required_dependencies(self):
        def p(name, optional="", required="", early=False):
            return {"id": name, "optional_dependencies": optional.split(),
                    "dependencies": required.split(), "early_init": early}
        # The late dependency keeps waiting until the main phase. Optional cycles
        # cannot block either independent plugin or a mandatory dependency.
        plugins = [p("normal"), p("first", "SECOND", early=True),
                   p("second", "normal", early=True), p("a", "b"), p("b", "a"),
                   p("unrelated", "missing"), p("last", required="normal", early=True)]
        self.assertEqual(mgr.toposort_plugins(plugins),
                         (["second", "first", "normal", "unrelated", "last", "a", "b"], []))
        self.assertEqual(mgr.toposort_plugins([p("x", "y"), p("y", required="x"), p("z")]),
                         (["x", "y", "z"], []))
        self.assertEqual(mgr.toposort_plugins([p("x", "off"), {"id": "off", "enabled": False}]),
                         (["x"], []))

    def test_v2_manifest_parity(self):
        from tools import v3mf_build as build
        with tempfile.TemporaryDirectory() as td:
            game = self._make_game(Path(td))
            folder = game / "binaries/V3Performance/plugins"
            folder.mkdir()
            host = folder.parent / "V3ModFramework.dll"
            host.write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api", "v3mf_host_init_early_sync"]))
            dll = folder / "demo.dll"
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo",
                                               manifest_min_api=2, manifest_flags=4))
            meta = {"id": "demo", "dll": dll.name, "dll_sha256": mgr._sha256_file(dll),
                    "min_api_version": 2, "early_init": True, "capabilities": ["hook"]}
            def check(**changes):
                (folder / "plugin.json").write_text(json.dumps({**meta, **changes}), encoding="utf-8")
                report = mgr.run_doctor(game, check_process=False)
                return (build.check_project(folder),
                        next(c for c in report["checks"] if c["id"] == "D004"))
            for raw in ("ui;UI,stats", ["ui", "UI", "stats"]):
                project, doctor = check(optional_dependencies=raw)
                self.assertTrue(project["ok"], project)
                self.assertTrue(project["early_init"])
                self.assertEqual(doctor["status"], "OK", doctor)
                self.assertIn("early_init=1", doctor["message"])
                self.assertEqual(mgr.list_plugins(game)["plugins"][0]["optional_dependencies"], ["ui", "stats"])
            _approve_fixtures(game)
            self.assertEqual(mgr.debug_plugin(game, "demo")["selected"]["planned_phase"], "early")
            compat = mgr.list_plugins(game, bundled=False, user_dir=game)
            self.assertEqual(compat["plugins"][0]["planned_phase"], "main")
            for args in ({"early_init": False}, {"early_init": 1}, {"min_api_version": 1},
                         {"optional_dependencies": [42]}, {"optional_dependencies": [str(i) for i in range(17)]}):
                project, doctor = check(**args)
                self.assertFalse(project["ok"], args)
                self.assertEqual(doctor["status"], "PROBLEM", args)
                self.assertEqual(mgr.list_plugins(game)["load_order"], ["demo"])
            check()
            host.write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api", "v3mf_host_init_sync"]))
            self.assertEqual(mgr.debug_plugin(game, "demo")["selected"]["planned_phase"], "main")
            report = mgr.run_doctor(game, check_process=False)
            self.assertEqual(next(c for c in report["checks"] if c["id"] == "D002")["status"], "WARN")

    def test_doctor_reports_entry_conflicts_without_changing_files(self):
        with tempfile.TemporaryDirectory() as td:
            game = self._make_game(Path(td))
            root = game / "binaries"
            core = root / "V3Performance"
            chain = core / "chain_dll.txt"
            def doctor():
                return {c["id"]: c for c in mgr.run_doctor(game, check_process=False)["checks"]}
            self.assertEqual(doctor()["D002"]["status"], "OK")
            for entry in ("subdir/other.dll", "version.dll", "not_a_dll", "absent.dll"):
                chain.write_text(entry)
                self.assertEqual(doctor()["D002"]["status"], "PROBLEM", entry)
            chain.write_text("# partner\n  extra.dll\n")
            (root / "extra.dll").write_bytes(b"other")
            self.assertIn("extra.dll", doctor()["D002"]["message"])
            chain.write_text("v3mod_framework.dll")
            for item in ("v3mod_framework.dll", "V3ModFramework/chain_dll.txt", "version_orig.dll",
                         "V3Performance/.chain-install", "plugins/V3PerformanceLoader.dll"):
                path = root / item
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"legacy")
            checks = doctor()
            self.assertEqual(checks["D002"]["status"], "PROBLEM")
            self.assertIn("v3mod_framework.dll", checks["D002"]["message"])
            self.assertEqual(checks["D003"]["status"], "WARN")
            for name in ("V3ModFramework/chain_dll.txt", "version_orig.dll", ".chain-install",
                         "plugins/V3PerformanceLoader.dll"):
                self.assertIn(name, checks["D003"]["message"])
            self.assertEqual(chain.read_text(), "v3mod_framework.dll")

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

            _approve_fixtures(game, user_dir)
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

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="")
    def test_framework_directory_selection_and_legacy_policy(self):
        with tempfile.TemporaryDirectory() as td:
            game = self._make_game(Path(td))
            bundled = game / "binaries/V3Performance"
            legacy = game / "binaries/V3ModFramework"
            plugin = bundled / "plugins/demo.dll"
            plugin.parent.mkdir()
            plugin.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo"))
            self.assertEqual(mgr._framework_dir(game), bundled)
            self.assertEqual(mgr.detect_environment(str(game))["framework_dir"], str(bundled))
            _approve_fixtures(game)
            mgr.toggle_plugin(game, "demo", False)
            self.assertTrue((bundled / "framework.ini").is_file())
            self.assertFalse(legacy.exists())
            legacy.mkdir()
            self.assertEqual(mgr._framework_dir(game), legacy)
            self.assertEqual(mgr.list_plugins(game)["plugins"][0]["skip_reason"], "untrusted")
            _approve_fixtures(game)
            self.assertEqual(mgr.list_plugins(game)["load_order"], ["demo"])
            standalone = self._make_game(Path(td) / "standalone", bundled=False)
            self.assertEqual(mgr._framework_dir(standalone), standalone / "binaries/V3ModFramework")
            custom = game / "custom"
            os.environ["V3MF_FRAMEWORK_DIR"] = str(custom)
            self.assertEqual(mgr._framework_dir(game), custom)
            self.assertEqual(mgr._framework_dir(standalone), custom)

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
            _approve_fixtures(game)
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
            _approve_fixtures(game)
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
            _approve_fixtures(game)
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

            _approve_fixtures(game, user_dir)
            report = mgr.run_doctor(game, user_dir=user_dir)
            by_id = {c["id"]: c for c in report["checks"]}
            self.assertEqual(by_id["D003"]["status"], "WARN")       # foreign proxy dxgi.dll
            self.assertEqual(by_id["D004"]["status"], "PROBLEM")    # min_api_version=99 > 2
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
                self.assertNotIn("dll_path", json.dumps(redacted_report))
                with mock.patch.object(mgr.Path, "home", return_value=fake_home):
                    self.assertIn("%USERPROFILE%", mgr._redact_text(str(game)))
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


@unittest.skipUnless(_HAS_NATIVE_DIST, "requires native build (v3mf_build.py --host --examples)")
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
        shutil.copy2(sys.executable, self.bin / "victoria3.exe")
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
        _approve_fixtures(self.game)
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
        _approve_fixtures(self.game)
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
        _approve_fixtures(self.game)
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

    def test_trust_dialog_requires_confirmation_and_separates_actions(self):
        try:
            import tkinter as tk
            from tkinter import messagebox, ttk
        except ImportError:
            self.skipTest("this Python distribution does not include Tk")
        shutil.copy2(self.hello, self.primary / "hello.dll")

        def widgets(parent):
            for item in parent.winfo_children():
                yield item
                yield from widgets(item)

        def button(parent, label):
            return next(w for w in widgets(parent) if isinstance(w, ttk.Button) and w["text"] == label)

        def inspect():
            return mgr.list_plugins(self.game)["plugins"][0]

        def exercise(root):
            root.withdraw()
            self.addCleanup(root.destroy)
            table = next(w for w in widgets(root) if isinstance(w, ttk.Treeview))

            def review():
                table.selection_set(table.get_children()[0])
                button(root, "权限与信任…").invoke()
                return next(w for w in root.winfo_children() if isinstance(w, tk.Toplevel))

            dialog = review()
            choice = next(w for w in widgets(dialog) if isinstance(w, ttk.Checkbutton))
            self.assertFalse(choice.instate(["selected"]))
            self.assertTrue(button(dialog, "解除隔离").instate(["disabled"]))
            choice.invoke()
            with mock.patch.object(messagebox, "askyesno", return_value=False) as prompt:
                button(dialog, "授权所选权限").invoke()
                self.assertEqual(prompt.call_args.kwargs["default"], "no")
            self.assertFalse(inspect()["authorized"])
            with mock.patch.object(messagebox, "askyesno", return_value=True):
                button(dialog, "授权所选权限").invoke()
                p = inspect()
                self.assertEqual(p["granted_capabilities"], ["hook"])
                _, fault, _ = mgr._policy_files(self.fw, p)
                fault.write_bytes(b"command_handler\te0000001\n")
                button(root, "刷新").invoke()
                button(review(), "撤销授权").invoke()
                self.assertTrue(fault.exists())
                self.assertFalse(inspect()["authorized"])
                button(review(), "解除隔离").invoke()
                self.assertIsNone(inspect()["quarantine"])
                self.assertFalse(inspect()["authorized"])

        with mock.patch.object(mgr, "find_game_dir", return_value=self.game), \
             mock.patch.object(tk.Tk, "mainloop", exercise), \
             mock.patch.object(messagebox, "showerror") as error:
            self.assertEqual(mgr.launch_gui(), 0)
            error.assert_not_called()

    def test_gfx_is_explicit_in_both_manifests_and_import_checks(self):
        from tools import v3mf_build as build
        for caps, expected in [("", 0), ([], 0), ("content", 16), ("all", 255), ("*", 255),
                               ("gfx", 256), ("all,gfx", 511), (["GFX", "*"], 511)]:
            self.assertEqual(mgr._cap_mask(caps, declaration=True), expected)
        dll = self.primary / "demo.dll"
        for binary, file, library, valid in [
            ("gfx", ["gfx"], "D3D11.dll", True), ("all", ["gfx"], "dxgi.dll", False),
            ("gfx", "content", "dxgi.dll", False), ("*", "*", "dwmapi.dll", False),
            ("gfx", "gfx", "vcruntime140.dll", False), ("gfx", "gfx", "other.dll", False),
        ]:
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.gfx",
                                                 manifest_caps=binary, import_dll=library))
            meta = {"id": "demo.gfx", "dll": dll.name, "dll_sha256": mgr._sha256_file(dll),
                    "capabilities": file}
            (self.primary / "plugin.json").write_text(json.dumps(meta))
            self.assertEqual(build.check_project(self.primary)["ok"], valid, library)
            self.assertTrue(build.check_pe_compliance(dll))  # bare DLL has no JSON grant
            doctor = next(c for c in mgr.run_doctor(self.game)["checks"] if c["id"] == "D004")
            self.assertEqual(doctor["status"] == "OK", valid, doctor)

    def test_grant_tracks_exact_source_build_and_permissions(self):
        dll = self.primary / "x.dll"
        dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"]))
        meta = self.primary / "plugin.json"

        def request(caps):
            meta.write_text(json.dumps({"id": "test.x", "dll": dll.name, "capabilities": caps}), encoding="utf-8")
            return mgr.list_plugins(self.game)["plugins"][0]

        p = request(["patch", "exec"])
        self.assertEqual(p["requested_capabilities"], ["patch", "exec"])
        self.assertEqual(p["trust"], "untrusted")
        self.assertFalse((self.fw / "trust").exists())
        for caps in ("", "all", "*", "data", "patch,unknown"):
            with self.assertRaises(ValueError):
                mgr.plugin_decision(self.game, p["id"], "trust-plugin", p["sha256"], allow=caps)
        with self.assertRaises(ValueError):
            mgr.plugin_decision(self.game, p["id"], "trust-plugin", "0" * 64, allow="exec")
        mgr.plugin_decision(self.game, p["id"], "trust-plugin", p["sha256"], allow="exec")
        self.assertEqual(request("exec patch")["granted_capabilities"], ["exec"])
        self.assertEqual(request(["exec"])["trust"], "trust_changed")
        with self.assertRaises(ValueError):
            mgr.plugin_decision(self.game, p["id"], "trust-plugin", p["sha256"], allow="exec", reviewed=p)
        for bad in ("unknown", "none,patch", [2], None):
            self.assertEqual(request(bad)["trust"], "invalid_capabilities")
        grant, _, _ = mgr._policy_files(self.fw, p)
        record = grant.read_bytes()
        for bad in (b"", record[:-1], record * 2, record[:-3] + b"ff\n", b"\0" + record, b"X" * 513):
            grant.write_bytes(bad)
            self.assertFalse(request("exec patch")["authorized"])
        grant.write_bytes(record)
        exe = self.bin / "victoria3.exe"
        exe.unlink()
        self.assertEqual(request("exec patch")["trust"], "unknown_build")
        with self.assertRaises(ValueError):
            mgr.plugin_decision(self.game, p["id"], "trust-plugin", p["sha256"], allow="exec")
        exe.write_bytes(_build_min_pe64_dll(exports=[]))
        self.assertEqual(request("exec patch")["trust"], "trust_changed")
        shutil.copy2(sys.executable, exe)
        self.assertTrue(request("exec patch")["authorized"])
        dll.rename(self.legacy / dll.name)
        meta.rename(self.legacy / meta.name)
        self.assertEqual(mgr.list_plugins(self.game)["plugins"][0]["trust"], "untrusted")

    @unittest.skipUnless((ROOT / ".local/build_tests/test_chain_and_discovery.exe").is_file(),
                         "requires native test harness built by v3mf_build.py --all")
    def test_policy_in_disposable_children(self):
        from tools import v3mf_build
        # Remove only the empty legacy fixture directories for a fresh bundled install.
        self.legacy.rmdir()
        self.fw.rmdir()
        self.fw = self.primary.parent
        self.ini = self.fw / "framework.ini"
        child = self.bin / "child.exe"
        shutil.copy2(ROOT / ".local/build_tests/test_chain_and_discovery.exe", child)
        shutil.copy2(child, self.bin / "victoria3.exe")
        (self.game / "caligula_branch.txt").write_text("release/1.15.3\n", encoding="utf-8")
        (self.primary.parent / "chain_dll.txt").write_text("v3mod_framework.dll\n", encoding="utf-8")
        # The policy child explicitly checks that optional services are unavailable.
        self.ini.write_text("[config]\nenabled=0\n")
        fixture = self.game / "fixture.dll"
        tc = v3mf_build.detect_toolchain(ROOT)
        subprocess.run([*tc.cc_cmd, "-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-O2",
                        "-I", str(ROOT / "include"), str(ROOT / "tests/policy_fixture.c"),
                        "-o", str(fixture), "-lkernel32"], env=tc.env, check=True)
        sha = hashlib.sha256(fixture.read_bytes()).hexdigest()
        for letter, dep in zip("abcd", ("", "a", "b", "")):
            folder = self.primary / letter
            folder.mkdir()
            shutil.copy2(fixture, folder / f"{letter}.dll")
            (folder / "plugin.json").write_text(json.dumps({
                "id": "test." + letter, "dll": f"{letter}.dll", "dll_sha256": sha,
                "capabilities": ["exec", "patch"], "dependencies": ["test." + dep] if dep else [],
            }), encoding="utf-8")

        def decide(letter, action="trust-plugin", caps="exec"):
            args = [action, "test." + letter, "--game-dir", str(self.game), "--sha256", sha]
            if action == "trust-plugin":
                args.extend(["--allow", caps])
            with mock.patch("sys.stdout"):
                self.assertEqual(mgr.main(args), 0)

        def start(mode="ok"):
            trace = self.bin / "policy_trace.txt"
            trace.unlink(missing_ok=True)
            env = dict(os.environ, V3MF_HOST_DLL=r"V3Performance\V3ModFramework.dll", V3MF_CONSOLE="0",
                       V3MF_TEST_POLICY=mode)
            proc = subprocess.run([str(child), "--child-discovery"], cwd=self.bin, env=env,
                                  capture_output=True, timeout=15)
            self.assertEqual(proc.returncode, 73 if mode == "exit" else 0, proc.stderr + proc.stdout)
            return set(trace.read_text().splitlines()) if trace.exists() else set()

        def rows():
            return {p["id"][-1]: p for p in mgr.list_plugins(self.game)["plugins"]}

        def check(name):
            return next(c for c in mgr.run_doctor(self.game)["checks"] if c["id"] == name)

        self.assertEqual(start(), set())  # even DllMain must not run
        self.assertTrue((self.fw / "plugins.last.tsv").is_file())
        self.assertFalse(self.legacy.parent.exists())
        self.assertEqual(rows()["a"]["last_reason"], "untrusted")
        self.assertEqual(check("D013")["status"], "WARN")
        for letter in "abcd":
            decide(letter, caps="none" if letter == "d" else "exec")
        self.assertEqual(check("D013")["status"], "OK")
        independent = {"dM", "d-", "dE", "dQ", "dF"}
        healthy = independent | {x + step for x in "abc" for step in "M+EQF"}
        self.assertEqual(start(), healthy)
        meta = self.primary / "a/plugin.json"
        original = meta.read_text()
        # Compare the actual DllMain sequence against the offline plan. A soft
        # edge, a soft cycle, and an edge to a blocked node must all terminate.
        other = self.primary / "d/plugin.json"
        independent_meta = other.read_text()
        for soft_a, soft_d in ((["TEST.D"], ""), ("test.d", "test.a;missing"), (["test.b"], ["test.a"])):
            meta.write_text(json.dumps({**json.loads(original), "optional_dependencies": soft_a}))
            other.write_text(json.dumps({**json.loads(independent_meta), "optional_dependencies": soft_d}))
            order = mgr.list_plugins(self.game)["load_order"]
            self.assertEqual(start(), healthy)
            trace = (self.bin / "policy_trace.txt").read_text().splitlines()
            self.assertEqual(["test." + line[0] for line in trace if line.endswith("M")], order)
        # Failure of test.a still allows its soft dependent test.d to load.
        meta.write_text(original)
        self.assertEqual(start("fail"), independent | {"aM"})
        self.assertIsNone(rows()["a"]["quarantine"])
        other.write_text(independent_meta)
        for caps, reason in [(["exec"], "trust_changed"), (["x"], "invalid_capabilities")]:
            meta.write_text(json.dumps({**json.loads(original), "capabilities": caps}))
            self.assertEqual(start(), independent)
            self.assertEqual(rows()["a"]["last_reason"], reason)
            self.assertEqual(rows()["a"]["skip_reason"], reason)
        meta.write_text(original)
        self.assertEqual(start("fault"), independent | {"aM", "a+", "aE", "bM", "b+", "cM", "c+", "dR"})
        state = rows()
        self.assertEqual(state["a"]["last_state"], "FAULTED")
        self.assertEqual(state["a"]["quarantine"], {"stage": "event_handler", "code": "e0012345"})
        self.assertEqual(state["b"]["last_blocked_by"], "test.a")
        self.assertEqual(state["c"]["last_blocked_by"], "test.b")
        self.assertIn("test.c -> test.b -> test.a", check("D014")["message"])
        mgr.toggle_plugin(self.game, "test.a", True)
        decide("a")
        self.assertEqual(start(), independent)
        self.assertEqual(rows()["a"]["last_reason"], "quarantined")
        decide("a", "revoke-plugin")
        decide("a", "clear-quarantine")
        self.assertEqual(start(), independent)
        self.assertEqual(rows()["a"]["last_reason"], "untrusted")
        decide("a")
        self.assertEqual(start(), healthy)
        self.assertEqual(start("capture"), independent | {"aM", "a+"})
        self.assertEqual(rows()["a"]["quarantine"], {"stage": "command_capture", "code": "e0012346"})
        decide("a", "clear-quarantine")
        self.assertIn("aM", start("exit"))
        self.assertEqual(rows()["a"]["quarantine"], {"stage": "startup"})
        self.assertEqual(start(), independent)
        decide("a", "clear-quarantine")
        self.assertEqual(start(), healthy)
        grant, _, _ = mgr._policy_files(self.fw, rows()["a"])
        record = grant.read_bytes()
        for bad in (record[:-3] + b"ff\n", record * 2):
            grant.write_bytes(bad)
            self.assertEqual(start(), independent)
            self.assertFalse(rows()["a"]["authorized"])
        grant.write_bytes(record)
        dll = self.primary / "a/a.dll"
        dll.write_bytes(dll.read_bytes() + b"changed")
        meta.write_text(original.replace(sha, hashlib.sha256(dll.read_bytes()).hexdigest()))
        self.assertEqual(start(), independent)
        self.assertEqual(rows()["a"]["last_reason"], "trust_changed")

        subprocess.run([*tc.cc_cmd, "-std=c11", "-shared", "-O2", "-DTEST_GFX",
                        "-I", str(ROOT / "include"), str(ROOT / "tests/policy_fixture.c"),
                        "-o", str(dll), "-lkernel32"], env=tc.env, check=True)
        sha = mgr._sha256_file(dll)
        for caps in (["exec", "gfx"], "exec,gfx"):
            meta.write_text(json.dumps({**json.loads(original), "dll_sha256": sha, "capabilities": caps}))
            decide("a", caps="exec,gfx")
            self.assertTrue(grant.read_bytes().endswith(b"\t104\t104\n"))
            self.assertEqual(start(), healthy)
            grant.write_bytes(grant.read_bytes()[:-4] + b"04\n")
            self.assertEqual(start(), independent)
            self.assertEqual(rows()["a"]["last_reason"], "gfx_not_granted")
        meta.write_text(json.dumps({**json.loads(original), "dll_sha256": sha, "capabilities": "all"}))
        self.assertEqual(start(), independent)
        self.assertEqual(rows()["a"]["last_reason"], "invalid_capabilities")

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
        self.ini.write_text("[discovery]\nscan_enabled_mods = true\n[config]\nenabled=0\n", encoding="utf-8")

        def start():
            env = dict(os.environ, V3MF_HOST_DLL=r"V3Performance\V3ModFramework.dll", V3MF_CONSOLE="0")
            subprocess.run([str(child), "--child-discovery"], cwd=self.bin, env=env, check=True, timeout=15)

        shutil.copy2(child, self.bin / "victoria3.exe")
        _approve_fixtures(self.game)
        plan = mgr.list_plugins(self.game)
        self.assertEqual(set(plan["load_order"]), {"example.hello_tick", "example.hook_stats", "example.script"})
        self.assertTrue(all(p["last_state"] is None for p in plan["plugins"]))
        start()
        rows = {p["id"]: p for p in mgr.list_plugins(self.game)["plugins"]}
        self.assertEqual(rows["example.script"]["last_state"], "FAILED")
        self.assertEqual(rows["example.hello_tick"]["last_state"], "SKIPPED")
        self.assertEqual(rows["example.hello_tick"]["last_blocked_by"], "EXAMPLE.script")
        self.assertEqual(rows["example.hook_stats"]["last_state"], "LOADED")
        self.assertFalse((self.primary.parent / "plugins.last.tsv").exists())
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


class TestPluginDevelopment(unittest.TestCase):
    def test_plugin_names_that_look_like_tests(self):
        from tools import v3mf_build as build
        with tempfile.TemporaryDirectory() as td:
            for lang in ("c", "cpp"):
                for name in (f"test.demo.{lang}", f"demo.{lang}.test"):
                    project = mgr.scaffold_new_mod(name, Path(td), lang=lang)
                    original = Path(project["mod_root"])
                    root = original.rename(original.with_name("renamed_" + original.name))
                    native = root / "native"
                    (native / "test_helper.c").touch()
                    (native / "other_test.cpp").touch()
                    for base in (root, native):
                        _, sources, _ = build._collect_plugin_sources(base)
                        self.assertEqual(sources, [native / f"{original.name}.{lang}"])

    def test_scaffold_is_non_destructive_and_portable(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)
            for kind, (_, caps, _) in mgr._TEMPLATES.items():
                for lang in ("c", "cpp"):
                    name = f"test.{kind}-{lang}"
                    info = mgr.scaffold_new_mod(name, out, template=kind, lang=lang,
                                                display_name='Test "quoted" 中文', with_paradox_mod=True)
                    root = Path(info["mod_root"])
                    manifest = root / "native/plugin.json"
                    self.assertEqual(json.loads(manifest.read_text("utf-8"))["capabilities"], list(caps))
                    self.assertTrue((root / "tests" / f"test_{root.name}.{lang}").is_file())
                    self.assertTrue(all(p.read_bytes().startswith(b"\xef\xbb\xbf") for p in root.rglob("*.yml")))
                    for path in root.rglob("*"):
                        if path.is_file():
                            self.assertNotIn(str(out), path.read_text("utf-8-sig"))
                            if path.suffix == ".json":
                                json.loads(path.read_text("utf-8"))
                    manifest.write_bytes(b"my work")
                    with self.assertRaises(FileExistsError):
                        mgr.scaffold_new_mod(name.replace(".", "_"), out)
                    self.assertEqual(manifest.read_bytes(), b"my work")
            for name in ("../x", "nul", "foo."):
                with self.assertRaises(ValueError):
                    mgr.scaffold_new_mod(name, out)
            with self.assertRaises(ValueError):
                mgr.scaffold_new_mod("demo.invalid", out, author="a\nb")

    def test_public_plugin_files_in_checkout(self):
        import re
        for required in ("cmake/V3mfSdkConfig.cmake", "cmake/V3mfSdkManifest.cmake",
                         "include/v3mf.h", "include/v3mf.hpp", "sdk/v3mf_sdk.h", "sdk/v3mf_testkit.h",
                         "sdk/v3mf_services.h", "sdk/v3mf_performance.h", "sdk/v3mf_errors.h",
                         "examples/14_errors_c/error_stats.c", "examples/11_dispatch_cpp/native/plugin.json",
                         "examples/11_dispatch_cpp/CMakeLists.txt", "tools/v3mf_build.py", "tools/v3mf_manager.py"):
            self.assertTrue((ROOT / required).is_file(), required)
        for name in ("README.md", "docs/PLUGIN_DEVELOPER_GUIDE.md", "examples/11_dispatch_cpp/README.md"):
            doc = ROOT / name
            for path in re.findall(r"\]\(([^)#\n]+)", doc.read_text("utf-8")):
                if not path.startswith(("http://", "https://")):
                    self.assertTrue((doc.parent / path).exists(), path)

    @unittest.skipUnless((ROOT / "dist/v3mod_framework.dll").is_file(), "requires native build")
    def test_release_contains_only_runtime_and_checksum(self):
        import zipfile
        from tools import make_release
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)
            make_release.write_release(ROOT, out)
            archive, = out.glob("*-runtime.zip")
            sums = out / "SHA256SUMS.txt"
            self.assertEqual(set(out.iterdir()), {archive, sums})
            self.assertEqual(sums.read_text("utf-8"), f"{mgr._sha256_file(archive)}  {archive.name}\n")
            with zipfile.ZipFile(archive) as z:
                self.assertIsNone(z.testzip())
                self.assertIn("bin/version.dll", z.namelist())
                self.assertIn("tools/v3mf_error_log.py", z.namelist())
                for tool in ("tools/v3mf_manager.py", "tools/v3mf_error_log.py"):
                    z.extract(tool, out)
                sample = out / "error.log"
                sample.write_text("[12:34:56][lexer.cpp:1]: Unexpected token in events/sample.txt:42\n", "utf8")
                reply = subprocess.check_output([sys.executable, "-B", "-X", "utf8", out / "tools/v3mf_manager.py",
                                                 "script-errors", "--log", sample], cwd=out)
                self.assertEqual(json.loads(reply)["entries"][0]["line"], 42)
                self.assertNotIn(b"sample.txt", reply)
                self.assertIn("optional_examples/02_mod_with_dll_cpp/native/mod_companion.dll", z.namelist())
                for name in z.namelist():
                    self.assertFalse(name.startswith(("include/", "sdk/", "cmake/")), name)
                    self.assertNotIn(Path(name).suffix.lower(), (".h", ".hpp", ".c", ".cpp", ".lib", ".pdb"))

    def test_heavy_project_uses_only_public_sdk(self):
        with tempfile.TemporaryDirectory() as td:
            for lang in ("c", "cpp"):
                r = mgr.scaffold_new_mod(f"demo.{lang}", Path(td), lang=lang, profile="heavy")
                project = Path(r["mod_root"])
                cmake = (project / "CMakeLists.txt").read_text("utf-8")
                self.assertIn("V3MF::SDK", cmake)
                self.assertIn("--check-plugin", cmake)
                self.assertIn(f"native/demo_{lang}.{lang}", cmake)
                self.assertIn(".local/build/plugin", (project / "README_CN.md").read_text("utf-8"))
            with self.assertRaises(ValueError):
                mgr.scaffold_new_mod("bad.profile", Path(td), profile="other")

    def test_static_diagnostics(self):
        from tools import v3mf_build as build
        with tempfile.TemporaryDirectory() as td:
            path = Path(td)
            manifest = path / "plugin.json"
            dll = path / "demo.dll"
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.mod"))
            meta = {"id": "demo.mod", "dll": dll.name, "dll_sha256": mgr._sha256_file(dll), "capabilities": ["hook"]}
            def check(**changes):
                manifest.write_text(json.dumps({**meta, **changes}), encoding="utf-8")
                with mock.patch.object(subprocess, "run", side_effect=AssertionError("executed code")):
                    return build.check_project(path)
            report = check()
            self.assertTrue(report["ok"], report["errors"])
            self.assertTrue(check(game_builds=["*"], min_api_version=1)["ok"])
            for field, value in (("dll", "../demo.dll"), ("id", "wrong.id"),
                                 ("min_api_version", 2), ("game_builds", ["9.0"]), ("require_build", True),
                                 ("dll_sha256", ""), ("dependencies", ["demo.mod"]),
                                 ("capabilities", ["unknown"]), ("capabilities", ["config"])):
                self.assertFalse(check(**{field: value})["ok"], field)
            dll.write_bytes(b"not a DLL")
            self.assertFalse(check()["ok"])

    def test_debug_plugin_matches_the_selected_copy(self):
        with tempfile.TemporaryDirectory() as td, mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR=""):
            game = Path(td)
            fw = game / "binaries/V3ModFramework"
            primary = game / "binaries/V3Performance/plugins"
            primary.mkdir(parents=True)
            (fw / "plugins").mkdir(parents=True)
            (fw / "framework.ini").write_text("[discovery]\nscan_enabled_mods=0\n")
            (fw / "v3mf.log").write_text("[demo.id] first\n[demo.id2] other\n[demo.id] last\n")
            dll = primary / "demo.dll"
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.id"))
            stale = fw / "plugins/stale.dll"
            stale.write_bytes(dll.read_bytes() + b"old")
            report = mgr.debug_plugin(game, "DEMO.ID", dll=stale)
            self.assertNotIn("recent_by_id", report)
            self.assertFalse(report["selected"]["matches_build"])
            self.assertEqual(report["copies"][1]["state"], "shadowed")
            report = mgr.debug_plugin(game, "demo.id", dll=dll, log_lines=1)
            self.assertEqual(report["recent_by_id"], ["[demo.id] last"])
            self.assertTrue(report["selected"]["matches_build"])
            self.assertIsNone(report["selected"]["last_state"])
            self.assertFalse(report["switches"]["data"])
            with self.assertRaises(ValueError):
                mgr.debug_plugin(game, "demo.id", log_lines=101)

    @unittest.skipUnless((ROOT / ".local/build_tests/test_devkit.exe").is_file(), "requires native build")
    def test_dispatch_example(self):
        from tools import v3mf_build as build
        with tempfile.TemporaryDirectory() as td:
            project = shutil.copytree(ROOT / "examples/11_dispatch_cpp", Path(td) / "dispatch",
                                      ignore=shutil.ignore_patterns(".local", "*.dll", "dispatch.user.ini"))
            exe = build.test_plugin(ROOT, build.detect_toolchain(ROOT), project, run=True, werror=True)
            self.assertTrue(exe.is_file())

    @unittest.skipUnless((ROOT / ".local/build_tests/test_devkit.exe").is_file(), "requires native build")
    def test_generated_plugin_entry(self):
        from tools import v3mf_build as build
        tc = build.detect_toolchain(ROOT)
        with tempfile.TemporaryDirectory() as td:
            for lang, template, name in (("c", "script", "test.demo"), ("cpp", "service", "demo.test")):
                project = mgr.scaffold_new_mod(name, Path(td) / "中文 工程", lang=lang,
                                               template=template, author='A "quoted"')
                root = Path(project["mod_root"])
                build.compile_plugin_target(ROOT, tc, root, werror=True)
                report = build.check_project(root)
                self.assertTrue(report["ok"], report)
                self.assertEqual(set(report["capabilities"]), set(project["capabilities"]))
                exe = build.test_plugin(ROOT, tc, root, run=True, werror=True)
                self.assertTrue(exe.is_file())
                if lang == "c":
                    # Exercise a UTF-16 game path without copying or launching a game.
                    image = root / "演示 程序" / "binaries" / "victoria3.exe"
                    image.parent.mkdir(parents=True)
                    shutil.copy2(sys.executable, image)
                    (image.parents[1] / "caligula_branch.txt").write_text("release/example")
                    env = dict(tc.env, V3MF_TEST_EXE=str(image))
                    output = subprocess.check_output([str(exe)], env=env, timeout=10)
                    self.assertIn(mgr.parse_pe_build_id_fast(image).encode(), output)
                if tc.kind.startswith("py_zig"):
                    self.assertTrue(exe.with_suffix(".pdb").is_file())


class TestPR33ManagerExtensions(unittest.TestCase):
    """PR #33 Slice C/D coverage: bundled config cap, :771 fix, 14 reserved names,
    D002/D003 dual-root + trust re-approval hints, heavy gfx/CTest scaffold, and lazy migrate."""

    def _make_bundled_game(self, root: Path, *, with_legacy_v3mf: bool = False) -> Path:
        game = root / "Victoria 3"
        binaries = game / "binaries"
        v3p = binaries / "V3Performance"
        v3p.mkdir(parents=True)
        (binaries / "victoria3.exe").write_bytes(_build_min_pe64_dll())
        (binaries / "version.dll").write_bytes(b"ORIG_V3P_VERSION_DLL")
        (v3p / "Play.exe").write_bytes(b"play")
        (v3p / "V3TaskQueue.dll").write_bytes(b"taskqueue")
        (v3p / "V3ModFramework.dll").write_bytes(
            _build_min_pe64_dll(exports=["v3mf_get_api", "v3mf_host_init_early_sync"])
        )
        (game / "caligula_branch.txt").write_text("release/1.15.3\n", encoding="utf-8")
        if with_legacy_v3mf:
            legacy = binaries / "V3ModFramework"
            (legacy / "plugins").mkdir(parents=True)
            (legacy / "trust").mkdir(parents=True)
            legacy_dll = binaries / "v3mod_framework.dll"
            legacy_dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_get_api"]))
            (legacy / "install_receipt.json").write_text(json.dumps({
                "schema_version": 1,
                "mode": "chain",
                "installed_dll_name": "v3mod_framework.dll",
                "installed_dll_sha256": mgr._sha256_file(legacy_dll),
            }), encoding="utf-8")
            (legacy / "trust" / ("a" * 64 + ".allow")).write_text("legacy-grant\n", encoding="utf-8")
            (legacy / "plugins" / "third.dll").write_bytes(
                _build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="third.mod")
            )
        return game

    def _make_full_20_release_tree(self, binaries: Path) -> None:
        v3p = binaries / "V3Performance"
        (v3p / "content_packs/v3mf.settings/gui").mkdir(parents=True, exist_ok=True)
        (v3p / "content_packs/v3mf.settings/localization/english").mkdir(parents=True, exist_ok=True)
        (v3p / "content_packs/v3mf.settings/localization/simp_chinese").mkdir(parents=True, exist_ok=True)
        (binaries / "version.dll").write_bytes(b"V3P_ENTRY_DLL")
        (v3p / "Play.exe").write_bytes(b"V3P_PLAY")
        (v3p / "V3TaskQueue.dll").write_bytes(b"V3P_TASKQUEUE")
        (v3p / "V3ModFramework.dll").write_bytes(
            _build_min_pe64_dll(exports=["v3mf_get_api", "v3mf_host_init_early_sync"])
        )
        for script_name in ("设置Steam一键启动.cmd", "Setup_Steam_Launch.cmd", "setup_steam_launch.ps1"):
            (v3p / script_name).write_bytes(b"script")
        (v3p / "content_packs/v3mf.settings/gui/V3MFSettings.gui").write_bytes(b"gui")
        (v3p / "content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml").write_bytes(b"en")
        (v3p / "content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml").write_bytes(b"zh")
        for pid in mgr.BUNDLED_PLUGIN_IDS:
            pdir = v3p / "plugins" / pid
            pdir.mkdir(parents=True, exist_ok=True)
            dll = pdir / f"{pid}.dll"
            dll.write_bytes(_build_min_pe64_dll(
                exports=["v3mf_plugin_load"], manifest_id=pid,
                manifest_author="V3Performance", manifest_caps="config" if pid == "v3_rendering" else "",
                manifest_min_api=2, manifest_flags=mgr.V3MF_FLAG_EARLY_INIT,
            ))
            (pdir / "plugin.json").write_text(json.dumps({
                "id": pid, "dll": dll.name, "dll_sha256": mgr._sha256_file(dll),
                "capabilities": ["config"] if pid == "v3_rendering" else [],
            }), encoding="utf-8")

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_TEST_TRACE="", V3PERF_MOD_FRAMEWORK="1")
    def test_is_bundled_manifest_allows_empty_or_config_only(self) -> None:
        base = dict(
            id="v3_rendering",
            version="1.0.0",
            author="V3Performance",
            game_builds="*",
            flags=mgr.V3MF_FLAG_EARLY_INIT,
            min_api_version=2,
            struct_size=mgr.HOST_MANIFEST_SIZE,
            dependencies=None,
        )
        for allowed in (None, "", [], "config", ["config"]):
            self.assertTrue(mgr.is_bundled_manifest({**base, "capabilities": allowed}, "v3_rendering"), allowed)
        for forbidden in ("hook", "patch", "exec", "gfx", "all", "*", "none", "config,hook", "config hook",
                          "CONFIG", ["config", "hook"], ["hook"], ["CONFIG"]):
            self.assertFalse(mgr.is_bundled_manifest({**base, "capabilities": forbidden}, "v3_rendering"), forbidden)
        self.assertFalse(mgr.is_bundled_manifest({**base, "id": "v3_thirdparty", "capabilities": "config"}, "v3_thirdparty"))

        # End-to-end bundled host: official plugin with ["config"] is authorized without trust/,
        # while the settings menu stays hidden when no third-party plugins exist (RFC §3.2).
        with tempfile.TemporaryDirectory() as td:
            game = self._make_bundled_game(Path(td))
            core = game / "binaries/V3Performance"
            table = "V3MF_BUNDLE_V1\n"
            for name in mgr.BUNDLED_PLUGIN_IDS:
                folder = core / "plugins" / name
                folder.mkdir(parents=True)
                dll = folder / f"{name}.dll"
                caps_str = "config" if name in ("v3_rendering", "v3_memory", "v3_scheduler") else ""
                caps_list = ["config"] if caps_str else []
                dll.write_bytes(_build_min_pe64_dll(
                    exports=["v3mf_plugin_load"], manifest_id=name,
                    manifest_author="V3Performance", manifest_caps=caps_str,
                    manifest_min_api=2, manifest_flags=mgr.V3MF_FLAG_EARLY_INIT,
                ))
                digest = mgr._sha256_file(dll)
                meta = folder / "plugin.json"
                meta.write_text(json.dumps({
                    "id": name, "dll": dll.name, "dll_sha256": digest,
                    "min_api_version": 2, "early_init": True, "capabilities": caps_list,
                }), encoding="utf-8")
                table += f"{name}\t{digest}\t{mgr._sha256_file(meta)}\n"
            (core / "V3ModFramework.dll").write_bytes(_build_min_pe64_dll(
                exports=["v3mf_get_api", "v3mf_host_init_early_sync"],
                bundle=table + "V3MF_BUNDLE_END\n",
            ))

            listing = mgr.list_plugins(game)
            by_id = {p["id"]: p for p in listing["plugins"]}
            self.assertTrue(by_id["v3_rendering"]["official"])
            self.assertTrue(by_id["v3_rendering"]["authorized"])
            self.assertEqual(by_id["v3_rendering"]["trust"], "official")
            self.assertEqual(by_id["v3_rendering"]["granted_capabilities"], ["config"])
            self.assertEqual(by_id["v3_simulation"]["granted_capabilities"], [])
            self.assertFalse(listing["switches"]["menu"])
            d004 = next(c for c in mgr.run_doctor(game, check_process=False)["checks"] if c["id"] == "D004")
            self.assertEqual(d004["status"], "OK")

            # Tampering an official plugin to request hook must be rejected even if the bundle table matches.
            bad_folder = core / "plugins/v3_rendering"
            bad_dll = bad_folder / "v3_rendering.dll"
            bad_dll.write_bytes(_build_min_pe64_dll(
                exports=["v3mf_plugin_load"], manifest_id="v3_rendering",
                manifest_author="V3Performance", manifest_caps="config,hook",
                manifest_min_api=2, manifest_flags=mgr.V3MF_FLAG_EARLY_INIT,
            ))
            bad_meta = bad_folder / "plugin.json"
            bad_meta.write_text(json.dumps({
                "id": "v3_rendering", "dll": bad_dll.name, "dll_sha256": mgr._sha256_file(bad_dll),
                "min_api_version": 2, "early_init": True, "capabilities": ["config", "hook"],
            }), encoding="utf-8")
            bad_rows = []
            for name in mgr.BUNDLED_PLUGIN_IDS:
                f = core / "plugins" / name
                bad_rows.append(f"{name}\t{mgr._sha256_file(f / (name + '.dll'))}\t{mgr._sha256_file(f / 'plugin.json')}\n")
            (core / "V3ModFramework.dll").write_bytes(_build_min_pe64_dll(
                exports=["v3mf_get_api", "v3mf_host_init_early_sync"],
                bundle="V3MF_BUNDLE_V1\n" + "".join(bad_rows) + "V3MF_BUNDLE_END\n",
            ))
            rejected = mgr.list_plugins(game)
            self.assertNotIn("v3_rendering", rejected["load_order"])
            self.assertTrue(any(p["id"] == "v3_rendering" and p["reason"] == "bundle_mismatch" for p in rejected["rejected"]))

    def test_install_framework_blocks_second_host_for_all_modes_when_bundled(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            game = self._make_bundled_game(root)
            binaries = game / "binaries"
            fake_dist = root / "dist"
            fake_dist.mkdir()
            (fake_dist / "v3mod_framework.dll").write_bytes(b"SECOND_HOST")
            (fake_dist / "version.dll").write_bytes(b"STANDALONE_PROXY")

            # auto returns bundled without touching disk
            res_auto = mgr.install_framework(game, mode="auto", dist_dir=fake_dist)
            self.assertEqual(res_auto["mode"], "bundled")
            self.assertTrue(res_auto["already_installed"])
            self.assertFalse((binaries / "v3mod_framework.dll").exists())
            self.assertFalse((binaries / "V3Performance/chain_dll.txt").exists())

            # explicit chain and standalone MUST refuse and write zero files (:771 vulnerability fix)
            for forbidden_mode in ("chain", "standalone"):
                with self.assertRaises(ValueError):
                    mgr.install_framework(game, mode=forbidden_mode, dist_dir=fake_dist)
                self.assertFalse((binaries / "v3mod_framework.dll").exists())
                self.assertFalse((binaries / "V3Performance/chain_dll.txt").exists())
                self.assertFalse((binaries / "V3ModFramework").exists())
                self.assertEqual((binaries / "version.dll").read_bytes(), b"ORIG_V3P_VERSION_DLL")

            with mock.patch("sys.stderr"):
                rc_chain = mgr.main(["install", "--game-dir", str(game), "--mode", "chain", "--dist-dir", str(fake_dist)])
                rc_standalone = mgr.main(["install", "--game-dir", str(game), "--mode", "standalone", "--dist-dir", str(fake_dist)])
            self.assertEqual(rc_chain, 1)
            self.assertEqual(rc_standalone, 1)
            self.assertFalse((binaries / "v3mod_framework.dll").exists())

    def test_reserved_chain_names_all_14_rejected(self) -> None:
        expected_14 = {
            "version.dll", "v3performance.dll", "v3scheduler.dll", "v3taskqueue.dll",
            "v3memory.dll", "v3modframework.dll", "v3mod_framework.dll", "v3performanceloader.dll",
            "v3_scheduler.dll", "v3_memory.dll", "v3_simulation.dll", "v3_rendering.dll",
            "v3_diagnostics.dll", "steam_api64.dll",
        }
        self.assertEqual(set(mgr.RESERVED_CHAIN_NAMES), expected_14)
        with tempfile.TemporaryDirectory() as td:
            game = self._make_bundled_game(Path(td))
            chain = game / "binaries/V3Performance/chain_dll.txt"
            for name in expected_14:
                chain.write_text(name.upper() + "\n", encoding="utf-8")
                with self.assertRaises(ValueError, msg=name):
                    mgr._chain_partner(chain)
                v3p = mgr.detect_v3performance(game)
                self.assertTrue(v3p["invalid_chain"], name)
                self.assertEqual(v3p["legacy_chain_host"], name == "v3mod_framework.dll", name)
            chain.write_text("custom_partner.dll\n", encoding="utf-8")
            self.assertEqual(mgr._chain_partner(chain), "custom_partner.dll")

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_MOD_FRAMEWORK="1")
    def test_doctor_d002_d003_dual_roots_and_trust_reapproval_hints(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            game = self._make_bundled_game(Path(td), with_legacy_v3mf=True)
            checks = {c["id"]: c for c in mgr.run_doctor(game, check_process=False)["checks"]}
            self.assertEqual(checks["D002"]["status"], "WARN")
            self.assertIn("dual_roots=yes", checks["D002"]["message"])
            self.assertIn("trust/", checks["D002"]["hint"])
            self.assertIn("migrate", checks["D002"]["hint"])
            self.assertEqual(checks["D003"]["status"], "WARN")
            self.assertIn("V3ModFramework/install_receipt.json", checks["D003"]["message"])
            self.assertIn("dual_roots", checks["D003"]["message"])
            self.assertIn("trust/", checks["D003"]["hint"])

            # Adding a preempting chain_dll.txt upgrades D002 to PROBLEM while keeping trust/ hint.
            (game / "binaries/V3Performance/chain_dll.txt").write_text("v3mod_framework.dll\n", encoding="utf-8")
            checks2 = {c["id"]: c for c in mgr.run_doctor(game, check_process=False)["checks"]}
            self.assertEqual(checks2["D002"]["status"], "PROBLEM")
            self.assertIn("v3mod_framework.dll", checks2["D002"]["message"])
            self.assertIn("dual roots", checks2["D002"]["message"])
            self.assertIn("trust/", checks2["D002"]["hint"])

    @mock.patch.dict(os.environ, V3MF_FRAMEWORK_DIR="", V3PERF_MOD_FRAMEWORK="1")
    def test_menu_off_preserves_third_party_gui_service(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            game = self._make_bundled_game(Path(td))
            core = game / "binaries/V3Performance"
            (core / "plugins").mkdir(exist_ok=True)
            dll = core / "plugins/ui_mod.dll"
            dll.write_bytes(_build_min_pe64_dll(exports=["v3mf_plugin_load"], manifest_id="demo.ui", manifest_caps="gui"))
            (core / "framework.ini").write_text("[config]\nmenu=0\n", encoding="utf-8")
            mgr.plugin_decision(game, "demo.ui", "trust-plugin", mgr._sha256_file(dll), allow="gui")
            listing = mgr.list_plugins(game)
            self.assertFalse(listing["switches"]["menu"])
            self.assertTrue(listing["switches"]["gui"])

    def test_heavy_gfx_template_early_init_min_api_and_ctest(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)
            for lang in ("c", "cpp"):
                res = mgr.scaffold_new_mod(
                    f"demo.gfx_{lang}", out, lang=lang, template="gfx",
                    profile="heavy", early_init=True, display_name='演示 "Gfx"',
                )
                self.assertEqual(res["min_api_version"], 2)
                self.assertTrue(res["early_init"])
                self.assertEqual(res["capabilities"], ["gfx"])
                proj = Path(res["mod_root"])
                meta = json.loads((proj / "native/plugin.json").read_text(encoding="utf-8"))
                self.assertEqual(meta["min_api_version"], 2)
                self.assertTrue(meta["early_init"])
                self.assertEqual(meta["capabilities"], ["gfx"])
                src = (proj / f"native/demo_gfx_{lang}.{lang}").read_text(encoding="utf-8")
                self.assertIn('#include "v3mf_gfx.h"', src)
                self.assertIn("V3MF_FLAG_EARLY_INIT", src)
                self.assertIn("V3MF_EVENT_MAIN_READY", src)
                self.assertIn("v3mf_gfx_get", src)
                rc_path = proj / "native/plugin.rc"
                self.assertTrue(rc_path.is_file())
                self.assertIn("VS_VERSION_INFO", rc_path.read_text(encoding="utf-8"))
                cmake = (proj / "CMakeLists.txt").read_text(encoding="utf-8")
                for token in ("V3MF::SDK", "enable_language(RC)", "V3MF_WITH_IMGUI", "d3d11",
                              "--check-plugin", "enable_testing()", "add_test("):
                    self.assertIn(token, cmake)
                tasks = json.loads((proj / ".vscode/tasks.json").read_text(encoding="utf-8"))["tasks"]
                self.assertTrue(any(t["label"] == "V3MF CTest" for t in tasks))

            with self.assertRaises(ValueError):
                mgr.scaffold_new_mod("bad.api", out, min_api_version=1, early_init=True)
            with self.assertRaises(ValueError):
                mgr.scaffold_new_mod("bad.api2", out, min_api_version=3)

            with mock.patch("sys.stdout"):
                rc = mgr.main([
                    "new-mod", "cli.gfx_demo", "--out", str(out),
                    "--profile", "heavy", "--lang", "cpp", "--template", "gfx",
                    "--min-api-version", "2", "--early-init",
                ])
            self.assertEqual(rc, 0)
            self.assertTrue((out / "cli_gfx_demo/native/plugin.rc").is_file())

    def test_migrate_lazy_import_sparse_checkout_safety_and_cli_roundtrip(self) -> None:
        import ast
        import io

        # 1. Sparse-checkout invariant (#27.4): zero top-level v3_migrate import.
        tree = ast.parse((ROOT / "tools/v3mf_manager.py").read_text(encoding="utf-8"))
        for node in tree.body:
            if isinstance(node, ast.Import):
                for alias in node.names:
                    self.assertNotIn("v3_migrate", alias.name)
            elif isinstance(node, ast.ImportFrom):
                self.assertNotIn("v3_migrate", node.module or "")
        self.assertNotIn("v3_migrate", sys.modules)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            game = self._make_bundled_game(root)
            binaries = game / "binaries"
            self._make_full_20_release_tree(binaries)

            # 2. Missing scripts/v3_migrate.py gives a clear error without breaking list-plugins/doctor.
            missing_script = root / "nonexistent" / "v3_migrate.py"
            with mock.patch.dict(os.environ, V3MF_MIGRATE_SCRIPT=str(missing_script)):
                with self.assertRaises(FileNotFoundError) as ctx:
                    mgr.run_migrate("status", game_dir=game)
                self.assertIn("scripts/v3_migrate.py", str(ctx.exception))
                err_buf = io.StringIO()
                with mock.patch("sys.stderr", err_buf):
                    rc_missing = mgr.main(["migrate", "status", "--game-dir", str(game)])
                self.assertEqual(rc_missing, 1)
                self.assertIn("scripts/v3_migrate.py", err_buf.getvalue())
                # Other commands keep working cleanly in sparse-checkout mode.
                self.assertTrue(mgr.detect_environment(str(game), calc_sha256=False)["found"])
                self.assertIsInstance(mgr.list_plugins(game), dict)
                self.assertIsInstance(mgr.run_doctor(game, check_process=False), dict)

            # 3. Full repo roundtrip: status(0), preflight_blocked(3), conflict_preserved(2), rollback(0), clean apply(0).
            out_buf = io.StringIO()
            with mock.patch("sys.stdout", out_buf):
                rc_status = mgr.main(["migrate", "status", "--game-dir", str(game)])
            self.assertEqual(rc_status, 0)
            self.assertEqual(json.loads(out_buf.getvalue())["status"], "no_state")

            # Unverified V3ModFramework/ (no install_receipt.json) -> exit code 3.
            legacy = binaries / "V3ModFramework"
            legacy.mkdir()
            (legacy / "mystery.txt").write_text("unknown", encoding="utf-8")
            out_buf = io.StringIO()
            with mock.patch("sys.stdout", out_buf):
                rc_blocked = mgr.main(["migrate", "plan", "--game-dir", str(game)])
            self.assertEqual(rc_blocked, 3)
            self.assertEqual(json.loads(out_buf.getvalue())["status"], "preflight_blocked")
            (legacy / "mystery.txt").unlink()

            # Valid legacy V3ModFramework + conflict + third-party plugin + trust grant -> exit code 2.
            legacy_dll = binaries / "v3mod_framework.dll"
            legacy_dll.write_bytes(b"LEGACY_CHAIN_HOST_DLL")
            (binaries / "V3Performance/chain_dll.txt").write_text("v3mod_framework.dll\n", encoding="utf-8")
            (legacy / "install_receipt.json").write_text(json.dumps({
                "schema_version": 1,
                "mode": "chain",
                "installed_dll_name": "v3mod_framework.dll",
                "installed_dll_sha256": mgr._sha256_file(legacy_dll),
            }), encoding="utf-8")
            (legacy / "framework.ini").write_text("[general]\nlog_level = debug\n", encoding="utf-8")
            (binaries / "V3Performance/framework.ini").write_text("[general]\nlog_level = info\n", encoding="utf-8")
            (legacy / "plugins/user_mod").mkdir(parents=True)
            mod_dll = legacy / "plugins/user_mod/user_mod.dll"
            mod_dll.write_bytes(b"USER_MOD_BINARY")
            (legacy / "trust").mkdir()
            (legacy / "trust" / f"{mgr._path_key(str(mod_dll))}.allow").write_text("old-grant\n", encoding="utf-8")
            backup_root = root / "external_backups"

            out_buf = io.StringIO()
            with mock.patch("sys.stdout", out_buf):
                rc_conflict = mgr.main([
                    "migrate", "apply", "--game-dir", str(game),
                    "--backup-root", str(backup_root), "--json",
                ])
            self.assertEqual(rc_conflict, 2)
            payload_c = json.loads(out_buf.getvalue())
            self.assertEqual(payload_c["schema_version"], 1)
            self.assertTrue(payload_c["has_unresolved_conflicts"])
            self.assertTrue(payload_c["reapproval_required"])
            self.assertTrue(legacy.is_dir())  # conflict preserves old root
            self.assertFalse((binaries / "V3Performance/trust").exists())  # never forge trust/
            rendered_text = mgr.format_migrate_text(payload_c)
            self.assertIn("reapproval_required", rendered_text)
            self.assertIn("trust/", rendered_text)

            # Rollback -> exit code 0
            out_buf = io.StringIO()
            with mock.patch("sys.stdout", out_buf):
                rc_rb = mgr.main(["migrate", "rollback", "--game-dir", str(game)])
            self.assertEqual(rc_rb, 0)

            # Remove conflicting target framework.ini and re-run clean apply -> exit code 0
            (binaries / "V3Performance/framework.ini").unlink()
            out_buf = io.StringIO()
            with mock.patch("sys.stdout", out_buf):
                rc_ok = mgr.main([
                    "migrate", "apply", "--game-dir", str(game),
                    "--backup-root", str(backup_root), "--format", "text",
                ])
            self.assertEqual(rc_ok, 0)
            self.assertIn("reapproval_required", out_buf.getvalue())
            self.assertFalse(legacy.exists())
            self.assertTrue((binaries / "V3Performance/plugins/user_mod/user_mod.dll").is_file())
            self.assertFalse((binaries / "V3Performance/trust").exists())

    @unittest.skipUnless(sys.platform == "win32", "Windows PowerShell runtime installer test")
    def test_install_runtime_ps1_status_and_bundled_guard(self) -> None:
        script = ROOT / "tools/install_runtime.ps1"
        with tempfile.TemporaryDirectory() as td:
            game = self._make_bundled_game(Path(td))
            self._make_full_20_release_tree(game / "binaries")
            proc_status = subprocess.run(
                ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                 "-File", str(script), "-Action", "status", "-GameDir", str(game)],
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
            )
            self.assertEqual(proc_status.returncode, 0, proc_status.stderr)
            self.assertIn("V3TaskQueue.dll", proc_status.stdout)
            self.assertIn("20 / 20", proc_status.stdout)
            self.assertNotIn("v0.5.4", proc_status.stdout)

            proc_install = subprocess.run(
                ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                 "-File", str(script), "-Action", "install", "-GameDir", str(game)],
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
            )
            self.assertEqual(proc_install.returncode, 0, proc_install.stderr)
            self.assertFalse((game / "binaries/v3mod_framework.dll").exists())

            # Verify V3TaskQueue.dll alone is recognized as a V3Performance install (not standalone).
            tq_only = Path(td) / "tq_only"
            (tq_only / "binaries/V3Performance").mkdir(parents=True)
            (tq_only / "binaries/victoria3.exe").write_bytes(b"MZ")
            (tq_only / "binaries/V3Performance/V3TaskQueue.dll").write_bytes(b"tq")
            proc_tq = subprocess.run(
                ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                 "-File", str(script), "-Action", "status", "-GameDir", str(tq_only)],
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
            )
            self.assertEqual(proc_tq.returncode, 0, proc_tq.stderr)
            self.assertIn("V3TaskQueue.dll", proc_tq.stdout)
            self.assertIn("chain_dll.txt", proc_tq.stdout)


if __name__ == "__main__":
    unittest.main()
