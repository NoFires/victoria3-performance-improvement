from collections import Counter
import datetime as dt
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import benchmark
from benchmark_errors import ErrorHistory, read_errors
from benchmark_package import MODULES
import compare
from tests import mock_startupinfo
import v3


class LauncherTest(unittest.TestCase):
    def test_workspace_stays_at_repository_root(self):
        root = Path(__file__).resolve().parents[1]
        self.assertEqual(v3.ROOT, root)
        self.assertEqual(v3.LOCAL, root / '.local')

    @patch('v3.psutil.Popen')
    @patch('v3.digest', return_value='wrong')
    def test_unknown_build(self, _, start):
        with self.assertRaises(ValueError):
            v3.launch(v3.EXE)
        start.assert_not_called()

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_process_only(self, _, start):
        mock_startupinfo(self)
        before = v3.os.environ.copy()
        v3.launch(v3.EXE)
        args, kw = start.call_args
        self.assertEqual(args[0], [str(v3.EXE)])
        self.assertEqual(kw['env']['V3PERF_ACTIVE'], '1')
        self.assertEqual(kw['env']['MIMALLOC_EAGER_COMMIT'], '0')
        self.assertEqual(kw['env']['MIMALLOC_ABANDONED_PAGE_DECOMMIT'], '1')
        self.assertEqual(before, v3.os.environ)
        v3.launch(v3.EXE, tuned=False)
        self.assertEqual(start.call_args.args[0], [str(v3.EXE)])
        self.assertEqual(start.call_args.kwargs['env'], before)


