"""The offline projection must preserve object generations and reject stale links."""

import hashlib
import io
import struct
import unittest

import offset_snapshot as snap


def table(name, rows, dead=()):
    data = name + '={\n\tdatabase={\n'
    for key, fields in rows:
        data += f'{key}={{\n' + ''.join(f'\t{k}={v}\n' for k, v in fields.items()) + '}\n'
    return data + '\t}\n\tdead_objects={\n' + ''.join(f'\t\t\t\tobject={i}\n' for i in dead) + '\t}\n}\n'


class OffsetSnapshotTest(unittest.TestCase):
    def fixture(self, workplace=0, culture=3):
        source = (table('pops', [
            (7, dict(location=0, culture=3, workplace=9, workforce=99)),
            (0x1000007, dict(location=0, culture=culture, workplace=workplace,
                             workforce=12, dependents=4, num_literate=8)),
            (8, dict(location=0x1000000, culture=4))], [7]) +
            table('states', [(0, {}), (0x1000000, {}), (5, {})], [5]) +
            table('building_manager', [(9, dict(state=5)), (0, dict(state=0, levels=6))], [9])).encode()
        self.digest = hashlib.sha256(source).digest()
        return snap.project(io.BytesIO(source), self.digest)

    def test_offset_links_and_native_rows(self):
        data = self.fixture()
        self.assertEqual(snap.validate(data, self.digest), (2, 1, 2))
        self.assertEqual(struct.unpack_from('<8I', data, 80), (112, 12, 4, 8, 116, 0, 0, 0))
        self.assertEqual(struct.unpack_from('<5I', data, 112), (0, 0x1000000, 0, 112, 6))
        self.assertEqual(struct.unpack_from('<IHHIHH', data, 132), (0x1000007, 3, 1, 8, 4, 0))

    def test_compaction_keeps_live_rows_and_job_ordinals(self):
        source = (table('pops', [
            (i, dict(location=3, culture=2, workforce=i, workplace=10 + i))
            for i in range(1, 7)], [2, 4, 6]) +
            table('states', [(3, {})]) +
            table('building_manager', [(10 + i, dict(state=3)) for i in range(1, 7)],
                  [12, 14, 16])).encode()
        digest = hashlib.sha256(source).digest()
        data = snap.project(io.BytesIO(source), digest)
        self.assertEqual(snap.validate(data, digest), (1, 3, 3))
        self.assertEqual([snap.HOT.unpack_from(data, 80 + i * 16)[1] for i in range(3)], [1, 3, 5])
        self.assertEqual(list(snap.COLD.iter_unpack(data[-24:])), [(1, 2, 1), (3, 2, 2), (5, 2, 3)])

    def test_source_digest_includes_unparsed_tail(self):
        source = (table('pops', [(1, dict(location=3, culture=1))]) +
                  table('states', [(3, {})]) + table('building_manager', [])).encode()
        source += b'x' * 350000
        digest = hashlib.sha256(source).digest()
        data = snap.project(io.BytesIO(source), digest)
        self.assertEqual(snap.validate(data, digest), (1, 0, 1))
        with self.assertRaises(ValueError):
            snap.project(io.BytesIO(source[:-1] + b'y'), digest)

    def test_wrong_generation_and_overflow(self):
        for workplace in (9, 0x1000000):
            with self.subTest(workplace=workplace), self.assertRaises(ValueError):
                self.fixture(workplace)
        with self.assertRaises(ValueError):
            self.fixture(culture=65536)

    def test_wrong_save_truncation_and_corruption(self):
        data = self.fixture()
        with self.assertRaises(ValueError):
            snap.validate(data[:79], self.digest)
        with self.assertRaises(ValueError):
            snap.validate(data, bytes(32))
        with self.assertRaises(ValueError):
            snap.validate(data[:-1], self.digest)
        data[-1] ^= 1
        with self.assertRaises(ValueError):
            snap.validate(data, self.digest)

    def test_invalid_offsets_even_with_matching_digest(self):
        for pos, fmt, value in [(80, 'I', 113), (80, 'I', 120), (112, 'I', 0x1000000),
                                (116, 'I', 0xffffffff), (124, 'I', 116), (138, 'H', 2)]:
            with self.subTest(pos=pos, value=value), self.assertRaises(ValueError):
                data = self.fixture()
                struct.pack_into('<' + fmt, data, pos, value)
                data[48:80] = hashlib.sha256(data[80:]).digest()
                snap.validate(data, self.digest)
