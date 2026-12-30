"""Synthetic launches and archived SP worker evidence. No game process is created."""

import argparse
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

import benchmark
from benchmark_config import capture_observations, input_config
from benchmark_install import MODULES
import benchmark_threads as threads
import compare
from tests.test_compare_custom import make_run
import v3


NORMAL = '[12:00:00][pdx_task.cpp:87]: Spawning 12 normal worker threads\n'
BELOW = '[12:00:00][pdx_task.cpp:88]: Spawning 5 below normal worker threads\n'


class NativeCpuCount(unittest.TestCase):
    @unittest.skipUnless(os.name == 'nt', 'GetNativeSystemInfo is Windows-specific')
    def test_python_cpu_override_does_not_change_expected_game_pools(self):
        with (patch('os.cpu_count', return_value=8), patch('ctypes.WinDLL') as dll):
            def system_info(ptr):
                ptr._obj.dwNumberOfProcessors = 16

            dll.return_value.GetNativeSystemInfo.side_effect = system_info
            meta = dict(command=['game'], **threads.thread_plan(None))
            self.assertEqual(meta['cpus'], 16)
        logs = Path(self.enterContext(tempfile.TemporaryDirectory()))
        log = logs / 'debug.log'
        log.write_text(NORMAL + BELOW.replace('5 below', '6 below'))
        threads.thread_evidence(meta, logs, capture=True)
        self.assertEqual(meta['worker_counts'], dict(normal=12, below_normal=6))
        log.write_text(NORMAL.replace('12 normal', '6 normal') + BELOW.replace('5 below', '4 below'))
        with self.assertRaisesRegex(ValueError, 'Unexpected worker counts'):
            threads.thread_evidence(meta, logs, capture=True)


