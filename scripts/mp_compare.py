"""Compare a host and a client userdir offline. Observations do not certify OOS safety.
For infra_parallel, shared_updates=false means no shared update was observed in that process.
Even two positive totals cannot establish shared updates at matching logic hours."""
import argparse
import csv
from datetime import datetime, timedelta
import json
from pathlib import Path
import re

if __package__:
    from . import formation_compare
    from .benchmark_package import LEGACY_DLLS, RUNTIME
    from .benchmark_threads import expected_workers
else:
    import formation_compare
    from benchmark_package import LEGACY_DLLS, RUNTIME
    from benchmark_threads import expected_workers

COUNTERS = {13: 'waits', 34: 'frames', 39: 'yield_skips', 49: 'trade_treaty_hits', 50: 'trade_cap_hits'}
COUNTERS.update(enumerate(('mc_states', 'mc_fallbacks', 'mc_moves', 'mc_ef070', 'gui_upd_skips', 'gui_upd_runs',
                           'cnpm_calls', 'cnpm_pops', 'market_hits', 'market_fb', 'market_alt_hits', 'market_alt_fb',
                           'supply_hits', 'supply_fb', 'supply_sr_hits', 'supply_sr_misses',
                           'pop_ig_hits', 'pop_ig_fb', 'pop_mov_hits', 'pop_mov_fb',
                           'queue_o1_hits', 'queue_owner_scans', 'queue_memo', 'queue_1867_hits', 'queue_flips'), 51))


def read(p):
    return p.read_text('utf-8-sig', errors='replace') if p.is_file() else ''


def fields(s):
    return dict(re.findall(r'(?:^|\s)(\w+)=([-+.\w/,=]+)', s))


def number(s, default=None):
    return int(s) if str(s).isdecimal() else default


def stamp(s):
    if re.fullmatch(r'\d{1,4}(?:\.\d{1,2}){2,3}', s or ''):
        try:
            d = datetime(*map(int, s.split('.')))
            return None if (d.month, d.day) == (2, 29) else d
        except ValueError:
            pass
    return None


def next_tick(d):
    # Same 365-day simulation calendar as benchmark.measure. Wall clocks keep real UTC.
    d += timedelta(hours=6)
    return d + timedelta(days=1) if (d.month, d.day) == (2, 29) else d


def game_hour(d):
    # Use a non-leap reference year. 1878.10.7.6 is logical hour 60257982.
    days = (d.year + 5000) * 365 + (d.replace(year=1) - datetime.min).days
    return days * 24 + d.hour


def timeline(folder, meta, role, info):
    raw = read(folder / 'logs/dedicated_server.log')
    oos = r'OOS Detected|Out of sync|不同步|Finished Writing OOS'
    info['native_dump_finished'] = bool(re.search('Finished Writing OOS', raw, re.I))
    info['native_oos'] = bool(re.search(oos, raw, re.I))
    info['oos'] = True if info['native_oos'] else None
    info['disconnect'] = bool(re.search('Removing Human|disconnected|已断开', raw, re.I))
    if role == 'host':
        before = raw.partition('Processing Tick:')[0]
        if (re.findall(r'Number of required players: (\d+)', before) != ['2'] or
                re.findall(r'Start delay \(s\): (\d+)', before) != [str(meta.get('delay', 120))] or
                not re.search('Hosting Game.*(?:已加入游戏|joined the game).*Starting auto run', before, re.I | re.S)):
            info['issues'].append('unverified_host_start')
    samples = folder / 'tick_samples.csv'
    legacy = not samples.exists()
    rows = csv.DictReader(read(folder / 'measure/events.csv' if legacy else samples).splitlines())
    samples = [r for r in rows if not legacy or r.get('kind') == 'tick']
    times, ticks, stop, paused = {}, [], False, False
    for line in raw.splitlines():
        if re.search(oos + '|Removing Human|disconnected|已断开', line, re.I):
            stop = True
        if m := re.search(r'Paused: (true|false)', line):
            paused = m[1] == 'true'
        if not stop and 'Processing Tick:' in line:
            d = stamp(line.partition('Processing Tick:')[2].strip())
            if paused:
                info['issues'].append('tick_while_paused')
            if d is None or d.hour % 6 or (ticks and d != next_tick(ticks[-1])):
                info['issues'].append('noncontiguous_ticks')
                break
            ticks.append(d)
    if not ticks:
        info['issues'].append('missing_ticks')
    elif 'noncontiguous_ticks' not in info['issues'] and (
            len(samples) == len(ticks) or stop and len(samples) > len(ticks)):
        # Legacy CSVs used either fixed game hours or Gregorian offsets. Never mix them within one run.
        fixed = gregorian = True
        try:
            for i, (d, row) in enumerate(zip(ticks, samples)):
                if legacy:
                    delta = int(row['value']) - int(samples[0]['value'])
                    fixed &= delta == 6 * i
                    gregorian &= delta == (d - ticks[0]) // timedelta(hours=1)
                    if not (fixed or gregorian):
                        raise ValueError('inconsistent legacy tick offset')
                elif stamp(row['date']) != d:
                    raise ValueError('tick date mismatch')
                times[d] = tuple(int(row[k]) for k in ('perf_ns', 'boot_ms', 'utc_ns'))
        except (KeyError, TypeError, ValueError):
            times.clear()
    if times and any(times[b][0] < times[a][0] for a, b in zip(ticks, ticks[1:])):
        times.clear()
    if not times:
        info['issues'].append('missing_tick_times')
    info['ticks'] = len(ticks)
    return ticks if times else [], times


