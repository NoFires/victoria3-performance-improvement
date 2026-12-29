#!/usr/bin/env python3
"""Compare two bench.py run directories: timing, then the content of the final autosaves.

Normal saves are a header followed by a ZIP: the uncompressed members are compared, never the raw
file, because compression metadata may differ. -debug_mode writes plain text: every byte is
compared except the wall-clock time of the save and the header checksum that covers it.
Exit status: 0 identical, 1 different, 2 an autosave is missing or unreadable.
"""
import argparse
import hashlib
import io
from itertools import zip_longest
import json
from pathlib import Path
import re
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
from benchmark_save import read_date  # noqa: E402

CHUNK = 1 << 20
SHOWN = 8  # differing offsets listed per member


def load_result(run):
    path = run / 'result.json'
    return json.loads(path.read_text()) if path.is_file() else {}


def final_save(run):
    saves = sorted((run / 'save games').glob('autosave*.v3'), key=lambda f: f.stat().st_mtime)
    return saves[-1] if saves else None  # the same choice bench.py makes


def digest(path):
    sha = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(CHUNK), b''):
            sha.update(block)
    return sha.hexdigest()


def timing(a, b):
    first, second = load_result(a), load_result(b)
    print(f'{"":<14}{"A":>16}{"B":>16}')
    for key in ('exit', 'ticks', 'seconds', 'days_per_s', 'cpu_s'):
        print(f'{key:<14}{str(first.get(key, "-")):>16}{str(second.get(key, "-")):>16}')
    if first.get('seconds') and second.get('seconds'):
        print(f'speedup B over A: {first["seconds"] / second["seconds"]:.3f}x wall', end='')
        if first.get('cpu_s') and second.get('cpu_s'):
            print(f', CPU time B/A {second["cpu_s"] / first["cpu_s"]:.3f}', end='')
        print()
        days = [round(r['seconds'] * r['days_per_s']) for r in (first, second)]
        if abs(days[0] - days[1]) > 1:
            print(f'WARNING: the runs measured different windows ({days[0]} and {days[1]} days)')
    else:
        print('speedup: unavailable (a run did not finish its measurement window)')

    def tick(entry):
        return f'{entry[0]:>6.2f}s  {entry[1]}' if entry else ''
    print(f'\nslowest ticks {"A":<24}B')
    for x, y in zip_longest(first.get('slowest_ticks', []), second.get('slowest_ticks', [])):
        print(f'{"":<14}{tick(x):<24}{tick(y)}')

    inputs = [run / 'save games/input.v3' for run in (a, b)]
    if all(p.is_file() for p in inputs) and digest(inputs[0]) != digest(inputs[1]):
        print('WARNING: the two runs started from different input saves')


def compare_streams(a, b):
    """Returns (sha A, sha B, number of differing bytes, first differing offsets)."""
    hashes = hashlib.sha256(), hashlib.sha256()
    differing, offsets, position, tail_noted = 0, [], 0, False
    while True:
        x, y = a.read(CHUNK), b.read(CHUNK)
        if not x and not y:
            break
        hashes[0].update(x)
        hashes[1].update(y)
        if x != y:
            common = min(len(x), len(y))
            xor = (int.from_bytes(x[:common], 'big') ^ int.from_bytes(y[:common], 'big')).to_bytes(common, 'big')
            differing += common - xor.count(0) + abs(len(x) - len(y))
            for match in re.finditer(rb'[^\x00]', xor):
                if len(offsets) >= SHOWN:
                    break
                offsets.append(position + match.start())
            if len(x) != len(y) and not tail_noted and len(offsets) < SHOWN:
                offsets.append(position + common)
                tail_noted = True
        position += CHUNK
    return hashes[0].hexdigest(), hashes[1].hexdigest(), differing, offsets


