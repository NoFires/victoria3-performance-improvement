import hashlib
import json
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
        self.data.update(mode=9, batches=2, actions=84, calls=400, navy=300,
                         applied=399, navy_applied=299, cold=2)

    @staticmethod
    def record(data, reason='session_exit'):
        return {'reason=' + reason, '[action_batch] ' + ' '.join(
            f'{k}={v}' for k, v in data.items())}

    def test_region_evidence(self):
        values = dict.fromkeys(action_batch.REGION_FIELDS | {'expired'}, 0)
        values.update(rounds=185, work=185, claims=30, ranks=40, subjects=5,
                      calls=100, applied=75)
        for mode, backend in (('apply', 9),
                              ('check', 13)):
            data = dict(self.data, mode=backend)
            row = values.copy()
            if backend & action_batch.VERIFY:
                data.update(applied=0, navy_applied=0, checked=399, navy_checked=299)
                row.update(applied=0, checked=75)
            rec = self.record(data)
            rec.add('[region_batch] ' + ' '.join(f'{k}={v}' for k, v in row.items()))
            for records in [[], [rec, rec], [list(rec) + list(rec)]]:
                with self.assertRaises(ValueError):
                    action_batch.evidence(records, mode)
            result = action_batch.evidence(iter([rec]), mode)
            for key, value in [('mismatch', 1), ('error', -6), ('calls', 401), ('actions', 129), ('mode', 3)]:
                with self.subTest(key=key), self.assertRaises(ValueError):
                    action_batch.validate({**result, key: value}, mode)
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
    def test_launch_keeps_normal_replays_clean(self, check, spawn):
        with self.assertRaises(ValueError):
            benchmark.replay('base', save='ignored.v3', ai_trial='apply')
        with self.assertRaises(ValueError):
            benchmark.replay('tuned', ai_trial='apply')
        with self.assertRaises(ValueError):
            v3.launch(v3.EXE, ai_trial='apply')
        with self.assertRaises(ValueError):
            v3.launch(v3.EXE, ai_trial='check', test_args=['-debug_mode'], trace='x', week_window=(1, 2))
        check.assert_not_called()
        with patch.dict(os.environ, V3PERF_TEST_AI='9'):
            for args in ([], ['-debug_mode']):
                v3.launch(v3.EXE, test_args=args, trace='example')
                self.assertNotIn('V3PERF_TEST_AI', spawn.call_args.kwargs['env'])
            for mode in action_batch.MODES:
                spawn.reset_mock()
                with self.assertRaises(ValueError):
                    v3.launch(v3.EXE, test_args=['-debug_mode'], trace='example', ai_trial=mode)
                spawn.assert_not_called()
            self.assertEqual(os.environ['V3PERF_TEST_AI'], '9')

    def test_incomplete_or_mixed_evidence(self):
        for meta in ({'ai_trial': 'apply'}, {'action_counters': {}},
                     {'ai_trial': 'other', 'action_counters': {}},
                     {'ai_trial': 'check', 'action_counters': self.data}):
            with self.assertRaises(ValueError):
                compare.conditions(dict(custom_save=True, profile='tuned', **meta))


