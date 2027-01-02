"""Compare two completed Victoria 3 runs, including the actual mod load and binding errors."""

import argparse
import datetime as dt
from itertools import combinations
import json
from pathlib import Path
import re

from benchmark import (DAYS, IW1920_MOD_NAME, VC1878_MOD_NAME, custom_plan, fixture_save,
                       measure, state_digest, tick_times_any_speed, window, window_days)
from benchmark_config import scheduler_metrics, selected_renderer, verify_config
from benchmark_errors import read_errors
from benchmark_package import LEGACY_MODULES, LEGACY_NOTICE, MODULES, OPTIONAL_FRAMEWORK
from benchmark_save import read_date
from benchmark_startup import debug_logs, startup_logs
from benchmark_threads import thread_evidence
from v3 import ALLOCATOR, EXE_HASH, LEGACY_ALLOCATOR, TASK_MODE, digest


def valid_hash(value):
    return isinstance(value, str) and re.fullmatch('[a-f0-9]{64}', value) is not None


def conditions(meta):
    args = meta['command'][1:]
    if sum(arg.startswith('-userdir=') for arg in args) != 1 or '-nographics' in args:
        raise ValueError('Expected an isolated, rendered game')
    if meta.get('entry', 'standard') != 'standard':
        raise ValueError('Expected a standard benchmark run')
    plan = None
    if 'custom_save' in meta and not isinstance(meta['custom_save'], bool):
        raise ValueError('Invalid custom save marker')
    if meta.get('custom_save') is True:
        plan = tuple(meta.get(key) for key in
                     ('save_sha256', 'content_sha256', 'start', 'end', 'days', 'checkpoint', 'until'))
    return ([arg for arg in args if not arg.startswith('-userdir=')], meta.get('settings_sha256'),
            plan, meta.get('visible', False), meta.get('taskthreads_requested'), meta.get('cpus'))


