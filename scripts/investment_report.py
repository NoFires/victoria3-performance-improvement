"""Validate per-tick autonomous investment counters against weekly mode 2 calls."""

from pathlib import Path


INVESTMENT = 0x5C73650
COUNTERS = 'hour,passes,evals,kind1,estimates,estimate_ticks,workers,overlaps,candidates'.split(',')
WAVE3_COUNTERS = (
    'calls', 'parallel_calls', 'states', 'caller_states', 'helper_states', 'retries', 'helpers',
    'wait_ticks', 'commit_ticks', 'parallel_ticks', 'commit_states',
    'helper_evals', 'helper_kind1', 'helper_estimates', 'helper_estimate_ticks',
    'attributed_evals', 'attributed_kind1', 'attributed_estimates', 'attributed_estimate_ticks',
)


def _numbers(fields, count, line):
    if len(fields) != count or any(len(s) > 20 or not s.isascii() or not s.isdecimal() for s in fields):
        raise ValueError(f'Invalid investment counters on line {line}')
    values = list(map(int, fields))
    if any(v >= 2**64 for v in values):
        raise ValueError(f'Investment counter overflow on line {line}')
    return values


def _metrics(row, qpf):
    # The native timer sums concurrent worker intervals. Only compare per-call
    # averages or counts here, never subtract the sum from mode 2 wall time.
    count = row['estimates']
    elapsed = row['estimate_ticks'] / qpf
    row['estimate_ms'] = elapsed * 1000 if count else None
    row['us_per_estimate'] = elapsed * 1_000_000 / count if count else None


def check_header(line, *, pid, start, end, wave3):
    """Require the new native mode marker for new runs. Legacy archives have neither."""
    if (type(pid) is not int or not 0 < pid < 2**32 or type(start) is not int or type(end) is not int
            or start <= 0 or start % 24 or end - start not in (60 * 24, 120 * 24)
            or end + 12 >= 2**31 or wave3 not in (None, 'off', 'on')):
        raise ValueError('Invalid valuation process or window')
    tag, *fields = line.removesuffix('\n').removesuffix('\r').split(',')
    version, process, qpf, first, last, *flags = _numbers(fields, 5 if wave3 is None else 6, 1)
    if (tag != 'valuation' or (process, first, last) != (pid, start, end)
            or not 0 < qpf < 2**63 or version != (2 if wave3 is None else 3)
            or (wave3 is not None and flags != [int(wave3 == 'on')])):
        raise ValueError('Wrong valuation version, process, clock, window or Wave 3 setting')
    return qpf


def _work_valid(evals, kind1, estimates, ticks):
    return (0 <= kind1 <= evals and estimates >= 0 and ticks >= 0
            and (kind1 or not estimates) and bool(estimates) == bool(ticks))


def _check_wave3(wave, row, enabled, i, frame_ticks, mode_ticks):
    parallel = wave['parallel_calls']
    states = wave['states']
    helpers = wave['helpers']
    lanes = min(helpers, 6)
    helper_states = wave['helper_states']
    if ((not enabled and any(wave.values()))
            or not parallel <= wave['calls'] < 2**32
            or not 64 * parallel <= states <= 512 * parallel
            or states != wave['caller_states'] + helper_states
            or max(wave['retries'], wave['commit_states']) > states
            or helpers > min(helper_states, 6 * parallel) or bool(helpers) != bool(helper_states)
            or max(parallel, wave['wait_ticks']) > wave['parallel_ticks']
            or (not parallel and (wave['parallel_ticks'] or wave['commit_ticks']))
            or (not helper_states and wave['helper_evals'])
            or wave['helper_estimate_ticks'] > min(lanes, wave['helper_estimates']) * wave['parallel_ticks']
            or wave['attributed_estimate_ticks'] > min(lanes, wave['attributed_estimates']) * mode_ticks
            # The single Wave 3 busy guard serializes batches even across callers.
            or wave['parallel_ticks'] + wave['commit_ticks'] > frame_ticks):
        raise ValueError(f'Inconsistent Wave 3 work at tick {i}')

    # Attributed work is already included in both the candidate and the
    # helper counters. The two remaining disjoint populations must be valid too.
    keys = ('evals', 'kind1', 'estimates', 'estimate_ticks')
    attributed = [wave['attributed_' + key] for key in keys]
    helper_only = [wave['helper_' + key] - n for key, n in zip(keys, attributed)]
    candidate_only = [row[key] - n for key, n in zip(keys, attributed)]
    if not all(_work_valid(*values) for values in (attributed, helper_only, candidate_only)):
        raise ValueError(f'Inconsistent Wave 3 attribution at tick {i}')


