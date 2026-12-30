"""Validate a native task trace against the benchmark's logged tick boundaries."""

import argparse
from dataclasses import dataclass, field
import datetime as dt
import json
from pathlib import Path
from statistics import median

from benchmark_save import _from_days


POLL_TOLERANCE = 0.080
# Order of (calls, ticks) pairs in each v2 task row. Only the outer task contributes
# to execution totals. Queue and scoring are parts of it and mode 2 is part of scoring.
COMPONENTS = (('task', 'tasks'), ('queue', 'queues'), ('score', 'scores'), ('mode2', 'mode2'))

# Registration objects in 1.15.3, independent of callback addresses.
TASK_NAMES = {
    0x5C73650: 'HandleAutonomousInvestment',
    0x5C73710: 'AverageStandardOfLivingUpdate',
    0x5C74340: 'UpdateAutoPlacedBuildings',
    0x5C743A0: 'WeeklyBuildingBudgetUpdate',
    0x5C75680: 'UpdateLibertyDesire',
    0x5C762B0: 'UpdateStateTrades',
    0x5C76310: 'UpdateEmployment',
    0x5C76680: 'RecalcStatePopStatistics',
    0x5C76740: 'UpdateStatePopNeedCache',
    0x5C76CF0: 'PreUpdatePoliticalMovements',
    0x5C76FF0: 'UpdatePopGrowth',
    0x5C773A0: 'UpdatePartySupport',
    0x5C79040: 'UpdateJournalEntries',
    0x5C79160: 'MonthlyPulseJournalEntries',
    0x5C79230: 'UpdateWorldMarket',
    0x5C79290: 'ProcessPopPurchases',
    0x5C793C0: 'RecalculateModifierNodes',
    0x5C87DB0: 'ProcessEconomicMigration',
    0x5C88060: 'UpdateAICountryGoalsAdjustments',
    0x5C880C0: 'UpdateAI',
    0x5C88180: 'UpdateSpendingVariables',
    0x5C881E0: 'PrepareNavyAIData',
    0x5C882A0: 'SyncedAIPostUpdate',
    0x5C88490: 'UpdateAIStrategies',
}


@dataclass
class _Tick:
    begin: int
    end: int
    nested: int
    tasks: dict = field(default_factory=dict)


def _trace(path, pid, start, end, count):
    frames = []
    with Path(path).open(encoding='ascii') as stream:
        for number, line in enumerate(stream, 1):
            tag, *fields = line.rstrip('\n').split(',')
            if any(len(s) > 20 or not s.isdecimal() for s in fields):
                raise ValueError(f'Invalid weekly counter on line {number}')
            values = list(map(int, fields))
            if any(n >= 2**64 for n in values):
                raise ValueError(f'Weekly counter overflow on line {number}')
            if number == 1:
                if tag != 'week' or len(values) != 5:
                    raise ValueError('Missing weekly trace header')
                version, process, qpf, first, last = values
                if (version != 2 or (process, first, last) != (pid, start, end)
                        or not 0 < qpf < 2**63):
                    raise ValueError('Wrong weekly trace version, process, clock or window')
            elif tag == 'tick' and len(values) == 6:
                index, hour, after, begin, finish, nested = values
                if (index != len(frames) or index >= count + 3 or hour != start - 6 + index * 6
                        or after - hour not in (0, 6) or not 0 < begin < finish < 2**63 or nested >= 2**32
                        or (frames and begin < frames[-1].end)):
                    raise ValueError(f'Invalid weekly tick on line {number}')
                frames.append(_Tick(begin, finish, nested))
            elif tag == 'task' and frames and len(values) == 10:
                index, key, calls, ticks, queue_calls, queue_ticks = values[:6]
                tasks = frames[-1].tasks
                # Match weekly.cpp's registration RVA and native counter widths.
                if (index != len(frames) - 1 or not 0 < key < 0x612f000 or not 0 < calls < 2**32
                        or key in tasks or len(tasks) >= 512
                        or queue_ticks > ticks or (not queue_calls and queue_ticks)):
                    raise ValueError(f'Invalid or duplicate weekly task on line {number}')
                # Queue and scoring are disjoint. Mode 2 is part of scoring.
                score_calls, score_ticks, mode2_calls, mode2_ticks = values[6:]
                if (queue_ticks + score_ticks > ticks or (not score_calls and score_ticks)
                        or mode2_calls > score_calls or mode2_ticks > score_ticks
                        or (mode2_calls == score_calls and mode2_ticks != score_ticks)
                        or (not mode2_calls and mode2_ticks)):
                    raise ValueError(f'Invalid weekly scoring counters on line {number}')
                tasks[key] = tuple(values[2:])
            else:
                raise ValueError(f'Unexpected weekly trace row on line {number}')
    if len(frames) != count + 3:
        raise ValueError('Missing weekly tick or alignment guard')
    for index, tick in enumerate(frames):
        if sum(row[1] for row in tick.tasks.values()) > tick.end - tick.begin:
            raise ValueError(f'Tasks exceed execution time for weekly tick {index}')
    return qpf, frames