def engine_proof(meta, records, *, text_save_bytes=()):
    mode = meta.get('task_mode', 0)
    custom = meta.get('custom_save') is True
    if not records or not records[0] or int(records[0][0]) != meta['pid']:
        raise ValueError('Missing engine evidence or PID mismatch')
    if custom:
        # User-provided saves require the default mask and compact CSV layout.
        if mode != TASK_MODE or any(len(row) != 75 or
                                    not re.fullmatch(r'(?:0[xX])?[0-9a-fA-F]+', row[2]) or
                                    any(not field.isdecimal() for field in row[:2] + row[3:])
                                    for row in records):
            raise ValueError('Unexpected custom benchmark mode or engine record format')
    retired_bits = ((1 << 47) | (1 << 48) | (1 << 51) | (1 << 56) |
                    (1 << 57) | (1 << 59))
    if not mode:
        valid_sizes = (8,)
    elif mode >> 61:
        valid_sizes = (92,) if (mode & retired_bits) else (75, 92)
    elif mode >> 60:
        valid_sizes = (92,) if (mode & retired_bits) else (70, 75, 92)
    elif mode >> 58:
        valid_sizes = (84, 92) if (mode & retired_bits) else (70, 75, 84, 92)
    elif mode >> 57:
        valid_sizes = (76, 84, 92)
    elif mode >> 55:
        valid_sizes = (74, 76, 84, 92) if (mode & retired_bits) else (70, 74, 75, 76, 84, 92)
    elif mode >> 53:
        valid_sizes = (66, 74, 76, 84, 92) if (mode & retired_bits) else (66, 70, 74, 75, 76, 84, 92)
    elif mode >> 50:
        valid_sizes = (62, 66, 74, 76, 84, 92) if (mode & retired_bits) else (62, 66, 70, 74, 75, 76, 84, 92)
    elif mode >> 46:
        valid_sizes = (56, 62, 66, 74, 76, 84, 92) if (mode & retired_bits) else (56, 62, 66, 70, 74, 75, 76, 84, 92)
    elif mode >> 45:
        valid_sizes = (48, 56, 62, 66, 70, 74, 75, 76, 84, 92)
    elif mode >> 43:
        valid_sizes = (47, 48, 56, 62, 66, 70, 74, 75, 76, 84, 92)
    elif mode >> 38:
        valid_sizes = (44, 47, 48, 56, 62, 66, 70, 74, 75, 76, 84, 92)
    elif mode >> 32:
        valid_sizes = (38, 44, 47, 48, 56, 62, 66, 70, 74, 75, 76, 84, 92)
    else:
        valid_sizes = (32, 38, 44, 47, 48, 56, 62, 66, 70, 74, 75, 76, 84, 92)
    if any(len(r) not in valid_sizes or int(r[0]) != meta['pid'] for r in records):
        raise ValueError('Missing engine evidence or PID mismatch')
    last = records[-1]
    out = dict(scheduler_metrics(records), image_base=records[0][2], memory_readback=last[4:8])
    if out['memory_readback'] != ['1', '0', '10', '100']:
        raise ValueError('Failed to verify allocator options')
    if mode:
        files = meta.get('files_verified', {})
        current = {str(name) for name in MODULES}
        legacy = {str(name) for name in LEGACY_MODULES}
        if (not isinstance(files, dict) or
                files.keys() - {str(LEGACY_NOTICE)} not in (current, legacy, legacy | {str(OPTIONAL_FRAMEWORK)})
                or not all(map(valid_hash, files.values()))
                or files[str(Path('V3Performance/V3TaskQueue.dll'))] != meta.get('queue_sha256')):
            raise ValueError('Incomplete or inconsistent installed module hashes')
        if any(int(r[8]) != mode for r in records):
            raise ValueError('Unexpected scheduler mode')
        out.update(task_mode=mode, waits=int(last[12]), pause_cap=int(last[13]),
                   migration_skipped=int(last[20]), copied_tables=int(last[21]))
        if mode & (4 | 16384) and (out['waits'] <= 0 or out['pause_cap'] not in (32, 64, 128, 256, 512)):
            raise ValueError('Task wait path not verified')
        if mode & (256 | 2048):
            if custom or mode & (1 << 47):
                if not 0 <= out['migration_skipped'] <= int(last[19]):
                    raise ValueError('Migration copy path not verified')
            elif not 0 < out['migration_skipped'] <= int(last[19]):
                raise ValueError('Migration copy path not verified')
        if (mode & 2048) and not (mode & ((1 << 45) | (1 << 47))) and out['copied_tables'] <= 0:
            raise ValueError('Native table layout reuse not verified')
        if mode & 2097152 and not mode & 3:
            count, old, new = map(int, last[9:12])
            if not ((count == old == new == 0) or (count > 0 and old > new > 0)):
                raise ValueError('Invalid save buffer counters')
            if count and '-debug_mode' in meta.get('command', []):
                # Either half-yearly save can reuse the previous allocation without growing it.
                caps = [(n + (4 << 20) + 4095) & ~4095 for n in text_save_bytes if n > 0]
                if (mode != TASK_MODE or count > len(caps) or
                        not any(sum(group) == new for group in combinations(caps, count))):
                    raise ValueError('Text save size does not match the reserved buffer')
            out.update(save_compactions=count, buffer_bytes_avoided=old-new)
        if mode & 32768:
            out['modifier_changes'] = int(last[24])
            if not custom and out['modifier_changes'] <= 0:
                raise ValueError('Modifier range adjustment not verified')
        if mode & 268435456:
            out.update(price_passes=int(last[25]), price_changes=int(last[26]))
            if not (0 if custom else 1) <= out['price_changes'] <= out['price_passes']:
                raise ValueError('State pricing range adjustment not verified')
        if mode & 2147483648:
            out['market_changes'] = int(last[27])
            if not custom and meta.get('year', 1894) != 1878 and out['market_changes'] <= 0:
                raise ValueError('Market range adjustment not verified')
        # A custom scenario may never exercise particular gameplay paths. Still
        # parse the counters, without imposing the pinned saves' hit minimums.
        required = 0 if custom else mode
        if len(last) >= 38:
            out.update(frames_paced=int(last[32]), frames_rendered=int(last[33]),
                       wake_hits=int(last[34]), labels_avoided=int(last[35]),
                       construction_changes=int(last[36]), diplo_fast_hits=int(last[37]))
            if mode & (1 << 32) and (out['frames_paced'] <= 0 or out['frames_rendered'] <= 0 or out['wake_hits'] <= 0):
                raise ValueError('Smart pacing or session wakeup not verified')
            if required & (1 << 33) and out['labels_avoided'] <= 0:
                raise ValueError('Short label allocation avoidance not verified')
            if required & (1 << 34) and meta.get('year', 1894) != 1878 and out['construction_changes'] <= 0:
                raise ValueError('Construction range adjustment not verified')
            if required & (1 << 35) and out['diplo_fast_hits'] <= 0:
                raise ValueError('Diplomacy fast path not verified')
        if len(last) >= 44:
            out.update(yield_fast_skips=int(last[38]), naval_opt_skips=int(last[39]),
                       map430_opt_skips=int(last[40]), marker_diff_hits=int(last[41]),
                       gui_cache_hits=int(last[42]), gui_cache_misses=int(last[43]))
            if required & (1 << 38) and out['yield_fast_skips'] <= 0:
                raise ValueError('Yield fast-skip path not verified')
            if required & (1 << 40) and (out['naval_opt_skips'] + out['map430_opt_skips']) <= 0:
                raise ValueError('Map diorama optimization not verified')
            if required & (1 << 41) and meta.get('year', 1894) not in (1878, 1920) and out['marker_diff_hits'] <= 0:
                raise ValueError('Marker diff fast path not verified')
        if len(last) >= 47:
            out.update(astar_fast_hits=int(last[44]), astar_fallbacks=int(last[45]),
                       qual_fast_hits=int(last[46]))
            if required & (1 << 43) and out['astar_fast_hits'] <= 0:
                raise ValueError('A* fast path not verified')
            if required & (1 << 44) and out['qual_fast_hits'] <= 0:
                raise ValueError('Pop qualification fast path not verified')
        if len(last) >= 48:
            out['direct_lookups'] = int(last[47])
            if (required & (1 << 45)) and not (mode & (1 << 47)) and out['direct_lookups'] <= 0:
                raise ValueError('Migration direct lookup not verified')
        if len(last) in (70, 75):
            # Compact post-prune layout: 8 promoted winners (70 cols) + bit 61 queue_eval_fast (75 cols).
            out.update(trade_treaty_hits=int(last[48]), trade_cap_hits=int(last[49]),
                       mc_states=int(last[50]), mc_fallbacks=int(last[51]),
                       mc_moves=int(last[52]), mc_ef070=int(last[53]),
                       gui_upd_skips=int(last[54]), gui_upd_runs=int(last[55]),
                       cnpm_calls=int(last[56]), cnpm_pops=int(last[57]),
                       mkt_delta_10434d0_hits=int(last[58]), mkt_delta_10434d0_fb=int(last[59]),
                       mkt_delta_c89450_hits=int(last[60]), mkt_delta_c89450_fb=int(last[61]),
                       sup_astar_hits=int(last[62]), sup_astar_fb=int(last[63]),
                       sup_sr_hits=int(last[64]), sup_sr_misses=int(last[65]),
                       pop_ig_hits=int(last[66]), pop_ig_fb=int(last[67]),
                       pop_mov_hits=int(last[68]), pop_mov_fb=int(last[69]))
            if required & (1 << 49) and (out['trade_treaty_hits'] + out['trade_cap_hits']) <= 0:
                raise ValueError('State trades fast path not verified')
            if required & (1 << 50) and (out['mc_states'] + out['mc_ef070']) <= 0:
                raise ValueError('Migration commit fast path not verified')
            if required & (1 << 53) and (out['gui_upd_skips'] + out['gui_upd_runs']) <= 0:
                raise ValueError('GUI update skip path not verified')
            if mode & (1 << 54) and (out['cnpm_calls'] < 0 or (out['cnpm_calls'] > 0 and out['cnpm_pops'] <= 0)):
                raise ValueError('CNPM fast path not verified')
            if required & (1 << 55) and (out['mkt_delta_10434d0_hits'] + out['mkt_delta_c89450_hits']) <= 0:
                raise ValueError('Market delta fast path not verified')
            if required & (1 << 58) and (out['sup_astar_hits'] + out['sup_sr_hits'] + out['sup_sr_misses']) <= 0:
                raise ValueError('Supply A* fast path not verified')
            if required & (1 << 60) and (out['pop_ig_hits'] + out['pop_ig_fb'] +
                                     out['pop_mov_hits'] + out['pop_mov_fb']) <= 0:
                raise ValueError('Pop set fast path not verified')
            if len(last) == 75:
                out.update(qev_o1_hits=int(last[70]), qev_owner_scans=int(last[71]),
                           qev_dda_memo_hits=int(last[72]), qev_1867_hits=int(last[73]),
                           qev_valid_flips=int(last[74]))
                if required & (1 << 61) and (out['qev_o1_hits'] + out['qev_owner_scans'] +
                                         out['qev_dda_memo_hits'] + out['qev_1867_hits']) <= 0:
                    raise ValueError('Queue eval fast path not verified')
            return out
        if len(last) >= 56:
            out.update(m1_hits=int(last[48]), m1_fallbacks=int(last[49]),
                       m2_hits=int(last[50]), m2_skipped=int(last[51]),
                       inv_lockfree_hits=int(last[52]), inv_company_hits=int(last[53]),
                       trade_treaty_hits=int(last[54]), trade_cap_hits=int(last[55]))
            if mode & (1 << 47) and out['m1_hits'] <= 0:
                raise ValueError('Migration fast path not verified')
            if mode & (1 << 48) and (out['inv_lockfree_hits'] + out['inv_company_hits']) <= 0:
                raise ValueError('Investment fast path not verified')
            if mode & (1 << 49) and (out['trade_treaty_hits'] + out['trade_cap_hits']) <= 0:
                raise ValueError('State trades fast path not verified')
        if len(last) >= 62:
            out.update(mc_states=int(last[56]), mc_fallbacks=int(last[57]),
                       mc_moves=int(last[58]), mc_ef070=int(last[59]),
                       trd_inplace_hits=int(last[60]), trd_inplace_fallbacks=int(last[61]))
            if mode & (1 << 50) and (out['mc_states'] + out['mc_ef070']) <= 0:
                raise ValueError('Migration commit fast path not verified')
            if mode & (1 << 51) and out['trd_inplace_hits'] <= 0:
                raise ValueError('State trades in-place path not verified')
        if len(last) >= 66:
            out.update(gui_upd_skips=int(last[62]), gui_upd_runs=int(last[63]),
                       cnpm_calls=int(last[64]), cnpm_pops=int(last[65]))
            if mode & (1 << 53) and (out['gui_upd_skips'] + out['gui_upd_runs']) <= 0:
                raise ValueError('GUI update skip path not verified')
            if mode & (1 << 54) and (out['cnpm_calls'] < 0 or (out['cnpm_calls'] > 0 and out['cnpm_pops'] <= 0)):
                raise ValueError('CNPM fast path not verified')
        if len(last) >= 74:
            out.update(mkt_delta_10434d0_hits=int(last[66]), mkt_delta_10434d0_fb=int(last[67]),
                       mkt_delta_c89450_hits=int(last[68]), mkt_delta_c89450_fb=int(last[69]),
                       inv_par_calls=int(last[70]), inv_par_items=int(last[71]),
                       inv_par_hoist_hits=int(last[72]), inv_par_fallbacks=int(last[73]))
            if mode & (1 << 55) and (out['mkt_delta_10434d0_hits'] + out['mkt_delta_c89450_hits']) <= 0:
                raise ValueError('Market delta fast path not verified')
            if mode & (1 << 56) and (out['inv_par_calls'] + out['inv_par_hoist_hits'] + out['inv_par_fallbacks']) <= 0:
                raise ValueError('Investment parallel fast path not verified')
        if len(last) >= 76:
            out.update(map_idle_skips=int(last[74]), mkr_idle_skips=int(last[75]))
            if mode & (1 << 57) and (out['map_idle_skips'] + out['mkr_idle_skips']) <= 0:
                raise ValueError('Map/marker idle skip path not verified')
        if len(last) >= 84:
            out.update(sup_astar_hits=int(last[76]), sup_astar_fb=int(last[77]),
                       sup_sr_hits=int(last[78]), sup_sr_misses=int(last[79]),
                       tariff_fb90_hits=int(last[80]), tariff_fb90_misses=int(last[81]),
                       tariff_48f0_hits=int(last[82]), tariff_48f0_misses=int(last[83]))
            if mode & (1 << 58) and (out['sup_astar_hits'] + out['sup_sr_hits'] + out['sup_sr_misses']) <= 0:
                raise ValueError('Supply A* fast path not verified')
            if mode & (1 << 59) and (out['tariff_fb90_hits'] + out['tariff_fb90_misses'] +
                                     out['tariff_48f0_hits'] + out['tariff_48f0_misses']) <= 0:
                raise ValueError('Tariff cache fast path not verified')
        if len(last) >= 92:
            out.update(pop_ig_hits=int(last[84]), pop_ig_fb=int(last[85]),
                       pop_mov_hits=int(last[86]), pop_mov_fb=int(last[87]),
                       enq_dda_hits=int(last[88]), enq_dda_misses=int(last[89]),
                       enq_1542_hits=int(last[90]), enq_1542_misses=int(last[91]))
            if mode & (1 << 60) and (out['pop_ig_hits'] + out['pop_ig_fb'] +
                                     out['pop_mov_hits'] + out['pop_mov_fb']) <= 0:
                raise ValueError('Pop set fast path not verified')
            if mode & (1 << 61) and (out['enq_dda_hits'] + out['enq_dda_misses'] +
                                     out['enq_1542_hits'] + out['enq_1542_misses']) <= 0:
                raise ValueError('Enqueue eval fast path not verified')
    return out


