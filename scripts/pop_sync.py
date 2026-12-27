"""Observe native OOS events and validate selective workforce changes locally. No game writes."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import socket
from struct import Struct
import time
from uuid import uuid4

if __package__:
    from . import formation_compare, mp_compare, pop_delta
else:
    import formation_compare, mp_compare, pop_delta

FRAME = Struct('<cBI')
CONTEXT = Struct('<4s16sI32s')
COUNT = Struct('<I')
MAX_RANGES = 4096
SIGNAL = Struct('<4s5IQ32s')
REASONS = ('missing_peer', 'blocked_state_links', 'blocked_context', 'multiple_categories',
           'other_category', 'incomplete_categories')


def _peer(sock, data, host, transaction, linked=False):
    """One immutable local input and one private, single-use stream per endpoint."""
    with sock, sock.makefile('rb') as incoming:
        header, span, rows, queue, dead = pop_delta._parse(data)
        view = memoryview(data)
        sent = 0

        def exchange(tag, payload, expected=None):
            nonlocal sent
            n = len(payload) if expected is None else expected
            message = FRAME.pack(tag, host, len(payload)) + payload
            if host:
                sock.sendall(message)
            # Read only locally computed sizes. Reject wrong phase, direction and length.
            if incoming.read(FRAME.size) != FRAME.pack(tag, not host, n):
                raise ValueError('invalid population frame')
            reply = incoming.read(n)
            if len(reply) != n:
                raise ValueError('short population frame')
            if not host:
                sock.sendall(message)
            sent += len(message)
            return reply

        def finish(result, count):
            sock.shutdown(socket.SHUT_WR)
            if incoming.read(1):
                raise ValueError('trailing population frame')
            return result, count, sent

        context = CONTEXT.pack(b'VPS1', transaction, len(rows), sha256(header+queue).digest())
        if exchange(b'H', context) != context:
            raise ValueError('different transfer, date, seed, death queue or population size')
        if linked:
            # Keep the two sides separate so a moved boundary cannot pass the check.
            outside = sha256(view[:span.start]).digest() + sha256(view[span.stop:]).digest()
            if exchange(b'L', outside) != outside:
                raise ValueError('unverified_related_state')
        root = sha256(view[span]).digest()
        other = exchange(b'R', root)
        if root == other:
            return finish(data, 0)

        # Only descend into unequal ranges. Both ends derive the same row boundaries locally.
        keys = tuple(rows)
        pending = [(0, len(keys))]
        changed = []
        while pending:
            children = []
            for lo, hi in pending:
                if hi == lo+1:
                    changed.append(keys[lo])
                else:
                    step = (hi-lo+7)//8
                    children.extend((i, min(i+step, hi)) for i in range(lo, hi, step))
                if len(children) + len(changed) > MAX_RANGES:
                    raise ValueError('population divergence too broad')
            if not children:
                break
            probes = [sha256(view[rows[keys[a]].start:rows[keys[b-1]].stop]).digest()
                      for a,b in children]
            remote = exchange(b'B', b''.join(probes))
            pending = [r for i,r in enumerate(children) if probes[i] != remote[32*i:32*i+32]]

        fixed = sha256()
        values = bytearray()
        templates = {}
        for key in changed:
            if key in dead:
                raise ValueError('pending death')
            (left, right), count = pop_delta._workforce(data[rows[key]])
            fixed.update(left)
            fixed.update(right)
            if host:
                values.extend(COUNT.pack(count))
            else:
                templates[key] = left, right
        fingerprint = fixed.digest()
        if not changed or exchange(b'F', fingerprint) != fingerprint:
            raise ValueError('identity, order or non-workforce field changed')

        # Positions are agreed above. No IDs, text records or unchanged counts cross the stream.
        payload = exchange(b'W', values, 0 if host else COUNT.size*len(changed))
        if not host:
            edits = {key: left + str(count).encode('ascii') + right
                     for (key, (left, right)), (count,) in zip(templates.items(), COUNT.iter_unpack(payload))}
            data = pop_delta._replace(data, span, rows, dead, edits, other)
        target = root if host else other
        if exchange(b'A', target) != target:
            raise ValueError('population acknowledgement mismatch')
        return finish(data, len(changed))


def replay(client, host, *, transaction=None):
    """Return a new client image only after both peers finish the local protocol."""
    if not isinstance(client, bytes) or not isinstance(host, bytes):
        raise ValueError('immutable byte snapshots required')
    linked = transaction is not None
    tx = transaction if linked else uuid4().bytes
    a, b = socket.socketpair()
    with a, b, ThreadPoolExecutor(max_workers=1) as worker:
        a.settimeout(30)
        b.settimeout(30)
        sender = worker.submit(_peer, a, host, True, tx, linked)
        try:
            result, count, requested = _peer(b, client, False, tx, linked)
            _, offered, sent = sender.result()
        except OSError as error:
            raise ValueError('incomplete population transfer') from error
    if offered != count:
        raise ValueError('different population selections')
    return result, dict(changed=count, value_bytes=COUNT.size*count, wire_bytes=sent+requested)


def _one(paths):
    paths = list(paths)
    if not paths:
        raise FileNotFoundError()
    if len(paths) != 1 or paths[0].resolve() != paths[0].absolute():
        raise ValueError('ambiguous_evidence')
    return paths[0]


def _read(path, limit):
    before = path.stat()
    if not -2 <= time.time()-before.st_mtime <= 600:
        raise ValueError('expired_evidence')
    if not path.is_file() or not 0 < before.st_size <= limit:
        raise ValueError('invalid_size')
    with path.open('rb') as stream:
        data = stream.read(before.st_size+1)
    if len(data) != before.st_size or before.st_mtime_ns != path.stat().st_mtime_ns:
        raise ValueError('changing_evidence')
    return data


def _event(run, role, token):
    if not re.fullmatch('[0-9a-f]{32}', token) or token == '0'*32:
        raise ValueError('invalid_run')
    if role not in (1,2) or (os.name == 'nt' and not re.fullmatch('[a-zA-Z]:',run.absolute().drive)):
        raise ValueError('invalid_local_run')
    folder = _one(p for p in (run/'formation',run/'formation-trace') if p.exists())
    path = _one(folder.glob('pop-sync-*.bin'))
    raw = _read(path, SIGNAL.size)
    if path.name != f'pop-sync-{role}-0001.bin' or len(raw) != SIGNAL.size:
        raise ValueError('invalid_event')
    magic,side,hour,tick,n,code,gen,label = SIGNAL.unpack(raw)
    if (magic != b'VOS1' or side != role or not gen or label != token.encode() or n > 256 or
            code >= len(REASONS) or (side == 2 and (tick or n or code > 2)) or
            (side == 1 and (code == 1 or (code in (0,4) and n != 1) or (code == 3 and n < 2))) or
            (not code and (not 0 < hour <= 0x7fffffff or hour%6))):
        raise ValueError('invalid_event')
    return folder, dict(role=role, observed_hour=hour, sync_tick=tick, mismatches=n,
                        generation=gen, reason=REASONS[code], applied=False)


def observe(run, role, token):
    return _event(run, role, token)[1]


def _snapshot(run, hour):
    data = _read(_one((run/'oos').glob('*/*.oos')), 1 << 30)
    header = pop_delta.HEADER.match(data)
    date = header and mp_compare.stamp(header[0].split(b'\n',1)[0][5:].decode('ascii'))
    if not date or mp_compare.game_hour(date) != hour:
        raise ValueError('different_dump_hour')
    return data


class _Blocked(ValueError):
    def __init__(self, reasons, hours):
        super().__init__(reasons[0])
        self.report = dict(reason=reasons[0], blockers=reasons, applied=False,
                           client_hour=hours.get(1), host_hour=hours.get(2))


def paired(host, client, token):
    # A client can reject a multi-category OOS while the host is still advancing.
    events, hours, blockers = [], {}, []
    for role, run in ((1,client),(2,host)):
        try:
            folder, event = _event(run,role,token)
        except FileNotFoundError:
            continue
        events.append((folder,event))
        hours[role] = event['observed_hour']
        if event['reason'] != 'missing_peer':
            blockers.append(event['reason'])
    if len(hours) == 2 and hours[1] != hours[2]:
        blockers.append('different_event_hour')
    if blockers:
        raise _Blocked(blockers,hours)
    if len(events) != 2:
        raise FileNotFoundError()
    hour = hours[1]
    clocks = []
    for folder, event in events:
        ticks = formation_compare.tick_rows(folder,event['role'],event['generation'])
        if not ticks or max(ticks) != hour:
            raise ValueError('different_event_hour')
        # tick_rows deliberately filters older sessions. Never accept a superseded one.
        last = max(folder.glob('tick-counts-*.bin'))
        row = formation_compare.TICK
        tail = _read(last,4096*row.size)
        if len(tail)%row.size or row.unpack_from(tail,-row.size)[:3] != (event['generation'],hour,event['role']):
            raise ValueError('superseded_event')
        clocks.append(ticks)
    # Counters can reconverge. Reject partial windows and any earlier difference.
    if clocks[0].keys() != clocks[1].keys():
        raise ValueError('different_tick_window')
    if clocks[0] != clocks[1]:
        raise ValueError('different_tick_counters')
    source = _snapshot(host,hour)
    image, stats = replay(_snapshot(client,hour), source, transaction=bytes.fromhex(token))
    if not stats['changed'] or image != source:
        raise ValueError('no_verified_delta')
    return dict(reason='blocked_no_commit', observed_hour=hour, applied=False, **stats)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('paths', type=Path, nargs='*', metavar='DUMP')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--watch', type=Path, metavar='RUN')
    mode.add_argument('--paired', type=Path, nargs=2, metavar=('HOST_RUN','CLIENT_RUN'))
    parser.add_argument('--role', choices=('host','client'))
    parser.add_argument('--wait', type=int, default=0, metavar='SECONDS')
    args = parser.parse_args()
    if not args.watch and not args.paired:
        if len(args.paths)!=2 or args.role or args.wait:
            parser.error('expected CLIENT_DUMP HOST_DUMP')
        return replay(*(p.read_bytes() for p in args.paths))[1]
    if args.paths or bool(args.role)!=bool(args.watch) or not 0 <= args.wait <= 3600:
        parser.error('use --role only with --watch and --wait from 0 to 3600')
    token = os.environ.get('VC_POP_SYNC_RUN','')
    deadline = time.monotonic() + args.wait
    while True:
        try:
            if args.watch:
                return observe(args.watch,2 if args.role=='host' else 1,token)
            return paired(*args.paired,token)
        except (FileNotFoundError,PermissionError):
            if time.monotonic() >= deadline:
                return dict(reason='missing_evidence', applied=False)
            time.sleep(0.2)
        except _Blocked as error:
            return error.report
        except ValueError as error:
            return dict(reason=str(error), applied=False)
        except OSError:
            return dict(reason='unreadable_evidence', applied=False)


if __name__ == '__main__':
    print(json.dumps(main()))
