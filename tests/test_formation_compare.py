import tempfile
import unittest
from pathlib import Path

import formation_compare as fc


def frame(role, hour, seq=1, generation=1, endpoint=123, field=0x65b3):
    rows = [(1 << 24, 0, 10), (2 << 24, 0, 11), (3 << 24 | 1, 0, 12),
            (3 << 24 | 1, field, endpoint), (2 << 24, 0x575e, 35),
            (1 << 24, 0x2f60, 48), (4 << 24 | 1, 0, 58),
            (4 << 24 | 1, 0x2840, 63), (1 << 24, 0x5ab, 64)]
    header = fc.HEADER.pack(0x31354656, role, hour, seq, generation, len(rows), 1, 1, 0)
    return header + b"".join(fc.ROW.pack(*row) for row in rows)


def parallel(role, hour, seq=1, dirty=(), endpoint=30, mutate=None):
    # VF51 parallel writer: one cache object, no object-level database events.
    obj = (0, 0x3337, 0x5e1e, 0x5e1f, 0x65b3, 0x67a3, 0x5e9c, 0x56a4,
           0x57cd, 0x6048, 0x63f5, 0x63d3, 0x63ca, 0x5610)
    cache = (0x575e, 0x5a87, 0x60eb, 0x5a83, 0x5db5, 0x5dad, 0x6293, 0x629e, 0x5dae,
             0x5786, 0x577f, 0x5787, 0x578b, 0x5791, 0x5df7, 0x5df6, 0x5770)
    rows = [(1 << 24, 0, 10), (2 << 24, 0, 11)]
    rows.extend((3 << 24 | 1, t, 12) for t in obj)
    rows.extend((2 << 24, t, 20) for t in cache)
    rows.extend((1 << 24, t, 30) for t in (0x2f60, 0x5ab, 0x3f13))
    rows.extend((1 << 24, t, endpoint) for t in dirty)
    if mutate:
        mutate(rows)
    header = fc.HEADER.pack(0x31354656, role, hour, seq, 7, len(rows), 1, 0, 0)
    return header + b"".join(fc.ROW.pack(*row) for row in rows)


class FormationCompareTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def add(self, role, hour, seq=1, make=frame, **kw):
        path = self.root / f"formation-{role}-{seq:04d}.bin"
        path.write_bytes(make(role, hour, seq, **kw))
        return path

    def compare(self, **kw):
        return fc.compare(self.root, self.root, **kw)

    def test_late_object_parent_after_regular_capture_limit(self):
        for seq in range(1,131):
            hour = seq*72 if seq <= 128 else seq*144
            p = self.root / f"pops-2-{seq:04d}.bin"
            p.write_bytes(fc.HEADER.pack(0x31505056,2,hour,seq,1,1,7,1,0) + fc.POP_BLOCK.pack(1,7))
            if seq == 129:
                self.assertEqual(fc.pop_frames(self.root,2,1)[hour][2],seq)
                self.assertEqual(fc.parse(frame(2,hour,seq),2)[0][:2],(hour,seq))
        with self.assertRaises(ValueError):
            fc.pop_frames(self.root,2,1)
        with self.assertRaises(ValueError):
            fc.parse(frame(2,hour,130),2)

    def test_pop_blocks(self):
        for side in (1, 2):
            for seq in (1, 2):
                self.add(side, 24*seq, seq)
                p = self.root / f"pops-{side}-{seq:04d}.bin"
                value = 44 if seq == 1 else 44 + side
                p.write_bytes(fc.HEADER.pack(0x31505056, side, 24*seq, seq, 1, 2, value, 1, 0)
                              + bytes(8) + fc.POP_BLOCK.pack(1, value))
        result = self.compare()["pops"]
        self.assertEqual(result["equal_prefix"], 1)
        self.assertEqual(result["first_observed"],
                         dict(logic_hour=48, blocks=[1], category_differs=True))
        data = p.read_bytes()
        for bad in (data[:-1], data + b'x', data[:40] + fc.POP_BLOCK.pack(0, 1) + data[48:],
                    data[:36] + bytes([1]) + data[37:], data[:16] + bytes(8) + data[24:]):
            p.write_bytes(bad)
            with self.assertRaises(ValueError):
                self.compare()
        p.unlink()
        with self.assertRaises(ValueError):
            self.compare()
        (self.root / "pops-1-0002.bin").unlink()
        with self.assertRaises(ValueError):
            self.compare()

    def test_population_object_binding(self):
        for side in (1, 2):
            self.add(side, 24)
            endpoint = 42 + side
            contents = [(0, 1, 3), (0, 2, 4), (2, 0, 8), (2, 0x5afb, endpoint),
                        (2, 0x4eed, endpoint), (2, 0x5d65, endpoint), (2, 0x5af2, endpoint), (2, 2, endpoint)]
            pops = fc.HEADER.pack(0x31505056, side, 24, 1, 1, 1, endpoint, 1, 0)
            (self.root / f"pops-{side}-0001.bin").write_bytes(pops + fc.POP_BLOCK.pack(1, endpoint))
            header = fc.OBJECTS.pack(0x314f5056, side, 24, 1, 1, len(contents), 0, endpoint, 0, 7)
            payload = b"".join(fc.ROW.pack(*row) for row in contents)
            path = self.root / f"objects-{side}-0001.bin"
            path.write_bytes(header + payload)
        self.assertEqual(self.compare()["pops"]["object"],
                         dict(logic_hour=24, block=0, slot=2, field="0x5afb"))
        for bad in (header + payload[:-1], header[:-8] + bytes(8) + payload,
                    header + payload[:-4] + bytes(4), header + payload[12:24] + payload[12:]):
            path.write_bytes(bad)
            with self.assertRaises(ValueError):
                self.compare()

    def test_population_object_common_prefix(self):
        def write(side, first=8, tail=10, identity=7, last=900, omit=False, extra=(), live=False):
            self.add(side, 24)
            fields = [(0, 3), (0xe1, first), (0x5afb, 9), (0x27dd, 9)]
            if not omit:
                fields.append((0x330b, 10))
            fields.extend(extra)
            fields.extend((t, tail) for t in (0x27e3, 0x4eed, 0x5d65, 0x5af2, 2))
            rows = [(846, *f) for f in fields]
            rows += [(last, *f) for f in fields] if live else [(last, 1, tail), (last, 2, tail)]
            pops = fc.HEADER.pack(0x31505056, side, 24, 1, 1, 1, tail, 1, 0)
            (self.root / f"pops-{side}-0001.bin").write_bytes(pops + fc.POP_BLOCK.pack(1, tail))
            header = fc.OBJECTS.pack(0x314f5056, side, 24, 1, 1, len(rows), 0, tail, 0, identity)
            (self.root / f"objects-{side}-0001.bin").write_bytes(
                header + b"".join(fc.ROW.pack(*row) for row in rows))

        write(2)
        write(1)
        self.assertEqual(self.compare()["pops"]["object"], dict(logic_hour=24, block=0, equal=True))
        shape = dict(slot=846, host_token="0x330b", client_token="0x27e3")
        write(1, first=7, omit=True)
        self.assertEqual(self.compare()["pops"]["object"],
                         dict(logic_hour=24, block=0, slot=846, field="0xe1", shape_mismatch=shape))
        write(1, tail=11, omit=True)
        self.assertEqual(self.compare()["pops"]["object"],
                         dict(logic_hour=24, block=0, slot=846, boundary="order_or_presence", shape_mismatch=shape))
        for bad in (dict(identity=8), dict(last=901), dict(live=True),
                    dict(extra=[(0x2fd5, 9)]), dict(extra=[(0x1234, 9)])):
            write(1, first=7, omit=True, **bad)
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                self.compare()

    def test_three_pop_objects(self):
        for side in (1,2):
            self.add(side,24)
            pops = fc.HEADER.pack(0x31505056,side,24,1,1,3,7,1,0)
            blocks = []
            for block in range(3):
                end = 42 if block==2 else 42+side
                blocks.append(fc.POP_BLOCK.pack(1,end))
                tokens = (0,0xe1,0x5afb,0x4eed,0x5d65,0x5af2,2)
                data = b''.join(fc.ROW.pack(42,t,end if t else 3) for t in tokens)
                ident = 7 if block else side
                header = fc.OBJECTS.pack(0x314f5056,side,24,1,1,len(tokens),block,end,0,ident)
                p = self.root/f'objects-{side}-0001-{block:04d}.bin'
                p.write_bytes(header+data)
            (self.root/f'pops-{side}-0001.bin').write_bytes(pops+b''.join(blocks))
        x,y,z = self.compare()['pops']['objects']
        self.assertEqual(x['blocked'],'identity')
        self.assertNotIn('field',x)
        self.assertEqual((y['block'],y['slot'],y['field']),(1,42,'0xe1'))
        self.assertTrue(z['equal'])
        p.rename(self.root/'objects-2-0001-0004.bin')
        with self.assertRaises(ValueError):
            self.compare()
        (self.root/'objects-2-0001-0004.bin').unlink()
        with self.assertRaises(ValueError):
            self.compare()

    def test_three_witness_windows_and_counters(self):
        host, client = self.root/'host', self.root/'client'
        for side, folder in ((2,host),(1,client)):
            folder.mkdir()
            for seq,h in enumerate((102,174,210,282),1):
                p = self.add(side,h,seq,generation=side)
                p.rename(folder/p.name)
                end = side if h==174 else 1
                hdr = fc.HEADER.pack(0x31505056,side,h,seq,side,1,end,1,0)
                (folder/f'pops-{side}-{seq:04d}.bin').write_bytes(hdr+fc.POP_BLOCK.pack(1,end))
            ticks = b''.join(fc.TICK.pack(side,102+6*i,side,80+i,77,8 if i<14 else side,1,0,i)
                             for i in range(31))
            (folder/'tick-counts-0000.bin').write_bytes(ticks)
            rows = []
            for start in (102,210):
                for i in range(13):
                    for block in (16,81,109):
                        changed = block==81 and i==12 and start==102
                        rows.append(fc.WITNESS.pack(side,side,start+6*i,block,len(rows),0,998,6,20,99,
                                                    side if changed else 123,456))
            first = folder/'pop-witness-0000.bin'
            first.write_bytes(b''.join(rows[:39]))
            last = folder/'pop-witness-0039.bin'
            last.write_bytes(b''.join(rows[39:]))
        def result(**kwargs):
            return fc.compare(host,client,**kwargs)['tick_counts']
        report = result()
        self.assertEqual(report['first_observed']['logic_hour'],186)
        detail = report['pop_witness']
        self.assertEqual([b['block'] for b in detail['blocks']],[16,81,109])
        self.assertEqual(detail['blocks'][1]['windows'][0]['first_observed'],
                         dict(logic_hour=174,previous_equal_hour=168,differences=['ordered_attributes']))
        self.assertEqual(detail['first_observed_hour'],174)
        self.assertEqual(detail['before_counter_difference'],True)
        self.assertTrue(fc.compare(host,client)['pops']['before_counter_difference'])
        last.unlink()
        (client/'formation-1-0004.bin').unlink()
        counts = fc.compare_tick_counts(host,client,2,1)
        self.assertEqual(counts['first_observed'],report['first_observed'])
        self.assertEqual(counts['equal_prefix'],14)
        self.assertNotIn('pop_witness',counts)
        with self.assertRaisesRegex(ValueError,'witness'):
            result()
        early = result(first_window=True)['pop_witness']
        self.assertTrue(early['first_window_only'])
        self.assertEqual(len(early['blocks'][0]['windows']),1)
        self.assertEqual(fc.compare(host,client,first_window=True)['pops']['aligned_hours'],2)
        for index,value in ((2,108),(3,16),(3,110),(4,2),(5,1),(0,2)):
            bad = list(fc.WITNESS.unpack(rows[1]))
            bad[index] = value
            first.write_bytes(rows[0]+fc.WITNESS.pack(*bad)+b''.join(rows[2:39]))
            with self.subTest(index=index), self.assertRaisesRegex(ValueError,'witness'):
                result(first_window=True)
        first.write_bytes(b''.join(rows[:38]))
        with self.assertRaisesRegex(ValueError,'witness'):
            result(first_window=True)

    def test_population_witness_windows(self):
        host, client = self.root / 'host', self.root / 'client'
        hours = [start+6*i for start in (102, 210) for i in range(13)]
        for side, folder in ((2, host), (1, client)):
            folder.mkdir()
            for seq, h in enumerate((102, 174, 210, 282), 1):
                p = self.add(side, h, seq, generation=side)
                p.rename(folder / p.name)
            ticks = b''.join(fc.TICK.pack(side, 102+6*i, side, 80+i, 77, 8, 1, 0, i) for i in range(31))
            (folder / 'tick-counts-0000.bin').write_bytes(ticks)
            rows = [fc.WITNESS.pack(side, side, h, 159, i, 0, 998, 6, 20, 99, 123, 456)
                    for i,h in enumerate(hours)]
            (folder / 'pop-witness-0000.bin').write_bytes(b''.join(rows[:13]))
            last = folder / 'pop-witness-0013.bin'
            last.write_bytes(b''.join(rows[13:]))
        def compare():
            return fc.compare(host, client)['tick_counts']['pop_witness']
        self.assertEqual([w['first_observed'] for w in compare()['windows']], [None, None])
        good = last.read_bytes()
        row = list(fc.WITNESS.unpack(rows[13]))
        row[6] -= 1
        row[8] += 1
        last.write_bytes(fc.WITNESS.pack(*row)+b''.join(rows[14:]))
        self.assertEqual(compare()['windows'][1]['first_observed'],
                         dict(logic_hour=210, previous_equal_hour=None, differences=['counts']))
        for index, field in ((9, 'slots'), (10, 'ordered_attributes'), (11, 'attribute_multiset')):
            row = list(fc.WITNESS.unpack(rows[14]))
            row[index] += 1
            last.write_bytes(rows[13]+fc.WITNESS.pack(*row)+b''.join(rows[15:]))
            self.assertEqual(compare()['windows'][1]['first_observed'],
                             dict(logic_hour=216, previous_equal_hour=210, differences=[field]))
        for index in range(9):
            row = list(fc.WITNESS.unpack(rows[13]))
            row[index] += 1
            last.write_bytes(fc.WITNESS.pack(*row)+b''.join(rows[14:]))
            with self.assertRaisesRegex(ValueError, 'witness'):
                compare()
        for bad in (b'', good[:-1], good[:-fc.WITNESS.size], good+rows[13]):
            last.write_bytes(bad)
            with self.assertRaisesRegex(ValueError, 'witness'):
                compare()
        last.write_bytes(good)
        (client / 'tick-counts-0000.bin').write_bytes(ticks[:-fc.TICK.size])
        with self.assertRaisesRegex(ValueError, 'witness'):
            compare()
        (client / 'tick-counts-0000.bin').write_bytes(ticks)
        (client / 'pop-witness-0000.bin').unlink()
        with self.assertRaisesRegex(ValueError, 'witness'):
            compare()
        last.unlink()
        with self.assertRaisesRegex(ValueError, 'witness'):
            compare()

    def test_tick_counts_match_hour_and_tick_across_chunks(self):
        host, client = self.root / "host", self.root / "client"
        host.mkdir()
        client.mkdir()
        for role, folder in ((1, client), (2, host)):
            path = self.add(role, 102, generation=role)
            path.rename(folder / path.name)
            for i in range(3):
                row = fc.TICK.pack(role, 102+6*i, role, 7+i, 80, 40+i*role, 78, 7, i)
                (folder / f"tick-counts-{i:04d}.bin").write_bytes(row)
        result = fc.compare(host, client)["tick_counts"]
        with self.assertRaisesRegex(ValueError, "generation"):
            fc.compare_ticks(host, client, 8, 9)
        with self.assertRaisesRegex(ValueError, "generation"):
            fc.compare_tick_counts(host, client, 8, 9)
        self.assertEqual(result["equal_prefix"], 1)
        self.assertEqual(result["first_observed"], dict(logic_hour=108, tick=8, client_minus_host={"seed_count": -1}))
        last = client / "tick-counts-0002.bin"
        for row in (b"", b"short", fc.TICK.pack(1,114,2,9,80,42,78,7,2),
                    fc.TICK.pack(1,114,1,10,80,42,78,7,2), fc.TICK.pack(1,114,1,9,80,42,78,7,1)):
            last.write_bytes(row)
            with self.assertRaises(ValueError):
                fc.compare_ticks(host, client, 2, 1)
        last.unlink()
        self.assertEqual(fc.compare_ticks(host, client, 2, 1)["aligned_ticks"], 2)
        (client / "tick-counts-0000.bin").unlink()
        with self.assertRaises(ValueError):
            fc.compare_ticks(host, client, 2, 1)

    def test_aligns_by_logic_hour_not_sequence_or_generation(self):
        self.add(2, 100)
        self.add(2, 172, seq=2)
        self.add(1, 172, generation=7)
        result = self.compare()
        self.assertEqual(result["scope"], "cache and database objects")
        self.assertEqual(result["host_only_hours"], [100])
        self.assertEqual(result["equal_prefix"], 1)
        self.assertIsNone(result["first_observed"])

    def test_first_endpoint_difference(self):
        for role in (1, 2):
            self.add(role, 100)
            self.add(role, 172, seq=2, endpoint=role)
        result = self.compare()
        self.assertEqual(result["equal_prefix"], 1)
        diff = result["first_observed"]
        self.assertEqual((diff["logic_hour"], diff["row"], diff["difference"]), (172, 4, "endpoint"))
        self.assertEqual(diff["client"], dict(section="cache_object", ordinal=1,
                                             token="0x65b3", field="combat_power"))

    def test_missing_or_reordered_field(self):
        self.add(2, 100)
        self.add(1, 100, field=0x3337)
        self.assertEqual(self.compare()["first_observed"]["difference"], "order_or_presence")

    def test_parallel_first_dirty_travel_cost_difference(self):
        for role in (1, 2):
            self.add(role, 60257904, make=parallel)
            self.add(role, 60257976, 2, make=parallel, dirty=(0x5df9,), endpoint=role)
        result = self.compare()
        self.assertEqual(result["scope"], "cache objects and aggregate database only")
        self.assertEqual(result["equal_prefix"], 1)
        diff = result["first_observed"]
        self.assertEqual((diff["logic_hour"], diff["difference"]), (60257976, "endpoint"))
        self.assertEqual(diff["host"], dict(section="manager", ordinal=0, token="0x5df9",
                                            field="dirty_travel_cost_regions"))
        self.add(1, 60257976, 2, make=parallel)
        self.assertIsNone(self.compare()["first_observed"]["client"])

    def test_parallel_rejects_incomplete_sections_and_bad_tail(self):
        fc.parse(parallel(2, 100, dirty=(0x5df8, 0x5df9)), 2)
        # An empty tracking map omits 0x578b. Supply and travel fields can also vary.
        def sparse(rows):
            rows[:] = [r for r in rows if r[1]!=0x578b]
            rows.insert(9, (3 << 24 | 1, 0x6320, 14))
        fc.parse(parallel(2, 100, mutate=sparse), 2)
        for tail in [(0x5df9, 0x5df8), (0x5df9, 0x5df9), (0x2840,)]:
            with self.subTest(tail=tail), self.assertRaises(ValueError):
                fc.parse(parallel(2, 100, dirty=tail), 2)
        for change in [lambda r: r.pop(-1), lambda r: r.pop(-2), lambda r: r.pop(-3),
                       lambda r: r.pop(1), lambda r: r.pop(-4), lambda r: r.pop(2),
                       lambda r: r.pop(3), lambda r: r.insert(2, r.pop(-2)),
                       lambda r: r.insert(-1, (4 << 24, 0x2840, 1)),
                       lambda r: r.insert(-1, (3 << 24 | 1, 0x65b3, 1)),
                       lambda r: r.insert(9, (3 << 24 | 1, 0x5ab, 1)),
                       lambda r: r.insert(9, (3 << 24 | 1, 0x20c, 1))]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                fc.parse(parallel(2, 100, mutate=change), 2)

    def test_rejects_different_coverage_even_after_an_earlier_difference(self):
        self.add(2, 100, make=parallel)
        self.add(1, 100)
        self.assertRaisesRegex(ValueError, "coverage", self.compare)
        self.add(1, 100, make=parallel, dirty=(0x5df8,))
        self.add(1, 172, 2, generation=7)
        self.add(2, 172, 2, make=parallel)
        self.assertRaisesRegex(ValueError, "coverage", self.compare)

    def test_rejects_empty_unmatched_duplicate_and_mixed_generations(self):
        self.assertRaises(ValueError, self.compare)
        self.add(2, 100)
        self.add(1, 172)
        self.assertRaises(ValueError, self.compare)
        self.add(2, 172, seq=2, generation=2)
        self.assertRaises(ValueError, self.compare)
        self.assertEqual(self.compare(host_generation=2)["equal_prefix"], 1)
        self.add(2, 172, seq=3, generation=2)
        self.assertRaises(ValueError, self.compare, host_generation=2)

    def test_travel_regions(self):
        left = [(1, 11), (2, 12), (1, 11)]
        for side in (2, 1):
            p = self.add(side, 100)
            rows = list(fc.ROW.iter_unpack(p.read_bytes()[fc.HEADER.size:]))
            rows.append((1 << 24, 0x5df9, 65 + side))
            p.write_bytes(fc.HEADER.pack(0x31354656, side, 100, 1, 1, len(rows), 1, 1, 0)
                          + b''.join(fc.ROW.pack(*r) for r in rows))

        def capture(side, items, hour=100):
            path = self.root / f'regions-{side}-0001.bin'
            path.write_bytes(fc.HEADER.pack(0x31355256, side, hour, 1, 1, len(items), 1, 1, 0)
                             + b''.join(fc.REGION.pack(*k) for k in items))

        capture(2, left)
        self.assertEqual(self.compare()['regions']['status'], 'missing')
        for items, status in ((left, 'same'), (left[:-1], 'count'), (left[1:]+left[:1], 'order'),
                              (left[:2]+[(2, 12)], 'multiplicity'), (left[:2]+[(1, 13)], 'members')):
            capture(1, items)
            info = self.compare()['regions']
            self.assertEqual(info['status'], status)
            self.assertEqual(info['host_count'], 3)
            self.assertEqual(info['client_count'], len(items))
            self.assertEqual(info['same_multiset'], status in ('order', 'same'))
            self.assertEqual(info['same_order'], status == 'same')
        capture(1, left, hour=101)
        self.assertRaises(ValueError, self.compare)

    def test_empty_regions(self):
        for side in (2, 1):
            self.add(side, 100)
            (self.root / f'regions-{side}-0001.bin').write_bytes(
                fc.HEADER.pack(0x31355256, side, 100, 1, 1, 0, 1, 1, 0))
        self.assertEqual(self.compare()['regions']['status'], 'same')

    def test_parallel_regions_match_each_sides_frame_at_first_difference(self):
        for role in (1, 2):
            self.add(role, 60257904, make=parallel)
            self.add(role, 60257976, role+1, make=parallel, dirty=(0x5df9,), endpoint=role)
            self.add(role, 60258048, 4, make=parallel)
        self.assertNotIn("regions", self.compare())  # Original VF51 captures.
        for role in (1, 2):
            p = self.root / f"regions-{role}-{role+1:04d}.bin"
            data = (fc.HEADER.pack(0x31355256, role, 60257976, role+1, 7, 2, 1, 0, 0)
                    + fc.REGION.pack(role, 6) + fc.REGION.pack(3-role, 6))
            p.write_bytes(data)
        info = self.compare()["regions"]
        self.assertEqual((info["logic_hour"], info["status"]), (60257976, "order"))
        self.assertTrue(info["same_key_order"])
        self.assertFalse(info["same_rank_order"])
        for offset in (0, 4, 8, 12, 16, 24, 28, 32, 36):
            damaged = bytearray(data)
            damaged[offset] ^= 1
            p.write_bytes(damaged)
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                self.compare()

    def test_invalid_frame_rejected(self):
        data = frame(2, 100)
        self.assertRaises(ValueError, fc.parse, data, 1)
        for damaged in (b"", data[:-1], data+b"X"):
            self.assertRaises(ValueError, fc.parse, damaged, 2)
        for offset in (0, 4, 12, 28, 32, 36, 40, 44):
            with self.subTest(offset=offset):
                damaged = bytearray(data)
                damaged[offset] ^= 1
                self.assertRaises(ValueError, fc.parse, damaged, 2)


if __name__ == "__main__":
    unittest.main()
