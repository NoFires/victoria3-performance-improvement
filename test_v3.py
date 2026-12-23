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
        self.assertEqual(start.call_args.kwargs['env'], before)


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
                 'V3TaskQueue.dll', 'V3Scheduler.dll', 'V3Memory.dll', 'Play.exe', 'MinHook-LICENSE.txt')}
        files['version.dll'] = 'b'*64
        meta = dict(pid=17, task_mode=260, queue_sha256='a'*64, files_verified=files)
        row = ['17', '100', '0000000140000000', '2', '1', '0', '10', '100', '260'] + ['0'] * 23
        row[12:14] = ['120', '128']
        row[19:21] = ['13', '12']
        self.assertEqual(compare.engine_proof(meta, [row])['migration_skipped'], 12)
        for wrong in (dict(queue_sha256='b'*64), dict(files_verified={}),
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

        ext_mode = v3.TASK_MODE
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