def custom_window(folder, meta):
    """Reconstruct the plan from the archived input, never from a supplied pathname."""
    date = read_date(folder / 'save games/input.v3')
    start, end, checkpoint, until = custom_plan(date)
    expected = dict(start=start.date().isoformat(), end=end.date().isoformat(), days=DAYS,
                    checkpoint=checkpoint, until=until)
    if (any(meta.get(k) != v for k, v in expected.items()) or
            (meta.get('year', date.year), meta.get('month', date.month)) != (date.year, date.month)):
        raise ValueError('Custom benchmark window does not match the input save')
    args = meta['command'][1:]
    if (any(args.count(flag) != 1 for flag in ('-debug_mode', '-handsoff', '-loadsave=input'))
            or sum(arg.startswith('-loadsave=') for arg in args) != 1
            or sum(arg.startswith('-run_until=') for arg in args) != 1
            or meta['allocator'] not in ({}, LEGACY_ALLOCATOR, ALLOCATOR)):
        raise ValueError('Unexpected custom benchmark command or allocator')
    hash_keys = ('save_sha256', 'content_sha256', 'mods_sha256', 'settings_sha256')
    if (meta.get('profile') != ('tuned' if meta['allocator'] else 'base') or
            not all(valid_hash(meta.get(k)) for k in hash_keys) or
            digest(folder / 'input_settings.json') != meta['settings_sha256'] or
            digest(folder / 'input_content.json') != meta['content_sha256']):
        raise ValueError('Invalid custom benchmark profile or input hashes')
    return date.year, date.month, start, checkpoint, until


