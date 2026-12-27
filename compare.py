"""Compare two completed Victoria 3 runs, including the actual mod load and binding errors."""

import argparse
from collections import Counter
import json
from pathlib import Path
import re

from benchmark import IW1920_MOD_NAME, VC1878_MOD_NAME, fixture_save, measure, state_digest, window, window_days
from v3 import ALLOCATOR, COMMAND_ID_MODE, EXE_HASH, TASK_MODE, digest


def conditions(meta):
    args = meta['command'][1:]
    if sum(arg.startswith('-userdir=') for arg in args) != 1 or '-nographics' in args:
        raise ValueError('Expected an isolated, rendered game')
    return [arg for arg in args if not arg.startswith('-userdir=')], meta.get('settings_sha256')


def _command_fields(values):
    if not all(re.fullmatch('[0-9]{1,20}', v) for v in values):
        raise ValueError('Invalid command ID field')
    fields = tuple(map(int, values))
    if any(v >= 1 << 64 for v in fields):
        raise ValueError('Invalid command ID field')
    return fields


def command_id_counters(records):
    # The four counters are sampled independently, so compare each only to itself.
    previous = (0, 0, 0, 0)
    for row in records:
        counters = _command_fields(row[75:79])
        if any(old > new for old, new in zip(previous, counters, strict=True)):
            raise ValueError('Invalid command ID counters')
        previous = counters
    fast, fallback, items, duplicates = previous
    return dict(command_id_fast_calls=fast, command_id_fallback_calls=fallback,
                command_id_indexed_items=items, command_id_duplicates=duplicates)


def command_id_audit(records, counters):
    if len(records) < 2:
        raise ValueError('Command ID audit requires two final samples')
    # Hash values are order-sensitive and can decrease. Only counts are monotonic.
    previous = None
    for row in records:
        current = _command_fields(row[-6:])
        if current[5] or current[2] > current[1] or (previous and any(current[i] < previous[i] for i in range(3))):
            raise ValueError('Rejected or inconsistent command ID audit')
        stable = current == previous
        previous = current
    calls, inputs, outputs, shape_hash, output_hash, rejected = current
    if not stable or not (calls and inputs and outputs):
        raise ValueError('Missing or unsettled command ID audit')
    if 'command_id_fast_calls' in counters:
        fast = counters['command_id_fast_calls']
        if (not fast or fast + counters['command_id_fallback_calls'] != calls or
                not 0 < counters['command_id_indexed_items'] <= outputs):
            raise ValueError('Command ID audit does not cover the indexed path')
    return dict(calls=calls, inputs=inputs, outputs=outputs, shape_hash=shape_hash,
                output_hash=output_hash, rejected=rejected)


