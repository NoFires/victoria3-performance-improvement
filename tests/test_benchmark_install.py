"""Exercise benchmark preflight with synthetic packages and no game installation."""

from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from benchmark_install import MODULES, resolve_exe, verify_install
from tests.test_release_archive import MEMBERS
import v3


HOST = Path('version.dll')
SHARED = tuple(Path('V3Performance') / name for name in (
    'Play.exe', 'V3Performance.dll', 'V3TaskQueue.dll', 'V3Scheduler.dll',
    'V3Memory.dll'))
FRAMEWORK = Path('V3Performance/V3ModFramework.dll')
NOTICE = Path('V3Performance/MinHook-LICENSE.txt')


class BenchmarkInstallTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.enterContext(patch.object(v3, 'ROOT', self.root))
        self.enterContext(patch.object(v3, 'check_game', side_effect=AssertionError))
        self.folder = self.root / '测试 Game/binaries'
        self.folder.mkdir(parents=True)
        self.exe = self.folder / 'victoria3.exe'
        self.exe.write_bytes(b'fixture')
        for relative in (HOST, *SHARED):
            file = self.root / 'dist' / relative
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(relative.as_posix().encode())

    def install(self):
        shutil.copytree(self.root / 'dist', self.folder, dirs_exist_ok=True)

    def test_game_paths(self):
        with patch.object(v3, 'EXE', self.exe):
            for src in (None, self.folder.parent, self.folder, self.exe):
                self.assertEqual(resolve_exe(src), self.exe)
            other = self.folder / 'launcher.exe'
            other.touch()
            for src in (other, self.root, self.root / 'missing/victoria3.exe'):
                with self.subTest(path=src), self.assertRaisesRegex(ValueError, 'victoria3.exe'):
                    resolve_exe(src)

    def test_bare_game_only_for_baseline(self):
        self.assertEqual(verify_install(self.exe, tuned=False), {})
        with self.assertRaisesRegex(ValueError, 'version.dll'):
            verify_install(self.exe, tuned=True)

    def test_official_plugin_layout(self):
        dist = self.root / 'dist'
        self.assertCountEqual([p.as_posix() for p in MODULES], MEMBERS)
        for path in SHARED:
            (dist / path).unlink()
        for path in MODULES:
            (dist / path).parent.mkdir(parents=True, exist_ok=True)
            (dist / path).write_bytes(path.as_posix().encode())
        self.install()
        files = verify_install(self.exe, tuned=True)
        self.assertEqual(len(files), 20)
        self.assertEqual(len({v for k, v in files.items() if k.endswith('plugin.json')}), 5)
        self.assertEqual(verify_install(self.exe, tuned=False), files)
        for path in MODULES:
            installed = self.folder / path
            installed.unlink()
            with self.subTest(missing=path), self.assertRaises(ValueError):
                verify_install(self.exe, tuned=True)
            installed.write_bytes(b'changed')
            with self.subTest(changed=path), self.assertRaises(ValueError):
                verify_install(self.exe, tuned=True)
            shutil.copyfile(dist / path, installed)
        for root in (dist, self.folder):
            stale = root / 'V3Performance/V3Memory.dll'
            stale.write_bytes(b'old')
            with self.subTest(root=root), self.assertRaisesRegex(ValueError, '混装'):
                verify_install(self.exe, tuned=True)
            stale.unlink()

    def test_empty_or_foreign_entry_rejected_for_either_run(self):
        host = self.folder / HOST
        for candidate in (b'', b'another loader'):
            host.write_bytes(candidate)
            for tuned in (False, True):
                with self.subTest(tuned=tuned), self.assertRaisesRegex(ValueError, 'version.dll'):
                    verify_install(self.exe, tuned=tuned)
                self.assertEqual(host.read_bytes(), candidate)

    def test_verify_every_file_against_build(self):
        self.install()
        expected = {str(p): v3.digest(self.folder / p) for p in (HOST, *SHARED)}
        for tuned in (False, True):
            self.assertEqual(verify_install(self.exe, tuned=tuned), expected)
            for relative in (HOST, *SHARED):
                file = self.folder / relative
                original = file.read_bytes()
                file.write_bytes(b'X' * len(original))
                with self.subTest(file=relative, tuned=tuned), self.assertRaises(ValueError):
                    verify_install(self.exe, tuned=tuned)
                file.unlink()
                with self.subTest(missing=relative, tuned=tuned), self.assertRaises(ValueError):
                    verify_install(self.exe, tuned=tuned)
                file.write_bytes(original)
        (self.root / 'dist' / SHARED[0]).unlink()
        with self.assertRaisesRegex(ValueError, 'Play.exe'):
            verify_install(self.exe, tuned=True)

    def test_legacy_notice_must_match_on_both_sides(self):
        notice = self.root / 'dist' / NOTICE
        notice.write_bytes(b'legacy notice')
        self.install()
        installed = self.folder / NOTICE
        expected = {str(p): v3.digest(self.folder / p) for p in (HOST, *SHARED, NOTICE)}
        for tuned in (False, True):
            self.assertEqual(verify_install(self.exe, tuned=tuned), expected)
            for path in (notice, installed):
                path.write_bytes(b'changed')
                with self.subTest(changed=path, tuned=tuned), self.assertRaisesRegex(ValueError, 'MinHook'):
                    verify_install(self.exe, tuned=tuned)
                path.unlink()
                with self.subTest(missing=path, tuned=tuned), self.assertRaisesRegex(ValueError, 'MinHook'):
                    verify_install(self.exe, tuned=tuned)
                path.write_bytes(b'legacy notice')

    def test_optional_framework_must_match_and_reject_leftover(self):
        leftover = self.folder / FRAMEWORK
        leftover.parent.mkdir(parents=True, exist_ok=True)
        leftover.write_bytes(b'leftover')
        for tuned in (False, True):
            with self.subTest(leftover=True, tuned=tuned), self.assertRaisesRegex(ValueError, 'version.dll'):
                verify_install(self.exe, tuned=tuned)
        leftover.unlink()
        leftover.parent.rmdir()

        framework = self.root / 'dist' / FRAMEWORK
        framework.write_bytes(b'framework')
        self.install()
        installed = self.folder / FRAMEWORK
        expected = {str(p): v3.digest(self.folder / p) for p in (HOST, *SHARED, FRAMEWORK)}
        for tuned in (False, True):
            self.assertEqual(verify_install(self.exe, tuned=tuned), expected)
            for path in (framework, installed):
                path.write_bytes(b'tampered')
                with self.subTest(changed=path, tuned=tuned), self.assertRaisesRegex(ValueError, 'V3ModFramework'):
                    verify_install(self.exe, tuned=tuned)
                path.unlink()
                with self.subTest(missing=path, tuned=tuned), self.assertRaisesRegex(ValueError, 'V3ModFramework'):
                    verify_install(self.exe, tuned=tuned)
                path.write_bytes(b'framework')

    def test_refuse_pending_token_without_consuming_it(self):
        self.install()
        token = self.folder / 'V3Performance/.launch_armed'
        token.write_bytes(b'pending')
        for tuned in (False, True):
            with self.assertRaisesRegex(ValueError, 'launch_armed'):
                verify_install(self.exe, tuned=tuned)
            self.assertEqual(token.read_bytes(), b'pending')