def _wave3_metrics(wave, enabled, qpf):
    wave['enabled'] = enabled
    wave['nonparallel_calls'] = wave['calls'] - wave['parallel_calls']
    for key, part, whole in (('hit_pct', 'parallel_calls', 'calls'),
                             ('helper_state_pct', 'helper_states', 'states'),
                             ('wait_pct', 'wait_ticks', 'parallel_ticks')):
        wave[key] = wave[part] * 100 / wave[whole] if wave[whole] else None
    for key in ('parallel', 'wait', 'commit', 'helper_estimate', 'attributed_estimate'):
        wave[key + '_ms'] = wave[key + '_ticks'] * 1000 / qpf


def read_valuations(path, *, trace, pid, start, end, wave3=None):
    """Join one complete valuation window to the aligned v2 weekly trace."""
    frames = trace['frames']
    rows = []
    with Path(path).open(encoding='ascii') as stream:
        qpf = check_header(stream.readline(), pid=pid, start=start, end=end, wave3=wave3)
        if (len(frames) != (end - start) // 6 or trace.get('shift') != -6 or qpf != trace.get('qpf')):
            raise ValueError('Wrong weekly trace clock or window')
        width = len(COUNTERS) + (len(WAVE3_COUNTERS) if wave3 is not None else 0)
        for i, (frame, line) in enumerate(zip(frames, stream, strict=True)):
            values = _numbers(line.rstrip('\n').split(','), width, i + 2)
            hour, passes, evals, kind1, estimates, ticks, workers, overlaps, candidates, *extra = values
            if hour != start + 6 * i or hour != frame['hour'] or 'mode2' not in frame:
                raise ValueError(f'Unaligned valuation or missing weekly mode 2 at tick {i}')
            calls, seconds = frame['mode2'].get(INVESTMENT, (0, 0))
            if (passes >= 2**32 or passes != calls or not _work_valid(evals, kind1, estimates, ticks)
                    or workers > 256 or overlaps or workers > candidates
                    or (not passes and candidates) or (not workers and (candidates or evals))):
                raise ValueError(f'Inconsistent valuation counters at tick {i}')
            row = dict(zip(COUNTERS, values[:len(COUNTERS)], strict=True))
            mode_ticks = round(seconds * qpf)
            if wave3 is not None:
                wave = dict(zip(WAVE3_COUNTERS, extra, strict=True))
                _check_wave3(wave, row, wave3 == 'on', i, round(frame['execution'] * qpf), mode_ticks)
                # Attributed helpers contribute to the totals but not to workers.
                estimates -= wave['attributed_estimates']
                ticks -= wave['attributed_estimate_ticks']
                _wave3_metrics(wave, wave3 == 'on', qpf)
                row['wave3'] = wave
            if ticks > min(workers, estimates) * mode_ticks:
                raise ValueError(f'Investment estimates exceed mode 2 worker time at tick {i}')
            row['mode2_ms'] = seconds * 1000
            _metrics(row, qpf)
            rows.append(row)

    totals = {key: sum(r[key] for r in rows) for key in COUNTERS if key not in ('hour', 'workers')}
    totals['mode2_ms'] = sum(r['mode2_ms'] for r in rows)
    totals['worker_samples'] = sum(r['workers'] for r in rows)
    totals['max_workers'] = max(r['workers'] for r in rows)
    _metrics(totals, qpf)
    if wave3 is not None:
        wave = {key: sum(r['wave3'][key] for r in rows) for key in WAVE3_COUNTERS}
        _wave3_metrics(wave, wave3 == 'on', qpf)
        totals['wave3'] = wave
    return dict(qpf=qpf, totals=totals, rows=rows)
