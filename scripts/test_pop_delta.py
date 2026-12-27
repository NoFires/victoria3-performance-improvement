import hashlib
import os
from pathlib import Path
import socket
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

if __package__:
    from . import pop_delta, pop_sync
    from .pop_delta import apply, delta, pops
else:
    import pop_delta, pop_sync
    from pop_delta import apply, delta, pops


def dump(rows, queue=b""):
    return (b'date=1879.3.15.6\nseed=123\ncustom_rng_seed=""\n'
            b"pops={\n\tcache={\n7={\n\t\tindex=7\n}\n\t}\n\tdatabase={\n" +
            rows + b"\t}\n\tpop_weight_randomizer=47\n" + queue + b"}\nother={\n}\n")


def dead(*ids):
    entries = b" ".join(b"{\n\t\t\t\tobject=%d\n\t\t\t\tdeath_date=1879.3.11\n\t\t\t}" % key for key in ids)
    return b"\tdead_objects={\n\t\tdead_objects={ " + entries + b" }\n\t}\n"


class Test(unittest.TestCase):
    first = b"7={\n\ttype=laborers\n\tworkforce=1\n\tlocation=2\n\tculture=3\n\treligion=orthodox\n\tx=1\n}\n"
    second = (b"16777223={\n\ttype=engineers\n\tworkforce=4\n\tlocation=2\n\tculture=3\n"
              b"\tworkplace=5\n\treligion=orthodox\n\ty={\n\t\tz=1\n\t}\n}\n")
    rows = first + second + b"3=none\n"
    base = dump(rows)

    def test_only_changed_full_id(self):
        self.assertEqual(list(pops(self.base+b"pops=12\n")[2]), [7, 16777223, 3])
        wanted = self.base.replace(b"workforce=4", b"workforce=12345")
        patch = delta(self.base, wanted.replace(b"index=7", b"index=0").replace(b"other=", b"else="))
        self.assertEqual(list(patch[-1]), [16777223])
        self.assertEqual(apply(self.base, patch), wanted)
        self.assertFalse(delta(self.base, self.base)[-1])
        with self.assertRaises(ValueError):
            apply(self.base.replace(b"other", b"extra"), patch)
        patch[-1][16777223] = patch[-1][16777223].replace(b"workforce=12345", b"workforce=3")
        with self.assertRaises(ValueError):
            apply(self.base, patch)

    def test_only_workforce_in_both_stages(self):
        for old, new in ((b"engineers", b"laborers"), (b"location=2", b"location=8"),
                         (b"culture=3", b"culture=8"), (b"orthodox", b"protestant"),
                         (b"workplace=5", b"workplace=8"), (b"\tworkplace=5\n", b""),
                         (b"z=1", b"z=9"), (b"z=1", b"z=1\n\t\tother=8"),
                         (b"location=2\n\tculture=3", b"culture=3\n\tlocation=2"),
                         (b"workforce=4", b"workforce=0"), (b"workforce=4", b"workforce=-1"),
                         (b"workforce=4", b"workforce=01"), (b"workforce=4", b"workforce=2147483648")):
            row = self.second.replace(old, new).replace(b"workforce=4", b"workforce=6")
            rows = self.rows.replace(self.second, row)
            with self.subTest(new=new), self.assertRaises(ValueError):
                delta(self.base, dump(rows))
            patch = (hashlib.sha256(self.base).digest(), hashlib.sha256(rows).digest(), {16777223: row})
            with self.subTest(forged=new), self.assertRaises(ValueError):
                apply(self.base, patch)

    def test_reject(self):
        for bad in (self.base.replace(b".15.6", b".15.12"), b"date=1879.3.15.6\n"+self.base,
                    self.base.replace(b"seed=123", b"seed=124"), self.base.replace(b'""', b'"other"'),
                    self.base.replace(b"seed=123\n", b""), self.base+b"seed=123\n",
                    self.base+self.base[17:], self.base.replace(b"\tdatabase={", b"\tdatabase={\n\t}\n\tdatabase={"),
                    dump(self.rows.replace(b"16777223=", b"7=")), dump(self.rows.replace(b"7={", b"07={")),
                    dump(self.rows.replace(b"x=1", b"x=1\n\tx=2")), dump(self.rows.replace(b"x=1\n}", b"x=1")),
                    dump(self.rows+b"8=none\n"), dump(self.rows.replace(b"3=none\n", b"")),
                    dump(self.rows.replace(b"3=none", b"3={\n\tx=1\n}")),
                    dump(self.rows.replace(b"3=none", b"4294967296=none")),
                    dump(self.rows.replace(b"3=none", b"4=none"))):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                delta(self.base, bad)

    def test_dead_ids(self):
        base = dump(self.rows, dead(7))
        live = base.replace(b"workforce=4", b"workforce=123")
        self.assertEqual(apply(base, delta(base, live)), live)
        changed = self.first.replace(b"workforce=1", b"workforce=2")
        for bad in (self.base, dump(self.rows, dead(16777223)), base.replace(b"3.11", b"3.12"),
                    base.replace(self.first, changed)):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                delta(base, bad)
        patch = (hashlib.sha256(base).digest(), hashlib.sha256(self.rows.replace(self.first, changed)).digest(),
                 {7: changed})
        with self.assertRaises(ValueError):
            apply(base, patch)

    def test_ambiguous_queue(self):
        for queue in (dead(7, 7), dead(7)+dead(16777223), dead(3), dead(42),
                      dead(7).replace(b"\tdead_objects={\n", b""),
                      dead(7).replace(b"object=7", b"object=7\n\t\t\t\tobject=16777223")):
            with self.subTest(queue=queue), self.assertRaises(ValueError):
                pops(dump(self.rows, queue))

    def test_invalid_entities(self):
        for rows in (self.rows.replace(b"16777223=", b"4294967295="),
                     self.rows.replace(b"z=1", b"z={"), self.rows.replace(b"x=1", b"x=} {")):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                pops(dump(rows))

    def test_malformed_replacement(self):
        old = self.first
        for row in (b"", b"7=none\n", b"8={\n\tx=2\n}\n", old+old, old.replace(b"x=1", b"x=1\n\tx=2"),
                    old.replace(b"x=1", b"x={")):
            patch = (hashlib.sha256(self.base).digest(),
                     hashlib.sha256(self.rows.replace(old, row)).digest(), {7: row})
            with self.subTest(row=row), self.assertRaises(ValueError):
                apply(self.base, patch)

    def test_no_updates(self):
        with patch.object(pop_delta, '_parse', wraps=pop_delta._parse) as parse:
            change = delta(self.base, bytes(bytearray(self.base)))
            self.assertEqual(parse.call_count, 1)
        self.assertFalse(change[-1])
        self.assertIs(apply(self.base, change), self.base)
        with self.assertRaises(ValueError):
            apply(self.base, (change[0], bytes(32), {}))
        with self.assertRaises(ValueError):
            delta(b'bad', b'bad')

    def test_sparse_reversed_patch_order(self):
        target = self.base.replace(b'workforce=1', b'workforce=1000').replace(b'workforce=4', b'workforce=21')
        before, after, rows = delta(self.base, target)
        self.assertEqual(apply(self.base, (before, after, dict(reversed(rows.items())))), target)

    def test_two_peers(self):
        rows = b''.join(self.first.replace(b'7={', b'%d={' % i) for i in range(4097))
        client = dump(rows)
        result, stats = pop_sync.replay(client, client)
        self.assertIs(result, client)
        self.assertEqual(stats['changed'], 0)
        self.assertEqual(stats['value_bytes'], 0)
        target = client
        for i in (0, 154, 4096):
            row = self.first.replace(b'7={', b'%d={' % i)
            target = target.replace(b'\n'+row, b'\n'+row.replace(b'workforce=1', b'workforce=2147483647'))
        result, stats = pop_sync.replay(client, target.replace(b'other=', b'else='))
        self.assertEqual(result, target)
        self.assertEqual(stats['changed'], 3)
        self.assertEqual(stats['value_bytes'], 12)
        self.assertLess(stats['wire_bytes'], len(rows)//10)

    def test_peer_rejects_other_changes(self):
        for host in (self.base.replace(b'seed=123', b'seed=321'),
                     self.base.replace(b'culture=3', b'culture=4'),
                     self.base.replace(b'workforce=4', b'workforce=0'),
                     dump(self.rows, dead(7)), dump(self.second+self.first+b'3=none\n')):
            with self.assertRaises(ValueError):
                pop_sync.replay(self.base, host)
        base = dump(self.rows, dead(7))
        with self.assertRaises(ValueError):
            pop_sync.replay(base, base.replace(b'workforce=1', b'workforce=9'))

    def test_bad_or_incomplete_transfer(self):
        target = self.base.replace(b'workforce=4', b'workforce=8')
        send = socket.socket.sendall
        for tag, corrupt in ((b'H', lambda m: m[:10]+bytes(16)+m[26:]),
                             (b'B', lambda m: m[:2]+b'\xff'*4+m[6:]),
                             (b'W', lambda m: m[:-4]+b'\x09\0\0\0'),
                             (b'W', lambda m: m+m),
                             (b'W', lambda m: m[:-1]),
                             (b'A', lambda m: m+b'\0'),
                             (b'A', lambda m: m[:-1])):
            def transmit(sock, message):
                if message[:2] == tag+b'\x01':
                    altered = corrupt(message)
                    send(sock, altered)
                    if len(altered) < len(message):
                        sock.shutdown(socket.SHUT_WR)
                else:
                    send(sock, message)
            with self.subTest(tag=tag), patch.object(socket.socket, 'sendall', transmit):
                with self.assertRaises(ValueError):
                    pop_sync.replay(self.base, target)
        with patch.object(pop_sync, 'MAX_RANGES', 2), self.assertRaises(ValueError):
            pop_sync.replay(self.base, target)
        with self.assertRaises(ValueError):
            pop_sync.replay(bytearray(self.base), target)

    def test_duplicate_final_frame_in_either_direction(self):
        send = socket.socket.sendall
        for tag, host in ((b'R', self.base), (b'A', self.base.replace(b'workforce=4', b'workforce=8'))):
            for role in (0, 1):
                def duplicate(sock, message):
                    send(sock, message*2 if message[:2] == tag+bytes([role]) else message)
                with self.subTest(tag=tag, role=role), patch.object(socket.socket, 'sendall', duplicate):
                    with self.assertRaises(ValueError):
                        pop_sync.replay(self.base, host)


class NativeEvents(unittest.TestCase):
    token = '1234abcd'*4

    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name).resolve()  # Windows TEMP may have DOS short-name components.
        self.host = root/'host'
        self.client = root/'client'
        self.hour = pop_sync.mp_compare.game_hour(pop_sync.mp_compare.stamp('1879.3.15.6'))
        for side, run, trace, gen in [(1,self.client,'formation',9),(2,self.host,'formation-trace',7)]:
            folder = run/trace
            folder.mkdir(parents=True)
            dump_dir = run/'oos'/'sample'
            dump_dir.mkdir(parents=True)
            data = Test.base if side==1 else Test.base.replace(b'workforce=4',b'workforce=13')
            (dump_dir/'sample.oos').write_bytes(data)
            (folder/'tick-counts-0000.bin').write_bytes(
                pop_sync.formation_compare.TICK.pack(gen,self.hour,side,123,11,12,13,14,0))
            (folder/f'pop-sync-{side}-0001.bin').write_bytes(pop_sync.SIGNAL.pack(
                b'VOS1',side,self.hour,50 if side==1 else 0,2-side,0,gen,self.token.encode()))
        self.event = self.client/'formation'/'pop-sync-1-0001.bin'

    def test_same_run_different_generations(self):
        original = (self.client/'oos'/'sample'/'sample.oos').read_bytes()
        result = pop_sync.paired(self.host,self.client,self.token)
        self.assertEqual((result['changed'],result['value_bytes']), (1,4))
        self.assertEqual(result['reason'],'blocked_no_commit')
        self.assertEqual((self.client/'oos'/'sample'/'sample.oos').read_bytes(),original)
        self.assertEqual(pop_sync.observe(self.client,1,self.token)['reason'],'missing_peer')

    def test_reject_signal(self):
        raw = self.event.read_bytes()
        for k,v in [(0,b'XXX0'),(1,2),(2,self.hour-6),(4,2),(5,3),(5,4),(5,2),(5,5),(6,7),(7,b'0'*32)]:
            row=list(pop_sync.SIGNAL.unpack(raw))
            row[k]=v
            self.event.write_bytes(pop_sync.SIGNAL.pack(*row))
            with self.subTest(k=k,v=v), self.assertRaises(ValueError):
                pop_sync.paired(self.host,self.client,self.token)
        self.event.write_bytes(raw+b'X')
        with self.assertRaises(ValueError):
            pop_sync.paired(self.host,self.client,self.token)
        self.event.write_bytes(raw)
        os.utime(self.event,(1,1))
        with self.assertRaises(ValueError):
            pop_sync.paired(self.host,self.client,self.token)
        self.event.unlink()
        with self.assertRaises(FileNotFoundError):
            pop_sync.observe(self.client,1,self.token)

    def test_reject_bad_scope_before_replay(self):
        host = self.host/'formation-trace'/'pop-sync-2-0001.bin'
        raw = host.read_bytes()
        row=list(pop_sync.SIGNAL.unpack(raw))
        row[5]=1
        host.write_bytes(pop_sync.SIGNAL.pack(*row))
        with patch.object(pop_sync,'replay',side_effect=AssertionError):
            with self.assertRaisesRegex(ValueError,'state_links'):
                pop_sync.paired(self.host,self.client,self.token)
            host.write_bytes(raw)
            (self.host/'formation').mkdir()
            with self.assertRaisesRegex(ValueError,'ambiguous'):
                pop_sync.paired(self.host,self.client,self.token)

    def test_reject_linked_or_expired_dump(self):
        p=self.host/'oos'/'sample'/'sample.oos'
        data=p.read_bytes()
        for changed in (data.replace(b'index=7',b'index=8'),data.replace(b'other=',b'else='),
                        data.replace(b'15.6',b'15.12')):
            p.write_bytes(changed)
            with self.assertRaises(ValueError):
                pop_sync.paired(self.host,self.client,self.token)
        p.write_bytes(data)
        os.utime(p,(1,1))
        with self.assertRaises(ValueError):
            pop_sync.paired(self.host,self.client,self.token)

    def test_reject_other_attempt_and_counters(self):
        for tag in ('', 'a'*32, '0'*32, self.token.upper()):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                pop_sync.observe(self.host,2,tag)
        folder = self.host/'formation-trace'
        other = pop_sync.formation_compare.TICK.pack(7,self.hour,2,123,11,99,13,14,0)
        path = folder/'tick-counts-0000.bin'
        original = path.read_bytes()
        path.write_bytes(other)
        with self.assertRaisesRegex(ValueError,'different_tick_counters'):
            pop_sync.paired(self.host,self.client,self.token)
        path.write_bytes(original)
        (folder/'tick-counts-0001.bin').write_bytes(
            pop_sync.formation_compare.TICK.pack(8,self.hour,2,123,11,12,13,14,1))
        with self.assertRaises(ValueError):
            pop_sync.paired(self.host,self.client,self.token)

    def test_event_cli(self):
        def run(*args):
            with patch.dict(os.environ,VC_POP_SYNC_RUN=self.token), patch('sys.argv',['pop_sync',*args]):
                return pop_sync.main()
        args = '--watch',str(self.client),'--role','client'
        self.assertEqual(run(*args)['reason'],'missing_peer')
        pair = '--paired',str(self.host),str(self.client)
        self.assertEqual(run(*pair)['reason'],'blocked_no_commit')
        row = list(pop_sync.SIGNAL.unpack(self.event.read_bytes()))
        row[4:6] = [7,3]
        self.event.write_bytes(pop_sync.SIGNAL.pack(*row))
        (self.host/'formation-trace'/'tick-counts-0000.bin').unlink()
        with patch.object(pop_sync,'_snapshot',side_effect=AssertionError):
            result = run(*args)
            self.assertEqual((result['reason'],result['mismatches']),('multiple_categories',7))
            self.assertEqual(run(*pair)['reason'],'multiple_categories')
            self.event.unlink()
            self.assertEqual(run(*args)['reason'],'missing_evidence')

    def test_client_multi_before_host_and_later_pause(self):
        host = self.host/'formation-trace'/'pop-sync-2-0001.bin'
        host_row = list(pop_sync.SIGNAL.unpack(host.read_bytes()))
        client_row = list(pop_sync.SIGNAL.unpack(self.event.read_bytes()))
        client_row[2:6] = [60259062,204,7,3]
        self.event.write_bytes(pop_sync.SIGNAL.pack(*client_row))
        host.unlink()
        argv = ['pop_sync','--paired',str(self.host),str(self.client)]
        with patch.dict(os.environ,VC_POP_SYNC_RUN=self.token), patch('sys.argv',argv), \
                patch.object(pop_sync,'_snapshot',side_effect=AssertionError):
            result = pop_sync.main()
            self.assertEqual(result['reason'],'multiple_categories')
            self.assertEqual(result['client_hour'],60259062)
            self.assertIsNone(result['host_hour'])
            host_row[2], host_row[5] = 60263376, 1
            host.write_bytes(pop_sync.SIGNAL.pack(*host_row))
            result = pop_sync.main()
            self.assertEqual(result['reason'],'multiple_categories')
            self.assertEqual(result['host_hour'],60263376)
            self.assertEqual(result['blockers'],['multiple_categories','blocked_state_links',
                                                 'different_event_hour'])
            host_row[2], host_row[5] = 60259068, 0
            host.write_bytes(pop_sync.SIGNAL.pack(*host_row))
            client_row[4:6] = [1,0]
            self.event.write_bytes(pop_sync.SIGNAL.pack(*client_row))
            self.assertEqual(pop_sync.main()['reason'],'different_event_hour')

    def test_counters_reconverged_before_event(self):
        for role, folder, gen in [(1,self.client/'formation',9),(2,self.host/'formation-trace',7)]:
            tick = pop_sync.formation_compare.TICK
            (folder/'tick-counts-0000.bin').write_bytes(
                tick.pack(gen,self.hour-6,role,122,10,role,12,13,0) +
                tick.pack(gen,self.hour,role,123,11,12,13,14,1))
        with patch.object(pop_sync,'_snapshot',side_effect=AssertionError):
            with self.assertRaisesRegex(ValueError,'different_tick_counters'):
                pop_sync.paired(self.host,self.client,self.token)


if __name__ == "__main__":
    unittest.main()
