#!/usr/bin/env python3
"""Disassemble single arm64 functions of the local game binary by symbol name, in milliseconds.

First run builds a sorted symbol index under .local/. Usage:
  disasm.py find REGEX [-n 40]     search demangled function names
  disasm.py show ADDR|REGEX        disassemble one function with call targets annotated
  disasm.py callers ADDR|REGEX     list functions containing a direct BL/B to the target
"""
import argparse
import bisect
import mmap
from pathlib import Path
import pickle
import re
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
EXE = (Path.home() / 'Library/Application Support/Steam/steamapps/common/Victoria 3'
       / 'binaries/victoria3.app/Contents/MacOS/victoria3')
INDEX = ROOT / '.local/symbols.pickle'
BASE = 0x100000000


def arm64_slice(data):
    magic, count = struct.unpack_from('>II', data)
    assert magic == 0xcafebabe
    for i in range(count):
        cpu, _, offset, size, _ = struct.unpack_from('>IIIII', data, 8 + i * 20)
        if cpu == 0x0100000c:
            return offset, size
    raise SystemExit('no arm64 slice')


def load():
    stat = EXE.stat()
    key = (stat.st_size, int(stat.st_mtime))
    if INDEX.exists():
        saved = pickle.loads(INDEX.read_bytes())
        if saved[0] == key:
            return saved[1:]
    with EXE.open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        off, _ = arm64_slice(m)
        ncmds, = struct.unpack_from('<I', m, off + 16)
        p, text = off + 32, None
        for _ in range(ncmds):
            cmd, size = struct.unpack_from('<II', m, p)
            if cmd == 0x19 and m[p + 8:p + 24].rstrip(b'\0') == b'__TEXT':
                text = struct.unpack_from('<QQ', m, p + 24)
            if cmd == 2:
                symoff, nsyms, stroff, strsize = struct.unpack_from('<IIII', m, p + 8)
            p += size
        strings = m[off + stroff:off + stroff + strsize]
        raw = m[off + symoff:off + symoff + nsyms * 16]
    end, found = text[0] + text[1], {}
    for strx, typ, sect, _, value in struct.iter_unpack('<IBBHQ', raw):
        if sect and not typ & 0xe0 and text[0] <= value < end:
            found.setdefault(value, strings[strx:strings.index(b'\0', strx)].decode())
    addrs = sorted(found)
    mangled = [found[a] for a in addrs]
    names = subprocess.run(['c++filt'], input='\n'.join(mangled), text=True,
                           capture_output=True, check=True).stdout.splitlines()
    assert len(names) == len(addrs)
    INDEX.parent.mkdir(exist_ok=True)
    INDEX.write_bytes(pickle.dumps((key, off, addrs, mangled, names)))
    return off, addrs, mangled, names


def resolve(arg, addrs, names):
    if re.fullmatch(r'(0x)?[0-9a-fA-F]{9,16}', arg):
        return bisect.bisect_right(addrs, int(arg, 16)) - 1
    hits = [i for i, n in enumerate(names) if re.search(arg, n)]
    exact = [i for i in hits if names[i].split('(')[0] == arg]
    hits = exact or hits
    if len(hits) != 1:
        for i in hits[:25]:
            print(f'{addrs[i]:x} {names[i][:200]}')
        raise SystemExit(f'{len(hits)} matches; use an address')
    return hits[0]


def show(i, off, addrs, names, limit):
    start, end = addrs[i], min(addrs[i + 1], addrs[i] + limit)
    with EXE.open('rb') as f:
        f.seek(off + start - BASE)
        words = struct.unpack(f'<{(end - start) // 4}I', f.read(end - start))
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / 'f.s'
        src.write_text('.text\n' + '\n'.join(f'.inst {w:#x}' if w & 0xffff0000 else f'.long {w:#x}' for w in words))
        subprocess.run(['clang', '-arch', 'arm64', '-c', src, '-o', src.with_suffix('.o')], check=True)
        text = subprocess.run(['xcrun', 'llvm-objdump', '-d', '--no-show-raw-insn', '--mattr=+v8.5a',
                               src.with_suffix('.o')], capture_output=True, text=True, check=True).stdout
    print(f'{start:x} {names[i]}  ({addrs[i + 1] - start} bytes)')
    for line in text.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\s+(.*)', line)
        if not m:
            continue
        pc, ins = start + int(m[1], 16), re.sub(r'\s*<[^>]*>', '', m[2]).replace('\t', ' ')
        w = words[(pc - start) // 4]
        if w & 0x7c000000 == 0x14000000:
            d = (w & 0x3ffffff) - ((w & 0x2000000) << 1)
            t = pc + d * 4
            j = bisect.bisect_right(addrs, t) - 1
            ins = ins.split()[0] + (f' {t:x}' if start <= t < end else f' {names[j][:150]}' + (f'+{t - addrs[j]:#x}' if t != addrs[j] else ''))
        else:
            ins = re.sub(r'\b0x([0-9a-f]+)$', lambda g: f'{start + int(g[1], 16):x}', ins) if re.match(r'(b\.|cbn?z|tbn?z)', ins) else ins
            if w & 0x9f000000 == 0x90000000:
                imm = ((w >> 5 & 0x7ffff) << 2) | (w >> 29 & 3)
                imm -= (imm & 0x100000) << 1
                ins = f'adrp x{w & 31}, {(pc & ~0xfff) + (imm << 12):x}'
        print(f'  {pc:x}: {ins}')


def callers(i, off, addrs, names):
    tool, source = ROOT / '.local/xref', Path(__file__).with_name('xref.c')
    if not tool.exists() or tool.stat().st_mtime < source.stat().st_mtime:
        subprocess.run(['clang', '-O2', source, '-o', tool], check=True)
    out = subprocess.run([tool, EXE, str(off), str(addrs[-1] - BASE & ~3), str(BASE), str(addrs[i])],
                         capture_output=True, text=True, check=True).stdout
    seen = {}
    for a in (int(x, 16) for x in out.split()):
        seen.setdefault(bisect.bisect_right(addrs, a) - 1, []).append(a)
    for j, at in seen.items():
        print(f'{addrs[j]:x} {names[j][:180]}  at {" ".join(f"{a:x}" for a in at[:6])}')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('command', choices=['find', 'show', 'callers'])
    p.add_argument('target')
    p.add_argument('-n', type=int, default=40)
    p.add_argument('--bytes', type=int, default=0x4000)
    o = p.parse_args()
    off, addrs, mangled, names = load()
    if o.command == 'find':
        hits = [i for i, n in enumerate(names) if re.search(o.target, n)]
        for i in hits[:o.n]:
            print(f'{addrs[i]:x} {addrs[i + 1] - addrs[i]:>6} {names[i][:220]}')
        print(len(hits), 'matches')
    elif o.command == 'show':
        show(resolve(o.target, addrs, names), off, addrs, names, o.bytes)
    else:
        callers(resolve(o.target, addrs, names), off, addrs, names)