def loaded_content(debug):
    """Read DLC descriptors, actual VFS mounts and the complete ordered Mod list."""
    # 1.15.3 prefixes the DLC heading with the application log source.
    # Only a directly following Mod heading closes the list, even when empty.
    headers = list(re.finditer(r'^(?:\[\d\d:\d\d:\d\d\]\[jominiapplication\.cpp:\d+\]: )?DLC:[ \t]*$',
                               debug, re.M))
    ends = list(re.finditer(r'^Mod:[ \t]*\n', debug, re.M))
    if len(headers) != 1 or len(ends) != 1 or headers[0].end() >= ends[0].start():
        raise ValueError('Missing or ambiguous DLC section in debug log')
    inventory = []
    for line in debug[headers[0].end() + 1:ends[0].start()].splitlines():
        name, _, path = line.partition('|')
        path = path.replace('\\', '/')
        if (not name.strip() or not re.fullmatch(r'dlc/(?:[^/|]+/)*[^/|]+\.dlc', path, re.I)
                or any(part in ('.', '..') for part in path.split('/'))):
            raise ValueError('Incomplete or invalid DLC entry in debug log')
        inventory.append(path)
    if len({path.casefold() for path in inventory}) != len(inventory):
        raise ValueError('Duplicate DLC entry in debug log')

    if re.search(r'\[dlc\.cpp:\d+\]: Could not find item in store backend\.', debug):
        raise ValueError('DLC store lookup failed')
    roots = re.findall(r'^(?:\[\d\d:\d\d:\d\d\])?\[virtualfilesystem_physfs\.cpp:\d+\]: Mounted Data:(.*)$',
                       debug, re.M)
    roots = [path.strip().replace('\\', '/').rstrip('/').casefold() for path in roots]
    games = [path for path in roots if path.endswith('/game')]
    if len(games) != 1 or '' in roots or games[0] + '/dlc' in roots:
        raise ValueError('Missing or ambiguous game mount for DLC verification')
    # Ignore similarly named folders in unrelated mod and user directories.
    prefix = games[0] + '/dlc/'
    mounted = [path[len(prefix):] for path in roots if path.startswith(prefix)]
    declared = {path.casefold().split('/')[1] for path in inventory if path.count('/') >= 2}
    if len(set(mounted)) != len(mounted) or not set(mounted) <= declared:
        raise ValueError('Duplicate or undeclared DLC mount')
    # Only the lines immediately after Mod: describe mods. DLC uses the same syntax.
    rows = re.compile(r'(?:[^|\r\n]+\|[^\r\n]+(?:\n|$))*').match(debug, ends[0].end())
    mods = [tuple(line.split('|', 1)) for line in rows[0].splitlines()]
    return inventory, sorted(mounted), mods


