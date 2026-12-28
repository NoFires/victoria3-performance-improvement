"""Exercise packaging with inert fixtures. No game or installed files are used."""

from contextlib import chdir
import hashlib
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

import package_chain


SCRIPT = Path(package_chain.__file__).resolve()
OUT = Path('release_out/V3Performance-local-chain-win64-v3-1.15.3.zip')
CHAIN = Path('dist-chain')
MANIFEST = CHAIN / 'chain.sha256'


def checksum(blob):
    return hashlib.sha256(blob).hexdigest().encode('ascii')


class ChainPackageTest(unittest.TestCase):
    def setUp(self):
        local = SCRIPT.parents[1] / '.local'
        local.mkdir(exist_ok=True)
        temp = self.enterContext(tempfile.TemporaryDirectory(dir=local, prefix='package-chain-'))
        self.enterContext(chdir(temp))
        self.files = {name: name.encode() for name in (
            'README-CHAIN.md', 'LICENSE', 'Install.cmd', 'Uninstall.cmd',
            'install_chain.ps1', 'chain_binding.ps1')}
        self.files['LICENSE'] = b'MITNC-1.1\r\nfixture license\r\n'
        for name, blob in self.files.items():
            Path(name).write_bytes(blob)
        notice = Path('third_party/minhook/LICENSE.txt')
        notice.parent.mkdir(parents=True)
        notice.write_bytes(b'MinHook fixture license\n')
        self.shared = {
            'V3Performance/' + name: name.encode() for name in (
                'Play.exe', 'V3Performance.dll', 'V3Scheduler.dll', 'V3TaskQueue.dll', 'V3Memory.dll')}
        self.shared['V3Performance/Play.exe'] += self.files['LICENSE'] + notice.read_bytes()
        for folder in ('dist', 'dist-plugin', 'dist-chain'):
            (Path(folder) / 'V3Performance').mkdir(parents=True)
            for name, blob in self.shared.items():
                (Path(folder) / name).write_bytes(blob)
        Path('dist/version.dll').write_bytes(b'standard')
        package_chain.BUILT_ENTRY.parent.mkdir(parents=True)
        package_chain.BUILT_ENTRY.write_bytes(b'chain')
        self.manifest = b''.join(checksum(blob) + b'  ' + name.encode() + b'\n'
                                 for name, blob in {**self.shared, 'version.dll': b'chain'}.items())
        for name, blob in {'version.dll': b'chain', 'standard.sha256': checksum(b'standard'),
                           'chain.sha256': self.manifest, **self.shared}.items():
            (CHAIN / name).write_bytes(blob)
            self.files[f'dist-chain/{name}'] = blob

    def test_exact_archive_and_reproducibility(self):
        Path('version_orig.dll').write_bytes(b'local-only')
        Path('.chain-install').write_bytes(b'private record')
        result = subprocess.run([sys.executable, '-B', SCRIPT, 'local'], capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        original = OUT.read_bytes()
        self.assertEqual(result.stdout.strip(), checksum(original) + b'  ' + OUT.name.encode())
        with zipfile.ZipFile(OUT) as archive:
            self.assertEqual(len(archive.namelist()), 14)
            self.assertEqual({name: archive.read(name) for name in archive.namelist()}, self.files)
        self.assertEqual(package_chain.package('local').read_bytes(), original)

    def test_manifest_rejects_legacy_and_malformed_entries(self):
        lines = self.manifest.splitlines(keepends=True)
        for data in (checksum(b'private') + b'  version_orig.dll\n' + self.manifest,
                     self.manifest[:-1], self.manifest.replace(b'\n', b'\r\n'),
                     self.manifest.replace(b'  version.dll', b'  ../version.dll'),
                     b''.join(lines[:-1] + lines[:1]), b''.join(lines[1:])):
            MANIFEST.write_bytes(data)
            with self.assertRaisesRegex(ValueError, 'chain.sha256'):
                package_chain.package('local')
        self.assertFalse(OUT.parent.exists())

    def test_no_extra_files_or_directories(self):
        for name in ('version_orig.dll', 'V3Performance/.chain-install', 'V3Performance/v3perf_error.log'):
            path = CHAIN / name
            path.write_bytes(b'private')
            with self.assertRaisesRegex(ValueError, 'unexpected contents'):
                package_chain.package('local')
            path.unlink()
        (CHAIN / 'backup').mkdir()
        with self.assertRaisesRegex(ValueError, 'unexpected contents'):
            package_chain.package('local')

    def test_integrity_and_failure_preserve_previous_package(self):
        OUT.parent.mkdir()
        OUT.write_bytes(b'previous')
        for path, data in [
            ('dist/version.dll', b'chain'), ('dist/version.dll', b'other'),
            (package_chain.BUILT_ENTRY, b'unrelated'), ('LICENSE', b'other'),
            ('third_party/minhook/LICENSE.txt', b'other'), ('chain_binding.ps1', b''),
            ('dist-chain/standard.sha256', checksum(b'standard') + b'\nprivate'),
            ('dist-plugin/V3Performance/V3Scheduler.dll', b'other'),
            ('dist/V3Performance/Play.exe', b'other'),
            ('dist-chain/V3Performance/V3Memory.dll', b'other'),
        ]:
            path = Path(path)
            original = path.read_bytes()
            with self.subTest(path=path), self.assertRaises(ValueError):
                path.write_bytes(data)
                package_chain.package('local')
            path.write_bytes(original)
            self.assertEqual(OUT.read_bytes(), b'previous')
        with self.assertRaises(ValueError):
            package_chain.package('v1/../../other')
        with patch.object(zipfile.ZipFile, 'writestr', side_effect=OSError('disk full')):
            with self.assertRaises(OSError):
                package_chain.package('local')
        self.assertEqual(OUT.read_bytes(), b'previous')
        self.assertEqual(list(OUT.parent.iterdir()), [OUT])

    def test_reject_links_and_reparse_points(self):
        real_stat = Path.lstat
        OUT.parent.mkdir()
        OUT.write_bytes(b'previous')
        for target in (CHAIN, CHAIN / 'V3Performance', MANIFEST, Path('dist-plugin'),
                       package_chain.BUILT_ENTRY.parent, Path('Install.cmd'), OUT.parent, OUT):
            def fake_stat(path):
                if path == target:
                    if target == Path('Install.cmd'):
                        return SimpleNamespace(st_mode=stat.S_IFLNK)
                    return SimpleNamespace(st_mode=stat.S_IFDIR,
                                           st_file_attributes=stat.FILE_ATTRIBUTE_REPARSE_POINT)
                return real_stat(path)

            with self.subTest(target=target), patch.object(Path, 'lstat', fake_stat):
                with self.assertRaisesRegex(ValueError, 'link or reparse'):
                    package_chain.package('local')
                self.assertEqual(OUT.read_bytes(), b'previous')


if __name__ == '__main__':
    unittest.main()
