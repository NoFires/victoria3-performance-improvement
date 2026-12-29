"""Prepare or explicitly start one 1.15.3 multiplayer endpoint. Never stop a game."""
import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import time

if __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
import v3
from benchmark import mod_digest
if __package__:
    from .mp_compare import region_counters, valid_pop_trace, valid_witness
else:
    from mp_compare import region_counters, valid_pop_trace, valid_witness

RESET = 1 << 62
JOIN = 3 << 62
PACE = 1 << 32
QUEUE_RESET = (1 << 61) | RESET
THREE = PACE | JOIN
FULL = v3.TASK_MODE | THREE
QUICK = (FULL ^ 4) | (1 << 14)
MODES = (0, RESET, RESET | PACE, JOIN, THREE, THREE | (1 << 60), QUEUE_RESET, QUEUE_RESET | PACE,
         QUEUE_RESET | THREE, v3.TASK_MODE | RESET, FULL, QUICK)
DLLS = ('V3Performance.dll', 'V3Memory.dll', 'V3Scheduler.dll', 'V3TaskQueue.dll')
WORKERS = re.compile(rb'(?m)^\[\d\d:\d\d:\d\d\]\[[\w.]+:\d+\]: Spawning (\d+) (normal|below normal) worker threads\r?$')


def recommended_hybrid_taskthreads(phys_p, phys_e):
    """Match native/scheduling/topology.hpp hybrid P+E core sizing (0 = keep default)."""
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
    if len(set(cores.values())) < 2:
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
    """Return recommended worker count on hybrid P+E CPUs, or None to keep game default."""
    return parse_cpu_sets_hybrid_taskthreads(query_cpu_sets_raw())


def parse_taskthreads(raw):
    if raw == 'auto':
        return 'auto'
    try:
        val = int(raw)
    except ValueError as exc:
        raise argparse.ArgumentTypeError('expected "auto" or integer >= 4') from exc
    if not 4 <= val <= 2147483647:
        raise argparse.ArgumentTypeError('explicit taskthreads must be at least 4')
    return val


