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

import json
from pathlib import Path
import shutil
import sqlite3
import sys
import tempfile
import unittest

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

    def test_list_plugins_toggle_and_scaffold(self) -> None:
        with tempfile.TemporaryDirectory(prefix="v3mf_pl_") as td:
            game_dir = Path(td) / "Victoria 3"
            plugins_dir = game_dir / "binaries" / "V3ModFramework" / "plugins" / "hello"
            plugins_dir.mkdir(parents=True)
            shutil.copy2(ROOT / "examples" / "01_hello_tick_c" / "hello_tick.dll", plugins_dir / "hello_tick.dll")
            shutil.copy2(ROOT / "examples" / "01_hello_tick_c" / "plugin.json", plugins_dir / "plugin.json")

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
            yml_files = list(Path(scaf["mod_root"]).rglob("*.yml"))
            self.assertTrue(yml_files)
            self.assertTrue(yml_files[0].read_bytes().startswith(b"\xef\xbb\xbf"))


if __name__ == "__main__":
    unittest.main()
