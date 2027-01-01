"""Check the migration inventory against the existing performance paths."""
from pathlib import Path
import re
import unittest

from scripts import v3


ROOT = Path(__file__).resolve().parents[1]
PERFORMANCE = ROOT / 'src/performance'
PLUGINS = {'v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics'}


def inventory(heading):
    text = (ROOT / 'docs/V3MF_OFFICIAL_PLUGINS.md').read_text(encoding='utf-8')
    section = text.split(f'## {heading}\n', 1)[1].split('\n## ', 1)[0]
    for line in section.splitlines():
        if line.startswith('| `'):
            yield [cell.strip(' `') for cell in line.strip('|').split('|')]


def names(cell):
    return [] if cell == '—' else cell.split()


class OfficialPluginsTest(unittest.TestCase):
    def test_feature_coverage(self):
        rows = list(inventory('特性位'))
        self.assertCountEqual([row[0] for row in rows], PLUGINS)
        defaults, opt_in, profile = (
            [name for row in rows for name in names(row[i])] for i in (1, 2, 3)
        )
        source = (PERFORMANCE / 'scheduling/features.hpp').read_text(encoding='utf-8')
        declarations = dict(re.findall(r'constexpr uint64_t (\w+)\s*=\s*([^;]+);', source))

        def members(group):
            return re.findall(r'\w+', declarations[group])

        bits = {}
        for name, value in declarations.items():
            if name in {'player', 'tasks', 'search', 'diagnostic', 'needs_timer'}:
                continue
            base, _, shift = value.partition('<<')
            bits[name] = int(base.strip().removesuffix('ULL')) << int(shift or 0)
        self.assertCountEqual(defaults + opt_in + profile, bits.keys())
        self.assertCountEqual(defaults, members('player'))
        self.assertCountEqual(defaults + opt_in, members('tasks') + ['memory_only'])
        diagnostic = [item for name in members('diagnostic')
                      for item in (members(name) if name in {'needs_timer', 'search'} else [name])]
        self.assertCountEqual(profile, diagnostic)
        self.assertEqual(bits['batch'], 3)
        occupied = [i for mask in bits.values() for i in range(mask.bit_length()) if mask & (1 << i)]
        self.assertCountEqual(occupied, set(range(64)) - {47, 48, 51, 56, 57, 59})
        self.assertEqual(sum(bits[name] for name in defaults), v3.TASK_MODE)

        architecture = (ROOT / 'docs/ARCHITECTURE.md').read_text(encoding='utf-8')
        production = architecture.split('### 2.1 ', 1)[1].split('### 2.2 ', 1)[0]
        documented = re.findall(r'^\| [^|]+ \| (\d+) \| `(\w+)` \|', production, re.M)
        self.assertCountEqual([(name, bits[name]) for name in defaults],
                              [(name, 1 << int(bit)) for bit, name in documented])

    def test_engine_counter_layout(self):
        source = (PERFORMANCE / 'engine.cpp').read_text(encoding='utf-8')
        calls = re.findall(r'\b(\w+)\(counters(?:\s*\+\s*(\d+))?\);', source)
        memory = (PERFORMANCE / 'plugins/v3_memory.cpp').read_text(encoding='utf-8')
        self.assertIn('V3MemorySnapshot, V3CommitSnapshot', memory)
        calls = [('V3CommitSnapshot' if name == 'commit' else name, off) for name, off in calls]
        rows = list(inventory('统计兼容'))
        self.assertEqual([(name, int(offset or 0)) for name, offset in calls],
                         [(name, int(start)) for name, start, _, _ in rows])
        offset = 0
        for _, start, length, _ in rows:
            self.assertEqual(int(start), offset)
            offset += int(length)
        self.assertEqual(offset, 66)
        self.assertIn(f'counters[{offset}]', source)

    def test_source_and_environment_coverage(self):
        units, keys = set(), set()
        for path in PERFORMANCE.rglob('*'):
            if path.suffix not in {'.cpp', '.c', '.hpp', '.h', '.inc'}:
                continue
            relative = path.relative_to(PERFORMANCE).as_posix()
            if (path.stem.endswith('_test') or path.stem == 'test' or
                    relative in {'scheduling/integration.cpp', 'population/module.cpp', 'population/api.h'}):
                continue
            units.add(path.relative_to(PERFORMANCE).with_suffix('').as_posix())
            keys.update(re.findall(r'"V3PERF_([A-Z0-9_]+)"', path.read_text(encoding='utf-8')))

        rows = list(inventory('源码和环境变量'))
        self.assertEqual({row[0] for row in rows}, PLUGINS | {'host'})
        self.assertCountEqual([(Path(folder) / name).as_posix()
                               for _, folder, files, _ in rows for name in names(files)], units)
        self.assertCountEqual([key for _, _, _, env in rows for key in names(env)], keys)