def report(name, a, b, sizes):
    sha_a, sha_b, differing, offsets = compare_streams(a, b)
    if sha_a == sha_b:
        print(f'  {name:<14}identical  {sizes[0]} bytes  sha256 {sha_a[:16]}')
        return True
    print(f'  {name:<14}DIFFERENT  sizes {sizes[0]} / {sizes[1]}, {differing} differing bytes')
    print(f'  {"":<14}sha256 {sha_a[:16]} / {sha_b[:16]}')
    print(f'  {"":<14}first offsets: {", ".join(map(str, offsets))}')
    return False


class Save:
    def __init__(self, path):
        self.path, self.zip, self.members, head = path, None, {}, b''
        if zipfile.is_zipfile(path):
            self.zip = zipfile.ZipFile(path)
            self.members = {i.filename: i for i in self.zip.infolist()}
            with path.open('rb') as f:
                head = f.read(min(i.header_offset for i in self.members.values()))
        self.line, _, self.meta = head.partition(b'\n')


def without_clock(path):
    """Opens a plain-text save with its checksum and real-world timestamps blanked."""
    f = path.open('rb')
    head = f.read(CHUNK)
    blank = lambda m: m[1] + b'0' * len(m[2])
    head = re.sub(rb'^(SAV\d{4})([0-9a-f]{8})', blank, head)
    head = re.sub(rb'(\n\s*(?:packed_date_time|real_date)=)([\d.]+)', blank, head)
    return Chained(head, f)


class Chained:
    """The edited first chunk, then the rest of the file, always in CHUNK sized reads."""

    def __init__(self, head, rest):
        self.head, self.rest = head, rest

    def read(self, size):
        head, self.head = self.head, b''
        return head or self.rest.read(size)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.rest.close()


def compare_saves(a, b):
    first, second = Save(a), Save(b)
    if not first.zip or not second.zip:
        print('  plain-text saves; ignoring the wall-clock time and the header checksum')
        with without_clock(a) as x, without_clock(b) as y:
            return report('<file>', x, y, (a.stat().st_size, b.stat().st_size)), True
    print(f'  {"header line":<14}' + ('identical' if first.line == second.line
                                      else f'differs: {first.line!r} / {second.line!r}'))
    meta = report('header meta', io.BytesIO(first.meta), io.BytesIO(second.meta), (len(first.meta), len(second.meta)))
    same = True
    for name in sorted(first.members.keys() | second.members.keys()):
        if name not in first.members or name not in second.members:
            print(f'  {name:<14}only in {"A" if name in first.members else "B"}')
            same = False
            continue
        with first.zip.open(name) as x, second.zip.open(name) as y:
            same &= report(name, x, y, (first.members[name].file_size, second.members[name].file_size))
    return same, meta


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('a', type=Path, help='baseline run directory')
    p.add_argument('b', type=Path, help='run directory to compare with it')
    o = p.parse_args()
    for run in (o.a, o.b):
        if not run.is_dir():
            p.error(f'{run} is not a directory')
    print(f'A = {o.a}\nB = {o.b}\n')
    timing(o.a, o.b)

    saves = [final_save(o.a), final_save(o.b)]
    print('\nfinal autosaves')
    if not all(saves):
        print('  missing in ' + ' and '.join(n for n, s in zip('AB', saves) if not s))
        return 2
    try:
        dates = [read_date(s) for s in saves]
        print(f'  A {saves[0].name}  {dates[0]:%Y-%m-%d %H}h  {saves[0].stat().st_size} bytes on disk')
        print(f'  B {saves[1].name}  {dates[1]:%Y-%m-%d %H}h  {saves[1].stat().st_size} bytes on disk')
        print('  in-game date: ' + ('same' if dates[0] == dates[1] else 'DIFFERENT'))
        same, meta = compare_saves(*saves)
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        print(f'  cannot read: {error}')
        return 2
    verdict = 'IDENTICAL' if same else 'DIFFERENT'
    print(f'contents: {verdict}' + ('' if meta else ' (ZIP members; the metadata before the ZIP differs)'))
    return 0 if same and dates[0] == dates[1] else 1


if __name__ == '__main__':
    sys.exit(main())
