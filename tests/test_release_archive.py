"""Exercise the standard release workflow's packager without a native build."""

import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import textwrap
import unittest
import zipfile


ROOT = Path(__file__).resolve().parents[1]
FRAMEWORK = 'V3Performance/V3ModFramework.dll'
PLUGINS = ('v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics')
MEMBERS = (
    'version.dll', 'V3Performance/Play.exe', 'V3Performance/V3TaskQueue.dll',
    FRAMEWORK, 'V3Performance/设置Steam一键启动.cmd',
    'V3Performance/Setup_Steam_Launch.cmd', 'V3Performance/setup_steam_launch.ps1',
    'V3Performance/content_packs/v3mf.settings/gui/V3MFSettings.gui',
    'V3Performance/content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml',
    'V3Performance/content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml',
    *(f'V3Performance/plugins/{p}/{name}' for p in PLUGINS for name in (f'{p}.dll', 'plugin.json')),
)


class ReleaseArchiveTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.dist = self.root / 'dist'
        workflow = (ROOT / '.github/workflows/release.yml').read_text(encoding='utf-8')
        source = re.search(r"(?ms)^\s*\$py = @'\n(.*?)^[ \t]*'@$", workflow)
        self.assertIsNotNone(source, 'Locate the release packaging step')
        self.script = textwrap.dedent(source[1])
        self.name = re.search(r'\$zipName = "([^"]+)"', workflow)[1].replace('$tag', 'v0.5.6')
        for name in (*MEMBERS, 'version_orig.dll', 'V3Performance/chain_dll.txt',
                     'V3Performance/framework.ini', 'V3Performance/V3Performance.dll',
                     'V3Performance/V3Scheduler.dll', 'V3Performance/V3Memory.dll',
                     'V3Performance/plugins/v3_memory/config.ini', 'V3Performance/plugins/other/plugin.json',
                     'plugins/V3PerformanceLoader.dll', 'V3Performance/plugins/extra.dll'):
            path = self.dist / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        for plugin in PLUGINS:
            directory = self.dist / 'V3Performance/plugins' / plugin
            dll = directory / f'{plugin}.dll'
            (directory / 'plugin.json').write_text(json.dumps({
                'id': plugin, 'dll': dll.name, 'dll_sha256': hashlib.sha256(dll.read_bytes()).hexdigest()
            }), encoding='utf-8')
        with (self.dist / 'V3Performance/Play.exe').open('ab') as launcher:
            for name in ('LICENSE', 'third_party/minhook/LICENSE.txt', 'src/framework/LICENSE'):
                notice = self.root / name
                notice.parent.mkdir(parents=True, exist_ok=True)
                notice.write_bytes((ROOT / name).read_bytes())
                launcher.write(notice.read_bytes())

    def package(self):
        return subprocess.run([sys.executable, '-I', '-B', '-X', 'utf8', '-', self.name],
                              input=self.script, cwd=self.root, capture_output=True, encoding='utf-8')

    def test_standard_archive_and_updater_checksums(self):
        result = self.package()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.name, 'V3Performance-v0.5.6-win64-v3-1.15.3-runtime.zip')
        self.assertEqual(len(MEMBERS), 20)
        output = self.root / 'release_out'
        self.assertFalse((output / 'V3Performance-v0.5.6-win64-v3-1.15.3.zip').exists())
        archive = output / self.name
        data = {self.name: archive.read_bytes()}
        with zipfile.ZipFile(archive) as z:
            self.assertCountEqual(z.namelist(), MEMBERS)
            for name in MEMBERS:
                data[name] = z.read(name)
                self.assertEqual(data[name], (self.dist / name).read_bytes())
        sums = (output / 'SHA256SUMS.txt').read_text(encoding='utf-8').splitlines()
        self.assertCountEqual(sums, [f'{hashlib.sha256(raw).hexdigest()}  {name}'
                                     for name, raw in data.items()])

    def test_incomplete_plugins_cannot_ship(self):
        manifest = self.dist / 'V3Performance/plugins/v3_memory/plugin.json'
        manifest.unlink()
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('plugin.json', result.stderr)
        self.assertFalse((self.root / 'release_out/SHA256SUMS.txt').exists())

    def test_stale_digest_cannot_ship(self):
        (self.dist / 'V3Performance/plugins/v3_scheduler/v3_scheduler.dll').write_bytes(b'other build')
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Invalid plugin identity or digest', result.stderr)
        self.assertFalse((self.root / 'release_out/SHA256SUMS.txt').exists())

    def test_missing_framework_cannot_ship_as_current(self):
        (self.dist / FRAMEWORK).unlink()
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('V3ModFramework.dll', result.stderr)
        self.assertFalse((self.root / 'release_out/SHA256SUMS.txt').exists())