PAIRED_UNLOCK_MODE = (1 << 32) | (7 << 61)
FULL_UNLOCK_MODE = 17651365469197731844  # v3.TASK_MODE | (1 << 32) | (3 << 62)


def unlock_evidence(parts, meta, active):
    mask = meta.get('mp_unlock')
    if 'mp_unlock' not in meta and not any('[diag_mp_unlock]' in s for s in parts):
        return 'legacy'
    if type(mask) is not int or mask not in (0, 32, 64, 96):
        return 'unknown'
    if not meta['mode']:
        return 0 if not mask and not parts and active == 'disabled' else 'unknown'
    if mask == 96 and meta['mode'] not in (PAIRED_UNLOCK_MODE, FULL_UNLOCK_MODE):
        return 'unknown'
    need = (3 << 62) if mask == 64 else ((1 << 61) | (1 << 62))
    if active != 'active' or (mask and meta['mode'] & need != need):
        return 'unknown'
    expected = f'[diag_mp_unlock] mask={mask:#x} ship_hook={int(mask in (32, 96))}'
    terminal = False
    for s in parts:
        lines = [line.strip() for line in s.splitlines() if line.startswith('[diag_mp_unlock]')]
        if lines and lines != [expected]:
            return 'unknown'
        # Earlier in-flight snapshots may predate the field. Require final evidence for new runs.
        if 'reason=session_exit\n' in s:
            terminal = bool(lines)
    return mask if terminal else 'unknown'


def region_counters(parts, mode, role):
    # A previous build ordered individual insertions. Its seven fields have different semantics.
    if (not parts or 'reason=session_exit\n' not in parts[-1] or
            any(sum(f'reason={reason}\n' in s for s in parts) != 1 for reason in ('session_active', 'session_exit'))):
        return 'unknown'
    lines = parts[-1].splitlines()
    role = 2 if role == 'host' else 1
    runtime = rf"\[diag_runtime\] hooks_mask=0xfff active_mode={mode} mp_role=[0{role}] max_mp={role}\b"
    for tag in ('[diag_runtime]', '[diag_formation]', '[diag_region_order]'):
        if sum(line.startswith(tag) for line in lines) != 1:
            return 'unknown'
    if not any(re.match(runtime, line) for line in lines):
        return 'unknown'
    if not any(line.startswith('[diag_formation] enabled=1 ') for line in lines):
        return 'unknown'
    order = next(line for line in lines if line.startswith('[diag_region_order]'))
    keys = ('enabled', 'added', 'moved', 'rejected', 'unowned', 'saved', 'failed')
    if ' ticks=' in order:
        keys += ('ticks', 'batches', 'blocked', 'busy')
    pattern = r'\[diag_region_order\] ' + ' '.join(k + r'=([0-9]{1,10})' for k in keys)
    if not (match := re.fullmatch(pattern, order)):
        return 'unknown'
    counters = dict(zip(keys, map(int, match.groups())))
    return counters if max(counters.values()) < 1 << 32 else 'unknown'


