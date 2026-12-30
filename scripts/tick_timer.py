"""Read-only Victoria 3 Speed 5 timer. Never launch, pause or close the game."""

import argparse
import ctypes
import datetime as dt
import json
from pathlib import Path
import re
import sys
import time

import psutil

from benchmark import DAYS, measure
from v3 import LOCAL


MACOS = sys.platform == 'darwin'
CLOCK = re.compile(rb'^\[(\d\d):(\d\d):(\d\d)\]')
TICK = re.compile(rb'Processing Tick:\s*([0-9.]+)\s*$')
SPEED = re.compile(rb'Changing game speed to:\s*(\d+)\s*$')
PAUSE = re.compile(rb'Paused:\s*(true|false)\b', re.I)


def next_tick(date):
    date += dt.timedelta(hours=6)
    if (date.month, date.day) == (2, 29):
        date += dt.timedelta(days=1)
    return date


class Window:
    """Track one continuous, confirmed Speed 5 segment, including both endpoints."""

    def __init__(self, start=None, days=DAYS):
        if type(days) is not int or days < 1 or (start and (
                start.time() != dt.time() or start.tzinfo or (start.month, start.day) == (2, 29))):
            raise ValueError('请使用游戏中的有效日期和正整数天数')
        self.requested = start
        self.days = days
        self.speed_event = None
        self.paused = False
        self.reset()

    def reset(self):
        self.start = self.requested
        self.last = None
        self.points = []

    def feed(self, line, stamp):
        if match := SPEED.search(line):
            fast = int(match[1]) == 4
            if fast != bool(self.speed_event):
                self.reset()
            if not fast:
                self.speed_event = None
            elif not self.speed_event:
                self.speed_event = (stamp or 0, 'Changing game speed to: 4')
            return
        if match := PAUSE.search(line):
            self.paused = match[1].lower() == b'true'
            if self.paused:
                self.reset()
            return
        if b'Changing game speed to:' in line or b'Paused:' in line:
            raise ValueError('无法确认游戏速度或暂停状态')
        if stamp is None or not self.speed_event or self.paused or b'Processing Tick:' not in line:
            return
        match = TICK.search(line)
        if not match:
            raise ValueError('无法解析 Tick 日期')
        try:
            parts = list(map(int, match[1].split(b'.')))
            if len(parts) not in (3, 4):
                raise ValueError
            date = dt.datetime(*parts)
        except (ValueError, OverflowError):
            raise ValueError('Tick 时间格式不正确')
        if date.hour % 6 or (date.month, date.day) == (2, 29):
            raise ValueError('游戏日历中不存在该 Tick')
        if self.last is not None and date != next_tick(self.last):
            if self.points and self.requested is not None:
                raise ValueError('测量区间内有缺失、重复或乱序 Tick')
            self.reset()
        self.last = date
        if self.start is None:
            self.start = dt.datetime(date.year + date.month // 12, date.month % 12 + 1, 1)
        if not self.points and date != self.start:
            return
        if self.points and stamp < self.points[-1][0]:
            raise ValueError('时间戳倒退')
        self.points.append((stamp, date))
        if len(self.points) == 4 * self.days + 1:
            seconds = stamp - self.points[0][0]
            if seconds <= 0:
                raise ValueError('时间分辨率不足，无法计算推进速度')
            return dict(start=self.start.date().isoformat(), end=date.date().isoformat(),
                        days=self.days, ticks=len(self.points), seconds=seconds,
                        days_per_second=round(self.days / seconds, 3))


def history(paths, start=None, days=DAYS):
    """Replay a single session in chronological order. Timestamps are whole seconds."""
    window = Window(start, days)
    previous = None
    offset = 0
    for path in paths:
        with path.open('rb') as stream:
            for line in stream:
                if not line.endswith(b'\n'):
                    continue
                clock = CLOCK.match(line)
                if not clock:
                    if any(s in line for s in (b'Processing Tick:', b'Changing game speed', b'Paused:')):
                        raise ValueError('日志时间格式无法识别')
                    continue
                h, m, s = map(int, clock.groups())
                dt.time(h, m, s)
                now = h * 3600 + m * 60 + s
                if previous is not None and now < previous:
                    if previous - now < 43200:
                        raise ValueError('历史日志时钟倒退，请检查文件顺序')
                    offset += 86400
                previous = now
                if result := window.feed(line, now + offset):
                    return dict(result, clock='log_seconds')
    raise ValueError('没有足够的连续五速 Tick，请确认日志范围、速度和暂停记录')


class Tail:
    """Track complete lines. Check the previous bytes even if a new file grew fast."""

    def __init__(self, path):
        self.path = path
        self.offset = 0
        self.anchor = b''

    def matches(self, stream):
        stream.seek(self.offset - len(self.anchor))
        return stream.read(len(self.anchor)) == self.anchor

    def lines(self, stream):
        stream.seek(self.offset)
        for line in stream:
            if not line.endswith(b'\n'):
                break
            self.offset += len(line)
            self.anchor = (self.anchor + line)[-96:]
            yield line

    def poll(self):
        try:
            current = self.path.open('rb')
        except FileNotFoundError:
            return
        with current:
            if not self.matches(current):
                with self.path.with_suffix('.1.log').open('rb') as old:
                    if not self.matches(old):
                        raise ValueError('日志已更换，无法确认连续性')
                    yield from self.lines(old)
                self.offset, self.anchor = 0, b''
            yield from self.lines(current)


def find_game():
    name = 'victoria3' if MACOS else 'victoria3.exe'
    games = [p for p in psutil.process_iter(['name'])
             if (p.info['name'] or '').lower() == name]
    if len(games) != 1:
        raise ValueError('实时计时需要且只允许一个已启动的 Victoria 3 进程')
    return games[0]


def capture(game, tail, window, data, timeout):
    began = time.perf_counter()
    sample_at = check_at = 0
    while True:
        now = time.perf_counter() - began
        if now > timeout:
            raise TimeoutError('未收齐连续五速 Tick，计时已停止，游戏不受影响')
        if now >= check_at:
            if not game.is_running() or find_game() != game:
                raise ValueError('游戏进程已更换或退出')
            check_at = now + 1
        for line in tail.poll():
            if result := window.feed(line, time.perf_counter() - began):
                return result
        if now >= sample_at:
            mem, cpu = game.memory_info(), game.cpu_times()
            sampled = time.perf_counter() - began
            # Keep benchmark.measure's column order without storing the local wall clock.
            # Darwin exposes RSS but no Windows private commit or peak counters.
            if MACOS:
                memory = ('', mem.rss, '', '')
            else:
                memory = (mem.private, mem.rss, mem.peak_pagefile, mem.peak_wset)
            print(f'{sampled:.4f}', '', *memory, f'{cpu.user + cpu.system:.7f}', sep=',', file=data)
            sample_at = sampled + .2
        time.sleep(.01)


def live(log, folder, timeout=600):
    game = find_game()
    tail = Tail(log)
    window = Window()
    # Read the active speed and pause flags, never time ticks from before attachment.
    for line in tail.poll():
        window.feed(line, None)
    if not window.speed_event:
        print('等待五速记录。若已在五速，请切到四速再切回五速。', flush=True)
    print('从下一个游戏月的 1 日开始计时。', flush=True)
    folder.mkdir(parents=True, exist_ok=False)
    with (folder / 'data.csv').open('w') as data:
        result = capture(game, tail, window, data, timeout)
    if not game.is_running() or find_game() != game:
        raise ValueError('测量结束时游戏进程不匹配')
    # Only retain relevant timing events and the verified speed flag.
    with (folder / 'ticks.csv').open('w') as ticks:
        at, speed = window.speed_event
        print(f'{at:.7f},{speed}', file=ticks)
        for stamp, date in window.points:
            print(f'{stamp:.7f},Processing Tick: {date:%Y.%m.%d.%H}', file=ticks)
    stats = measure(folder, window.start, window.days, rss_only=MACOS)
    return dict(result, **stats, clock='perf_counter')


def default_log():
    if MACOS:
        return Path.home() / 'Documents/Paradox Interactive/Victoria 3/logs/dedicated_server.log'
    # CSIDL_PERSONAL respects redirected Windows Documents folders.
    path = ctypes.create_unicode_buffer(260)
    if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, path) != 0:
        raise ValueError('无法定位文档目录，请用 --log 指定 dedicated_server.log')
    return Path(path.value) / 'Paradox Interactive/Victoria 3/logs/dedicated_server.log'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--live', action='store_true', help='只读跟踪已运行游戏，测量 120 天')
    mode.add_argument('--history', nargs='+', type=Path, help='按由旧到新顺序提供同一局日志')
    parser.add_argument('--start', type=dt.datetime.fromisoformat, help='回查起点 YYYY-MM-DD')
    parser.add_argument('--days', type=int, default=DAYS, help='回查天数')
    parser.add_argument('--log', type=Path, help='实时模式下的 dedicated_server.log 路径')
    args = parser.parse_args(argv)
    try:
        if args.live:
            if args.start or args.days != DAYS:
                parser.error('--live 固定从下个月 1 日开始测量 120 天')
            dest = LOCAL / dt.datetime.now().strftime('ticks_%Y%m%d_%H%M%S_%f')
            report = live(args.log or default_log(), dest)
            (dest / 'results.json').write_text(json.dumps(report, indent=2), encoding='utf8')
            print(dest.relative_to(LOCAL.parent))
        else:
            if args.log:
                parser.error('--log 仅供实时模式使用')
            report = history(args.history, args.start, args.days)
        print(json.dumps(report, indent=2))
    except TimeoutError as exc:
        parser.exit(1, f'{exc}\n')
    except OSError as exc:
        parser.exit(1, f'日志或输出目录访问失败（{exc.errno}），请检查路径与读写权限。\n')
    except psutil.Error:
        parser.exit(1, '无法读取游戏进程的资源数据。\n')
    except ValueError as exc:
        parser.exit(1, f'{exc}\n')


if __name__ == '__main__':
    main()
