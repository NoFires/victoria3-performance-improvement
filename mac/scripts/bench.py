#!/usr/bin/env python3
"""Replay a copy of a Victoria 3 save on macOS in an isolated user directory and time it.

Never writes to the real user directory: the save, settings and playset are copied, the
shader cache is an APFS clone, and mods are only read.
"""
import argparse
import datetime as dt
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from benchmark_save import custom_window, read_date  # noqa: E402

LOCAL = ROOT / '.local'
GAME = Path.home() / 'Library/Application Support/Steam/steamapps/common/Victoria 3'
USER = Path.home() / 'Documents/Paradox Interactive/Victoria 3'
TICK = re.compile(rb'Processing Tick:\s*(\d+)\.(\d+)\.(\d+)(?:\.(\d+))?')


def prepare(folder, save, user, autosave):
    folder.mkdir(parents=True)
    (folder / 'save games').mkdir()
    shutil.copyfile(save, folder / 'save games/input.v3')
    settings = json.loads((user / 'pdx_settings.json').read_text('utf-8-sig'))
    content = json.loads((user / 'content_load.json').read_text('utf-8-sig'))
    for data in (settings, content):
        for key in [k for k in data if k.casefold() == 'account']:
            del data[key]
    settings.setdefault('game', {}).update(autosave=autosave, save_on_exit=False)
    settings.setdefault('Audio', {})['volume.bus:/'] = 0
    (folder / 'pdx_settings.json').write_text(json.dumps(settings))
    (folder / 'content_load.json').write_text(json.dumps(content))
    if (user / 'shadercache').is_dir():
        subprocess.run(['cp', '-Rc', user / 'shadercache', folder / 'shadercache'], check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('name')
    p.add_argument('--save', type=Path, required=True)
    p.add_argument('--days', type=int, default=120)
    p.add_argument('--game', type=Path, default=GAME)
    p.add_argument('--user', type=Path, default=USER)
    p.add_argument('--dylib', type=Path, help='library to insert; omit for the unpatched game')
    p.add_argument('--env', action='append', default=[], metavar='K=V')
    p.add_argument('--arg', action='append', default=[], help='extra game argument')
    p.add_argument('--sample', type=int, default=0, help='profile this many seconds inside the window')
    p.add_argument('--timeout', type=int, default=1500)
    p.add_argument('--autosave', default='halfyear')
    p.add_argument('--start', help='first measured date (Y.M.D) instead of the first of the next month')
    p.add_argument('--until', help='stop at this game date (Y.M.D) instead of after the next half-yearly autosave')
    o = p.parse_args()

    # Two instances do not fit in memory and would spoil each other's timing.
    if subprocess.run(['pgrep', '-x', 'victoria3'], capture_output=True).returncode == 0:
        sys.exit('Victoria 3 is already running; wait for it to exit')
    began_date = read_date(o.save)
    start, end, _ = custom_window(began_date, o.days)
    if o.start:
        start = dt.datetime(*map(int, o.start.split('.')))
        end = start + dt.timedelta(days=o.days)
    # Run through the first half-yearly autosave after the window so its state can be hashed.
    year, month = (end.year, 7) if end.month < 7 else (end.year + 1, 1)
    until = o.until or f'{year}.{month}.2'
    folder = LOCAL / 'runs' / f'{o.name}_{dt.datetime.now():%m%d_%H%M%S}'
    prepare(folder, o.save.resolve(strict=True), o.user, o.autosave)

    exe = o.game / 'binaries/victoria3.app/Contents/MacOS/victoria3'
    env = {k: v for k, v in os.environ.items() if not k.startswith(('DYLD_', 'V3PERF_', 'MIMALLOC_'))}
    env.update(SteamAppId='529340', SteamGameId='529340')
    env.update(e.split('=', 1) for e in o.env)
    if o.dylib:
        # Rebuilding must not touch code mapped by a running game.
        shutil.copyfile(o.dylib, folder / o.dylib.name)
        env['DYLD_INSERT_LIBRARIES'] = str(folder / o.dylib.name)
        env['V3PERF_LOG'] = str(folder / 'v3perf.log')
    args = [str(exe), f'-userdir={folder}', '-debug_mode', '-handsoff', f'-run_until={until}',
            '-loadsave=input', '-no_notifications', '-no_crash_reporter', '-only_log_asserts',
            '-noaudio', '-nofilewatcher', *o.arg]
    out = (folder / 'stdout.txt').open('wb')
    game = subprocess.Popen(args, cwd=o.game / 'binaries', env=env, stdout=out, stderr=out)
    print(f'{folder} pid={game.pid} window {start:%Y-%m-%d}..{end:%Y-%m-%d} until {until}', flush=True)
    began, offset, ticks, cpu = time.perf_counter(), 0, [], {}
    log, sampler, sampled = folder / 'logs/dedicated_server.log', None, False
    try:
        while game.poll() is None:
            now = time.perf_counter() - began
            if now > o.timeout:
                raise TimeoutError(f'timed out after {len(ticks)} ticks')
            if log.exists():
                if log.stat().st_size < offset:
                    offset = 0
                with log.open('rb') as f:
                    f.seek(offset)
                    for line in f:
                        if not line.endswith(b'\n'):
                            break
                        offset += len(line)
                        if m := TICK.search(line):
                            y, mo, d, h = (int(x or 0) for x in m.groups())
                            date = dt.datetime(y, mo, d, h)
                            ticks.append((date, now))
                            if date in (start, end):
                                cpu[date] = subprocess.run(['ps', '-o', 'time=', '-p', str(game.pid)],
                                                           capture_output=True, text=True).stdout.strip()
                if o.sample and not sampled and ticks and ticks[-1][0] >= start:
                    sampled = True
                    sampler = subprocess.Popen(['sample', str(game.pid), str(o.sample), '1', '-mayDie',
                                                '-file', str(folder / 'sample.txt')],
                                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(.01)
    except BaseException:
        game.terminate()  # only the process this script started
        try:
            game.wait(15)
        except subprocess.TimeoutExpired:
            game.kill()
        raise
    finally:
        if sampler:
            sampler.wait()
        (folder / 'ticks.csv').write_text('\n'.join(f'{d:%Y-%m-%d %H},{t:.3f}' for d, t in ticks))
        shutil.rmtree(folder / 'shadercache', ignore_errors=True)

    times = dict(ticks)
    result = dict(name=o.name, exit=game.returncode, ticks=len(ticks))
    if start in times and end in times:
        secs = times[end] - times[start]
        window = [(d, t) for d, t in ticks if start <= d <= end]
        steps = sorted(((b[1] - a[1], f'{a[0]:%Y-%m-%d %H}') for a, b in zip(window, window[1:])), reverse=True)

        def cpu_s(text):
            total = 0.0
            for part in text.replace('-', ':').split(':'):
                total = total * 60 + float(part)
            return total
        result.update(seconds=round(secs, 2), days_per_s=round(o.days / secs, 3),
                      cpu_s=round(cpu_s(cpu[end]) - cpu_s(cpu[start]), 1),
                      slowest_ticks=[(round(s, 2), d) for s, d in steps[:8]])
    saves = sorted((folder / 'save games').glob('autosave*.v3'), key=lambda f: f.stat().st_mtime)
    if saves:
        result.update(save_date=str(read_date(saves[-1])), save_size=saves[-1].stat().st_size,
                      save_sha256=hashlib.sha256(saves[-1].read_bytes()).hexdigest())
    (folder / 'result.json').write_text(json.dumps(result, indent=1))
    print(json.dumps(result, indent=1))


if __name__ == '__main__':
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    main()