def _align(frames, qpf, times, origin):
    # A slow tick anywhere in the window can distinguish adjacent alignments.
    # Include the closing boundary and never pick a nearest match on a tie.
    matches = []
    for offset in range(3):
        error = max(abs(origin + t - frames[offset + i].begin / qpf) for i, t in enumerate(times))
        if error <= POLL_TOLERANCE + 1e-9:
            matches.append((offset, error))
    if len(matches) != 1:
        raise ValueError('No unique weekly trace alignment within 80 ms')
    offset, absolute = matches[0]
    first = frames[offset].begin
    drift = [(t - times[0]) - (frames[offset + i].begin - first) / qpf for i, t in enumerate(times)]
    relative = max(map(abs, drift))
    interval = max(abs(b - a) for a, b in zip(drift, drift[1:]))
    worst = max(absolute, relative, interval)
    if worst > POLL_TOLERANCE + 1e-9:
        raise ValueError('Weekly trace drift or interval error exceeds 80 ms')
    return offset, worst


def _task_timing(path, native, qpf, offset, count):
    """Match the five-column task timeline to all native frames in integer QPC units."""
    sequence = 0
    peaks = {}
    with Path(path).open(encoding='ascii') as stream:
        for index, tick in enumerate(native):
            # The weekly rows determine how many events belong to each frame,
            # even for zero-duration tasks exactly on a shared boundary.
            expected = {f'{key:x}': row[:2] for key, row in tick.tasks.items()}
            observed = {}
            previous = tick.begin
            for _ in range(sum(row[0] for row in expected.values())):
                sequence += 1
                fields = stream.readline(128).rstrip('\n').split(',')
                if (len(fields) != 5 or fields[0] != str(sequence) or fields[1] not in expected
                        or fields[4] != str(qpf) or any(len(s) > 19 or not s.isdecimal() for s in fields[2:4])):
                    raise ValueError(f'Invalid task timing row {sequence} in native tick {index}')
                key = fields[1]
                begin, end = map(int, fields[2:4])
                if not previous <= begin <= end <= tick.end:
                    raise ValueError(f'Overlapping or out-of-bounds task timing row {sequence}')
                previous = end
                duration = end - begin
                calls, ticks = observed.get(key, (0, 0))
                observed[key] = (calls + 1, ticks + duration)
                # Guards must reconcile too, but never enter the reported window.
                if offset <= index < offset + count:
                    if key not in peaks:
                        peaks[key] = dict(key='0x' + key, name=TASK_NAMES.get(int(key, 16)),
                                          calls=0, ticks=0, max_ticks=-1)
                    peak = peaks[key]
                    peak['calls'] += 1
                    peak['ticks'] += duration
                    if duration > peak['max_ticks']:
                        peak.update(max_ticks=duration, max_tick=index - offset, max_sequence=sequence)
            if observed != expected:
                raise ValueError(f'Task timing totals disagree with native tick {index}')
        if stream.read(1):
            raise ValueError('Unexpected trailing task timings')

    tasks = sorted(peaks.values(), key=lambda row: -row['max_ticks'])
    for row in tasks:
        row['max_ms'] = row.pop('max_ticks') * 1000 / qpf
        row['mean_ms'] = row.pop('ticks') * 1000 / (qpf * row['calls'])
    return dict(calls=sum(row['calls'] for row in tasks), tasks=tasks)


