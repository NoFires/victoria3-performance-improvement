"""Keep startup debug segments that would otherwise age out of a long replay."""

import hashlib
import re

if __package__:
    from .benchmark_errors import ErrorHistory, _read_segment
else:
    from benchmark_errors import ErrorHistory, _read_segment


def debug_logs(logs):
    """Exclude manual backups and unrelated debug files from run evidence."""
    return (p for p in logs.glob('debug*.log') if re.fullmatch(r'debug(?:\.\d+)?\.log', p.name))


def startup_logs(folder, meta):
    """Reopen exactly the same evidence for capture and offline verification."""
    root = folder / 'debug-startup'
    manifest = meta.get('startup_log_sha256', [])
    if not isinstance(manifest, list):
        raise ValueError('Invalid startup log manifest')
    paths = [root / f'{index:06d}.log' for index in range(len(manifest))]
    if sorted(root.glob('*.log')) != paths:
        raise ValueError('Incomplete startup log history')
    for path, expected in zip(paths, manifest, strict=True):
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError('Startup log digest mismatch')
    return paths


class BenchmarkHistory(ErrorHistory):
    """Poll with the existing error collector. Never keep a file open across rotations."""

    def __init__(self, folder):
        super().__init__(folder)
        self.startup = {}
        self.seen = set()
        self.unconfirmed = set()

    def poll(self):
        super().poll()
        for path in debug_logs(self.folder / 'logs'):
            try:
                stat = path.stat()
                # The active file may acquire errors before rotation. Only a
                # closed segment or a file retained at exit can confirm its tail.
                key = stat.st_ino, stat.st_size, stat.st_mtime_ns
                if key in self.seen:
                    continue
                self.unconfirmed.add(stat.st_ino)
                if path.name == 'debug.log':
                    continue
                # The Windows reader allows the game to rename the file during the read.
                data = _read_segment(path)
                if path.stat().st_ino != stat.st_ino or len(data) != stat.st_size:
                    continue
                self.seen.add(key)
                self.unconfirmed.discard(stat.st_ino)
            except OSError:
                continue  # Retry transient renames. Missing evidence still fails validation.
            if any(token in data for token in (b'Selected adapter:', b'Selected device:', b' worker threads',
                                               b'Mounted Data:', b'DLC:', b'Mod:',
                                               b'Could not find item in store backend.')):
                self.startup[stat.st_ino] = data

    def seal_startup(self, meta):
        retained = {path.stat().st_ino for path in debug_logs(self.folder / 'logs')}
        if 0 in self.unconfirmed or self.unconfirmed - retained:
            raise ValueError('Incomplete startup log history: lost debug rotation')
        root = self.folder / 'debug-startup'
        hashes = []
        for identity, data in self.startup.items():
            if identity in retained:
                continue
            root.mkdir(exist_ok=True)
            with (root / f'{len(hashes):06d}.log').open('xb') as output:
                output.write(data)
            hashes.append(hashlib.sha256(data).hexdigest())
        meta['startup_log_sha256'] = hashes