def parse(argv=None):
    p = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    p.add_argument('role', choices=('host', 'client'))
    p.add_argument('--mode', type=int, required=True, choices=MODES,
                   help='0 disables performance modules. Other values require TaskTiming.')
    p.add_argument('--exe', type=Path, default=v3.EXE)
    origin = p.add_mutually_exclusive_group()
    origin.add_argument('--save', type=Path, help='Host input .v3, copied into a new userdir')
    origin.add_argument('--new-game', action='store_true', help='Host a new game without loading a save')
    room = p.add_mutually_exclusive_group()
    room.add_argument('--room', help='Public room name. Automatic joining requires an exact ASCII name without spaces.')
    room.add_argument('--manual-client', action='store_true', help='Allow a visible client for manual joining')
    p.add_argument('--delay', type=int, help='Host auto-start delay in seconds (default 120)')
    p.add_argument('--mod', type=Path, action='append', default=[], help='Required mod directory, in load order')
    p.add_argument('--taskthreads', type=parse_taskthreads,
                   help='Native worker basis (integer >= 4 or "auto" for hybrid P+E sizing); omit for game default')
    vsync = p.add_mutually_exclusive_group()
    vsync.add_argument('--vsync', action='store_const', const=True, default=None,
                       help='Set Graphics.vsync=true in pdx_settings.json')
    vsync.add_argument('--no-vsync', dest='vsync', action='store_const', const=False,
                       help='Set Graphics.vsync=false in pdx_settings.json')
    p.add_argument('--fps-cap', choices=('off', '30', '60', '90', '120', '144', '165'),
                   help='Set verified Graphics.setting_framerate_cap enum in pdx_settings.json')
    p.add_argument('--scheduler', action='store_true', help='Enable the experimental ideal-core hints')
    p.add_argument('--mp-unlock', choices=('32', '64', '96'), help='32 ships, 64 host combat rebuild, 96 both in VC or FULL mode')
    p.add_argument('--formation-trace', action='store_true', help='Record formation diagnostics in this run only')
    p.add_argument('--pop-object-trace', metavar='HOUR,BLOCKS', help='Trace one or three increasing population blocks at a logic hour')
    p.add_argument('--pop-witness', metavar='FIRST,SECOND,BLOCKS', help='Observe one or three increasing blocks in two 72-hour windows')
    p.add_argument('--region-order', action='store_true', help='Test travel region ordering with --formation-trace')
    p.add_argument('--check-resync', action='store_true', help='Host only. Check state links after OOS without requesting a full reload')
    cache = p.add_mutually_exclusive_group()
    cache.add_argument('--shadercache', type=Path, help='Shared shadercache directory to junction into userdir')
    cache.add_argument('--no-shared-shadercache', action='store_true', help='Disable shared shadercache junction')
    p.add_argument('--display-mode', choices=('borderless_fullscreen', 'windowed', 'fullscreen'),
                   default='borderless_fullscreen',
                   help='Display mode written to pdx_settings.json (default borderless_fullscreen)')
    p.add_argument('--start', action='store_true', help='Actually launch and wait for natural exit (Windows, pywin32)')
    a, extra = p.parse_known_args(argv)
    if extra:
        p.error('unsupported arguments')  # Omit values of unknown options.
    if a.role == 'host':
        if not (a.new_game or a.save and a.save.suffix.lower() == '.v3') or not a.room or a.manual_client:
            p.error('host requires --room and either --save FILE.v3 or --new-game, never --manual-client')
        if not re.fullmatch(r'[\w .-]+', a.room) or not a.room.strip() or a.room.startswith('-'):
            p.error('unsupported room name')
        if a.delay is None:
            a.delay = 120
        if not 0 <= a.delay <= 2147483647:
            p.error('invalid delay')
    elif a.save or a.new_game or a.delay is not None or (a.start and not (a.manual_client or a.room)):
        p.error('client takes no host settings. Starting it requires --room or --manual-client')
    elif a.room is not None and (not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', a.room)
                                 or not re.search('[A-Za-z]', a.room)):
        p.error('client requires an exact public room name containing an ASCII letter and no spaces')
    if a.scheduler and not a.mode:
        p.error('mode 0 disables the scheduler')
    if a.formation_trace and not a.mode & RESET:
        p.error('--formation-trace requires mode bit 62')
    if a.pop_object_trace is not None:
        if not a.formation_trace or not valid_pop_trace(a.pop_object_trace):
            p.error('--pop-object-trace requires --formation-trace and valid HOUR,BLOCKS')
    if a.region_order and not a.formation_trace:
        p.error('--region-order requires --formation-trace on both endpoints')
    if a.pop_witness is not None and (not a.region_order or not valid_witness(a.pop_witness)):
        p.error('--pop-witness requires --region-order and valid FIRST,SECOND,BLOCKS')
    if a.check_resync and (a.role != 'host' or not a.mode & RESET):
        p.error('--check-resync requires a host with mode bit 62')
    a.mp_unlock = int(a.mp_unlock or 0)
    if a.mp_unlock == 32 and a.mode & QUEUE_RESET != QUEUE_RESET:
        p.error('--mp-unlock 32 requires mode bits 61 and 62')
    if a.mp_unlock == 64 and a.mode & JOIN != JOIN:
        p.error('--mp-unlock 64 requires mode bits 62 and 63')
    if a.mp_unlock == 96 and a.mode not in (QUEUE_RESET | THREE, FULL):
        p.error('--mp-unlock 96 requires paired VC mode (bits 32, 61, 62, 63) or FULL mode')
    if a.taskthreads == 'auto':
        a.taskthreads = resolve_hybrid_taskthreads()
    elif a.taskthreads is not None and not 4 <= a.taskthreads <= 2147483647:
        p.error('explicit taskthreads must be at least 4')
    return a


def command(a, run):
    args = [str(a.exe), '-userdir=' + run.as_posix()]
    if a.role == 'host':
        if a.save:
            args.append('-loadsave=input')
        args += ['-host_server=' + a.room, '-auto_run_num_players=2',
                 f'-auto_run_start_delay_sec={a.delay}']
    elif a.room:
        args.append('-join_server=' + a.room)
    args += ['-no_crash_reporter', '-nofilewatcher', '-noaudio']
    if a.taskthreads is not None:
        args.append(f'-taskthreads={a.taskthreads}')
    return args


def formation_dir(run):
    trace = run / 'formation'
    if (run.parent != v3.LOCAL / 'mp' or not run.is_absolute() or '.local' not in run.parts
            or (os.name == 'nt' and not re.fullmatch('[a-zA-Z]:', run.drive))
            or len(str(trace).encode('utf-16-le')) > 2 * (260 - 32) or trace.resolve() != trace):
        raise ValueError('Invalid formation trace directory')
    return trace


