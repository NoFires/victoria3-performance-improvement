"""Exercise benchmark preflight with synthetic packages and no game installation."""

from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from benchmark_install import resolve_exe, verify_install
import v3


HOST = Path('version.dll')
SHARED = tuple(Path('V3Performance') / name for name in (
    'Play.exe', 'V3Performance.dll', 'V3TaskQueue.dll', 'V3Scheduler.dll',
    'V3Memory.dll', 'MinHook-LICENSE.txt'))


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
                file.write_bytes(original)
        (self.root / 'dist' / SHARED[0]).unlink()
        with self.assertRaisesRegex(ValueError, 'Play.exe'):
            verify_install(self.exe, tuned=True)

    def test_refuse_pending_token_without_consuming_it(self):
        self.install()
        token = self.folder / 'V3Performance/.launch_armed'
        token.write_bytes(b'pending')
        for tuned in (False, True):
            with self.assertRaisesRegex(ValueError, 'launch_armed'):
                verify_install(self.exe, tuned=tuned)
            self.assertEqual(token.read_bytes(), b'pending')
