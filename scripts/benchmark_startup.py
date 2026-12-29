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
        self.pending = {'renderer', 'workers', 'mods'}

    def poll(self):
        super().poll()
        for path in debug_logs(self.folder / 'logs'):
            # After startup read only newly closed segments, including the final
            # version of the first one. Avoid rescanning a growing file every second.
            if path.name == 'debug.log' and not self.pending:
                continue
            try:
                stat = path.stat()
                key = stat.st_ino, stat.st_size, stat.st_mtime_ns
                if not stat.st_size or key in self.seen:
                    continue
                # The Windows reader allows the game to rename the file during the read.
                data = _read_segment(path)
                if path.stat().st_ino != stat.st_ino:
                    continue
                self.seen.add(key)
            except OSError:
                continue  # Retry transient renames. Missing evidence still fails validation.
            # Keep the complete segment so the DLC/Mod block cannot be stitched
            # together from unrelated records. Refresh it as the active file grows.
            renderer = b'Selected adapter:' in data or b'Selected device:' in data
            if renderer or any(token in data for token in (b' worker threads', b'Mounted Data:', b'DLC:',
                                                           b'Mod:', b'Could not find item in store backend.')):
                self.startup[stat.st_ino] = data
                if renderer:
                    self.pending.discard('renderer')
                if data.count(b' worker threads') >= 2:
                    self.pending.discard('workers')
                if b'Mod:' in data:
                    self.pending.discard('mods')

    def seal_startup(self, meta):
        # Retained segments remain in logs/. Never count a prefix twice if the
        # file has grown or been renamed since the most recent poll.
        retained = [path.read_bytes() for path in debug_logs(self.folder / 'logs')]
        root = self.folder / 'debug-startup'
        hashes = []
        for data in self.startup.values():
            if any(current.startswith(data) for current in retained):
                continue
            root.mkdir(exist_ok=True)
            with (root / f'{len(hashes):06d}.log').open('xb') as output:
                output.write(data)
            hashes.append(hashlib.sha256(data).hexdigest())
        meta['startup_log_sha256'] = hashes