def region_order(parts, meta, role, info):
    requested = meta.get('region_order', 0)
    archived = meta.get('region_order_observed')
    if type(requested) is int and not requested and archived is None and not any(
            '[diag_region_order]' in s for s in parts):
        return 'disabled'
    c = info['region_order_observed'] = region_counters(parts, meta['mode'], role)
    if (type(requested) is not int or requested != 1 or not meta.get('formation_trace') or
            not meta['mode'] & (1 << 62) or info['activation'] != 'active' or
            c == 'unknown' or archived not in (None, 'unknown', c)):
        return 'unknown'
    if 'ticks' not in c:
        return 'legacy'
    # One row per item, at least one immovable first item per successful batch.
    if (c['enabled'] != 1 or any(c[k] for k in ('rejected', 'unowned', 'failed', 'blocked', 'busy')) or
            not 0 < c['batches'] <= c['ticks'] or not c['batches'] <= c['added'] <= 256 * c['batches'] or
            c['moved'] > c['added'] - c['batches'] or not c['added'] == c['saved'] <= 4096 or
            not re.search(r'(?m)^\[diag_formation\] enabled=1 seen=([1-9]\d*) saved=\1 skipped=0 failed=0$', parts[-1])):
        return 'incomplete'
    return 'batch'


def valid_pop_trace(spec, *, witness=False):
    prefix = r'[0-9]{1,10},' * (2 if witness else 1)
    if not isinstance(spec, str) or not re.fullmatch(prefix + r'[0-9]{1,4}(?:,[0-9]{1,4},[0-9]{1,4})?', spec):
        return False
    first, *blocks = map(int,spec.split(','))
    if witness:
        second = blocks.pop(0)
        if second%6 or not first+72 < second <= 0x7fffffff-72:
            return False
    return 0 < first <= 0xffffffff and not first%6 and blocks == sorted(set(blocks)) and blocks[-1] < 4096


def valid_witness(spec):
    return valid_pop_trace(spec,witness=True)


def profile_totals(parts, expected, info):
    # Optional cumulative counters can be incomplete before the first full check.
    lines = parts[-1].splitlines() if parts and 'reason=session_exit\n' in parts[-1] else []
    if any('\ntask_cpu=' in s for s in parts):
        cpu = [s for s in lines if s.startswith('task_cpu=')]
        timing = (r'task_cpu=(5c762b0|5c76310) phase=42 n=[1-9][0-9]* wall_ms=[0-9]+\.[0-9]+ '
                  r'owner_ms=[0-9]+\.[0-9]+ process_ms=[0-9]+\.[0-9]+ lost=0')
        rows = {m[1]: fields(s) for s in cpu if (m := re.fullmatch(timing, s))}
        phase = next((p for p in info.get('week_totals', []) if p['phase'] == '42'), None)
        if len(cpu) != 2 or len(rows) != 2 or not phase or not any(
                t['tasks_phase'] == '42' for t in info.get('tasks', [])):
            info['issues'].append('unverified_task_cpu')
        elif any(r['n'] != phase['n'] for r in rows.values()):
            info['issues'].append('task_cpu_count_mismatch')
        else:
            info['task_cpu'] = rows
    if any('\n[diag_check_time]' in s for s in parts):
        checks = [s for s in lines if s.startswith('[diag_check_time]')]
        fmt = (rf'\[diag_check_time\] role={expected} gen=[1-9][0-9]* '
               r'n6=[1-9][0-9]* check6_ms=[0-9]+\.[0-9]+ write6_ms=[0-9]+\.[0-9]+ '
               r'n54=[1-9][0-9]* check54_ms=[0-9]+\.[0-9]+ write54_ms=[0-9]+\.[0-9]+ overlap=0 lost=0')
        if len(checks) == 1 and re.fullmatch(fmt, checks[0]):
            info['check_time'] = fields(checks[0])
        else:
            info['issues'].append('unverified_check_time')


