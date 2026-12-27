"""Replay a pinned mid-game, wartime or late-game save in an isolated Victoria 3 user directory."""

import argparse
import csv
import ctypes
import datetime as dt
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import shutil
import statistics
import time

import psutil

from v3 import ALLOCATOR, COMMAND_ID_MODE, EXE, EXE_HASH, LOCAL, TASK_MODE, digest, launch

INPUT_HASH = 'd2f452420f2614053acde7f2a2fd8181d83923050d000a1b78e6f1ec807aee39'
START = dt.datetime(1894, 2, 1)
DAYS = 120
WAR_SOURCE = 'seed1914_20261219_231845'
LATE_SOURCE = 'seed1914_20261220_002311'
LATE_HASH = '765988f33328eccd2b780d07a8c8175eb1a9d737564a42515f93585ca735c491'
IW1920_MOD_DIR = 'victoria_industry_refinement_v3_dev'
IW1920_MOD_NAME = '工业与财富 / Industry & Wealth (I&W) [v3.0 DEV]'
VC1878_MOD_DIR = 'Victorian Century'
VC1878_MOD_NAME = 'Victorian Century'
WAR_HASH = {
    1: '4769701f84beffba475bfe0a48eb8fd69c56f2a876f3b3d20b4214a03be311e8',
    7: '8f7a7909cc571c57160e16f85967ca13486c38fc31533a13d47224acce59c93e',
}


def fixture_save(year, month=1):
    if month != 1 and (year, month) not in ((1878, 10), (1902, 7), (1920, 7)):
        raise ValueError('未验证的测试月份')
    if year == 1878:
        if month != 10:
            raise ValueError('未验证的测试月份')
        manifest = json.loads((LOCAL / 'vc1878/manifest.json').read_text('utf8'))
        if (manifest.get('exe_sha256') != EXE_HASH or manifest.get('date') != '1878.10.1' or
                manifest.get('mod_dir') != VC1878_MOD_DIR):
            raise ValueError('1878 年基准清单不匹配')
        path = LOCAL / 'vc1878/input.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('1878 年测试存档必须保留在原工作区')
        return path, manifest['save_sha256']
    if year == 1894:
        return LOCAL / 'warm/save games/input.v3', INPUT_HASH
    if year == 1902:
        path = LOCAL / WAR_SOURCE / 'conflicts' / f'1902.{month}.1.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('战争存档必须保留在工作区原始目录')
        return path, WAR_HASH[month]
    if year == 1908:
        path = LOCAL / LATE_SOURCE / 'save games/autosave_1.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('1908 年测试存档必须保留在原工作区')
        return path, LATE_HASH
    if year == 1920:
        if month != 7:
            raise ValueError('未验证的测试月份')
        manifest = json.loads((LOCAL / 'iw1920/manifest.json').read_text('utf8'))
        if (manifest.get('exe_sha256') != EXE_HASH or manifest.get('date') != '1920.7.14' or
                manifest.get('mod_dir') != IW1920_MOD_DIR):
            raise ValueError('1920 年基准清单不匹配')
        path = LOCAL / 'iw1920/input.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('1920 年测试存档必须保留在原工作区')
        return path, manifest['save_sha256']
    if year != 1914:
        raise ValueError('未验证的测试年份')
    seed = json.loads((LOCAL / '1914.json').read_text())
    if (not re.fullmatch(r'seed1914_20\d{6}_\d{6}', seed['source']) or
            seed['date'] != '1914.1.1' or seed['input_sha256'] != INPUT_HASH or
            seed['exe_sha256'] != EXE_HASH or seed['ticks_to_january'] != 20 * 365 * 4):
        raise ValueError('1914 年基准来源不匹配')
    path = LOCAL / seed['source'] / 'save games/autosave.v3'
    if path.resolve(strict=True) != path:
        raise ValueError('测试存档必须保留在工作区原始目录')
    return path, seed['save_sha256']


def window_days(year, month=1):
    return 60 if (year, month) == (1878, 10) else DAYS


def window(year, month=1):
    """Warm up a month, time window_days, compare the next half-yearly save."""
    start = dt.datetime(year, month + 1, 1)
    checkpoint = f'{year + 1}.1.1' if month in (7, 10) else f'{year}.7.1'
    return start, checkpoint, checkpoint[:-1] + '2'


def mod_digest(content):
    files = []
    for mod in content['enabledMods']:
        root = Path(mod['path'])
        # The installed naval mods use separate junctions for each content directory.
        for child in root.iterdir():
            target = child.resolve(strict=True)
            for file in target.rglob('*') if target.is_dir() else [target]:
                if file.is_file():
                    files.append((root.name, child.name, file.relative_to(target).as_posix(), digest(file)))
    return hashlib.sha256(json.dumps(sorted(files)).encode()).hexdigest()