def verify_custom_mods(folder, mods):
    # Compare the archived playset to the one used in the run. Do not consult live
    # mod directories, which can change after collection and may not be available.
    content = json.loads((folder / 'input_content.json').read_text('utf-8-sig'))
    if not isinstance(content, dict) or content != json.loads((folder / 'content_load.json').read_text('utf-8-sig')):
        raise ValueError('Custom mod playset changed during the run')
    enabled = content.get('enabledMods')
    if not isinstance(enabled, list) or any(not isinstance(mod, dict) or not isinstance(mod.get('path'), str)
                                           or not mod['path'] for mod in enabled):
        raise ValueError('Invalid custom mod playset')
    if len(mods) != len(enabled) or any(mod.get('name') and mod['name'] != name
                                         for mod, (name, _) in zip(enabled, mods)):
        raise ValueError('Custom mod load not confirmed in debug log')


def inspect_run(folder, meta=None, *, weekly=False):
    if meta is None:
        meta = json.loads((folder / 'run.json').read_text())
    if weekly:
        # Only the weekly report opts into these archives. Keep all ordinary
        # run checks below, including the custom-save DLC and input evidence.
        conditions(meta)
        if (meta.get('week_timing') is not True or meta.get('session_active') is not True
                or not isinstance(meta.get('error_log_sha256'), list)):
            raise ValueError('Incomplete weekly timing evidence')
    # Legacy probes can produce .timings with an explicit, non-default mask.
    elif (any(key in meta for key in ('week_timing', 'investment_timing', 'task_timing', 'week_files', 'wave3'))
          or (folder / 'week-clock.txt').exists() or (folder / 'weekly.json').exists()
          or any(folder.glob('engine.csv.weekly*'))
          or (meta.get('task_mode') in (None, 0, TASK_MODE) and any(folder.glob('engine.csv.timings*')))):
        raise ValueError('Timing data is diagnostic only. Use the production build to compare speed.')
    custom = meta.get('custom_save') is True
    if type(meta.get('exit_code')) is not int or meta['exit_code'] != 0:
        raise ValueError('Game did not exit cleanly')
    if not meta['allocator'] and (meta.get('session_active') or (folder / 'engine.csv').exists()):
        raise ValueError('Patch unexpectedly active during the baseline')
    if (folder / 'mods-changed.txt').exists():
        raise ValueError('Mod files changed while testing')
    if custom:
        year, month, start, checkpoint, until = custom_window(folder, meta)
        days = meta['days']
        expected = meta['save_sha256']
    else:
        year = meta.get('year', 1894)
        month = meta.get('month', 1)
        _, expected = fixture_save(year, month)
        start, checkpoint, until = window(year, month)
        days = window_days(year, month)
    if (meta['exe_sha256'] != EXE_HASH or meta['save_sha256'] != expected or
            digest(folder / 'save games/input.v3') != expected or
            f'-run_until={until}' not in meta['command']):
        raise ValueError('Unexpected game build or input')
    # Do not stitch a partial DLC section to a Mod heading from another file.
    retained = '\n\n'.join(p.read_text('utf8', errors='replace') for p in debug_logs(folder / 'logs'))
    startup = [p.read_text('utf8', errors='replace') for p in startup_logs(folder, meta)]
    debug = '\n\n'.join([*startup, retained])
    inventory, mounted, mods = loaded_content(debug)
    if custom:
        verify_custom_mods(folder, mods)
    else:
        expected_mods = {1878: [VC1878_MOD_NAME], 1920: [IW1920_MOD_NAME]}.get(
            year, ['Naval Treaty Expanded', 'Iron & Steam: Naval Overhaul'])
        if [name for name, _ in mods] != expected_mods:
            raise ValueError('Unexpected Mod list or order for fixed benchmark')
    if 'Quit: Quit from inside game' not in retained:
        raise ValueError('Incomplete run')
    manifest = meta.get('error_log_sha256')
    if (custom or 'error_log_sha256' in meta) and not isinstance(manifest, list):
        raise ValueError('Invalid error log manifest')
    errors = read_errors(folder, manifest)
    stats = measure(folder, start, days=days)
    stats.update(thread_evidence(meta, folder / 'logs'))
    stats.update(dlc=inventory, mounted_dlc=mounted)
    stats['renderer'] = selected_renderer(debug)
    if 'worker_counts' in stats:
        # File rotation order must not change the legacy list representation.
        counts = stats['worker_counts']
        workers = [f"{counts['normal']} normal", f"{counts['below_normal']} below normal"]
    else:
        workers = re.findall(r'Spawning (\d+(?: [a-zA-Z][a-zA-Z -]*)?) worker threads', debug)
    stats.update(pid=meta['pid'], run=folder.name, year=year, month=month, mods=mods,
                 mods_sha256=meta.get('mods_sha256'), workers=workers,
                 state_sha256=state_digest(folder / 'save games/autosave.v3', checkpoint),
                 missing_functions=sum(n for line, n in errors.items() if 'Could not find data system function' in line),
                 assertions=sum(n for line, n in errors.items() if 'Assertion failed:' in line))
    if weekly and (not stats.get('renderer') or (custom and not stats['workers'])):
        raise ValueError('Missing renderer or worker evidence for weekly timing')
    stats['simulation_sha256'] = stats['state_sha256']
    if custom:
        stats.update({key: meta[key] for key in ('profile', 'start', 'end', 'days', 'checkpoint', 'save_sha256')})
    elif (year in (1902, 1908) and month == 1) or (year == 1878 and month == 10) or (year == 1920 and month == 7):
        stats['simulation_sha256'] = state_digest(folder / 'save games/autosave.v3', checkpoint, war_check=True)
    if meta['allocator']:
        records = [row.split(',') for row in (folder / 'engine.csv').read_text().splitlines()]
        saves = (folder / 'save games' / name for name in ('autosave.v3', 'autosave_1.v3'))
        stats.update(engine_proof(meta, records, text_save_bytes=[s.stat().st_size for s in saves if s.is_file()]))
    verify_config(folder, meta, stats)
    return stats, errors