def diagnostics(parts, meta, role, info):
    issues = info['issues']
    if not meta['mode']:
        if parts:
            issues.append('unexpected_activation')
        return []
    if sum('reason=session_active\n' in s for s in parts) != 1:
        issues.append('missing_or_reused_session')
    if not parts or 'reason=session_exit\n' not in parts[-1]:
        issues.append('no_session_exit')
    role_samples, slow, slow_counts = [], {}, {}
    first_diffs, categories, generations = set(), set(), set()
    expected = '2' if role == 'host' else '1'
    for s in parts:
        if 'reason=session_exit\n' not in s and 'reason=mp_snapshot\n' not in s:
            continue
        lines = s.splitlines()
        diag = {line.split()[0]: fields(line) for line in lines if line.startswith('[diag_')}
        runtime = diag.get('[diag_runtime]', {})
        mp = diag.get('[diag_mp]', {})
        check = diag.get('[diag_check_time]', {})
        if check.get('role') == expected and number(check.get('gen')):
            generations.add(int(check['gen']))
        if runtime.get('active_mode') != str(meta['mode']) or runtime.get('hooks_mask') != '0xfff':
            issues.append('bad_runtime')
        if 'reason=session_exit\n' in s and runtime.get('max_mp') != expected:
            issues.append('wrong_role')
        errors = diag.get('[diag_error]', {})
        if (mp.get('snapshot_ok') != '1' or errors.get('oos_detail_lost') != '0'
                or not re.match('[01]/', mp.get('oos', ''))
                or any(number(mp.get(k)) is None for k in ('mis', 'inv_cmd_oos', 'discon'))):
            issues.append('missing_oos_details')
        if meta['mode'] & (1 << 63):
            join = diag.get('[diag_join]', {})
            if not number(join.get('gen')) or any(join.get(k) != '0' for k in ('oversized', 'bad_gen')):
                issues.append('join_fault')
            info['join'] = join
        info['error'] = errors
        if mp.get('oos', '').startswith('1/') or any(number(mp.get(k)) for k in ('mis', 'inv_cmd_oos')):
            info['oos'] = True
        if number(mp.get('discon')):
            info['disconnect'] = True
        if runtime.get('mp_role') == expected:
            if t := re.search(r'(?m)^timestamp_utc=([\dT:-]+)Z$', s):
                role_samples.append(datetime.fromisoformat(t[1] + '+00:00').timestamp())
        elif role_samples and 'reason=session_exit\n' not in s:
            issues.append('role_changed')
            role_samples.clear()
        if role == 'client':
            sync = diag.get('[diag_sync]', {})
            checks, equal = (number(sync.get(k)) for k in ('checks', 'equal'))
            info['sync'] = {k: number(sync.get(k)) for k in (
                'checks', 'equal', 'skipped', 'lost', 'first_tick', 'last_tick', 'first_hour', 'last_hour')}
            if checks is not None and equal is not None and checks != equal:
                info['oos'] = True
                tick = number(sync.get('first_diff_tick'))
                first_diffs.add((tick, number(sync.get('first_diff_hour'))))
                # diag_mp reports the latest mismatch, diag_sync retains the first across resyncs.
                if (tick is not None and number(mp.get('sync')) == tick and mp.get('dump') == '1'
                        and checks - equal == 1 and mp.get('snapshot_ok') == '1' and sync.get('lost') == '0'
                        and errors.get('oos_detail_lost') == '0' and mp.get('oos', '').startswith('1/')):
                    detail = [line for line in lines if line.startswith('oos_diff:')]
                    if len(detail) == 1 and re.fullmatch(r'oos_diff:(?: \[\d+:\w+\]){1,96}', detail[0]):
                        pairs = tuple(re.findall(r'\[(\d+):(\w+)\]', detail[0]))
                        if len(dict(pairs)) == len(pairs) == number(mp.get('mis')):
                            categories.add(pairs)
            if sync.get('skipped') != '0' or sync.get('lost') != '0':
                issues.append('missing_sync_samples')
        if '[diag_slow]' in diag:
            slow_counts = diag['[diag_slow]']
        for line in lines:
            if line.startswith('tasks_slow='):
                row = fields(line)
                if seq := number(row.get('tasks_slow')):
                    slow[seq] = row
        if '[diag_freeze_peak]' in diag:
            info['freeze_peak'] = diag['[diag_freeze_peak]']
        phases = [fields(l) for l in lines if l.startswith('phase=')]
        tasks = [fields(l) for l in lines if l.startswith('tasks_phase=')]
        week = diag.get('[diag_week]', {})
        if (phases or tasks or 'week_totals' in info or week.get('unavailable') == '1' or
                week.get('lost', '0') != '0'):
            # These snapshots are cumulative. Never substitute an older report for a missing final one.
            info.pop('week_totals', None)
            info.pop('tasks', None)
            phase_ids = {p.get('phase') for p in phases}
            task_ids = {t.get('tasks_phase') for t in tasks}
            headers = [l for l in lines if l.startswith('[diag_week]')]
            # Older builds only sampled host phases and did not write a role.
            if (not phases or week.get('role', '2') != expected or week.get('lost') != '0' or
                    week.get('unavailable') == '1' or len(headers) != 1 or headers[0].count(' role=') > 1 or
                    len(phase_ids) != len(phases) or any(number(i, 168) >= 168 for i in phase_ids) or
                    len(task_ids) != len(tasks) or not task_ids <= phase_ids or
                    any(not number(t.get('n')) for t in phases + tasks) or
                    any(t.get('lost') != '0' for t in tasks)):
                issues.append('unverified_week')
            else:
                info['week_totals'], info['tasks'] = phases, tasks
    profile_totals(parts, expected, info)
    info['slow'] = [slow[k] for k in sorted(slow)]
    if len(generations) == 1:
        info['tick_generation'] = generations.pop()
    count = number(slow_counts.get('count'))
    lost = number(slow_counts.get('lost'))
    info['slow_summary'] = dict(count=count, lost=lost, missing=count - len(slow) if count is not None else None)
    if slow:
        info['slow_summary']['peak_seq'] = max(slow, key=lambda k: float(slow[k].get('wall_ms', 0)))
    if count is not None and (lost != 0 or count != len(slow) or any(
            r.get('lost') != '0' or not number(r.get('n')) or r.get('role') != expected for r in slow.values())):
        issues.append('incomplete_slow_tasks')
    if role == 'client':
        if len(first_diffs) == 1:
            tick, hour = first_diffs.pop()
            info['first_diff'] = dict(tick=tick, hour=hour)
            if len(categories) == 1:
                info['first_diff']['categories'] = dict(categories.pop())
            elif categories:
                issues.append('inconsistent_first_diff_categories')
        elif first_diffs:
            issues.append('inconsistent_first_diff')
        sync = info.get('sync', {})
        if not sync.get('checks') or sync['checks'] != sync.get('equal'):
            issues.append('no_clean_client_checks')
    if len(role_samples) < 2:
        issues.append('insufficient_role_snapshots')
    return role_samples