# Section length and full normalized save digest, each verified on two stock runs.
WAR_STATE = {
    '1879.1.1': (16215511, 'f059a4d1ea625eedd35e8f37adf33bf19b584e9694ab8e3e7f92668b8aac7a8d'),
    '1902.7.1': (1550681, '18cc9aad35b7cce8c44a9e21e8d2985e730b3cb2794ec568454802b9c2702720'),
    '1908.7.1': (830101, 'bb8146108b43a42f5f71c4feac6cede16a7135b335ab6485e404d529dd081551'),
    '1921.1.1': (1578322, 'f0704832a8a343b6fa3ead11ab5afb163a85ddf86989f001ae7013b8e4f16f68'),
}
SHIP_TOKEN = re.compile(rb'(\n\t\t\tend_ships_breakdown="\x16ships!\x15v; [0-9]+\x15!\x15tooltippable_concept '
                        rb'\x15tooltip:dw_1813705710,)(cD[A-Za-z0-9+/]{6}AAA=)'
                        rb'(?=,DATA_GAME_CONCEPT_TYPE_NAME_TOOLTIP,GameConceptTypeTooltip )')


def war_section(block, date='1902.7.1'):
    expected = {
        '1879.1.1': (4, 2, 1),
        '1902.7.1': (106, 106, 1),
        '1908.7.1': (92, 62, 1),
        '1921.1.1': (128, 128, 1),
    }
    if date not in WAR_STATE:
        raise ValueError('未验证的战争存档')
    # Keep the tooltip tokens inherited from the input save, including their positions.
    inherited = b'cDP/B8gCAAA=' if date == '1908.7.1' else (b'cDP/EcEDAAA=' if date == '1879.1.1' else None)
    tokens = [m[2] for m in SHIP_TOKEN.finditer(block)]
    current = [t for t in tokens if t != inherited]
    if (len(tokens), len(current), len(set(current))) != expected[date]:
        raise ValueError('海战提示令牌数量或值与校验样本不符')
    return SHIP_TOKEN.sub(lambda m: m[0] if m[2] == inherited else m[1] + b'------------', block)


