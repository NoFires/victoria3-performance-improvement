"""Package the portable chain build from the project root without local install data."""

import argparse
import hashlib
from pathlib import Path
import re
import stat
import tempfile
import zipfile


ROOT_FILES = ('README-CHAIN.md', 'LICENSE', 'install_chain.ps1', 'chain_binding.ps1',
              'Install.cmd', 'Uninstall.cmd')
SHARED = ('V3Performance/Play.exe', 'V3Performance/V3Performance.dll',
          'V3Performance/V3Scheduler.dll', 'V3Performance/V3TaskQueue.dll',
          'V3Performance/V3Memory.dll')
CHAIN = Path('dist-chain')
BUILT_ENTRY = Path('.local/chain-build/version.dll')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check_path(path):
    for part in (*reversed(path.parents), path):
        try:
            info = part.lstat()
        except FileNotFoundError:
            break
        if (stat.S_ISLNK(info.st_mode) or
                getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise ValueError(f'Unexpected link or reparse point: {part}')


def read(path):
    check_path(path)
    if not path.is_file() or not path.stat().st_size:
        raise ValueError(f'Missing or empty file: {path}')
    return path.read_bytes()


def collect():
    # Accept only the two expected directories, without recursively following any links.
    for folder, expected in (
        (CHAIN, {'V3Performance', 'version.dll', 'chain.sha256', 'standard.sha256'}),
        (CHAIN / 'V3Performance', {Path(name).name for name in SHARED}),
    ):
        check_path(folder)
        if not folder.is_dir() or {item.name for item in folder.iterdir()} != expected:
            raise ValueError(f'Missing or unexpected contents in {folder}')

    files = {name: read(Path(name)) for name in ROOT_FILES}
    payload = {name: read(CHAIN / name) for name in ('version.dll', *SHARED)}
    standard = read(Path('dist/version.dll'))
    if payload['version.dll'] == standard or payload['version.dll'] != read(BUILT_ENTRY):
        raise ValueError('Rebuild the portable entry with build_chain.ps1')
    for name in SHARED:
        for folder in ('dist', 'dist-plugin'):
            if payload[name] != read(Path(folder) / name):
                raise ValueError(f'Shared file differs from {folder}: {name}')
    for notice in (files['LICENSE'], read(Path('third_party/minhook/LICENSE.txt'))):
        if not notice.strip() or notice not in payload['V3Performance/Play.exe']:
            raise ValueError('Missing embedded license in Play.exe')

    # Each line must exactly match one project file, including the LF terminator.
    # A legacy seventh line would disclose the original component's identity.
    manifest = read(CHAIN / 'chain.sha256')
    expected = [f'{digest(blob)}  {name}\n'.encode('ascii') for name, blob in payload.items()]
    if sorted(manifest.splitlines(keepends=True)) != sorted(expected):
        raise ValueError('Invalid six-file chain.sha256 manifest')
    reference = read(CHAIN / 'standard.sha256')
    if reference != digest(standard).encode('ascii'):
        raise ValueError('standard.sha256 does not match dist/version.dll')
    payload.update({'chain.sha256': manifest, 'standard.sha256': reference})
    files.update({f'dist-chain/{name}': blob for name, blob in payload.items()})
    return files


def package(version):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._+-]*', version):
        raise ValueError(f'Invalid release version: {version!r}')
    out = Path('release_out') / f'V3Performance-{version}-chain-win64-v3-1.15.3.zip'
    check_path(out)
    files = collect()
    out.parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as temp:
        staged = Path(temp) / out.name
        with zipfile.ZipFile(staged, 'w') as zf:
            for name, data in files.items():
                # Keep local paths, file times and filesystem permissions out of the ZIP.
                zf.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED, compresslevel=9)
        with zipfile.ZipFile(staged) as zf:
            if zf.namelist() != list(files) or any(zf.read(k) != v for k, v in files.items()):
                raise ValueError('Chain archive verification failed')
        staged.replace(out)
    return out


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('version')
    try:
        archive = package(parser.parse_args().version)
    except (ValueError, OSError, zipfile.BadZipFile) as error:
        parser.exit(1, f'Chain packaging failed: {error}\n')
    print(f'{digest(archive.read_bytes())}  {archive.name}')