def activation(folder, meta, info, times, rows):
    issues = info['issues']
    if meta['mode']:
        invalid = {'missing_or_reused_session', 'bad_runtime', 'no_session_exit', 'wrong_role'}
        return 'active' if rows and not invalid.intersection(issues) else 'unknown'
    valid = []
    for line in read(folder / 'events.jsonl').splitlines():
        event = json.loads(line)
        if event.get('kind') != 'proxy_observation':
            continue
        v = event.get('value') or {}
        if any(v.get(k) for k in ('core', 'token', 'trace')):
            issues.append('unexpected_activation')
        if v.get('proxy') is True and v.get('exe') is True and all(v.get(k) is False for k in ('core', 'token', 'trace')):
            valid.append(event['utc_ns'])
    info['proxy_samples'] = len(valid)
    if 'unexpected_activation' in issues or 'unexpected_engine_trace' in issues:
        return 'unexpected'
    if times and len(valid) >= 2:
        first, last = times[min(times)][2], times[max(times)][2]
        if (valid[0] <= first and any(first <= t <= last for t in valid) and valid[-1] >= last - 15 * 10**9
                and all(0 < b - a <= 15 * 10**9 for a, b in zip(valid, valid[1:]) if first <= b and a <= last)):
            return 'disabled'
    issues.append('missing_proxy_evidence')
    return 'unknown'


