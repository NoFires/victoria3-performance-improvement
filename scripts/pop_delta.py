"""Offline only. Replay changes to existing workforce counts in same-hour native text dumps."""
from hashlib import sha256
import re

ROW = re.compile(rb"(0|[1-9][0-9]{0,9})=(none\n|\{\n(?:\t[^\n]*\n)*}\n)")
FIELD = re.compile(rb"\n\t([^\t=\n]+)=")
BRACE = re.compile(rb"[{}]")
WORKFORCE = re.compile(rb"\d+={\n\ttype=\w+\n\tworkforce=([1-9]\d{0,9})\n")
DATE = rb"\d{4}\.\d{1,2}\.\d{1,2}(?:\.(?:0|6|12|18))?"
HEADER = re.compile(rb"date=" + DATE + rb'\nseed=\d+\n(?:custom_rng_seed="[^"\n]*"\n)?')
QUEUE = re.compile(rb"\n\tdead_objects={\n\t\tdead_objects={"
                   rb"(?: {\n\t\t\t\tobject=(?:0|[1-9][0-9]{0,9})\n\t\t\t\tdeath_date=" + DATE +
                   rb"\n\t\t\t})* }\n\t}\n")


def _key(row):
    if not row:
        raise ValueError("malformed object")
    key = int(row[1])
    fields = FIELD.findall(row.string, row.start(), row.end())
    if key >= 0xffffffff or len(fields) != len(set(fields)):
        raise ValueError("invalid or ambiguous key")
    depth = 0
    for brace in BRACE.findall(row.string, row.start(2)+1, row.end(2)-2):
        depth += 1 if brace == b"{" else -1
        if depth < 0:
            raise ValueError("premature closing brace")
    if depth:
        raise ValueError("unclosed nested object")
    return key


def _parse(data):
    header = HEADER.match(data)
    if (not header or b"\ndate=" in data or data.count(b"\nseed=") != 1 or
            data.count(b"\ncustom_rng_seed=") != header[0].count(b"\ncustom_rng_seed=")):
        raise ValueError("missing or ambiguous date or seed")
    if data.count(b"\npops={\n") != 1:
        raise ValueError("missing or ambiguous pops")
    start = data.index(b"\npops={\n")
    end = re.compile(rb"\n}\n(?=[a-zA-Z_]|\Z)").search(data, start)
    if not end or data.count(b"\n\tdatabase=", start, end.start()) != 1:
        raise ValueError("missing or ambiguous database")
    marker = b"\n\tdatabase={\n"
    first = pos = data.index(marker, start, end.start()) + len(marker)
    rows = {}
    while not data.startswith(b"\t}\n", pos):
        row = ROW.match(data, pos, end.start())
        key = _key(row)
        if key in rows:
            raise ValueError("duplicate ID")
        rows[key] = slice(pos, row.end())
        pos = row.end()
    if not rows:
        raise ValueError("empty database")
    queue = QUEUE.search(data, pos, end.start()+1)
    # The native queue has one outer dead_objects block and one nested list.
    if data.count(b"\tdead_objects=", start, end.start()) != (2 if queue else 0):
        raise ValueError("malformed or ambiguous death queue")
    raw = queue[0] if queue else b""
    ids = re.findall(rb"\tobject=(\d+)\n", raw)
    dead = set(map(int, ids))
    if len(ids) != len(dead) or any(i not in rows or data[rows[i]].endswith(b"=none\n") for i in dead):
        raise ValueError("invalid or duplicate dead ID")
    return header[0], slice(first, pos), rows, raw, dead


def pops(data):
    header, span, rows, _, _ = _parse(data)
    return header.partition(b"\n")[0], span, rows


def _workforce(row):
    # A full ID can be reused. Keep everything except the native workforce digits identical.
    match = WORKFORCE.match(row)
    if not match or (count := int(match[1])) > 0x7fffffff:
        raise ValueError("expected an existing positive workforce count")
    return (row[:match.start(1)], row[match.end(1):]), count


def delta(base, target):
    header, span, old, queue, dead = _parse(base)
    if base == target:
        return sha256(base).digest(), sha256(memoryview(base)[span]).digest(), {}
    other, span, new, pending, _ = _parse(target)
    if header != other or queue != pending or len(old) != len(new):
        raise ValueError("different date, seed, death queue, IDs or order")
    changes = {}
    for (key, left), (other_key, right) in zip(old.items(), new.items()):
        if key != other_key:
            raise ValueError("different IDs or order")
        before, after = base[left], target[right]
        if before != after:
            if key in dead or _workforce(before)[0] != _workforce(after)[0]:
                raise ValueError("only live workforce counts may change")
            changes[key] = after
    return sha256(base).digest(), sha256(memoryview(target)[span]).digest(), changes


def apply(base, patch):
    before, after, changes = patch
    if sha256(base).digest() != before:
        raise ValueError("wrong baseline")
    _, span, rows, _, dead = _parse(base)
    return _replace(base, span, rows, dead, changes, after)


def _replace(base, span, rows, dead, changes, after):
    if not changes.keys() <= rows.keys():
        raise ValueError("unknown ID")
    if not changes:
        if sha256(memoryview(base)[span]).digest() != after:
            raise ValueError("wrong result")
        return base
    parts, pos, source = [], 0, memoryview(base)
    for key in sorted(changes, key=lambda k: rows[k].start):
        row = changes[key]
        if (key in dead or _key(ROW.fullmatch(row)) != key
                or _workforce(base[rows[key]])[0] != _workforce(row)[0]):
            raise ValueError("only live workforce counts may change")
        parts.extend((source[pos:rows[key].start], row))
        pos = rows[key].stop
    parts.append(source[pos:])
    result = b"".join(parts)
    end = span.stop + len(result) - len(base)
    if sha256(memoryview(result)[span.start:end]).digest() != after:
        raise ValueError("wrong result")
    return result