class ErrorHistoryTest(unittest.TestCase):
    def setUp(self):
        v3.LOCAL.mkdir(exist_ok=True)
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory(dir=v3.LOCAL)))
        self.log = self.folder / 'logs/error.log'
        self.log.parent.mkdir()
        self.history = ErrorHistory(self.folder)

    def rotate(self, line):
        self.log.write_text(line + '\n', encoding='utf8')
        for i in range(4, 0, -1):
            src = self.log.with_suffix(f'.{i}.log')
            if src.exists():
                src.replace(self.log.with_suffix(f'.{i + 1}.log'))
        self.log.rename(self.log.with_suffix('.1.log'))
        self.log.touch()

    def test_failed_run_preserves_diagnostics_only(self):
        for i in range(7):
            self.rotate(str(i))
            self.history.poll()
        for missing in (False, True):
            if missing:
                self.log.unlink()
            with self.assertRaisesRegex(RuntimeError, '异常退出'):
                benchmark.record_exit(self.folder, dict(error_log_sha256=[]), self.history, 1)
            meta = json.loads((self.folder / 'run.json').read_text())
            self.assertEqual(meta['exit_code'], 1)
            self.assertEqual(meta['error_log_sha256'], [])
            if missing:
                self.assertIsNone(meta['failed_error_log_sha256'])
            else:
                self.assertEqual(meta['failed_error_log_sha256'], self.history.finish())

    def test_repeated_segments_and_polls(self):
        self.log.write_bytes(b'unfinished')
        self.history.poll()
        self.rotate('[01:02:03]early')
        self.history.poll()
        for _ in range(3):
            self.rotate('[02:03:04]repeat')
            self.rotate('[02:03:04]repeat')
            self.history.poll()
            self.history.poll()
        self.rotate('[03:04:05]repeat')
        self.log.write_bytes(b'[04:05:06]last [00:00:00]\n')
        manifest = json.loads(json.dumps(self.history.finish()))
        self.assertEqual(read_errors(self.folder, manifest),
                         Counter({'early': 1, 'repeat': 7, 'last [00:00:00]': 1}))
        oldest = min((self.folder / 'error-history').glob('*.log'))
        oldest.write_bytes(b'changed\n')
        with self.assertRaises(ValueError):
            read_errors(self.folder, manifest)

    def test_rotation_during_capture_retries_without_double_counting(self):
        self.rotate('early')
        self.history.poll()
        self.rotate('next')

        def read_during_rotation(path):
            data = path.read_bytes()
            self.rotate('last')
            return data

        with patch('benchmark_errors._read_segment', side_effect=read_during_rotation):
            self.history.poll()
        self.history.poll()
        manifest = self.history.finish()
        self.assertEqual(len(manifest), 4)
        self.assertEqual(read_errors(self.folder, manifest), Counter(early=1, next=1, last=1))

    def test_unsealed_clean_exit_is_not_a_legacy_run(self):
        with self.assertRaisesRegex(ValueError, 'Missing error.log'):
            benchmark.record_exit(self.folder, {}, self.history, 0)
        meta = json.loads((self.folder / 'run.json').read_text())
        self.assertEqual(meta, dict(exit_code=0, error_log_sha256=[]))
        self.log.touch()
        with self.assertRaisesRegex(ValueError, 'manifest'):
            read_errors(self.folder, meta['error_log_sha256'])

    def test_duplicate_archive_must_match_retained_log(self):
        self.rotate('same')
        manifest = self.history.finish()
        (self.folder / 'error-history' / '000000.log').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            read_errors(self.folder, manifest)

    def test_lost_rotation_anchor(self):
        self.rotate('early')
        self.history.poll()
        for i in range(6):
            self.rotate(f'later {i}')
        with self.assertRaises(ValueError):
            self.history.poll()
            read_errors(self.folder, self.history.finish())

    def test_numbering_gap_and_alias(self):
        self.rotate('first')
        self.rotate('second')
        self.log.with_suffix('.1.log').rename(self.log.with_suffix('.01.log'))
        with self.assertRaises(ValueError):
            self.history.finish()
        self.log.with_suffix('.01.log').rename(self.folder / 'outside.log')
        with self.assertRaises(ValueError):
            self.history.finish()

    def test_empty_log_is_valid(self):
        self.log.touch()
        self.assertEqual(read_errors(self.folder, self.history.finish()), Counter())

    def test_full_first_snapshot_stays_invalid(self):
        for _ in range(5):
            self.rotate('first')
        self.history.poll()
        self.log.with_suffix('.5.log').rename(self.folder / 'expired.log')
        self.history.poll()
        with self.assertRaises(ValueError):
            self.history.finish()

    def test_failed_archive_does_not_abort_live_collection(self):
        self.rotate('first')
        with patch.object(Path, 'write_bytes', side_effect=OSError('disk full')):
            self.history.poll()
        with self.assertRaisesRegex(ValueError, 'disk full'):
            self.history.finish()

    def test_missing_active_log(self):
        with self.assertRaises(ValueError):
            read_errors(self.folder, self.history.finish())

    def test_modified_after_exit(self):
        self.log.write_bytes(b'one\n')
        manifest = self.history.finish()
        self.log.write_bytes(b'two\n')
        with self.assertRaises(ValueError):
            read_errors(self.folder, manifest)

    def test_legacy_logs(self):
        self.rotate('[01:02:03]duplicate')
        self.log.write_bytes(b'[02:03:04]duplicate\n')
        self.assertEqual(read_errors(self.folder, None), Counter(duplicate=2))
        for _ in range(4):
            self.rotate('duplicate')
        with self.assertRaises(ValueError):
            read_errors(self.folder, None)

    def test_successful_exit_seals_error_log(self):
        self.rotate('[01:02:03]early')
        self.log.write_bytes(b'[04:05:06]late\n')
        benchmark.record_exit(self.folder, dict(error_log_sha256=[]), self.history, 0)
        meta = json.loads((self.folder / 'run.json').read_text())
        self.assertEqual(meta['exit_code'], 0)
        self.assertNotIn('failed_error_log_sha256', meta)
        self.assertEqual(read_errors(self.folder, meta['error_log_sha256']), Counter(early=1, late=1))

    def test_truncated_manifest_with_identical_rotations(self):
        for _ in range(7):
            self.rotate('same')
            self.history.poll()
        manifest = self.history.finish()
        self.assertEqual(read_errors(self.folder, manifest), Counter(same=7))
        with self.assertRaises(ValueError):
            read_errors(self.folder, manifest[1:])

    def test_missing_or_invalid_exit_code(self):
        for meta in ({}, dict(exit_code=None), dict(exit_code=False), dict(exit_code=0.0),
                     dict(exit_code=1), dict(exit_code='0')):
            (self.folder / 'run.json').write_text(json.dumps(meta))
            with self.subTest(meta=meta), self.assertRaisesRegex(ValueError, 'exit cleanly'):
                compare.inspect_run(self.folder)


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
        current = {str(path): 'a'*64 for path in MODULES}
        compare.engine_proof(meta | dict(files_verified=current), [row])
        with self.assertRaises(ValueError):
            compare.engine_proof(meta | dict(files_verified=current | files), [row])
        del current[str(Path('V3Performance/plugins/v3_simulation/plugin.json'))]
        with self.assertRaises(ValueError):
            compare.engine_proof(meta | dict(files_verified=current), [row])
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
        text_run = meta | dict(command=['-debug_mode'])
        saved = row75_qev.copy()
        saved[9:12] = ['1', '229339008', '158040064']
        sizes = (153843521 + (6 << 20), 153843521)
        for files in (sizes, sizes[1:]):
            proof = compare.engine_proof(text_run, [saved], text_save_bytes=files)
            self.assertEqual(proof['buffer_bytes_avoided'], 71298944)
        for files in ((), sizes[:1], (153843521 - 4096,)):
            with self.assertRaises(ValueError):
                compare.engine_proof(text_run, [saved], text_save_bytes=files)
        saved[9:12] = ['2', '458678016', str(2 * 158040064 + (6 << 20))]
        compare.engine_proof(text_run, [saved], text_save_bytes=sizes)
        with self.assertRaises(ValueError):
            compare.engine_proof(text_run, [saved], text_save_bytes=sizes[1:])
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [row70_player[:8] + [str(v3.TASK_MODE)] + row70_player[9:]])
        bad75_qev = row75_qev.copy()
        bad75_qev[70:74] = ['0', '0', '0', '0']
        with self.assertRaises(ValueError):
            compare.engine_proof(meta, [bad75_qev])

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
        # The second 1902 fixture has its own exact size, token prefix and count.
        current = line.replace(b'cD', b'cN')
        current_b = other.replace(b'cD', b'cN')
        def sample(rows):
            return rows.ljust(1511392, b' ')
        self.assertEqual(benchmark.war_section(sample(current * 110)),
                         benchmark.war_section(sample(current_b * 110)))
        for bad in (current * 110, sample(current * 109), sample(current * 109 + current_b),
                    sample(line * 110), sample(line * 106)):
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
        # Full-DLC checkpoints also emit cE tokens. Preserve the six inherited I&W values.
        e = line.replace(b'cD', b'cE')
        war = lambda rows: benchmark.war_section(rows.ljust(1550681, b' '))
        self.assertEqual(war(e * 106), war(line * 106))
        iw = lambda rows: benchmark.war_section(rows.ljust(1578322, b' '), '1921.1.1')
        inherited = line.replace(b'cDP/VWwDAAA=', b'cEuDF6YDAAA=')
        self.assertEqual(iw(inherited * 6 + e * 128), iw(inherited * 6 + iw_a * 128))
        self.assertNotEqual(iw(inherited * 6 + e * 128), iw(e * 128 + inherited * 6))
        for bad in (e * 128, inherited * 5 + e * 129, inherited * 6 + e * 127 + iw_a,
                    inherited * 6 + current * 128):
            with self.assertRaises(ValueError):
                iw(bad)
        with self.assertRaises(ValueError):
            benchmark.war_section(e * 106)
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

    def test_save_comparison_across_host_date_widths(self):
        def snapshot(date):
            meta = b'meta_data={\n\tgame_date=1902.7.1\n\treal_date=' + date + b'\n}\n'
            return (b'SAV0100abcdef12%08x\n' % len(meta) + meta +
                    b'local_date_time={\n\tpacked_date_time=123\n}\npopulation=45\n')

        with tempfile.TemporaryDirectory() as temp:
            save = Path(temp) / 'test.v3'
            save.write_bytes(snapshot(b'126.12.31'))
            expected = benchmark.state_digest(save, '1902.7.1')
            short = snapshot(b'127.1.1')
            save.write_bytes(short)
            self.assertEqual(benchmark.state_digest(save, '1902.7.1'), expected)
            save.write_bytes(short.replace(b'=45', b'=46'))
            self.assertNotEqual(benchmark.state_digest(save, '1902.7.1'), expected)
            save.write_bytes(short[:15] + b'00000001' + short[23:])
            with self.assertRaises(ValueError):
                benchmark.state_digest(save, '1902.7.1')

    def test_process_peaks_include_load_and_checkpoint(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            ticks = ['0,Changing game speed to: 4']
            for i in range(5):
                date = benchmark.START + dt.timedelta(hours=6*i)
                ticks.append(f'{i+1},Processing Tick: {date:%Y.%m.%d.%H}')
            (folder / 'ticks.csv').write_text('\n'.join(ticks))
            mib = 2**20
            data = folder / 'data.csv'
            # Loading sets the working set peak. A later save raises commit after timing ends.
            rows = [(0, 6, 5, 6, 5)] + [(i, 3, 2, 6, 5) for i in range(1, 5)]
            rows += [(6, 4, 2, 9, 5), (7, 3, 2, 9, 5)]
            data.write_text(''.join(f'{t},0,{x*mib},{y*mib},{p*mib},{w*mib}\n' for t, x, y, p, w in rows))
            stats = benchmark.measure(folder, days=1)
            self.assertEqual((stats['samples'], stats['private_mib'], stats['working_set_mib']), (4, 3, 2))
            self.assertEqual((stats['peak_private_mib'], stats['peak_working_set_mib']), (9, 5))
            self.assertEqual(stats['peak_private_observed_s'], 6)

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
            self.assertNotIn('peak_private_mib', stats)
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
            self.assertNotIn('page_faults', benchmark.measure(folder))
            with_faults = ''.join(f'{line},{i * 2},524288\n' for i, line in enumerate(extended.splitlines()))
            data.write_text(with_faults)
            result = benchmark.measure(folder)
            self.assertEqual(result['page_faults'], 238)
            self.assertEqual(result['private_working_set_mib'], 0.5)
            data.write_text(with_faults.replace(',238,524288\n', ',238,0\n'))
            self.assertNotIn('private_working_set_mib', benchmark.measure(folder))
            data.write_text(with_faults.replace(',238,524288\n', ',1,524288\n'))
            with self.assertRaises(ValueError):
                benchmark.measure(folder)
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


class MultiSpeedComparisonTest(unittest.TestCase):
    @staticmethod
    def _save_bytes(date, pop=45):
        header = f'meta_data={{\n\tgame_date={date}\n}}\n'
        return (f'SAV0100abcdef12{len(header):08x}\n' + header +
                f'local_date_time={{\n\tpacked_date_time=123\n}}\npopulation={pop}\n').encode()

    @classmethod
    def _make_run(cls, folder, *, pid, speed_lines, tick_step=1.0, pop=45,
                  error_text='', v3perf_log=None):
        (folder / 'save games').mkdir(parents=True)
        (folder / 'logs').mkdir()
        err = folder / 'logs/error.log'
        err.write_text(error_text, encoding='utf8')
        src = folder / 'save games/input.v3'
        src.write_bytes(cls._save_bytes('1843.1.15'))
        (folder / 'save games/autosave.v3').write_bytes(cls._save_bytes('1843.7.1', pop=pop))
        (folder / 'input_content.json').write_text('{"enabledMods":[]}', encoding='utf8')
        (folder / 'input_settings.json').write_text('{}', encoding='utf8')
        (folder / 'logs/debug.log').write_text(
            'gfx_dx11_master_context.cpp Selected adapter:\n'
            '[virtualfilesystem_physfs.cpp:460]: Mounted Data: <install>/game\n'
            'DLC:\nExample DLC|dlc/one.dlc\nMod:\nExample mod|1.0\n', encoding='utf8')
        (folder / 'ticks.csv').write_text('\n'.join(speed_lines), encoding='utf8')
        if v3perf_log is not None:
            p = folder / 'V3Performance/v3perf_error.log'
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(v3perf_log, encoding='utf8')
        meta = dict(pid=pid, custom_save=True, year=1843, month=1, exit_code=0,
                    start='1843-02-01', end='1843-02-02', days=1, checkpoint='1843.7.1',
                    exe_sha256=v3.EXE_HASH, save_sha256=v3.digest(src),
                    mods_sha256='b' * 64, settings_sha256='c' * 64,
                    error_log_sha256=[v3.digest(err)])
        (folder / 'run.json').write_text(json.dumps(meta), encoding='utf8')
        return meta

    def test_tick_times_any_speed_and_original_strictness(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            start = dt.datetime(1843, 2, 1)
            dates = [start + dt.timedelta(hours=6 * i) for i in range(5)]
            lines = [
                '0.0,Changing game speed to: 0',
                f'1.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}',
                '1.5,Paused: true',
                '2.0,Paused: false',
                '2.1,Changing game speed to: 2',
                f'3.0,Processing Tick: {dates[1]:%Y.%m.%d.%H}',
                '3.1,Paused: true',
                '3.2,Paused: true',  # duplicate pause stays 1 transition
                '3.5,Paused: false',
                f'4.0,Processing Tick: {dates[2]:%Y.%m.%d.%H}',
                '4.1,Changing game speed to: 4',
                '4.2,Changing game speed to: 2',
                '4.3,Changing game speed to: 4',
                f'5.0,Processing Tick: {dates[3]:%Y.%m.%d.%H}',
                f'6.0,Processing Tick: {dates[4]:%Y.%m.%d.%H}',
            ]
            (folder / 'ticks.csv').write_text('\n'.join(lines), encoding='utf8')
            info = benchmark.tick_times_any_speed(folder, start, days=1)
            self.assertEqual(info['speeds'], [0, 2, 4, 2, 4])
            self.assertEqual(info['tick_speeds'], [0, 2, 2, 4, 4])
            self.assertEqual(info['speed_switches'], 4)
            self.assertEqual(info['pause_events'], 2)
            self.assertEqual(info['times'], [1.0, 3.0, 4.0, 5.0, 6.0])
            # Original Speed-5 verifier must still reject non-Speed-5 ticks.
            with self.assertRaisesRegex(ValueError, '五速'):
                benchmark.tick_times(folder, start, days=1)
            # Speed 1 (0) and Speed 3 (2) both pass any-speed, fail Speed-5.
            for idx in (0, 2):
                s_lines = [f'0.0,Changing game speed to: {idx}'] + [
                    f'{i + 1}.0,Processing Tick: {d:%Y.%m.%d.%H}' for i, d in enumerate(dates)]
                (folder / 'ticks.csv').write_text('\n'.join(s_lines), encoding='utf8')
                self.assertEqual(benchmark.tick_times_any_speed(folder, start, days=1)['speeds'], [idx])
                with self.assertRaisesRegex(ValueError, '五速'):
                    benchmark.tick_times(folder, start, days=1)
            # Reject invalid speed index, gap, duplicate, reversal, and overlap.
            for bad in (
                ['0.0,Changing game speed to: 5', f'1.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}'],
                [f'1.0,Processing Tick: {d:%Y.%m.%d.%H}' for d in dates],
                ['0.0,Changing game speed to: 2',
                 f'1.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}',
                 f'2.0,Processing Tick: {dates[2]:%Y.%m.%d.%H}'],
                ['0.0,Changing game speed to: 2',
                 f'2.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}',
                 f'1.0,Processing Tick: {dates[1]:%Y.%m.%d.%H}',
                 f'3.0,Processing Tick: {dates[2]:%Y.%m.%d.%H}',
                 f'4.0,Processing Tick: {dates[3]:%Y.%m.%d.%H}',
                 f'5.0,Processing Tick: {dates[4]:%Y.%m.%d.%H}'],
                ['0.0,Changing game speed to: 2',
                 f'1.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}',
                 f'2.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}',
                 f'3.0,Processing Tick: {dates[1]:%Y.%m.%d.%H}',
                 f'4.0,Processing Tick: {dates[2]:%Y.%m.%d.%H}',
                 f'5.0,Processing Tick: {dates[3]:%Y.%m.%d.%H}',
                 f'6.0,Processing Tick: {dates[4]:%Y.%m.%d.%H}'],
            ):
                (folder / 'ticks.csv').write_text('\n'.join(bad), encoding='utf8')
                with self.assertRaises(ValueError):
                    benchmark.tick_times_any_speed(folder, start, days=1)
            (folder / 'ticks.csv').write_text('\n'.join(lines), encoding='utf8')
            (folder / 'overlap.txt').touch()
            with self.assertRaisesRegex(ValueError, '重叠'):
                benchmark.tick_times_any_speed(folder, start, days=1)

    def test_compare_multi_speed_alignment_and_fast_path_attribution(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            start = dt.datetime(1843, 2, 1)
            dates = [start + dt.timedelta(hours=6 * i) for i in range(5)]
            s1_lines = ['0.0,Changing game speed to: 0'] + [
                f'{(i + 1) * 4.0},Processing Tick: {d:%Y.%m.%d.%H}' for i, d in enumerate(dates)]
            s5_lines = [
                '0.0,Changing game speed to: 4',
                f'1.0,Processing Tick: {dates[0]:%Y.%m.%d.%H}',
                '1.1,Paused: true',
                '1.2,Paused: false',
                '1.3,Changing game speed to: 2',
                f'2.0,Processing Tick: {dates[1]:%Y.%m.%d.%H}',
                '2.1,Changing game speed to: 4',
                f'3.0,Processing Tick: {dates[2]:%Y.%m.%d.%H}',
                f'4.0,Processing Tick: {dates[3]:%Y.%m.%d.%H}',
                f'5.0,Processing Tick: {dates[4]:%Y.%m.%d.%H}',
            ]
            chain_log = (
                '===== V3Performance Version Chain (v0.5.4) =====\n'
                'pid=20\nstage=version_chain\nreason=chain_ready\n'
                'partner_name=C:\\secret\\path\\freight.dll\n'
                'partner_exports=1\nsystem_fallbacks=16\n'
                '===== V3Performance Runtime Session (v0.5.4) =====\n'
                'pid=20\nstage=runtime\nreason=session_active\n'
                'activate_via=token\nenv_overrides=INVEST_EVAL_SHADOW=1\n'
                '[diag_mp_modules] infra_fix=1 oos_fast=1/1/1\n'
                '[diag_invest_eval] enabled=1 ext_hook=0 shadow_mismatch=0\n'
            )
            vanilla_dir = root / 'vanilla_s1'
            chained_dir = root / 'v3perf_s5'
            self._make_run(vanilla_dir, pid=10, speed_lines=s1_lines)
            self._make_run(chained_dir, pid=20, speed_lines=s5_lines, v3perf_log=chain_log)
            res = compare.compare_multi_speed(vanilla_dir, chained_dir)
            self.assertTrue(res['ticks_aligned'])
            self.assertTrue(res['same_save_state'])
            self.assertTrue(res['same_simulation'])
            self.assertFalse(res['same_fast_paths'])
            self.assertEqual(res['aligned_ticks'], 5)
            self.assertEqual(res['left']['speeds'], [0])
            self.assertEqual(res['right']['speeds'], [4, 2, 4])
            self.assertEqual(res['right']['speed_switches'], 2)
            self.assertEqual(res['right']['pause_events'], 1)
            self.assertEqual(res['attribution'], 'vanilla_vs_v3perf_chained')
            # Partner path must be reduced to basename (no private path leak).
            self.assertEqual(res['right']['v3perf']['chain_events'][0]['partner_name'], 'freight.dll')
            self.assertEqual(res['right']['v3perf']['chain_events'][0]['partner_exports'], '1')
            self.assertEqual(res['right']['v3perf']['chain_events'][0]['system_fallbacks'], '16')
            self.assertNotIn('secret', json.dumps(res))
            self.assertEqual(res['right']['v3perf']['diag_mp_modules']['infra_fix'], '1')
            self.assertEqual(res['right']['v3perf']['diag_invest_eval']['shadow_mismatch'], '0')
            # Also verify chain-only (Freight without V3Performance session_active).
            chain_only_dir = root / 'chain_only_s3'
            s3_lines = ['0.0,Changing game speed to: 2'] + [
                f'{(i + 1) * 2.0},Processing Tick: {d:%Y.%m.%d.%H}' for i, d in enumerate(dates)]
            chain_only_log = (
                '===== V3Performance Version Chain (v0.5.4) =====\n'
                'pid=30\nstage=version_chain\nreason=chain_ready\npartner_name=freight.dll\n'
                'partner_exports=1\nsystem_fallbacks=16\n'
            )
            self._make_run(chain_only_dir, pid=30, speed_lines=s3_lines, v3perf_log=chain_only_log)
            res2 = compare.compare_multi_speed(chain_only_dir, chained_dir)
            self.assertEqual(res2['attribution'], 'chain_only_vs_v3perf_chained')
            # Failed chain load (e.g. partner_missing) must NOT count as chained.
            miss_vanilla = root / 'miss_vanilla'
            miss_v3perf = root / 'miss_v3perf'
            no_exp_dir = root / 'no_exp_chain'
            no_exp_v3_dir = root / 'no_exp_v3perf'
            self._make_run(
                miss_vanilla, pid=50, speed_lines=s1_lines,
                v3perf_log='===== V3Performance Version Chain (v0.5.4) =====\n'
                           'pid=50\nstage=version_chain\nreason=partner_missing\n'
                           'partner_name=freight.dll\npartner_exports=0\nsystem_fallbacks=17\n')
            self._make_run(
                miss_v3perf, pid=51, speed_lines=s5_lines,
                v3perf_log='===== V3Performance Version Chain (v0.5.4) =====\n'
                           'pid=51\nstage=version_chain\nreason=partner_missing\n'
                           'partner_name=freight.dll\npartner_exports=0\nsystem_fallbacks=17\n'
                           '===== V3Performance Runtime Session (v0.5.4) =====\n'
                           'pid=51\nstage=runtime\nreason=session_active\n')
            res_miss = compare.compare_multi_speed(miss_vanilla, miss_v3perf)
            self.assertEqual(res_miss['attribution'], 'vanilla_vs_v3perf_only')
            self.assertEqual(res_miss['left']['v3perf']['chain_events'][0]['reason'], 'partner_missing')
            # chain_loaded_no_overrides IS a loaded partner DLL.
            self._make_run(
                no_exp_dir, pid=52, speed_lines=s3_lines,
                v3perf_log='===== V3Performance Version Chain (v0.5.4) =====\n'
                           'pid=52\nstage=version_chain\nreason=chain_loaded_no_overrides\n'
                           'partner_name=v3mod_framework.dll\npartner_exports=0\nsystem_fallbacks=17\n')
            self._make_run(
                no_exp_v3_dir, pid=53, speed_lines=s5_lines,
                v3perf_log='===== V3Performance Version Chain (v0.5.4) =====\n'
                           'pid=53\nstage=version_chain\nreason=chain_loaded_no_overrides\n'
                           'partner_name=v3mod_framework.dll\npartner_exports=0\nsystem_fallbacks=17\n'
                           '===== V3Performance Runtime Session (v0.5.4) =====\n'
                           'pid=53\nstage=runtime\nreason=session_active\n')
            res_no_exp = compare.compare_multi_speed(no_exp_dir, no_exp_v3_dir)
            self.assertEqual(res_no_exp['attribution'], 'chain_only_vs_v3perf_chained')
            # Diverging save state is flagged cleanly.
            diff_dir = root / 'diff_s5'
            self._make_run(diff_dir, pid=40, speed_lines=s5_lines, pop=46, v3perf_log=chain_log)
            res3 = compare.compare_multi_speed(vanilla_dir, diff_dir)
            self.assertTrue(res3['ticks_aligned'])
            self.assertFalse(res3['same_save_state'])
            self.assertFalse(res3['same_simulation'])
