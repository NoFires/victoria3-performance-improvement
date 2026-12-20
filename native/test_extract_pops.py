import io
import struct
import unittest

from native.extract_pops import extract


class PopTest(unittest.TestCase):
    def test_rows_and_totals(self):
        source = io.BytesIO(
            b"meta_data={\n}\npops={\n\tdatabase={\n1=none\n"
            b"2={\n\tworkforce=8\n\tdependents=12\n\tlocation=0\n\tnum_literate=3\n"
            b"\tnested={\n\t\tlocation=9\n\t}\n}\n"
            b"3={\n\tlocation=50332431\n}\n4={\n\tlocation=0\n\tdependents=1\n}\n"
            b"\t}\n\tdead_objects={\n5={\n\tlocation=6\n}\n\t}\n}\n"
        )
        out = io.BytesIO()
        totals = extract(source, out)
        self.assertEqual(out.getvalue(), struct.pack("<12I", 0, 8, 12, 3, 50332431, 0, 0, 0, 0, 0, 1, 0))
        self.assertEqual(totals, dict(rows=3, none=1, zero_population=1, states=2,
                                     population=21, workforce=8, dependents=13, num_literate=3))

    def test_invalid(self):
        start = b"pops={\n\tdatabase={\n"
        row = start + b"1={\n\tlocation=1\n"
        end = b"}\n\t}\n}\n"
        for bad in (b"garbage", start + b"1=none\n\t}\n", start + b"x={\n" + end,
                    start + b"2={\n\tdependents=1\n" + end, row, row + b"}\n",
                    row + b"\tworkforce=-1\n" + end, row + b"\tworkforce=4294967296\n" + end,
                    row + b"\tlocation=2\n" + end, row + b"\tnum_literate=1\n" + end):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                extract(io.BytesIO(bad), io.BytesIO())
