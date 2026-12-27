"""Isolation and launch contracts. No installed game needed."""
import datetime as dt
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

import benchmark
import compare
import v3


class CustomRun(unittest.TestCase):
    def test_settings_and_save_isolated(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            dest = root / 'run'
            root = root / 'source'
            mod = root / 'mod/Example'
            mod.mkdir(parents=True)
            save = root / 'new game.v3'
            header = b'meta_data={\n\tgame_date=1843.1.1\n}\n'
            save.write_bytes(b'SAV0100abcdef12%08x\n' % len(header) + header)
            settings = root / 'pdx_settings.json'
            settings.write_text('{"game":{"autosave":"monthly"},"Account":{"test":1}}')
            playlist = root / 'content_load.json'
            playlist.write_text('{"enabledMods":[{"path":"mod/Example"}]}')
            inputs = [settings, save, playlist]
            before = [v3.digest(f) for f in inputs]
            meta, content = benchmark.prepare_custom(save, root, dest)
            self.assertEqual((meta['start'], meta['end']), ('1843-02-01', '1843-06-01'))
            self.assertEqual((meta['checkpoint'], meta['until']), ('1843.7.1', '1843.7.2'))
            self.assertEqual(content['enabledMods'][0]['path'], mod.resolve().as_posix())
            self.assertEqual(v3.digest(dest / 'save games/input.v3'), before[1])
            config = json.loads((dest / settings.name).read_text())
            self.assertNotIn('Account', config)
            self.assertEqual(config['game'], dict(autosave='halfyear', save_on_exit=False))
            (dest / 'save games/input.v3').write_bytes(b'changed')
            self.assertEqual([v3.digest(f) for f in inputs], before)

    def test_reject_overlapping_inputs_before_writing(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            source = root / 'input'
            source.mkdir()
            save = source / 'new.v3'
            settings = source / 'pdx_settings.json'
            settings.write_text('{}')
            playlist = source / 'content_load.json'
            playlist.write_text('{"enabledMods":[]}')
            header = b'game_date=1843.1.1\n'
            save.write_bytes(b'SAV0100abcdef12%08x\n' % len(header) + header)
            before = {p: p.read_bytes() for p in source.iterdir()}
            for dest in (source / 'run', root / 'input', root / 'existing'):
                if dest.name == 'existing':
                    dest.mkdir()
                with self.subTest(dest=dest.name), self.assertRaisesRegex(ValueError, '重叠'):
                    benchmark.prepare_custom(save, source, dest)
            self.assertEqual({p: p.read_bytes() for p in source.iterdir()}, before)
            playlist.write_text('{"enabledMods":[{"path":".."}]}')
            with self.assertRaisesRegex(ValueError, '重叠'):
                benchmark.prepare_custom(save, source, root / 'run')
            self.assertFalse((root / 'run').exists())

    def test_exclusive_cache_access_and_recovery(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(benchmark, 'LOCAL', Path(temp)):
            with self.assertRaisesRegex(ValueError, 'interrupted'):
                with benchmark.exclusive_run():
                    with self.assertRaisesRegex(RuntimeError, '按顺序'):
                        with benchmark.exclusive_run():
                            self.fail('Allowed a concurrent run')
                    raise ValueError('interrupted')
            with benchmark.exclusive_run():
                self.assertTrue((Path(temp) / 'benchmark.lock').exists())

    def test_mocked_replay_keeps_private_paths_out_of_run_metadata(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            user = root / 'private account'
            user.mkdir()
            source = user / 'personal.v3'
            header = b'game_date=1843.1.1\n'
            source.write_bytes(b'SAV0100abcdef12%08x\n' % len(header) + header)
            (user / 'content_load.json').write_text('{"enabledMods":[]}')
            (user / 'pdx_settings.json').write_text('{"Account":{"name":"test"}}')
            exe = root / 'private game/victoria3.exe'
            exe.parent.mkdir()
            exe.write_bytes(b'placeholder')

            def fake_launch(path, *, test_args, **kwargs):
                process = Mock(pid=9, args=[str(path), *test_args])
                process.cmdline.return_value = process.args
                process.wait.return_value = process.poll.return_value = 0
                return process

            def fake_collect(game, folder, history, *, timeout):
                self.assertEqual(timeout, 900)
                (folder / 'logs').mkdir()
                (folder / 'logs/error.1.log').write_text('early\n')
                history.poll()
                (folder / 'logs/error.log').write_text('late\n')

            local = root / 'workspace'
            with (patch.object(benchmark, 'LOCAL', local), patch('benchmark.check_game'),
                  patch('benchmark.launch', side_effect=fake_launch), patch('benchmark.collect', side_effect=fake_collect),
                  patch('builtins.print')):
                run = benchmark.replay('base', save=source, user_dir=user, game_dir=exe)
                meta = json.loads((run / 'run.json').read_text())
                self.assertFalse(meta['session_active'])
                self.assertEqual(meta['exit_code'], 0)
                self.assertEqual(compare.read_errors(run, meta['error_log_sha256']), {'early': 1, 'late': 1})
                self.assertEqual(meta['command'][:2], ['victoria3.exe', '-userdir=<isolated>'])
                self.assertNotIn('private', json.dumps(meta))
                self.assertTrue((local / 'custom-cache/shadercache').is_dir())
                with patch('benchmark.launch', side_effect=RuntimeError('interrupted')):
                    with self.assertRaisesRegex(RuntimeError, 'interrupted'):
                        benchmark.replay('base', save=source, user_dir=user, game_dir=exe)
                self.assertTrue((local / 'custom-cache/shadercache').is_dir())
                self.assertFalse((local / 'benchmark.lock').exists())

    def test_failed_game_preserves_exit_and_rotation_before_session_lookup(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            folder = root / 'run'
            (folder / 'logs').mkdir(parents=True)
            fixture = root / 'cache'
            fixture.mkdir()
            exe = root / 'victoria3.exe'
            exe.write_bytes(b'placeholder')
            meta = dict(until='1902.7.2', visible=False, custom_save=True)

            def fake_launch(path, *, test_args, **kwargs):
                game = Mock(pid=7, args=[str(path), *test_args])
                game.cmdline.return_value = game.args
                game.wait.return_value = game.poll.return_value = 12
                return game

            def fake_collect(game, dest, history, *, timeout):
                (dest / 'logs/error.1.log').write_text('before\n')
                history.poll()
                (dest / 'logs/error.log').write_text('failed\n')

            with (patch('benchmark.launch', side_effect=fake_launch),
                  patch('benchmark.collect', side_effect=fake_collect),
                  patch('benchmark.session_evidence', side_effect=OSError('locked')),
                  patch('builtins.print'), self.assertRaisesRegex(RuntimeError, '异常退出')):
                benchmark.run_game(folder, exe, fixture, {}, meta, False, False, False)

            evidence = json.loads((folder / 'run.json').read_text())
            self.assertEqual(evidence['exit_code'], 12)
            self.assertEqual(evidence['error_log_sha256'], [])
            failed = compare.read_errors(folder, evidence['failed_error_log_sha256'])
            self.assertEqual(failed, {'before': 1, 'failed': 1})
            with self.assertRaisesRegex(ValueError, 'exit cleanly'):
                compare.inspect_run(folder)
            self.assertTrue((fixture / 'shadercache').is_dir())

    def test_intervals_and_conflicts(self):
        self.assertEqual(benchmark.custom_plan(dt.datetime(1907, 12, 30))[1:],
                         (dt.datetime(1908, 5, 1), '1908.7.1', '1908.7.2'))
        self.assertEqual(benchmark.custom_plan(dt.datetime(1908, 9, 1))[2:],
                         ('1909.7.1', '1909.7.2'))
        for arg in [dict(year=1894), dict(war=1), dict(late=True), dict(navy_copy=True)]:
            with self.assertRaises(ValueError):
                benchmark.replay('base', save=Path('a.v3'), **arg)
        with self.assertRaises(ValueError):
            benchmark.replay('base', user_dir=Path('any'))

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_process_only_launch(self, _, start):
        with patch.dict(os.environ, {'V3PERF_ACTIVE': '1', 'V3PERF_TEST_TRACE': 'other'}):
            before = os.environ.copy()
            v3.launch(v3.EXE, tuned=False, test_args=['-handsoff'], visible=True)
            opts = start.call_args.kwargs
            self.assertEqual(opts['env']['V3PERF_ACTIVE'], '0')
            self.assertNotIn('V3PERF_TEST_TRACE', opts['env'])
            self.assertFalse(opts['startupinfo'].dwFlags & subprocess.STARTF_USESHOWWINDOW)
            v3.launch(v3.EXE, test_args=['-handsoff'], trace=Path('run/engine.csv'))
            opts = start.call_args.kwargs
            self.assertEqual(opts['env']['V3PERF_ACTIVE'], '1')
            self.assertEqual(opts['env']['V3PERF_TEST_TRACE'], str(Path('run/engine.csv')))
            self.assertTrue(opts['startupinfo'].dwFlags & subprocess.STARTF_USESHOWWINDOW)
            self.assertEqual(opts['env']['SteamAppId'], before.get('SteamAppId', '529340'))
            self.assertEqual(before, os.environ.copy())
        cond = dict(command=['game', '-userdir=x'])
        self.assertNotEqual(compare.conditions(cond), compare.conditions(dict(cond, visible=True)))

    def test_session_evidence_excludes_stale_records(self):
        with tempfile.TemporaryDirectory() as temp:
            log = Path(temp) / 'trace'
            record = b'===== Session =====\r\npid=123\r\nstage=runtime\r\nreason=session_active\r\n'
            log.write_bytes(record)
            offsets = benchmark.session_log_snapshot([log])
            with log.open('ab') as stream:
                stream.write(record.replace(b'123', b'321'))
            self.assertFalse(benchmark.session_evidence(offsets, 123))
            self.assertTrue(benchmark.session_evidence(offsets, 321))
            self.assertFalse(benchmark.session_evidence(offsets, 99))

    def test_session_evidence_after_rotation_or_truncation(self):
        with tempfile.TemporaryDirectory() as temp:
            log = Path(temp) / 'v3perf_error.log'
            record = (b'===== Session =====\npid=27\nstage=runtime\nreason=session_active\n'
                      b'activate_via=token\n')
            log.write_bytes(record.replace(b'27', b'28'))
            before = benchmark.session_log_snapshot([log])
            log.rename(log.with_suffix('.prev.log'))
            # A replacement can already be larger than the old file after the run.
            log.write_bytes(record + b'===== Snapshot =====\npid=27\nstage=runtime\nreason=periodic_snapshot\n')
            self.assertTrue(benchmark.session_evidence(before, 27))
            self.assertFalse(benchmark.session_evidence(before, 28))
            before = benchmark.session_log_snapshot([log])
            log.write_bytes(record)
            self.assertTrue(benchmark.session_evidence(before, 27))

    def test_session_evidence_new_fallback_log(self):
        with tempfile.TemporaryDirectory() as temp:
            primary, fallback = Path(temp) / 'primary', Path(temp) / 'fallback'
            primary.touch()
            before = benchmark.session_log_snapshot([primary, fallback])
            primary.unlink()
            self.assertFalse(benchmark.session_evidence(before, 42))
            fallback.write_bytes(b'===== Session =====\npid=42\nstage=runtime\nreason=session_active\n'
                                 b'activate_via=env\n')
            self.assertTrue(benchmark.session_evidence(before, 42))
