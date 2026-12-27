from collections import Counter
import datetime as dt
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import benchmark
import compare
import v3


class LauncherTest(unittest.TestCase):
    @patch('v3.psutil.Popen')
    @patch('v3.digest', return_value='wrong')
    def test_unknown_build(self, _, start):
        with self.assertRaises(ValueError):
            v3.launch(v3.EXE)
        start.assert_not_called()

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_process_only(self, _, start):
        before = v3.os.environ.copy()
        v3.launch(v3.EXE)
        args, kw = start.call_args
        self.assertEqual(args[0], [str(v3.EXE)])
        self.assertEqual(kw['env']['V3PERF_ACTIVE'], '1')
        self.assertEqual(kw['env']['MIMALLOC_EAGER_COMMIT'], '0')
        self.assertEqual(before, v3.os.environ)
        v3.launch(v3.EXE, tuned=False)
        self.assertEqual(start.call_args.args[0], [str(v3.EXE)])
        for key in ('V3PERF_ACTIVE', 'V3PERF_TEST_TRACE', 'V3PERF_TASK_TEST', 'V3PERF_COMMAND_AUDIT'):
            before.pop(key, None)
        self.assertEqual(start.call_args.kwargs['env'], before)

    @patch.dict(v3.os.environ, {}, clear=True)
    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_command_id_index_requires_traced_tuned_run(self, _, start):
        args = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        for profile in ('base', 'seed1914'):
            with self.assertRaises(ValueError):
                benchmark.replay(profile, command_id_index=True)
        for missing in (dict(tuned=False), dict(test_args=()), dict(trace=None)):
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE, command_id_index=True, **(args | missing))
        start.assert_not_called()
        v3.launch(v3.EXE, command_id_index=True, **args)
        env = start.call_args.kwargs['env']
        self.assertEqual(env['V3PERF_TEST_TRACE'], 'engine.csv')
        self.assertEqual(env['V3PERF_TASK_TEST'], str(v3.TASK_MODE | (1 << 63)))
        v3.launch(v3.EXE, **args)
        self.assertNotIn('V3PERF_TASK_TEST', start.call_args.kwargs['env'])
        stale = dict(V3PERF_TASK_TEST=str(v3.COMMAND_ID_MODE), V3PERF_COMMAND_AUDIT='1',
                     V3PERF_TEST_TRACE='stale.csv')
        with patch.dict(v3.os.environ, stale):
            for kwargs in ({}, dict(tuned=False), args):
                v3.launch(v3.EXE, **kwargs)
                child = start.call_args.kwargs['env']
                self.assertNotIn('V3PERF_TASK_TEST', child)
                self.assertNotIn('V3PERF_COMMAND_AUDIT', child)
                self.assertEqual(child.get('V3PERF_TEST_TRACE'), 'engine.csv' if kwargs == args else None)
            self.assertEqual(dict(v3.os.environ), stale)

    @patch.dict(v3.os.environ, {'V3PERF_COMMAND_AUDIT': '1', 'V3PERF_TASK_TEST': '4'}, clear=True)
    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_explicit_command_id_audit(self, _, start):
        args = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        for profile in ('base', 'seed1914'):
            with self.assertRaises(ValueError):
                benchmark.replay(profile, command_id_audit=True)
        for missing in (dict(tuned=False), dict(test_args=()), dict(trace=None)):
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE, command_id_audit=True, **(args | missing))
        start.assert_not_called()
        for indexed in (False, True):
            v3.launch(v3.EXE, **args, command_id_index=indexed)
            self.assertNotIn('V3PERF_COMMAND_AUDIT', start.call_args.kwargs['env'])
            v3.launch(v3.EXE, **args, command_id_index=indexed, command_id_audit=True)
            env = start.call_args.kwargs['env']
            self.assertEqual(env['V3PERF_COMMAND_AUDIT'], '1')
            self.assertEqual(env.get('V3PERF_TASK_TEST'), str(v3.COMMAND_ID_MODE) if indexed else None)
        self.assertEqual(v3.os.environ['V3PERF_TASK_TEST'], '4')


