"""Check a standard release upgrade in a disposable tree. Never publish it."""

import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import tempfile


CURRENT = 'V3Performance'
FRAMEWORK = 'V3ModFramework'
ENTRY = Path('version.dll')
RECEIPT = Path(FRAMEWORK) / 'install_receipt.json'
CHAIN = Path(CURRENT) / 'chain_dll.txt'
# Keep the historical standard layouts explicit. A checksum alone does not
# confer ownership of an arbitrary player file under the same directory.
RETIRED = {'V3Performance.dll', 'V3Memory.dll', 'V3Scheduler.dll'}
BASE = RETIRED | {'Play.exe', 'V3TaskQueue.dll', '设置Steam一键启动.cmd',
                  'Setup_Steam_Launch.cmd', 'setup_steam_launch.ps1'}
WITH_HOST = BASE | {'V3ModFramework.dll'}
WITH_MENU = WITH_HOST | {'content_packs/v3mf.settings/gui/V3MFSettings.gui',
                         'content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml',
                         'content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml'}
OFFICIAL = ('v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics')
FULL = (WITH_MENU - RETIRED) | {f'plugins/{plugin}/{file}' for plugin in OFFICIAL
                               for file in ('plugin.json', plugin + '.dll')}
# Exact 14 reserved DLL filenames (case-insensitive) synced across version_chain.hpp,
# deploy.ps1, v3mf_manager.py, v3_migrate.py, and rehearse_upgrade.py.
RESERVED = {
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
CURRENT_INSTALL_MARKERS = {'play.exe', 'v3taskqueue.dll'}


def _regular(path, directory=False):
    info = path.lstat()
    check = stat.S_ISDIR if directory else stat.S_ISREG
    if not check(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f'Unexpected file type or link: {path}')
    return path


def _digest(path):
    with _regular(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def _manifest(sums, *, historical=False):
    files = {}
    root = None
    members = set()
    for line in _regular(sums).read_text(encoding='utf-8-sig').splitlines():
        digest, _, name = line.partition('  ')
        if not re.fullmatch('[a-fA-F0-9]{64}', digest):
            raise ValueError('Invalid SHA256SUMS.txt line')
        if re.fullmatch(r'[^\\/]+\.zip', name):
            continue
        if name != 'version.dll':
            folder, _, relative = name.partition('/')
            if folder not in (CURRENT, FRAMEWORK) or (root and folder != root) or relative not in FULL | RETIRED:
                raise ValueError(f'Invalid release path: {name}')
            root = folder
            members.add(relative)
        if Path(name) in files:
            raise ValueError(f'Duplicate release path: {name}')
        files[Path(name)] = digest.lower()
    layouts = (BASE, WITH_HOST, WITH_MENU, FULL) if historical and root == CURRENT else (FULL,)
    if ENTRY not in files or members not in layouts:
        raise ValueError('Incomplete standard release')
    return root, files


def _release_file(base, relative):
    for directory in reversed(relative.parents):
        _regular(base / directory, directory=True)
    path = _regular(base / relative)
    if not path.stat().st_size:
        raise ValueError(f'Empty release file: {relative}')
    return path


def _legacy_partner(binaries, previous):
    legacy_dir = _regular(binaries / FRAMEWORK, directory=True)
    for item in legacy_dir.iterdir():
        if item.name.lower() in CURRENT_INSTALL_MARKERS:
            raise ValueError(f'V3ModFramework contains current installation binary: {item.name}')
    receipt = json.loads(_regular(binaries / RECEIPT).read_text(encoding='utf-8-sig'))
    mode, entry = ('chain', 'v3mod_framework.dll') if previous else ('standalone', 'version.dll')
    if (not isinstance(receipt, dict) or receipt.get('schema_version') != 1 or receipt.get('mode') != mode
            or receipt.get('installed_dll_name') != entry
            or receipt.get('installed_dll_sha256') != _digest(binaries / entry)):
        raise ValueError('Unverified legacy framework installation')
    if previous and _regular(binaries / CHAIN).read_text(encoding='utf-8-sig').strip().lower() != entry:
        raise ValueError('Legacy chain has changed')
    partner = receipt.get('chained_next_dll') or receipt.get('previous_chain_dll_txt')
    if receipt.get('backed_up_version_orig') and (not partner or partner != receipt.get('backup_version_orig_name')):
        raise ValueError('Unverified legacy backup')
    if partner and (not isinstance(partner, str) or partner != partner.strip() or '\n' in partner):
        raise ValueError('Invalid legacy chain target')
    return partner


def _check_chain(binaries, config):
    if not config.exists():
        return
    if _regular(config).stat().st_size > 4096:
        raise ValueError('Oversized chain configuration')
    text = config.read_text(encoding='utf-8-sig')
    if '\x00' in text:
        raise ValueError('Invalid chain configuration')
    for line in text.splitlines():
        name = line.strip()
        if not name or name.startswith('#'):
            continue
        if (not re.fullmatch(r'[^\\/:*?"<>|\x00-\x1f]{1,124}\.dll', name, re.I)
                or '..' in name or name.lower() in RESERVED):
            raise ValueError('Invalid chain target')
        _regular(binaries / name)
        return


def _copy(source, destination, digest):
    if destination.exists():
        if not destination.is_file() or _digest(destination) != digest:
            raise ValueError(f'File conflict: {destination}')
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)
    if _digest(destination) != digest:
        raise ValueError(f'Checksum mismatch: {source}')


def _preserve(source, destination, managed, incoming):
    _regular(source, directory=True)
    destination.mkdir(exist_ok=True)
    for item in source.iterdir():
        if item in managed:
            continue
        target = destination / item.name
        if target in incoming:
            raise ValueError(f'Unowned release file conflict: {item}')
        if item.is_dir():
            _preserve(item, target, managed, incoming)
        else:
            _copy(item, target, _digest(item))


@contextmanager
def rehearse(binaries, package, previous_sums=None):
    """Read trusted release checksums, verify ownership, and yield only a verified copy."""
    _regular(binaries, directory=True)
    _regular(package, directory=True)
    root, release = _manifest(package / 'SHA256SUMS.txt')
    if (binaries / 'plugins/V3PerformanceLoader.dll').exists():
        raise ValueError('Standard release cannot replace a plugin entry')
    previous, old = _manifest(previous_sums, historical=True) if previous_sums else (None, {})
    for name in (CURRENT, FRAMEWORK):
        if (binaries / name).exists():
            _regular(binaries / name, directory=True)
    if previous != CURRENT and (binaries / CURRENT).exists():
        raise ValueError('Unverified V3Performance directory')
    if previous == FRAMEWORK and (binaries / RECEIPT).exists():
        raise ValueError('Ambiguous current and legacy installations')
    managed = set()
    for relative, digest in old.items():
        if _digest(_release_file(binaries, relative)) != digest:
            raise ValueError(f'Installed release changed: {relative}')
        managed.add(binaries / relative)
    partner = None
    legacy = previous != FRAMEWORK and (binaries / FRAMEWORK).exists()
    if legacy:
        if not (binaries / RECEIPT).is_file():
            raise ValueError('Unidentified V3ModFramework directory')
        partner = _legacy_partner(binaries, previous)
        managed.update((binaries / RECEIPT, binaries / CHAIN))
    elif not previous and (binaries / ENTRY).exists():
        raise ValueError('Unknown version.dll')

    with tempfile.TemporaryDirectory(prefix='v3-upgrade-') as tmp:
        stage = Path(tmp) / 'binaries'
        for relative, digest in release.items():
            _copy(_release_file(package, relative), stage / relative, digest)
        if partner:
            with (stage / root / 'chain_dll.txt').open('x', encoding='utf-8') as stream:
                stream.write(partner + '\n')
        incoming = {stage / name for name in release}
        if previous:
            _preserve(binaries / previous, stage / root, managed, incoming)
        if legacy:
            _preserve(binaries / FRAMEWORK, stage / root, managed, incoming)
        _check_chain(binaries, stage / root / 'chain_dll.txt')
        yield stage


@contextmanager
def rehearse_migration(binaries, package=None, previous_sums=None, *,
                       target_root=None, legacy_loader_sha256=None, legacy_loader_sums=None,
                       preserve_version_dll_as=None):
    """Clone binaries into a disposable sandbox and run the full 5-phase v3_migrate engine."""
    try:
        from scripts import v3_migrate
    except ImportError:
        import v3_migrate  # type: ignore[no-redef]

    _regular(binaries, directory=True)
    with tempfile.TemporaryDirectory(prefix='v3-migrate-rehearse-') as tmp:
        sandbox_root = Path(tmp) / 'game'
        sandbox_bin = sandbox_root / 'binaries'
        backup_root = Path(tmp) / 'backups'
        shutil.copytree(binaries, sandbox_bin, symlinks=True)
        result = v3_migrate.run_apply(
            sandbox_bin,
            target_root=target_root,
            package_dir=package,
            previous_sums=previous_sums,
            legacy_loader_sha256=legacy_loader_sha256,
            legacy_loader_sums=legacy_loader_sums,
            backup_root=backup_root,
            preserve_version_dll_as=preserve_version_dll_as,
        )
        yield sandbox_bin, result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binaries', type=Path)
    parser.add_argument('package', type=Path, help='Unpacked release with trusted SHA256SUMS.txt')
    parser.add_argument('--previous-sums', type=Path, help='Installed release SHA256SUMS.txt')
    parser.add_argument('--migrate-rehearsal', action='store_true',
                        help='Run full 5-phase v3_migrate rehearsal in a disposable clone')
    parser.add_argument('--legacy-loader-sha256', action='append', default=[],
                        help='Trusted SHA-256 hex for legacy plugins/V3PerformanceLoader.dll')
    parser.add_argument('--legacy-loader-sums', type=Path, default=None,
                        help='SHA256SUMS.txt containing legacy plugins/V3PerformanceLoader.dll')
    parser.add_argument('--json', action='store_true', dest='as_json',
                        help='Emit JSON result when --migrate-rehearsal is set')
    args = parser.parse_args()
    try:
        if args.migrate_rehearsal:
            with rehearse_migration(
                args.binaries,
                args.package,
                args.previous_sums,
                legacy_loader_sha256=args.legacy_loader_sha256,
                legacy_loader_sums=args.legacy_loader_sums,
            ) as (_, result):
                if args.as_json:
                    print(json.dumps(result, ensure_ascii=False, indent=2))
                else:
                    print(f"Rehearsal status={result['status']} exit_code={result['exit_code']}. No changes made.")
                raise SystemExit(int(result['exit_code']))
        with rehearse(args.binaries, args.package, args.previous_sums) as staged:
            print(f'Verified {sum(p.is_file() for p in staged.rglob("*"))} files. No changes made.')
    except (OSError, ValueError) as error:
        parser.error(str(error))