def read_week(path, *, pid, start, end, times, origin, task_path=None):
    """Return the matched 60 or 120 game days in seconds. Shift is entry hour minus log hour."""
    if (type(pid) is not int or not 0 < pid < 2**32 or type(start) is not int or type(end) is not int
            or start <= 0 or start % 24 or end - start not in (60 * 24, 120 * 24) or end + 12 >= 2**31):
        raise ValueError('Invalid process or weekly window')
    count = (end - start) // 6
    if (len(times) != count + 1
            or any(type(v) not in (float, int) or not 0 <= v < 2**63 for v in (origin, *times))
            or times[-1] <= times[0] or any(b < a for a, b in zip(times, times[1:]))):
        raise ValueError('Invalid weekly clock origin or tick timeline')

    qpf, native = _trace(path, pid, start, end, count)
    offset, error = _align(native, qpf, times, origin)
    frames = []
    for i in range(count):
        tick = native[offset + i]
        frame = dict(hour=start + 6 * i, span=(native[offset + i + 1].begin - tick.begin) / qpf,
                     execution=(tick.end - tick.begin) / qpf, nested=tick.nested)
        for j, (_, field_name) in enumerate(COMPONENTS):
            frame[field_name] = {key: (r[2 * j], r[2 * j + 1] / qpf) for key, r in tick.tasks.items()}
        frames.append(frame)
    trace = dict(shift=(offset - 1) * 6, max_error_ms=error * 1000, qpf=qpf, frames=frames)
    if task_path is not None:
        trace['task_timing'] = _task_timing(task_path, native, qpf, offset, count)
    return trace


def _totals(frames, include_tasks):
    """Sum one or more intervals with the same clock hour, in milliseconds."""
    span = sum(f['span'] for f in frames)
    execution = sum(f['execution'] for f in frames)
    tasks = sum(seconds for f in frames for _, seconds in f['tasks'].values())
    result = dict(hour=frames[0]['hour'] % 24, ticks=len(frames),
                  span_ms=1000 * span, mean_span_ms=1000 * span / len(frames),
                  execution_ms=1000 * execution, task_ms=1000 * tasks,
                  unattributed_exec_ms=1000 * (execution - tasks), gap_ms=1000 * (span - execution),
                  nested=sum(f['nested'] for f in frames))
    if include_tasks:
        rows = {}
        for f in frames:
            for key in f['tasks']:
                if key not in rows:
                    rows[key] = dict(key=hex(key), name=TASK_NAMES.get(key))
                row = rows[key]
                for label, field_name in COMPONENTS:
                    calls, elapsed = f[field_name][key]
                    row[label + '_calls'] = row.get(label + '_calls', 0) + calls
                    row[label + '_ms'] = row.get(label + '_ms', 0) + 1000 * elapsed
        result['tasks'] = sorted(rows.values(), key=lambda r: -r['task_ms'])
    return result


