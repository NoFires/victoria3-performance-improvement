"""Rehearse the next layout with inert release files and a disposable Steam profile."""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from scripts import rehearse_upgrade, v3_migrate
from scripts.rehearse_upgrade import rehearse, rehearse_migration
from tests.test_release_archive import MEMBERS
from tests.test_steam_launch import _escape_vdf, _make_steam, _run, _sample_vdf

MIGRATE_SCRIPT = Path(__file__).resolve().parents[1] / 'scripts' / 'v3_migrate.py'


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return hashlib.sha256(data).hexdigest()


RETIRED = ('V3Performance.dll', 'V3Memory.dll', 'V3Scheduler.dll')


def make_release(folder, root, sums, *, previous_count=None):
    members = list(MEMBERS)
    if previous_count:
        members = [name for name in members if '/plugins/' not in name]
        members.extend('V3Performance/' + name for name in RETIRED)
        if previous_count < 13:
            members = [name for name in members if '/content_packs/' not in name]
        if previous_count < 10:
            members.remove('V3Performance/V3ModFramework.dll')
        assert len(members) == previous_count
    lines = ['0' * 64 + ('  release.zip' if previous_count else '  release-runtime.zip')]
    for item in members:
        name = item.replace('V3Performance/', root + '/')
        digest = put(folder / name, name.encode())
        lines.append(f'{digest}  {name}')
    put(sums, '\n'.join(lines).encode('utf-8'))


class UpgradeRehearsalTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        self.bin = root / '游戏 文件' / 'binaries'
        self.old = self.bin / 'V3Performance'
        self.legacy = self.bin / 'V3ModFramework'
        self.previous = root / 'old-sums.txt'
        self.package = root / 'release'
        self.sums = self.package / 'SHA256SUMS.txt'
        put(self.bin / 'victoria3.exe', b'inert')
        make_release(self.package, 'V3ModFramework', self.sums)

    def receipt(self, mode):
        name = 'version.dll' if mode == 'standalone' else 'v3mod_framework.dll'
        digest = put(self.bin / name, b'old host')
        receipt = {'schema_version': 1, 'mode': mode, 'installed_dll_name': name,
                   'installed_dll_sha256': digest, 'chained_next_dll': 'custom.dll'}
        put(self.bin / 'custom.dll', b'partner')
        put(self.legacy / 'install_receipt.json', json.dumps(receipt).encode())
        put(self.legacy / 'framework.ini', b'player settings')

    def test_new_already_current_and_unknown_installations(self):
        with rehearse(self.bin, self.package) as stage:
            self.assertTrue((stage / 'V3ModFramework/Play.exe').is_file())
        self.assertFalse(stage.exists())
        put(self.legacy / 'framework.ini', b'unknown')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package):
            self.fail('Accepted an unidentified directory')
        make_release(self.bin, 'V3ModFramework', self.previous)
        with rehearse(self.bin, self.package, self.previous) as stage:
            self.assertEqual((stage / 'V3ModFramework/framework.ini').read_bytes(), b'unknown')

    def test_standalone_receipt_needs_matching_binary(self):
        self.receipt('standalone')
        with rehearse(self.bin, self.package) as stage:
            target = stage / 'V3ModFramework'
            self.assertEqual((target / 'framework.ini').read_bytes(), b'player settings')
            self.assertEqual((target / 'chain_dll.txt').read_text().strip(), 'custom.dll')
            self.assertFalse((target / 'install_receipt.json').exists())
        put(self.bin / 'version.dll', b'other')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package):
            self.fail('Accepted a mismatched standalone entry')

    def test_conflict_and_interruption_keep_both_sources_and_retry(self):
        make_release(self.bin, 'V3Performance', self.previous)
        self.receipt('chain')
        put(self.old / 'chain_dll.txt', b'v3mod_framework.dll\n')
        put(self.old / 'framework.ini', b'different')
        put(self.old / 'plugins/v3_other/notes.txt', b'untouched')
        put(self.legacy / 'logs/session.txt', b'log')
        put(self.bin / 'plugins/unrelated.dll', b'unrelated')
        with self.assertRaisesRegex(ValueError, 'conflict'), rehearse(self.bin, self.package, self.previous):
            self.fail('Accepted conflicting user data')
        self.assertEqual((self.old / 'framework.ini').read_bytes(), b'different')
        self.assertEqual((self.legacy / 'framework.ini').read_bytes(), b'player settings')
        put(self.old / 'framework.ini', b'player settings')
        copyfile = shutil.copyfile
        copied = []

        def interrupted(source, destination):
            if copied:
                raise OSError('interrupted')
            copied.append(copyfile(source, destination))

        with patch('scripts.rehearse_upgrade.shutil.copyfile', side_effect=interrupted):
            with self.assertRaisesRegex(OSError, 'interrupted'), rehearse(self.bin, self.package, self.previous):
                self.fail('Published an incomplete staging tree')
        self.assertFalse(copied[0].exists())
        with rehearse(self.bin, self.package, self.previous) as stage:
            target = stage / 'V3ModFramework'
            self.assertEqual((target / 'plugins/v3_other/notes.txt').read_bytes(), b'untouched')
            self.assertEqual((target / 'logs/session.txt').read_bytes(), b'log')
            self.assertEqual((target / 'chain_dll.txt').read_text().strip(), 'custom.dll')
        self.assertEqual((self.old / 'chain_dll.txt').read_bytes(), b'v3mod_framework.dll\n')
        self.assertEqual((self.bin / 'plugins/unrelated.dll').read_bytes(), b'unrelated')

    def test_current_package_can_rehearse_an_old_nine_file_install(self):
        make_release(self.bin, 'V3Performance', self.previous, previous_count=9)
        make_release(self.package, 'V3Performance', self.sums)
        self.receipt('chain')
        put(self.old / 'chain_dll.txt', b'v3mod_framework.dll\n')
        with rehearse(self.bin, self.package, self.previous) as stage:
            self.assertTrue((stage / 'V3Performance/V3ModFramework.dll').is_file())
            self.assertEqual((stage / 'V3Performance/framework.ini').read_bytes(), b'player settings')
            self.assertFalse((stage / 'V3ModFramework').exists())
        self.assertFalse((self.old / 'V3ModFramework.dll').exists())
        self.assertTrue((self.legacy / 'install_receipt.json').exists())

    def test_previous_layouts_replace_only_verified_legacy_modules(self):
        self.assertEqual(len(MEMBERS), 20)
        for count in (9, 10, 13):
            with self.subTest(count=count):
                make_release(self.bin, 'V3Performance', self.previous, previous_count=count)
                put(self.old / 'plugins/v3_memory/preferences.ini', b'preserve')
                with rehearse(self.bin, self.package, self.previous) as stage:
                    target = stage / 'V3ModFramework'
                    for name in RETIRED:
                        self.assertFalse((target / name).exists())
                        self.assertTrue((self.old / name).is_file())
                    for name in MEMBERS:
                        self.assertTrue((stage / name.replace('V3Performance/', 'V3ModFramework/')).is_file())
                    self.assertEqual((target / 'plugins/v3_memory/preferences.ini').read_bytes(), b'preserve')
        put(self.old / 'V3Scheduler.dll', b'changed')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package, self.previous):
            self.fail('Claimed a modified legacy DLL')

    def test_user_plugin_conflict_does_not_grant_ownership(self):
        make_release(self.bin, 'V3Performance', self.previous, previous_count=13)
        manifest = 'plugins/v3_rendering/plugin.json'
        identical = (self.package / 'V3ModFramework' / manifest).read_bytes()
        for content in [b'user plugin', identical]:
            put(self.old / manifest, content)
            with self.assertRaisesRegex(ValueError, 'conflict'), rehearse(self.bin, self.package, self.previous):
                self.fail('Claimed an unowned plugin file')
            self.assertEqual((self.old / manifest).read_bytes(), content)

    def test_incomplete_or_ambiguous_release_cannot_claim_user_files(self):
        lines = self.sums.read_text(encoding='utf-8').splitlines()
        for invalid in [lines[:-1], lines + [lines[-1]]]:
            put(self.sums, '\n'.join(invalid).encode())
            with self.assertRaises(ValueError), rehearse(self.bin, self.package):
                self.fail('Invalid release accepted')
        for name in ['V3ModFramework/../version.dll', 'V3Performance/Play.exe',
                     'V3ModFramework/plugins/v3_other/plugin.json', 'V3ModFramework/framework.ini']:
            digest = hashlib.sha256(b'user data').hexdigest()
            if '..' not in name:
                put(self.package / name, b'user data')
            put(self.sums, '\n'.join(lines + [f'{digest}  {name}']).encode())
            with self.subTest(name=name), self.assertRaises(ValueError), rehearse(self.bin, self.package):
                self.fail('Unowned file accepted')

    def test_modified_legacy_chain_or_entry_stops_migration(self):
        make_release(self.bin, 'V3Performance', self.previous)
        self.receipt('chain')
        put(self.old / 'chain_dll.txt', b'changed.dll')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package, self.previous):
            self.fail('Modified chain accepted')
        put(self.old / 'chain_dll.txt', b'v3mod_framework.dll')
        put(self.bin / 'v3mod_framework.dll', b'changed')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package, self.previous):
            self.fail('Modified chain entry accepted')

    def test_standard_chain_is_checked_and_preserved_byte_for_byte(self):
        make_release(self.bin, 'V3Performance', self.previous)
        chain = self.old / 'chain_dll.txt'
        put(self.bin / 'v3mod_framework.dll', b'unknown')
        put(chain, b'v3mod_framework.dll\n')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package, self.previous):
            self.fail('Accepted an unverified second host')
        config = b'\xef\xbb\xbf# custom\r\nother.dll\r\n'
        put(self.bin / 'other.dll', b'partner')
        put(chain, config)
        with rehearse(self.bin, self.package, self.previous) as stage:
            self.assertEqual((stage / 'V3ModFramework/chain_dll.txt').read_bytes(), config)
        self.assertEqual(chain.read_bytes(), config)

    def test_changed_release_and_missing_ownership(self):
        make_release(self.bin, 'V3Performance', self.previous)
        with self.assertRaises(ValueError), rehearse(self.bin, self.package):
            self.fail('Upgrade without previous release hashes')
        put(self.package / 'V3ModFramework/Play.exe', b'changed')
        with self.assertRaises(ValueError), rehearse(self.bin, self.package, self.previous):
            self.fail('Accepted a changed target release')
        self.assertEqual((self.old / 'Play.exe').read_bytes(), b'V3Performance/Play.exe')

    def test_switch_and_restore_simulated_steam_options(self):
        make_release(self.bin, 'V3Performance', self.previous)
        steam = self.bin.parent / 'Steam'
        old_play = self.old / 'Play.exe'
        args = ' --no-update --steam-wrap -- %command% -debug_mode'
        launch = f'"{old_play}"{args}'
        vdf = _sample_vdf(f'\t\t\t\t\t"529340"\r\n\t\t\t\t\t{{\r\n'
                          f'\t\t\t\t\t\t"LaunchOptions"\t\t"{_escape_vdf(launch)}"\r\n\t\t\t\t\t}}')
        _make_steam(steam, [(890, 'test', 'Test', 1)], {890: vdf})
        with rehearse(self.bin, self.package, self.previous) as stage:
            for play in (stage / 'V3ModFramework/Play.exe', old_play):
                result = _run(['-Action', 'install', '-SteamRoot', str(steam), '-PlayExe', str(play),
                               '-SkipSteamCheck'])
                self.assertEqual(result.returncode, 0, result.stderr)
                saved = (steam / 'userdata/890/config/localconfig.vdf').read_text(encoding='utf-8')
                self.assertIn(_escape_vdf(f'"{play.resolve()}"{args}'), saved)
                self.assertEqual(saved.count('--steam-wrap'), 1)