def child_env(a, run):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(('V3PERF_', 'MIMALLOC_'))}
    env.update(TMP=str(run), TEMP=str(run), V3PERF_ACTIVE='0')
    if a.mode:
        env.update(v3.ALLOCATOR, V3PERF_ACTIVE='1', V3PERF_TASK_TEST=str(a.mode),
                   V3PERF_TEST_TRACE=str(run / 'engine.csv'))
        if a.scheduler:
            env['V3PERF_TEST_SCHEDULER'] = '1'
        if a.formation_trace:
            env['V3PERF_FORMATION_TRACE'] = str(formation_dir(run))
            if a.pop_object_trace:
                env['V3PERF_POP_OBJECT_TRACE'] = a.pop_object_trace
            if a.region_order:
                env['V3PERF_REGION_ORDER'] = '1'
                if a.pop_witness:
                    env['V3PERF_POP_WITNESS'] = a.pop_witness
        if a.mp_unlock:
            env['V3PERF_MP_UNLOCK'] = str(a.mp_unlock)
        if a.check_resync:
            env['V3PERF_CHECK_RESYNC'] = '1'
    return env


def save_json(path, data):
    tmp = path.with_suffix('.tmp')
    tmp.write_text(json.dumps(data, ensure_ascii=False), encoding='utf8')
    tmp.replace(path)


def has_entries(path):
    try:
        return path.is_dir() and any(path.iterdir())
    except OSError:
        return False


def resolve_shadercache(a, run):
    if os.name != 'nt' or a.no_shared_shadercache:
        return None
    if a.shadercache is not None:
        return a.shadercache.resolve()
    if run.parent != v3.LOCAL / 'mp':
        return None
    local_cache = v3.LOCAL / 'shadercache'
    if has_entries(local_cache):
        return local_cache.resolve()
    docs_cache = Path.home() / 'Documents' / 'Paradox Interactive' / 'Victoria 3' / 'shadercache'
    if has_entries(docs_cache):
        return docs_cache.resolve()
    return local_cache.resolve()


def attach_shadercache(a, run):
    target = resolve_shadercache(a, run)
    if target is None:
        return False
    link = run / 'shadercache'
    try:
        run_resolved = run.resolve()
        if target.is_relative_to(run_resolved) or run_resolved.is_relative_to(target):
            return False
        target.mkdir(parents=True, exist_ok=True)
        if not target.is_dir():
            return False
        import _winapi
        _winapi.CreateJunction(str(target), str(link))
        if link.is_junction() and link.is_dir():
            return True
    except OSError:
        pass
    try:
        if not link.exists() and not link.is_symlink() and not link.is_junction():
            link.mkdir(exist_ok=True)
    except OSError:
        pass
    return False


def prepare(a, run):
    mods = [p.resolve(strict=True) for p in a.mod]
    install = a.exe.parent.parent
    if len(set(mods)) != len(mods) or any(p.is_relative_to(install) or install.is_relative_to(p)
                                          or not p.is_dir() for p in mods):
        raise ValueError('Use distinct explicit mod directories outside the installation')
    content = dict(enabledMods=[dict(path=str(p)) for p in mods], enabledUGC=[], disabledDLC=[])
    trace = formation_dir(run) if a.formation_trace else None
    run.mkdir(parents=True, exist_ok=False)
    if trace:
        trace.mkdir()
    shared_shadercache = attach_shadercache(a, run)
    save_json(run / 'content_load.json', content)
    graphics = {'display_mode': a.display_mode}
    if a.vsync is not None:
        graphics['vsync'] = a.vsync
    if a.fps_cap is not None:
        graphics['setting_framerate_cap'] = a.fps_cap
    save_json(run / 'pdx_settings.json', {'game': {'autosave': 'never', 'save_on_exit': False},
                                         'Graphics': graphics})
    meta = dict(role=a.role, mode=a.mode, test_scheduler=int(a.scheduler), taskthreads=a.taskthreads, cpus=os.cpu_count(),
                vsync=a.vsync, fps_cap=a.fps_cap,
                formation_trace=a.formation_trace, region_order=int(a.region_order), pop_object_trace=a.pop_object_trace,
                new_game=a.new_game, mp_unlock=a.mp_unlock, check_resync=a.check_resync, pop_witness=a.pop_witness,
                shared_shadercache=shared_shadercache,
                delay=a.delay, mod_hashes=[mod_digest(dict(enabledMods=[m])) for m in content['enabledMods']])
    if a.save:
        target = run / 'save games/input.v3'
        target.parent.mkdir()
        shutil.copyfile(a.save, target)
        meta['save_sha256'] = v3.digest(target)
    return meta


