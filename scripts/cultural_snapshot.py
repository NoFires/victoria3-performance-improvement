"""Approximate each state's active culture types from the public text saves."""
import argparse
import hashlib
from pathlib import Path
import re
import zipfile

from benchmark import INPUT_HASH, WAR_HASH


def snapshot(year):
    archive = Path(__file__).resolve().parents[1] / 'docs' / 'save' / f'{year}.zip'
    with zipfile.ZipFile(archive) as source:
        data = source.read(f'{year}.v3')
    if hashlib.sha256(data).hexdigest() != {1894: INPUT_HASH, 1902: WAR_HASH[1]}[year]:
        raise ValueError('Unexpected public text save')

    def rows(name):
        marker = b'\n' + name + b'={\n\tdatabase={\n'
        start = data.index(marker) + len(marker)
        end = re.compile(rb'\n[a-zA-Z_]+=\{\n\tdatabase=\{').search(data, start)
        return re.compile(rb'^(\d+)=\{\n(.*?)^}', re.M | re.S).finditer(data, start, end.start())

    states = {int(row[1]): ({}, []) for row in rows(b'states')}
    for index, (table, location) in enumerate(((b'pops', b'location'), (b'cultural_communities', b'state'))):
        for row in rows(table):
            fields = dict(re.findall(rb'^\t(\w+)=(\d+)$', row[2], re.M))
            types, communities = states[int(fields[location])]
            culture = int(fields[b'culture'])
            if index:
                communities.append(culture)
            elif int(fields.get(b'workforce', 0)) + int(fields.get(b'dependents', 0)):
                # Runtime orders by CultureType index. The save only supplies culture IDs.
                types[culture] = None
    return states.values()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('year', type=int, choices=(1894, 1902))
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    states = snapshot(args.year)
    with args.output.open('x', encoding='ascii') as out:
        print(len(states), file=out)
        for types, communities in states:
            print(len(types), len(communities), *types, *communities, file=out)