def compare(base, candidate):
    left, right = (json.loads((d / 'run.json').read_text()) for d in (base, candidate))
    if conditions(left) != conditions(right):
        raise ValueError('Different benchmark commands, settings, thread policy, inputs or windows')
    # Historical baselines can omit the manifest. A bare baseline records {}.
    installed = left.get('files_verified', {})
    if not isinstance(installed, dict) or (installed and installed != right.get('files_verified')):
        raise ValueError('Installation changed between runs')
    a, before = inspect_run(base, left)
    b, after = inspect_run(candidate, right)
    if not a.get('renderer') or a['renderer'] != b.get('renderer'):
        raise ValueError('Different or unverified graphics backends')
    if a['mods'] != b['mods'] or (base / 'content_load.json').read_bytes() != (candidate / 'content_load.json').read_bytes():
        raise ValueError('Mod load differs')
    if a.get('dlc') != b.get('dlc') or a.get('mounted_dlc') != b.get('mounted_dlc'):
        raise ValueError('DLC load differs')
    if 'max_ideal_cores' in a or 'max_ideal_cores' not in b:
        raise ValueError('Expected baseline then tuned run')
    if a['mods_sha256'] != b['mods_sha256']:
        raise ValueError('Different mod contents')
    if left.get('custom_save') and not a['workers']:
        raise ValueError('Missing worker count in custom run')
    if a.get('worker_counts') != b.get('worker_counts') or a['workers'] != b['workers']:
        raise ValueError('Different worker counts')
    return dict(baseline=a, tuned=b, same_save_state=a['state_sha256'] == b['state_sha256'],
                same_simulation=a['simulation_sha256'] == b['simulation_sha256'],
                speedup=round(a['seconds']/b['seconds'], 4),
                private_pct=round(100*(b['private_mib']/a['private_mib']-1), 2),
                working_set_pct=round(100*(b['working_set_mib']/a['working_set_mib']-1), 2),
                added_errors=after-before, removed_errors=before-after)