def engine_proof(meta, records):
    mode = meta.get('task_mode', 0)
    if not records or int(records[0][0]) != meta['pid']:
        raise ValueError('Missing engine evidence or PID mismatch')
    retired_bits = ((1 << 47) | (1 << 48) | (1 << 51) | (1 << 56) |
                    (1 << 57) | (1 << 59))
    audit = meta.get('command_id_audit', False)
    if type(audit) is not bool or (audit and mode not in (TASK_MODE, COMMAND_ID_MODE)):
        raise ValueError('Unexpected command ID audit mode')
    if audit:
        valid_sizes = (85,) if mode == COMMAND_ID_MODE else (81,)
    elif not mode:
        valid_sizes = (8,)
    elif mode >> 63:
        if mode != COMMAND_ID_MODE:
            raise ValueError('Unexpected command ID experiment mode')
        valid_sizes = (79,)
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
    out = dict(max_ideal_cores=max(int(r[3]) for r in records),
               image_base=records[0][2], memory_readback=last[4:8])
    if not out['max_ideal_cores'] or out['memory_readback'] != ['1', '0', '10', '100']:
        raise ValueError('Failed to verify active scheduler or allocator options')
    if mode:
        files = meta.get('files_verified', {})
        expected = {'version.dll'} | {str(Path('V3Performance') / name) for name in (
            'V3Performance.dll', 'V3TaskQueue.dll', 'V3Scheduler.dll', 'V3Memory.dll',
            'Play.exe')}
        legacy = expected | {str(Path('V3Performance/MinHook-LICENSE.txt'))}
        if (set(files) not in (expected, legacy) or not all(re.fullmatch('[a-f0-9]{64}', h) for h in files.values())
                or files[str(Path('V3Performance/V3TaskQueue.dll'))] != meta.get('queue_sha256')):
            raise ValueError('Incomplete or inconsistent installed module hashes')
        if any(int(r[8]) != mode for r in records):
            raise ValueError('Unexpected scheduler mode')
        if mode == COMMAND_ID_MODE:
            out.update(command_id_counters(records))
        if audit:
            out['command_id_audit'] = command_id_audit(records, out)
        if audit or mode == COMMAND_ID_MODE:
            last = last[:75]  # Apply all checks for the existing compact layout.
        out.update(task_mode=mode, waits=int(last[12]), pause_cap=int(last[13]),
                   migration_skipped=int(last[20]), copied_tables=int(last[21]))
        if mode & (4 | 16384) and (out['waits'] <= 0 or out['pause_cap'] not in (32, 64, 128, 256, 512)):
            raise ValueError('Task wait path not verified')
        if mode & (256 | 2048):
            if mode & (1 << 47):
                if not 0 <= out['migration_skipped'] <= int(last[19]):
                    raise ValueError('Migration copy path not verified')
            elif not 0 < out['migration_skipped'] <= int(last[19]):
                raise ValueError('Migration copy path not verified')
        if (mode & 2048) and not (mode & ((1 << 45) | (1 << 47))) and out['copied_tables'] <= 0:
            raise ValueError('Native table layout reuse not verified')
        if mode & 2097152 and not mode & 3:
            count, old, new = map(int, last[9:12])
            if not ((count == old == new == 0) or (count > 0 and old > new > 0)):
                raise ValueError('Invalid ZIP buffer counters')
            if count and '-debug_mode' in meta.get('command', []):
                raise ValueError('Unexpected buffer change on a text save')
            out.update(save_compactions=count, buffer_bytes_avoided=old-new)
        if mode & 32768:
            out['modifier_changes'] = int(last[24])
            if out['modifier_changes'] <= 0:
                raise ValueError('Modifier range adjustment not verified')
        if mode & 268435456:
            out.update(price_passes=int(last[25]), price_changes=int(last[26]))
            if not 0 < out['price_changes'] <= out['price_passes']:
                raise ValueError('State pricing range adjustment not verified')
        if mode & 2147483648:
            out['market_changes'] = int(last[27])
            if meta.get('year', 1894) != 1878 and out['market_changes'] <= 0:
                raise ValueError('Market range adjustment not verified')
        if len(last) >= 38:
            out.update(frames_paced=int(last[32]), frames_rendered=int(last[33]),
                       wake_hits=int(last[34]), labels_avoided=int(last[35]),
                       construction_changes=int(last[36]), diplo_fast_hits=int(last[37]))
            if mode & (1 << 32) and (out['frames_paced'] <= 0 or out['frames_rendered'] <= 0 or out['wake_hits'] <= 0):
                raise ValueError('Smart pacing or session wakeup not verified')
            if mode & (1 << 33) and out['labels_avoided'] <= 0:
                raise ValueError('Short label allocation avoidance not verified')
            if mode & (1 << 34) and meta.get('year', 1894) != 1878 and out['construction_changes'] <= 0:
                raise ValueError('Construction range adjustment not verified')
            if mode & (1 << 35) and out['diplo_fast_hits'] <= 0:
                raise ValueError('Diplomacy fast path not verified')
        if len(last) >= 44:
            out.update(yield_fast_skips=int(last[38]), naval_opt_skips=int(last[39]),
                       map430_opt_skips=int(last[40]), marker_diff_hits=int(last[41]),
                       gui_cache_hits=int(last[42]), gui_cache_misses=int(last[43]))
            if mode & (1 << 38) and out['yield_fast_skips'] <= 0:
                raise ValueError('Yield fast-skip path not verified')
            if mode & (1 << 40) and (out['naval_opt_skips'] + out['map430_opt_skips']) <= 0:
                raise ValueError('Map diorama optimization not verified')
            if mode & (1 << 41) and meta.get('year', 1894) not in (1878, 1920) and out['marker_diff_hits'] <= 0:
                raise ValueError('Marker diff fast path not verified')
        if len(last) >= 47:
            out.update(astar_fast_hits=int(last[44]), astar_fallbacks=int(last[45]),
                       qual_fast_hits=int(last[46]))
            if mode & (1 << 43) and out['astar_fast_hits'] <= 0:
                raise ValueError('A* fast path not verified')
            if mode & (1 << 44) and out['qual_fast_hits'] <= 0:
                raise ValueError('Pop qualification fast path not verified')
        if len(last) >= 48:
            out['direct_lookups'] = int(last[47])
            if (mode & (1 << 45)) and not (mode & (1 << 47)) and out['direct_lookups'] <= 0:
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
            if mode & (1 << 49) and (out['trade_treaty_hits'] + out['trade_cap_hits']) <= 0:
                raise ValueError('State trades fast path not verified')
            if mode & (1 << 50) and (out['mc_states'] + out['mc_ef070']) <= 0:
                raise ValueError('Migration commit fast path not verified')
            if mode & (1 << 53) and (out['gui_upd_skips'] + out['gui_upd_runs']) <= 0:
                raise ValueError('GUI update skip path not verified')
            if mode & (1 << 54) and (out['cnpm_calls'] < 0 or (out['cnpm_calls'] > 0 and out['cnpm_pops'] <= 0)):
                raise ValueError('CNPM fast path not verified')
            if mode & (1 << 55) and (out['mkt_delta_10434d0_hits'] + out['mkt_delta_c89450_hits']) <= 0:
                raise ValueError('Market delta fast path not verified')
            if mode & (1 << 58) and (out['sup_astar_hits'] + out['sup_sr_hits'] + out['sup_sr_misses']) <= 0:
                raise ValueError('Supply A* fast path not verified')
            if mode & (1 << 60) and (out['pop_ig_hits'] + out['pop_ig_fb'] +
                                     out['pop_mov_hits'] + out['pop_mov_fb']) <= 0:
                raise ValueError('Pop set fast path not verified')
            if len(last) == 75:
                out.update(qev_o1_hits=int(last[70]), qev_owner_scans=int(last[71]),
                           qev_dda_memo_hits=int(last[72]), qev_1867_hits=int(last[73]),
                           qev_valid_flips=int(last[74]))
                if mode & (1 << 61) and (out['qev_o1_hits'] + out['qev_owner_scans'] +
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


def inspect_run(folder):
    meta = json.loads((folder / 'run.json').read_text())
    if meta.get('exit_code', 0) != 0:
        raise ValueError('Game did not exit cleanly')
    if (folder / 'mods-changed.txt').exists():
        raise ValueError('Mod files changed while testing')
    year = meta.get('year', 1894)
    month = meta.get('month', 1)
    _, expected = fixture_save(year, month)
    start, checkpoint, until = window(year, month)
    if (meta['exe_sha256'] != EXE_HASH or meta['save_sha256'] != expected or
            digest(folder / 'save games/input.v3') != expected or
            f'-run_until={until}' not in meta['command']):
        raise ValueError('Unexpected game build or input')
    debug = '\n'.join(p.read_text('utf8', errors='replace') for p in (folder / 'logs').glob('debug*.log'))
    if year == 1878:
        mods = re.findall(r'^(' + re.escape(VC1878_MOD_NAME) + r')\|(.+)$', debug, re.M)
        if [m[0] for m in mods] != [VC1878_MOD_NAME]:
            raise ValueError('Required Victorian Century mod missing or unexpected')
    elif year == 1920:
        mods = re.findall(r'^(' + re.escape(IW1920_MOD_NAME) + r')\|(.+)$', debug, re.M)
        if [m[0] for m in mods] != [IW1920_MOD_NAME]:
            raise ValueError('Required Industry & Wealth mod missing or unexpected')
    else:
        mods = re.findall(r'^(Naval Treaty Expanded|Iron & Steam: Naval Overhaul)\|(.+)$', debug, re.M)
        if [m[0] for m in mods] != ['Naval Treaty Expanded', 'Iron & Steam: Naval Overhaul']:
            raise ValueError('Required naval mods missing or loaded out of order')
    if 'Quit: Quit from inside game' not in debug:
        raise ValueError('Incomplete run')
    errors = Counter()
    for file in (folder / 'logs').glob('error*.log'):
        for line in file.read_text('utf8', errors='replace').splitlines():
            errors[re.sub(r'^\[\d+:\d+:\d+\]', '', line)] += 1
    stats = measure(folder, start, days=window_days(year, month))
    if 'gfx_vk_master_context.cpp' in debug and 'Selected device:' in debug:
        stats['renderer'] = 'Vulkan'
    elif 'gfx_dx11_master_context.cpp' in debug and 'Selected adapter:' in debug:
        stats['renderer'] = 'DX11'
    stats.update(pid=meta['pid'], run=folder.name, year=year, month=month, mods=mods,
                 mods_sha256=meta.get('mods_sha256'),
                 workers=re.findall(r'Spawning (\d+ [a-z ]+) worker threads', debug),
                 state_sha256=state_digest(folder / 'save games/autosave.v3', checkpoint),
                 missing_functions=sum(n for line, n in errors.items() if 'Could not find data system function' in line),
                 assertions=sum(n for line, n in errors.items() if 'Assertion failed:' in line))
    stats['simulation_sha256'] = stats['state_sha256']
    if (year in (1902, 1908) and month == 1) or (year == 1878 and month == 10) or (year == 1920 and month == 7):
        stats['simulation_sha256'] = state_digest(folder / 'save games/autosave.v3', checkpoint, war_check=True)
    if meta.get('command_id_audit') and not meta['allocator']:
        raise ValueError('Command ID audit requires a tuned run')
    if meta['allocator']:
        records = [row.split(',') for row in (folder / 'engine.csv').read_text().splitlines()]
        stats.update(engine_proof(meta, records))
    return stats, errors


def compare(base, candidate, *, command_id_index=False):
    left, right = (json.loads((d / 'run.json').read_text()) for d in (base, candidate))
    if command_id_index or right.get('task_mode') == COMMAND_ID_MODE:
        if any(type(m.get('exit_code')) is not int or m['exit_code'] != 0 for m in (left, right)):
            raise ValueError('Both runs must have a verified clean exit')
    audit = left.get('command_id_audit', False)
    if (type(audit) is not bool or audit is not right.get('command_id_audit', False)
            or (audit and not command_id_index)):
        raise ValueError('Command ID audit requires a default/index audit pair')
    if conditions(left) != conditions(right):
        raise ValueError('Different benchmark commands or settings')
    a, before = inspect_run(base)
    b, after = inspect_run(candidate)
    if not a.get('renderer') or a['renderer'] != b.get('renderer'):
        raise ValueError('Different or unverified graphics backends')
    if a['mods'] != b['mods'] or (base / 'content_load.json').read_bytes() != (candidate / 'content_load.json').read_bytes():
        raise ValueError('Mod load differs')
    if command_id_index:
        # task_mode comes from engine_proof after verifying every CSV row.
        if (a.get('task_mode'), b.get('task_mode')) != (TASK_MODE, COMMAND_ID_MODE):
            raise ValueError('Expected default tuned run then command ID experiment')
        if min(a['max_ideal_cores'], b['max_ideal_cores']) <= 0:
            raise ValueError('Expected an active scheduler in both runs')
        if left['allocator'] != ALLOCATOR or right['allocator'] != ALLOCATOR:
            raise ValueError('Expected the standard allocator options in both runs')
        if left['files_verified'] != right['files_verified'] or left['save_sha256'] != right['save_sha256']:
            raise ValueError('Different installed modules or input save')
    elif 'max_ideal_cores' in a or 'max_ideal_cores' not in b:
        raise ValueError('Expected baseline then tuned run')
    if a['mods_sha256'] != b['mods_sha256']:
        raise ValueError('Different mod contents')
    if a['workers'] != b['workers']:
        raise ValueError('Different worker counts')
    result = dict(baseline=a, tuned=b, same_save_state=a['state_sha256'] == b['state_sha256'],
                  same_simulation=a['simulation_sha256'] == b['simulation_sha256'],
                  added_errors=after-before, removed_errors=before-after)
    if audit:
        result.update(diagnostic_only=True, same_command_id_audit=a['command_id_audit'] == b['command_id_audit'])
    else:
        result.update(speedup=round(a['seconds']/b['seconds'], 4),
                      private_pct=round(100*(b['private_mib']/a['private_mib']-1), 2),
                      working_set_pct=round(100*(b['working_set_mib']/a['working_set_mib']-1), 2))
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('tuned', type=Path)
    parser.add_argument('--command-id-index', action='store_true', help='依次比较默认 tuned 与 0x604D 去重实验')
    args = parser.parse_args(argv)
    result = compare(args.base, args.tuned, command_id_index=args.command_id_index)
    print(json.dumps(result, indent=2))
    if (not result['same_simulation'] or result['added_errors'] or result['removed_errors']
            or result.get('same_command_id_audit') is False):
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
