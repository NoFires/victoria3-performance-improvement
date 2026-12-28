import hashlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import action_batch
import benchmark
import compare
import v3


class ActionExperiment(unittest.TestCase):
    def setUp(self):
        self.data = {k: 0 for k in action_batch.FIELDS}
        self.data.update(mode=1, batches=2, actions=84, calls=400, navy=300,
                         applied=399, navy_applied=299, cold=2)

    @staticmethod
    def record(data, reason='session_exit'):
        return {'reason=' + reason, '[action_batch] ' + ' '.join(
            f'{k}={v}' for k, v in data.items())}

    def test_evidence(self):
        rec = self.record(self.data)
        self.assertEqual(action_batch.evidence([rec], 'cpu'), self.data)
        for rows in [[], [rec, rec], [self.record(self.data, 'session_active')]]:
            with self.assertRaises(ValueError):
                action_batch.evidence(rows, 'cpu')
        for field, value in [('applied', 0), ('navy_checked', 1), ('mismatch', 1),
                             ('error', -6), ('calls', 401), ('batches', 0),
                             ('actions', 129), ('extra', 0), ('mode', 3)]:
            with self.subTest(field=field), self.assertRaises(ValueError):
                action_batch.evidence([self.record({**self.data, field: value})], 'cpu')

    def test_shadow(self):
        data = dict(self.data, mode=5, applied=0, navy_applied=0, checked=399, navy_checked=299)
        self.assertEqual(action_batch.evidence([self.record(data)], 'verify'), data)
        with self.assertRaises(ValueError):
            compare.conditions(dict(custom_save=True, profile='tuned', ai_schedule='verify',
                                    action_counters=data))

    def test_action_only_excludes_regional_work(self):
        for mode in ('cpu', 'verify'):
            data = self.data.copy()
            if mode == 'verify':
                data.update(mode=5, applied=0, navy_applied=0, checked=399, navy_checked=299)
            rec = self.record(data)
            rec.add('[region_batch] rounds=1')
            with self.assertRaisesRegex(ValueError, 'Unexpected regional filter'):
                action_batch.evidence([rec], mode)

    def test_region_evidence(self):
        values = dict.fromkeys(action_batch.REGION_FIELDS, 0)
        values.update(rounds=185, work=185, claims=30, ranks=40, subjects=5,
                      calls=100, applied=75)
        for mode, backend in (('region-cpu', 9),
                              ('region-check-cpu', 13)):
            data = dict(self.data, mode=backend)
            row = values.copy()
            if backend & action_batch.VERIFY:
                data.update(applied=0, navy_applied=0, checked=399, navy_checked=299)
                row.update(applied=0, checked=75)
            rec = self.record(data)
            rec.add('[region_batch] ' + ' '.join(f'{k}={v}' for k, v in row.items()))
            result = action_batch.evidence(iter([rec]), mode)
            self.assertEqual(result, dict(data, region=row))
            marked = dict(row, expired=2, rechecks=3)
            action_batch.validate(dict(data, region=marked), mode)
            for key, bad in [('changed', 1), ('rechecks', 1), ('expired', True),
                             ('expired', -1), ('expired', 4), ('mismatch', 1)]:
                with self.subTest(mode=mode, key=key), self.assertRaises(ValueError):
                    action_batch.validate(dict(data, region={**marked, key: bad}), mode)
            with self.assertRaises(ValueError):
                action_batch.evidence([self.record(data)], mode)
            for key, bad in [('work', 0), ('changed', 1), ('unknown', 1), ('calls', 4),
                             ('mismatch', 1), ('ranks', 39), ('extra', 1),
                             ('claims', True), ('checked', 12)]:
                with self.subTest(mode=mode, key=key), self.assertRaises(ValueError):
                    action_batch.validate(dict(data, region={**row, key: bad}), mode)

    def test_region_scripts(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            exe = root / 'binaries' / 'victoria3.exe'
            name = 'ai_regional_objectives/test.txt'
            path = root / 'game' / 'common' / name
            path.parent.mkdir(parents=True)
            path.write_bytes(b'original')
            stock = {name: hashlib.sha256(path.read_bytes()).hexdigest()}
            with patch.object(action_batch, 'STOCK', stock):
                action_batch.check_scripts(exe, {'enabledMods': []})
                for content in ({}, {'enabledMods': ['mod']}):
                    with self.assertRaises(ValueError):
                        action_batch.check_scripts(exe, content)
                path.write_bytes(b'changed')
                with self.assertRaises(ValueError):
                    action_batch.check_scripts(exe, {'enabledMods': []})
                path.write_bytes(b'original')
                path.with_name('extra.txt').touch()
                with self.assertRaises(ValueError):
                    action_batch.check_scripts(exe, {'enabledMods': []})

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_launcher(self, check, spawn):
        with self.assertRaises(ValueError):
            benchmark.replay('base', save='ignored.v3', ai_schedule='cpu')
        with self.assertRaises(ValueError):
            benchmark.replay('tuned', ai_schedule='cpu')
        with self.assertRaises(ValueError):
            v3.launch(v3.EXE, ai_schedule='cpu')
        check.assert_not_called()
        with patch.dict(os.environ, V3PERF_ACTION_BATCH='3', V3PERF_REGION_STOCK='1'):
            v3.launch(v3.EXE, test_args=['-debug_mode'], trace='example')
            self.assertNotIn('V3PERF_ACTION_BATCH', spawn.call_args.kwargs['env'])
            self.assertNotIn('V3PERF_REGION_STOCK', spawn.call_args.kwargs['env'])
            for mode, value in action_batch.MODES.items():
                v3.launch(v3.EXE, test_args=['-debug_mode'], trace='example', ai_schedule=mode)
                self.assertEqual(spawn.call_args.kwargs['env']['V3PERF_ACTION_BATCH'], str(value))
                self.assertEqual('V3PERF_REGION_STOCK' in spawn.call_args.kwargs['env'],
                                 bool(value & action_batch.REGION))
            self.assertEqual(os.environ['V3PERF_ACTION_BATCH'], '3')