class SinglePlayerThreads(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.enterContext(patch.object(threads, 'native_cpu_count', return_value=24))

    def test_default_auto_and_explicit_basis(self):
        with patch.object(threads, 'resolve_hybrid_taskthreads', return_value=14) as detect:
            self.assertEqual(threads.thread_plan(None), dict(taskthreads_requested=None, taskthreads=None, cpus=24))
            self.assertEqual(threads.thread_plan(14), dict(taskthreads_requested=14, taskthreads=14, cpus=24))
            detect.assert_not_called()
            self.assertEqual(threads.thread_plan('auto'), dict(taskthreads_requested='auto', taskthreads=14, cpus=24))
            detect.assert_called_once_with()
        with patch.object(threads, 'resolve_hybrid_taskthreads', return_value=None):
            plan = threads.thread_plan('auto')
            self.assertEqual(plan, dict(taskthreads_requested='auto', taskthreads=None, cpus=24))
            self.assertEqual(threads.thread_args(plan['taskthreads']), [])
        self.assertEqual(threads.expected_workers(24, None), dict(normal=19, below_normal=9))
        self.assertEqual(threads.expected_workers(24, 14), dict(normal=12, below_normal=5))

    def test_validation_before_launch(self):
        for token in ('auto', '4', '2147483647'):
            self.assertEqual(threads.parse_taskthreads(token), 'auto' if token == 'auto' else int(token))
        for token in ('3', '0', '-4', '2147483648', '1.5', 'default'):
            with self.subTest(token=token), self.assertRaises(argparse.ArgumentTypeError):
                threads.parse_taskthreads(token)
        for request in (True, 0, -1, 3, 14.0, '14', 'wrong', 2147483648):
            with self.subTest(request=request), self.assertRaises(ValueError):
                threads.thread_plan(request)

    def test_pinned_plan(self):
        def prepare(folder, *_):
            folder.mkdir()
            (folder / 'pdx_settings.json').write_text('{"Graphics":{"vsync":false}}')
            return {'mods_sha256': 'a' * 64}, {}

        with (patch.object(benchmark, 'LOCAL', self.root), patch('benchmark.check_game'),
              patch('benchmark.verify_install', return_value={}), patch('benchmark.prepare_fixture', side_effect=prepare),
              patch('benchmark.run_game') as run):
            benchmark.replay('base', year=1878)
        folder, meta = run.call_args.args[0], run.call_args.args[4]
        self.assertIsNone(meta['taskthreads'])
        self.assertIs(meta['vsync'], False)
        (folder / 'pdx_settings.json').write_text('{}')
        self.assertEqual(v3.digest(folder / 'input_settings.json'), meta['settings_sha256'])

    def test_auto_fallback_stays_distinct_from_omission(self):
        with patch.object(threads, 'resolve_hybrid_taskthreads', return_value=None):
            meta = dict(command=['game', '-userdir=run'], **threads.thread_plan('auto'))
        (self.root / 'debug.log').write_text(NORMAL.replace('12 normal', '19 normal') +
                                             BELOW.replace('5 below', '9 below'))
        threads.thread_evidence(meta, self.root, capture=True)
        self.assertIsNone(meta['taskthreads'])
        self.assertNotEqual(compare.conditions(meta), compare.conditions(meta | threads.thread_plan(None)))
        with self.assertRaisesRegex(ValueError, 'command'):
            threads.thread_evidence(meta | dict(command=[*meta['command'], '-taskthreads=14']), self.root)

    def test_missing_pool_does_not_seal_a_successful_run(self):
        folder = self.root / 'run'
        meta = make_run(folder, False)
        meta.update(threads.thread_plan(14), visible=False, files_verified={})
        (folder / 'logs/debug.1.log').write_text(NORMAL)
        exe = self.root / 'victoria3.exe'
        exe.write_bytes(b'placeholder')
        game = Mock(pid=13, args=[str(exe), '-userdir=' + folder.as_posix(), '-taskthreads=14'])
        game.wait.return_value = game.poll.return_value = 0
        game.cmdline.return_value = game.args
        with (patch('benchmark.launch', return_value=game), patch('benchmark.collect'), patch('builtins.print'),
              self.assertRaisesRegex(ValueError, 'worker counts')):
            benchmark.run_game(folder, exe, self.root, {}, meta, False, False, False)
        saved = json.loads((folder / 'run.json').read_text())
        self.assertEqual(saved['exit_code'], 0)
        self.assertEqual(saved['failure'], 'ValueError')
        self.assertIsNone(saved['worker_counts'])
        self.assertEqual(saved['error_log_sha256'], [])
        self.assertTrue((self.root / 'shadercache').is_dir())

    def test_mocked_custom_pair_and_results(self):
        exe = self.root / 'victoria3.exe'
        exe.write_bytes(b'placeholder')
        files = {str(name): 'a'*64 for name in MODULES}
        for name in MODULES:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_bytes(b'placeholder')
        runs = []

        def prepare(save, user_dir, folder):
            runs.append(folder)
            meta = make_run(folder, folder.name.startswith('tuned_'))
            (folder / 'pdx_settings.json').write_bytes((folder / 'input_settings.json').read_bytes())
            log = folder / 'logs/debug.log'
            log.write_text(log.read_text().replace('Spawning 4 simulation worker threads', ''))
            counts = NORMAL.replace('12 normal', '19 normal') + BELOW.replace('5 below', '9 below')
            (folder / 'logs/debug.5.log').write_bytes(counts.replace('\n', '\r\n').encode())
            return meta, {}

        def launch(path, *, tuned, test_args, **kwargs):
            self.assertFalse(any('taskthreads' in a for a in test_args))
            process = Mock(pid=17 if tuned else 13, args=[str(path), *test_args])
            process.cmdline.return_value = process.args
            process.wait.return_value = process.poll.return_value = 0
            return process

        with (patch.object(benchmark, 'LOCAL', self.root), patch('benchmark.check_game'),
              patch('benchmark.verify_install', return_value=files), patch('benchmark.mod_digest', return_value='b'*64),
              patch('benchmark.prepare_custom', side_effect=prepare), patch('benchmark.launch', side_effect=launch),
              patch('benchmark.collect'), patch('builtins.print'),
              patch.object(threads, 'resolve_hybrid_taskthreads', side_effect=AssertionError)):
            for profile in ('base', 'tuned'):
                benchmark.run_and_measure(argparse.Namespace(profile=profile, save=Path('test.v3'),
                                                             game_dir=exe))
        with (patch.object(compare, 'EXE_HASH', v3.digest(exe)),
              patch.object(threads, 'native_cpu_count', side_effect=AssertionError)):
            result = compare.compare(*runs)
        for folder, side in zip(runs, ('baseline', 'tuned'), strict=True):
            reports = [json.loads((folder / name).read_text()) for name in ('run.json', 'results.json')]
            for report in [result[side], *reports]:
                self.assertIsNone(report['taskthreads_requested'])
                self.assertIsNone(report['taskthreads'])
                self.assertEqual(report['cpus'], 24)
                self.assertEqual(report['worker_counts'], dict(normal=19, below_normal=9))
                self.assertEqual(report['renderer'], 'DX11')
                self.assertEqual(report['scheduler_requested'], 'off' if side == 'baseline' else 'default')
                if side == 'tuned':
                    self.assertEqual(report['task_mode'], v3.TASK_MODE)
                    self.assertEqual(report['scheduler_samples'], 1)
                    self.assertEqual(report['scheduler_active_samples'], 1)
                    self.assertEqual(report['max_ideal_cores'], 2)
                else:
                    self.assertNotIn('scheduler_samples', report)

    def test_archive_rejects_wrong_or_incomplete_pools(self):
        meta = dict(command=['game', '-taskthreads=14'], **threads.thread_plan(14))
        log = self.root / 'debug.1.log'
        log.write_text('x' * 70000 + '\n' + NORMAL)
        (self.root / 'debug.log').write_text(BELOW)
        (self.root / 'debug.other.log').write_text(NORMAL.replace('12 normal', '18 normal'))
        threads.thread_evidence(meta, self.root, capture=True)
        self.assertEqual(meta['worker_counts'], dict(normal=12, below_normal=5))
        for content in ('', BELOW.replace('5 below', '6 below'), BELOW + BELOW.replace('5 below', '6 below')):
            (self.root / 'debug.log').write_text(content)
            with self.subTest(content=content), self.assertRaisesRegex(ValueError, 'worker counts'):
                threads.thread_evidence(meta, self.root)
        # Identical but ignored overrides on both sides must not establish a valid pair.
        (self.root / 'debug.log').write_text(BELOW.replace('5 below', '6 below'))
        with self.assertRaisesRegex(ValueError, 'worker counts'):
            threads.thread_evidence(meta, self.root, capture=True)
        self.assertEqual(meta['worker_counts']['below_normal'], 6)

    def test_policy_and_actual_command_are_verified_separately(self):
        left, right = self.root / 'base', self.root / 'tuned'
        for folder in (left, right):
            meta = make_run(folder, folder == right)
            meta.update(threads.thread_plan(14))
            meta.update(input_config(folder, tuned=folder == right, vulkan=False), visible=False)
            meta['command'].append('-taskthreads=14')
            (folder / 'logs/debug.1.log').write_text(NORMAL + BELOW if folder == left else BELOW + NORMAL)
            threads.thread_evidence(meta, folder / 'logs', capture=True)
            capture_observations(folder, meta)
            (folder / 'run.json').write_text(json.dumps(meta))
        self.assertTrue(compare.compare(left, right)['same_simulation'])
        args = meta['command']
        for change in (dict(taskthreads=12), dict(taskthreads_requested=12), dict(taskthreads=14.0),
                       dict(command=args[:-1]), dict(command=args + ['-taskthreads=14']),
                       dict(command=args + ['--TaskThreads', '8']), dict(worker_counts=None),
                       dict(worker_counts=dict(normal=12.0, below_normal=5))):
            with self.subTest(change=change), self.assertRaises(ValueError):
                compare.inspect_run(right, meta | change)
        for key in threads.THREAD_FIELDS:
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare.inspect_run(right, {k: v for k, v in meta.items() if k != key})
        meta['taskthreads_requested'] = 'auto'
        (right / 'run.json').write_text(json.dumps(meta))
        with self.assertRaisesRegex(ValueError, 'Different benchmark'):
            compare.compare(left, right)