def _run_migrate_cli(args):
    return subprocess.run(
        [sys.executable, '-B', str(MIGRATE_SCRIPT), *args],
        capture_output=True,
        text=True,
        encoding='utf-8',
        errors='replace',
        timeout=30,
    )


def _tree_fingerprint(root: Path) -> dict[str, str]:
    if not root.exists():
        return {}
    return {
        p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in sorted(root.rglob('*'))
        if p.is_file()
    }


class V3MigrateStateMachineTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.game_dir = self.root / 'Victoria 3 游戏'
        self.bin = self.game_dir / 'binaries'
        self.v3p = self.bin / 'V3Performance'
        self.legacy = self.bin / 'V3ModFramework'
        self.backup_root = self.root / 'external_backups'
        self.package = self.root / 'release_v3p'
        self.previous = self.root / 'previous_sums.txt'
        put(self.bin / 'victoria3.exe', b'inert')
        make_release(self.package, 'V3Performance', self.package / 'SHA256SUMS.txt')

    def _setup_legacy_v3mf(self, mode='chain', *, partner='custom.dll', with_trust=False):
        name = 'version.dll' if mode == 'standalone' else 'v3mod_framework.dll'
        digest = put(self.bin / name, b'legacy host dll ' + mode.encode())
        receipt = {
            'schema_version': 1,
            'mode': mode,
            'installed_dll_name': name,
            'installed_dll_sha256': digest,
        }
        if partner:
            put(self.bin / partner, b'partner dll bytes')
            receipt['chained_next_dll'] = partner
        put(self.legacy / 'install_receipt.json', json.dumps(receipt).encode('utf-8'))
        put(self.legacy / 'framework.ini', b'[general]\nlegacy=1\n')
        put(self.legacy / 'v3mf.log', b'root log line\n')
        put(self.legacy / 'v3perf_error.log', b'err log line\n')
        put(self.legacy / 'updater.log', b'upd log line\n')
        put(self.legacy / 'logs/session.log', b'nested log\n')
        put(self.legacy / 'cache/index.bin', b'\x01\x02\x03cache')
        put(self.legacy / 'content_packs/player.pack/gui/custom.gui', b'custom gui')
        put(self.legacy / 'user_notes.txt', b'keep me')
        if with_trust:
            dll = self.legacy / 'plugins/third_party_mod/third_party_mod.dll'
            dll_sha = put(dll, b'MZ_THIRD_PARTY_PLUGIN')
            put(
                self.legacy / 'plugins/third_party_mod/plugin.json',
                json.dumps({'id': 'third_party_mod', 'dll': 'third_party_mod.dll', 'dll_sha256': dll_sha}).encode(),
            )
            old_key = v3_migrate._v3mf_path_key(dll)
            put(self.legacy / 'trust' / f'{old_key}.allow', f'V3MF1\t{old_key}\tlegacy\tthird_party_mod\t{dll_sha}\t1.15.3\t01\t01\n'.encode())
            put(self.legacy / 'trust' / ('a' * 64 + '.allow'), b'V3MF1\text\tlegacy\text_mod\t' + b'0' * 64 + b'\t1.15.3\t01\t01\n')

    def test_reserved_chain_names_sync_14_entries(self):
        expected = {
            'version.dll',
            'v3performance.dll',
            'v3scheduler.dll',
            'v3taskqueue.dll',
            'v3memory.dll',
            'v3modframework.dll',
            'v3mod_framework.dll',
            'v3performanceloader.dll',
            'v3_scheduler.dll',
            'v3_memory.dll',
            'v3_simulation.dll',
            'v3_rendering.dll',
            'v3_diagnostics.dll',
            'steam_api64.dll',
        }
        self.assertEqual(len(expected), 14)
        self.assertEqual(rehearse_upgrade.RESERVED, expected)
        self.assertEqual(set(v3_migrate.RESERVED_CHAIN_NAMES), expected)

    def test_full_chain_migration_and_protected_freight_via_cli(self):
        make_release(self.bin, 'V3Performance', self.previous, previous_count=9)
        self._setup_legacy_v3mf('chain', partner='custom.dll')
        put(self.v3p / 'chain_dll.txt', b'v3mod_framework.dll\n')
        put(self.bin / 'freight/freight.dll', b'FREIGHT_PROTECTED')
        put(self.bin / 'freight/state/world.bin', b'FREIGHT_STATE')
        put(self.bin / 'third_party_dir/config.yml', b'OTHER_MOD')
        freight_before = _tree_fingerprint(self.bin / 'freight')
        other_before = _tree_fingerprint(self.bin / 'third_party_dir')

        # 1. Plan is read-only and reports protected paths.
        r_plan = _run_migrate_cli([
            'plan', '--game-dir', str(self.game_dir),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_plan.returncode, v3_migrate.EXIT_OK, r_plan.stdout + r_plan.stderr)
        plan_data = json.loads(r_plan.stdout)
        self.assertEqual(plan_data['status'], 'ready')
        self.assertTrue(plan_data['legacy_v3mf']['verified'])
        self.assertTrue(any('freight' in p.lower() for p in plan_data['protected_paths']))
        self.assertTrue(self.legacy.exists())

        # 2. Apply executes S0..S4, migrates all user data + logs/cache, restores chain, removes old root & retired DLLs.
        r_apply = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_apply.returncode, v3_migrate.EXIT_OK, r_apply.stdout + r_apply.stderr)
        data = json.loads(r_apply.stdout)
        self.assertEqual(data['phase'], 'COMPLETED')
        self.assertFalse(data['has_unresolved_conflicts'])
        self.assertTrue(data['legacy_v3mf']['removed'])
        self.assertFalse(self.legacy.exists())
        self.assertFalse((self.bin / 'v3mod_framework.dll').exists())
        for retired in RETIRED:
            self.assertFalse((self.v3p / retired).exists())
        self.assertEqual((self.v3p / 'chain_dll.txt').read_text(encoding='utf-8').strip(), 'custom.dll')
        self.assertEqual((self.v3p / 'framework.ini').read_bytes(), b'[general]\nlegacy=1\n')
        self.assertEqual((self.v3p / 'v3mf.log').read_bytes(), b'root log line\n')
        self.assertEqual((self.v3p / 'v3perf_error.log').read_bytes(), b'err log line\n')
        self.assertEqual((self.v3p / 'updater.log').read_bytes(), b'upd log line\n')
        self.assertEqual((self.v3p / 'logs/session.log').read_bytes(), b'nested log\n')
        self.assertEqual((self.v3p / 'cache/index.bin').read_bytes(), b'\x01\x02\x03cache')
        self.assertEqual((self.v3p / 'content_packs/player.pack/gui/custom.gui').read_bytes(), b'custom gui')
        self.assertEqual((self.v3p / 'user_notes.txt').read_bytes(), b'keep me')
        self.assertEqual(_tree_fingerprint(self.bin / 'freight'), freight_before)
        self.assertEqual(_tree_fingerprint(self.bin / 'third_party_dir'), other_before)
        backup_dir = Path(data['backup_dir'])
        self.assertTrue((backup_dir / 'backup_manifest.json').is_file())
        self.assertFalse(v3_migrate._is_within(backup_dir, self.game_dir))

        # 3. Repeat apply is idempotent (exit 0, status=idempotent).
        r_idem = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_idem.returncode, v3_migrate.EXIT_OK, r_idem.stdout + r_idem.stderr)
        idem = json.loads(r_idem.stdout)
        self.assertEqual(idem['status'], 'idempotent')
        self.assertTrue(idem.get('idempotent'))

    def test_conflict_preserves_both_sides_and_keeps_legacy_root(self):
        make_release(self.bin, 'V3Performance', self.previous)
        self._setup_legacy_v3mf('chain', partner='custom.dll')
        put(self.v3p / 'chain_dll.txt', b'v3mod_framework.dll\n')
        put(self.v3p / 'framework.ini', b'[general]\ntarget_custom=1\n')
        # Identical file should deduplicate without conflict.
        put(self.v3p / 'user_notes.txt', b'keep me')

        r_plan = _run_migrate_cli([
            'plan', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_plan.returncode, v3_migrate.EXIT_CONFLICT_PRESERVED)

        r_apply = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_apply.returncode, v3_migrate.EXIT_CONFLICT_PRESERVED, r_apply.stdout + r_apply.stderr)
        data = json.loads(r_apply.stdout)
        self.assertTrue(data['has_unresolved_conflicts'])
        self.assertEqual(data['phase'], 'COMPLETED_WITH_CONFLICTS')
        self.assertFalse(data['legacy_v3mf']['removed'])
        # Old directory MUST remain intact when unresolved conflicts exist.
        self.assertTrue(self.legacy.exists())
        self.assertEqual((self.legacy / 'framework.ini').read_bytes(), b'[general]\nlegacy=1\n')
        # Target keeps original untouched; legacy saved as <name>.legacy_v3mf.<sha8>.conflict.
        self.assertEqual((self.v3p / 'framework.ini').read_bytes(), b'[general]\ntarget_custom=1\n')
        legacy_sha8 = hashlib.sha256(b'[general]\nlegacy=1\n').hexdigest()[:8]
        conflict_copy = self.v3p / f'framework.ini.legacy_v3mf.{legacy_sha8}.conflict'
        self.assertTrue(conflict_copy.is_file())
        self.assertEqual(conflict_copy.read_bytes(), b'[general]\nlegacy=1\n')
        # Deduplicated identical file has no conflict copy.
        self.assertEqual(list(self.v3p.glob('user_notes.txt.*.conflict')), [])

        # Repeat apply while conflict unresolved stays idempotent at exit code 2 and keeps old root.
        r_again = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_again.returncode, v3_migrate.EXIT_CONFLICT_PRESERVED, r_again.stdout + r_again.stderr)
        self.assertTrue(self.legacy.exists())

        r_status = _run_migrate_cli(['status', '--binaries', str(self.bin), '--json'])
        self.assertEqual(r_status.returncode, v3_migrate.EXIT_CONFLICT_PRESERVED)
        st = json.loads(r_status.stdout)
        self.assertTrue(st['has_unresolved_conflicts'])
        self.assertEqual(len(st['conflicts']), 1)

    def test_interrupted_migration_resumes_cleanly(self):
        for stop_point in ('after_S2_STAGE_AND_COPY', 'before_S3_VERSION_DLL'):
            with self.subTest(stop_point=stop_point):
                sub_root = self.root / f'resume_{stop_point}'
                sub_bin = sub_root / 'game/binaries'
                sub_backup = sub_root / 'backups'
                put(sub_bin / 'victoria3.exe', b'inert')
                prev = sub_root / 'prev.txt'
                make_release(sub_bin, 'V3Performance', prev)
                # Set up legacy V3ModFramework in sub_bin.
                legacy = sub_bin / 'V3ModFramework'
                digest = put(sub_bin / 'v3mod_framework.dll', b'legacy host')
                put(sub_bin / 'partner.dll', b'partner')
                put(legacy / 'install_receipt.json', json.dumps({
                    'schema_version': 1, 'mode': 'chain',
                    'installed_dll_name': 'v3mod_framework.dll',
                    'installed_dll_sha256': digest,
                    'chained_next_dll': 'partner.dll',
                }).encode())
                put(legacy / 'framework.ini', b'resume settings')
                put(sub_bin / 'V3Performance/chain_dll.txt', b'v3mod_framework.dll\n')

                def crash_at(point, _state):
                    if point == stop_point:
                        raise v3_migrate._SimulatedInterrupt('simulated power loss')

                with self.assertRaises(v3_migrate._SimulatedInterrupt):
                    v3_migrate.run_apply(
                        sub_bin,
                        package_dir=self.package,
                        previous_sums=prev,
                        backup_root=sub_backup,
                        process_checker=lambda _: False,
                        fault_hook=crash_at,
                    )
                self.assertTrue((sub_bin / 'V3Performance/.migration_state.json').is_file())
                self.assertTrue(legacy.exists())

                r_res = _run_migrate_cli(['resume', '--binaries', str(sub_bin), '--json'])
                self.assertEqual(r_res.returncode, v3_migrate.EXIT_OK, r_res.stdout + r_res.stderr)
                res_data = json.loads(r_res.stdout)
                self.assertEqual(res_data['phase'], 'COMPLETED')
                self.assertFalse(legacy.exists())
                self.assertFalse((sub_bin / 'v3mod_framework.dll').exists())
                self.assertEqual((sub_bin / 'V3Performance/framework.ini').read_bytes(), b'resume settings')
                self.assertEqual((sub_bin / 'V3Performance/chain_dll.txt').read_text().strip(), 'partner.dll')

    def test_failure_triggers_full_s4r_rollback_and_cli_rollback(self):
        make_release(self.bin, 'V3Performance', self.previous, previous_count=9)
        self._setup_legacy_v3mf('chain', partner='custom.dll')
        put(self.v3p / 'chain_dll.txt', b'v3mod_framework.dll\n')
        before = _tree_fingerprint(self.bin)

        def fail_mid_s3(point, _state):
            if point == 'during_S3_REMOVE_LEGACY_DLL':
                raise OSError('disk locked')

        res = v3_migrate.run_apply(
            self.bin,
            package_dir=self.package,
            previous_sums=self.previous,
            backup_root=self.backup_root,
            process_checker=lambda _: False,
            fault_hook=fail_mid_s3,
        )
        self.assertEqual(res['exit_code'], v3_migrate.EXIT_ERROR)
        self.assertEqual(res['status'], 'rolled_back')
        self.assertEqual(res['phase'], 'ROLLED_BACK')
        after = _tree_fingerprint(self.bin)
        after.pop('V3Performance/.migration_state.json', None)
        self.assertEqual(after, before)

        # Also test explicit CLI rollback from an interrupted S2 state.
        def stop_s2(point, _state):
            if point == 'after_S2_STAGE_AND_COPY':
                raise v3_migrate._SimulatedInterrupt('stop')

        with self.assertRaises(v3_migrate._SimulatedInterrupt):
            v3_migrate.run_apply(
                self.bin,
                package_dir=self.package,
                previous_sums=self.previous,
                backup_root=self.backup_root,
                process_checker=lambda _: False,
                fault_hook=stop_s2,
            )
        self.assertTrue((self.v3p / 'user_notes.txt').is_file())
        r_rb = _run_migrate_cli(['rollback', '--binaries', str(self.bin), '--json'])
        self.assertEqual(r_rb.returncode, v3_migrate.EXIT_OK, r_rb.stdout + r_rb.stderr)
        after_rb = _tree_fingerprint(self.bin)
        after_rb.pop('V3Performance/.migration_state.json', None)
        self.assertEqual(after_rb, before)

    def test_legacy_loader_verified_cleanup_empty_vs_nonempty_plugins(self):
        # Case 1: Without matching legacy hash -> preflight blocked (exit 3), loader preserved.
        make_release(self.bin, 'V3Performance', self.previous)
        loader_sha = put(self.bin / 'plugins/V3PerformanceLoader.dll', b'OLD_LOADER_BYTES')
        r_block = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_block.returncode, v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertTrue((self.bin / 'plugins/V3PerformanceLoader.dll').is_file())

        # Case 2: With matching legacy hash and empty plugins/ -> loader moved and empty plugins/ removed.
        r_empty = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--legacy-loader-sha256', loader_sha,
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_empty.returncode, v3_migrate.EXIT_OK, r_empty.stdout + r_empty.stderr)
        d_empty = json.loads(r_empty.stdout)
        self.assertTrue(d_empty['legacy_loader']['removed'])
        self.assertTrue(d_empty['legacy_loader']['plugins_dir_removed'])
        self.assertFalse((self.bin / 'plugins').exists())

        # Case 3: With Other.dll inside plugins/ -> loader moved, plugins/ and Other.dll preserved.
        sub_root = self.root / 'loader_other'
        sub_bin = sub_root / 'game/binaries'
        put(sub_bin / 'victoria3.exe', b'inert')
        prev = sub_root / 'prev.txt'
        make_release(sub_bin, 'V3Performance', prev)
        put(sub_bin / 'plugins/V3PerformanceLoader.dll', b'OLD_LOADER_BYTES')
        put(sub_bin / 'plugins/Other.dll', b'THIRD_PARTY_LOADER')
        r_keep = _run_migrate_cli([
            'apply', '--binaries', str(sub_bin),
            '--package', str(self.package), '--previous-sums', str(prev),
            '--legacy-loader-sha256', loader_sha,
            '--backup-root', str(sub_root / 'backups'), '--json',
        ])
        self.assertEqual(r_keep.returncode, v3_migrate.EXIT_OK, r_keep.stdout + r_keep.stderr)
        d_keep = json.loads(r_keep.stdout)
        self.assertTrue(d_keep['legacy_loader']['removed'])
        self.assertFalse(d_keep['legacy_loader']['plugins_dir_removed'])
        self.assertFalse((sub_bin / 'plugins/V3PerformanceLoader.dll').exists())
        self.assertEqual((sub_bin / 'plugins/Other.dll').read_bytes(), b'THIRD_PARTY_LOADER')
        self.assertTrue(any('other.dll' in p.lower() for p in d_keep['protected_paths']))

    def test_trust_not_forged_and_reapproval_required_reported(self):
        make_release(self.bin, 'V3Performance', self.previous)
        self._setup_legacy_v3mf('chain', partner='custom.dll', with_trust=True)
        put(self.v3p / 'chain_dll.txt', b'v3mod_framework.dll\n')

        r_apply = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_apply.returncode, v3_migrate.EXIT_OK, r_apply.stdout + r_apply.stderr)
        data = json.loads(r_apply.stdout)
        # Third-party plugin migrated, but trust/ MUST NOT be copied or forged in V3Performance/trust/.
        self.assertTrue((self.v3p / 'plugins/third_party_mod/third_party_mod.dll').is_file())
        self.assertFalse((self.v3p / 'trust').exists())
        # Original trust grants must be preserved in backup_dir.
        backup_trust = Path(data['backup_dir']) / 'files/V3ModFramework/trust'
        self.assertTrue(backup_trust.is_dir())
        self.assertEqual(len(list(backup_trust.glob('*.allow'))), 2)
        # reapproval_required must list both migrated plugin and remaining legacy grant.
        reapp = data['reapproval_required']
        migrated = [item for item in reapp if item.get('plugin_id') == 'third_party_mod']
        self.assertEqual(len(migrated), 1)
        self.assertTrue(migrated[0]['had_legacy_grant'])
        self.assertTrue(migrated[0]['backup_trust_files'])
        self.assertTrue(any(item['kind'] == 'legacy_trust_grant' for item in reapp))

    def test_v3mf_with_play_exe_or_unverified_refuses_removal(self):
        make_release(self.bin, 'V3Performance', self.previous)
        self._setup_legacy_v3mf('chain', partner='custom.dll')
        put(self.v3p / 'chain_dll.txt', b'v3mod_framework.dll\n')
        # Plant Play.exe inside V3ModFramework/ even alongside a valid receipt.
        put(self.legacy / 'Play.exe', b'NEXT_PHASE_PLAY_EXE')

        r_apply = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_apply.returncode, v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        data = json.loads(r_apply.stdout)
        self.assertEqual(data['errors'][0]['code'], 'v3mf_contains_current_binaries')
        self.assertTrue(self.legacy.exists())
        self.assertEqual((self.legacy / 'Play.exe').read_bytes(), b'NEXT_PHASE_PLAY_EXE')
        with self.assertRaisesRegex(ValueError, 'Play.exe'), rehearse(self.bin, self.package, self.previous):
            self.fail('rehearse accepted V3ModFramework containing Play.exe')

        # Remove Play.exe, plant V3TaskQueue.dll -> also refused.
        (self.legacy / 'Play.exe').unlink()
        put(self.legacy / 'V3TaskQueue.dll', b'NEXT_PHASE_TQ')
        r_tq = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_tq.returncode, v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertTrue(self.legacy.exists())

    def test_preflight_blocks_running_game_reparse_and_internal_backup_and_sandbox_rehearsal(self):
        make_release(self.bin, 'V3Performance', self.previous)
        self._setup_legacy_v3mf('chain', partner='custom.dll')
        put(self.v3p / 'chain_dll.txt', b'v3mod_framework.dll\n')

        # 1. Running victoria3.exe blocks preflight (exit 3).
        r_running = v3_migrate.run_plan(
            self.bin,
            package_dir=self.package,
            previous_sums=self.previous,
            backup_root=self.backup_root,
            process_checker=lambda _: True,
        )
        self.assertEqual(r_running['exit_code'], v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertEqual(r_running['errors'][0]['code'], 'victoria3_running')

        # 2. Backup root inside game directory is blocked (exit 3).
        r_in_game = v3_migrate.run_plan(
            self.bin,
            package_dir=self.package,
            previous_sums=self.previous,
            backup_root=self.game_dir / 'inside_backup',
            process_checker=lambda _: False,
        )
        self.assertEqual(r_in_game['exit_code'], v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertEqual(r_in_game['errors'][0]['code'], 'backup_inside_game_dir')

        # 3. Reparse point on V3ModFramework blocks preflight (exit 3).
        orig_reparse = v3_migrate._is_reparse_point
        with patch('scripts.v3_migrate._is_reparse_point',
                   side_effect=lambda p: True if Path(p).name == 'V3ModFramework' else orig_reparse(p)):
            r_rep = v3_migrate.run_plan(
                self.bin,
                package_dir=self.package,
                previous_sums=self.previous,
                backup_root=self.backup_root,
                process_checker=lambda _: False,
            )
        self.assertEqual(r_rep['exit_code'], v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertEqual(r_rep['errors'][0]['code'], 'reparse_point_detected')

        # 4. rehearse_migration runs full migration in disposable sandbox without touching self.bin.
        before = _tree_fingerprint(self.bin)
        with rehearse_migration(self.bin, self.package, self.previous) as (sandbox_bin, result):
            self.assertEqual(result['exit_code'], v3_migrate.EXIT_OK)
            self.assertFalse((sandbox_bin / 'V3ModFramework').exists())
            self.assertTrue((sandbox_bin / 'V3Performance/framework.ini').is_file())
        self.assertEqual(_tree_fingerprint(self.bin), before)

    def test_cross_root_without_target_root_resumes_on_repeat_apply(self):
        next_pkg = self.root / 'release_v3mf'
        make_release(next_pkg, 'V3ModFramework', next_pkg / 'SHA256SUMS.txt')
        for stop_point in ('after_S2_STAGE_AND_COPY', 'before_S3_VERSION_DLL'):
            with self.subTest(stop_point=stop_point):
                sub_root = self.root / f'xroot_{stop_point}'
                sub_bin = sub_root / 'game/binaries'
                sub_backup = sub_root / 'backups'
                put(sub_bin / 'victoria3.exe', b'inert')
                prev = sub_root / 'prev.txt'
                make_release(sub_bin, 'V3Performance', prev)
                put(sub_bin / 'V3Performance/framework.ini', b'player cross-root cfg')
                put(sub_bin / 'V3Performance/logs/run.log', b'log data')

                def crash_at(point, _state):
                    if point == stop_point:
                        raise v3_migrate._SimulatedInterrupt('simulated cross-root interrupt')

                # Omit target_root: inferred as V3ModFramework from package/SHA256SUMS.txt.
                with self.assertRaises(v3_migrate._SimulatedInterrupt):
                    v3_migrate.run_apply(
                        sub_bin,
                        package_dir=next_pkg,
                        previous_sums=prev,
                        backup_root=sub_backup,
                        process_checker=lambda _: False,
                        fault_hook=crash_at,
                    )
                self.assertTrue((sub_bin / 'V3ModFramework/.migration_state.json').is_file())
                self.assertTrue((sub_bin / 'V3Performance').exists())

                # Re-running the EXACT same `apply` command without --target-root must auto-resume!
                r_again = _run_migrate_cli([
                    'apply', '--binaries', str(sub_bin),
                    '--package', str(next_pkg), '--previous-sums', str(prev),
                    '--backup-root', str(sub_backup), '--json',
                ])
                self.assertEqual(r_again.returncode, v3_migrate.EXIT_OK, r_again.stdout + r_again.stderr)
                data = json.loads(r_again.stdout)
                self.assertEqual(data['phase'], 'COMPLETED')
                self.assertEqual(data['target_root'], 'V3ModFramework')
                self.assertFalse((sub_bin / 'V3Performance').exists())
                self.assertEqual((sub_bin / 'V3ModFramework/framework.ini').read_bytes(), b'player cross-root cfg')
                self.assertEqual((sub_bin / 'V3ModFramework/logs/run.log').read_bytes(), b'log data')

    def test_inplace_upgrade_preserves_modified_settings_and_blocks_unowned_managed_file(self):
        # 1. Player-edited menu asset under content_packs/v3mf.settings/ is backed up to .<sha256>.bak before overwrite.
        make_release(self.bin, 'V3Performance', self.previous)
        gui_rel = 'content_packs/v3mf.settings/gui/V3MFSettings.gui'
        edited_gui = b'PLAYER_EDITED_GUI_CONTENT'
        edited_sha = put(self.v3p / gui_rel, edited_gui)
        # Ensure incoming package has different content than previous install.
        put(self.package / 'V3Performance' / gui_rel, b'NEW_RELEASE_GUI_CONTENT')
        # Rebuild package SHA256SUMS.txt so hashes match modified package.
        pkg_lines = ['0' * 64 + '  release-runtime.zip']
        for item in MEMBERS:
            raw = (self.package / item).read_bytes()
            pkg_lines.append(f'{hashlib.sha256(raw).hexdigest()}  {item}')
        put(self.package / 'SHA256SUMS.txt', '\n'.join(pkg_lines).encode('utf-8'))

        # If target .bak already exists with different content, preflight MUST block without overwriting it.
        bak_path = self.v3p / f'V3MFSettings.gui.{edited_sha}.bak'
        put(bak_path, b'USER_PREEXISTING_BAK')
        r_bak_conflict = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_bak_conflict.returncode, v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertEqual(json.loads(r_bak_conflict.stdout)['errors'][0]['code'], 'resource_backup_conflict')
        self.assertEqual(bak_path.read_bytes(), b'USER_PREEXISTING_BAK')
        self.assertEqual((self.v3p / gui_rel).read_bytes(), edited_gui)
        bak_path.unlink()

        # Once .bak slot is free, in-place upgrade preserves player GUI as .<sha256>.bak and installs new release.
        r_ok = _run_migrate_cli([
            'apply', '--binaries', str(self.bin),
            '--package', str(self.package), '--previous-sums', str(self.previous),
            '--backup-root', str(self.backup_root), '--json',
        ])
        self.assertEqual(r_ok.returncode, v3_migrate.EXIT_OK, r_ok.stdout + r_ok.stderr)
        self.assertEqual(bak_path.read_bytes(), edited_gui)
        self.assertEqual((self.v3p / gui_rel).read_bytes(), b'NEW_RELEASE_GUI_CONTENT')

        # 2. Unverified managed file (no --previous-sums or 13-file previous_sums + user plugin.json) MUST block in S0.
        sub_root = self.root / 'unowned_guard'
        sub_bin = sub_root / 'game/binaries'
        put(sub_bin / 'victoria3.exe', b'inert')
        prev13 = sub_root / 'prev13.txt'
        make_release(sub_bin, 'V3Performance', prev13, previous_count=13)
        unowned_plugin_json = sub_bin / 'V3Performance/plugins/v3_rendering/plugin.json'
        put(unowned_plugin_json, b'{"id": "user_custom_rendering"}')
        r_block = _run_migrate_cli([
            'apply', '--binaries', str(sub_bin),
            '--package', str(self.package), '--previous-sums', str(prev13),
            '--backup-root', str(sub_root / 'backups'), '--json',
        ])
        self.assertEqual(r_block.returncode, v3_migrate.EXIT_PREFLIGHT_BLOCKED)
        self.assertEqual(json.loads(r_block.stdout)['errors'][0]['code'], 'unowned_target_file')
        self.assertEqual(unowned_plugin_json.read_bytes(), b'{"id": "user_custom_rendering"}')
