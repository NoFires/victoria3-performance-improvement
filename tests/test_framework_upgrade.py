"""Rehearse the next layout with inert release files and a disposable Steam profile."""

import hashlib
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from scripts.rehearse_upgrade import rehearse
from tests.test_release_archive import MEMBERS
from tests.test_steam_launch import _escape_vdf, _make_steam, _run, _sample_vdf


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
