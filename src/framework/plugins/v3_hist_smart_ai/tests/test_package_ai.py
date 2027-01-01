# SPDX-License-Identifier: MIT
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from zipfile import ZipFile

PLUGIN = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PLUGIN / "tools"))
import package_ai


def pe(exports, machine=0x8664):
    """One synthetic section for the framework's offline PE reader. Never loaded."""
    data = bytearray(4096)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    struct.pack_into("<4sHH12xHHH", data, 0x80, b"PE\0\0", machine, 1, 240, 0x2022, 0x20B)
    struct.pack_into("<III", data, 0x98 + 108, 1, 0x200, 40)
    struct.pack_into("<4I", data, 0x98 + 240 + 8, 3584, 0x200, 3584, 0x200)
    struct.pack_into("<I4xI", data, 0x200 + 24, len(exports), 0x240)
    offset = 0x300
    for i, name in enumerate(exports):
        struct.pack_into("<I", data, 0x240 + 4 * i, offset)
        raw = name.encode("ascii") + b"\0"
        data[offset:offset + len(raw)] = raw
        offset += len(raw)
    return data


class TestPackage(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.fw = Path(tmp.name)
        self.native = self.fw / "plugins/v3_hist_smart_ai/native"
        (self.native / "weights").mkdir(parents=True)
        (self.fw / "dist").mkdir()
        self.host = self.fw / "dist/version.dll"
        build = package_ai.v3mf_build
        self.host.write_bytes(pe(build.HOST_REQUIRED_EXPORTS + build.VERSION_DLL_EXPORTS))
        self.dll = self.native / "v3_hist_smart_ai.dll"
        self.exports = ("v3mf_plugin_manifest", "v3mf_plugin_load", "v3ai_eval_candidate")
        self.dll.write_bytes(pe(self.exports))
        self.manifest = self.native / "plugin.json"
        metadata = json.loads((PLUGIN / "native/plugin.json").read_text(encoding="utf-8-sig"))
        metadata.update(version="9.8.7", dll_sha256="0" * 64)
        self.manifest.write_text(json.dumps(metadata), encoding="utf-8")
        for name in ("LICENSE", "third_party/minhook/LICENSE.txt", "plugins/v3_hist_smart_ai/INSTALL.md",
                     "plugins/v3_hist_smart_ai/native/v3_hist_smart_ai.ini",
                     "plugins/v3_hist_smart_ai/native/weights/v3ai_model.bin"):
            (self.fw / name).parent.mkdir(parents=True, exist_ok=True)
            (self.fw / name).write_bytes((PLUGIN.parents[1] / name).read_bytes())
        (self.native / "stray.dll").write_bytes(b"exclude")

    def test_contents(self):
        original = self.manifest.read_bytes()
        paths = package_ai.package(self.fw)
        self.assertEqual(original, self.manifest.read_bytes())
        self.assertEqual([p.name for p in paths], [
            f"v3_hist_smart_ai-v9.8.7-win64-{kind}.zip" for kind in ("plugin", "standalone")])
        prefix = "binaries/V3ModFramework/plugins/v3_hist_smart_ai/"
        files = {"INSTALL.md", "LICENSE", "third_party/minhook/LICENSE.txt",
                 prefix + "v3_hist_smart_ai.dll", prefix + "plugin.json",
                 prefix + "v3_hist_smart_ai.ini", prefix + "weights/v3ai_model.bin"}
        for index, path in enumerate(paths):
            with ZipFile(path) as archive:
                if index:
                    files.update(("binaries/version.dll", "binaries/V3ModFramework/framework.ini"))
                    self.assertEqual(archive.read("binaries/version.dll"), self.host.read_bytes())
                    self.assertIn(b"[discovery]\nscan_enabled_mods=0", archive.read("binaries/V3ModFramework/framework.ini"))
                self.assertCountEqual(archive.namelist(), files)
                self.assertIsNone(archive.testzip())
                for name in ("v3_hist_smart_ai.dll", "v3_hist_smart_ai.ini", "weights/v3ai_model.bin"):
                    self.assertEqual(archive.read(prefix + name), (self.native / name).read_bytes())
                expected = json.loads(original)
                expected["dll_sha256"] = hashlib.sha256(self.dll.read_bytes()).hexdigest()
                self.assertEqual(json.loads(archive.read(prefix + "plugin.json")), expected)

    def test_reject_wrong_arch_or_entry(self):
        for path, invalid in ((self.dll, pe(self.exports, 0xAA64)), (self.dll, pe(["v3mf_plugin_load"])),
                              (self.host, pe(package_ai.v3mf_build.VERSION_DLL_EXPORTS))):
            with self.subTest(path=path):
                original = path.read_bytes()
                path.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    package_ai.package(self.fw)
                path.write_bytes(original)
        self.assertFalse(list(self.fw.rglob("*.zip")))

    def test_reject_unexpected_paths(self):
        original = json.loads(self.manifest.read_bytes())
        for change in ({"id": "other"}, {"dll": "../other.dll"}, {"version": "../test"}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.manifest.write_text(json.dumps(original | change), encoding="utf-8")
                package_ai.package(self.fw)
        self.manifest.write_text(json.dumps(original), encoding="utf-8")
        (self.native / "v3_hist_smart_ai.ini").write_bytes(b"[general]\nweights_path=other.bin")
        with self.assertRaises(ValueError):
            package_ai.package(self.fw)
        self.assertFalse(list(self.fw.rglob("*.zip")))

    def test_corrupt_weights_preserve_previous_packages(self):
        previous = {p: p.read_bytes() for p in package_ai.package(self.fw)}
        model = self.native / "weights/v3ai_model.bin"
        original = model.read_bytes()
        for offset in (48, 70):
            data = bytearray(original)
            data[offset] ^= 1
            model.write_bytes(data)
            with self.assertRaises(ValueError):
                package_ai.package(self.fw)
            for path, expected in previous.items():
                self.assertEqual(path.read_bytes(), expected)


if __name__ == "__main__":
    unittest.main()
