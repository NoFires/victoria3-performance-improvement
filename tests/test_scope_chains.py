"""Synthetic standard-entry replays for the opt-in chain experiment."""

import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import benchmark
import compare
import scope_chains as scope
from tests.test_compare_custom import make_run
import v3


class ScopeLaunch(unittest.TestCase):
    def test_custom_tuned_only(self):
        for profile, save, mode in [('base', 'test.v3', 'fast'), ('tuned', None, 'check'),
                                    ('tuned', 'test.v3', 'other')]:
            with self.subTest(profile=profile, mode=mode), self.assertRaisesRegex(ValueError, '--scope-test'):
                benchmark.replay(profile, save=save, scope_test=mode)

    def test_require_scope_build_before_preparing_inputs(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        folder = root / 'V3Performance'
        folder.mkdir()
        entry = b'V3FlushScopeType\0'
        profile = entry + b'V3FlushDiagnostics\0valuation,3,'
        with (patch('benchmark.resolve_exe', return_value=root / 'victoria3.exe'),
              patch('benchmark.check_game'), patch('benchmark.verify_install', return_value={'files': True}),
              patch('benchmark.prepare_custom', side_effect=RuntimeError('reached inputs')) as prepare):
            for core, queue in [(b'normal', b'normal'), (entry, b'normal'), (b'normal', entry),
                                (profile, profile), (entry, b'V3FlushScopeTypeExtra\0')]:
                (folder / 'V3Performance.dll').write_bytes(core)
                (folder / 'V3TaskQueue.dll').write_bytes(queue)
                with self.subTest(core=core, queue=queue), self.assertRaisesRegex(ValueError, 'ScopeChains'):
                    benchmark.replay('tuned', save=root / 'test.v3', scope_test='check')
            prepare.assert_not_called()
            (folder / 'V3TaskQueue.dll').write_bytes(entry)
            with self.assertRaisesRegex(RuntimeError, 'reached inputs'):
                benchmark.replay('tuned', save=root / 'test.v3', scope_test='fast')
            prepare.assert_called_once()

    @patch('v3.check_game')
    @patch('v3.psutil.Popen')
    def test_explicit_child_environment(self, start, _):
        span = scope.window(dict(start='2010-08-01', end='2010-11-29'))
        self.assertEqual(span, (61412688, 61415568))
        begin, end = scope.window(dict(start='1908-01-01', end='1908-05-01'))
        self.assertEqual(end - begin, 120 * 24)
        args = dict(test_args=['-handsoff'], trace=Path('run/engine.csv'))
        inherited = dict(V3PERF_SCOPE_TEST='fast', V3PERF_SCOPE_WINDOW='old')
        with patch.dict(os.environ, inherited):
            for options in ({}, args, dict(args, tuned=False)):
                v3.launch(v3.EXE, **options)
                self.assertFalse(inherited.keys() & start.call_args.kwargs['env'].keys())
            v3.launch(v3.EXE, **args, scope_test='check', scope_window=span)
            child = start.call_args.kwargs['env']
            self.assertEqual(child['V3PERF_SCOPE_TEST'], 'check')
            self.assertEqual(child['V3PERF_SCOPE_WINDOW'], '61412688,61415568')
            self.assertEqual(os.environ['V3PERF_SCOPE_TEST'], 'fast')
            for change in (dict(tuned=False), dict(test_args=[]), dict(trace=None), dict(week_window=span),
                           dict(scope_test=None), dict(scope_window=None), dict(scope_window=(begin, end - 6))):
                with self.subTest(change=change), self.assertRaises(ValueError):
                    v3.launch(v3.EXE, **(dict(args, scope_test='fast', scope_window=span) | change))


class ScopeEvidence(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base, self.run = Path(temp.name) / 'base', Path(temp.name) / 'tuned'
        make_run(self.base, False)
        self.meta = make_run(self.run, True)

    def write(self, mode='check', groups='3,8,2', **changes):
        self.meta['scope_test'] = mode
        row = dict(mode=mode, applied=int(mode == 'fast'), start_hour=60462264, end_hour=60465144,
                   entry_start=60462258, entry_stop=60465138, ticks=480, calls=0, fallback=0,
                   empty=0, typed=0, mismatch=0, overflow=0)
        if mode == 'check':
            row.update(calls=8, fallback=2, empty=2, typed=4)
        row.update(changes)
        (self.run / scope.MAIN).write_text(','.join(row) + '\n' + ','.join(map(str, row.values())) + '\n')
        (self.run / scope.CHAINS).write_text('groups,children,reused\n' + groups + '\n')
        scope.evidence(self.run, self.meta, capture=True)
        (self.run / 'run.json').write_text(json.dumps(self.meta))

    def test_diagnostic_preserves_error_and_state_checks(self):
        log = self.run / 'logs/error.log'
        log.write_text('[01:02:03]extra\n')
        self.meta['error_log_sha256'] = [v3.digest(log)]
        auto = self.run / 'save games/autosave.v3'
        auto.write_bytes(auto.read_bytes().replace(b'population=45', b'population=46'))
        self.write()
        result = compare.compare(self.base, self.run)
        self.assertTrue(result['diagnostic_only'])
        self.assertNotIn('speedup', result)
        self.assertEqual(result['tuned']['scope_type']['reused'], 2)
        self.assertFalse(result['same_simulation'])
        self.assertEqual(result['added_errors'], {'extra': 1})

    def test_tuned_control_requires_explicit_scope_pair(self):
        control = self.run.parent / 'off'
        make_run(control, True)
        self.write()
        result = compare.compare(control, self.run, scope_pair=True)
        self.assertTrue(result['diagnostic_only'])
        self.assertNotIn('speedup', result)
        self.write('fast', '0,0,1')
        result = compare.compare(control, self.run, scope_pair=True)
        self.assertTrue(result['scope_pair'])
        self.assertEqual(result['speedup'], 1.0)
        with self.assertRaisesRegex(ValueError, 'baseline then tuned'):
            compare.compare(control, self.run)
        for left, right in [(self.base, self.run), (self.run, control), (control, control),
                            (self.run, self.run)]:
            with self.subTest(left=left, right=right), self.assertRaises(ValueError):
                compare.compare(left, right, scope_pair=True)
        self.meta['files_verified'] = {k: 'c' * 64 for k in self.meta['files_verified']}
        self.write('fast', '0,0,1')
        with self.assertRaisesRegex(ValueError, 'Installation changed'):
            compare.compare(control, self.run, scope_pair=True)

    def test_fast_requires_first_use(self):
        self.write('fast', '0,0,1')
        self.assertEqual(compare.compare(self.base, self.run)['speedup'], 2.0)
        for change in (dict(groups='0,0,0'), dict(groups='0,0,2'), dict(groups='1,1,1'),
                       dict(groups='0,0,1', applied=0), dict(groups='0,0,1', calls=1)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.write('fast', **change)

    def test_no_mixed_weekly_or_unverified_timing_evidence(self):
        self.write('fast', '0,0,1')
        with self.assertRaisesRegex(ValueError, 'mutually exclusive'):
            compare.inspect_run(self.run, self.meta, weekly=True)
        with self.assertRaisesRegex(ValueError, 'Unexpected scope evidence'):
            compare.inspect_run(self.run, self.meta | dict(scope_test=None))
        for name in ('engine.csv.timings', 'engine.csv.timings.scope_type.tmp',
                     'engine.csv.timings.dispatch', 'engine.csv.weekly', 'engine.csv.weekly.valuation',
                     'week-clock.txt', 'weekly.json'):
            path = self.run / name
            path.touch()
            with self.subTest(name=name), self.assertRaises(ValueError):
                compare.inspect_run(self.run, self.meta)
            path.unlink()
        for name in ('week_timing', 'investment_timing', 'task_timing', 'week_files', 'wave3'):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'diagnostic only'):
                compare.inspect_run(self.run, self.meta | {name: False})

    def test_counters_and_window(self):
        for change in (dict(start_hour=60462265), dict(entry_start=60462264), dict(entry_stop=60465144),
                       dict(ticks=479), dict(applied=1), dict(mismatch=1), dict(overflow=1),
                       dict(fallback=3), dict(fallback=-1, typed=8), dict(groups='3,8,0'),
                       dict(groups='3,8,4'), dict(groups='3,7,2'), dict(groups='2,8,2'),
                       dict(empty=1, typed=5), dict(fallback=6, empty=2, typed=0), dict(groups='3,8,2\n3,8,2'),
                       dict(groups=f'3,8,{2**64}')):
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.write(**change)

    def test_missing_changed_and_unexpected_evidence(self):
        self.write()
        for change in (dict(scope_files={}), dict(scope_test=None), dict(scope_test='fast'),
                       dict(profile='base'), dict(custom_save=False)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                scope.evidence(self.run, self.meta | change)
        for name in (scope.MAIN, scope.CHAINS):
            path = self.run / name
            path.write_text(path.read_text().rstrip())
            with self.assertRaisesRegex(ValueError, 'hashes'):
                compare.compare(self.base, self.run)
            path.unlink()
            with self.assertRaises(ValueError):
                scope.evidence(self.run, self.meta, capture=True)
            self.write()
        (self.run / 'engine.csv.timings').touch()
        with self.assertRaises(ValueError):
            scope.evidence(self.run, self.meta, capture=True)
