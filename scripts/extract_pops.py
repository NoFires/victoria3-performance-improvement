"""Extract V3 text-save population rows as little-endian uint32 quadruples."""

import argparse
from pathlib import Path
import struct
import tempfile


FIELDS = (b"location", b"workforce", b"dependents", b"num_literate")


def extract(source, out):
    for line in source:
        if line.rstrip() == b"pops={":
            break
    if next(source, b"").rstrip() != b"\tdatabase={":
        raise ValueError("Expected pops.database in a Victoria 3 text save")

    states = set()
    rows = none = zero = workforce = dependents = literate = 0
    for line in source:
        if line.rstrip() == b"\t}":
            break
        key, _, value = line.rstrip().partition(b"=")
        if not key.isdigit() or value not in (b"{", b"none"):
            raise ValueError(f"Invalid pop entry: {line[:80]!r}")
        if value == b"none":
            none += 1
            continue

        fields = {}
        for line in source:
            if line.rstrip() == b"}":
                break
            if not line.startswith(b"\t"):
                raise ValueError(f"Unclosed pop {key!r}")
            # The text serializer indents direct fields by exactly one tab.
            name, _, value = line[1:].rstrip().partition(b"=")
            if name in FIELDS:
                if name in fields or not value.isdigit() or int(value) > 0xFFFFFFFF:
                    raise ValueError(f"Invalid field for pop {key!r}: {line[:80]!r}")
                fields[name] = int(value)
        else:
            raise ValueError(f"Unclosed pop {key!r}")

        # Zero counts are omitted. Location 0 is a valid state.
        location, w, d, n = (fields.get(k, 0) for k in FIELDS)
        if b"location" not in fields or n > w:
            raise ValueError(f"Missing location or invalid literacy for pop {key!r}")
        out.write(struct.pack("<4I", location, w, d, n))
        states.add(location)
        rows += 1
        zero += w + d == 0
        workforce += w
        dependents += d
        literate += n
    else:
        raise ValueError("Unclosed pops.database")
    if not rows:
        raise ValueError("Empty pops.database")
    return dict(rows=rows, none=none, zero_population=zero, states=len(states),
                population=workforce + dependents, workforce=workforce,
                dependents=dependents, num_literate=literate)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("save", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.save.resolve() == args.output.resolve():
        parser.error("Output must differ from the input save")
    with tempfile.TemporaryDirectory(dir=args.output.parent) as folder:
        path = Path(folder) / "pops.bin"
        with args.save.open("rb") as source, path.open("wb") as out:
            totals = extract(source, out)
        path.replace(args.output)
    print(" ".join(f"{k}={v}" for k, v in totals.items()))
