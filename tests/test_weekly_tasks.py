"""Offline fixtures for native weekly task clock alignment and accounting."""

import datetime as dt
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import benchmark
import v3

from weekly_tasks import read_week, report, summarize


class WeeklyTasksTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / 'trace.csv'
        self.trace()

    def trace(self, days=60, offset=1, step=200, key=23, start=61412688, pid=13):
        end = start + 24 * days
        count = 4 * days
        self.rows = [f'week,2,{pid},1000,{start},{end}']
        for i in range(count + 3):
            hour = start + (i - 1) * 6
            begin = 101000 + step * i
            after = hour + (i % 2) * 6
            self.rows.append(f'tick,{i},{hour},{after},{begin},{begin+30},{i}')
            task = f'task,{i},{key},3,20,5,12'
            task += ',3,8,2,6' if (i - offset) % 28 == 16 else ',1,2,0,0'
            self.rows.append(task)
        self.args = dict(pid=pid, start=start, end=end, origin=100.0,
                         times=[1 + (i + offset) * step / 1000 for i in range(count + 1)])

    def read(self, rows=None, **changes):
        self.path.write_text('\n'.join(self.rows if rows is None else rows), encoding='ascii')
        return read_week(self.path, **(self.args | changes))

    def timeline(self, offset=1):
        """Split the synthetic 20-tick tasks into three calls with a known maximum."""
        rows = []
        count = len(self.args['times']) - 1
        for line in self.rows[1:]:
            tag, index, *fields = line.split(',')
            if tag == 'tick':
                begin = int(fields[2])
                continue
            tick = int(index) - offset
            durations = (0, 5, 15) if tick == 2 else (0, 10, 10)
            if not 0 <= tick < count:
                durations = (0, 0, 20)  # A guard would win if incorrectly included.
            if int(fields[1]) == 1:
                durations = (int(fields[2]),)
            for duration in durations:
                rows.append(f'{len(rows)+1},{int(fields[0]):x},{begin},{begin+duration},1000')
                begin += duration
        return rows

    def test_reconcile_task_timings(self):
        timeline = self.path.with_name('engine.csv.timings')
        for offset in range(3):
            self.trace(offset=offset)
            # Include a second task ending exactly at the tick boundary.
            self.rows.insert(3 + 2 * offset, f'task,{offset},42,1,10,0,0,0,0,0,0')
            timeline.write_text('\n'.join(self.timeline(offset)))
            trace = self.read(task_path=timeline)
            totals = summarize(trace)['task_timing']
            self.assertEqual(totals['calls'], 721)
            main, extra = totals['tasks']
            self.assertEqual((main['key'], main['calls'], main['max_ms']), ('0x17', 720, 15))
            self.assertAlmostEqual(main['mean_ms'], 20 / 3)
            self.assertEqual((main['max_tick'], main['max_sequence']), (2, 10 + offset * 3))
            self.assertEqual((extra['key'], extra['calls'], extra['max_ms']), ('0x2a', 1, 10))
            self.assertEqual(extra['max_tick'], 0)

    def test_per_key_timing_counts_and_ticks(self):
        self.rows.insert(3, 'task,0,42,1,10,0,0,0,0,0,0')
        rows = self.timeline()
        timeline = self.path.with_name('engine.csv.timings')
        for bad_rows in (
                ['1,2a,101000,101000,1000', *rows[1:]],  # same durations, wrong counts
                [*rows[:2], '3,17,101000,101019,1000', '4,2a,101019,101030,1000', *rows[4:]]):
            # Both edits preserve the overall task count and duration for this frame.
            timeline.write_text('\n'.join(bad_rows))
            with self.assertRaisesRegex(ValueError, 'totals disagree'):
                self.read(task_path=timeline)

    def test_bad_task_timings(self):
        timeline = self.path.with_name('engine.csv.timings')
        rows = self.timeline()
        bad_rows = (
            (0, '2,17,101000,101000,1000'),  # sequence
            (0, '1,17,101000,101000,1001'),  # frequency
            (0, '1,0x17,101000,101000,1000'),
            (0, '1,17,101000,101000,1000,1'),
            (0, '1,17,100999,101000,1000'),  # before guard
            (2, '3,17,101000,101019,1000'),  # guard sum
            (4, '5,17,101200,101200,1000'),  # missing elapsed ticks
            (5, '6,17,101209,101219,1000'),  # overlap despite correct total
            (5, '6,17,101221,101231,1000'),  # crosses boundary
            (5, '6,17,101220,101210,1000'),
            (5, '6,18,101210,101220,1000'),  # different key
        )
        for i, bad in bad_rows:
            timeline.write_text('\n'.join([*rows[:i], bad, *rows[i+1:]]))
            with self.subTest(row=bad), self.assertRaises(ValueError):
                self.read(task_path=timeline)
        for bad in ([], rows[:-1], rows + [rows[-1]]):
            timeline.write_text('\n'.join(bad))
            with self.subTest(length=len(bad)), self.assertRaises(ValueError):
                self.read(task_path=timeline)

    def test_alignment_and_closed_boundary(self):
        for days in (60, 120):
            for offset in range(3):
                self.trace(days, offset)
                result = self.read()
                self.assertEqual(result['shift'], (offset - 1) * 6)
                self.assertAlmostEqual(result['max_error_ms'], 0)
                frames = result['frames']
                self.assertEqual(len(frames), days * 4)
                self.assertEqual(frames[0], dict(hour=self.args['start'], span=0.2, execution=0.03,
                                                 nested=offset, tasks={23: (3, .02)}, queues={23: (5, .012)},
                                                 scores={23: (1, .002)}, mode2={23: (0, 0.0)}))
                self.assertEqual(frames[-1]['hour'], self.args['end'] - 6)
                self.assertEqual(frames[-1]['nested'], offset + days * 4 - 1)
                self.assertAlmostEqual(sum(f['span'] for f in frames), days * 4 * .2)

    def test_empty_frame_and_queue_subset(self):
        self.rows.pop(4)
        self.rows.insert(6, 'task,2,33,1,10,0,0,0,0,0,0')
        frames = self.read()['frames']
        self.assertEqual(frames[0]['tasks'], {})
        self.assertEqual(frames[0]['queues'], {})
        self.assertEqual(frames[1]['tasks'][33], (1, .01))
        self.assertEqual(frames[1]['queues'][33], (0, 0.0))

    def archive(self, *, offset=1, investment=False, year=2010, month=7, custom=False):
        folder = self.path.parent
        date = dt.datetime(year + month // 12, month % 12 + 1, 1)
        days = 60 if (year, month) == (1878, 10) and not custom else 120
        start = ((date.year + 5000) * 365 + (date.replace(year=1) - dt.datetime.min).days) * 24
        self.trace(days=days, offset=offset, key=0x5C73650, start=start)
        log = ['0,Changing game speed to: 4']
        for t in self.args['times']:
            log.append(f'{t},Processing Tick: {date:%Y.%m.%d.%H}')
            date += dt.timedelta(hours=6)
            if (date.month, date.day) == (2, 29):
                date += dt.timedelta(days=1)
        (folder / 'ticks.csv').write_text('\n'.join(log))
        (folder / 'week-clock.txt').write_text('100')
        (folder / 'engine.csv.weekly').write_text('\n'.join(self.rows))
        self.engine = f'13,0,0,1,1,0,10,100,{v3.TASK_MODE}' + ',0' * 66
        (folder / 'engine.csv').write_text(self.engine)
        files = ['ticks.csv', 'week-clock.txt', 'engine.csv.weekly']
        if investment:
            end = self.args['end']
            lines = [f'valuation,2,13,1000,{start},{end}']
            for i in range(days * 4):
                counts = '2,3,1,2,8,2,0,2' if i % 28 == 16 else '0,0,0,0,0,0,0,0'
                lines.append(f'{start+i*6},{counts}')
            files.append('engine.csv.weekly.valuation')
            (folder / files[-1]).write_text('\n'.join(lines))
        meta = dict(pid=13, year=year, month=month, profile='tuned', week_timing=True, exit_code=0,
                    files_verified={'queue': 'test'}, allocator=v3.ALLOCATOR, session_active=True,
                    task_mode=v3.TASK_MODE, exe_sha256=v3.EXE_HASH,
                    week_files={name: v3.digest(folder / name) for name in files})
        if investment:
            meta['investment_timing'] = True
        if custom:
            meta.update(custom_save=True, start=log[1].split()[-1][:10].replace('.', '-'),
                        end=log[-1].split()[-1][:10].replace('.', '-'), days=days)
        return folder, meta

    @patch('compare.inspect_run', return_value=({}, {}))
    def test_archive(self, inspect):
        folder, meta = self.archive()
        r = report(folder, meta, 4)
        inspect.assert_called_once_with(folder, meta, weekly=True)
        self.assertTrue(r['diagnostic_only'])
        self.assertNotIn('valuation', r)
        self.assertNotIn('task_timing', r)
        self.assertEqual(r['selected_days'], 17)
        self.assertAlmostEqual(r['window_seconds'], 96)
        self.assertAlmostEqual(r['tasks'][0]['window_seconds'], 9.6)
        self.assertAlmostEqual(r['tasks'][0]['queue_window_seconds'], 5.76)
        self.assertEqual(report(folder, meta | dict(investment_timing=False), 4), r)
        self.assertEqual(report(folder, meta | dict(allocator=v3.LEGACY_ALLOCATOR), 4), r)
        invalid = v3.ALLOCATOR | {'MIMALLOC_ABANDONED_PAGE_DECOMMIT': '0'}
        with self.assertRaises(ValueError):
            report(folder, [])
        for bad in (dict(pid=14), dict(week_timing=False), dict(exit_code=1), dict(failure='failed'),
                    dict(task_mode=0), dict(allocator={}), dict(allocator=invalid),
                    dict(files_verified={}), dict(profile='base'),
                    dict(investment_timing=True), dict(investment_timing=1), dict(investment_timing=None),
                    dict(task_timing=True), dict(task_timing=1), dict(task_timing=None), dict(wave3='on')):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                report(folder, meta | bad)
        for name in list(meta['week_files']):
            path = folder / name
            original = path.read_bytes()
            path.write_bytes(original + b'\n')
            with self.assertRaisesRegex(ValueError, 'changed'):
                report(folder, meta)
            path.write_bytes(original)
        for bad in ('', self.engine[:-2], self.engine.replace(str(v3.TASK_MODE), '0'),
                    self.engine + '\n' + self.engine.replace('13,', '12,', 1)):
            (folder / 'engine.csv').write_text(bad)
            with self.assertRaisesRegex(ValueError, 'mask'):
                report(folder, meta)

    @patch('compare.inspect_run', return_value=({}, {}))
    def test_archive_calendar(self, inspect):
        for year, month, custom, first, days in ((1878, 10, False, '1878-11-01', 60),
                                                 (1878, 10, True, '1878-11-01', 120),
                                                 (1907, 12, True, '1908-01-01', 120)):
            with self.subTest(year=year, month=month, custom=custom):
                folder, meta = self.archive(year=year, month=month, custom=custom)
                result = report(folder, meta)
                self.assertEqual(len(result['days']), days)
                self.assertEqual(result['days'][0]['date'], first)
                self.assertNotIn('1908-02-29', [d['date'] for d in result['days']])
                if custom:
                    for bad in (dict(start='1908-01-02'), dict(days=60), dict(end=first)):
                        with self.assertRaises(ValueError):
                            report(folder, meta | bad)

    @patch('compare.inspect_run', return_value=({}, {}))
    def test_archive_valuation(self, inspect):
        folder, meta = self.archive(investment=True, offset=0)
        result = report(folder, meta, 4)
        self.assertEqual(result['valuation']['totals']['estimates'], 34)
        self.assertEqual(result['shift'], -6)
        path = folder / 'engine.csv.weekly.valuation'
        path.write_text(path.read_text().replace(',2,3,1,2,8,2,0,2', ',1,3,1,2,8,2,0,2', 1))
        with self.assertRaisesRegex(ValueError, 'changed'):
            report(folder, meta)
        meta['week_files'][path.name] = v3.digest(path)
        with self.assertRaisesRegex(ValueError, 'tick 16'):
            report(folder, meta)
        for offset in (1, 2):
            folder, meta = self.archive(investment=True, offset=offset)
            with self.assertRaisesRegex(ValueError, 'shift'):
                report(folder, meta)

    @patch('compare.inspect_run', return_value=({}, {}))
    def test_parallel_investment_setting_is_bound_to_native_evidence(self, inspect):
        from investment_report import WAVE3_COUNTERS

        folder, meta = self.archive(investment=True, offset=0)
        self.assertNotIn('wave3', report(folder, meta))
        for bad in ('on', 'off', None, True):
            with self.assertRaises(ValueError):
                report(folder, meta | dict(wave3=bad))

        path = folder / 'engine.csv.weekly.valuation'
        header, *rows = path.read_text().splitlines()
        header = header.replace('valuation,2,', 'valuation,3,')
        rows = [line + ',0' * len(WAVE3_COUNTERS) for line in rows]
        for mode, other in (('off', 'on'), ('on', 'off')):
            path.write_text('\n'.join([f'{header},{int(mode == "on")}', *rows]))
            meta['week_files'][path.name] = v3.digest(path)
            result = report(folder, meta | dict(wave3=mode))
            self.assertEqual(result['wave3'], mode)
            self.assertIs(result['valuation']['totals']['wave3']['enabled'], mode == 'on')
            for override in ({}, dict(wave3=other), dict(wave3=None), dict(wave3='auto')):
                with self.assertRaises(ValueError):
                    report(folder, meta | override)

    @patch('compare.inspect_run', return_value=({}, {}))
    def test_combined_archive(self, inspect):
        folder, meta = self.archive(investment=True, offset=0)
        path = folder / 'engine.csv.timings'
        path.write_text('\n'.join(self.timeline(offset=0)) + '\n')
        meta['task_timing'] = True
        meta['week_files'][path.name] = v3.digest(path)
        result = report(folder, meta)
        self.assertEqual(result['valuation']['totals']['estimates'], 34)
        timings = result['task_timing']
        self.assertEqual(timings['calls'], 480 * 3)
        self.assertEqual(timings['tasks'][0]['name'], 'HandleAutonomousInvestment')
        self.assertEqual(timings['tasks'][0]['max_ms'], 15)
        self.assertAlmostEqual(result['tasks'][0]['window_seconds'], 9.6)
        with self.assertRaises(ValueError):
            report(folder, meta | dict(task_timing=False))
        other = folder / 'engine.csv.timings.wall_profile'
        other.touch()
        with self.assertRaises(ValueError):
            report(folder, meta)
        other.unlink()
        path.write_text(path.read_text() + '\n')
        with self.assertRaisesRegex(ValueError, 'changed'):
            report(folder, meta)
        meta['week_files'][path.name] = v3.digest(path)
        with self.assertRaisesRegex(ValueError, 'trailing'):
            report(folder, meta)

    @patch('compare.inspect_run', return_value=({}, {}))
    def test_unexpected_files(self, inspect):
        folder, meta = self.archive()
        for suffix in ('weekly.tmp', 'weekly.invalid', 'weekly.valuation.tmp', 'weekly.valuation',
                       'timings', 'timings.other'):
            path = folder / ('engine.csv.' + suffix)
            path.touch()
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                report(folder, meta)
            path.unlink()
        del meta['week_files']['week-clock.txt']
        with self.assertRaisesRegex(ValueError, 'changed'):
            report(folder, meta)

    def test_cli_and_full_custom_archive(self):
        from tests.test_compare_custom import make_run
        from benchmark_config import capture_observations, input_config
        folder = self.path.parent
        meta = make_run(folder, tuned=True)
        settings = folder / 'input_settings.json'
        settings.write_text('{"Graphics":{"vsync":false,"display_mode":"windowed","setting_framerate_cap":"60"}}')
        meta.update(input_config(folder, tuned=True, vulkan=False), settings_sha256=v3.digest(settings), visible=False)
        meta.update(taskthreads_requested='auto', taskthreads=14, cpus=24,
                    worker_counts=dict(normal=12, below_normal=5))
        meta['command'].append('-taskthreads=14')
        (folder / 'logs/debug.1.log').write_text(
            '[12:00:00][pdx_task.cpp:87]: Spawning 12 normal worker threads\n'
            '[12:00:00][pdx_task.cpp:88]: Spawning 5 below normal worker threads\n')
        start, _ = benchmark.week_window(1902, 1, custom_save=True)
        self.trace(days=120, offset=0, step=125, start=start, pid=meta['pid'])
        (folder / 'week-clock.txt').write_text('101')
        (folder / 'engine.csv.weekly').write_text('\n'.join(self.rows))
        meta.update(week_timing=True, investment_timing=False,
                    week_files={name: v3.digest(folder / name) for name in benchmark.week_file_names()})
        capture_observations(folder, meta)
        (folder / 'run.json').write_text(json.dumps(meta))
        script = Path(benchmark.__file__).with_name('weekly_tasks.py')
        result = subprocess.run([sys.executable, '-B', script, folder, '--offset', '3', '--details'],
                                text=True, capture_output=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        data = json.loads(result.stdout)
        self.assertEqual(data['offset'], 3)
        for key in ('taskthreads_requested', 'taskthreads', 'cpus', 'worker_counts'):
            self.assertEqual(data[key], meta[key])
        self.assertEqual(data['renderer'], 'DX11')
        self.assertFalse(data['vulkan_requested'])
        self.assertIs(data['vsync'], False)
        self.assertIs(data['visible'], False)
        self.assertEqual(data['display_mode'], 'windowed')
        self.assertEqual(data['fps_cap'], '60')
        self.assertEqual(data['scheduler_requested'], 'default')
        self.assertEqual(data['scheduler_samples'], 1)
        self.assertEqual(data['scheduler_active_samples'], 1)
        self.assertEqual(data['task_mode'], v3.TASK_MODE)
        self.assertEqual(data['max_ideal_cores'], 2)
        self.assertEqual(data['days'][0]['hours'][0]['tasks'][0]['task_calls'], 3)
        (folder / 'logs/error.log').write_text('changed')
        with self.assertRaises(ValueError):
            report(folder, meta)

    def test_daily_slots_and_breakdown(self):
        trace = self.read()
        normal = summarize(trace)
        self.assertNotIn('tasks', normal['days'][0]['hours'][0])
        data = summarize(trace, details=True)
        self.assertEqual(len(data['days']), 60)
        self.assertAlmostEqual(data['window_seconds'] * 1000, sum(d['span_ms'] for d in data['days']))
        for i, row in enumerate(data['hours']):
            self.assertEqual((row['hour'], row['ticks']), (6*i, 60))
            self.assertAlmostEqual(row['span_ms'], 12_000)
            self.assertAlmostEqual(row['mean_span_ms'], 200)
            self.assertAlmostEqual(row['task_ms'], 1200)
            self.assertAlmostEqual(row['tasks'][0]['task_ms'], 1200)
            self.assertAlmostEqual(row['tasks'][0]['queue_ms'], 720)
        slots = data['days'][4]['hours']
        self.assertEqual([slot['hour'] for slot in slots], [0, 6, 12, 18])
        self.assertEqual(slots[0]['tasks'][0]['mode2_calls'], 2)
        self.assertEqual(slots[1]['tasks'][0]['mode2_calls'], 0)
        for slot in slots:
            self.assertAlmostEqual(slot['span_ms'], slot['execution_ms'] + slot['gap_ms'])
            self.assertAlmostEqual(slot['execution_ms'], slot['task_ms'] + slot['unattributed_exec_ms'])

    def test_midnight_ledger(self):
        trace = self.read()
        for frame in trace['frames'][16::28]:
            frame.update(span=.4, execution=.16, tasks={77: (2, .12)}, queues={77: (4, .06)},
                         scores={77: (0, 0)}, mode2={77: (0, 0)})
        result = summarize(trace)
        self.assertEqual((result['slowest_offset'], result['selected_days']), (4, 8))
        self.assertAlmostEqual(result['midnight_extra_ms'], 200)
        self.assertAlmostEqual(result['task_extra_ms'], 100)
        self.assertAlmostEqual(result['unattributed_exec_extra_ms'], 30)
        self.assertAlmostEqual(result['gap_extra_ms'], 70)
        self.assertAlmostEqual(result['tasks'][0]['queue_extra_ms'], 60)
        self.assertAlmostEqual(result['tasks'][1]['extra_ms'], -20)
        self.assertEqual(summarize(trace, 0)['slowest_offset'], 4)
        self.assertLess(summarize(trace, 0)['midnight_extra_ms'], 0)
        with self.assertRaises(ValueError):
            summarize(trace, -1)

    def test_score_ledger(self):
        for days, selected in ((60, 8), (120, 17)):
            for offset in range(3):
                self.trace(days=days, offset=offset)
                trace = self.read()
                first, chosen = trace['frames'][0], trace['frames'][16]
                self.assertEqual(first['scores'], {23: (1, .002)})
                self.assertEqual(first['mode2'], {23: (0, 0.0)})
                self.assertEqual(chosen['scores'], {23: (3, .008)})
                self.assertEqual(chosen['mode2'], {23: (2, .006)})
                result = summarize(trace, 4)
                task, = result['tasks']
                self.assertEqual(result['selected_days'], selected)
                self.assertAlmostEqual(result['task_extra_ms'], 0)
                self.assertAlmostEqual(task['queue_selected_ms'], 12)
                self.assertAlmostEqual(task['score_selected_ms'], 8)
                self.assertAlmostEqual(task['score_extra_ms'], 6)
                self.assertEqual(task['score_calls'], selected * 3)
                self.assertAlmostEqual(task['mode2_selected_ms'], 6)
                self.assertAlmostEqual(task['mode2_extra_ms'], 6)
                self.assertEqual(task['mode2_calls'], selected * 2)
                by_day = task['selected_midnights']
                self.assertEqual([r['day'] for r in by_day], list(range(4, days, 7)))
                self.assertEqual(by_day[0]['log_hour'], chosen['hour'])
                self.assertAlmostEqual(by_day[0]['mode2_ms'], 6)
                self.assertEqual(by_day[0]['mode2_calls'], 2)
                self.assertGreaterEqual(task['mode2_window_calls'], task['mode2_calls'])

    def test_score_empty_and_sparse(self):
        self.rows.pop(4)  # No tasks in the first matched tick.
        self.rows.insert(36, 'task,17,42,1,10,0,0,1,8,1,8')
        trace = self.read()
        self.assertEqual(trace['frames'][0]['scores'], {})
        self.assertEqual(trace['frames'][0]['mode2'], {})
        task = next(row for row in summarize(trace, 4)['tasks'] if row['key'] == '0x2a')
        for prefix in ('score', 'mode2'):
            self.assertAlmostEqual(task[prefix + '_selected_ms'], 1)
            self.assertAlmostEqual(task[prefix + '_extra_ms'], 1)
            self.assertEqual(task[prefix + '_calls'], 1)

    def test_all_scores_in_mode2_must_account_for_the_same_time(self):
        self.rows[4] = 'task,1,23,1,20,0,0,1,15,1,1'
        with self.assertRaisesRegex(ValueError, 'scoring counters'):
            self.read()
        self.rows[4] = 'task,1,23,1,20,0,0,1,15,1,15'
        frame = self.read()['frames'][0]
        self.assertEqual(frame['scores'], frame['mode2'])

    def test_score_bounds_and_versions(self):
        v1 = 'task,0,23,3,20,5,12'
        with self.assertRaises(ValueError):
            self.read([self.rows[0].replace('week,2,', 'week,1,'), *self.rows[1:]])
        for suffix in ('', ',1,2', ',3,9,1,4', ',0,2,0,0', ',1,4,0,1', ',1,4,2,3',
                       ',2,4,1,5', ',1,1,0,0,0', f',{2**64},1,1,1'):
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                self.read([*self.rows[:2], v1 + suffix, *self.rows[3:]])

    def test_header_and_clock(self):
        for header in ('', 'other,2,13,1000,61412688,61414128', 'week,1,13',
                       'week,3,13,1000,61412688,61414128', 'week,2,13,0,61412688,61414128',
                       f'week,2,13,{2**63},61412688,61414128'):
            with self.subTest(header=header), self.assertRaises(ValueError):
                self.read([header, *self.rows[1:]])
        t = self.args['times']
        for args in (dict(pid=14), dict(pid=0), dict(start=61412694, end=61414134),
                     dict(end=61414122), dict(origin=-1), dict(origin=float('inf')),
                     dict(origin=float('nan')), dict(times=t[:-1]), dict(times=t+[99]),
                     dict(times=t[::-1]), dict(times=t[:-1]+[float('nan')])):
            with self.assertRaises(ValueError):
                self.read(**args)

    def test_guards_and_order(self):
        rows = self.rows
        for bad in ([], rows[:-2], rows[:1]+rows[3:], rows+rows[-2:], rows[:5]+rows[3:],
                    rows[:3]+rows[5:7]+rows[3:5]+rows[7:], rows[:1]+rows[2:]):
            with self.assertRaises(ValueError):
                self.read(bad)
        for line in ('tick,0,61412681,61412682,101000,101030,0', 'tick,0,61412682,61412694,101000,101030,0',
                     'tick,0,61412682,61412682,0,101030,0', f'tick,0,61412682,61412682,101000,101030,{2**32}',
                     'tick,0,61412682,61412682,101000,101000,0', 'tick,0,61412682,61412682,101000,101201,0',
                     'tick,0,61412682,61412682,101000,101030,-1', 'tick,0,61412682,61412682,101000,101030'):
            with self.subTest(line=line), self.assertRaises(ValueError):
                self.read([rows[0], line, *rows[2:]])

    def test_task_bounds(self):
        for line in ('task,1,1,1,1,0,0', 'task,0,0,1,1,0,0', 'task,0,23,1,1,0,0',
                     f'task,0,{0x612f000},1,1,0,0', f'task,0,1,{2**32},1,0,0',
                     'task,0,1,0,1,0,0', 'task,0,1,1,11,0,0', 'task,0,1,1,10,0,1',
                     'task,0,1,1,10,1,11', 'task,0,1,1,10', 'task,0,1,3,1,0,0,0',
                     f'task,0,1,{2**64},1,0,0', 'task,0,0x1,1,1,0,0', 'task,0,1,1,1,-1,0'):
            with self.subTest(line=line), self.assertRaises(ValueError):
                self.read([*self.rows[:3], line + ',0,0,0,0', *self.rows[3:]])
        extra = [f'task,1,{100+i},1,0,0,0,0,0,0,0' for i in range(511)]
        frames = self.read([*self.rows[:5], *extra, *self.rows[5:]])['frames']
        self.assertEqual(len(frames[0]['tasks']), 512)
        with self.assertRaises(ValueError):
            self.read([*self.rows[:5], *extra, 'task,1,88,1,0,0,0,0,0,0,0', *self.rows[5:]])

    def test_clock_tolerance_and_ambiguity(self):
        self.assertAlmostEqual(self.read(origin=100.08)['max_error_ms'], 80)
        with self.assertRaises(ValueError):
            self.read(origin=100.081)
        t = self.args['times']
        for bad in (t[:-1] + [t[-1] + .081], [t[0] - .05] + t[1:-1] + [t[-1] + .05],
                    [t[0], t[1] - .05, t[2] + .05] + t[3:]):
            with self.assertRaises(ValueError):
                self.read(times=bad)
        self.trace(step=50)
        with self.assertRaisesRegex(ValueError, 'unique'):
            self.read()