def _days(frames, details):
    days = []
    for i in range(0, len(frames), 4):
        day = frames[i:i + 4]
        # Use the same 365-day calendar as the save reader, including in leap years.
        date = _from_days(-5000, day[0]['hour'] // 24).date().isoformat()
        days.append(dict(day=i // 4, date=date, span_ms=1000 * sum(f['span'] for f in day),
                         hours=[_totals([frame], details) for frame in day]))
    return days


def summarize(trace, offset=None, *, details=False):
    """Compare the first interval of one day in seven with the other six."""
    frames = trace['frames']
    daily = [sum(f['span'] for f in frames[i:i + 4]) for i in range(0, len(frames), 4)]
    if not any(f['tasks'] for f in frames):
        raise ValueError('Missing weekly task samples')
    averages = [sum(daily[i::7]) / len(daily[i::7]) for i in range(7)]
    slow = max(range(7), key=averages.__getitem__)
    if offset is None:
        offset = slow
    if type(offset) is not int or not 0 <= offset < 7:
        raise ValueError('Expected weekly offset 0 through 6')
    chosen = [f for i, f in enumerate(frames[::4]) if i % 7 == offset]
    other = [f for i, f in enumerate(frames[::4]) if i % 7 != offset]

    def mean_ms(items, fn):
        return 1000 * sum(map(fn, items)) / len(items)

    def delta(fn):
        return mean_ms(chosen, fn) - mean_ms(other, fn)

    components = COMPONENTS[1:]
    rows = []
    keys = sorted({k for f in frames for k in f['tasks']})
    for key in keys:
        def elapsed(f):
            return f['tasks'].get(key, (0, 0))[1]

        row = dict(key=hex(key), name=TASK_NAMES.get(key), extra_ms=delta(elapsed),
                   selected_ms=mean_ms(chosen, elapsed), other_ms=mean_ms(other, elapsed),
                   selected_median_ms=1000 * median(map(elapsed, chosen)),
                   window_seconds=sum(map(elapsed, frames)),
                   selected_calls=sum(f['tasks'].get(key, (0, 0))[0] for f in chosen),
                   selected_days=sum(key in f['tasks'] for f in chosen))
        for label, field_name in components:
            def duration(f):
                return f[field_name].get(key, (0, 0))[1]

            row[label + '_selected_ms'] = mean_ms(chosen, duration)
            row[label + '_extra_ms'] = delta(duration)
            row[label + '_window_seconds'] = sum(map(duration, frames))
            row[label + '_window_calls'] = sum(f[field_name].get(key, (0, 0))[0] for f in frames)
            row[label + '_calls'] = sum(f[field_name].get(key, (0, 0))[0] for f in chosen)
        if row.get('score_calls'):
            # Keep the per-day counts alongside time. An average can hide a
            # slower pass through the same number of scoring calls.
            row['selected_midnights'] = []
            for day, frame in zip(range(offset, len(daily), 7), chosen, strict=True):
                sample = dict(day=day, log_hour=frame['hour'], task_ms=1000 * elapsed(frame))
                for label, field_name in components:
                    calls, seconds = frame[field_name].get(key, (0, 0))
                    sample[label + '_calls'] = calls
                    sample[label + '_ms'] = 1000 * seconds
                row['selected_midnights'].append(sample)
        rows.append(row)
    rows.sort(key=lambda row: -row['extra_ms'])
    tasks = sum(r['extra_ms'] for r in rows)
    execution = delta(lambda f: f['execution'])
    total = delta(lambda f: f['span'])
    result = dict(diagnostic_only=True, shift=trace['shift'], max_error_ms=trace['max_error_ms'],
                offset=offset, slowest_offset=slow, day_mean_seconds=averages,
                selected_days=len(chosen), other_days=len(other), window_seconds=sum(daily),
                nested=sum(f['nested'] for f in frames), midnight_extra_ms=total,
                task_extra_ms=tasks, unattributed_exec_extra_ms=execution - tasks,
                gap_extra_ms=total - execution, tasks=rows,
                hours=[_totals(frames[i::4], True) for i in range(4)], days=_days(frames, details))
    if 'task_timing' in trace:
        result['task_timing'] = trace['task_timing']
    return result


def report(folder, meta, offset=None, *, details=False):
    """Recheck the benchmark archive before attributing its elapsed time."""
    from benchmark import DAYS, custom_window, tick_times, week_file_hashes, week_window, window, window_days
    from benchmark_config import REPORT_FIELDS
    from benchmark_threads import THREAD_FIELDS
    from compare import inspect_run
    from v3 import ALLOCATOR, EXE_HASH, LEGACY_ALLOCATOR, TASK_MODE

    folder = Path(folder)
    if not isinstance(meta, dict):
        raise ValueError('Expected weekly run metadata')
    investment = meta.get('investment_timing', False)
    task_timing = meta.get('task_timing', False)
    custom = meta.get('custom_save', False)
    if (meta.get('week_timing') is not True or type(investment) is not bool
            or type(task_timing) is not bool or type(custom) is not bool
            or ('wave3' in meta and (not investment or meta['wave3'] not in ('on', 'off')))
            or meta.get('profile') != 'tuned' or meta.get('exe_sha256') != EXE_HASH
            or type(meta.get('exit_code')) is not int or meta['exit_code'] != 0 or 'failure' in meta
            or meta.get('task_mode') != TASK_MODE or meta.get('allocator') not in (LEGACY_ALLOCATOR, ALLOCATOR)
            or not meta.get('files_verified')):
        raise ValueError('Expected a completed isolated weekly timing run')
    if meta.get('week_files') != week_file_hashes(folder, investment, task_timing):
        raise ValueError('Weekly timing files changed after capture')
    rows = (folder / 'engine.csv').read_text(encoding='ascii').splitlines()
    if not rows or any(len(cols) != 75 or int(cols[0]) != meta.get('pid') or int(cols[8]) != TASK_MODE
                       for cols in (row.split(',') for row in rows)):
        raise ValueError('Unexpected process or task mask')
    year, month = meta.get('year'), meta.get('month')
    if type(year) is not int or type(month) is not int:
        raise ValueError('Invalid weekly scenario')
    start, end = week_window(year, month, custom_save=custom)
    if custom:
        date, finish, _ = custom_window(dt.datetime(year, month, 1), DAYS)
        days = DAYS
        if (meta.get('start') != date.date().isoformat() or meta.get('end') != finish.date().isoformat()
                or meta.get('days') != days):
            raise ValueError('Invalid custom weekly window')
    else:
        date, days = window(year, month)[0], window_days(year, month)
    # Reuse the benchmark verifier for module hashes, input, logs, DLC and save evidence.
    verified, _ = inspect_run(folder, meta, weekly=True)
    times = tick_times(folder, date, days)
    origin = float((folder / 'week-clock.txt').read_text(encoding='ascii'))
    args = dict(pid=meta['pid'], start=start, end=end)
    task_path = folder / 'engine.csv.timings' if task_timing else None
    trace = read_week(folder / 'engine.csv.weekly', times=times, origin=origin, task_path=task_path, **args)
    result = summarize(trace, offset, details=details)
    for key in (*THREAD_FIELDS, 'workers', *REPORT_FIELDS):
        if key in verified:
            result[key] = verified[key]
    if investment:
        from investment_report import read_valuations
        # The investment recorder covers [start - 6, end - 6) in native clock hours.
        if trace['shift'] != -6:
            raise ValueError('Expected weekly trace with investment shift -6')
        wave3 = meta.get('wave3')  # Only archived v2 data can omit the requested mode.
        result['valuation'] = read_valuations(folder / 'engine.csv.weekly.valuation', trace=trace, wave3=wave3, **args)
        if wave3 is not None:
            result['wave3'] = wave3
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--offset', type=int, choices=range(7), help='Day offset from the start of the window')
    parser.add_argument('--details', action='store_true', help='Include per-task counters for every tick')
    args = parser.parse_args()
    try:
        meta = json.loads((args.directory / 'run.json').read_text(encoding='utf-8'))
        print(json.dumps(report(args.directory, meta, args.offset, details=args.details), indent=2))
    except (OSError, ValueError, KeyError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
