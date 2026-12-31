"""CPU selection and logged worker counts for 1.15.3 benchmark launches."""

import argparse
import ctypes
from ctypes import wintypes
import os
import re
from itertools import chain

if __package__:
    from .benchmark_startup import debug_logs, startup_logs
else:
    from benchmark_startup import debug_logs, startup_logs

WORKERS = re.compile(rb'(?m)^\[\d\d:\d\d:\d\d\]\[[\w.]+:\d+\]: Spawning (\d+) (normal|below normal) worker threads\r?$')
THREAD_FIELDS = ('taskthreads_requested', 'taskthreads', 'cpus', 'worker_counts')


def recommended_hybrid_taskthreads(phys_p, phys_e):
    """Match src/performance/scheduling/topology.hpp hybrid P+E core sizing (0 = keep default)."""
    if phys_p < 4 or phys_e < 4:
        return 0
    return min(phys_p + phys_e - 1, ((phys_p + phys_e // 2) * 5 - 1) // 4)


def parse_cpu_sets_hybrid_taskthreads(raw):
    """Parse SYSTEM_CPU_SET_INFORMATION bytes into a hybrid P+E taskthreads recommendation."""
    if not raw:
        return None
    cores = {}
    offset = 0
    while offset + 8 <= len(raw):
        rec_size = int.from_bytes(raw[offset:offset + 4], 'little')
        rec_type = int.from_bytes(raw[offset + 4:offset + 8], 'little')
        if rec_size < 8 or offset + rec_size > len(raw):
            return None
        if rec_type == 0 and rec_size >= 20:
            group = int.from_bytes(raw[offset + 12:offset + 14], 'little')
            core_idx = raw[offset + 15]
            eff = raw[offset + 18]
            flags = raw[offset + 19]
            # Do not exclude Parked (flags & 0x1): Win11 parks idle cores dynamically and wakes them under load.
            allocated = bool(flags & 0x2)
            allocated_to_me = bool(flags & 0x4)
            if not allocated or allocated_to_me:
                key = (group, core_idx)
                prev = cores.get(key)
                if prev is None or eff > prev:
                    cores[key] = eff
        offset += rec_size
    if offset != len(raw) or len(set(cores.values())) < 2:
        return None
    top = max(cores.values())
    phys_p = sum(1 for eff in cores.values() if eff == top)
    phys_e = sum(1 for eff in cores.values() if eff < top)
    rec = recommended_hybrid_taskthreads(phys_p, phys_e)
    return rec or None


def query_cpu_sets_raw():
    """Query SYSTEM_CPU_SET_INFORMATION bytes for the current process on Windows."""
    if os.name != 'nt':
        return None
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    get_cpu_sets = getattr(k32, 'GetSystemCpuSetInformation', None)
    if get_cpu_sets is None:
        return None
    k32.GetCurrentProcess.argtypes = []
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    get_cpu_sets.argtypes = [ctypes.c_void_p, wintypes.ULONG, ctypes.POINTER(wintypes.ULONG),
                             wintypes.HANDLE, wintypes.ULONG]
    get_cpu_sets.restype = wintypes.BOOL
    proc = k32.GetCurrentProcess()
    size = wintypes.ULONG(0)
    get_cpu_sets(None, 0, ctypes.byref(size), proc, 0)
    if not size.value:
        return None
    buf = ctypes.create_string_buffer(size.value)
    if not get_cpu_sets(buf, size.value, ctypes.byref(size), proc, 0):
        return None
    return buf.raw[:size.value]


def resolve_hybrid_taskthreads():
    """Return the hybrid taskthreads basis, not the number of worker threads."""
    return parse_cpu_sets_hybrid_taskthreads(query_cpu_sets_raw())


def _valid_basis(value):
    return type(value) is int and 4 <= value <= 2147483647


def parse_taskthreads(raw):
    if raw == 'auto':
        return 'auto'
    try:
        val = int(raw)
    except ValueError as exc:
        raise argparse.ArgumentTypeError('expected "auto" or integer >= 4') from exc
    if not _valid_basis(val):
        raise argparse.ArgumentTypeError('expected taskthreads in 4..2147483647')
    return val


def expected_workers(cpus, taskthreads):
    """Compute the two counts expected in the game's Spawning messages."""
    # 0x3e1f7d0 logs both counts before the 0x3e20b40 spawn hooks run.
    # The optional multicore_boost pool_cfg belongs to a later stage.
    cpus = max(4, cpus)
    basis = min(cpus, taskthreads or cpus - 1)
    normal = min(64, cpus, max(4, (4 * basis + 4) // 5))
    below = min(64, cpus, max(4, 2 * basis // 5))
    return dict(normal=normal, below_normal=below)


def native_cpu_count():
    """Match GetNativeSystemInfo in 1.15.3, independent of Python's -X cpu_count."""
    if os.name != 'nt':
        return os.sysconf('SC_NPROCESSORS_ONLN')  # Non-Windows test hosts.

    class SystemInfo(ctypes.Structure):
        _fields_ = [('dwOemId', wintypes.DWORD), ('dwPageSize', wintypes.DWORD),
                    ('lpMinimumApplicationAddress', ctypes.c_void_p),
                    ('lpMaximumApplicationAddress', ctypes.c_void_p),
                    ('dwActiveProcessorMask', ctypes.c_size_t), ('dwNumberOfProcessors', wintypes.DWORD),
                    ('dwProcessorType', wintypes.DWORD), ('dwAllocationGranularity', wintypes.DWORD),
                    ('wProcessorLevel', wintypes.WORD), ('wProcessorRevision', wintypes.WORD)]

    query = ctypes.WinDLL('kernel32').GetNativeSystemInfo
    query.argtypes = [ctypes.POINTER(SystemInfo)]
    query.restype = None
    info = SystemInfo()
    query(ctypes.byref(info))
    return info.dwNumberOfProcessors


def worker_counts(logs, *, limit=65536, startup=()):
    """Bound live multiplayer polling. Offline runs can scan complete rotated logs."""
    found = {}
    for path in chain(startup, debug_logs(logs)):
        with path.open('rb') as f:
            for n, label in WORKERS.findall(f.read(limit)):
                if found.setdefault(label.decode().replace(' ', '_'), int(n)) != int(n):
                    return None
    return found if len(found) == 2 else None


def thread_plan(request):
    """Resolve auto once, before launch. Offline comparisons never probe the current CPU."""
    if request not in (None, 'auto') and not _valid_basis(request):
        raise ValueError('Invalid taskthreads request')
    cpus = native_cpu_count()
    if not cpus or cpus < 1:
        raise ValueError('Cannot determine logical CPU count')
    resolved = resolve_hybrid_taskthreads() if request == 'auto' else request
    return dict(taskthreads_requested=request, taskthreads=resolved, cpus=cpus)


def thread_args(basis):
    if basis is None:
        return []
    if not _valid_basis(basis):
        raise ValueError('Invalid resolved taskthreads')
    return [f'-taskthreads={basis}']


def thread_evidence(meta, logs, *, capture=False):
    """Verify the request, actual command and both logged counts independently."""
    args = [arg for arg in meta['command'][1:] if re.match(r'^[-/]+taskthreads', arg, re.I)]
    if not any(key in meta for key in THREAD_FIELDS):
        if args:
            raise ValueError('Missing taskthreads metadata')
        return {}  # Legacy runs keep their original free-form worker records.
    observed = worker_counts(logs, limit=-1, startup=startup_logs(logs.parent, meta))
    if capture:
        meta['worker_counts'] = observed
    if not all(key in meta for key in THREAD_FIELDS):
        raise ValueError('Incomplete taskthreads metadata')
    requested, basis, cpus, recorded = (meta[key] for key in THREAD_FIELDS)
    if (type(cpus) is not int or cpus < 1 or
            (requested != 'auto' and (requested != basis or type(requested) is not type(basis))) or
            args != thread_args(basis)):
        raise ValueError('Inconsistent taskthreads request or command')
    if not observed or recorded != observed or any(type(n) is not int for n in recorded.values()):
        raise ValueError('Missing or conflicting worker counts in debug logs and run metadata')
    expected = expected_workers(cpus, basis)
    if observed != expected:
        raise ValueError(f'Unexpected worker counts for taskthreads={basis}: expected {expected}, got {observed}')
    return {key: meta[key] for key in THREAD_FIELDS}
