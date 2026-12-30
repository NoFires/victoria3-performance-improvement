"""Build a relocatable, offline population projection of either public text fixture."""

import argparse
import hashlib
import mmap
from pathlib import Path
import struct
import zipfile

from benchmark import INPUT_HASH, WAR_HASH


HEADER = struct.Struct('<4sIII32s32s')
HOT = struct.Struct('<4I')  # V3Pop with the state row's file offset as the grouping key.
STATE = struct.Struct('<I')
BUILDING = struct.Struct('<3I')
COLD = struct.Struct('<IHH')  # Full pop ID, culture, one-based workplace row (zero is absent).
RAW = struct.Struct('<6Iq')  # Pops precede states and buildings in both fixtures.


def _lines(source, digest):
    tail = b''
    while chunk := source.read(64 * 1024):
        digest.update(chunk)
        lines = (tail + chunk).split(b'\n')
        tail = lines.pop()
        yield from lines
    if tail:
        yield tail


def _table(lines, tag):
    marker = tag + b'={'
    for line in lines:
        if line == marker:
            break
    if next(lines, None) != b'\tdatabase={':
        raise ValueError(f'Missing {tag!r} database')
    for line in lines:
        if line == b'\t}':
            return
        key, _, value = line.partition(b'=')
        if value == b'none':
            continue
        if not key.isdigit() or value != b'{':
            raise ValueError(f'Invalid {tag!r} row')
        fields = {}
        for line in lines:
            if line == b'}':
                break
            if line.startswith(b'\t'):
                name, _, value = line[1:].partition(b'=')
                if name in (b'location', b'culture', b'workforce', b'dependents', b'num_literate',
                            b'workplace', b'state', b'levels'):
                    fields[name] = int(value)
        yield int(key), fields
    raise ValueError(f'Unclosed {tag!r} database')


def _dead(lines):
    dead = set()
    for line in lines:
        if line == b'}':
            return dead
        if line.startswith(b'\t\t\t\tobject='):
            dead.add(int(line.split(b'=')[1]))
    raise ValueError('Unclosed object manager')


def project(source, expected):
    digest = hashlib.sha256()
    lines = _lines(source, digest)
    data = bytearray(HEADER.size)
    for key, f in _table(lines, b'pops'):
        data.extend(RAW.pack(key, f[b'location'], f[b'culture'], f.get(b'workforce', 0),
                             f.get(b'dependents', 0), f.get(b'num_literate', 0), f.get(b'workplace', -1)))
    dead = _dead(lines)
    states = [key for key, _ in _table(lines, b'states')]
    removed = _dead(lines)
    states = [key for key in states if key not in removed]
    buildings = bytearray()
    for key, f in _table(lines, b'building_manager'):
        buildings.extend(BUILDING.pack(key, f[b'state'], f.get(b'levels', 0)))
    removed = _dead(lines)
    # The last chunk was hashed before yielding its first line.
    lines.close()
    while chunk := source.read(256 * 1024):
        digest.update(chunk)
    if digest.digest() != expected:
        raise ValueError('Unexpected public text save')

    count = sum(row[0] not in dead for row in RAW.iter_unpack(memoryview(data)[HEADER.size:]))
    start = HEADER.size + count * HOT.size
    offsets = {key: start + i * STATE.size for i, key in enumerate(states)}
    tail = bytearray()
    for key in states:
        tail.extend(STATE.pack(key))
    jobs = {-1: 0}
    for key, state, level in BUILDING.iter_unpack(buildings):
        if key in removed:
            continue
        if state not in offsets or key in jobs:
            raise ValueError('Invalid building reference or ID')
        jobs[key] = len(jobs)
        tail.extend(BUILDING.pack(key, offsets[state], level))
    if not count or len(jobs) > 65536 or start + len(tail) + count * COLD.size >= 2**32:
        raise ValueError('Unsupported snapshot dimensions')

    # Compact forwards. Each hot row fits inside the raw row just consumed.
    pos = HEADER.size
    for key, state, culture, workforce, dependents, literate, job in RAW.iter_unpack(memoryview(data)[HEADER.size:]):
        if key in dead:
            continue
        if state not in offsets or job not in jobs or culture > 65535 or literate > workforce:
            raise ValueError('Invalid population reference or field')
        HOT.pack_into(data, pos, offsets[state], workforce, dependents, literate)
        tail.extend(COLD.pack(key, culture, jobs[job]))
        pos += HOT.size
    data[pos:] = tail
    checksum = hashlib.sha256(memoryview(data)[HEADER.size:]).digest()
    HEADER.pack_into(data, 0, b'V3C2', len(states), len(jobs) - 1, count, expected, checksum)
    return data


def validate(data, expected):
    if len(data) < HEADER.size:
        raise ValueError('Truncated snapshot header')
    magic, n, m, k, source, checksum = HEADER.unpack_from(data)
    start = HEADER.size + k * HOT.size
    middle = start + n * STATE.size
    end = middle + m * BUILDING.size
    if (magic != b'V3C2' or source != expected or not n or not k or m > 65535
            or end + k * COLD.size != len(data) or len(data) >= 2**32
            or hashlib.sha256(memoryview(data)[HEADER.size:]).digest() != checksum):
        raise ValueError('Invalid snapshot header, length or digest')
    states = range(start, middle, STATE.size)
    ids = {STATE.unpack_from(data, pos)[0] for pos in states}
    if len(ids) != n or 0xffffffff in ids:
        raise ValueError('Invalid state ID')
    for pos in range(middle, end, BUILDING.size):
        if BUILDING.unpack_from(data, pos)[1] not in states:
            raise ValueError('Invalid building state')
    for i in range(k):
        state, workforce, _, literate = HOT.unpack_from(data, HEADER.size + i * HOT.size)
        job = COLD.unpack_from(data, end + i * COLD.size)[2]
        if state not in states or literate > workforce or job > m:
            raise ValueError('Invalid population row')
        if job and BUILDING.unpack_from(data, middle + (job - 1) * BUILDING.size)[1] != state:
            raise ValueError('Workplace in another state')
    return n, m, k


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('year', type=int, choices=(1894, 1902))
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    expected = bytes.fromhex({1894: INPUT_HASH, 1902: WAR_HASH[1]}[args.year])
    archive = Path(__file__).resolve().parents[1] / 'docs' / 'save' / f'{args.year}.zip'
    with zipfile.ZipFile(archive) as z, z.open(f'{args.year}.v3') as source:
        data = project(source, expected)
    validate(data, expected)
    with args.output.open('x+b') as output:
        output.write(data)
        output.flush()
        del data
        with mmap.mmap(output.fileno(), 0, access=mmap.ACCESS_READ) as mapped:
            n, m, k = validate(mapped, expected)
            print(f'states={n} buildings={m} pops={k} bytes={len(mapped)} sha256={hashlib.sha256(mapped).hexdigest()}')