def region_order_evidence(raw, meta):
    parts = [s for s in raw.split('===== V3Performance ') if f"\npid={meta['pid']}\n" in s]
    return region_counters(parts, meta['mode'], meta['role'])


def has_batch_order(task):
    return (b'[diag_formation] enabled=' in task and b'[diag_region_order] enabled=' in task and
            b'failed=%u ticks=%u batches=%u blocked=%u busy=%u' in task)


def worker_counts(logs):
    found = {}
    for path in logs.glob('debug*.log'):
        if re.fullmatch(r'debug(?:\.\d+)?\.log', path.name):
            with path.open('rb') as f:
                for n, label in WORKERS.findall(f.read(65536)):
                    if found.setdefault(label.decode().replace(' ', '_'), int(n)) != int(n):
                        return None
    return found if len(found) == 2 else None


# Read-only Restart Manager resource checks restricted to this installation of the mod.
class UniqueProcess(ctypes.Structure):
    _fields_ = [('pid', wintypes.DWORD), ('started', wintypes.FILETIME)]


class ProcessInfo(ctypes.Structure):
    _fields_ = [('process', UniqueProcess), ('name', wintypes.WCHAR * 256), ('service', wintypes.WCHAR * 64),
                ('type', ctypes.c_int), ('state', wintypes.ULONG), ('session', wintypes.DWORD), ('restartable', wintypes.BOOL)]


def in_use(paths, pid):
    rm = ctypes.WinDLL('rstrtmgr.dll')
    session = wintypes.DWORD()
    key = ctypes.create_unicode_buffer(33)
    files = (wintypes.LPCWSTR * len(paths))(*(str(p) for p in paths))

    def require(code):
        if code:
            raise ctypes.WinError(code)

    require(rm.RmStartSession(ctypes.byref(session), 0, key))
    try:
        require(rm.RmRegisterResources(session, len(files), files, 0, None, 0, None))
        needed, used, reboot = wintypes.UINT(), wintypes.UINT(32), wintypes.DWORD()
        items = (ProcessInfo * used.value)()
        require(rm.RmGetList(session, ctypes.byref(needed), ctypes.byref(used), items, ctypes.byref(reboot)))
        return any(x.process.pid == pid for x in items[:used.value])
    finally:
        rm.RmEndSession(session)


