"""Offline tests for the live and historical Victoria 3 tick timer."""

import datetime as dt
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from tick_timer import Tail, default_log, find_game, history, live, main
from v3 import LOCAL


def scratch():
    LOCAL.mkdir(exist_ok=True)
    return tempfile.TemporaryDirectory(dir=LOCAL)


def line(clock, event):
    return f'[{clock}][jominiapplication.cpp:539]: {event}\r\n'


def tick(clock, date):
    return line(clock, f'Processing Tick: {date}')


class HistoryTest(unittest.TestCase):
    def setUp(self):
        temp = scratch()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.speed = line('23:59:57', 'Changing game speed to: 4')
        self.unpause = line('23:59:57', 'Pause Toggled! Paused: false, PlayerID: 0')

    def log(self, rows, name='dedicated_server.log'):
        path = self.root / name
        path.write_bytes(''.join(rows).encode('utf-8'))
        return path

    def test_default_warmup_rotation_and_midnight(self):
        rows = [self.speed, self.unpause, tick('23:59:58', '1838.2.28.18')]
        # Four ticks per second. The 481st timestamp ends the 120th day.
        for i in range(481):
            when = dt.datetime(1838, 3, 1) + dt.timedelta(hours=i * 6)
            clock = dt.datetime(2000, 1, 1, 23, 59, 59) + dt.timedelta(seconds=i // 4)
            rows.append(tick(f'{clock:%H:%M:%S}', f'{when.year}.{when.month}.{when.day}.{when.hour}'))
        old = self.log(rows[:200], 'dedicated_server.1.log')
        result = history([old, self.log(rows[200:])])
        self.assertEqual((result['start'], result['end']), ('1838-03-01', '1838-06-29'))
        self.assertEqual((result['days'], result['ticks']), (120, 481))
        self.assertEqual((result['seconds'], result['days_per_second']), (120, 1))

    def test_explicit_start_uses_365_day_calendar(self):
        rows = [self.speed, self.unpause]
        for i, date in enumerate(('1908.2.28', '1908.2.28.6', '1908.2.28.12',
                                  '1908.2.28.18', '1908.3.1')):
            rows.append(tick(f'23:59:{58 + i // 4}', date))
        start = dt.datetime(1908, 2, 28)
        result = history([self.log(rows)], start=start, days=1)
        self.assertEqual((result['end'], result['ticks'], result['seconds']), ('1908-03-01', 5, 1))
        rows[-1] = tick('23:59:59', '1908.2.29')
        with self.assertRaises(ValueError):
            history([self.log(rows)], start=start, days=1)

    def test_reject_broken_window(self):
        rows = [self.speed, self.unpause]
        for i, date in enumerate(('1838.3.1', '1838.3.1.6', '1838.3.1.12',
                                  '1838.3.1.18', '1838.3.2')):
            rows.append(tick(f'23:59:{58 + i // 4}', date))
        pause = line('23:59:58', 'Pause Toggled! Paused: true, PlayerID: 0')
        resume = line('23:59:58', 'Pause Toggled! Paused: false, PlayerID: 0')
        slow = line('23:59:58', 'Changing game speed to: 3')
        fast = line('23:59:58', 'Changing game speed to: 4')
        for case, broken in {
            'unconfirmed speed': rows[1:],
            'wrong speed': rows[:4] + [slow, rows[4], fast] + rows[5:],
            'unknown speed': rows[:4] + [line('23:59:58', 'Changing game speed to: ?')] + rows[4:],
            'unknown pause': rows[:4] + [line('23:59:58', 'Paused: ?')] + rows[4:],
            'clock reversal': rows[:4] + [rows[4].replace('23:59:58', '23:59:56')] + rows[5:],
            'clock resolution': rows[:-1] + [rows[-1].replace('23:59:59', '23:59:58')],
            'pause': rows[:4] + [pause, resume] + rows[4:],
            'duplicate': rows[:5] + rows[4:],
            'missing': rows[:4] + rows[5:],
            'out of order': rows[:3] + [rows[4], rows[3]] + rows[5:],
        }.items():
            with self.subTest(case=case), self.assertRaises(ValueError):
                history([self.log(broken)], start=dt.datetime(1838, 3, 1), days=1)

    def test_interrupted_automatic_window_restarts_next_month(self):
        rows = [self.speed, tick('23:59:58', '1900.1.31.18'), tick('23:59:59', '1900.2.1'),
                line('00:00:00', 'Paused: true'), line('00:00:01', 'Paused: false'),
                tick('00:00:02', '1900.2.28.18')]
        for i, date in enumerate(('1900.3.1', '1900.3.1.6', '1900.3.1.12', '1900.3.1.18', '1900.3.2')):
            rows.append(tick(f'00:00:0{i+3}', date))
        result = history([self.log(rows)], days=1)
        self.assertEqual((result['start'], result['days_per_second']), ('1900-03-01', .25))

    @patch('tick_timer.find_game', side_effect=AssertionError)
    def test_history_cli_never_queries_processes_or_echoes_log_paths(self, find):
        rows = [self.speed, line('23:59:58', 'unrelated private text')]
        for i, date in enumerate(('1900.1.1', '1900.1.1.6', '1900.1.1.12', '1900.1.1.18', '1900.1.2')):
            rows.append(tick(f'00:00:0{i}', date))
        logfile = self.log(rows)
        out = io.StringIO()
        with redirect_stdout(out):
            main(['--history', str(logfile), '--start', '1900-01-01', '--days', '1'])
        self.assertEqual(json.loads(out.getvalue())['clock'], 'log_seconds')
        self.assertNotIn(str(self.root), out.getvalue())
        self.assertNotIn('private', out.getvalue())
        self.assertEqual(list(self.root.iterdir()), [logfile])
        err = io.StringIO()
        with redirect_stderr(err), self.assertRaises(SystemExit):
            main(['--history', str(self.root / 'private.log')])
        self.assertNotIn('private', err.getvalue())
        find.assert_not_called()


class LiveTest(unittest.TestCase):
    @patch('tick_timer.MACOS', True)
    @patch('tick_timer.psutil.process_iter')
    def test_macos_default_log_and_process(self, processes):
        with patch('tick_timer.Path.home', return_value=Path('home')):
            self.assertEqual(default_log(), Path(
                'home/Documents/Paradox Interactive/Victoria 3/logs/dedicated_server.log'))
        game = SimpleNamespace(info={'name': 'victoria3'})
        windows = SimpleNamespace(info={'name': 'victoria3.exe'})
        for games in ([], [windows], [game, game]):
            processes.return_value = games
            with self.assertRaises(ValueError):
                find_game()
        processes.return_value = [game, windows, SimpleNamespace(info={'name': None})]
        self.assertIs(find_game(), game)

    @patch('tick_timer.MACOS', False)
    @patch('tick_timer.ctypes.windll', create=True)
    def test_default_log_uses_windows_documents_folder(self, windows):
        def documents(_, folder_id, token, flags, buf):
            self.assertEqual(folder_id, 5)
            buf.value = 'Documents'
            return 0

        windows.shell32.SHGetFolderPathW.side_effect = documents
        self.assertEqual(default_log(), Path('Documents/Paradox Interactive/Victoria 3/logs/dedicated_server.log'))

    @patch('tick_timer.MACOS', False)
    @patch('tick_timer.psutil.process_iter')
    def test_unique_game_required(self, processes):
        game = SimpleNamespace(info={'name': 'Victoria3.EXE'})
        for games in ([], [game, game]):
            processes.return_value = games
            with self.assertRaises(ValueError):
                find_game()
        processes.return_value = [game, SimpleNamespace(info={'name': None})]
        self.assertIs(find_game(), game)

    def test_partial_and_fast_rotation(self):
        with scratch() as temp:
            path = Path(temp) / 'dedicated_server.log'
            tail = Tail(path)
            self.assertEqual(list(tail.poll()), [])
            path.write_bytes(b'first\r\nnext')
            self.assertEqual(list(tail.poll()), [b'first\r\n'])
            path.write_bytes(b'first\r\nnext\r\n')
            path.rename(path.with_suffix('.1.log'))
            path.write_bytes(b'a much longer new line\n')
            self.assertEqual(list(tail.poll()), [b'next\r\n', b'a much longer new line\n'])
            self.assertEqual(list(tail.poll()), [])
            path.write_bytes(b'lost\n')
            with self.assertRaises(ValueError):
                list(tail.poll())

    @patch('tick_timer.MACOS', False)
    def test_windows_live(self):
        self.check_live(macos=False)

    @patch('tick_timer.MACOS', True)
    def test_macos_live(self):
        self.check_live(macos=True)

    @patch('tick_timer.find_game')
    @patch('tick_timer.time.sleep')
    @patch('tick_timer.time.perf_counter')
    def check_live(self, clock, sleep, find, *, macos):
        # Identical in-game clock strings must not affect the live result.
        with scratch() as temp:
            path = Path(temp) / 'dedicated_server.log'
            path.write_bytes((line('00:00:00', 'private text Changing game speed to: 4') +
                              tick('00:00:00', '1837.12.30.6')).encode())
            folder = Path(temp) / 'timed'
            game = find.return_value = Mock(pid=123)
            game.is_running.return_value = True
            game.cpu_times.return_value = SimpleNamespace(user=1, system=1)
            if macos:
                game.memory_info.return_value = SimpleNamespace(rss=2**21)
            else:
                game.memory_info.return_value = SimpleNamespace(
                    private=2**20, rss=2**21, peak_pagefile=3, peak_wset=4)
            index = -2
            clock.side_effect = lambda: (index + 2) / 20

            def advance(_):
                nonlocal index
                index += 1
                date = dt.datetime(1838, 3, 1) + dt.timedelta(hours=index * 6)
                with path.open('ab') as log:
                    log.write(tick('00:00:00', f'{date:%Y.%m.%d.%H}').encode())

            sleep.side_effect = advance
            with redirect_stdout(io.StringIO()):
                report = live(path, folder, timeout=30)
            self.assertEqual((report['seconds'], report['days_per_second']), (24, 5))
            self.assertEqual(report['ticks'], 481)
            self.assertEqual(report['cpu_seconds_per_second'], 0)
            row = (folder / 'data.csv').read_text().splitlines()[0].split(',')
            self.assertEqual(len(row), 7)
            self.assertEqual((row[1], row[6]), ('', '2.0000000'))
            if macos:
                self.assertEqual(report['rss_mib'], 2)
                self.assertNotIn('working_set_mib', report)
                self.assertNotIn('private_mib', report)
                self.assertEqual(row[2:6], ['', str(2**21), '', ''])
            else:
                self.assertEqual(row[2:6], [str(2**20), str(2**21), '3', '4'])
                self.assertEqual((report['private_mib'], report['working_set_mib']), (1, 2))
                self.assertNotIn('rss_mib', report)
            self.assertEqual(report['start'], '1838-03-01')
            self.assertEqual(len((folder / 'ticks.csv').read_text().splitlines()), 482)
            self.assertNotIn('private', (folder / 'ticks.csv').read_text())
            self.assertNotIn('pid', report)
            with redirect_stdout(io.StringIO()), self.assertRaises(TimeoutError):
                live(path, Path(temp) / 'timeout', timeout=.1)
            game.terminate.assert_not_called()
            game.kill.assert_not_called()


if __name__ == '__main__':
    unittest.main()