def engine(folder, meta, info):
    rows = list(csv.reader(read(folder / 'engine.csv').splitlines()))
    if not meta['mode']:
        if rows:
            info['issues'].append('unexpected_engine_trace')
        return []
    if not rows or any(len(r) != 75 or r[0] != str(meta['pid']) or r[4:9] != ['1', '0', '10', '100', str(meta['mode'])]
                       or any(not c.isdecimal() for c in r[3:] + r[1:2]) for r in rows):
        info['issues'].append('missing_or_invalid_trace')
        return []
    info['max_cores'] = max(int(r[3]) for r in rows)
    info['pause_caps'] = sorted({int(r[13]) for r in rows})
    if bool(info['max_cores']) != bool(meta.get('test_scheduler')):
        info['issues'].append('scheduler_mismatch')
    if any(not 0 < int(b[1]) - int(a[1]) <= 2000 for a, b in zip(rows, rows[1:])):
        info['issues'].append('engine_sample_gap')
    return rows


def endpoint(folder, role):
    meta = json.loads(read(folder / 'pid.json'))
    if meta.get('proxy_only') and meta.get('active') == 0 and meta.get('mode') is None:
        meta['mode'] = 0
    info = dict(issues=[], mode=meta['mode'], exit_code=meta.get('exit_code'), workers=meta.get('workers'))
    if meta.get('role', role) != role or not meta.get('pid'):
        info['issues'].append('wrong_endpoint')
    if meta.get('exit_code') != 0:
        info['issues'].append('no_clean_exit')
    modules = meta.get('modules')
    if (not isinstance(modules, dict) or modules.keys() not in ({'version.dll', *RUNTIME}, {'version.dll', *LEGACY_DLLS}) or
            not all(isinstance(v, str) and re.fullmatch(r'[a-f0-9]{64}', v) for v in modules.values())):
        info['issues'].append('missing_module_hashes')
    if not info['workers']:
        evidence = read(folder / 'workers.json')
        if evidence and (workers := json.loads(evidence)).get('pid') == meta['pid']:
            info['workers'] = workers.get('observed')
    if not info['workers']:
        info['issues'].append('missing_workers')
    elif meta.get('cpus') and info['workers'] != expected_workers(meta['cpus'], meta.get('taskthreads')):
        info['issues'].append('worker_mismatch')
    ticks, times = timeline(folder, meta, role, info)
    raw = read(folder / 'diagnostics.log')
    parts = [s for s in raw.split('===== V3Performance ') if f"\npid={meta['pid']}\n" in s]
    samples = diagnostics(parts, meta, role, info)
    rows = engine(folder, meta, info)
    info['activation'] = activation(folder, meta, info, times, rows)
    info['mp_unlock'] = unlock_evidence(parts, meta, info['activation'])
    if info['mp_unlock'] == 'unknown':
        info['issues'].append('unverified_mp_unlock')
    info['region_order'] = region_order(parts, meta, role, info)
    if info['region_order'] not in ('disabled', 'batch'):
        info['issues'].append('unverified_region_order')
    if meta.get('infra_parallel') is True:
        # Snapshots repeat process totals. Only the matching PID's final record is authoritative.
        lines = [s for s in parts[-1].splitlines() if s.startswith('[diag_infra_parallel]')] if parts else []
        keys = ('ready', 'batches', 'states', 'queued', 'committed', 'fallback', 'bad',
                'overlapped', 'work_us', 'commit_us')
        pattern = r'\[diag_infra_parallel\] ' + ' '.join(k + r'=([0-9]{1,20})' for k in keys)
        match = re.fullmatch(pattern, lines[0]) if len(lines) == 1 else None
        c = dict(zip(keys, map(int, match.groups()))) if match else {}
        if (info['activation'] == 'active' and c and max(c.values()) < 1 << 64 and
                c['ready'] == 1 and 0 < c['overlapped'] <= c['batches'] and
                c['batches'] + c['overlapped'] <= c['states'] and
                c['queued'] == c['committed'] <= c['states'] and not c['fallback'] and not c['bad']):
            info['infra_parallel'] = dict(c, scope='process', shared_updates=bool(c['committed']))
        else:
            info['issues'].append('unverified_infra_parallel')
    spec = meta.get('pop_object_trace')
    if spec is not None:
        evidence = [l for l in parts[-1].splitlines() if l.startswith('[diag_pop_objects]')] if parts else []
        count = 3 if isinstance(spec,str) and spec.count(',')==3 else 1
        if valid_pop_trace(spec) and evidence == [f'[diag_pop_objects] saved={count} failed=0 reason=none']:
            info['pop_objects'] = fields(evidence[0])
        else:
            info['issues'].append('incomplete_pop_objects')
    if meta.get('pop_witness') is not None or any('\n[diag_pop_witness]' in s for s in parts):
        evidence = [l for l in parts[-1].splitlines() if l.startswith('[diag_pop_witness]')] if parts else []
        spec = meta.get('pop_witness')
        count = 78 if isinstance(spec,str) and spec.count(',')==4 else 26
        if valid_witness(spec) and info['region_order'] == 'batch' and evidence == [
                f'[diag_pop_witness] recorded={count} saved={count} rejected=0 dropped=0 failed=0']:
            info['pop_witness'] = fields(evidence[0])
        else:
            info['issues'].append('incomplete_pop_witness')
    return meta, info, ticks, times, samples, rows