def state_digest(save, date='1894.7.1', *, war_check=False):
    """Compare text saves, normalizing the variable header word and local clock metadata."""
    with save.open('rb') as stream:
        head = stream.read(4096)
        stamp = f'\n\tgame_date={date}\n'.encode('ascii')
        if stamp not in head.partition(b'\n}\n')[0] + b'\n':
            raise ValueError(f'未找到 {date} 的文本存档')
        # Match only the host date directly after the verified save date.
        # Use the original fixture's host date so earlier digests stay comparable.
        head = re.sub(re.escape(stamp) + rb'\treal_date=\d{1,3}\.\d{1,2}\.\d{1,2}\n',
                      stamp + b'\treal_date=126.12.19\n', head, count=1)
        head, headers = re.subn(rb'^SAV0100[\da-fA-F]{8}(?=[\da-fA-F]{8}\n)', b'SAV0100--------', head)
        head, stamps = re.subn(rb'\nlocal_date_time=\{\n\tpacked_date_time=\d+\n\}', b'', head)
        if (headers, stamps) != (1, 1):
            raise ValueError('存档格式与验证样本不匹配')
        result = hashlib.sha256(head)
        if war_check:
            with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                lo = data.find(b'\nnaval_battle_manager={\n\tdatabase={\n', 4096)
                hi = data.find(b'\nnaval_mission_manager={\n\tdatabase={\n', lo)
                if date not in WAR_STATE or lo < 4096 or hi - lo != WAR_STATE[date][0]:
                    raise ValueError('未验证的战争存档')
                with memoryview(data) as view:
                    result.update(view[4096:lo])
                    result.update(war_section(data[lo:hi], date))
                    result.update(view[hi:])
            if result.hexdigest() != WAR_STATE[date][1]:
                raise ValueError('战争存档包含提示令牌之外的变化')
            return result.hexdigest()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def measure(folder, start=START, days=DAYS):
    if (folder / 'overlap.txt').exists():
        raise ValueError('另一 V3 实例与本轮重叠')
    ticks = []
    speed = None
    for line in (folder / 'ticks.csv').read_text().splitlines():
        if 'Changing game speed to:' in line:
            speed = int(line.split()[-1])
        if 'Processing Tick:' in line:
            if speed != 4:
                raise ValueError('未能确认五速')
            ticks.append((dt.datetime(*map(int, line.split()[-1].split('.'))),
                          float(line.split(',')[0])))
    # The game uses a 365-day calendar, including in 1908.
    expected = [start]
    for _ in range(4 * days):
        tick = expected[-1] + dt.timedelta(hours=6)
        if tick.month == 2 and tick.day == 29:
            tick += dt.timedelta(days=1)
        expected.append(tick)
    window = [(date, t) for date, t in ticks if start <= date <= expected[-1]]
    if [date for date, _ in window] != expected:
        raise ValueError('测量区间存在缺失、重复或乱序 tick')
    # Several complete lines can arrive in one poll. Only the two endpoints are timed.
    times = [t for _, t in window]
    if times[-1] <= times[0] or any(b < a for a, b in zip(times, times[1:])):
        raise ValueError('采样时间未单调递增')
    with (folder / 'data.csv').open() as file:
        samples = [row for row in csv.reader(file) if times[0] <= float(row[0]) < times[-1]]
    boundaries = [times[0], *(float(row[0]) for row in samples), times[-1]]
    if len(samples) < 2 or any(b < a or b - a > 1 for a, b in zip(boundaries, boundaries[1:])):
        raise ValueError('内存采样不完整')
    seconds = times[-1] - times[0]
    result = dict(seconds=round(seconds, 3), days_per_second=round(days / seconds, 3),
                  private_mib=round(statistics.median(int(row[2]) for row in samples) / 2**20, 1),
                  working_set_mib=round(statistics.median(int(row[3]) for row in samples) / 2**20, 1),
                  samples=len(samples))
    if len({len(row) for row in samples}) != 1:
        raise ValueError('采样列不完整')
    if len(samples[0]) >= 7:
        cpu = [float(row[6]) for row in samples]
        span = float(samples[-1][0]) - float(samples[0][0])
        if span <= 0 or any(a > b for a, b in zip(cpu, cpu[1:])):
            raise ValueError('进程 CPU 计时不连续')
        result['cpu_seconds_per_second'] = round((cpu[-1] - cpu[0]) / span, 3)
        if len(samples[0]) >= 8:
            cycles = [int(row[7]) for row in samples]
            if any(a > b for a, b in zip(cycles, cycles[1:])) or cycles[-1] == cycles[0]:
                raise ValueError('进程周期计数不连续')
            result['process_cycles_per_second'] = round((cycles[-1] - cycles[0]) / span)
    return result


def read_ticks(log, offset, ticks, began):
    # A multi-year run can rotate the active log between polls.
    if log.stat().st_size < offset:
        previous = log.with_suffix('.1.log')
        if previous.stat().st_size < offset:
            raise ValueError('轮换日志与已读取的进度不符')
        read_ticks(previous, offset, ticks, began)
        offset = 0
    with log.open('rb') as stream:
        stream.seek(offset)
        for line in stream:
            if not line.endswith(b'\n'):
                break
            offset += len(line)
            print(f'{time.perf_counter()-began:.7f},' + line.decode('utf8').rstrip(), file=ticks)
    return offset


def collect(game, folder, *, timeout=360):
    log = folder / 'logs/dedicated_server.log'
    offset = 0
    began = time.perf_counter()
    previous = set()
    sample_at = check_at = 0
    cycles = ctypes.c_uint64()
    handle = ctypes.c_void_p(int(game._handle))
    query_cycles = ctypes.windll.kernel32.QueryProcessCycleTime
    with (folder / 'ticks.csv').open('w') as ticks, (folder / 'data.csv').open('w') as data:
        while game.poll() is None:
            now = time.perf_counter() - began
            if now > timeout:
                game.terminate()
                game.wait()
                raise TimeoutError('测试超时，仅终止本轮启动的游戏进程')
            try:
                offset = read_ticks(log, offset, ticks, began)
            except FileNotFoundError:
                if offset and log.exists() and log.stat().st_size < offset:
                    raise
            if now >= check_at:
                current = set(psutil.pids())
                for pid in current - previous - {game.pid}:
                    try:
                        if psutil.Process(pid).name().lower() == 'victoria3.exe':
                            (folder / 'overlap.txt').write_text(f'{now:.3f} PID {pid}')
                    except psutil.Error:
                        continue
                previous = current
                check_at = now + 1
            if now >= sample_at:
                m = game.memory_info()
                cpu = game.cpu_times()
                if not query_cycles(handle, ctypes.byref(cycles)):
                    if game.poll() is not None:
                        break
                    cycles.value = 0
                sampled = time.perf_counter() - began
                print(f'{sampled:.4f},{time.time():.4f},{m.private},{m.rss},{m.peak_pagefile},{m.peak_wset},'
                      f'{cpu.user + cpu.system:.7f},{cycles.value}', file=data)
                sample_at = sampled + .2
            time.sleep(.01)


