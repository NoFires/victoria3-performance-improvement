import hashlib
import unittest

if __package__:
    from .pop_delta import apply, delta, pops
else:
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
        patch = delta(self.base, self.base)
        self.assertFalse(patch[-1])
        self.assertIs(apply(self.base, patch), self.base)
        with self.assertRaises(ValueError):
            apply(self.base, (patch[0], bytes(32), {}))


if __name__ == "__main__":
    unittest.main()
