"""Preserve closed Victoria 3 error logs across a bounded rotation."""
from collections import Counter
import hashlib
import os
import re


# The game renames a closed log again on the next rotation. Windows' default
# open() denies that rename while the collector is reading the previous file.
def _read_segment(path):
    if os.name != 'nt':
        return path.read_bytes()
    import ctypes
    from ctypes import wintypes
    import msvcrt

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    create = kernel.CreateFileW
    create.restype = wintypes.HANDLE
    create.argtypes = (wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                       wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE)
    # GENERIC_READ, FILE_SHARE_READ | WRITE | DELETE, OPEN_EXISTING
    handle = create(str(path), 0x80000000, 7, None, 3, 0, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        fd = msvcrt.open_osfhandle(handle, os.O_RDONLY | os.O_BINARY)
    except OSError:
        kernel.CloseHandle(wintypes.HANDLE(handle))
        raise
    with os.fdopen(fd, 'rb') as stream:
        return stream.read()


class _LostRotation(ValueError):
    pass


def _rotated(folder):
    # Oldest first. A missing middle file cannot be distinguished from a lost rotation.
    paths = {}
    for path in (folder / 'logs').glob('error*.log'):
        if path.name == 'error.log':
            continue
        match = re.fullmatch(r'error\.([1-5])\.log', path.name)
        if not match:
            raise ValueError('Unexpected error log name')
        paths[int(match[1])] = path
    if sorted(paths) != list(range(1, len(paths) + 1)):
        raise ValueError('Missing error log segment')
    return [paths[i] for i in range(len(paths), 0, -1)]


def _snapshot(folder):
    result = {}
    for path in _rotated(folder):
        st = path.stat()
        key = (st.st_ino, st.st_mtime_ns, st.st_size)
        if not st.st_ino or key in result:
            raise ValueError('Ambiguous error log file identity')
        result[key] = path
    return result


def _archive(folder, index):
    return folder / 'error-history' / f'{index:06d}.log'


class ErrorHistory:
    def __init__(self, folder):
        self.folder = folder
        self.tail = []
        self.digests = []
        self.failure = None

    def poll(self):
        # Never hold the active log open. A rename in progress can be retried
        # at the next poll. finish() requires a complete, stable snapshot.
        if self.failure:
            return
        try:
            self._capture()
        except (FileNotFoundError, PermissionError):
            pass
        except (_LostRotation, OSError) as exc:
            # A failed archive must not leave a running game unattended.
            self.failure = str(exc) or 'Error log archive failed'
        except ValueError:
            pass  # transient file numbering or identity change during rename

    def _capture(self):
        files = _snapshot(self.folder)
        keys = list(files)
        if keys == self.tail:
            return
        if not self.tail:
            if len(keys) >= 5:
                raise _LostRotation('First five error logs already rotated before collection')
            overlap = 0
        else:
            # Different segments may contain byte-for-byte identical errors.
            if len(keys) < len(self.tail):
                raise ValueError('Incomplete error log rotation')
            if self.tail[-1] not in keys:
                raise _LostRotation('Lost error log rotation')
            overlap = keys.index(self.tail[-1]) + 1
            if keys[:overlap] != self.tail[-overlap:]:
                raise ValueError('Discontinuous error log history')
        chunks = [_read_segment(files[key]) for key in keys[overlap:]]
        if list(_snapshot(self.folder)) != keys:
            raise ValueError('Error logs changed during capture')
        (self.folder / 'error-history').mkdir(exist_ok=True)
        for i, data in enumerate(chunks, len(self.digests)):
            _archive(self.folder, i).write_bytes(data)
        self.digests.extend(hashlib.sha256(data).hexdigest() for data in chunks)
        self.tail = keys

    def finish(self):
        if self.failure:
            raise ValueError(self.failure)
        self._capture()
        active = self.folder / 'logs/error.log'
        if not active.is_file():
            raise ValueError('Missing error.log')
        return [*self.digests, hashlib.sha256(active.read_bytes()).hexdigest()]


def read_errors(folder, manifest):
    active = folder / 'logs/error.log'
    recent = [*_rotated(folder), active]
    if manifest is None:
        if len(recent) > 5 or (folder / 'error-history').exists():
            raise ValueError('Cannot verify complete error logs without a manifest')
        paths = recent
    else:
        if not isinstance(manifest, list) or len(recent) != min(6, len(manifest)):
            raise ValueError('Incomplete error log manifest')
        # Each closed file was archived, even the five still visible in logs/.
        # Check the count too: consecutive rotations can have identical contents.
        closed = [_archive(folder, i) for i in range(len(manifest) - 1)]
        if sorted((folder / 'error-history').glob('*.log')) != closed:
            raise ValueError('Incomplete error log history')
        # Retained rotations exist in two places. Verify both copies but
        # count each line only once, including byte-identical rotations.
        first_recent = len(manifest) - len(recent)
        for i, path in enumerate(closed[first_recent:], first_recent):
            if hashlib.sha256(path.read_bytes()).hexdigest() != manifest[i]:
                raise ValueError('Archived error log digest mismatch')
        paths = closed[:first_recent] + recent
    errors = Counter()
    for i, path in enumerate(paths):
        if not path.is_file():
            raise ValueError('Missing error log segment')
        data = path.read_bytes()
        if manifest is not None and hashlib.sha256(data).hexdigest() != manifest[i]:
            raise ValueError('Error log digest mismatch')
        for line in data.decode('utf8', errors='replace').splitlines():
            errors[re.sub(r'^\[\d+:\d+:\d+\]', '', line)] += 1
    return errors