def replay(profile, navy_copy=False, *, vulkan=False, late=False, war=None, year=None,
           command_id_index=False, command_id_audit=False):
    if command_id_audit and profile != 'tuned':
        raise ValueError('--command-id-audit 仅适用于 tuned')
    if command_id_index and profile != 'tuned':
        raise ValueError('--command-id-index 仅适用于 tuned')
    preparing = profile == 'seed1914'
    tuned = profile not in ('base', 'seed1914')
    if year is not None and (year not in (1878, 1894, 1908, 1914, 1920) or late or preparing or war is not None):
        raise ValueError('不能同时设置多个基准存档')
    if war is not None and (war not in WAR_HASH or late or preparing):
        raise ValueError('不能同时设置多个基准存档')
    if preparing and (not navy_copy or vulkan or late):
        raise ValueError('生成 1914 年基准必须使用固定海军副本和默认后端')
    fixture = LOCAL / 'warm'
    year, month = ((1902, war) if war else
                   ((1878, 10) if year == 1878 else
                    ((1920, 7) if year == 1920 else (1914 if late else year or 1894, 1))))
    save, expected = fixture_save(year, month)
    if digest(save) != expected:
        raise ValueError(f'不是本次验证的 {year} 年存档')
    folder = LOCAL / (profile + time.strftime('_%Y%m%d_%H%M%S'))
    (folder / 'save games').mkdir(parents=True)
    shutil.copyfile(save, folder / 'save games/input.v3')
    if year == 1878:
        mod_path = (LOCAL / 'vc1878/mod' / VC1878_MOD_DIR).resolve(strict=True)
        content = {'enabledMods': [{'path': str(mod_path)}], 'enabledUGC': [], 'disabledDLC': []}
    elif year == 1920:
        mod_path = (LOCAL / 'iw1920/mod' / IW1920_MOD_DIR).resolve(strict=True)
        content = {'enabledMods': [{'path': str(mod_path)}], 'enabledUGC': [], 'disabledDLC': []}
    else:
        content = json.loads((fixture / 'content_load.json').read_text('utf8'))
        if navy_copy or year != 1894:
            for mod, name in zip(content['enabledMods'], ['Naval Treaty Expanded', 'Naval Overhaul'], strict=True):
                mod['path'] = str((LOCAL / 'navy' / name).resolve(strict=True))
    (folder / 'content_load.json').write_text(json.dumps(content))
    mod_hash = mod_digest(content)
    if year == 1878:
        if mod_hash != json.loads((LOCAL / 'vc1878/manifest.json').read_text('utf8'))['mods_sha256']:
            raise ValueError('Victorian Century Mod 副本与基准清单不同')
    elif year == 1920:
        if mod_hash != json.loads((LOCAL / 'iw1920/manifest.json').read_text('utf8'))['mods_sha256']:
            raise ValueError('工业与财富 Mod 副本与基准清单不同')
    elif year != 1894:
        source = LOCAL / '1914.json' if year == 1914 else LOCAL / (WAR_SOURCE if war else LATE_SOURCE) / 'run.json'
        if mod_hash != json.loads(source.read_text())['mods_sha256']:
            raise ValueError('海军 Mod 副本与生成存档时不同')
    settings = json.loads((fixture / 'pdx_settings.json').read_text('utf8'))
    settings['game'].update(autosave='halfyear', save_on_exit=False)
    settings['Audio']['volume.bus:/'] = 0
    settings_path = folder / 'pdx_settings.json'
    settings_path.write_text(json.dumps(settings))
    settings_hash = digest(settings_path)
    until = '1914.1.2' if preparing else window(year, month)[2]
    args = ['-userdir=' + folder.as_posix(), '-debug_mode', '-handsoff', '-run_until=' + until,
            '-loadsave=input', '-no_notifications', '-no_crash_reporter', '-only_log_asserts',
            '-noaudio', '-nofilewatcher']
    cache = fixture / ('shadercache-vulkan' if vulkan else 'shadercache')
    if vulkan:
        args.append('-vulkan')
        cache.mkdir(exist_ok=True)
    cache.rename(folder / 'shadercache')
    game = None
    try:
        exe = EXE
        entry = exe.parent / 'version.dll'
        if entry.exists() and digest(entry) != digest(LOCAL.parent / 'dist/version.dll'):
            raise ValueError('游戏目录中存在其他引导')
        if tuned and not entry.exists():
            raise ValueError('优化组需要先安装')
        modules = {}
        if profile == 'tuned':
            dist = LOCAL.parent / 'dist'
            for file in dist.rglob('*'):
                if file.is_file():
                    rel = file.relative_to(dist)
                    modules[str(rel)] = digest(file)
                    if digest(exe.parent / rel) != modules[str(rel)]:
                        raise ValueError(f'已安装文件与构建不符 {rel}')
        game = launch(exe, tuned=tuned, test_args=args, trace=folder / 'engine.csv',
                      command_id_index=command_id_index, command_id_audit=command_id_audit)
        print(folder, game.pid, flush=True)
        try:
            command = game.cmdline()
            if command != game.args or command[1] != args[0]:
                raise ValueError('实际进程参数与隔离测试不符')
        except (psutil.Error, ValueError):
            if game.poll() is None:
                game.terminate()
                game.wait()
            raise
        meta = dict(pid=game.pid, command=command, allocator=ALLOCATOR if tuned else {},
                    exe_sha256=digest(exe), year=year, month=month, save_sha256=expected, mods_sha256=mod_hash,
                    settings_sha256=settings_hash)
        if profile == 'tuned':
            meta.update(task_mode=COMMAND_ID_MODE if command_id_index else TASK_MODE, files_verified=modules,
                        queue_sha256=modules[str(Path('V3Performance/V3TaskQueue.dll'))])
        if command_id_audit:
            meta['command_id_audit'] = True
        (folder / 'run.json').write_text(json.dumps(meta, indent=2))
        try:
            if preparing:
                collect(game, folder, timeout=5400)
            elif year == 1878:
                collect(game, folder, timeout=900)
            elif year == 1920:
                collect(game, folder, timeout=600)
            else:
                collect(game, folder)
        except psutil.NoSuchProcess:
            pass
        meta['exit_code'] = game.wait()
        (folder / 'run.json').write_text(json.dumps(meta, indent=2))
        if meta['exit_code'] != 0:
            raise RuntimeError('本轮游戏异常退出')
        if mod_hash != mod_digest(content):
            (folder / 'mods-changed.txt').write_text('Content changed during measurement.')
            raise RuntimeError('测试期间 Mod 文件有变动')
        if tuned and not (folder / 'engine.csv').exists():
            raise RuntimeError('游戏没有生成原生调度记录')
    finally:
        if game is None or game.poll() is not None:
            (folder / 'shadercache').rename(cache)
    return folder


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('profile', choices=['base', 'tuned'])
    parser.add_argument('--navy-copy', action='store_true')
    parser.add_argument('--command-id-index', action='store_true', help='仅 tuned，在默认组合上测试 0x604D 去重索引')
    parser.add_argument('--command-id-audit', action='store_true', help='仅 tuned，核对 0x604D 的输出顺序，不用于测速')
    fixture = parser.add_mutually_exclusive_group()
    fixture.add_argument('--year', type=int, choices=[1878, 1894, 1908, 1914, 1920], help='选择起始年份')
    fixture.add_argument('--late', action='store_true', help='使用 1914 年存档和固定海军 Mod 副本')
    fixture.add_argument('--war', type=int, choices=WAR_HASH, help='使用 1902 年指定月份的战争存档')
    options = parser.parse_args()
    if options.command_id_audit and options.profile != 'tuned':
        parser.error('--command-id-audit 仅适用于 tuned')
    if options.command_id_index and options.profile != 'tuned':
        parser.error('--command-id-index 仅适用于 tuned')
    for key in list(os.environ):
        if key.startswith(('MIMALLOC_', 'V3PERF_')):
            os.environ.pop(key)
    directory = replay(options.profile, options.navy_copy, late=options.late, war=options.war, year=options.year,
                       command_id_index=options.command_id_index, command_id_audit=options.command_id_audit)
    meta = json.loads((directory / 'run.json').read_text())
    start, checkpoint, _ = window(meta['year'], meta['month'])
    stats = measure(directory, start, days=window_days(meta['year'], meta['month']))
    if options.command_id_audit:
        # Validate the trace immediately and avoid presenting instrumented timings as speedups.
        from compare import engine_proof
        records = [row.split(',') for row in (directory / 'engine.csv').read_text().splitlines()]
        stats = dict(command_id_audit=engine_proof(meta, records)['command_id_audit'], diagnostic_only=True)
    stats['state_sha256'] = state_digest(directory / 'save games/autosave.v3', checkpoint)
    (directory / 'results.json').write_text(json.dumps(stats, indent=2))
    print(stats)
