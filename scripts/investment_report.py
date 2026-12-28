"""Validate per-tick autonomous investment counters against weekly mode 2 calls."""

from pathlib import Path


INVESTMENT = 0x5C73650
COUNTERS = 'hour,passes,evals,kind1,estimates,estimate_ticks,workers,overlaps,candidates'.split(',')


def _numbers(fields, count, line):
    if len(fields) != count or any(len(s) > 20 or not s.isdecimal() for s in fields):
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
    row['estimate_ms'] = elapsed * 1000
    row['us_per_estimate'] = elapsed * 1_000_000 / count if count else None


def read_valuations(path, *, trace, pid, start, end):
    """Join one complete valuation window to the aligned v2 weekly trace."""
    frames = trace['frames']
    if (type(pid) is not int or not 0 < pid < 2**32 or type(start) is not int or type(end) is not int
            or start <= 0 or start % 24 or end - start not in (60 * 24, 120 * 24)
            or end + 12 >= 2**31 or len(frames) != (end - start) // 6 or trace.get('shift') != -6):
        raise ValueError('Invalid valuation process or window')
    rows = []
    with Path(path).open(encoding='ascii') as stream:
        tag, *fields = stream.readline().rstrip('\n').split(',')
        version, process, qpf, first, last = _numbers(fields, 5, 1)
        if (tag != 'valuation' or version != 2 or (process, first, last) != (pid, start, end)
                or not 0 < qpf < 2**63 or qpf != trace.get('qpf')):
            raise ValueError('Wrong valuation version, process, clock or window')
        for i, (frame, line) in enumerate(zip(frames, stream, strict=True)):
            values = _numbers(line.rstrip('\n').split(','), len(COUNTERS), i + 2)
            hour, passes, evals, kind1, estimates, ticks, workers, overlaps, candidates = values
            if hour != start + 6 * i or hour != frame['hour'] or 'mode2' not in frame:
                raise ValueError(f'Unaligned valuation or missing weekly mode 2 at tick {i}')
            calls, seconds = frame['mode2'].get(INVESTMENT, (0, 0))
            if (passes >= 2**32 or passes != calls or kind1 > evals
                    or workers > 256 or overlaps or workers > candidates
                    or (not passes and candidates) or (not workers and (candidates or evals))
                    or (not kind1 and estimates) or (not estimates and ticks)
                    or (estimates and not ticks)):
                raise ValueError(f'Inconsistent valuation counters at tick {i}')
            row = dict(zip(COUNTERS, values, strict=True))
            row['mode2_ms'] = seconds * 1000
            _metrics(row, qpf)
            rows.append(row)

    totals = {key: sum(r[key] for r in rows) for key in COUNTERS if key not in ('hour', 'workers')}
    if not totals['estimates']:
        raise ValueError('No investment estimates in window')
    totals['mode2_ms'] = sum(r['mode2_ms'] for r in rows)
    totals['worker_samples'] = sum(r['workers'] for r in rows)
    totals['max_workers'] = max(r['workers'] for r in rows)
    _metrics(totals, qpf)
    return dict(qpf=qpf, totals=totals, rows=rows)