class RegionLaunch(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.exe = root / 'binaries' / 'victoria3.exe'
        self.exe.parent.mkdir()
        self.exe.touch()
        filename = 'ai_regional_objectives/example.txt'
        self.script = root / 'game' / 'common' / filename
        self.script.parent.mkdir(parents=True)
        self.script.write_bytes(b'original')
        self.enterContext(patch.object(action_batch, 'STOCK', {filename: v3.digest(self.script)}))
        self.enterContext(patch('v3.check_game'))
        self.spawn = self.enterContext(patch('v3.psutil.Popen'))
        self.enterContext(patch.dict(os.environ, V3PERF_TEST_AI='9'))
        self.enterContext(patch.object(v3, 'LOCAL', root / 'work area'))
        source = root / 'source'
        source.mkdir()
        save = source / 'sample.v3'
        header = b'game_date=1836.7.1\n'
        save.write_bytes(b'SAV0100abcdef12%08x\n' % len(header) + header)
        (source / 'content_load.json').write_text('{"enabledMods":[],"enabledUGC":[],"disabledDLC":[]}')
        (source / 'pdx_settings.json').write_text('{}')
        self.folder = v3.LOCAL / 'tuned_20261228_120000_123456'
        self.meta, self.content = benchmark.prepare_custom(save, source, self.folder)
        self.args = v3.benchmark_args(self.folder, self.meta['until'])
        self.trace = self.folder / 'engine.csv'

    def refuse(self, args, trace):
        for mode in ('check', 'apply'):
            self.spawn.reset_mock()
            with self.subTest(mode=mode), self.assertRaises((OSError, ValueError)):
                v3.launch(self.exe, test_args=args, trace=trace, ai_trial=mode)
            self.spawn.assert_not_called()

    def test_verified_isolated_playset(self):
        for mode in ('check', 'apply'):
            for vulkan in (False, True):
                args = v3.benchmark_args(self.folder, self.meta['until'], vulkan)
                v3.launch(self.exe, test_args=args, trace=self.trace, ai_trial=mode)
                cmd, kw = self.spawn.call_args
                self.assertEqual(cmd[0], [str(self.exe), *args])
                self.assertEqual(kw['env']['V3PERF_TEST_AI'], str(action_batch.MODES[mode]))

    def test_missing_redirected_or_overridden_userdir(self):
        self.refuse(self.args[1:], self.trace)
        self.refuse(['-userdir=elsewhere', *self.args[1:]], self.trace)
        self.refuse([*self.args, '-userdir=elsewhere'], self.trace)
        self.refuse([*self.args, '-mod=example'], self.trace)
        self.refuse(self.args, self.folder / 'other.csv')
        self.refuse(self.args, v3.LOCAL / 'other' / 'engine.csv')
        with patch.object(v3, 'LOCAL', v3.LOCAL / 'different'):
            self.refuse(self.args, self.trace)
        self.trace.touch()
        self.refuse(self.args, self.trace)

    def test_replay_cannot_trust_a_stale_preflight(self):
        source = v3.LOCAL.parent / 'source'
        real_snapshot = benchmark.session_log_snapshot

        def swap_playset(paths):
            other = next(d for d in v3.LOCAL.glob('tuned_*') if d != self.folder)
            (other / 'content_load.json').write_text('{"enabledMods": ["override"]}')
            return real_snapshot(paths)

        with (patch.object(benchmark, 'LOCAL', v3.LOCAL), patch('benchmark.check_game'),
              patch('benchmark.verify_install', return_value={}),
              patch('benchmark.session_log_snapshot', side_effect=swap_playset),
              self.assertRaisesRegex(ValueError, 'isolated playset changed')):
            benchmark.replay('tuned', game_dir=self.exe, save=source / 'sample.v3',
                             user_dir=source, ai_trial='apply')
        self.spawn.assert_not_called()

    def test_playset_rechecked_after_preflight(self):
        action_batch.check_scripts(self.exe, self.content)
        live = self.folder / 'content_load.json'
        archive = self.folder / 'input_content.json'
        live.write_text('{"enabledMods": []}')
        self.refuse(self.args, self.trace)
        for data in (b'{', b'{}', b'{"enabledMods": ["x"], "enabledMods": []}',
                     json.dumps({'enabledMods': [{'path': 'mod'}]}).encode(),
                     json.dumps({'enabledMods': [], 'enabledUGC': ['mod']}).encode()):
            live.write_bytes(data)
            archive.write_bytes(data)
            self.refuse(self.args, self.trace)
        live.unlink()
        self.refuse(self.args, self.trace)

    def test_changed_or_missing_script_at_launch(self):
        action_batch.check_scripts(self.exe, self.content)
        self.script.write_bytes(b'changed')
        self.refuse(self.args, self.trace)
        self.script.unlink()
        self.refuse(self.args, self.trace)