def pace(common, times):
    # Use local monotonic deltas only. Week phase 42 enters six hours before the logged tick.
    def elapsed(a, b):
        return (times[b][0] - times[a][0]) / 1e9

    weekly = [elapsed(a, b) for a, b in zip(common, common[1:]) if game_hour(a) % 168 == 48]
    monthly = [elapsed(a, c) for a, c in zip(common, common[2:]) if a.hour == 18 and a.month != c.month]
    seconds = elapsed(common[0], common[-1])
    return dict(days_per_second=(len(common) - 1) / (4 * seconds) if seconds > 0 else None,
                coalesced=sum(times[b][0] == times[a][0] for a, b in zip(common, common[1:])),
                week_00_06_s=weekly, month_18_06_s=monthly)


def compare(host, client, *, before_hour=None):
    if before_hour is not None and (type(before_hour) is not int or before_hour <= 0 or before_hour % 6):
        raise ValueError('expected a positive six-hour boundary')
    sides = [endpoint(Path(host), 'host'), endpoint(Path(client), 'client')]
    a, b = [s[0] for s in sides]
    warnings = []
    if a.get('pop_witness') != b.get('pop_witness'):
        warnings.append('unverified_pop_witness')
    if a.get('pop_object_trace') != b.get('pop_object_trace'):
        warnings.append('unverified_pop_object_trace')
    if (a.get('infra_parallel') is True) != (b.get('infra_parallel') is True):
        warnings.append('unverified_infra_parallel')
    if a.get('mp_unlock') != b.get('mp_unlock') or sides[0][1]['mp_unlock'] != sides[1][1]['mp_unlock']:
        warnings.append('unverified_mp_unlock')
    for key in ('mode', 'test_scheduler', 'taskthreads', 'mod_hashes', 'modules'):
        if key not in a or key not in b or a[key] != b[key]:
            warnings.append('unverified_' + key)
    reports = [s[1] for s in sides]
    if reports[0]['region_order'] != reports[1]['region_order']:
        warnings.append('unverified_region_order')
    elif reports[0]['region_order'] == 'batch' and not any(r['region_order_observed']['moved'] for r in reports):
        warnings.append('region_order_no_moves')
    raw = sorted(set(sides[0][2]).intersection(sides[1][2]))
    common = raw
    if any(r['oos'] for r in reports):
        # Native OOS notices may lag the first failed client check by many ticks.
        hour = reports[1].get('first_diff', {}).get('hour')
        if hour is None:
            warnings.append('missing_first_diff_hour')
            common = []
        else:
            # The region join can observe an RNG divergence before the client sync callback.
            if all(m.get('formation_trace') and m.get('region_order') == 1 for m in (a, b)):
                try:
                    ticks = formation_compare.compare_tick_counts(
                        Path(host) / 'formation', Path(client) / 'formation',
                        reports[0]['tick_generation'], reports[1]['tick_generation'])
                    first = ticks and ticks['first_observed']
                    if not ticks:
                        warnings.append('unverified_tick_counts')
                    elif first and first['logic_hour'] < hour:
                        reports[1]['first_diff']['earlier_counters'] = first
                        hour = first['logic_hour']
                except (KeyError, OSError, ValueError):
                    warnings.append('unverified_tick_counts')
            common = [d for d in raw if game_hour(d) < hour]
    if before_hour is not None:
        common = [d for d in common if game_hour(d) < before_hour]
    if len(common) < 2 or any(y != next_tick(x) for x, y in zip(common, common[1:])):
        common = []
        warnings.append('no_continuous_common_window')
    for meta, info, ticks, times, samples, rows in sides:
        if common and times:
            start, end = times[common[0]], times[common[-1]]
            info['seconds'] = (end[0] - start[0]) / 1e9
            info['pace'] = pace(common, times)
            if info['seconds'] <= 0:
                info['issues'].append('coalesced_boundaries')
            intervals = [(times[b][0] - times[a][0], a.isoformat()) for a, b in zip(common, common[1:])]
            info['longest_ticks'] = [dict(start=t, seconds=n / 1e9) for n, t in sorted(intervals, reverse=True)[:4]]
            if rows and len(samples) >= 2:
                # UTC snapshot timestamps are truncated to seconds. Keep only fully interior samples.
                lo = max(start[1], start[1] + (samples[0] + 1) * 1000 - start[2] / 1e6)
                hi = min(end[1], end[1] + samples[-1] * 1000 - end[2] / 1e6)
                window = [r for r in rows if lo <= int(r[1]) <= hi]
                if len(window) < 2:
                    info['issues'].append('missing_counter_window')
                else:
                    first, last = window[0], window[-1]
                    info['counter_ms'] = int(last[1]) - int(first[1])
                    hints = [int(r[3]) for r in window]
                    info['scheduler_window'] = dict(samples=len(hints), nonzero=sum(x > 0 for x in hints),
                                                    maximum=max(hints), max_gap_ms=max(
                                                        int(y[1]) - int(x[1]) for x, y in zip(window, window[1:])))
                    if meta.get('test_scheduler') and not any(hints):
                        info['issues'].append('scheduler_window_inactive')
                    delta = {k: int(last[i - 1]) - int(first[i - 1]) for i, k in COUNTERS.items()}
                    if min(delta.values()) < 0:
                        info['issues'].append('counter_reset')
                    else:
                        info['before_window'] = {k: int(first[i - 1]) for i, k in COUNTERS.items()}
                        info['mp_delta'] = delta
        info['issues'] = sorted(set(info['issues']))
    status = 'observed'
    if warnings or any(r['issues'] or r['disconnect'] for r in reports):
        status = 'incomplete'
    if any(r['oos'] for r in reports):
        status = 'oos'
    return dict(status=status, issues=warnings, host=reports[0], client=reports[1],
                raw_common=[raw[0].isoformat(), raw[-1].isoformat()] if raw else [],
                raw_intervals=max(0, len(raw) - 1),
                common=[common[0].isoformat(), common[-1].isoformat()] if common else [],
                intervals=max(0, len(common) - 1))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('host', type=Path)
    p.add_argument('client', type=Path)
    p.add_argument('--before-hour', type=int, help='Exclude ticks at and after an earlier observed divergence')
    args = p.parse_args()
    print(json.dumps(compare(args.host, args.client, before_hour=args.before_hour), indent=2))
