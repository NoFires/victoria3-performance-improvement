"""Check explicit single-player AI scheduling experiments."""
import hashlib
import json
import re

MODES = {'apply': 9, 'check': 13}
VERIFY = 4
STOCK = {
    'ai_regional_objectives/00_ai_regional_objectives.txt':
        '93edd49b2b648c914d0e8c2df8ad0c92d51732b51a0b6dbca35a062641196f1d',
    'ai_strategic_region_stance_types/00_ai_strategic_region_stance_types.txt':
        'add54c251b0fb2a37a6038b308ed9e67709d44f7ec0a5aac0bc03346afccb91d',
    'scripted_triggers/00_ai_triggers.txt':
        '648b40dc0075a31d03c33ab8f3f2b6832891a25b00c14b765953b53995f54195',
    'scripted_triggers/00_scripted_triggers.txt':
        '85be503d1eb58053cb9ca7f69e403235ef88aeb40c2fc020c4684bdf01f33855',
}
REGION_FIELDS = set('rounds work us changed fallback claims ranks checked applied mismatch rechecks '
                    'calls subjects unknown gather_us recheck_us final_us'.split())


def check_scripts(exe, content):
    if (not isinstance(content, dict) or content.get('enabledMods') != []
            or content.get('enabledUGC', []) != []):
        raise ValueError('Region trials require the stock single-player fixture')
    common = exe.parent.parent / 'game' / 'common'
    for name, expected in STOCK.items():
        path = common / name
        if name.startswith(('ai_regional_objectives/', 'ai_strategic_region_stance_types/')):
            if sorted(path.parent.rglob('*.txt')) != [path]:
                raise ValueError('Unexpected objective or stance files')
        with path.open('rb') as handle:
            if hashlib.file_digest(handle, 'sha256').hexdigest() != expected:
                raise ValueError('Region script mismatch: ' + name)


def check_region_inputs(exe, folder):
    """Validate the playset the game reads, not just the caller's earlier copy."""
    live = folder / 'content_load.json'
    copy = folder / 'input_content.json'
    for path in (live, copy, folder / 'save games/input.v3', folder / 'pdx_settings.json'):
        if not path.is_file() or path.resolve(strict=True) != path:
            raise ValueError('Missing or redirected region benchmark input')
    data = live.read_bytes()
    if data != copy.read_bytes():
        raise ValueError('The isolated playset changed before or during the run')
    content = json.loads(data.decode('utf-8'))
    # prepare_custom writes sorted JSON. Reject duplicate keys and alternate
    # spellings rather than relying on the game parsing them like Python.
    if (not isinstance(content, dict) or set(content) - {'enabledMods', 'enabledUGC', 'disabledDLC'}
            or data != json.dumps(content, sort_keys=True).encode('utf-8')):
        raise ValueError('Unexpected isolated playset format')
    check_scripts(exe, content)


FIELDS = set('mode batches actions us cold capacity refused calls navy checked navy_checked '
             'applied navy_applied selected navy_selected mismatch error'.split())


def _read(records, tag):
    """Require one session_exit report from this PID and the requested backend."""
    rows = [line for lines in records if 'reason=session_exit' in lines
            for line in lines if line.startswith(tag + ' ')]
    if len(rows) != 1:
        raise ValueError('Expected one action batch report')
    counters = {}
    for token in rows[0].split()[1:]:
        name, _, value = token.partition('=')
        if name in counters or not re.fullmatch('[0-9]+', value):
            raise ValueError('Invalid action batch counter')
        counters[name] = int(value)
    return counters


def evidence(records, mode):
    records = [lines for lines in records if 'reason=session_exit' in lines]
    if len(records) != 1:
        raise ValueError('Expected one matching session exit')
    counters = _read(records, '[action_batch]')
    counters['region'] = _read(records, '[region_batch]')
    validate(counters, mode)
    return counters


def _validate_region(row, verify):
    if (not isinstance(row, dict) or set(row) != REGION_FIELDS | {'expired'}
            or any(type(v) is not int or v < 0 for v in row.values())
            or any(row[k] for k in ('changed', 'unknown', 'mismatch'))
            or row.get('expired', 0) > min(row['rounds'], row['rechecks'])
            or not 0 < row['work'] <= row['rounds']
            or not row['claims'] or not row['ranks']):
        raise ValueError('Unverified region snapshot')
    total = row['claims'] + row['ranks'] + row['subjects']
    if (not 0 < total <= row['calls']
            or row['checked' if verify else 'applied'] != total
            or row['applied' if verify else 'checked']):
        raise ValueError('Region counters do not demonstrate the requested path')


def validate(counters, mode):
    if isinstance(mode, str) and mode in MODES and isinstance(counters, dict):
        counters = counters.copy()
        _validate_region(counters.pop('region', None), MODES[mode] & VERIFY)
    if (not isinstance(mode, str) or mode not in MODES or not isinstance(counters, dict)
            or set(counters) != FIELDS or any(type(v) is not int or v < 0 for v in counters.values())
            or counters['mode'] != MODES[mode] or counters['mismatch'] or counters['error']
            or not 0 < counters['batches'] <= 16
            or not counters['batches'] <= counters['actions'] <= 64 * counters['batches']):
        raise ValueError('Unverified AI schedule results')
    verify = MODES[mode] & VERIFY
    used = 0
    for name, prefix in [('calls', ''), ('navy', 'navy_')]:
        good = counters[prefix + ('checked' if verify else 'applied')]
        other = counters[prefix + ('applied' if verify else 'checked')]
        if (other or not 0 < good <= counters[name]
                or counters[prefix + 'selected'] > 64 * counters[prefix + 'applied']):
            raise ValueError('Missing or mixed schedule evidence')
        used += good
    if used + sum(counters[k] for k in ('cold', 'capacity', 'refused')) != counters['calls'] + counters['navy']:
        raise ValueError('Inconsistent schedule totals')
