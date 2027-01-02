"""Win64 integration checks for build.ps1. No game files are needed."""

import csv
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
LOCAL = ROOT / '.local'
CORE = Path('V3Performance')
PLUGIN = Path('plugins/V3PerformanceLoader.dll')
OFFICIAL = ('v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics')


@unittest.skipUnless(os.name == 'nt', 'Win64 bootstrap')
class BootstrapTest(unittest.TestCase):
    def test_layout(self):
        shared = {CORE / name for name in (
            'Play.exe', 'V3TaskQueue.dll', 'V3ModFramework.dll',
            'content_packs/v3mf.settings/gui/V3MFSettings.gui',
            'content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml',
            'content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml',
            '\u8bbe\u7f6eSteam\u4e00\u952e\u542f\u52a8.cmd',
            'Setup_Steam_Launch.cmd', 'setup_steam_launch.ps1')}
        for plugin in OFFICIAL:
            folder = CORE / 'plugins' / plugin
            shared.update((folder / f'{plugin}.dll', folder / 'plugin.json'))
        self.assertEqual(len(shared) + 1, 20)
        for folder, entry in [('dist', Path('version.dll')), ('dist-plugin', PLUGIN)]:
            root = ROOT / folder
            self.assertEqual({p.relative_to(root) for p in root.rglob('*') if p.is_file()},
                             shared | {entry})
            for name in shared:
                self.assertEqual((ROOT / 'dist' / name).read_bytes(), (root / name).read_bytes())
            launcher = (root / CORE / 'Play.exe').read_bytes()
            for notice in ('LICENSE', 'third_party/minhook/LICENSE.txt', 'src/framework/LICENSE'):
                self.assertTrue((ROOT / notice).read_bytes() in launcher, f'{folder} missing {notice}')
        entry_bytes = (ROOT / 'dist/version.dll').read_bytes()
        self.assertNotIn(b'CryptUnprotectData', entry_bytes)
        self.assertNotIn(b'GLOBALROOT', entry_bytes)

    def test_unified_timing(self):
        core = ROOT / 'dist' / CORE
        queue = (core / 'V3TaskQueue.dll').read_bytes()
        diagnostic = b'V3FlushProfile\0' in queue
        self.assertEqual(b'V3FlushDiagnostics\0' in queue, diagnostic)
        self.assertEqual(b'valuation,3,' in queue, diagnostic)
        self.assertNotIn('V3PERF_INVESTMENT_TIMING\0'.encode('utf-16le'), queue)
        if not diagnostic:
            return
        self.assertIn(b'mp_snapshot', queue)
        from weekly_tasks import read_week
        fixture = LOCAL / 'weekly_trace_test.exe'
        with tempfile.TemporaryDirectory(dir=LOCAL) as tmp:
            week = Path(tmp) / 'engine.csv.weekly'
            timeline = Path(tmp) / 'engine.csv.timings'
            for path, option in ((week, '--week'), (timeline, '--tasks')):
                path.write_bytes(subprocess.check_output([fixture, option], timeout=15))
            data = read_week(week, pid=17, start=24, end=1464, origin=1.0,
                             times=[i / 5 for i in range(241)], task_path=timeline)
            self.assertEqual(data['task_timing']['calls'], 480)
            peak, = data['task_timing']['tasks']
            self.assertEqual((peak['key'], peak['max_tick'], peak['max_sequence']), ('0x1af', 239, 479))
            self.assertAlmostEqual(peak['max_ms'], 3.239)

    def run_case(self, mode, active, *, env=None, age=None, consumed=False,
                 host='victoria3.exe', missing_core=False):
        with tempfile.TemporaryDirectory(dir=LOCAL, prefix='entry test ') as tmp:
            path = Path(tmp)
            layout = 'dist-plugin' if mode == 'plugin' else 'dist'
            shutil.copytree(ROOT / layout, path, dirs_exist_ok=True)
            if mode == 'both':
                (path / PLUGIN.parent).mkdir()
                shutil.copyfile(ROOT / 'dist-plugin' / PLUGIN, path / PLUGIN)
            if missing_core:
                (path / CORE / 'V3TaskQueue.dll').unlink()
            exe = path / host
            shutil.copyfile(LOCAL / 'bootstrap_test.exe', exe)
            token = path / CORE / '.launch_armed'
            if age is not None:
                token.write_bytes(f'v3perf_armed=1\nutc_sec={int(time.time()) - age}\n'.encode())
            settings = os.environ.copy()
            settings.pop('V3PERF_ACTIVE', None)
            if env is not None:
                settings['V3PERF_ACTIVE'] = env
            subprocess.run([exe, mode, 'active' if active else 'idle'], cwd=path,
                           env=settings, timeout=15, check=True)
            self.assertEqual(token.exists(), age is not None and not consumed)
            log = path / CORE / 'v3perf_error.log'
            entry = 'version_dll' if mode == 'standard' else f'{mode}_entry'
            if active:
                # The real core rejects the fixture's size. This proves activation
                # without disabling the game's build check or running any hooks.
                stage = entry if missing_core else 'v3run'
                reason = 'load_v3taskqueue_failed' if missing_core else 'size_mismatch'
                text = log.read_text(encoding='utf-8')
                self.assertEqual(text.count('stage='), 1, text)
                self.assertIn(f'stage={stage}\nreason={reason}\n', text)
            elif age is not None and age > 900 and consumed:
                text = log.read_text(encoding='utf-8')
                self.assertEqual(text.count('stage='), 1, text)
                self.assertIn(f'stage={entry}\nreason=armed_token_invalid_or_expired\n', text)
                self.assertIn('detail=expired\n', text)
                self.assertNotIn('session_active', text)
            else:
                self.assertFalse(log.exists())

    def run_services(self, absent=None, *, ini='', recording=False, third_party=False,
                     tamper=False, cmd='services'):
        with tempfile.TemporaryDirectory(dir=LOCAL, prefix='services ') as tmp:
            root = Path(tmp)
            core = shutil.copytree(ROOT / 'dist' / CORE, root / CORE)
            if ini:
                (core / 'framework.ini').write_text(ini, encoding='utf-8')
            if third_party:
                shutil.copyfile(LOCAL / 'native/hook-service/observer.dll', core / 'plugins/observer.dll')
            if tamper:
                # Still valid JSON and the same DLL hash, but not the shipped manifest.
                manifest = core / 'plugins' / absent / 'plugin.json'
                manifest.write_bytes(manifest.read_bytes() + b' ')
            exe = root / 'bootstrap_test.exe'
            shutil.copyfile(LOCAL / exe.name, exe)
            settings = dict(os.environ, V3MF_ALLOW_HOST='1', V3MF_USER_DIR=tmp,
                            V3PERF_PACE_MS='63', V3PERF_PACE_MAX_MS='100', V3PERF_MP_PACE_MS='invalid')
            for key in ('V3MF_FRAMEWORK_DIR', 'V3PERF_MOD_FRAMEWORK', 'V3PERF_TEST_TRACE'):
                settings.pop(key, None)
            if recording:
                settings['V3PERF_TEST_TRACE'] = str(root / 'test.csv')
            subprocess.run([exe, cmd, absent or 'all'], cwd=root, env=settings, timeout=15, check=True)
            with (core / 'plugins.last.tsv').open(encoding='utf-8') as stream:
                rows = {row['id']: row for row in csv.DictReader(stream, delimiter='\t')}
            disabled = set(OFFICIAL) if absent == 'none' else ({absent} if absent else set())
            for plugin in OFFICIAL:
                if plugin in disabled:
                    self.assertEqual(rows[plugin]['state'], 'SKIPPED', rows[plugin])
                    self.assertEqual(rows[plugin]['reason'], 'bundle_mismatch' if tamper else 'disabled')
                else:
                    self.assertEqual(rows[plugin]['state'], 'LOADED', rows[plugin])
            if third_party:
                self.assertEqual(rows['test.observer']['reason'], 'framework_disabled')
            self.assertFalse((root / 'V3ModFramework').exists())

    def test_bundled_services(self):
        self.run_services('v3_diagnostics')
        self.run_services(recording=True)

    def test_individual_plugin_disable(self):
        for plugin in OFFICIAL:
            with self.subTest(plugin=plugin):
                self.run_services(plugin, ini=f'[plugins]\n{plugin}=0\n', recording=True)

    def test_all_official_disabled(self):
        ini = '[plugins]\n' + ''.join(f'{plugin}=0\n' for plugin in OFFICIAL)
        self.run_services('none', ini=ini)

    def test_memory_only_boot(self):
        self.run_services(cmd='services_memory_only', recording=True)

    def test_session_reset_host_event_e2e(self):
        self.run_services('v3_diagnostics', cmd='session_reset_e2e')

    def test_third_party_disable(self):
        self.run_services(ini='[general]\nenabled=0\n[plugins]\nv3_diagnostics=1\n',
                          third_party=True)

    def test_bundled_manifest_mismatch(self):
        self.run_services('v3_memory', ini='[plugins]\nv3_diagnostics=1\n', tamper=True)

    def test_activation(self):
        for mode in ('standard', 'plugin'):
            with self.subTest(mode=mode):
                self.run_case(mode, False)
                self.run_case(mode, False, env='0', age=1)
                self.run_case(mode, False, env='1', host='dowser.exe', age=1)
                self.run_case(mode, False, age=1000, consumed=True)
                self.run_case(mode, True, age=1, consumed=True)
                self.run_case(mode, True, env='1', age=1, consumed=True)
                self.run_case(mode, True, env='1')

    def test_duplicate_entry(self):
        self.run_case('both', True, env='1')

    def test_missing_plugin_core(self):
        self.run_case('plugin', True, env='1', missing_core=True)
        self.run_case('standard', True, env='1', missing_core=True)


if __name__ == '__main__':
    unittest.main()
