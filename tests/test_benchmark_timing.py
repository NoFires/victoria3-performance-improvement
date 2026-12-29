"""Synthetic weekly benchmark launches and archive checks. No game required."""

from argparse import Namespace
from itertools import product
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

import benchmark
import compare
from tests.test_compare_custom import make_run
import v3


class WeeklyLaunchTests(unittest.TestCase):
    def test_window_uses_game_calendar_and_scenario(self):
        jan = (1908 + 5000) * 365 * 24
        self.assertEqual(benchmark.week_window(1907, 12, custom_save=True), (jan, jan + 120 * 24))
        self.assertEqual(benchmark.week_window(1908, 2, custom_save=True)[0], jan + 59 * 24)
        first, end = benchmark.week_window(1878, 10)
        self.assertEqual(end - first, 60 * 24)
        self.assertEqual(benchmark.week_window(1878, 10, custom_save=True), (first, first + 120 * 24))

    def test_build_checked_before_preparing_inputs(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            queue = root / 'V3Performance/V3TaskQueue.dll'
            queue.parent.mkdir()
            engine = queue.with_name('V3Performance.dll')
            engine.write_bytes(b'production')
            with (patch('benchmark.resolve_exe', return_value=root / 'victoria3.exe'),
                  patch('benchmark.check_game'), patch('benchmark.verify_install'),
                  patch('benchmark.prepare_custom', side_effect=RuntimeError('reached inputs')) as prepare):
                for data in (b'production', b'V3FlushProfile\0', b'V3FlushWeekly\0', b'V3FlushDiagnosticsExtra\0'):
                    queue.write_bytes(data)
                    with self.assertRaisesRegex(ValueError, '-TaskTiming'):
                        benchmark.replay('tuned', save=root / 'test.v3', task_timing=True)
                    if data in (b'V3FlushProfile\0', b'V3FlushWeekly\0'):
                        for profile in ('tuned', 'base'):
                            with self.assertRaisesRegex(ValueError, '诊断版'):
                                benchmark.replay(profile, save=root / 'test.v3')
                prepare.assert_not_called()
                marker = b'prefix\0V3FlushDiagnostics\0suffix'
                queue.write_bytes(marker)
                with self.assertRaisesRegex(ValueError, 'V3Performance.dll'):
                    benchmark.replay('tuned', save=root / 'test.v3', week_timing=True)
                engine.write_bytes(marker)
                with self.assertRaisesRegex(ValueError, '--week-timing'):
                    benchmark.replay('tuned', save=root / 'test.v3')
                queue.write_bytes(b'production')
                with self.assertRaisesRegex(ValueError, 'V3Performance.dll'):
                    benchmark.replay('tuned', save=root / 'test.v3')
                prepare.assert_not_called()
                queue.write_bytes(marker)
                with self.assertRaisesRegex(ValueError, 'Wave 3'):
                    benchmark.replay('tuned', save=root / 'test.v3', investment_timing=True)
                prepare.assert_not_called()
                with self.assertRaisesRegex(RuntimeError, 'reached inputs'):
                    benchmark.replay('tuned', save=root / 'test.v3', week_timing=True)
                prepare.assert_called_once()

    def test_every_combination_uses_one_window(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        folder = root / 'V3Performance'
        folder.mkdir()

        def prepare(run, *_):
            run.mkdir()
            (run / 'pdx_settings.json').write_text('{}')
            return {'mods_sha256': {}}, {}

        with (patch('benchmark.resolve_exe', return_value=root / 'victoria3.exe'),
              patch('benchmark.check_game'), patch('benchmark.verify_install', return_value={'files': True}),
              patch('benchmark.prepare_fixture', side_effect=prepare), patch('benchmark.LOCAL', root),
              patch('benchmark.run_game') as run, patch('benchmark.dt') as clock):
            # Python 3.12 on Windows can return the same timestamp for consecutive mock launches.
            clock.datetime.now.return_value.strftime.side_effect = [f'_case_{i}' for i in range(9)]
            for week, task, investment in product((False, True), repeat=3):
                with self.subTest(week=week, task=task, investment=investment):
                    enabled = week or task or investment
                    marker = b'V3FlushDiagnostics\0valuation,3,' if enabled else b'production'
                    for name in ('V3TaskQueue.dll', 'V3Performance.dll'):
                        (folder / name).write_bytes(marker)
                    benchmark.replay('tuned', week_timing=week, task_timing=task,
                                     investment_timing=investment, taskthreads=14)
                    self.assertEqual(run.call_args.args[4]['taskthreads'], 14)
                    meta = run.call_args.args[4]
                    if investment:
                        self.assertEqual(meta['wave3'], 'on')
                    else:
                        self.assertNotIn('wave3', meta)
                    if enabled:
                        self.assertIs(meta['week_timing'], True)
                        self.assertIs(meta['task_timing'], task)
                        self.assertIs(meta['investment_timing'], investment)
                    else:
                        self.assertFalse({'week_timing', 'task_timing', 'investment_timing'} & meta.keys())
            self.assertEqual(run.call_count, 8)
            benchmark.replay('tuned', investment_timing=True, wave3='off')
            self.assertEqual(run.call_args.args[4]['wave3'], 'off')

    def test_clock_is_captured_only_for_weekly_timing(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            game = Mock(_handle=0)
            game.poll.return_value = 0
            benchmark.collect(game, folder, Mock())
            clock = folder / 'week-clock.txt'
            self.assertFalse(clock.exists())
            benchmark.collect(game, folder, Mock(), week_timing=True)
            self.assertGreater(float(clock.read_text()), 0)

    @patch('benchmark.resolve_exe', side_effect=AssertionError)
    def test_invalid_modes_fail_before_accessing_game(self, _):
        for profile in ('base', 'seed1914'):
            for flag in ('week_timing', 'task_timing', 'investment_timing'):
                with self.subTest(profile=profile, flag=flag), self.assertRaisesRegex(ValueError, 'tuned'):
                    benchmark.replay(profile, **{flag: True})
        for flag in ('week_timing', 'task_timing', 'investment_timing'):
            with self.assertRaisesRegex(ValueError, '无效'):
                benchmark.replay('tuned', **{flag: 1})
        for options in ({}, dict(week_timing=True), dict(task_timing=True)):
            with self.assertRaisesRegex(ValueError, '--investment-timing'):
                benchmark.replay('tuned', wave3='off', **options)
        for bad in ('', '1', True, 'OFF'):
            with self.assertRaisesRegex(ValueError, '--wave3'):
                benchmark.replay('tuned', investment_timing=True, wave3=bad)

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_child_environment_uses_shared_window_without_experiment_overrides(self, _, start):
        args = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        hours = benchmark.week_window(1878, 10)
        inherited = dict(V3PERF_TASK_TEST='1', V3PERF_SCHEDULE='3', V3PERF_TEST_SCHEDULER='1',
                         V3PERF_WAVE3='0', V3PERF_WAVE3_SHADOW='1', V3PERF_WAVE3_MIN_STATES='999',
                         V3PERF_WEEK_WINDOW='1,2', V3PERF_INVESTMENT_TIMING='1', V3PERF_TASK_TIMING='1')
        with patch.dict(os.environ, inherited):
            for week, task, investment in product((False, True), repeat=3):
                enabled = week or task or investment
                v3.launch(v3.EXE, **args, week_window=hours if enabled else None,
                          task_timing=task, investment_timing=investment)
                env = start.call_args.kwargs['env']
                expected = dict(V3PERF_ACTIVE='1', V3PERF_TEST_TRACE='engine.csv')
                if enabled:
                    expected['V3PERF_WEEK_WINDOW'] = f'{hours[0]},{hours[1]}'
                if investment:
                    expected['V3PERF_INVESTMENT_TIMING'] = '1'
                    expected['V3PERF_WAVE3'] = '1'
                if task:
                    expected['V3PERF_TASK_TIMING'] = '1'
                self.assertEqual({k: v for k, v in env.items() if k.startswith('V3PERF_')}, expected)
            for mode, flag in (('on', '1'), ('off', '0')):
                v3.launch(v3.EXE, **args, week_window=hours, investment_timing=True, wave3=mode)
                env = start.call_args.kwargs['env']
                self.assertEqual({k: v for k, v in env.items() if k.startswith('V3PERF_WAVE3')},
                                 {'V3PERF_WAVE3': flag})
            self.assertEqual({key: os.environ[key] for key in inherited}, inherited)
        start.reset_mock()
        for change in (dict(tuned=False), dict(test_args=[]), dict(trace=None),
                       dict(week_window=(1, 1441)), dict(week_window=(24, 48)),
                       dict(week_window=(2147480760, 2147483640)),
                       dict(week_window=None, investment_timing=True), dict(week_window=None, task_timing=True),
                       dict(task_timing=1), dict(investment_timing='1'), dict(wave3='off'),
                       dict(investment_timing=True, wave3='auto')):
            with self.subTest(change=change), self.assertRaises(ValueError):
                v3.launch(v3.EXE, **(args | dict(week_window=hours) | change))
        start.assert_not_called()

    def test_capture_seals_only_complete_traces(self):
        cases = [(task, inv, None) for task, inv in product((False, True), repeat=2)]
        cases.extend([(True, True, 'no-task'), (True, True, 'no-investment'),
                      (False, True, 'wrong-mode'), (False, True, 'old-version'),
                      (False, True, 'extra-task'), (True, False, 'extra-dispatch')])
        for task, investment, error in cases:
            with self.subTest(task=task, investment=investment, error=error), tempfile.TemporaryDirectory() as temp:
                root = Path(temp).resolve()
                folder = root / 'run'
                meta = make_run(folder, True)
                meta.update(week_timing=True, investment_timing=investment, task_timing=task, visible=False)
                if investment:
                    meta['wave3'] = 'on' if task else 'off'
                game = Mock(pid=meta['pid'])
                game.wait.return_value = game.poll.return_value = 0

                def launch(exe, *, test_args, **kwargs):
                    self.assertEqual(kwargs['week_window'], benchmark.week_window(1902))
                    self.assertIs(kwargs['investment_timing'], investment)
                    self.assertIs(kwargs['task_timing'], task)
                    self.assertEqual(kwargs.get('wave3'), meta.get('wave3'))
                    game.args = [str(exe), *test_args]
                    game.cmdline.return_value = game.args
                    return game

                def collect(process, directory, history, *, timeout, week_timing):
                    self.assertTrue(week_timing)
                    self.assertEqual(timeout, 900)
                    (directory / 'week-clock.txt').write_text('100')
                    (directory / 'engine.csv.weekly').write_text('sample')
                    if investment and error != 'no-investment':
                        first, end = benchmark.week_window(1902)
                        flag = int(meta['wave3'] == 'on' or error == 'wrong-mode')
                        head = f'valuation,3,{game.pid},1000,{first},{end},{flag}'
                        if error == 'old-version':
                            head = f'valuation,2,{game.pid},1000,{first},{end}'
                        (directory / 'engine.csv.weekly.valuation').write_text(head + '\n')
                    if (task and error != 'no-task') or error == 'extra-task':
                        (directory / 'engine.csv.timings').write_text('sample')
                    if error == 'extra-dispatch':
                        (directory / 'engine.csv.timings.dispatch').write_text('sample')

                with (patch('benchmark.launch', side_effect=launch), patch('benchmark.collect', side_effect=collect),
                      patch('benchmark.verify_install', return_value=meta['files_verified']),
                      patch('benchmark.mod_digest', return_value=meta['mods_sha256']),
                      patch('benchmark.session_evidence', return_value=True), patch('benchmark.LOCAL', root),
                      patch('builtins.print')):
                    args = (folder, folder / 'input_settings.json', root, {}, meta, False, True, False)
                    if error:
                        with self.assertRaisesRegex(RuntimeError, '计时文件'):
                            benchmark.run_game(*args)
                    else:
                        benchmark.run_game(*args)
                saved = json.loads((folder / 'run.json').read_text())
                self.assertTrue((root / 'shadercache').is_dir())
                if error:
                    self.assertEqual(saved['failure'], 'RuntimeError')
                    self.assertNotIn('week_files', saved)
                    self.assertEqual(saved['error_log_sha256'], [])
                else:
                    names = benchmark.week_file_names(investment, task)
                    self.assertEqual(saved['week_files'], {name: v3.digest(folder / name) for name in names})
                    self.assertEqual(saved.get('wave3'), meta.get('wave3'))
                    self.assertEqual(saved['error_log_sha256'], [v3.digest(folder / 'logs/error.log')])


class WeeklyArchiveTests(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.base, self.tuned = root / 'base', root / 'tuned'
        self.left = make_run(self.base, False)
        self.right = make_run(self.tuned, True)

    def test_comparison_rejects_markers_or_orphaned_artifacts_on_either_side(self):
        for folder, meta in ((self.base, self.left), (self.tuned, self.right)):
            for field in ('week_timing', 'investment_timing', 'task_timing', 'week_files', 'wave3'):
                (folder / 'run.json').write_text(json.dumps(meta | {field: False}))
                with self.assertRaisesRegex(ValueError, 'diagnostic only'):
                    compare.compare(self.base, self.tuned)
            (folder / 'run.json').write_text(json.dumps(meta))
            for name in ('engine.csv.weekly', 'engine.csv.weekly.valuation', 'week-clock.txt', 'weekly.json',
                         'engine.csv.timings', 'engine.csv.timings.tmp'):
                path = folder / name
                path.touch()
                with self.assertRaisesRegex(ValueError, 'diagnostic only'):
                    compare.compare(self.base, self.tuned)
                path.unlink()
        self.assertEqual(compare.compare(self.base, self.tuned)['speedup'], 2.0)

    def test_report_reuses_archive_checks_and_never_publishes_speed(self):
        folder = self.tuned
        start, end = benchmark.week_window(1902, custom_save=True)
        trace = [f'week,2,17,1000,{start},{end}']
        timeline = []
        for i in range(483):
            hour, begin = start - 6 + i * 6, 100000 + i * 125
            trace.append(f'tick,{i},{hour},{hour+6},{begin},{begin+100},0')
            trace.append(f'task,{i},1,1,25,0,0,0,0,0,0')
            timeline.append(f'{i+1},1,{begin},{begin+25},1000')
        (folder / 'engine.csv.weekly').write_text('\n'.join(trace))
        (folder / 'week-clock.txt').write_text('100')
        (folder / 'engine.csv.timings').write_text('\n'.join(timeline))
        self.right.update(week_timing=True, task_timing=True, investment_timing=False,
                          week_files=benchmark.week_file_hashes(folder, task_timing=True))
        (folder / 'run.json').write_text(json.dumps(self.right))
        with patch('benchmark.replay', return_value=folder), patch('builtins.print'):
            benchmark.run_and_measure(Namespace(week_timing=False, task_timing=True))
        report = json.loads((folder / 'weekly.json').read_text())
        self.assertTrue(report['diagnostic_only'])
        self.assertEqual(report['task_timing']['calls'], 480)
        self.assertFalse((folder / 'results.json').exists())
        self.assertEqual(report['window_seconds'], 60.0)
        for override in (dict(error_log_sha256=[]), dict(session_active=False), dict(settings_sha256='f' * 64)):
            with self.assertRaises(ValueError):
                compare.inspect_run(folder, self.right | override, weekly=True)
        log = folder / 'logs/debug.log'
        log.write_text(log.read_text().replace('DLC:', ''))
        with self.assertRaisesRegex(ValueError, 'DLC'):
            compare.inspect_run(folder, self.right, weekly=True)
