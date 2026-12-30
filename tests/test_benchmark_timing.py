"""Synthetic weekly benchmark launches and archive checks. No game required."""

from argparse import Namespace
import inspect
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

import benchmark
import compare
from tests import mock_startupinfo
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
                marker = b'prefix\0V3FlushDiagnostics\0suffix'
                for data in (b'V3FlushProfile\0', b'V3FlushWeekly\0', marker):
                    queue.write_bytes(data)
                    for profile in ('tuned', 'base'):
                        with self.subTest(data=data, profile=profile), self.assertRaises(ValueError):
                            benchmark.replay(profile, save=root / 'test.v3')
                engine.write_bytes(marker)
                queue.write_bytes(b'V3FlushDiagnosticsExtra\0')
                with self.assertRaisesRegex(ValueError, '接口'):
                    benchmark.replay('tuned', save=root / 'test.v3')
                queue.write_bytes(marker)
                with self.assertRaisesRegex(ValueError, 'Wave 3'):
                    benchmark.replay('tuned', save=root / 'test.v3')
                queue.write_bytes(marker + b'valuation,3,' + 'V3PERF_INVESTMENT_TIMING\0'.encode('utf-16le'))
                with self.assertRaisesRegex(ValueError, '旧诊断版'):
                    benchmark.replay('tuned', save=root / 'test.v3')
                queue.write_bytes(marker + b'valuation,3,')
                with self.assertRaisesRegex(ValueError, 'tuned'):
                    benchmark.replay('base', save=root / 'test.v3')
                prepare.assert_not_called()
                with self.assertRaisesRegex(RuntimeError, 'reached inputs'):
                    benchmark.replay('tuned', save=root / 'test.v3')
                prepare.assert_called_once()

    def test_tuned_automatically_selects_one_complete_window(self):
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
            clock.datetime.now.return_value.strftime.side_effect = ['_release', '_diagnostic']
            for enabled in (False, True):
                marker = b'V3FlushDiagnostics\0valuation,3,' if enabled else b'production'
                for name in ('V3TaskQueue.dll', 'V3Performance.dll'):
                    (folder / name).write_bytes(marker)
                benchmark.replay('tuned')
                meta = run.call_args.args[4]
                self.assertIsNone(meta['taskthreads'])
                flags = dict(week_timing=True, task_timing=True, investment_timing=True, wave3='on')
                self.assertEqual({k: meta[k] for k in flags if k in meta}, flags if enabled else {})
            self.assertEqual(run.call_count, 2)

    def test_clock_is_captured_only_for_weekly_timing(self):
        if os.name != 'nt':
            def read_counter(ptr):
                ptr._obj.value = 1
                return True

            kernel = self.enterContext(patch('benchmark.ctypes.windll', create=True)).kernel32
            kernel.QueryPerformanceFrequency.side_effect = read_counter
            kernel.QueryPerformanceCounter.side_effect = read_counter
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            game = Mock(_handle=0)
            game.poll.return_value = 0
            benchmark.collect(game, folder, Mock())
            clock = folder / 'week-clock.txt'
            self.assertFalse(clock.exists())
            benchmark.collect(game, folder, Mock(), week_timing=True)
            self.assertGreater(float(clock.read_text()), 0)

    def test_single_player_keeps_existing_replay_interface(self):
        for name in ('week_timing', 'task_timing', 'investment_timing', 'wave3', 'taskthreads'):
            self.assertNotIn(name, inspect.signature(benchmark.replay).parameters)

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_child_environment_uses_shared_window_without_experiment_overrides(self, _, start):
        mock_startupinfo(self)
        args = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        hours = benchmark.week_window(1878, 10)
        inherited = dict(V3PERF_TASK_TEST='1', V3PERF_SCHEDULE='3', V3PERF_TEST_SCHEDULER='1',
                         V3PERF_WAVE3='0', V3PERF_WAVE3_SHADOW='1', V3PERF_WAVE3_MIN_STATES='999',
                         V3PERF_WEEK_WINDOW='1,2', V3PERF_INVESTMENT_TIMING='1', V3PERF_TASK_TIMING='1')
        with patch.dict(os.environ, inherited):
            for enabled in (False, True):
                v3.launch(v3.EXE, **args, week_window=hours if enabled else None)
                env = start.call_args.kwargs['env']
                expected = dict(V3PERF_ACTIVE='1', V3PERF_TEST_TRACE='engine.csv')
                if enabled:
                    expected['V3PERF_WEEK_WINDOW'] = f'{hours[0]},{hours[1]}'
                self.assertEqual({k: v for k, v in env.items() if k.startswith('V3PERF_')}, expected)

            self.assertEqual({key: os.environ[key] for key in inherited}, inherited)
        start.reset_mock()
        for change in (dict(tuned=False), dict(test_args=[]), dict(trace=None),
                       dict(week_window=(1, 1441)), dict(week_window=(24, 48)),
                       dict(week_window=(2147480760, 2147483640))):
            with self.subTest(change=change), self.assertRaises(ValueError):
                v3.launch(v3.EXE, **(args | dict(week_window=hours) | change))
        start.assert_not_called()

    def test_capture_seals_only_complete_traces(self):
        for error in (None, 'no-task', 'no-investment', 'wrong-mode', 'old-version', 'extra-dispatch'):
            with self.subTest(error=error), tempfile.TemporaryDirectory() as temp:
                root = Path(temp).resolve()
                folder = root / 'run'
                meta = make_run(folder, True)
                meta.update(week_timing=True, investment_timing=True, task_timing=True, wave3='on', visible=False)
                game = Mock(pid=meta['pid'])
                game.wait.return_value = game.poll.return_value = 0

                def launch(exe, *, test_args, **kwargs):
                    self.assertEqual(kwargs['week_window'], benchmark.week_window(1902))
                    self.assertFalse({'task_timing', 'investment_timing', 'wave3'} & kwargs.keys())
                    self.assertFalse(any(arg.startswith('-taskthreads') for arg in test_args))
                    game.args = [str(exe), *test_args]
                    game.cmdline.return_value = game.args
                    return game

                def collect(process, directory, history, *, timeout, week_timing):
                    self.assertTrue(week_timing)
                    self.assertEqual(timeout, 900)
                    (directory / 'week-clock.txt').write_text('100')
                    (directory / 'engine.csv.weekly').write_text('sample')
                    if error != 'no-investment':
                        first, end = benchmark.week_window(1902)
                        flag = int(error != 'wrong-mode')
                        head = f'valuation,3,{game.pid},1000,{first},{end},{flag}'
                        if error == 'old-version':
                            head = f'valuation,2,{game.pid},1000,{first},{end}'
                        (directory / 'engine.csv.weekly.valuation').write_text(head + '\n')
                    if error != 'no-task':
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
                    names = benchmark.week_file_names(investment_timing=True, task_timing=True)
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
            benchmark.run_and_measure(Namespace(profile='tuned'))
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
