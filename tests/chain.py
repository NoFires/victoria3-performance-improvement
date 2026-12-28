"""Win64 chain tests. Only the dedicated test binaries run in these directories."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / '.local/chain-test'


@unittest.skipUnless(os.name == 'nt', 'Win64 chain')
class ChainTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Use the same current-user receipt format as the installer. Fixtures
        # never replace or execute any file in a real game directory.
        work = cls.enterClassContext(tempfile.TemporaryDirectory(dir=ROOT / '.local'))
        cls.records = Path(work)
        subprocess.run(['pwsh.exe', '-NoProfile', '-File', ROOT / 'tests/chain_receipts.ps1',
                        work], cwd=ROOT, timeout=30, check=True)

    def run_case(self, reason='chain_ready', *, request=None, host='victoria3.exe',
                 changed_host=False, age=None, component='one', stamp=None):
        with tempfile.TemporaryDirectory(dir=ROOT / '.local', prefix='chain test ') as tmp:
            path = Path(tmp)
            exe = path / host
            shutil.copyfile(BUILD / 'host.exe', exe)
            if changed_host:
                with exe.open('ab') as stream:
                    stream.write(b'changed')
            shutil.copyfile(BUILD / 'version.dll', path / 'version.dll')
            partner = path / 'version_orig.dll'
            if reason != 'partner_missing':
                fixture = 'partner2.dll' if component == 'two' else 'partner.dll'
                shutil.copyfile(BUILD / fixture, partner)
                if reason == 'partner_hash_mismatch':
                    # Keep the fixture loadable to distinguish rejection from PE errors.
                    with partner.open('ab') as stream:
                        stream.write(b'changed')
            core = path / 'V3Performance'
            shutil.copytree(ROOT / 'dist/V3Performance', core)
            if stamp != 'missing':
                receipt = self.records / (stamp or component)
                shutil.copyfile(receipt, core / '.chain-install')
            log = core / 'v3perf_error.log'
            self.assertFalse(log.exists())
            env = {k: v for k, v in os.environ.items() if not k.startswith('V3PERF_')}
            env.pop('V3_CHAIN_TEST_REFUSE', None)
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
            result = subprocess.run([exe, reason, mode, component], cwd=path, env=env, timeout=15)
            text = log.read_text(encoding='utf-8') if log.exists() else ''
            self.assertEqual(result.returncode, 0, text)
            self.assertNotIn('session_active', text)
            if age is not None:
                self.assertEqual(token.exists(), request == '0')
                if age > 900:
                    self.assertIn('reason=armed_token_invalid_or_expired', text)
            if reason != 'reject':
                self.assertEqual(text.count(f'stage=version_chain\nreason={reason}\n'), 1, text)
                count = 2 if reason == 'chain_ready' else 0
                self.assertIn(f'partner_exports={count}\nsystem_fallbacks={17-count}\n', text)
            else:
                self.assertNotIn('reason=chain_ready', text)
            self.assertEqual(text.count('stage=v3run'), int(active), text)
            if active:
                self.assertIn('reason=size_mismatch', text)

    def test_partner_independent_of_optimization(self):
        for request in (None, '0', '1'):
            with self.subTest(request=request):
                self.run_case(request=request)

    def test_system_fallback(self):
        self.run_case('partner_missing')
        self.run_case('partner_hash_mismatch')

    def test_same_build_accepts_two_distinct_approved_components(self):
        self.run_case(component='one')
        self.run_case(component='two')
        self.run_case('partner_hash_mismatch', component='two', stamp='one')

    def test_bad_or_absent_confirmation(self):
        for stamp in ('missing', 'damaged', 'malformed'):
            with self.subTest(stamp=stamp):
                self.run_case('receipt_invalid', stamp=stamp)
        self.run_case('entry_hash_mismatch', stamp='old-entry')

    def test_armed_token(self):
        self.run_case(age=1)
        self.run_case(age=1, request='0')
        self.run_case(age=950)

    def test_partner_failure_does_not_disable_optimization(self):
        self.run_case('partner_missing', request='1')
        self.run_case('partner_hash_mismatch', request='1')
        self.run_case('partner_load_failed', request='1')

    def test_host_identity(self):
        self.run_case('reject', request='1', host='unrelated.exe')
        self.run_case('reject', request='1', changed_host=True)