def _parse_kv_tokens(text):
    return {k: v for k, v in re.findall(r'([A-Za-z0-9_]+)=([^\s]+)', text)}


def extract_v3perf_evidence(folder, pid=None):
    """Extract active fast paths and chain-loader status from v3perf_error.log without exposing local paths."""
    candidates = (folder / 'v3perf_error.log',
                  folder / 'logs/v3perf_error.log',
                  folder / 'V3Performance/v3perf_error.log')
    log_path = next((p for p in candidates if p.is_file()), None)
    result = dict(present=log_path is not None, session_active=False, version=None,
                  activate_via=None, env_overrides=None, chain_events=[],
                  diag_mp_modules={}, diag_invest_eval={}, attribution='vanilla')
    if log_path is None:
        return result
    data = log_path.read_text('utf8', errors='replace')
    pid_tag = f'pid={pid}' if pid is not None else None
    safe_chain_keys = ('reason', 'partner_name', 'partner_exports', 'system_fallbacks', 'win32_error')
    for block in re.split(r'(?m)^=====', data):
        lines = [line.strip() for line in block.splitlines() if line.strip()]
        if not lines:
            continue
        kv = {}
        for line in lines[1:]:
            if '=' in line and not line.startswith('['):
                key, _, val = line.partition('=')
                kv[key.strip()] = val.strip()
        if pid_tag is not None and kv.get('pid') != str(pid):
            continue
        if kv.get('stage') == 'version_chain':
            event = {}
            for key in safe_chain_keys:
                if key in kv:
                    val = kv[key]
                    if key == 'partner_name' and ('\\' in val or '/' in val):
                        val = Path(val.replace('\\', '/')).name
                    event[key] = val
            if event:
                result['chain_events'].append(event)
        if kv.get('stage') == 'runtime' and kv.get('reason') == 'session_active':
            result['session_active'] = True
            header_match = re.search(r'Runtime Session \((v[^)\s]+)\)', lines[0])
            if header_match:
                result['version'] = header_match.group(1)
            result['activate_via'] = kv.get('activate_via')
            result['env_overrides'] = kv.get('env_overrides')
        for line in lines:
            if line.startswith('[diag_mp_modules]'):
                result['diag_mp_modules'] = _parse_kv_tokens(line[len('[diag_mp_modules]'):])
            elif line.startswith('[diag_invest_eval]'):
                result['diag_invest_eval'] = _parse_kv_tokens(line[len('[diag_invest_eval]'):])
    chained = any(e.get('reason') in ('chain_ready', 'chain_loaded_no_overrides')
                  for e in result['chain_events'])
    if result['session_active']:
        result['attribution'] = 'v3perf_chained' if chained else 'v3perf_only'
    elif chained:
        result['attribution'] = 'chain_only'
    return result


def _inspect_multi_speed_run(folder, meta, start=None, days=None, checkpoint=None):
    if type(meta.get('exit_code')) is not int or meta['exit_code'] != 0:
        raise ValueError('Game did not exit cleanly')
    if (folder / 'mods-changed.txt').exists():
        raise ValueError('Mod files changed while testing')
    if start is not None and days is not None:
        run_start, run_days, run_checkpoint = start, days, checkpoint or meta.get('checkpoint')
        year, month = meta.get('year', run_start.year), meta.get('month', run_start.month)
    elif meta.get('custom_save') is True:
        run_start = dt.datetime.fromisoformat(meta['start'])
        run_days = int(meta['days'])
        run_checkpoint = meta['checkpoint']
        year, month = meta.get('year', run_start.year), meta.get('month', run_start.month)
    else:
        year = meta.get('year', 1894)
        month = meta.get('month', 1)
        run_start, run_checkpoint, _ = window(year, month)
        run_days = window_days(year, month)
    if not run_checkpoint:
        raise ValueError('Missing checkpoint date for multi-speed comparison')
    if 'save_sha256' in meta and (folder / 'save games/input.v3').is_file():
        if digest(folder / 'save games/input.v3') != meta['save_sha256']:
            raise ValueError('Input save digest mismatch')
    tick_info = tick_times_any_speed(folder, run_start, run_days)
    seconds = tick_info['times'][-1] - tick_info['times'][0]
    save_path = folder / 'save games/autosave.v3'
    state_sha = state_digest(save_path, run_checkpoint)
    war_scenario = (not meta.get('custom_save') and
                    ((year in (1902, 1908) and month == 1) or
                     (year == 1878 and month == 10) or
                     (year == 1920 and month == 7)))
    sim_sha = state_digest(save_path, run_checkpoint, war_check=True) if war_scenario else state_sha
    manifest = meta.get('error_log_sha256')
    errors = read_errors(folder, manifest) if (manifest is not None or (folder / 'logs/error.log').is_file()) else {}
    content_info = None
    if (folder / 'logs/debug.log').is_file() or (folder / 'debug-startup').is_dir():
        retained = '\n\n'.join(p.read_text('utf8', errors='replace') for p in debug_logs(folder / 'logs'))
        startup = [p.read_text('utf8', errors='replace') for p in startup_logs(folder, meta)]
        debug = '\n\n'.join([*startup, retained])
        inventory, mounted, mods = loaded_content(debug)
        content_info = dict(dlc=inventory, mounted_dlc=mounted, mods=mods,
                            renderer=selected_renderer(debug))
    ev = extract_v3perf_evidence(folder, meta.get('pid'))
    info = dict(run=folder.name,
                seconds=round(seconds, 3),
                days_per_second=round(run_days / seconds, 3),
                speeds=tick_info['speeds'],
                speed_switches=tick_info['speed_switches'],
                pause_events=tick_info['pause_events'],
                state_sha256=state_sha,
                simulation_sha256=sim_sha,
                v3perf=ev)
    return info, errors, content_info, tick_info['dates'], (run_start, run_days, run_checkpoint)