class MeasureTest(unittest.TestCase):
    def test_war_calendar(self):
        self.assertEqual(benchmark.window(1902, 7),
                         (dt.datetime(1902, 8, 1), '1903.1.1', '1903.1.2'))
        self.assertEqual(benchmark.window(1902, 1),
                         (dt.datetime(1902, 2, 1), '1902.7.1', '1902.7.2'))
        with self.assertRaises(ValueError):
            benchmark.fixture_save(1914, 7)
        with self.assertRaises(ValueError):
            benchmark.replay('base', late=True, war=1)
        with self.assertRaises(ValueError):
            benchmark.replay('base', year=1908, war=7)
        with self.assertRaises(ValueError):
            benchmark.replay('base', year=1906)
        self.assertEqual(benchmark.window(1908)[1:], ('1908.7.1', '1908.7.2'))
        self.assertEqual(benchmark.window(1920, 7),
                         (dt.datetime(1920, 8, 1), '1921.1.1', '1921.1.2'))
        self.assertEqual(benchmark.window(1878, 10),
                         (dt.datetime(1878, 11, 1), '1879.1.1', '1879.1.2'))
        self.assertEqual(benchmark.window_days(1878, 10), 60)
        self.assertEqual(benchmark.window_days(1894), 120)

    def test_rotated_tick_log(self):
        v3.LOCAL.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=v3.LOCAL) as temp:
            log = Path(temp) / 'dedicated_server.log'
            out = io.StringIO()
            log.write_bytes(b'start\r\npart')
            cursor = benchmark.read_ticks(log, 0, out, 0)
            self.assertEqual(cursor, 7)
            log.write_bytes(b'start\r\npartial\r\n')
            log.rename(log.with_suffix('.1.log'))
            log.write_bytes(b'next\n')
            self.assertEqual(benchmark.read_ticks(log, cursor, out, 0), 5)
            self.assertEqual([l.split(',')[1] for l in out.getvalue().splitlines()],
                             ['start', 'partial', 'next'])

    def test_late_game_fixture(self):
        v3.LOCAL.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=v3.LOCAL) as temp, patch('benchmark.LOCAL', Path(temp)):
            local = Path(temp)
            source = 'seed1914_20261219_230000'
            seed = dict(source=source, input_sha256=benchmark.INPUT_HASH, date='1914.1.1',
                        exe_sha256=v3.EXE_HASH, ticks_to_january=29200, save_sha256='expected')
            path = local / source / 'save games/autosave.v3'
            path.parent.mkdir(parents=True)
            path.touch()
            manifest = local / '1914.json'
            manifest.write_text(json.dumps(seed))
            self.assertEqual(benchmark.fixture_save(1914), (path, 'expected'))
            war = local / benchmark.WAR_SOURCE / 'conflicts/1902.7.1.v3'
            war.parent.mkdir(parents=True)
            war.touch()
            self.assertEqual(benchmark.fixture_save(1902, 7), (war, benchmark.WAR_HASH[7]))
            iw_dir = local / 'iw1920'
            iw_dir.mkdir()
            iw_save = iw_dir / 'input.v3'
            iw_save.touch()
            iw_manifest = dict(name=benchmark.IW1920_MOD_NAME, mod_dir=benchmark.IW1920_MOD_DIR,
                               date='1920.7.14', exe_sha256=v3.EXE_HASH,
                               save_sha256='iw_hash', mods_sha256='mod_hash')
            (iw_dir / 'manifest.json').write_text(json.dumps(iw_manifest), 'utf8')
            self.assertEqual(benchmark.fixture_save(1920, 7), (iw_save, 'iw_hash'))
            for bad in (dict(date='1920.7.15'), dict(mod_dir='other'), dict(exe_sha256='bad')):
                (iw_dir / 'manifest.json').write_text(json.dumps(iw_manifest | bad), 'utf8')
                with self.assertRaises(ValueError):
                    benchmark.fixture_save(1920, 7)
            with self.assertRaises(ValueError):
                benchmark.fixture_save(1920, 1)
            vc_dir = local / 'vc1878'
            vc_dir.mkdir()
            vc_save = vc_dir / 'input.v3'
            vc_save.touch()
            vc_manifest = dict(name=benchmark.VC1878_MOD_NAME, mod_dir=benchmark.VC1878_MOD_DIR,
                               date='1878.10.1', exe_sha256=v3.EXE_HASH,
                               save_sha256='vc_hash', mods_sha256='vc_mod_hash')
            (vc_dir / 'manifest.json').write_text(json.dumps(vc_manifest), 'utf8')
            self.assertEqual(benchmark.fixture_save(1878, 10), (vc_save, 'vc_hash'))
            for bad in (dict(date='1878.10.2'), dict(mod_dir='other'), dict(exe_sha256='bad')):
                (vc_dir / 'manifest.json').write_text(json.dumps(vc_manifest | bad), 'utf8')
                with self.assertRaises(ValueError):
                    benchmark.fixture_save(1878, 10)
            with self.assertRaises(ValueError):
                benchmark.fixture_save(1878, 1)
            with self.assertRaises(ValueError):
                benchmark.fixture_save(1900)
            for change in [dict(source='../' + source), dict(ticks_to_january=29000),
                           dict(input_sha256='other'), dict(date='1914.1.2')]:
                manifest.write_text(json.dumps(seed | change))
                with self.assertRaises(ValueError):
                    benchmark.fixture_save(1914)

    def test_engine_proof(self):
        files = {str(Path('V3Performance') / name): 'a'*64 for name in ('V3Performance.dll',
                 'V3TaskQueue.dll', 'V3Scheduler.dll', 'V3Memory.dll', 'Play.exe')}
        files['version.dll'] = 'b'*64
        meta = dict(pid=17, task_mode=260, queue_sha256='a'*64, files_verified=files)
        row = ['17', '100', '0000000140000000', '2', '1', '0', '10', '100', '260'] + ['0'] * 23
        row[12:14] = ['120', '128']
        row[19:21] = ['13', '12']
        self.assertEqual(compare.engine_proof(meta, [row])['migration_skipped'], 12)
        legacy = files | {str(Path('V3Performance/MinHook-LICENSE.txt')): 'c'*64}
        compare.engine_proof(meta | dict(files_verified=legacy), [row])
        for wrong in (dict(files_verified=files | {'other.txt': 'c'*64}), dict(queue_sha256='b'*64), dict(files_verified={}),
                      dict(files_verified=files | {'version.dll': 'bad'})):
            with self.assertRaises(ValueError):
                compare.engine_proof(meta | wrong, [row])
        for i, value in [(0, '18'), (3, '0'), (5, '1'), (8, '4'), (12, '0'), (20, '14')]:
            bad = row.copy()
            bad[i] = value
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, [bad])
        for bad in ([], [row[:8]], [row[:-1]]):
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, bad)

        mode = 4 | 2048 | 268435456
        row[8] = str(mode)
        row[21:23] = ['12', '2400']
        row[25:27] = ['70', '69']
        meta['task_mode'] = mode
        result = compare.engine_proof(meta, [row])
        self.assertEqual(result['price_changes'], 69)
        self.assertEqual(result['copied_tables'], 12)
        for i, value in [(21, '0'), (21, '-1'), (25, '0'), (26, '0'), (26, '71')]:
            bad = row.copy()
            bad[i] = value
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, [bad])

        meta['task_mode'] = mode | 2147483648
        row[8] = str(meta['task_mode'])
        row[27] = '70'
        self.assertEqual(compare.engine_proof(meta, [row])['market_changes'], 70)
        row[27] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row])

        meta['task_mode'] = mode | 2097152
        row[8] = str(meta['task_mode'])
        row[9:12] = ['1', '226901122', '143695872']
        self.assertEqual(compare.engine_proof(meta, [row])['buffer_bytes_avoided'], 83205250)
        with self.assertRaises(ValueError):
            compare.engine_proof(meta | dict(command=['-debug_mode']), [row])
        for values in [('0', '2', '1'), ('1', '2', '2'), ('1', '2', '0'), ('-1', '0', '0')]:
            row[9:12] = values
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, [row])
        row[9:12] = ['0'] * 3
        self.assertEqual(compare.engine_proof(meta, [row])['save_compactions'], 0)

        legacy_mode = (4 | 2048 | 32768 | 2097152 | 268435456 | 2147483648 |
                       (1 << 32) | (1 << 33) | (1 << 34) | (1 << 35) | (1 << 36))
        meta['task_mode'] = legacy_mode
        row38 = row + ['120', '40', '100', '500', '18', '250']
        row38[8] = str(legacy_mode)
        row38[24] = '15'
        row38[27] = '70'
        proof = compare.engine_proof(meta, [row38])
        self.assertEqual((proof['modifier_changes'], proof['frames_paced'], proof['frames_rendered'],
                          proof['wake_hits'], proof['labels_avoided'],
                          proof['construction_changes'], proof['diplo_fast_hits']),
                         (15, 120, 40, 100, 500, 18, 250))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row[:8] + [str(legacy_mode)] + row[9:]])
        for idx in (24, 32, 33, 34, 35, 36, 37):
            bad = row38.copy()
            bad[idx] = '0'
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, [bad])

        v020_mode = legacy_mode | (1 << 38) | (1 << 40) | (1 << 41) | (1 << 42)
        meta['task_mode'] = v020_mode
        row44 = row38 + ['900', '120', '45', '800', '0', '0']
        row44[8] = str(v020_mode)
        proof44 = compare.engine_proof(meta, [row44])
        self.assertEqual((proof44['yield_fast_skips'], proof44['naval_opt_skips'],
                          proof44['map430_opt_skips'], proof44['marker_diff_hits'],
                          proof44['gui_cache_hits'], proof44['gui_cache_misses']),
                         (900, 120, 45, 800, 0, 0))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row38[:8] + [str(v020_mode)] + row38[9:]])
        for idx in (38, 41):
            bad = row44.copy()
            bad[idx] = '0'
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, [bad])
        bad_map = row44.copy()
        bad_map[39] = '0'
        bad_map[40] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_map])

        ext_mode = v020_mode | (1 << 43) | (1 << 44) | (1 << 45)
        meta['task_mode'] = ext_mode
        row48 = row44 + ['512', '3', '12000', '1000']
        row48[8] = str(ext_mode)
        row48[21] = '0'  # copied_tables == 0 is allowed when migration_direct_lookup (bit 45) is set
        proof48 = compare.engine_proof(meta, [row48])
        self.assertEqual((proof48['astar_fast_hits'], proof48['astar_fallbacks'],
                          proof48['qual_fast_hits'], proof48['direct_lookups']),
                         (512, 3, 12000, 1000))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row44[:8] + [str(ext_mode)] + row44[9:]])
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row48[:-1]])
        for idx in (44, 46, 47):
            bad = row48.copy()
            bad[idx] = '0'
            with self.assertRaises(ValueError):
                compare.engine_proof(meta, [bad])

        # 56-column rows remain backward compatible with bit-45 mode and verify bits 46..49.
        row56_compat = row48 + ['0'] * 8
        proof56_compat = compare.engine_proof(meta, [row56_compat])
        self.assertEqual((proof56_compat['direct_lookups'], proof56_compat['m1_hits']), (1000, 0))

        wave1_mode = ext_mode | (1 << 47) | (1 << 48) | (1 << 49)
        meta['task_mode'] = wave1_mode
        row56 = row48 + ['800', '0', '400', '15000', '20000', '5000', '12000', '9000']
        row56[8] = str(wave1_mode)
        row56[19:22] = ['0', '0', '0']  # migration.cpp bypassed when migration_fast (bit 47) runs
        row56[47] = '0'                 # direct_lookups bypassed when migration_fast (bit 47) runs
        proof56 = compare.engine_proof(meta, [row56])
        self.assertEqual((proof56['m1_hits'], proof56['m1_fallbacks'], proof56['m2_hits'],
                          proof56['m2_skipped'], proof56['inv_lockfree_hits'],
                          proof56['inv_company_hits'], proof56['trade_treaty_hits'],
                          proof56['trade_cap_hits']),
                         (800, 0, 400, 15000, 20000, 5000, 12000, 9000))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row48[:8] + [str(wave1_mode)] + row48[9:]])
        bad_m1 = row56.copy()
        bad_m1[48] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_m1])
        bad_inv = row56.copy()
        bad_inv[52] = '0'
        bad_inv[53] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_inv])
        bad_trade = row56.copy()
        bad_trade[54] = '0'
        bad_trade[55] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_trade])

        wall_mode = ext_mode | (1 << 46)
        meta['task_mode'] = wall_mode
        row56_wall = row48 + ['0'] * 8
        row56_wall[8] = str(wall_mode)
        self.assertEqual(compare.engine_proof(meta, [row56_wall])['task_mode'], wall_mode)
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row48[:8] + [str(wall_mode)] + row48[9:]])

        # 62-column rows stay backward compatible with bit-45 and bit-46..49 modes and verify bits 50..52.
        meta['task_mode'] = ext_mode
        row62_compat = row56_compat + ['0'] * 6
        proof62_compat = compare.engine_proof(meta, [row62_compat])
        self.assertEqual((proof62_compat['direct_lookups'], proof62_compat['mc_states'],
                          proof62_compat['trd_inplace_hits']), (1000, 0, 0))

        meta['task_mode'] = wave1_mode
        row62_w1 = row56 + ['0'] * 6
        self.assertEqual(compare.engine_proof(meta, [row62_w1])['m1_hits'], 800)

        wave2_mode = wave1_mode | (1 << 50) | (1 << 51) | (1 << 52)
        meta['task_mode'] = wave2_mode
        row62 = row56 + ['1200', '2', '45000', '3400', '88000', '15']
        row62[8] = str(wave2_mode)
        proof62 = compare.engine_proof(meta, [row62])
        self.assertEqual((proof62['mc_states'], proof62['mc_fallbacks'], proof62['mc_moves'],
                          proof62['mc_ef070'], proof62['trd_inplace_hits'],
                          proof62['trd_inplace_fallbacks']),
                         (1200, 2, 45000, 3400, 88000, 15))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row56[:8] + [str(wave2_mode)] + row56[9:]])
        bad_mc = row62.copy()
        bad_mc[56] = '0'
        bad_mc[59] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_mc])
        bad_b4 = row62.copy()
        bad_b4[60] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b4])

        # 66-column rows stay backward compatible with bit-45/46..52 modes and verify bits 53..54.
        meta['task_mode'] = ext_mode
        row66_compat = row62_compat + ['0'] * 4
        proof66_compat = compare.engine_proof(meta, [row66_compat])
        self.assertEqual((proof66_compat['direct_lookups'], proof66_compat['gui_upd_skips'],
                          proof66_compat['cnpm_calls']), (1000, 0, 0))

        meta['task_mode'] = wave2_mode
        row66_w2 = row62 + ['0'] * 4
        self.assertEqual(compare.engine_proof(meta, [row66_w2])['trd_inplace_hits'], 88000)

        wave3_mode = wave2_mode | (1 << 53) | (1 << 54)
        meta['task_mode'] = wave3_mode
        row66 = row62 + ['750', '250', '14', '28000']
        row66[8] = str(wave3_mode)
        proof66 = compare.engine_proof(meta, [row66])
        self.assertEqual((proof66['gui_upd_skips'], proof66['gui_upd_runs'],
                          proof66['cnpm_calls'], proof66['cnpm_pops']),
                         (750, 250, 14, 28000))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row62[:8] + [str(wave3_mode)] + row62[9:]])
        bad_gui = row66.copy()
        bad_gui[62] = '0'
        bad_gui[63] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_gui])
        bad_cnpm = row66.copy()
        bad_cnpm[65] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_cnpm])

        # 74-column rows stay backward compatible with bit-45/46..54 modes and verify bits 55..56.
        meta['task_mode'] = ext_mode
        row74_compat = row66_compat + ['0'] * 8
        proof74_compat = compare.engine_proof(meta, [row74_compat])
        self.assertEqual((proof74_compat['direct_lookups'], proof74_compat['mkt_delta_10434d0_hits'],
                          proof74_compat['inv_par_calls']), (1000, 0, 0))

        meta['task_mode'] = wave3_mode
        row74_w3 = row66 + ['0'] * 8
        self.assertEqual(compare.engine_proof(meta, [row74_w3])['cnpm_pops'], 28000)

        wave4_mode = wave3_mode | (1 << 55) | (1 << 56)
        meta['task_mode'] = wave4_mode
        row74 = row66 + ['900000', '12', '450000', '5', '600', '18000', '2400', '4']
        row74[8] = str(wave4_mode)
        proof74 = compare.engine_proof(meta, [row74])
        self.assertEqual((proof74['mkt_delta_10434d0_hits'], proof74['mkt_delta_10434d0_fb'],
                          proof74['mkt_delta_c89450_hits'], proof74['mkt_delta_c89450_fb'],
                          proof74['inv_par_calls'], proof74['inv_par_items'],
                          proof74['inv_par_hoist_hits'], proof74['inv_par_fallbacks']),
                         (900000, 12, 450000, 5, 600, 18000, 2400, 4))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row66[:8] + [str(wave4_mode)] + row66[9:]])
        bad_b7 = row74.copy()
        bad_b7[66] = '0'
        bad_b7[68] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b7])
        bad_a3 = row74.copy()
        bad_a3[70] = '0'
        bad_a3[72] = '0'
        bad_a3[73] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_a3])

        # 76-column rows stay backward compatible with bit-45/46..56 modes and verify bit 57.
        meta['task_mode'] = ext_mode
        row76_compat = row74_compat + ['0', '0']
        proof76_compat = compare.engine_proof(meta, [row76_compat])
        self.assertEqual((proof76_compat['direct_lookups'], proof76_compat['map_idle_skips'],
                          proof76_compat['mkr_idle_skips']), (1000, 0, 0))

        meta['task_mode'] = wave4_mode
        row76_w4 = row74 + ['0', '0']
        self.assertEqual(compare.engine_proof(meta, [row76_w4])['mkt_delta_c89450_hits'], 450000)

        wave5_mode = wave4_mode | (1 << 57)
        meta['task_mode'] = wave5_mode
        row76 = row74 + ['620', '615']
        row76[8] = str(wave5_mode)
        proof76 = compare.engine_proof(meta, [row76])
        self.assertEqual((proof76['map_idle_skips'], proof76['mkr_idle_skips']), (620, 615))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row74[:8] + [str(wave5_mode)] + row74[9:]])
        bad_b57 = row76.copy()
        bad_b57[74] = '0'
        bad_b57[75] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b57])

        # 84-column rows stay backward compatible with bit-45/46..57 modes and verify bits 58..59.
        meta['task_mode'] = ext_mode
        row84_compat = row76_compat + ['0'] * 8
        proof84_compat = compare.engine_proof(meta, [row84_compat])
        self.assertEqual((proof84_compat['direct_lookups'], proof84_compat['sup_astar_hits'],
                          proof84_compat['tariff_fb90_hits']), (1000, 0, 0))

        meta['task_mode'] = wave5_mode
        row84_w5 = row76 + ['0'] * 8
        self.assertEqual(compare.engine_proof(meta, [row84_w5])['mkr_idle_skips'], 615)

        wave5_all_mode = wave5_mode | (1 << 58) | (1 << 59)
        meta['task_mode'] = wave5_all_mode
        row84 = row76 + ['42000', '3', '4100', '2100', '28000000', '150000', '400000', '20000']
        row84[8] = str(wave5_all_mode)
        proof84 = compare.engine_proof(meta, [row84])
        self.assertEqual((proof84['sup_astar_hits'], proof84['sup_astar_fb'],
                          proof84['sup_sr_hits'], proof84['sup_sr_misses'],
                          proof84['tariff_fb90_hits'], proof84['tariff_fb90_misses'],
                          proof84['tariff_48f0_hits'], proof84['tariff_48f0_misses']),
                         (42000, 3, 4100, 2100, 28000000, 150000, 400000, 20000))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row76[:8] + [str(wave5_all_mode)] + row76[9:]])
        bad_b58 = row84.copy()
        bad_b58[76] = '0'
        bad_b58[78] = '0'
        bad_b58[79] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b58])
        bad_b59 = row84.copy()
        bad_b59[80] = '0'
        bad_b59[81] = '0'
        bad_b59[82] = '0'
        bad_b59[83] = '0'
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b59])

        # 92-column rows stay backward compatible with bit-45/46..59 modes and verify bits 60..61.
        meta['task_mode'] = ext_mode
        row92_compat = row84_compat + ['0'] * 8
        proof92_compat = compare.engine_proof(meta, [row92_compat])
        self.assertEqual((proof92_compat['direct_lookups'], proof92_compat['pop_ig_hits'],
                          proof92_compat['enq_dda_hits']), (1000, 0, 0))

        meta['task_mode'] = wave5_all_mode
        row92_w5 = row84 + ['0'] * 8
        self.assertEqual(compare.engine_proof(meta, [row92_w5])['tariff_fb90_hits'], 28000000)

        wave6_mode = wave5_all_mode | (1 << 60) | (1 << 61)
        meta['task_mode'] = wave6_mode
        row92 = row84 + ['150000', '2', '48000', '1', '32000', '4000', '19000', '6000']
        row92[8] = str(wave6_mode)
        proof92 = compare.engine_proof(meta, [row92])
        self.assertEqual((proof92['pop_ig_hits'], proof92['pop_ig_fb'],
                          proof92['pop_mov_hits'], proof92['pop_mov_fb'],
                          proof92['enq_dda_hits'], proof92['enq_dda_misses'],
                          proof92['enq_1542_hits'], proof92['enq_1542_misses']),
                         (150000, 2, 48000, 1, 32000, 4000, 19000, 6000))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row84[:8] + [str(wave6_mode)] + row84[9:]])
        bad_b60 = row92.copy()
        bad_b60[84:88] = ['0', '0', '0', '0']
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b60])
        bad_b61 = row92.copy()
        bad_b61[88:92] = ['0', '0', '0', '0']
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad_b61])

        # v0.4.0 compact 70-col CSV remains backward compatible without bit 61.
        v040_mode = 1510464404701874180
        meta['task_mode'] = v040_mode
        row70_player = row48 + [
            '12000', '9000',              # bit 49: state_trades_fast
            '1200', '0', '45000', '3400', # bit 50: migration_commit_fast
            '800', '480',                 # bit 53: gui_update_skip
            '22', '228224',               # bit 54: cnpm_fast
            '900000', '12', '450000', '0',# bit 55: market_delta_fast
            '42000', '3', '4100', '2100', # bit 58: supply_astar_fast
            '150000', '0', '48000', '0',  # bit 60: pop_set_fast
        ]
        row70_player[8] = str(v040_mode)
        proof70 = compare.engine_proof(meta, [row70_player])
        self.assertEqual((proof70['task_mode'], proof70['trade_treaty_hits'],
                          proof70['mc_states'], proof70['gui_upd_skips'],
                          proof70['cnpm_pops'], proof70['mkt_delta_10434d0_hits'],
                          proof70['sup_astar_hits'], proof70['pop_ig_hits']),
                         (v040_mode, 12000, 1200, 800, 228224, 900000, 42000, 150000))
        bad70_pop = row70_player.copy()
        bad70_pop[66:70] = ['0', '0', '0', '0']
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad70_pop])
        bad70_sup = row70_player.copy()
        bad70_sup[62:66] = ['0', '0', '0', '0']
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad70_sup])

        # 75-column rows stay backward compatible with v0.4.0 mode and verify promoted v3.TASK_MODE
        # (feature::player == 3816307413915568132 with bit 61 queue_eval_fast).
        row75_compat = row70_player + ['0', '0', '0', '0', '0']
        proof75_compat = compare.engine_proof(meta, [row75_compat])
        self.assertEqual((proof75_compat['task_mode'], proof75_compat['qev_o1_hits'],
                          proof75_compat['qev_valid_flips']),
                         (v040_mode, 0, 0))

        self.assertEqual(v3.TASK_MODE, 3816307413915568132)
        meta['task_mode'] = v3.TASK_MODE
        row75_qev = row70_player + ['500000', '14000', '12000', '480000', '95']
        row75_qev[8] = str(v3.TASK_MODE)
        proof75_qev = compare.engine_proof(meta, [row75_qev])
        self.assertEqual((proof75_qev['task_mode'], proof75_qev['qev_o1_hits'],
                          proof75_qev['qev_owner_scans'], proof75_qev['qev_dda_memo_hits'],
                          proof75_qev['qev_1867_hits'], proof75_qev['qev_valid_flips']),
                         (3816307413915568132, 500000, 14000, 12000, 480000, 95))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row70_player[:8] + [str(v3.TASK_MODE)] + row70_player[9:]])
        bad75_qev = row75_qev.copy()
        bad75_qev[70:74] = ['0', '0', '0', '0']
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad75_qev])

        # Only the explicit 0x604D candidate extends the compact schema.
        indexed = meta | dict(task_mode=v3.COMMAND_ID_MODE)
        initial = row75_qev + ['0'] * 4
        initial[8] = str(v3.COMMAND_ID_MODE)
        self.assertEqual(compare.engine_proof(indexed, [initial])['command_id_fast_calls'], 0)
        row79 = initial[:75] + ['3', '9', '1200', '88']
        proof = compare.engine_proof(indexed, [initial, row79])
        self.assertEqual((proof['command_id_fast_calls'], proof['command_id_fallback_calls'],
                          proof['command_id_indexed_items'], proof['command_id_duplicates'],
                          proof['qev_o1_hits']), (3, 9, 1200, 88, 500000))
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row75_qev + ['0'] * 4])
        for bad in (row79[:75], row79[:-1], row79 + ['0'], row75_qev + ['0'] * 4,
                    row79[:70] + ['0'] * 4 + row79[74:]):
            with self.assertRaises(ValueError):
                compare.engine_proof(indexed, [bad])
        for i in range(75, 79):
            for value in ('0', '-1', 'x', str(1 << 64)):
                bad = row79.copy()
                bad[i] = value
                with self.assertRaises(ValueError):
                    compare.engine_proof(indexed, [row79, bad, row79])

        # Audit columns are appended after the regular compact layout in each arm.
        tail = ['12', '1700', '1500', '543', '210', '0']
        expected = dict(calls=12, inputs=1700, outputs=1500, shape_hash=543, output_hash=210, rejected=0)
        for info, base in ((meta, row75_qev), (indexed, row79)):
            audited = info | dict(command_id_audit=True)
            done = base + tail
            earlier = base + ['10', '1600', '1200', '900', str((1 << 64) - 1), '0']
            proof = compare.engine_proof(audited, [earlier, done, done])
            self.assertEqual(proof['command_id_audit'], expected)
            self.assertEqual(proof['qev_o1_hits'], 500000)
            for bad in (info, info | dict(command_id_audit='1'), audited | dict(task_mode=4)):
                with self.assertRaises(ValueError):
                    compare.engine_proof(bad, [done, done])
            for rows in ([base, base], [done], [earlier, done], [done, earlier, earlier],
                         [done, done[:-1]], [done, done + ['0']], [base + ['0'] * 6] * 2,
                         [done[:70] + ['0'] * 4 + done[74:]] * 2):
                with self.assertRaises(ValueError):
                    compare.engine_proof(audited, rows)
            for i, value in ((0, '0'), (1, '0'), (2, '0'), (2, '1701'),
                             (3, '-1'), (4, str(1 << 64)), (5, '1')):
                bad = done.copy()
                bad[-6 + i] = value
                with self.assertRaises(ValueError):
                    compare.engine_proof(audited, [bad, bad])
        for counts in (['0', '12', '1200', '88'], ['3', '8', '1200', '88'],
                       ['3', '9', '0', '0'], ['3', '9', '1501', '88']):
            with self.assertRaises(ValueError):
                compare.engine_proof(indexed | dict(command_id_audit=True), [initial[:75] + counts + tail] * 2)

        # Historical 92-col row still accepted for both v0.4.0 mode and v3.TASK_MODE.
        meta['task_mode'] = v040_mode
        row_player = row92.copy()
        row_player[8] = str(v040_mode)
        row_player[19:22] = ['100', '100', '0']  # bit 47 off, bit 45 on
        row_player[47] = '1000'                  # direct_lookups active
        row_player[48:54] = ['0'] * 6            # bits 47/48 off
        row_player[60:62] = ['0', '0']           # bit 51 off
        row_player[70:76] = ['0'] * 6            # bits 56/57 off
        row_player[80:84] = ['0'] * 4            # bit 59 off
        row_player[88:92] = ['0'] * 4            # bit 61 off
        proof_player = compare.engine_proof(meta, [row_player])
        self.assertEqual(proof_player['task_mode'], v040_mode)

        meta['task_mode'] = v3.TASK_MODE
        row_player_b61 = row_player.copy()
        row_player_b61[8] = str(v3.TASK_MODE)
        row_player_b61[88:92] = ['32000', '4000', '19000', '6000']
        proof_player_b61 = compare.engine_proof(meta, [row_player_b61])
        self.assertEqual(proof_player_b61['task_mode'], 3816307413915568132)

    @patch('compare.inspect_run')
    def test_compare_command_id_index(self, inspect):
        v3.LOCAL.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=v3.LOCAL) as temp:
            left, right = Path(temp) / 'default', Path(temp) / 'index'
            meta = dict(command=['victoria3.exe', '-userdir=test'], allocator=v3.ALLOCATOR, exit_code=0,
                        files_verified={'version.dll': 'a'*64}, save_sha256='input', settings_sha256='same')
            for path in (left, right):
                path.mkdir()
                (path / 'run.json').write_text(json.dumps(meta))
                (path / 'content_load.json').write_text('{}')
            a = dict(task_mode=v3.TASK_MODE, max_ideal_cores=4, renderer='DX11', mods=[], mods_sha256='mods',
                     workers=['8'], state_sha256='original', simulation_sha256='original',
                     seconds=10, private_mib=1, working_set_mib=1)
            b = dict(a, task_mode=v3.COMMAND_ID_MODE, simulation_sha256='changed', seconds=8)
            inspect.side_effect = lambda path: ((a, Counter(old=1)) if path == left else (b, Counter(new=2)))
            result = compare.compare(left, right, command_id_index=True)
            self.assertEqual(result['speedup'], 1.25)
            self.assertFalse(result['same_simulation'])
            self.assertEqual(result['added_errors'], {'new': 2})
            self.assertEqual(result['removed_errors'], {'old': 1})
            with self.assertRaises(ValueError):
                compare.compare(left, right)
            with self.assertRaises(ValueError):
                compare.compare(right, left, command_id_index=True)
            for bad in (dict(task_mode=v3.TASK_MODE), dict(max_ideal_cores=0), dict(workers=['4'])):
                with patch.dict(b, bad), self.assertRaises(ValueError):
                    compare.compare(left, right, command_id_index=True)
            for bad in (dict(exit_code=None), dict(exit_code=False), dict(exit_code=1),
                        dict(command_id_audit=True), dict(allocator={'other': '1'}),
                        dict(files_verified={}), dict(save_sha256='other')):
                (right / 'run.json').write_text(json.dumps(meta | bad))
                with self.assertRaises(ValueError):
                    compare.compare(left, right, command_id_index=True)

            for folder in (left, right):
                (folder / 'run.json').write_text(json.dumps(meta | dict(command_id_audit=True)))
            audit = dict(calls=4, inputs=12, outputs=7, shape_hash=110, output_hash=1234, rejected=0)
            a['command_id_audit'] = b['command_id_audit'] = audit
            with self.assertRaises(ValueError):
                compare.compare(left, right)
            result = compare.compare(left, right, command_id_index=True)
            self.assertTrue(result['same_command_id_audit'])
            self.assertTrue(result['diagnostic_only'])
            self.assertNotIn('speedup', result)
            self.assertFalse(result['same_simulation'])
            b['command_id_audit'] = audit | dict(output_hash=9999)
            result = compare.compare(left, right, command_id_index=True)
            self.assertFalse(result['same_command_id_audit'])
            self.assertFalse(result['same_simulation'])
            self.assertEqual(result['added_errors'], {'new': 2})
            self.assertEqual(result['removed_errors'], {'old': 1})

            # An audit discrepancy alone must fail after printing the complete result.
            b['simulation_sha256'] = a['simulation_sha256']
            inspect.side_effect = lambda path: (a if path == left else b, Counter())
            args = [str(left), str(right), '--command-id-index']
            with patch('sys.stdout', new_callable=io.StringIO) as output:
                self.assertEqual(compare.main(args), 1)
                self.assertFalse(json.loads(output.getvalue())['same_command_id_audit'])
                b['command_id_audit'] = audit
                self.assertEqual(compare.main(args), 0)

    def test_compare_conditions(self):
        a = dict(command=['victoria3.exe', '-userdir=A', '-handsoff'], settings_sha256='a')
        b = dict(a, command=['victoria3.exe', '-userdir=B', '-handsoff'])
        self.assertEqual(compare.conditions(a), compare.conditions(b))
        for arg in ['-vulkan', '-taskthreads=8', '-disable_renderframeifneeded']:
            self.assertNotEqual(compare.conditions(a),
                                compare.conditions(dict(b, command=[*b['command'], arg])))
        self.assertNotEqual(compare.conditions(a), compare.conditions(dict(b, settings_sha256='b')))
        for args in [[], ['-userdir=A', '-userdir=B'], ['-userdir=A', '-nographics']]:
            with self.assertRaises(ValueError):
                compare.conditions(dict(a, command=['victoria3.exe', *args]))

    def test_mod_digest_rejects_silent_content_changes(self):
        v3.LOCAL.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=v3.LOCAL) as temp:
            mod = Path(temp) / 'Naval Overhaul'
            folder = mod / 'common'
            folder.mkdir(parents=True)
            content = {'enabledMods': [{'path': str(mod)}]}
            file = folder / 'rules.txt'
            file.write_text('a=1')
            (mod / 'thumbnail.png').write_bytes(b'example')
            initial = benchmark.mod_digest(content)
            file.write_text('a=2')
            self.assertNotEqual(initial, benchmark.mod_digest(content))
            file.write_text('a=1')
            self.assertEqual(initial, benchmark.mod_digest(content))
            (mod / 'events.txt').touch()
            self.assertNotEqual(initial, benchmark.mod_digest(content))

    def test_ship_tooltip(self):
        line = (b'\n\t\t\tend_ships_breakdown="\x16ships!\x15v; 11\x15!\x15tooltippable_concept '
                b'\x15tooltip:dw_1813705710,cDP/VWwDAAA=,DATA_GAME_CONCEPT_TYPE_NAME_TOOLTIP,GameConceptTypeTooltip ')
        other = line.replace(b'VWwD', b'I6wC')
        result = benchmark.war_section(line * 106)
        self.assertEqual(result, benchmark.war_section(other * 106))
        self.assertNotEqual(result, benchmark.war_section(line.replace(b'11', b'12') * 106))
        for bad in (line * 105, line * 105 + other, line.replace(b'ships!', b'other!') * 106):
            with self.assertRaises(ValueError):
                benchmark.war_section(bad)
        retained = line.replace(b'VWwD', b'B8gC')
        late = lambda block: benchmark.war_section(block, '1908.7.1')
        self.assertEqual(late(retained * 30 + line * 62), late(retained * 30 + other * 62))
        self.assertNotEqual(late(line * 62 + retained * 30), late(retained * 30 + line * 62))
        for bad in (retained * 29 + line * 63, retained * 30 + line * 61,
                    retained * 30 + line * 61 + other, line * 92):
            with self.assertRaises(ValueError):
                late(bad)
        iw_a = line.replace(b'cDP/VWwDAAA=', b'cDOrg54DAAA=')
        iw_b = line.replace(b'cDP/VWwDAAA=', b'cDOrzzQDAAA=')
        self.assertEqual(benchmark.war_section(iw_a * 128, '1921.1.1'),
                         benchmark.war_section(iw_b * 128, '1921.1.1'))
        for bad in (iw_a * 127, iw_a * 127 + iw_b):
            with self.assertRaises(ValueError):
                benchmark.war_section(bad, '1921.1.1')
        vc_keep = line.replace(b'VWwD', b'EcED')
        vc_a = line.replace(b'cDP/VWwDAAA=', b'cDP/p44DAAA=')
        vc_b = line.replace(b'cDP/VWwDAAA=', b'cDP/k68CAAA=')
        self.assertEqual(benchmark.war_section(vc_keep * 2 + vc_a * 2, '1879.1.1'),
                         benchmark.war_section(vc_keep * 2 + vc_b * 2, '1879.1.1'))
        for bad in (vc_keep * 1 + vc_a * 3, vc_keep * 2 + vc_a + vc_b, vc_a * 4):
            with self.assertRaises(ValueError):
                benchmark.war_section(bad, '1879.1.1')

    def test_save_comparison(self):
        v3.LOCAL.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=v3.LOCAL) as temp:
            save = Path(temp) / 'test.v3'
            sample = (b'SAV0100abcdef1200000580\nmeta_data={\n\tgame_date=1894.7.1\n}\n'
                      b'local_date_time={\n\tpacked_date_time=123\n}\npopulation=45\n')
            save.write_bytes(sample)
            original = benchmark.state_digest(save)
            calendar = sample.replace(b'1894.7.1\n', b'1894.7.1\n\treal_date=126.12.19\n')
            save.write_bytes(calendar)
            before = benchmark.state_digest(save)
            save.write_bytes(calendar.replace(b'126.12.19', b'126.12.20'))
            self.assertEqual(benchmark.state_digest(save), before)
            save.write_bytes(calendar + b'\treal_date=126.12.20\n')
            self.assertNotEqual(benchmark.state_digest(save), before)
            save.write_bytes(sample.replace(b'abcdef12', b'12345678').replace(b'=123', b'=987'))
            self.assertEqual(benchmark.state_digest(save), original)
            save.write_bytes(sample.replace(b'=45', b'=47'))
            self.assertNotEqual(benchmark.state_digest(save), original)
            save.write_bytes(sample.replace(b'1894', b'1895'))
            with self.assertRaises(ValueError):
                benchmark.state_digest(save)
            save.write_bytes(sample.replace(b'1894', b'1914'))
            self.assertNotEqual(benchmark.state_digest(save, '1914.7.1'), original)

    def test_measure(self):
        v3.LOCAL.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=v3.LOCAL) as temp:
            folder = Path(temp)
            rows = ['0,Changing game speed to: 4']
            for i in range(481):
                date = benchmark.START + dt.timedelta(hours=6*i)
                rows.append(f'{i/4},Processing Tick: {date:%Y.%m.%d.%H}')
            ticks = folder / 'ticks.csv'
            ticks.write_text('\n'.join(rows))
            (folder / 'data.csv').write_text(''.join(f'{i},0,1048576,2097152\n' for i in range(120)))
            stats = benchmark.measure(folder)
            self.assertEqual((stats['seconds'], stats['private_mib'], stats['working_set_mib']), (120, 1, 2))
            ticks.write_text('\n'.join(rows).replace('1894.', '1914.'))
            self.assertEqual(benchmark.measure(folder, dt.datetime(1914, 2, 1)), stats)
            ticks.write_text('\n'.join(rows).replace('1894.', '1908.'))
            self.assertEqual(benchmark.measure(folder, dt.datetime(1908, 2, 1)), stats)
            vc_rows = ['0,Changing game speed to: 4']
            for i in range(241):
                date = dt.datetime(1878, 11, 1) + dt.timedelta(hours=6*i)
                vc_rows.append(f'{i/4},Processing Tick: {date:%Y.%m.%d.%H}')
            ticks.write_text('\n'.join(vc_rows))
            vc_stats = benchmark.measure(folder, dt.datetime(1878, 11, 1), days=60)
            self.assertEqual((vc_stats['seconds'], vc_stats['days_per_second']), (60, 1))
            ticks.write_text('\n'.join(rows).replace('1894.', '1908.'))
            ticks.write_text(ticks.read_text().replace('1908.03.01.00', '1908.02.29.00'))
            with self.assertRaises(ValueError):
                benchmark.measure(folder, dt.datetime(1908, 2, 1))
            with self.assertRaises(ValueError):
                benchmark.measure(folder)
            for invalid in (rows[1:], rows[:-1], rows[:8]+rows[9:], rows[:9]+rows[8:]):
                ticks.write_text('\n'.join(invalid))
                with self.assertRaises(ValueError):
                    benchmark.measure(folder)
            ticks.write_text('\n'.join(rows))
            data = folder / 'data.csv'
            samples = ''.join(f'{i},0,1048576,2097152,0,0,{i*3}\n' for i in range(120))
            data.write_text(samples)
            self.assertEqual(benchmark.measure(folder)['cpu_seconds_per_second'], 3)
            extended = ''.join(f'{line},{i*10**10}\n' for i, line in enumerate(samples.splitlines()))
            data.write_text(extended)
            self.assertEqual(benchmark.measure(folder)['process_cycles_per_second'], 10**10)
            for bad in (extended.replace(',1190000000000\n', ',1\n'), extended.replace(',10000000000\n', '\n')):
                data.write_text(bad)
                with self.assertRaises(ValueError):
                    benchmark.measure(folder)
            data.write_text(samples.replace(',357\n', ',1\n'))
            with self.assertRaises(ValueError):
                benchmark.measure(folder)
            (folder / 'overlap.txt').touch()
            with self.assertRaises(ValueError):
                benchmark.measure(folder)
