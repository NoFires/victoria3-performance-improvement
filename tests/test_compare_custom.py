"""Exercise the comparison CLI's data path with synthetic run folders only."""

import datetime as dt
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import compare
from benchmark_install import MODULES
import v3


def save(date):
    header = f'meta_data={{\n\tgame_date={date}\n}}\n'
    return (f'SAV0100abcdef12{len(header):08x}\n' + header +
            'local_date_time={\n\tpacked_date_time=123\n}\npopulation=45\n').encode()


def engine_row():
    row = ['17', '100', '0000000140000000', '2', '1', '0', '10', '100', str(v3.TASK_MODE)] + ['0'] * 66
    row[12:14] = ['120', '128']
    row[32:35] = ['40', '50', '30']
    return row


def make_run(folder, tuned):
    (folder / 'save games').mkdir(parents=True)
    (folder / 'logs').mkdir()
    (folder / 'logs/error.log').touch()
    source = folder / 'save games/input.v3'
    source.write_bytes(save('1902.1.15'))
    (folder / 'save games/autosave.v3').write_bytes(save('1902.7.1'))
    (folder / 'input_settings.json').write_text('{"game":{"autosave":"halfyear"}}')
    for name in ('input_content.json', 'content_load.json'):
        (folder / name).write_text('{"enabledMods":[{"path":"mod/12345"}]}')
    (folder / 'logs/debug.log').write_text('gfx_dx11_master_context.cpp Selected adapter:\n'
                                           '[virtualfilesystem_physfs.cpp:460]: Mounted Data: <install>/game\n'
                                           'Spawning 4 simulation worker threads\nDLC:\nExample DLC|dlc/one.dlc\nMod:\n'
                                           'Example mod|1.0\nQuit: Quit from inside game\n')
    ticks = ['0,Changing game speed to: 4']
    for i in range(481):
        date = dt.datetime(1902, 2, 1) + dt.timedelta(hours=6*i)
        ticks.append(f'{i/(8 if tuned else 4)},Processing Tick: {date:%Y.%m.%d.%H}')
    (folder / 'ticks.csv').write_text('\n'.join(ticks))
    (folder / 'data.csv').write_text(''.join(f'{i},0,1048576,2097152\n' for i in range(120)))
    files = {str(Path(name)): 'a'*64 for name in MODULES}
    meta = dict(pid=17 if tuned else 13, custom_save=True, year=1902, month=1, exit_code=0,
                error_log_sha256=[v3.digest(folder / 'logs/error.log')],
                command=['victoria3.exe', f'-userdir={folder}', '-debug_mode', '-handsoff',
                         '-loadsave=input', '-run_until=1902.7.2'],
                profile='tuned' if tuned else 'base', session_active=tuned,
                allocator=v3.ALLOCATOR if tuned else {}, files_verified=files,
                start='1902-02-01', end='1902-06-01', days=120, checkpoint='1902.7.1', until='1902.7.2',
                exe_sha256=v3.EXE_HASH, save_sha256=v3.digest(source), mods_sha256='b'*64,
                content_sha256=v3.digest(folder / 'input_content.json'),
                settings_sha256=v3.digest(folder / 'input_settings.json'))
    if tuned:
        meta.update(task_mode=v3.TASK_MODE, queue_sha256='a'*64)
        (folder / 'engine.csv').write_text(','.join(engine_row()))
    (folder / 'run.json').write_text(json.dumps(meta))
    return meta


class CustomComparisonTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base, self.tuned = Path(temp.name) / 'base', Path(temp.name) / 'tuned'
        self.left = make_run(self.base, False)
        self.right = make_run(self.tuned, True)

    def test_custom_save_in_known_war_year_preserves_all_simulation_fields(self):
        result = compare.compare(self.base, self.tuned)
        self.assertTrue(result['same_simulation'])
        self.assertEqual(result['speedup'], 2.0)
        self.assertEqual(result['tuned']['mods'], [('Example mod', '1.0')])
        self.assertEqual(result['tuned']['dlc'], ['dlc/one.dlc'])
        self.assertEqual(result['tuned']['qev_o1_hits'], 0)
        auto = self.tuned / 'save games/autosave.v3'
        auto.write_bytes(auto.read_bytes().replace(b'population=45', b'population=46'))
        self.assertFalse(compare.compare(self.base, self.tuned)['same_simulation'])

    def test_custom_history_is_checked_alongside_the_save(self):
        log = self.tuned / 'logs/error.log'
        log.write_text('[01:02:03]extra\n')
        self.right['error_log_sha256'] = [v3.digest(log)]
        (self.tuned / 'run.json').write_text(json.dumps(self.right))
        result = compare.compare(self.base, self.tuned)
        self.assertTrue(result['same_simulation'])
        self.assertEqual(result['added_errors'], {'extra': 1})
        log.write_text('changed\n')
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            compare.compare(self.base, self.tuned)

    def test_custom_requires_error_log_manifest_on_each_side(self):
        for folder, meta in ((self.base, self.left), (self.tuned, self.right)):
            missing = meta.copy()
            del missing['error_log_sha256']
            for evidence in (missing, meta | dict(error_log_sha256=None), meta | dict(error_log_sha256=[])):
                with self.subTest(profile=meta['profile'], manifest=evidence.get('error_log_sha256', 'missing')):
                    with self.assertRaisesRegex(ValueError, 'error log manifest'):
                        compare.inspect_run(folder, evidence)

    def test_pinned_legacy_run_without_error_log_manifest(self):
        meta = self.left.copy()
        del meta['custom_save'], meta['error_log_sha256']
        log = self.base / 'logs/debug.log'
        mods = 'Naval Treaty Expanded|1.0\nIron & Steam: Naval Overhaul|1.0'
        log.write_text(log.read_text().replace('Example mod|1.0', mods))
        (self.base / 'logs/error.log').write_text('[01:02:03]legacy\n')
        with (patch('compare.fixture_save', return_value=(None, meta['save_sha256'])),
              patch('compare.state_digest', return_value='a'*64)):
            _, errors = compare.inspect_run(self.base, meta)
        self.assertEqual(errors, {'legacy': 1})

    def test_pinned_runs_check_all_loaded_mods_and_dlc(self):
        mods = 'Naval Treaty Expanded|1.0\nIron & Steam: Naval Overhaul|1.0'
        for folder, meta in ((self.base, self.left), (self.tuned, self.right)):
            del meta['custom_save']
            meta['task_mode'] = 0
            (folder / 'run.json').write_text(json.dumps(meta))
            log = folder / 'logs/debug.log'
            log.write_text(log.read_text().replace('Example mod|1.0', mods).replace('dlc/one', 'dlc/pack/one'))
        (self.tuned / 'engine.csv').write_text(','.join(engine_row()[:8]))
        log = self.tuned / 'logs/debug.log'
        original = log.read_text()
        with (patch('compare.fixture_save', return_value=(None, self.left['save_sha256'])),
              patch('compare.state_digest', return_value='a'*64)):
            self.assertTrue(compare.compare(self.base, self.tuned)['same_simulation'])
            for change in (original.replace(mods, mods + '\nExtra mod|1.0'),
                           original.replace('Mod:\n', ''), original.replace('DLC:\n', ''),
                           original.replace('one.dlc', 'two.dlc'),
                           original + '[virtualfilesystem_physfs.cpp:460]: Mounted Data: <install>/game/dlc/pack\n'):
                with self.subTest(change=change), self.assertRaisesRegex(ValueError, 'Mod|DLC'):
                    log.write_text(change)
                    compare.compare(self.base, self.tuned)

    def test_standard_without_mods(self):
        for folder, meta in ((self.base, self.left), (self.tuned, self.right)):
            for name in ('input_content.json', 'content_load.json'):
                (folder / name).write_text('{"enabledMods":[]}')
            log = folder / 'logs/debug.log'
            log.write_text(log.read_text().replace('Example mod|1.0\n', ''))
            meta.update(content_sha256=v3.digest(folder / 'input_content.json'))
            (folder / 'run.json').write_text(json.dumps(meta))
        self.assertTrue(compare.compare(self.base, self.tuned)['same_simulation'])

    def test_bundled_framework_manifest(self):
        name = str(Path('V3Performance/V3ModFramework.dll'))
        hashes = self.right['files_verified'] | {name: 'a' * 64}
        compare.engine_proof(self.right | dict(files_verified=hashes), [engine_row()])
        hashes[name] = 'bad'
        with self.assertRaisesRegex(ValueError, 'module hashes'):
            compare.engine_proof(self.right | dict(files_verified=hashes), [engine_row()])

    def test_archived_seven_file_runs_and_inconsistent_manifests(self):
        notice = str(Path('V3Performance/MinHook-LICENSE.txt'))
        files = self.right['files_verified']
        legacy = files | {notice: 'b' * 64}
        (self.tuned / 'run.json').write_text(json.dumps(self.right | dict(files_verified=legacy)))
        old_base = self.left.copy()
        del old_base['files_verified']
        (self.base / 'run.json').write_text(json.dumps(old_base))
        self.assertTrue(compare.compare(self.base, self.tuned)['same_simulation'])
        (self.base / 'run.json').write_text(json.dumps(self.left | dict(files_verified=legacy)))
        self.assertTrue(compare.compare(self.base, self.tuned)['same_simulation'])
        for changed in (files, legacy | {notice: 'c' * 64}):
            (self.tuned / 'run.json').write_text(json.dumps(self.right | dict(files_verified=changed)))
            with self.assertRaisesRegex(ValueError, 'Installation changed'):
                compare.compare(self.base, self.tuned)
        for wrong in (None, [], legacy | {notice: None}, legacy | {notice: 'bad'},
                      files | {'other.txt': 'b' * 64}, {k: v for k, v in legacy.items() if k != 'version.dll'}):
            with self.subTest(manifest=wrong), self.assertRaisesRegex(ValueError, 'module hashes'):
                compare.engine_proof(self.right | dict(files_verified=wrong), [engine_row()])

    def test_mismatched_runs(self):
        for key, value in dict(entry='custom', profile='base', custom_save=False,
                               start='1902-02-02', days=60, mods_sha256='a'*64, save_sha256='d'*64,
                               content_sha256='a'*64, settings_sha256='b'*64, visible=True).items():
            (self.tuned / 'run.json').write_text(json.dumps(self.right | {key: value}))
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare.compare(self.base, self.tuned)

    def test_baseline_must_be_inactive_and_install_unchanged(self):
        for change in (dict(session_active=True), dict(files_verified=None),
                       dict(files_verified=self.left['files_verified'] | {'version.dll': 'f'*64})):
            (self.base / 'run.json').write_text(json.dumps(self.left | change))
            with self.subTest(change=change), self.assertRaises(ValueError):
                compare.compare(self.base, self.tuned)
        (self.base / 'run.json').write_text(json.dumps(self.left))
        (self.base / 'engine.csv').touch()
        with self.assertRaisesRegex(ValueError, 'unexpectedly active'):
            compare.compare(self.base, self.tuned)

    def test_reconstruct_window_and_check_archived_files(self):
        for key, value in dict(end='1902-06-02', days=119, until='1902.7.3', checkpoint='1902.6.1').items():
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare.inspect_run(self.base, self.left | {key: value})
        for name in ('input_content.json', 'content_load.json', 'input_settings.json', 'save games/input.v3'):
            path = self.base / name
            original = path.read_bytes()
            path.write_bytes(b'{}' if name.endswith('.json') else original + b'changed')
            with self.subTest(name=name), self.assertRaises(ValueError):
                compare.inspect_run(self.base)
            path.write_bytes(original)
        log = self.base / 'logs/debug.log'
        log.write_text(log.read_text().replace('Example mod', 'Another mod'))
        with self.assertRaisesRegex(ValueError, 'Mod load differs'):
            compare.compare(self.base, self.tuned)

    def test_missing_dlc_records_on_both_sides(self):
        for folder in (self.base, self.tuned):
            log = folder / 'logs/debug.log'
            section = 'DLC:\nExample DLC|dlc/one.dlc\n'
            text = log.read_text()
            self.assertIn(section, text)
            log.write_text(text.replace(section, ''))
        with self.assertRaisesRegex(ValueError, 'DLC'):
            compare.compare(self.base, self.tuned)

    def test_explicit_empty_dlc_list_is_not_a_missing_section(self):
        for folder in (self.base, self.tuned):
            log = folder / 'logs/debug.log'
            text = log.read_text().replace('Example DLC|dlc/one.dlc\n', '')
            log.write_text(text.replace('DLC:\n', '[12:30:00][jominiapplication.cpp:698]: DLC:\n'))
        result = compare.compare(self.base, self.tuned)
        self.assertEqual(result['tuned']['dlc'], [])
        self.assertEqual(result['tuned']['mounted_dlc'], [])

    def test_truncated_duplicate_and_malformed_dlc_sections(self):
        log = self.base / 'logs/debug.log'
        original = log.read_text()
        row = 'Example DLC|dlc/one.dlc\n'
        section = 'DLC:\n' + row + 'Mod:\n'
        self.assertIn(section, original)
        for broken in ('DLC:\n' + row, 'DLC:\nDLC:\nMod:\n', section + section,
                       'DLC:\n' + row * 2 + 'Mod:\n', 'DLC:\nExample|dlc/broken\nMod:\n',
                       'DLC:\nExample|dlc/../one.dlc\nMod:\n', 'DLC:\n\nMod:\n',
                       'Mod:\nDLC:\n', 'DLC:\n' + row + 'partial\nMod:\n'):
            with self.subTest(broken=broken), self.assertRaisesRegex(ValueError, 'DLC'):
                log.write_text(original.replace(section, broken))
                compare.inspect_run(self.base)

    def test_do_not_join_partial_dlc_sections_across_debug_files(self):
        logs = self.base / 'logs'
        log = logs / 'debug.log'
        part, start, tail = log.read_text().partition('Mod:\n')
        self.assertTrue(start)
        log.write_text(part)
        (logs / 'debug.1.log').write_text(start + tail)
        with self.assertRaisesRegex(ValueError, 'DLC'):
            compare.inspect_run(self.base)

    def test_compare_real_mounts_separately_from_inventory(self):
        record = '[virtualfilesystem_physfs.cpp:460]: Mounted Data: '
        for folder in (self.base, self.tuned):
            log = folder / 'logs/debug.log'
            text = log.read_text().replace('dlc/one.dlc', 'dlc/pack/one.dlc')
            log.write_text(text + 'Unrelated|dlc/ignored.dlc\n' + record + '<mod>/dlc/other\n'
                           + 'noise|' + record + '<install>/game/dlc/pack\n')
        log = self.base / 'logs/debug.log'
        log.write_text(log.read_text() + record + '<install>/game/dlc/pack\n')
        with self.assertRaisesRegex(ValueError, 'DLC'):
            compare.compare(self.base, self.tuned)
        log = self.tuned / 'logs/debug.log'
        log.write_text(log.read_text() + '[08:00:00]' + record + '<install>\\GAME\\dlc\\Pack\\\n')
        result = compare.compare(self.base, self.tuned)
        self.assertEqual(result['tuned']['mounted_dlc'], ['pack'])
        self.assertEqual(result['tuned']['dlc'], ['dlc/pack/one.dlc'])
        log.write_text(log.read_text() + record + '<install>/game/dlc/pack\n')
        with self.assertRaisesRegex(ValueError, 'DLC'):
            compare.inspect_run(self.tuned)

    def test_unverified_mount_logs(self):
        log = self.base / 'logs/debug.log'
        original = log.read_text()
        record = '[virtualfilesystem_physfs.cpp:460]: Mounted Data: <install>/game'
        self.assertIn(record, original)
        for bad in ('', record + '\n' + record,
                    record + '\n[dlc.cpp:51]: Could not find item in store backend.',
                    record + '\n' + record + '/dlc/', record + '\n' + record.partition('<')[0],
                    record + '\n' + record + '/dlc/unlisted'):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, 'DLC'):
                log.write_text(original.replace(record, bad))
                compare.inspect_run(self.base)

    def test_dlc_is_not_a_mod(self):
        log = self.tuned / 'logs/debug.log'
        original = log.read_text()
        log.write_text(original.replace('dlc/one.dlc', 'dlc/two.dlc'))
        with self.assertRaisesRegex(ValueError, 'DLC load differs'):
            compare.compare(self.base, self.tuned)
        log.write_text(original.replace('Example mod|1.0\n', ''))
        with self.assertRaisesRegex(ValueError, 'Custom mod load'):
            compare.inspect_run(self.tuned)

    def test_reject_hidden_overrides_missing_workers_and_overlap(self):
        args = self.left['command']
        for arg in ('-run_until=1903.1.2', '-loadsave=other'):
            with self.subTest(arg=arg), self.assertRaisesRegex(ValueError, 'command'):
                compare.inspect_run(self.base, self.left | dict(command=[*args, arg]))
        overlap = self.base / 'overlap.txt'
        overlap.touch()
        with self.assertRaisesRegex(ValueError, '重叠'):
            compare.compare(self.base, self.tuned)
        overlap.unlink()
        for root in (self.base, self.tuned):
            log = root / 'logs/debug.log'
            log.write_text(log.read_text().replace('Spawning 4 simulation worker threads', ''))
        with self.assertRaisesRegex(ValueError, 'worker count'):
            compare.compare(self.base, self.tuned)

    def test_custom_requires_active_engine(self):
        row = engine_row()
        for change in (dict(task_mode=0), dict(files_verified={}),
                       dict(queue_sha256='e'*64), dict(custom_save=False)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                compare.engine_proof(self.right | change, [row])
        for index, value in [(0, '18'), (3, '0'), (5, '1'), (8, '4'), (12, '0'), (60, 'bad')]:
            bad = row.copy()
            bad[index] = value
            with self.subTest(index=index), self.assertRaises(ValueError):
                compare.engine_proof(self.right, [bad])
        with self.assertRaises(ValueError):
            compare.engine_proof(self.right, [row[:-1]])

    def test_pinned_run_uses_original_feature_checks(self):
        meta = self.right | dict(custom_save=False, task_mode=4 | 256)
        row = engine_row()[:32]
        row[8] = str(meta['task_mode'])
        with self.assertRaisesRegex(ValueError, 'Migration copy path'):
            compare.engine_proof(meta, [row])
        row[19:21] = ['3', '2']
        self.assertEqual(compare.engine_proof(meta, [row])['migration_skipped'], 2)

    def test_custom_accepts_legacy_allocator_and_rejects_unknown(self):
        legacy = self.right | dict(allocator=v3.LEGACY_ALLOCATOR)
        (self.tuned / 'run.json').write_text(json.dumps(legacy))
        self.assertTrue(compare.compare(self.base, self.tuned)['same_simulation'])
        bad = self.right | dict(allocator=v3.ALLOCATOR | {'MIMALLOC_EAGER_COMMIT': '1'})
        (self.tuned / 'run.json').write_text(json.dumps(bad))
        with self.assertRaisesRegex(ValueError, 'allocator'):
            compare.compare(self.base, self.tuned)
