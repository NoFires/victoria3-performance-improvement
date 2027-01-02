"""Exercise the generated release table with isolated, locally compiled fixtures."""
import ctypes
import os
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools import v3mf_build as build, v3mf_manager as mgr


@unittest.skipUnless(os.name == "nt", "Win64 DLL fixtures")
class TestBundledPlugins(unittest.TestCase):
    def test_release_identity(self):
        tc = build.detect_toolchain(ROOT)
        with TemporaryDirectory() as tmp:
            binaries = Path(tmp)
            core = binaries / "V3Performance"
            plugins = core / "plugins"
            fixture = ROOT / "tests/fixture_bundled.c"
            host = core / "V3ModFramework.dll"

            def compile_fixture(out, flags, *extra):
                cmd = build._plugin_command(ROOT, tc, [fixture, *extra], out, debug=False, werror=True)
                build._run_compiler(cmd + flags, tc.env, out.name)

            for name in mgr.BUNDLED_PLUGIN_IDS:
                directory = plugins / name
                directory.mkdir(parents=True)
                compile_fixture(directory / (name + ".dll"), [f'-DFIXTURE_ID="{name}"'])
            build._prepare_bundled_plugins(plugins, binaries)
            for name in mgr.BUNDLED_PLUGIN_IDS:
                report = build.check_project(plugins / name)
                self.assertTrue(report["ok"], report)
                self.assertTrue(report["early_init"])
                self.assertEqual(report["capabilities"], [])

            for embed in (True, False):
                flags = ["-DV3MF_EMBED_BUNDLE=1", "-I", tmp] if embed else []
                compile_fixture(host, flags, ROOT / "src/pe_inspect.c")
                table = build.inspect_pe(host)["bundle"]
                self.assertEqual(bool(table), embed)
                selected, _, rejected = mgr._select_plugins([("primary", plugins)], [], plugins, table)
                self.assertFalse(rejected)
                self.assertCountEqual([p["id"] for p in selected], mgr.BUNDLED_PLUGIN_IDS)
                self.assertTrue(all(p["official"] == embed for p in selected))
                module = ctypes.CDLL(str(host))
                try:
                    check = module.check_bundle
                    check.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_char_p]
                    for name in mgr.BUNDLED_PLUGIN_IDS:
                        dll = plugins / name / (name + ".dll")
                        meta = dll.with_name("plugin.json")
                        digest = build._sha256_file(meta).encode()
                        if embed:
                            self.assertEqual(table[name], (build._sha256_file(dll), digest.decode()))
                        self.assertEqual(check(tmp + "\\", str(dll), digest), embed)
                    raw = meta.read_bytes()
                    meta.write_bytes(raw + b" ")
                    self.assertEqual(check(tmp + "\\", str(dll), build._sha256_file(meta).encode()), 0)
                    if embed:
                        _, _, rejected = mgr._select_plugins([("primary", plugins)], [], plugins, table)
                        self.assertEqual([(p["id"], p["reason"]) for p in rejected], [(name, "bundle_mismatch")])
                    meta.write_bytes(raw)
                    copy = binaries / dll.name
                    shutil.copyfile(dll, copy)
                    self.assertEqual(check(tmp + "\\", str(copy), digest), 0)
                    original = dll.read_bytes()
                    dll.write_bytes(original + b"changed")
                    self.assertEqual(check(tmp + "\\", str(dll), digest), 0)
                    dll.write_bytes(original)
                finally:
                    ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(module._handle))
            shutil.copyfile(plugins / "v3_memory/v3_memory.dll", dll)
            with self.assertRaises(ValueError):
                build._prepare_bundled_plugins(plugins, binaries)


if __name__ == "__main__":
    unittest.main()