def start(a, run):
    import pywintypes
    import win32con
    import win32event
    import win32process
    import win32service

    a.exe = a.exe.resolve(strict=True)
    v3.check_game(a.exe)
    mod = a.exe.parent / 'V3Performance'
    if (mod / '.launch_armed').exists():
        raise ValueError('Unconsumed launch token, no test started')
    paths = [a.exe.parent / 'version.dll', *(mod / name for name in DLLS)]
    if not all(p.is_file() for p in paths):
        raise ValueError('Expected a complete five-DLL installation, including proxy-only runs')
    if a.mode and b'mp_snapshot' not in paths[1].read_bytes():
        raise ValueError('A matching TaskTiming installation with MP snapshots is required')
    if a.region_order or a.pop_object_trace:
        task = (mod / 'V3TaskQueue.dll').read_bytes()
        if a.region_order and not has_batch_order(task):
            raise ValueError('TaskTiming with batch region ordering and formation diagnostics required')
        if a.pop_witness and b'[diag_pop_witness]' not in task:
            raise ValueError('TaskTiming with population witness diagnostics required')
        if ((a.pop_witness and a.pop_witness.count(',')==4) or
                (a.pop_object_trace and a.pop_object_trace.count(',')==3)):
            if '%04u-%04u.bin'.encode('utf-16le') not in task:
                raise ValueError('TaskTiming with three-block population diagnostics required')
    meta = prepare(a, run)
    meta['active'] = int(bool(a.mode))
    meta['modules'] = {p.name: v3.digest(p) for p in paths if p.is_file()}
    logs = (mod / 'v3perf_error.prev.log', mod / 'v3perf_error.log')
    offsets = {p.stat().st_ino: p.stat().st_size for p in logs if p.is_file()}
    desktop = None
    info = win32process.STARTUPINFO()
    if a.role == 'host':
        name = 'V3Perf_' + secrets.token_hex(12)
        rights = (win32con.DESKTOP_CREATEMENU | win32con.DESKTOP_CREATEWINDOW | win32con.DESKTOP_ENUMERATE |
                  win32con.DESKTOP_READOBJECTS | win32con.DESKTOP_WRITEOBJECTS)
        desktop = win32service.CreateDesktop(name, 0, rights, None)
        info.lpDesktop = name
        info.dwFlags, info.wShowWindow = subprocess.STARTF_USESHOWWINDOW, subprocess.SW_HIDE
    v3.check_game(a.exe)
    if (mod / '.launch_armed').exists():
        raise ValueError('Launch token appeared during preparation')
    process, thread, pid, _ = win32process.CreateProcess(
        str(a.exe), subprocess.list2cmdline(command(a, run)), None, None, False,
        subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS | 0x400,
        child_env(a, run), str(a.exe.parent), info)
    thread.Close()
    meta['pid'] = pid
    save_json(run / 'pid.json', meta)
    print(json.dumps(dict(run=run.name, pid=pid, role=a.role, mode=a.mode, mp_unlock=a.mp_unlock,
                          region_order=meta['region_order'])), flush=True)
    try:
        clock = ctypes.WinDLL('kernel32').GetTickCount64
        clock.restype = ctypes.c_ulonglong
        pos = 0
        log = run / 'logs/dedicated_server.log'
        audit = 0
        with (run / 'tick_samples.csv').open('x', encoding='ascii') as out:
            out.write('date,boot_ms,perf_ns,utc_ns\n')
            while True:
                ended = win32event.WaitForSingleObject(process, 100) == win32event.WAIT_OBJECT_0
                if not a.mode and not ended and time.monotonic() >= audit:
                    audit = time.monotonic() + 10
                    try:
                        sample = dict(proxy=in_use(paths[:1], pid), core=in_use(paths[1:], pid),
                                      token=(mod / '.launch_armed').exists(), trace=(run / 'engine.csv').exists(),
                                      exe=Path(win32process.GetModuleFileNameEx(process, 0)) == a.exe)
                    except (OSError, pywintypes.error):
                        sample = None
                    with (run / 'events.jsonl').open('a', encoding='utf8') as events:
                        events.write(json.dumps(dict(utc_ns=time.time_ns(), kind='proxy_observation', value=sample)) + '\n')
                if log.is_file():
                    with log.open('rb') as f:
                        f.seek(pos)
                        boot, now, utc = clock(), time.perf_counter_ns(), time.time_ns()
                        for line in f:
                            if not line.endswith(b'\n'):
                                break
                            pos += len(line)
                            if tick := re.search(rb'Processing Tick: (\d+(?:\.\d+){2,3})\b', line):
                                out.write(f'{tick[1].decode()},{boot},{now},{utc}\n')
                    out.flush()
                if 'workers' not in meta and (counts := worker_counts(run / 'logs')):
                    meta['workers'] = counts
                    save_json(run / 'pid.json', meta)
                if ended:
                    break
        meta['exit_code'] = win32process.GetExitCodeProcess(process)
        save_json(run / 'pid.json', meta)
        with (run / 'diagnostics.log').open('xb') as out:
            for p in logs:
                if p.is_file():
                    with p.open('rb') as f:
                        f.seek(offsets.get(os.fstat(f.fileno()).st_ino, 0))
                        shutil.copyfileobj(f, out)
        if a.region_order:
            raw = (run / 'diagnostics.log').read_text('utf-8-sig', errors='replace')
            meta['region_order_observed'] = region_order_evidence(raw, meta)
            save_json(run / 'pid.json', meta)
    finally:
        process.Close()
        if desktop:
            desktop.CloseDesktop()


def main():
    a = parse()
    if not a.start:
        print(json.dumps(dict(preview=True, role=a.role, mode=a.mode, new_game=a.new_game, mods=len(a.mod), delay=a.delay,
                              taskthreads=a.taskthreads, vsync=a.vsync, fps_cap=a.fps_cap, scheduler=a.scheduler, mp_unlock=a.mp_unlock,
                              formation_trace=a.formation_trace, region_order=a.region_order,
                              pop_object_trace=a.pop_object_trace, pop_witness=a.pop_witness, check_resync=a.check_resync)))
        return
    base = v3.LOCAL / 'mp'
    if base.resolve() != base:
        raise ValueError('Refusing a redirected run directory')
    start(a, base / f'{a.role}_{time.time_ns()}')


if __name__ == '__main__':
    main()
