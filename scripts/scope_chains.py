"""Evidence for the optional single-player scope-chain benchmark."""

import datetime as dt
import hashlib
import re

MODES = ('check', 'fast')
MAIN = 'engine.csv.timings.scope_type'
CHAINS = 'scope_chains.csv'
COUNTERS = 'applied,start_hour,end_hour,entry_start,entry_stop,ticks,calls,fallback,empty,typed,mismatch,overflow'


def window(meta):
    # The game's epoch is -5000 and every year has exactly 365 days.
    def hours(date):
        day = dt.date.fromisoformat(date)
        return ((day.year + 5000) * 365 + (day.replace(year=1) - dt.date.min).days) * 24

    return hours(meta['start']), hours(meta['end'])


def counters(data, header, mode=None):
    lines = data.decode('ascii').splitlines()
    prefix = mode + ',' if mode else ''
    if (len(lines) != 2 or lines[0] != ('mode,' if mode else '') + header or
            not re.fullmatch(prefix + '[0-9]{1,20}' + ',[0-9]{1,20}' * header.count(','), lines[1])):
        raise ValueError('Invalid scope mode or counter format')
    values = dict(zip(header.split(','), map(int, lines[1][len(prefix):].split(',')), strict=True))
    if any(n >= 1 << 64 for n in values.values()):
        raise ValueError('Scope counter out of range')
    return values


def evidence(folder, meta, *, capture=False):
    """Seal the two native records together, then verify them again on comparison."""
    mode = meta.get('scope_test')
    companions = set(folder.glob('scope_*.csv'))
    if mode is None:
        if 'scope_files' in meta or companions or any(folder.glob(MAIN + '*')):
            raise ValueError('Unexpected scope evidence')
        return {}
    if mode not in MODES or meta.get('custom_save') is not True or meta.get('profile') != 'tuned':
        raise ValueError('Scope tests require a tuned custom save')
    if companions != {folder / CHAINS} or set(folder.glob('engine.csv.timings*')) != {folder / MAIN}:
        raise ValueError('Missing or conflicting scope evidence')
    data = {name: (folder / name).read_bytes() for name in (MAIN, CHAINS)}
    hashes = {name: hashlib.sha256(raw).hexdigest() for name, raw in data.items()}
    if not capture and meta.get('scope_files') != hashes:
        raise ValueError('Missing or changed scope evidence hashes')
    main = counters(data[MAIN], COUNTERS, mode)
    chains = counters(data[CHAINS], 'groups,children,reused')
    start, end = window(meta)
    # Each entry precedes the corresponding logged tick by six game hours.
    if (end - start != 120 * 24 or main['start_hour'] != start or main['end_hour'] != end or
            main['entry_start'] != start - 6 or main['entry_stop'] != end - 6 or
            main['ticks'] * 6 != end - start):
        raise ValueError('Incomplete or misaligned scope window')
    if main['mismatch'] or main['overflow']:
        raise ValueError('Scope comparison failed or counters overflowed')
    hits = main['empty'] + main['typed']
    if mode == 'fast':
        # The fast path records first use only, with no diagnostic counters.
        if (main['applied'] != 1 or hits or main['calls'] or main['fallback'] or
                chains != dict(groups=0, children=0, reused=1)):
            raise ValueError('Missing or inconsistent scope fast path hit')
    elif (main['applied'] or main['calls'] != main['fallback'] + hits or
          not 0 < chains['groups'] <= chains['children'] == main['calls'] or
          chains['reused'] > main['empty'] or
          not 0 < chains['reused'] < min(chains['groups'], hits)):
        raise ValueError('Incomplete scope chain comparison')
    if capture:
        meta['scope_files'] = hashes
    return {'scope_type': dict(mode=mode, **main, **chains)}