def compare_multi_speed(left_dir, right_dir, *, start=None, days=None, checkpoint=None):
    """Compare two runs with differing speeds or pauses aligned by game date and 6-hour tick."""
    left_meta, right_meta = (json.loads((d / 'run.json').read_text('utf8')) for d in (left_dir, right_dir))
    for key in ('exe_sha256', 'save_sha256', 'mods_sha256', 'settings_sha256'):
        if key in left_meta or key in right_meta:
            if left_meta.get(key) != right_meta.get(key):
                raise ValueError(f'Different {key} between multi-speed runs')
    left_info, left_err, left_content, left_dates, left_win = _inspect_multi_speed_run(
        left_dir, left_meta, start=start, days=days, checkpoint=checkpoint)
    right_info, right_err, right_content, right_dates, right_win = _inspect_multi_speed_run(
        right_dir, right_meta, start=start, days=days, checkpoint=checkpoint)
    if left_win != right_win:
        raise ValueError('Different measurement windows or checkpoints between multi-speed runs')
    if left_dates != right_dates:
        raise ValueError('Aligned game dates and ticks do not match')
    if (left_content is None) != (right_content is None):
        raise ValueError('Missing debug content evidence on one side')
    if left_content is not None:
        if left_content['mods'] != right_content['mods']:
            raise ValueError('Mod load differs')
        if (left_content['dlc'] != right_content['dlc'] or
                left_content['mounted_dlc'] != right_content['mounted_dlc']):
            raise ValueError('DLC load differs')
        if (left_content['renderer'] or right_content['renderer']) and (
                left_content['renderer'] != right_content['renderer']):
            raise ValueError('Different or unverified graphics backends')
    from collections import Counter
    before, after = Counter(left_err), Counter(right_err)
    same_paths = (left_info['v3perf']['session_active'] == right_info['v3perf']['session_active'] and
                  left_info['v3perf']['diag_mp_modules'] == right_info['v3perf']['diag_mp_modules'] and
                  left_info['v3perf']['diag_invest_eval'] == right_info['v3perf']['diag_invest_eval'] and
                  left_info['v3perf']['chain_events'] == right_info['v3perf']['chain_events'])
    run_start, run_days, run_checkpoint = left_win
    return dict(mode='multi_speed',
                start=run_start.date().isoformat(),
                days=run_days,
                checkpoint=run_checkpoint,
                aligned_ticks=len(left_dates),
                ticks_aligned=True,
                left=left_info,
                right=right_info,
                same_save_state=left_info['state_sha256'] == right_info['state_sha256'],
                same_simulation=left_info['simulation_sha256'] == right_info['simulation_sha256'],
                same_fast_paths=same_paths,
                added_errors=after - before,
                removed_errors=before - after,
                attribution=f"{left_info['v3perf']['attribution']}_vs_{right_info['v3perf']['attribution']}")


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('tuned', type=Path)
    parser.add_argument('--multi-speed', action='store_true',
                        help='Compare runs with different speeds/pauses aligned by game date and tick')
    args = parser.parse_args()
    try:
        result = compare_multi_speed(args.base, args.tuned) if args.multi_speed else compare(args.base, args.tuned)
    except (OSError, ValueError, KeyError, IndexError, TypeError) as exc:
        parser.exit(1, f'Cannot compare benchmark runs: {exc}\n')
    print(json.dumps(result, indent=2))
    if not result['same_simulation'] or result['added_errors'] or result['removed_errors']:
        raise SystemExit(1)
