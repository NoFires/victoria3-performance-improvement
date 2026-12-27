import tempfile
import unittest
from pathlib import Path

if __package__:
    from . import formation_compare as fc
else:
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
