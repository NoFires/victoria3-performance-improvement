"""Win64 chain tests against the real unified dist/version.dll."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / '.local/chain-test'
ENTRY = ROOT / 'dist/version.dll'


@unittest.skipUnless(os.name == 'nt', 'Win64 chain')
class ChainTest(unittest.TestCase):
    def run_case(self, reason='chain_ready', *, request=None, host='victoria3.exe',
                 changed_host=False, age=None, component='one',
                 partner_name='version_orig.dll', place_partner=True,
                 config_bytes=None):
        with tempfile.TemporaryDirectory(dir=ROOT / '.local', prefix='chain test ') as tmp:
            path = Path(tmp)
            exe = path / host
            shutil.copyfile(BUILD / 'host.exe', exe)
            if changed_host:
                with exe.open('ab') as stream:
                    stream.write(b'changed')
            shutil.copyfile(ENTRY, path / 'version.dll')

            if place_partner:
                fixtures = {
                    'one': 'partner.dll',
                    'two': 'partner2.dll',
                    'none': 'partner_no_exports.dll',
                }
                shutil.copyfile(BUILD / fixtures[component], path / partner_name)

            core = path / 'V3Performance'
            shutil.copytree(ROOT / 'dist/V3Performance', core)
            if config_bytes is not None:
                (core / 'chain_dll.txt').write_bytes(config_bytes)

            log = core / 'v3perf_error.log'
            self.assertFalse(log.exists())
            env = {k: v for k, v in os.environ.items() if not k.startswith('V3PERF_')}
            env.pop('V3_CHAIN_TEST_REFUSE', None)
            env.pop('V3_CHAIN_NO_EXPORTS_RAN', None)
            if reason == 'partner_load_failed':
                env['V3_CHAIN_TEST_REFUSE'] = '1'
            if request is not None:
                env['V3PERF_ACTIVE'] = request
            token = core / '.launch_armed'
            if age is not None:
                token.write_bytes(f'v3perf_armed=1\nutc_sec={int(time.time()) - age}\n'.encode())
            by_token = age is not None and age < 900 and request is None
            active = (request == '1' or by_token) and reason != 'reject'
            mode = 'active' if active else 'idle'
            if age is not None and age > 900:
                mode = 'expired'

            result = subprocess.run([exe, reason, mode, component, partner_name],
                                    cwd=path, env=env, timeout=15)
            text = log.read_text(encoding='utf-8') if log.exists() else ''
            self.assertEqual(result.returncode, 0, text)
            self.assertNotIn('session_active', text)
            if age is not None:
                self.assertEqual(token.exists(), request == '0')
                if age > 900:
                    self.assertIn('reason=armed_token_invalid_or_expired', text)

            if reason == 'none':
                self.assertNotIn('stage=version_chain', text)
                if not active and age is None:
                    self.assertFalse(log.exists(), text)
            elif reason == 'reject':
                self.assertNotIn('stage=version_chain', text)
                self.assertFalse(log.exists(), text)
            else:
                self.assertEqual(text.count(f'stage=version_chain\nreason={reason}\n'), 1, text)
                if reason in ('chain_ready', 'chain_loaded_no_overrides'):
                    count = 2 if reason == 'chain_ready' else 0
                    self.assertIn(f'partner_exports={count}\nsystem_fallbacks={17 - count}\n', text)
                if reason == 'partner_missing':
                    self.assertIn(f'partner_name={partner_name}\n', text)

            self.assertEqual(text.count('stage=v3run'), int(active), text)
            if active:
                self.assertIn('reason=size_mismatch', text)

    def test_no_partner_and_no_config_zero_log(self):
        self.run_case('none', place_partner=False)
        self.run_case('none', place_partner=False, request='0')
        self.run_case('none', place_partner=False, request='1')

    def test_partner_independent_of_optimization(self):
        for request in (None, '0', '1'):
            with self.subTest(request=request):
                self.run_case(request=request)

    def test_armed_token(self):
        self.run_case(age=1)
        self.run_case(age=1, request='0')
        self.run_case(age=950)

    def test_custom_name_requires_explicit_selection(self):
        name = 'My Loader-2.DLL'
        self.run_case('none', request='1', partner_name=name)
        self.run_case(request='1', partner_name=name, config_bytes=name.encode('utf-8'))

    def test_custom_chain_config_and_comment_fallback(self):
        cfg = b'\xef\xbb\xbf# comment line\r\n  \t \n  custom_partner.dll  \r\n# ignored\n'
        self.run_case(component='two', partner_name='custom_partner.dll', config_bytes=cfg)
        self.run_case('none', place_partner=False,
                      config_bytes=b'\xef\xbb\xbf\n# only comments\r\n   \t  \n')
        self.run_case(config_bytes=b'# fallback to default version_orig.dll\n')

    def test_invalid_chain_config_does_not_block_optimization(self):
        bad_configs = [
            b'../a.dll\n',
            b'sub\\a.dll\n',
            b'version.dll\n',
            b'V3Performance.dll\n',
            b'V3TaskQueue.dll\n',
            b'V3Scheduler.dll\n',
            b'V3Memory.dll\n',
            b'V3PerformanceLoader.dll\n',
            b'V3ModFramework.dll\n',
            b'v3mod_framework.dll\n',
            b'v3_scheduler.dll\n',
            b'V3_Memory.DLL\n',
            b'v3_simulation.dll\n',
            b'v3_rendering.dll\n',
            b'v3_diagnostics.dll\n',
            b'steam_api64.dll\n',
            b'foo.txt\n',
            b'\xff\xfeinvalid.dll\n',
        ]
        for raw in bad_configs:
            with self.subTest(raw=raw):
                self.run_case('chain_config_invalid', request='1',
                              place_partner=False, config_bytes=raw)

    def test_missing_explicit_partner_does_not_block_optimization(self):
        self.run_case('partner_missing', request='1', partner_name='missing_partner.dll',
                      place_partner=False, config_bytes=b'missing_partner.dll\n')

    def test_zero_export_partner_loads_and_runs_dllmain(self):
        self.run_case('chain_loaded_no_overrides', component='none',
                      partner_name='no_exports.dll', config_bytes=b'no_exports.dll\n')

    def test_partner_failure_does_not_disable_optimization(self):
        self.run_case('partner_load_failed', request='1')

    def test_host_identity_and_changed_hash(self):
        self.run_case('reject', request='1', host='unrelated.exe')
        self.run_case('chain_ready', request='1', changed_host=True)


if __name__ == '__main__':
    unittest.main()
