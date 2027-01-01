"""Offline tests only. No game process, installation or remote services."""
from contextlib import redirect_stderr, redirect_stdout
import csv
from io import StringIO
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

from benchmark_package import LEGACY_DLLS, RUNTIME
import formation_compare as formation
import mp_run as run
import mp_compare as report


class MPTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.host, self.client = self.base / 'host', self.base / 'client'

    def test_module_pair_before_mp_preparation(self):
        mod = self.base / 'V3Performance'
        mod.mkdir()
        (self.base / 'version.dll').write_bytes(b'proxy')
        for name in LEGACY_DLLS:
            (mod / name).write_bytes(b'production')
        a = run.parse(['client', '--mode', '0'])
        a.exe = self.base / 'victoria3.exe'
        self.assertEqual(len(run.check_modules(a)), 5)
        core, queue = mod / 'V3Performance.dll', mod / 'V3TaskQueue.dll'
        entry = b'V3FlushDiagnostics\0'
        for mode in (0, run.RESET):
            a.mode = mode
            for old, new in ((b'production', entry), (b'V3FlushProfile\0', entry),
                             (entry, b'V3FlushProfile\0'), (entry, b'production')):
                core.write_bytes(b'mp_snapshot\0' + old)
                queue.write_bytes(new + b'valuation,3,')
                with self.subTest(mode=mode, core=old, queue=new), self.assertRaisesRegex(ValueError, '接口'):
                    run.check_modules(a)
        queue.write_bytes(entry + b'valuation,3,')
        core.write_bytes(entry)
        with self.assertRaisesRegex(ValueError, 'MP snapshots'):
            run.check_modules(a)
        core.write_bytes(entry + b'mp_snapshot\0')
        self.assertEqual(len(run.check_modules(a)), 5)

    def test_args(self):
        a = run.parse(['host', '--room', 'Test Room', '--save', 'example.v3',
                       '--mode', str(run.QUICK), '--taskthreads', '15', '--scheduler'])
        self.assertFalse(a.start)
        cmd = run.command(a, self.host)
        for flag in ('-taskthreads=15', '-loadsave=input', '-host_server=Test Room',
                     '-auto_run_num_players=2', '-auto_run_start_delay_sec=120'):
            self.assertEqual(cmd.count(flag), 1)
        self.assertFalse(any(s.startswith('-run_until') for s in cmd))
        env = run.child_env(a, self.host)
        self.assertEqual(env['V3PERF_TASK_TEST'], '17651365469197748224')
        self.assertEqual(env['V3PERF_TEST_SCHEDULER'], '1')
        self.assertEqual(Path(env['V3PERF_TEST_TRACE']).parent, self.host)

    def test_infra_parallel_explicit_per_endpoint(self):
        key = 'V3PERF_INFRA_PARALLEL'
        for role, folder in (('host', self.host), ('client', self.client)):
            args = [role, '--room', 'Test', '--no-shared-shadercache']
            if role == 'host':
                args.append('--new-game')
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(args + ['--mode', '0', '--infra-parallel'])
            args += ['--mode', str(run.RESET)]
            with patch.object(run.os, 'environ', {key: '1'}):
                self.assertNotIn(key, run.child_env(run.parse(args), folder))
            args.append('--infra-parallel')
            opt = run.parse(args)
            self.assertEqual(run.child_env(opt, folder)[key], '1')
            self.assertTrue(run.prepare(opt, folder)['infra_parallel'])
            with patch.object(run.sys, 'argv', ['mp_run.py', *args]), redirect_stdout(StringIO()) as out:
                run.main()
            self.assertTrue(json.loads(out.getvalue())['infra_parallel'])

    def test_infra_parallel_start_requires_task_diagnostics(self):
        exe = self.base / 'mock.exe'
        exe.touch()
        (self.base / 'version.dll').touch()
        mod = self.base / 'V3Performance'
        mod.mkdir()
        for name in RUNTIME:
            (mod / name).parent.mkdir(parents=True, exist_ok=True)
            (mod / name).write_bytes(name.encode())
        entry = b'V3FlushDiagnostics\0'
        queue = mod / 'V3TaskQueue.dll'
        queue.write_bytes(entry + b'valuation,3,')
        a = run.parse(['client', '--exe', str(exe), '--room', 'Test', '--mode', str(run.RESET),
                       '--no-shared-shadercache', '--infra-parallel', '--start'])
        win = {n: Mock() for n in ('pywintypes', 'win32con', 'win32event', 'win32process', 'win32service')}
        win['win32event'].WaitForSingleObject.return_value = win['win32event'].WAIT_OBJECT_0
        win['win32process'].CreateProcess.return_value = (Mock(), Mock(), 7, 0)
        win['win32process'].GetExitCodeProcess.return_value = 0
        with patch.dict(run.sys.modules, win), patch.object(run.v3, 'check_game'), \
                patch.object(run, 'subprocess'), patch.object(run, 'ctypes'), redirect_stdout(StringIO()) as out:
            with self.assertRaisesRegex(ValueError, 'MP snapshots'):
                run.start(a, self.client)
            queue.write_bytes(queue.read_bytes() + b'mp_snapshot\0')
            with self.assertRaisesRegex(ValueError, 'infrastructure'):
                run.start(a, self.client)
            win['win32process'].CreateProcess.assert_not_called()
            queue.write_bytes(queue.read_bytes() + b'[diag_infra_parallel]')
            run.start(a, self.client)
        self.assertTrue(json.loads(out.getvalue())['infra_parallel'])
        modules = json.loads((self.client / 'pid.json').read_text())['modules']
        self.assertEqual(modules.keys(), {'version.dll', *RUNTIME})
        self.assertEqual(len({v for k, v in modules.items() if k.endswith('plugin.json')}), 5)

    def test_check_resync_never_requests_full_reload(self):
        args = ['host', '--room', 'Test', '--new-game', '--mode', str(run.RESET)]
        with patch.dict(os.environ, {'V3PERF_AUTO_RESYNC': '1'}):
            self.assertNotIn('V3PERF_AUTO_RESYNC', run.child_env(run.parse(args), self.host))
        for invalid in (args[:-1] + ['0'], ['client', '--mode', str(run.RESET)]):
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(invalid + ['--check-resync'])
        opt = run.parse(args + ['--check-resync'])
        with patch.dict(os.environ, {'V3PERF_AUTO_RESYNC': '1'}):
            env = run.child_env(opt, self.host)
        self.assertNotIn('V3PERF_AUTO_RESYNC', env)
        self.assertEqual(env['V3PERF_CHECK_RESYNC'], '1')
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse(args + ['--auto-resync'])

    def test_control(self):
        a = run.parse(['client', '--mode', '0'])
        with patch.dict(os.environ, {'V3PERF_TASK_TEST': '1', 'V3PERF_TEST_TRACE': 'stale',
                                     'MIMALLOC_EAGER_COMMIT': '1',
                                     'MIMALLOC_ABANDONED_PAGE_DECOMMIT': '0'}):
            env = run.child_env(a, self.client)
            self.assertEqual({k: v for k, v in env.items() if k.upper().startswith(('V3PERF_', 'MIMALLOC_'))},
                             {'V3PERF_ACTIVE': '0'})
        self.assertFalse(any(s.startswith(('-loadsave', '-host_server', '-auto_run')) for s in run.command(a, self.client)))

    def test_public_room(self):
        room = 'VC1878Test'
        argv = ['client', '--room', room, '--mode', '16140901068790824960', '--mp-unlock', '32']
        output = StringIO()
        with patch.object(run.sys, 'argv', ['mp_run.py', *argv]), patch.object(run, 'start') as launch, \
                redirect_stdout(output):
            run.main()
        launch.assert_not_called()
        self.assertTrue(json.loads(output.getvalue())['preview'])
        self.assertNotIn(room, output.getvalue())
        a = run.parse([*argv, '--start'])
        self.assertNotIn(room, json.dumps(run.prepare(a, self.client)))
        for path in self.client.iterdir():
            self.assertNotIn(room, path.read_text())
        manual = run.parse(['client', '--mode', '0', '--manual-client', '--start'])
        for name in (room, 'V3_Alpha.Beta-1'):
            a = run.parse(['client', '--room', name, '--mode', '0', '--start'])
            host = run.parse(['host', '--room', name, '--mode', '0', '--new-game'])
            self.assertIn('-host_server=' + name, run.command(host, self.host))
            cmd = run.command(a, self.client)
            self.assertEqual([s for s in cmd if s.startswith('-join_server')], ['-join_server=' + name])
            cmd.remove('-join_server=' + name)
            self.assertEqual(cmd, run.command(manual, self.client))
            self.assertFalse(any(s.startswith(('-host_server', '-loadsave', '-auto_run', '-run_until')) for s in cmd))

    def test_unsafe_client_room(self):
        cases = [['--room=' + s] for s in ('', 'Test Room', '房间', 'A\tB', '-unsafe', 'A\nB', 'A\x00B', 'A&B',
                                           'A=secret', 'A"X', '123456789', 'SL:1234', '127.0.0.1', 'A/password')]
        cases += [['--room', 'Test', opt] for opt in ('--manual-client', '--new-game')]
        cases += [['--room', 'Test', opt, val] for opt, val in (
            ('--delay', '120'), ('--save', 'VC.v3'), ('--password', 'secret'), ('--server-id', '123456789'))]
        for args in cases:
            err = StringIO()
            with self.subTest(args=args), redirect_stderr(err), self.assertRaises(SystemExit):
                run.parse(['client', '--mode', '0', *args])
            self.assertNotIn('123456789', err.getvalue())
            self.assertNotIn('secret', err.getvalue())

    def test_reject_pre_roll(self):
        self.pair()
        log = self.host / 'logs/dedicated_server.log'
        joined = 'Player joined the game\nStarting auto run\n'
        second = 'Processing Tick: 1900.1.1.6'
        log.write_text(log.read_text().replace(joined, '').replace(second, joined + second))
        result = report.compare(self.host, self.client)
        self.assertEqual(result['status'], 'incomplete')
        self.assertIn('unverified_host_start', result['host']['issues'])

    def test_new_game_modes(self):
        for mode in (0, 1 << 62, 3 << 62, (1 << 62) | (1 << 32), run.v3.TASK_MODE | (1 << 62)):
            a = run.parse(['host', '--room', 'Test', '--new-game', '--mode', str(mode)])
            self.assertFalse(a.start)
            self.assertFalse(any(s.startswith('-loadsave') for s in run.command(a, self.host)))
            self.assertEqual(run.child_env(a, self.host).get('V3PERF_TASK_TEST'), str(mode) if mode else None)

    def test_mp_unlock_opt_in(self):
        with patch.dict(os.environ, {'V3PERF_MP_UNLOCK': '32'}):
            for mode in (0, run.RESET, run.FULL):
                a = run.parse(['client', '--mode', str(mode)])
                self.assertNotIn('V3PERF_MP_UNLOCK', run.child_env(a, self.client))
                self.assertEqual(a.mp_unlock, 0)
        for mode in (3 << 61, (3 << 61) | run.PACE, 16140901068790824960, run.FULL):
            a = run.parse(['client', '--mode', str(mode), '--mp-unlock', '32'])
            env = run.child_env(a, self.client)
            self.assertEqual(env['V3PERF_MP_UNLOCK'], '32')
            self.assertEqual(env['V3PERF_TASK_TEST'], str(mode))
            self.assertEqual(env['V3PERF_TEST_TRACE'], str(self.client / 'engine.csv'))
        self.assertEqual(run.prepare(a, self.client)['mp_unlock'], 32)
        for mode, value in ((0, '32'), (run.RESET, '32'), (1 << 61, '32'), (run.THREE, '32'),
                            (run.FULL, '1'), (run.FULL, '0x20'), (run.FULL, '+32')):
            with self.subTest(mode=mode, value=value), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(['client', '--mode', str(mode), '--mp-unlock', value])

    def test_formation_trace(self):
        key = 'V3PERF_FORMATION_TRACE'
        args = ['client', '--mode', str(run.RESET)]
        with patch.dict(os.environ, {key: 'stale'}):
            self.assertNotIn(key, run.child_env(run.parse(args), self.client))
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse(['client', '--mode', '0', '--formation-trace'])
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse([*args, '--formation-trace', 'outside'])
        a = run.parse([*args, '--formation-trace'])
        local = self.base.resolve() / '.local'
        with patch.object(run.v3, 'LOCAL', local):
            for folder in (self.client, local / 'mp' / '..' / 'outside', local / 'mp' / ('a' * 220)):
                with self.assertRaises(ValueError):
                    run.prepare(a, folder)
                self.assertFalse(folder.exists())
            folder = local / 'mp' / 'client_1'
            self.assertTrue(run.prepare(a, folder)['formation_trace'])
            trace = folder / 'formation'
            self.assertEqual(list(trace.iterdir()), [])
            self.assertEqual(run.child_env(a, folder)[key], str(trace))
            (trace / 'sample').write_bytes(b'keep')
            with self.assertRaises(FileExistsError):
                run.prepare(a, folder)
            self.assertEqual((trace / 'sample').read_bytes(), b'keep')

    def test_pop_witness_is_explicit_and_bounded(self):
        key = 'V3PERF_POP_WITNESS'
        spec = '60258984,60259344,159'
        args = ['client', '--mode', str(run.RESET), '--formation-trace']
        with patch.dict(os.environ, {key: spec}), patch.object(run.v3, 'LOCAL', self.base.resolve() / '.local'):
            folder = run.v3.LOCAL / 'mp' / 'client'
            self.assertNotIn(key, run.child_env(run.parse(args), folder))
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(args + ['--pop-witness', spec])
            args += ['--region-order', '--pop-witness']
            for bad in ('', '0,108,1', '5,108,1', '6,78,1', '6,109,1', '6,108,4096',
                        '6,108,-1', '6,2147483646,0', '6,4294967292,0', '6,108', '6,108,2,3',
                        '6,108,2,3,2', '6,108,0,1,4096', '6,108,1,1,5', '6,108,0,1,2,3'):
                with self.subTest(bad=bad), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                    run.parse(args + [bad])
            a = run.parse(args + [spec])
            self.assertEqual(run.child_env(a, folder)[key], spec)
            self.assertEqual(run.prepare(a, folder)['pop_witness'], spec)
            triple = '60258984,60259344,16,81,109'
            self.assertEqual(run.child_env(run.parse(args+[triple]),folder)[key],triple)

    def test_pop_object_trace(self):
        key = 'V3PERF_POP_OBJECT_TRACE'
        args = ['client', '--mode', str(run.RESET)]
        with patch.dict(os.environ, {key: '60259056,159'}):
            self.assertNotIn(key, run.child_env(run.parse(args), self.client))
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse(args + ['--pop-object-trace', '60259056,159'])
        args += ['--formation-trace', '--pop-object-trace']
        for bad in ('0,0', '1,2', '60259056,4096', '4294967298,2', '6,-1', '6,1,2', '6,',
                    '6,0,1,1', '6,1,3,2', '6,4,5,4096'):
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(args + [bad])
        local = self.base.resolve() / '.local'
        with patch.object(run.v3, 'LOCAL', local):
            for item in ('60259056,159', '6,0', '12,4095', '60259056,16,81,109'):
                self.assertEqual(run.child_env(run.parse(args + [item]), local / 'mp/client')[key], item)

    def test_region_order_explicit_per_endpoint(self):
        key = 'V3PERF_REGION_ORDER'
        local = self.base.resolve() / '.local'
        with patch.dict(os.environ, {key: '1'}), patch.object(run.v3, 'LOCAL', local):
            for role in ('host', 'client'):
                folder = local / 'mp' / role
                args = [role, '--mode', str(run.JOIN), '--room', 'Test', '--mp-unlock', '64']
                if role == 'host':
                    args.append('--new-game')
                for trace in ([], ['--formation-trace']):
                    a = run.parse(args + trace)
                    self.assertFalse(a.region_order)
                    self.assertNotIn(key, run.child_env(a, folder))
                args += ['--formation-trace', '--region-order']
                a = run.parse(args)
                self.assertFalse(a.start)
                self.assertEqual(run.prepare(a, folder)['region_order'], 1)
                env = run.child_env(a, folder)
                self.assertEqual(env[key], '1')
                self.assertEqual(env['V3PERF_MP_UNLOCK'], '64')
                self.assertEqual(env['V3PERF_FORMATION_TRACE'], str(folder / 'formation'))
                with patch.object(run.sys, 'argv', ['mp_run.py', *args]), patch.object(run, 'start') as launch, \
                        redirect_stdout(StringIO()) as out:
                    run.main()
                launch.assert_not_called()
                self.assertTrue(json.loads(out.getvalue())['region_order'])
        for mode, args in ((0, []), (0, ['--formation-trace']), (run.RESET, []),
                           (run.FULL, ['--formation-trace', '1']), (run.RESET, ['--formation-trace', '--mp-unlock', '64'])):
            with self.subTest(mode=mode, args=args), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(['client', '--mode', str(mode), '--region-order', *args])

    def test_region_order_observed_only_at_own_exit(self):
        self.pair()
        for folder in (self.host, self.client):
            meta = json.loads((folder / 'pid.json').read_text())
            raw = (folder / 'diagnostics.log').read_text()
            raw += ('[diag_formation] enabled=1 seen=4 saved=4 skipped=0 failed=0\n'
                    '[diag_region_order] enabled=1 added=5 moved=2 rejected=0 unowned=1 saved=5 failed=0\n')
            observed = run.region_order_evidence(raw, meta)
            self.assertEqual(observed, dict(enabled=1, added=5, moved=2, rejected=0, unowned=1, saved=5, failed=0))
            self.assertEqual(run.region_order_evidence(raw.replace('moved=2', 'moved=0'), meta)['moved'], 0)
            for old, new in [('pid=7', 'pid=8'), ('max_mp=', 'wrong='), ('active_mode=', 'stale='),
                             ('0xfff', '0x0'), ('session_exit', 'mp_snapshot'), ('diag_formation', 'missing'),
                             ('diag_region_order', 'missing'), ('moved=2', 'moved=?')]:
                self.assertEqual(run.region_order_evidence(raw.replace(old,new), meta), 'unknown')
            self.assertEqual(run.region_order_evidence(raw + raw, meta), 'unknown')
            wrong_role = 1 if folder == self.host else 2
            wrong = raw.replace('mp_role=' + str(3-wrong_role), 'mp_role=' + str(wrong_role))
            self.assertEqual(run.region_order_evidence(wrong, meta), 'unknown')
            self.assertEqual(run.region_order_evidence(raw + '[diag_formation] enabled=0\n', meta), 'unknown')

    def test_region_order_requires_batch_build(self):
        old = (b'[diag_formation] enabled=%u\0[diag_region_order] enabled=%u added=%u moved=%u '
               b'rejected=%u unowned=%u saved=%u failed=%u')
        self.assertFalse(run.has_batch_order(old))
        self.assertTrue(run.has_batch_order(old + b' ticks=%u batches=%u blocked=%u busy=%u\n'))

    def ordered_pair(self):
        self.pair()
        for p in (self.host, self.client):
            pid = p / 'pid.json'
            run.save_json(pid, dict(json.loads(pid.read_text()), region_order=1, formation_trace=True))
            with (p / 'diagnostics.log').open('a') as log:
                log.write('[diag_formation] enabled=1 seen=4 saved=4 skipped=0 failed=0\n'
                          '[diag_region_order] enabled=1 added=5 moved=' + ('0' if p == self.host else '2') +
                          ' rejected=0 unowned=0 saved=5 failed=0 ticks=10 batches=3 blocked=0 busy=0\n')

    def test_region_order_batch(self):
        self.ordered_pair()
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'observed')
        for p in (self.host, self.client):
            meta = json.loads((p / 'pid.json').read_text())
            raw = (p / 'diagnostics.log').read_text()
            order = run.region_order_evidence(raw, meta)
            self.assertEqual(order, dict(enabled=1, added=5, moved=0 if p == self.host else 2, rejected=0,
                                         unowned=0, saved=5, failed=0, ticks=10, batches=3, blocked=0, busy=0))
            self.assertEqual(r[meta['role']]['region_order_observed'], order)
            self.assertEqual(run.region_order_evidence(raw.replace(' busy=0', ''), meta), 'unknown')
            self.assertEqual(run.region_order_evidence(raw.replace('ticks=10', 'ticks=4294967296'), meta), 'unknown')

    def test_region_order_incomplete_pair(self):
        self.ordered_pair()
        log = self.client / 'diagnostics.log'
        raw = log.read_text()
        for before, after in [('diag_region_order', 'missing'), (' ticks=10 batches=3 blocked=0 busy=0', ''),
                              ('enabled=1 added', 'enabled=0 added'), ('rejected=0', 'rejected=1'),
                              ('unowned=0', 'unowned=1'), ('failed=0 ticks', 'failed=1 ticks'),
                              ('busy=0', 'busy=1'), ('blocked=0', 'blocked=1'), ('ticks=10', 'ticks=2'),
                              ('saved=5', 'saved=4'), ('batches=3', 'batches=0'), ('moved=2', 'moved=4'),
                              ('moved=2', 'moved=0'), ('skipped=0 failed=0', 'skipped=1 failed=0')]:
            with self.subTest(before=before, after=after):
                log.write_text(raw.replace(before, after))
                self.assertEqual(report.compare(self.host, self.client)['status'], 'incomplete')
        log.write_text(raw)
        pid = self.client / 'pid.json'
        meta = json.loads(pid.read_text())
        for changes in [dict(region_order=0), dict(region_order='1'), dict(formation_trace=False),
                        dict(region_order_observed={'enabled': 1})]:
            run.save_json(pid, dict(meta, **changes))
            self.assertEqual(report.compare(self.host, self.client)['status'], 'incomplete')
        log.write_text(raw.replace('oos=0/', 'oos=1/'))
        self.assertEqual(report.compare(self.host, self.client)['status'], 'oos')

    def test_region_order_archives(self):
        self.ordered_pair()
        pid = self.client / 'pid.json'
        meta = json.loads(pid.read_text())
        log = self.client / 'diagnostics.log'
        raw = log.read_text()
        # Older launchers failed to parse the new counters even when the native line survived.
        run.save_json(pid, dict(meta, region_order_observed='unknown', formation_trace='formation-trace'))
        self.assertEqual(report.compare(self.host, self.client)['status'], 'observed')
        log.write_text(raw.split(' ticks=10')[0] + '\n')
        r = report.compare(self.host, self.client)
        self.assertEqual(r['client']['region_order'], 'legacy')
        self.assertIn('unverified_region_order', r['issues'])
        run.save_json(pid, dict(meta, region_order=0))
        log.write_text(raw.split('[diag_region_order]')[0])
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        self.assertIn('unverified_region_order', r['issues'])

    def test_ship_join_only(self):
        mode = run.QUEUE_RESET | run.THREE
        for m in (mode, run.FULL):
            for role in ('host', 'client'):
                flags = ['--new-game', '--room', 'Test'] if role == 'host' else []
                a = run.parse([role, '--mode', str(m), '--mp-unlock', '96', *flags])
                self.assertEqual(run.child_env(a, self.client)['V3PERF_MP_UNLOCK'], '96')
        meta = dict(mode=mode, mp_unlock=96)
        line = 'reason=session_exit\n[diag_mp_unlock] mask=0x60 ship_hook=1\n'
        self.assertEqual(report.unlock_evidence([line], meta, 'active'), 96)
        self.assertEqual(report.unlock_evidence([line], dict(meta, mode=run.FULL), 'active'), 96)
        for bad in ('', line.replace('ship_hook=1','ship_hook=0'), line.replace('0x60','0x40'),
                    line.replace('session_exit','snapshot')):
            self.assertEqual(report.unlock_evidence([bad], meta, 'active'), 'unknown')
        for other in [mode ^ (1 << bit) for bit in (32,61,62,63)]:
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(['client', '--mode', str(other), '--mp-unlock', '96'])
            self.assertEqual(report.unlock_evidence([line], dict(meta,mode=other), 'active'), 'unknown')
        self.assertEqual(report.unlock_evidence([line], dict(meta, mode=run.QUICK), 'active'), 'unknown')

    def test_join_combat_opt_in(self):
        args = run.parse(['client', '--mode', str(run.THREE), '--mp-unlock', '64'])
        self.assertEqual(run.child_env(args, self.client)['V3PERF_MP_UNLOCK'], '64')
        for case in (0, run.RESET, run.QUEUE_RESET):
            with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(['client', '--mode', str(case), '--mp-unlock', '64'])
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse(['client', '--mode', str(run.QUICK), '--mp-unlock', '96'])
        meta = dict(mode=run.THREE, mp_unlock=64)
        sample = 'reason=session_exit\n[diag_mp_unlock] mask=0x40 ship_hook=0\n'
        self.assertEqual(report.unlock_evidence([sample], meta, 'active'), 64)
        self.assertEqual(report.unlock_evidence([sample.replace('hook=0', 'hook=1')], meta, 'active'), 'unknown')
        for bit in (62, 63):
            invalid = dict(meta, mode=run.THREE ^ (1 << bit))
            self.assertEqual(report.unlock_evidence([sample], invalid, 'active'), 'unknown')

    def test_reject(self):
        for argv in ('client --mode 0 --start', 'client --mode 0 --scheduler', 'host --mode 0',
                     'host --room A --mode 0 --new-game --save old.v3', 'client --mode 0 --new-game',
                     'client --mode 1', 'client --mode 0 --taskthreads 0', 'host --mode 0 --manual-client --room X --new-game'):
            with self.subTest(argv=argv), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(argv.split())

    def test_userdir(self):
        save = self.base / 'dummy.v3'
        save.write_bytes(b'synthetic')
        mod = self.base / 'mod'
        mod.mkdir()
        (mod / 'descriptor.mod').write_text('dummy')
        a = run.parse(['host', '--mode', '0', '--room', 'Test', '--save', str(save), '--mod', str(mod),
                       '--exe', str(self.base / 'game/bin/victoria3.exe')])
        meta = run.prepare(a, self.host)
        self.assertEqual(len(meta['mod_hashes']), 1)
        self.assertEqual((self.host / 'save games/input.v3').read_bytes(), b'synthetic')
        content = json.loads((self.host / 'content_load.json').read_text())
        self.assertEqual(content['enabledMods'], [{'path': str(mod.resolve())}])
        self.assertEqual(content['enabledUGC'], [])
        with self.assertRaises(FileExistsError):
            run.prepare(a, self.host)

    @unittest.skipUnless(os.name == 'nt', 'Windows Restart Manager')
    def test_resource_check(self):
        p = self.base.resolve() / 'synthetic.tmp'
        with p.open('wb') as f:
            f.write(b'x')
            f.flush()
            self.assertTrue(run.in_use([p], os.getpid()))
        self.assertFalse(run.in_use([p], os.getpid()))

    def pair(self, mode=run.FULL, dates=('1900.1.1.0', '1900.1.1.6', '1900.1.1.12', '1900.1.1.18')):
        for p in (self.host, self.client):
            (p / 'logs').mkdir(parents=True)
            host = p == self.host
            meta = dict(role='host' if host else 'client', pid=7, mode=mode, exit_code=0, cpus=16,
                        test_scheduler=0, taskthreads=15, workers=dict(normal=12, below_normal=6),
                        mod_hashes=[], modules={k: '0' * 64 for k in ('version.dll', *RUNTIME)},
                        delay=120 if host else None)
            run.save_json(p / 'pid.json', meta)
            native = ('Number of required players: 2\nStart delay (s): 120\nHosting Game...\n'
                      'Player joined the game\nStarting auto run\n') if host else ''
            with (p / 'tick_samples.csv').open('w') as f:
                f.write('date,boot_ms,perf_ns,utc_ns\n')
                for j, d in enumerate(dates):
                    if not j and not host:
                        continue
                    native += f'Processing Tick: {d}\n'
                    s = 3 * j
                    f.write(f'{d},{s * 1000},{s * 10**9},{(1704067200 + s) * 10**9}\n')
            (p / 'logs/dedicated_server.log').write_text(native)
            if not mode:
                continue
            with (p / 'engine.csv').open('w', newline='') as f:
                for i in range(11):
                    row = [7, i * 1000, 'BASE', 0, 1, 0, 10, 100, mode] + [100 + i] * 66
                    row[13] = 128
                    row[66] = 500 + 3 * i
                    csv.writer(f).writerow(row)
            lines = ['===== V3Performance Test\npid=7\nreason=session_active']
            for reason, time in [('mp_snapshot', '02'), ('session_exit', '10')]:
                lines += ['===== V3Performance Test', 'pid=7', f'reason={reason}',
                          f'timestamp_utc=2024-01-01T00:00:{time}Z',
                          f'[diag_runtime] hooks_mask=0xfff active_mode={mode} mp_role={2 if host else 1} max_mp={2 if host else 1}',
                          '[diag_mp] oos=0/0.0s dump=0 sync=0 mis=0 discon=0 inv_cmd_oos=0 snapshot_ok=1',
                          '[diag_error] oos_detail_lost=0',
                          '[diag_sync] checks=3 equal=3 skipped=0 lost=0 first_tick=11 last_tick=15',
                          '[diag_join] gen=7 bad_gen=0 oversized=0',
                          '[diag_slow] count=1 lost=0',
                          f'tasks_slow=1 role={2 if host else 1} h=12 span_ms=100..2200 wall_ms=2100.0 n=3 lost=0']
            (p / 'diagnostics.log').write_text('\n'.join(lines) + '\n')

    def test_archived_five_dll_pair(self):
        self.pair()
        for p in (self.host, self.client):
            path = p / 'pid.json'
            files = {k: '0' * 64 for k in ('version.dll', *LEGACY_DLLS)}
            run.save_json(path, dict(json.loads(path.read_text()), modules=files))
        self.assertEqual(report.compare(self.host, self.client)['status'], 'observed')

    def test_identical_invalid_module_manifests_do_not_verify(self):
        self.pair()
        files = {'version.dll': 'a'*64, **{name: 'b'*64 for name in RUNTIME}}
        wrong = dict(files)
        wrong['Play.exe'] = wrong.pop('V3TaskQueue.dll')
        partial = dict(files)
        del partial['plugins/v3_memory/plugin.json']
        for modules in (wrong, partial, {**files, 'V3Memory.dll': 'a'*64}, {**files, 'version.dll': None}, list(files)):
            with self.subTest(modules=modules):
                for p in (self.host, self.client):
                    path = p / 'pid.json'
                    run.save_json(path, dict(json.loads(path.read_text()), modules=modules))
                result = report.compare(self.host, self.client)
                self.assertEqual(result['status'], 'incomplete')
                for side in ('host', 'client'):
                    self.assertIn('missing_module_hashes', result[side]['issues'])

    def test_join_window(self):
        self.pair()
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'observed')
        self.assertEqual(r['host']['mp_unlock'], 'legacy')
        self.assertEqual((r['intervals'], r['host']['seconds']), (2, 6))
        self.assertEqual(r['client']['longest_ticks'][0]['seconds'], 3)
        self.assertEqual(r['host']['before_window']['pop_ig_hits'], 509)
        self.assertEqual(r['host']['mp_delta']['pop_ig_hits'], 18)
        self.assertEqual(r['client']['mp_delta']['market_hits'], 6)
        self.assertEqual(r['client']['mp_delta']['cnpm_calls'], 6)
        self.assertEqual(len(r['host']['slow']), 1)
        self.assertEqual(len(r['client']['slow']), 1)
        self.assertEqual(r['client']['slow_summary'], dict(count=1, lost=0, missing=0, peak_seq=1))
        self.assertNotIn('date', r['client']['sync'])
        self.assertAlmostEqual(r['client']['pace']['days_per_second'], 0.5 / 6)

    def test_client_scheduler_window(self):
        self.pair()
        meta = self.client / 'pid.json'
        meta.write_text(json.dumps(dict(json.loads(meta.read_text()), test_scheduler=1)))
        trace = self.client / 'engine.csv'
        rows = trace.read_text().splitlines()
        rows[1] = rows[1].replace('BASE,0,', 'BASE,9,')
        trace.write_text('\n'.join(rows))
        r = report.compare(self.host, self.client)
        self.assertIn('unverified_test_scheduler', r['issues'])
        self.assertEqual(r['client']['max_cores'], 9)
        self.assertIn('scheduler_window_inactive', r['client']['issues'])
        rows[6] = rows[6].replace('BASE,0,', 'BASE,3,')
        trace.write_text('\n'.join(rows))
        c = report.compare(self.host, self.client)['client']
        self.assertNotIn('scheduler_window_inactive', c['issues'])
        self.assertEqual(c['scheduler_window'], dict(samples=7, nonzero=1, maximum=3, max_gap_ms=1000))

    def test_week_lost_before_first_phase(self):
        self.pair()
        for path in (self.host, self.client):
            log = path / 'diagnostics.log'
            with log.open('a') as f:
                f.write('[diag_week] lost=0 sample_lost=0 id=0x308a sample=1/256 role=0\n')
        self.assertEqual(report.compare(self.host, self.client)['status'], 'observed')
        for path in (self.host, self.client):
            log = path / 'diagnostics.log'
            log.write_text(log.read_text().replace('[diag_week] lost=0', '[diag_week] lost=1'))
        r = report.compare(self.host, self.client)
        for role in ('host', 'client'):
            self.assertIn('unverified_week', r[role]['issues'])
        self.assertEqual(r['status'], 'incomplete')

    def test_client_week_samples(self):
        self.pair()
        path = self.client / 'diagnostics.log'
        row = ('\n[diag_week] lost=0 sample_lost=0 id=0x308a sample=1/256 role=1\n'
               'phase=42 n=2 wall_ms=2300.0 owner_ms=400.0 process_ms=4500.0\n'
               'tasks_phase=42 n=490 ms=2000.0 lost=0 top_rva_n_ms=5c762b0/2/870.0\n')
        body = path.read_text()
        path.write_text(body + row)
        c = report.compare(self.host, self.client)['client']
        self.assertEqual(c['week_totals'][0]['process_ms'], '4500.0')
        self.assertEqual(c['tasks'][0]['top_rva_n_ms'], '5c762b0/2/870.0')
        for bad in (row.replace(' role=1', ''), row.replace(' role=1', ' role=2'),
                    row.replace('lost=0', 'lost=1'), row.replace('tasks_phase=42', 'tasks_phase=66'),
                    row.replace('n=490', 'n=0'), row.replace('phase=42', 'phase=168'),
                    row.replace('role=1', 'role=2 role=1'), row + row, '', '\n[diag_week] unavailable=1\n'):
            path.write_text(body.replace('===== V3Performance Test\npid=7\nreason=session_exit',
                                         row + '===== V3Performance Test\npid=7\nreason=session_exit') + bad)
            c = report.compare(self.host, self.client)['client']
            self.assertIn('unverified_week', c['issues'])
            self.assertNotIn('week_totals', c)
            self.assertFalse(c.get('tasks'))
        path.write_text(body)
        host = self.host / 'diagnostics.log'
        host.write_text(host.read_text() + row.replace(' role=1', ''))
        self.assertEqual(report.compare(self.host, self.client)['host']['tasks'][0]['n'], '490')

    def test_paired_task_cpu(self):
        self.pair()
        head = ('[diag_week] lost=0 sample_lost=0 id=0x308a sample=1/256 role=1\n'
                'phase=42 n=1 wall_ms=2780.0 owner_ms=250.0 process_ms=2980.0\n'
                'tasks_phase=42 n=245 ms=2510.2 lost=0 top_rva_n_ms=5c762b0/1/950.6\n')
        trade = 'task_cpu=5c762b0 phase=42 n=1 wall_ms=950.6 owner_ms=100.0 process_ms=1150.0 lost=0\n'
        jobs = 'task_cpu=5c76310 phase=42 n=1 wall_ms=400.1 owner_ms=50.0 process_ms=1234.5 lost=0\n'
        log = self.client / 'diagnostics.log'
        body = log.read_text().replace('wall_ms=2100.0 n=', 'wall_ms=2100.0 owner_ms=300.0 process_ms=4500.0 n=')
        log.write_text(body+head+trade+jobs)
        c = report.compare(self.host,self.client)['client']
        self.assertEqual(c['task_cpu']['5c76310']['process_ms'], '1234.5')
        self.assertEqual(c['slow'][0]['owner_ms'], '300.0')
        log.write_text(body+head+trade+jobs.replace('n=1', 'n=2'))
        c = report.compare(self.host,self.client)['client']
        self.assertIn('task_cpu_count_mismatch', c['issues'])
        self.assertNotIn('task_cpu', c)
        for bad in (trade, trade*2, trade+jobs.replace('lost=0','lost=1'),
                    trade+jobs.replace('1234.5','?'), trade+jobs.replace('n=1','n=0'), ''):
            # A later snapshot without usable CPU rows must not retain an older pair.
            log.write_text(body.replace('===== V3Performance Test\npid=7\nreason=session_exit',
                                        head+trade+jobs+'===== V3Performance Test\npid=7\nreason=session_exit')+
                           head+bad)
            c = report.compare(self.host,self.client)['client']
            self.assertIn('unverified_task_cpu', c['issues'])
            self.assertNotIn('task_cpu', c)
            self.assertIn('week_totals', c)

    def test_check_time(self):
        self.pair()
        line = ('[diag_check_time] role=2 gen=7 n6=16 check6_ms=112.500 write6_ms=24.900 '
                'n54=16 check54_ms=315.221 write54_ms=100.500 overlap=0 lost=0\n')
        log = self.host / 'diagnostics.log'
        body = log.read_text()
        log.write_text(body+line)
        self.assertEqual(report.compare(self.host,self.client)['host']['check_time']['write6_ms'], '24.900')
        boundary = '===== V3Performance Test\npid=7\nreason=session_exit'
        prior = body.replace(boundary, line.replace('n6=16', 'n6=0')+boundary)
        log.write_text(prior+line)
        self.assertNotIn('unverified_check_time', report.compare(self.host,self.client)['host']['issues'])
        log.write_text(prior)
        self.assertIn('unverified_check_time', report.compare(self.host,self.client)['host']['issues'])
        for bad in (line*2, line.replace('role=2','role=1'), line.replace('gen=7','gen=0'),
                    line.replace('n6=16','n6=0'), line.replace('lost=0','lost=1'),
                    line.replace('overlap=0','overlap=1'), line.replace('112.500','nan')):
            log.write_text(body+bad)
            h = report.compare(self.host,self.client)['host']
            self.assertIn('unverified_check_time', h['issues'])
            self.assertNotIn('check_time', h)

    def test_infra_parallel_pair(self):
        self.pair()
        line = ('[diag_infra_parallel] ready=1 batches=3 states=3000 queued=2 committed=2 '
                'fallback=0 bad=0 overlapped=1 work_us=300 commit_us=5\n')
        host = self.host / 'diagnostics.log'
        host.write_text(host.read_text().replace('[diag_sync]', line + '[diag_sync]'))
        self.assertEqual(report.compare(self.host, self.client)['status'], 'observed')
        for folder in (self.host, self.client):
            pid = folder / 'pid.json'
            run.save_json(pid, dict(json.loads(pid.read_text()), infra_parallel=True))
            r = report.compare(self.host, self.client)
            self.assertEqual(r['status'], 'incomplete')
            if folder == self.host:
                self.assertIn('unverified_infra_parallel', r['issues'])
            else:
                self.assertIn('unverified_infra_parallel', r['client']['issues'])
        log = self.client / 'diagnostics.log'
        initial = log.read_text()
        zero = line.replace('batches=3', 'batches=4').replace('queued=2 committed=2', 'queued=0 committed=0')
        log.write_text(initial + zero)
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'observed')
        self.assertTrue(r['host']['infra_parallel']['shared_updates'])
        self.assertFalse(r['client']['infra_parallel']['shared_updates'])
        self.assertEqual(r['client']['infra_parallel']['batches'], 4)
        log.write_text(initial + line.replace('batches=3 states=3000', 'batches=2 states=3'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'observed')
        for role in ('host', 'client'):
            self.assertEqual(r[role]['infra_parallel']['scope'], 'process')
        for bad in ('ready=0', 'batches=0', 'batches=3001', 'states=0', 'committed=1', 'fallback=1', 'bad=1',
                    'overlapped=0', 'overlapped=4', 'states=3', 'work_us=-1', 'commit_us=x'):
            field = bad.split('=')[0]
            item = next(s for s in line.split() if s.startswith(field + '='))
            log.write_text(initial + line.replace(item, bad))
            self.assertEqual(report.compare(self.host, self.client)['status'], 'incomplete', bad)
        for invalid in (line + line, '===== V3Performance Test\npid=8\n' + line,
                        line.replace('batches=3 states=3000', 'batches=1 states=1')):
            log.write_text(initial + invalid)
            self.assertIn('unverified_infra_parallel', report.compare(self.host, self.client)['client']['issues'])

    def test_witness_evidence(self):
        self.ordered_pair()
        for folder in (self.client,self.host):
            path = folder / 'pid.json'
            run.save_json(path, dict(json.loads(path.read_text()), pop_witness='102,210,159'))
            with (folder / 'diagnostics.log').open('a') as log:
                log.write('[diag_pop_witness] recorded=26 saved=26 rejected=0 dropped=0 failed=0\n')
        r = report.compare(self.host,self.client)
        self.assertEqual(r['host']['pop_witness']['saved'],'26')
        path = self.client / 'pid.json'
        run.save_json(path, dict(json.loads(path.read_text()), pop_witness='102,108,159'))
        self.assertIn('incomplete_pop_witness', report.compare(self.host,self.client)['client']['issues'])
        log = self.client / 'diagnostics.log'
        log.write_text(log.read_text().replace('saved=26','saved=13'))
        run.save_json(path, dict(json.loads(path.read_text()), pop_witness='102,210,100'))
        r = report.compare(self.host,self.client)
        self.assertIn('unverified_pop_witness', r['issues'])
        self.assertIn('incomplete_pop_witness', r['client']['issues'])

    def test_three_block_witness_evidence(self):
        self.ordered_pair()
        for folder in (self.client,self.host):
            path = folder / 'pid.json'
            run.save_json(path, dict(json.loads(path.read_text()), pop_witness='102,210,16,81,109',
                                     pop_object_trace='174,16,81,109'))
            with (folder / 'diagnostics.log').open('a') as log:
                log.write('[diag_pop_witness] recorded=78 saved=78 rejected=0 dropped=0 failed=0\n')
                log.write('[diag_pop_objects] saved=3 failed=0 reason=none\n')
        details = report.compare(self.host,self.client)['client']
        self.assertEqual(details['pop_witness']['saved'],'78')
        self.assertEqual(details['pop_objects']['saved'],'3')
        log = self.host / 'diagnostics.log'
        log.write_text(log.read_text().replace('78 saved=78','39 saved=39').replace('saved=3 failed=0','saved=2 failed=0'))
        issues = report.compare(self.host,self.client)['host']['issues']
        self.assertIn('incomplete_pop_witness',issues)
        self.assertIn('incomplete_pop_objects',issues)

    def test_calendar_windows(self):
        self.pair(dates=('1836.2.28.12', '1836.2.28.18', '1836.3.1', '1836.3.1.6'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['client']['pace']['month_18_06_s'], [6.0])
        c = report.compare(self.host, self.client, before_hour=report.game_hour(report.stamp('1836.3.1.6')))
        self.assertEqual(c['client']['pace']['month_18_06_s'], [])
        self.assertEqual((c['intervals'], c['raw_intervals']), (1, 2))
        with self.assertRaises(ValueError):
            report.compare(self.host, self.client, before_hour=17)

    def test_unlock_pair(self):
        self.pair()
        lines = {0: '[diag_mp_unlock] mask=0x0 ship_hook=0', 32: '[diag_mp_unlock] mask=0x20 ship_hook=1'}
        for mask in (0, 32):
            for p in (self.host, self.client):
                pid = p / 'pid.json'
                run.save_json(pid, dict(json.loads(pid.read_text()), mp_unlock=mask))
                log = p / 'diagnostics.log'
                body = [s for s in log.read_text().splitlines() if not s.startswith('[diag_mp_unlock]')]
                log.write_text('\n'.join(body + [lines[mask]]) + '\n')
                r = report.compare(self.host, self.client)
                if p == self.host:
                    self.assertEqual(r['status'], 'incomplete')
                    self.assertIn('unverified_mp_unlock', r['issues'])
                else:
                    self.assertEqual(r['status'], 'observed')
                    self.assertEqual(r['client']['mp_unlock'], mask)
        valid = log.read_text()
        for bad in ('', lines[0], lines[32].replace('ship_hook=1', 'ship_hook=0'), lines[0] + '\n' + lines[32]):
            with self.subTest(bad=bad):
                log.write_text(valid.replace(lines[32], bad))
                r = report.compare(self.host, self.client)
                self.assertEqual(r['status'], 'incomplete')
                self.assertIn('unverified_mp_unlock', r['client']['issues'])
        log.write_text(valid.replace('reason=mp_snapshot', 'reason=mp_snapshot\n' + lines[0]))
        self.assertEqual(report.compare(self.host, self.client)['status'], 'incomplete')

    def test_unlock_needs_mode(self):
        self.pair(run.RESET)
        for p in (self.host, self.client):
            pid = p / 'pid.json'
            run.save_json(pid, dict(json.loads(pid.read_text()), mp_unlock=32))
            with (p / 'diagnostics.log').open('a') as f:
                f.write('[diag_mp_unlock] mask=0x20 ship_hook=1\n')
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        self.assertIn('unverified_mp_unlock', r['host']['issues'])

    def test_unlock_needs_trace_and_runtime(self):
        self.pair()
        for p in (self.host, self.client):
            pid = p / 'pid.json'
            run.save_json(pid, dict(json.loads(pid.read_text()), mp_unlock=32))
            with (p / 'diagnostics.log').open('a') as f:
                f.write('[diag_mp_unlock] mask=0x20 ship_hook=1\n')
        (self.host / 'engine.csv').write_text('')
        log = self.client / 'diagnostics.log'
        log.write_text(log.read_text().replace(f'active_mode={run.FULL}', f'active_mode={run.RESET}'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        for side in ('host', 'client'):
            self.assertEqual(r[side]['mp_unlock'], 'unknown')
            self.assertIn('unverified_mp_unlock', r[side]['issues'])

    def test_fixed_calendar(self):
        self.pair(dates=('1836.2.28.12', '1836.2.28.18', '1836.3.1', '1836.3.1.6'))
        (self.client / 'tick_samples.csv').rename(self.client / 'unused.csv')
        (self.client / 'measure').mkdir()
        for hours, valid in (((1410, 1416, 1422), True), ((1410, 1440, 1446), True),
                             ((1410, 1416, 1446), False), ((1410, 1440, 1422), False),
                             ((1410, 1440, 1452), False), ((1410, 1440), False)):
            with self.subTest(hours=hours):
                (self.client / 'measure/events.csv').write_text(
                    'kind,value,boot_ms,perf_ns,utc_ns\n' + ''.join(
                        f'tick,{h},{3000*i},{3*i*10**9},{(1704067200 + 3*i)*10**9}\n'
                        for i, h in enumerate(hours, 1)))
                r = report.compare(self.host, self.client)
                if valid:
                    self.assertEqual(r['status'], 'observed')
                    self.assertEqual(r['common'], ['1836-02-28T18:00:00', '1836-03-01T06:00:00'])
                    self.assertEqual((r['intervals'], r['client']['seconds']), (2, 6))
                    self.assertEqual(len(r['host']['longest_ticks']), 2)
                else:
                    self.assertEqual(r['status'], 'incomplete')
                    self.assertIn('missing_tick_times', r['client']['issues'])
                    self.assertEqual(r['intervals'], 0)

    def test_malformed_native_tick(self):
        self.pair()
        p = self.host / 'logs/dedicated_server.log'
        raw = p.read_text()
        for date in ('1900.1.1.6.0', '1900.2.30', 'bad date'):
            with self.subTest(date=date):
                p.write_text(raw.replace('1900.1.1.6', date))
                r = report.compare(self.host, self.client)
                self.assertEqual(r['status'], 'incomplete')
                self.assertEqual(r['intervals'], 0)

    def test_missing_march_tick(self):
        self.pair(dates=('1836.2.28.12', '1836.2.28.18', '1836.3.1.6', '1836.3.1.12'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        self.assertIn('noncontiguous_ticks', r['host']['issues'])
        self.assertEqual(r['intervals'], 0)

    def test_spurious_leap_day(self):
        self.assertIsNone(report.stamp('1876.2.29'))
        self.assertIsNone(report.stamp('1876.2.29.6'))
        self.pair(dates=('1908.2.28.12', '1908.2.28.18', '1908.2.29.0', '1908.2.29.6'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        self.assertEqual(r['intervals'], 0)

    def test_slow_ring(self):
        self.pair()
        p = self.client / 'diagnostics.log'
        head, tail = p.read_text().rsplit('===== V3Performance', 1)
        tail = tail.replace('count=1 lost=0', 'count=4 lost=1').replace('tasks_slow=1', 'tasks_slow=4')
        p.write_text(head + '===== V3Performance' + tail.replace('2100.0', '51000.0'))
        info = report.compare(self.host, self.client)['client']
        self.assertEqual(len(info['slow']), 2)
        self.assertEqual(info['slow_summary'], dict(count=4, lost=1, missing=2, peak_seq=4))
        self.assertIn('incomplete_slow_tasks', info['issues'])

    def test_refuse_invalid_observations(self):
        self.pair()
        path = self.host / 'logs/dedicated_server.log'
        path.write_text(path.read_text().replace('players: 2', 'players: 1').replace('Starting auto run', ''))
        path = self.client / 'diagnostics.log'
        path.write_text(path.read_text().replace('bad_gen=0', 'bad_gen=1').replace('max_mp=1', 'max_mp=2'))
        path = self.client / 'pid.json'
        path.write_text(path.read_text().replace('"normal": 12', '"normal": 9'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        self.assertIn('unverified_host_start', r['host']['issues'])
        for issue in ('join_fault', 'wrong_role', 'worker_mismatch'):
            self.assertIn(issue, r['client']['issues'])

    def test_first_diff_before_native_oos(self):
        dates = [f'1878.10.{day}.{hour}' for day in range(1, 9) for hour in (0, 6, 12, 18)]
        self.pair(dates=dates)
        path = self.client / 'diagnostics.log'
        path.write_text(path.read_text().replace('equal=3', 'equal=2 first_diff_tick=24 first_diff_hour=60257982'))
        for p in (self.host, self.client):
            with (p / 'logs/dedicated_server.log').open('a') as f:
                f.write('OOS Detected!\n')
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'oos')
        self.assertEqual(r['common'], ['1878-10-01T06:00:00', '1878-10-07T00:00:00'])
        self.assertEqual((r['intervals'], r['raw_intervals']), (23, 30))
        self.assertEqual(r['raw_common'][-1], '1878-10-08T18:00:00')
        self.assertEqual((r['host']['ticks'], r['client']['ticks']), (32, 31))
        for side in ('host', 'client'):
            self.assertEqual(r[side]['seconds'], 69)
            self.assertEqual(r[side]['pace']['week_00_06_s'], [3.0])
        limited = report.compare(self.host, self.client, before_hour=60257952)
        self.assertEqual(limited['status'], 'oos')
        self.assertEqual(limited['client']['pace']['week_00_06_s'], [])
        later = report.compare(self.host, self.client, before_hour=60258000)
        self.assertEqual(later['common'], r['common'])

    def test_earlier_tick_counter_difference_limits_pace(self):
        dates = [f'1878.10.{d}.{h}' for d in range(1, 5) for h in (0, 6, 12, 18)]
        self.pair(dates=dates)
        start = report.game_hour(report.stamp(dates[0]))
        for p, role in ((self.host, 2), (self.client, 1)):
            meta = json.loads((p / 'pid.json').read_text())
            run.save_json(p / 'pid.json', dict(meta, formation_trace=True, region_order=1,
                                               pop_witness=f'{start},{start+108},16,81,109'))
            path = p / 'diagnostics.log'
            raw = path.read_text().replace('[diag_join]', f'[diag_check_time] role={role} gen={role+7}\n[diag_join]')
            if role == 1:
                raw = raw.replace('equal=3', f'equal=2 first_diff_tick=14 first_diff_hour={start+84}')
            path.write_text(raw + '[diag_pop_witness] recorded=39 saved=39 rejected=0 dropped=0 failed=0\n')
            (p / 'formation').mkdir()
            (p / 'formation/tick-counts-0000.bin').write_bytes(b''.join(
                formation.TICK.pack(role+7, start+6*i, role, 20+i, i, 500-(194 if i==13 and role==1 else 0), i, 1, i)
                for i in range(15)))
            # OOS before the second witness window must not hide the earlier counter difference.
            (p / 'formation/pop-witness-0000.bin').write_bytes(b''.join(
                formation.WITNESS.pack(role+7, role, start+6*i, block, 3*i+j, 0, 998, 6, 20, 99, 123, 456)
                for i in range(13) for j, block in enumerate((16, 81, 109))))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'oos')
        self.assertIn('incomplete_pop_witness', r['client']['issues'])
        self.assertNotIn('unverified_tick_counts', r['issues'])
        self.assertEqual(r['client']['first_diff']['hour'], start+84)
        self.assertEqual(r['intervals'], 11)
        self.assertEqual(r['client']['first_diff']['earlier_counters'],
                         dict(logic_hour=start+78, tick=33, client_minus_host={'seed_count': -194}))
        self.assertEqual(report.compare(self.host, self.client, before_hour=start+24)['intervals'], 2)
        (self.client / 'formation/tick-counts-0000.bin').write_bytes(b'short')
        bad = report.compare(self.host, self.client)
        self.assertIn('unverified_tick_counts', bad['issues'])
        self.assertNotIn('earlier_counters', bad['client']['first_diff'])

    def test_infra_counters_oos_even_with_equal_seeds(self):
        # The travel_connection counter is outside the per-tick RNG/command trace.
        dates = ('1879.12.21.12', '1879.12.21.18', '1879.12.22.0', '1879.12.22.6', '1879.12.22.12')
        self.pair(dates=dates)
        for p, role in ((self.host, 2), (self.client, 1)):
            meta = json.loads((p / 'pid.json').read_text())
            run.save_json(p / 'pid.json', dict(meta, formation_trace=True, region_order=1))
            path = p / 'diagnostics.log'
            timing = (f'[diag_check_time] role={role} gen=7 n6=3 check6_ms=1.0 write6_ms=0.2 '
                      'n54=3 check54_ms=2.0 write54_ms=0.5 overlap=0 lost=0\n')
            raw = path.read_text().replace('[diag_join]', timing + '[diag_join]')
            raw = raw.replace('first_tick=11 last_tick=15', 'first_tick=1786 last_tick=1788')
            if role == 1:
                raw = raw.replace('equal=3', 'equal=2 first_diff_tick=1788 first_diff_hour=60268566')
                raw = raw.replace('oos=0/', 'oos=1/').replace('dump=0 sync=0 mis=0', 'dump=1 sync=1788 mis=1')
                raw = raw.replace('[diag_join]', 'oos_diff: [4:Counters]\n[diag_join]')
            path.write_text(raw)
            (p / 'formation').mkdir()
            (p / 'formation/tick-counts-0000.bin').write_bytes(b''.join(
                formation.TICK.pack(7, report.game_hour(report.stamp(date)), role, 1785+i, i, 152397029, i, 1, i)
                for i, date in enumerate(dates)))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'oos')
        self.assertNotIn('unverified_tick_counts', r['issues'])
        self.assertEqual(r['client']['first_diff'], dict(tick=1788, hour=60268566, categories={'4': 'Counters'}))
        self.assertEqual(r['common'], ['1879-12-21T18:00:00', '1879-12-22T00:00:00'])

    def test_first_diff_after_february(self):
        self.pair(dates=('1836.2.28.12', '1836.2.28.18', '1836.3.1', '1836.3.1.6', '1836.3.1.12'))
        path = self.client / 'diagnostics.log'
        path.write_text(path.read_text().replace('equal=3', 'equal=2 first_diff_tick=0 first_diff_hour=59884782'))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['common'], ['1836-02-28T18:00:00', '1836-03-01T00:00:00'])
        for side in ('host', 'client'):
            self.assertEqual(r[side]['counter_ms'], 3000)
            self.assertEqual(r[side]['mp_delta']['market_hits'], 3)
            self.assertEqual(len(r[side]['longest_ticks']), 1)

    def test_first_diff_categories_survive_resync(self):
        self.pair()
        path = self.client / 'diagnostics.log'
        raw = path.read_text().replace('equal=3', 'equal=2 first_diff_tick=0 first_diff_hour=unknown')
        raw = raw.replace('oos=0/', 'oos=1/').replace('dump=0 sync=0 mis=0', 'dump=1 sync=0 mis=2')
        raw = raw.replace('[diag_join]', 'oos_diff: [7:Pops] [8:Countries]\n[diag_join]')
        before, after = raw.split('reason=session_exit')
        later = before + 'reason=session_exit' + after.replace('dump=1 sync=0 mis=2', 'dump=2 sync=0 mis=1').replace(
            '[7:Pops] [8:Countries]', '[55:MilitaryFormations]')
        for sample in (raw, later):
            path.write_text(sample)
            first = report.compare(self.host, self.client)['client']['first_diff']
            self.assertEqual(first['categories'], {'7': 'Pops', '8': 'Countries'})
        for bad, replacement in ((' sync=0', ' sync=1'), ('mis=2', 'mis=3'), ('snapshot_ok=1', 'snapshot_ok=0'),
                                 ('oos_detail_lost=0', 'oos_detail_lost=1'), (' [8:Countries]', ''),
                                 (' [8:Countries]', ' [7:States]')):
            path.write_text(later.replace(bad, replacement, 1))
            self.assertNotIn('categories', report.compare(self.host, self.client)['client']['first_diff'])
        path.write_text(raw.replace('Countries', 'States', 1))
        client = report.compare(self.host, self.client)['client']
        self.assertIn('inconsistent_first_diff_categories', client['issues'])
        self.assertNotIn('categories', client['first_diff'])

    def test_first_diff_many_categories(self):
        self.pair()
        path = self.client / 'diagnostics.log'
        raw = path.read_text().replace('equal=3', 'equal=2 first_diff_tick=3324 first_diff_hour=60277782')
        raw = raw.replace('oos=0/', 'oos=1/').replace('dump=0 sync=0 mis=0', 'dump=1 sync=3324 mis=COUNT')
        for count, shown in ((9, 9), (16, 16), (17, 17), (24, 24), (96, 96),
                             (16, 8), (24, 16), (97, 96), (97, 97)):
            with self.subTest(count=count, shown=shown):
                labels = {'0': 'RANDOM_COUNT', **{str(i): f'cat_{i}' for i in range(1, shown)}}
                detail = 'oos_diff:' + ''.join(f' [{i}:{name}]' for i, name in labels.items())
                path.write_text(raw.replace('mis=COUNT', f'mis={count}').replace('[diag_join]', detail + '\n[diag_join]'))
                first = report.compare(self.host, self.client)['client']['first_diff']
                self.assertEqual(first.get('categories'), labels if count == shown <= 96 else None)

    def test_inconsistent_first_diff_hour(self):
        self.pair()
        path = self.client / 'diagnostics.log'
        raw = path.read_text().replace('equal=3', 'equal=2 first_diff_tick=1 first_diff_hour=60444012')
        path.write_text(raw.replace('60444012', '60444018', 1))
        r = report.compare(self.host, self.client)
        self.assertEqual((r['status'], r['intervals']), ('oos', 0))
        self.assertIn('inconsistent_first_diff', r['client']['issues'])

    def test_dump_alone_ends_raw_window(self):
        self.pair()
        path = self.host / 'logs/dedicated_server.log'
        tick = 'Processing Tick: 1900.1.1.18'
        path.write_text(path.read_text().replace(tick, 'Finished Writing OOS Dumps\n' + tick))
        r = report.compare(self.host, self.client)
        self.assertEqual((r['status'], r['raw_intervals'], r['intervals']), ('oos', 1, 0))

    def test_sync_and_dump(self):
        self.pair()
        path = self.client / 'diagnostics.log'
        path.write_text(path.read_text().replace('equal=3', 'equal=2 first_diff_tick=15 first_diff_hour=unknown'))
        with (self.host / 'logs/dedicated_server.log').open('a') as f:
            f.write('OOS Detected!\nWriting OOS Dumps\nFinished Writing OOS Dumps\nRemoving Human\n')
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'oos')
        self.assertTrue(r['host']['native_dump_finished'])
        self.assertEqual(r['client']['first_diff']['tick'], 15)
        self.assertIsNone(r['client']['first_diff']['hour'])
        self.assertTrue(r['host']['disconnect'])
        self.assertIn('missing_first_diff_hour', r['issues'])
        self.assertEqual((r['intervals'], r['raw_intervals']), (0, 2))
        for side in ('host', 'client'):
            self.assertNotIn('seconds', r[side])
            self.assertNotIn('mp_delta', r[side])

    def test_oos_without_client_diff(self):
        self.pair()
        with (self.host / 'logs/dedicated_server.log').open('a') as f:
            f.write('OOS Detected!\n')
        r = report.compare(self.host, self.client)
        self.assertEqual((r['status'], r['common']), ('oos', []))
        self.assertEqual(r['raw_intervals'], 2)

    def test_bad_evidence(self):
        self.pair()
        path = self.client / 'diagnostics.log'
        path.write_text(path.read_text().replace('lost=0 first_tick', 'lost=1 first_tick'))
        with (self.host / 'engine.csv').open('a') as f:
            f.write('broken\n')
        r = report.compare(self.host, self.client)
        self.assertEqual(r['status'], 'incomplete')
        self.assertIn('missing_or_invalid_trace', r['host']['issues'])
        self.assertIn('missing_sync_samples', r['client']['issues'])
        self.assertNotIn('mp_delta', r['host'])

    def test_stock(self):
        self.pair(0)
        (self.host / 'engine.csv').write_text('unexpected')
        r = report.compare(self.host, self.client)
        self.assertIn('unexpected_engine_trace', r['host']['issues'])
        self.assertNotIn('sync', r['client'])
        self.assertEqual(r['client']['activation'], 'unknown')
        self.assertIsNone(r['client']['oos'])

    def test_proxy_evidence(self):
        self.pair(0)
        for p in (self.host, self.client):
            with (p / 'events.jsonl').open('w') as f:
                for i in (0, 6, 10):
                    sample = dict(proxy=True, exe=True, token=False, trace=False, core=False)
                    f.write(json.dumps(dict(utc_ns=(1704067200 + i) * 10**9, kind='proxy_observation', value=sample)) + '\n')
        r = report.compare(self.host, self.client)
        self.assertEqual(r['host']['activation'], 'disabled')
        self.assertIsNone(r['client']['oos'])
        p = self.client / 'events.jsonl'
        p.write_text(p.read_text().replace('"core": false', '"core": true', 1))
        r = report.compare(self.host, self.client)
        self.assertEqual(r['client']['activation'], 'unexpected')
        self.assertEqual(r['status'], 'incomplete')

    def test_worker_counts(self):
        log = self.base / 'debug.1.log'
        log.write_bytes(b'[12:00:00][abc.cpp:123]: Spawning 12 normal worker threads\r\n'
                        b'[12:00:00][abc.cpp:124]: Spawning 6 below normal worker threads\r\n')
        self.assertEqual(run.worker_counts(self.base), {'normal': 12, 'below_normal': 6})

    @unittest.skipUnless(os.name == 'nt', 'Windows NTFS junction')
    def test_reuse_cache_across_isolated_runs(self):
        with patch.object(run.v3, 'LOCAL', self.base.resolve()):
            first = self.base / 'mp' / 'first'
            second = self.base / 'experiment' / 'second'
            first.mkdir(parents=True)
            second.mkdir(parents=True)
            args = run.parse(['client', '--mode', '0'])
            self.assertTrue(run.attach_shadercache(args, first))
            (first / 'shadercache/seed.scache').write_bytes(b'warm')
            self.assertTrue(run.v3.attach_shadercache(second))
            self.assertEqual((second / 'shadercache/seed.scache').read_bytes(), b'warm')
            self.assertFalse((second / 'save games').exists())

    @unittest.skipUnless(os.name == 'nt', 'Windows NTFS junction')
    def test_shared_shadercache_junction(self):
        import shutil
        cache = self.base / 'shared shader cache'
        cache.mkdir()
        seed = cache / 'seed.bin'
        seed.write_bytes(b'compiled')

        # Mutually exclusive flags.
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse(['client', '--mode', '0', '--shadercache', str(cache), '--no-shared-shadercache'])

        # Disabled mode creates no junction and records no local path.
        a_off = run.parse(['client', '--mode', '0', '--no-shared-shadercache'])
        meta_off = run.prepare(a_off, self.client)
        self.assertIs(meta_off['shared_shadercache'], False)
        self.assertFalse((self.client / 'shadercache').exists())
        self.assertNotIn(str(self.base), json.dumps(meta_off))

        # Explicit shared cache creates junction, passes writes through, and survives run cleanup.
        target_run = self.base / 'host run'
        a_on = run.parse(['host', '--room', 'Test', '--new-game', '--mode', '0', '--shadercache', str(cache)])
        meta_on = run.prepare(a_on, target_run)
        self.assertIs(meta_on['shared_shadercache'], True)
        self.assertNotIn(str(cache), json.dumps(meta_on))
        self.assertNotIn(str(self.base), json.dumps(meta_on))
        link = target_run / 'shadercache'
        self.assertTrue(link.is_dir())
        self.assertTrue(link.is_junction())
        self.assertEqual((link / 'seed.bin').read_bytes(), b'compiled')
        (link / 'written.bin').write_bytes(b'ok')
        self.assertEqual((cache / 'written.bin').read_bytes(), b'ok')
        shutil.rmtree(target_run)
        self.assertFalse(target_run.exists())
        self.assertEqual(seed.read_bytes(), b'compiled')
        self.assertEqual((cache / 'written.bin').read_bytes(), b'ok')

        # Reject target nested inside run directory or pointing to an ancestor of run.
        nested_run = self.base / 'nested_run'
        nested_cache = nested_run / 'inner_cache'
        a_nested = run.parse(['client', '--mode', '0', '--shadercache', str(nested_cache)])
        meta_nested = run.prepare(a_nested, nested_run)
        self.assertIs(meta_nested['shared_shadercache'], False)
        self.assertFalse((nested_run / 'shadercache').is_junction())
        self.assertFalse(nested_cache.exists())

        anc_run = self.base / 'ancestor_run'
        a_anc = run.parse(['client', '--mode', '0', '--shadercache', str(self.base)])
        meta_anc = run.prepare(a_anc, anc_run)
        self.assertIs(meta_anc['shared_shadercache'], False)
        self.assertFalse((anc_run / 'shadercache').is_junction())

        # Special shell metacharacters without spaces (no cmd.exe invocation).
        amp_cache = self.base / 'cache&1'
        amp_run = self.base / 'run&1'
        a_amp = run.parse(['client', '--mode', '0', '--shadercache', str(amp_cache)])
        meta_amp = run.prepare(a_amp, amp_run)
        self.assertIs(meta_amp['shared_shadercache'], True)
        self.assertTrue((amp_run / 'shadercache').is_junction())
        (amp_run / 'shadercache' / 'amp.bin').write_bytes(b'safe')
        self.assertEqual((amp_cache / 'amp.bin').read_bytes(), b'safe')
        shutil.rmtree(amp_run)
        self.assertEqual((amp_cache / 'amp.bin').read_bytes(), b'safe')

    def test_display_mode_default_and_override(self):
        a_default = run.parse(['client', '--mode', '0', '--no-shared-shadercache'])
        run.prepare(a_default, self.client)
        cfg = json.loads((self.client / 'pdx_settings.json').read_text(encoding='utf8'))
        self.assertEqual(cfg['Graphics']['display_mode'], 'borderless_fullscreen')

        a_win = run.parse(['host', '--room', 'Test', '--new-game', '--mode', '0',
                           '--no-shared-shadercache', '--display-mode', 'windowed'])
        run.prepare(a_win, self.host)
        cfg_win = json.loads((self.host / 'pdx_settings.json').read_text(encoding='utf8'))
        self.assertEqual(cfg_win['Graphics']['display_mode'], 'windowed')

        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            run.parse(['client', '--mode', '0', '--display-mode', 'invalid'])

    def test_hybrid_taskthreads_and_frame_options(self):
        self.assertEqual(run.recommended_hybrid_taskthreads(6, 8), 12)
        self.assertEqual(run.recommended_hybrid_taskthreads(8, 8), 14)
        self.assertEqual(run.recommended_hybrid_taskthreads(8, 16), 19)
        self.assertEqual(run.recommended_hybrid_taskthreads(8, 0), 0)
        self.assertEqual(run.recommended_hybrid_taskthreads(2, 8), 0)

        with patch.object(run, 'resolve_hybrid_taskthreads', return_value=12):
            a_hyb = run.parse(['client', '--mode', '0', '--no-shared-shadercache',
                               '--taskthreads', 'auto', '--vsync', '--fps-cap', '60'])
        self.assertEqual(a_hyb.taskthreads, 12)
        self.assertIn('-taskthreads=12', run.command(a_hyb, self.client))
        meta = run.prepare(a_hyb, self.client)
        self.assertIs(meta['vsync'], True)
        self.assertEqual(meta['fps_cap'], '60')
        cfg = json.loads((self.client / 'pdx_settings.json').read_text(encoding='utf8'))
        self.assertIs(cfg['Graphics']['vsync'], True)
        self.assertEqual(cfg['Graphics']['setting_framerate_cap'], '60')

        a_off = run.parse(['client', '--mode', '0', '--no-shared-shadercache',
                           '--no-vsync', '--fps-cap', 'off'])
        meta_off = run.prepare(a_off, self.base / 'client_off')
        self.assertIs(meta_off['vsync'], False)
        self.assertEqual(meta_off['fps_cap'], 'off')
        cfg_off = json.loads((self.base / 'client_off' / 'pdx_settings.json').read_text(encoding='utf8'))
        self.assertIs(cfg_off['Graphics']['vsync'], False)
        self.assertEqual(cfg_off['Graphics']['setting_framerate_cap'], 'off')

        with patch.object(run, 'resolve_hybrid_taskthreads', return_value=None):
            a_uni = run.parse(['host', '--room', 'Test', '--new-game', '--mode', '0',
                               '--no-shared-shadercache', '--taskthreads', 'auto'])
        self.assertIsNone(a_uni.taskthreads)
        self.assertFalse(any(s.startswith('-taskthreads=') for s in run.command(a_uni, self.host)))
        meta_uni = run.prepare(a_uni, self.host)
        self.assertIsNone(meta_uni['vsync'])
        self.assertIsNone(meta_uni['fps_cap'])
        cfg_uni = json.loads((self.host / 'pdx_settings.json').read_text(encoding='utf8'))
        self.assertNotIn('vsync', cfg_uni['Graphics'])
        self.assertNotIn('setting_framerate_cap', cfg_uni['Graphics'])

        for bad in (['--taskthreads', '3'], ['--taskthreads', 'bad'],
                    ['--fps-cap', '0'], ['--fps-cap', '240'], ['--vsync', '--no-vsync']):
            with self.subTest(bad=bad), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                run.parse(['client', '--mode', '0', *bad])

    def test_parse_and_query_cpu_sets(self):
        def rec(group, logical, core, eff, flags=0, rec_type=0, size=32):
            b = bytearray(size)
            b[0:4] = size.to_bytes(4, 'little')
            b[4:8] = rec_type.to_bytes(4, 'little')
            b[12:14] = group.to_bytes(2, 'little')
            b[14] = logical
            b[15] = core
            b[18] = eff
            b[19] = flags
            return bytes(b)

        # Synthetic 12700H at idle: 6P x 2HT (eff=1) + 8E (eff=0), 18/20 LPs Parked=1!
        # Only foreign-allocated (flags=0x2) cores are excluded; parked cores remain counted.
        chunks = []
        lp = 0
        for core in range(6):
            for _ht in range(2):
                parked = 0x0 if lp in (4, 6) else 0x1
                chunks.append(rec(0, lp, core, 1, flags=parked)); lp += 1
        for core in range(6, 14):
            chunks.append(rec(0, lp, core, 0, flags=0x1)); lp += 1
        chunks.append(rec(0, lp, 14, 1, flags=0x2)); lp += 1  # allocated to another process -> excluded
        # Exact 6P+8E with 18/20 parked -> still returns 12.
        self.assertEqual(run.parse_cpu_sets_hybrid_taskthreads(b''.join(chunks)), 12)
        # Adding one core allocated to us (flags=0x6) -> 7P+8E -> min(14, ((7+4)*5-1)//4) = 13.
        chunks.append(rec(0, lp, 15, 1, flags=0x6))
        self.assertEqual(run.parse_cpu_sets_hybrid_taskthreads(b''.join(chunks)), 13)
        # Uniform efficiency class and truncated buffer return None.
        uniform = b''.join(rec(0, i, i, 0) for i in range(8))
        self.assertIsNone(run.parse_cpu_sets_hybrid_taskthreads(uniform))
        self.assertIsNone(run.parse_cpu_sets_hybrid_taskthreads(uniform[:-5]))
        if os.name == 'nt':
            raw = run.query_cpu_sets_raw()
            self.assertIsInstance(raw, bytes)
            self.assertGreaterEqual(len(raw), 20)


if __name__ == '__main__':
    unittest.main()
