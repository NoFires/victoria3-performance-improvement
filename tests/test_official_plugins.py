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

    def test_plugin_masks_partition_and_disable_closure(self):
        source = (PERFORMANCE / 'scheduling/features.hpp').read_text(encoding='utf-8')
        self.assertIn('sanitize_subset(', source)
        self.assertIn('verify_sanitize_closure()', source)

        declarations = dict(re.findall(r'constexpr uint64_t (\w+)\s*=\s*([^;]+);', source))

        def members(group):
            return re.findall(r'\w+', declarations[group])

        bits = {}
        for name, value in declarations.items():
            if name in {'player', 'tasks', 'search', 'diagnostic', 'needs_timer'}:
                continue
            base, _, shift = value.partition('<<')
            bits[name] = int(base.strip().removesuffix('ULL')) << int(shift or 0)

        def eval_expr(expr):
            total = 0
            for tok in re.findall(r'\w+', expr):
                if tok in bits:
                    total |= bits[tok]
                elif tok in declarations:
                    total |= eval_expr(declarations[tok])
            return total

        # Extract actual masks declared in the 5 official plugin sources and cross-check docs.
        doc_masks = {}
        for row in inventory('特性位'):
            plugin = row[0]
            mask = 0
            for col in (1, 2, 3):
                for feat in names(row[col]):
                    mask |= bits[feat]
            doc_masks[plugin] = mask

        plugin_src_masks = {'v3_scheduler': 0}
        mem_src = (PERFORMANCE / 'plugins/v3_memory.cpp').read_text(encoding='utf-8')
        m = re.search(r'boot->requested\s*&\s*\(([^)]+)\)', mem_src)
        self.assertIsNotNone(m)
        plugin_src_masks['v3_memory'] = eval_expr(m.group(1))
        for pid, var in (('v3_simulation', 'paths'), ('v3_rendering', 'paths'), ('v3_diagnostics', 'bits')):
            psrc = (PERFORMANCE / f'plugins/{pid}.cpp').read_text(encoding='utf-8')
            pm = re.search(rf'constexpr uint64_t {var}\s*=\s*([^;]+);', psrc)
            self.assertIsNotNone(pm, f'Missing mask in {pid}.cpp')
            plugin_src_masks[pid] = eval_expr(pm.group(1))

        self.assertEqual(plugin_src_masks, doc_masks)

        # Pairwise disjointness and exact union over all 58 live bits.
        plugin_list = list(plugin_src_masks.items())
        for i in range(len(plugin_list)):
            for j in range(i + 1, len(plugin_list)):
                self.assertEqual(
                    plugin_list[i][1] & plugin_list[j][1], 0,
                    f'Overlapping masks between {plugin_list[i][0]} and {plugin_list[j][0]}',
                )
        union_mask = 0
        for _, mval in plugin_list:
            union_mask |= mval
        expected_union = sum(1 << i for i in (set(range(64)) - {47, 48, 51, 56, 57, 59}))
        self.assertEqual(union_mask, expected_union)

        # Mirror features.hpp valid() and sanitize_subset() to prove closure across all 2^4 plugin subsets.
        needs_timer = eval_expr(declarations['needs_timer'])
        diagnostic = eval_expr(declarations['diagnostic'])
        tasks = eval_expr(declarations['tasks'])
        search = eval_expr(declarations['search'])
        player = eval_expr(declarations['player'])
        needs_observe_calls = (
            bits['trivial_action'] | bits['pulse_filter'] | bits['fast_rate'] |
            bits['country_grain'] | bits['audit_distance'] | bits['fast_distance'] |
            bits['widget_counts']
        )

        def is_valid(mode, profile):
            if mode == bits['memory_only']:
                return True
            if not mode or (mode & ~(tasks | diagnostic)):
                return False
            if (mode & bits['mp_join_fast']) and not (mode & bits['mp_resync_guard']):
                return False
            if (mode & needs_timer) and not (mode & bits['timing']):
                return False
            if (mode & bits['wall_profile']) and (mode & (bits['timing'] | bits['opt_probe'])):
                return False
            if (mode & bits['timing']) and (mode & (
                bits['smart_pace'] | bits['mp_join_fast'] | bits['release_short_label'] |
                bits['opt_probe'] | bits['yield_fast_skip'] | bits['smart_lock_gate']
            )):
                return False
            if (mode & (bits['smart_lock_gate'] | bits['adaptive_pace'] | bits['gui_update_skip'])) and not (mode & bits['smart_pace']):
                return False
            if (mode & bits['opt_probe']) and (mode & (bits['map_diorama_opt'] | bits['military_gui_cache'])):
                return False
            if (mode & bits['observe_calls']) and (mode & (bits['construction_grain'] | bits['diplomacy_fast'] | bits['fast_isqrt'])):
                return False
            if (mode & needs_observe_calls) and not (mode & bits['observe_calls']):
                return False
            if (mode & (bits['audit_lookup'] | bits['direct_lookup'])) and not (mode & bits['copy_slots']):
                return False
            if (mode & (bits['audit_lookup'] | bits['direct_lookup'])) == (bits['audit_lookup'] | bits['direct_lookup']):
                return False
            if (mode & bits['migration_direct_lookup']) and not (mode & bits['copy_slots']):
                return False
            if (mode & bits['migration_direct_lookup']) and (mode & (bits['audit_lookup'] | bits['direct_lookup'])):
                return False
            if (mode & bits['audit_distance']) and (mode & bits['fast_distance']):
                return False
            if (mode & bits['observe_save']) and (mode & bits['compact_save']):
                return False
            if (mode & bits['wait']) and (mode & bits['quick_wait']):
                return False
            retry = mode & search
            if retry and (retry & (retry - 1)):
                return False
            if retry and (mode & (bits['pricing_grain'] | bits['market_grain'])):
                return False
            if not profile and (mode & diagnostic):
                return False
            return True

        def sanitize_subset(mode, profile):
            if mode == bits['memory_only']:
                return bits['memory_only']
            mode &= ~bits['memory_only']
            mode &= (tasks | diagnostic)
            if not profile:
                mode &= ~diagnostic
            while True:
                prev = mode
                if not (mode & bits['mp_resync_guard']):
                    mode &= ~bits['mp_join_fast']
                if not (mode & bits['timing']):
                    mode &= ~needs_timer
                if not (mode & bits['smart_pace']):
                    mode &= ~(bits['smart_lock_gate'] | bits['adaptive_pace'] | bits['gui_update_skip'])
                if not (mode & bits['observe_calls']):
                    mode &= ~needs_observe_calls
                if not (mode & bits['copy_slots']):
                    mode &= ~(bits['audit_lookup'] | bits['direct_lookup'] | bits['migration_direct_lookup'])
                if mode == prev:
                    return mode

        nonempty_masks = [
            plugin_src_masks['v3_memory'],
            plugin_src_masks['v3_simulation'],
            plugin_src_masks['v3_rendering'],
            plugin_src_masks['v3_diagnostics'],
        ]
        cases = [
            (False, player),
            (False, bits['memory_only']),
            (False, player | bits['mp_resync_guard']),
            (False, bits['smart_pace'] | bits['smart_lock_gate'] | bits['adaptive_pace'] | bits['gui_update_skip']),
            (True, player | bits['mp_resync_guard'] | bits['mp_join_fast']),
            (True, player | bits['wall_profile']),
            (True, bits['timing'] | bits['copy_slots'] | bits['audit_lookup'] | bits['observe_calls'] |
                   bits['country_grain'] | bits['widget_counts'] | bits['fast_distance']),
            (True, bits['timing'] | bits['copy_slots'] | bits['direct_lookup']),
            (True, (player & ~(bits['map_diorama_opt'] | bits['military_gui_cache'])) | bits['opt_probe']),
        ]
        for profile, req in cases:
            self.assertTrue(is_valid(req, profile))
            for subset in range(16):
                combined = 0
                for idx in range(4):
                    if subset & (1 << idx):
                        combined |= nonempty_masks[idx]
                inter = req & combined
                cleaned = sanitize_subset(inter, profile)
                self.assertEqual(cleaned & ~inter, 0)
                self.assertTrue(cleaned == 0 or is_valid(cleaned, profile))
                self.assertEqual(sanitize_subset(cleaned, profile), cleaned)
                if is_valid(inter, profile):
                    self.assertEqual(cleaned, inter)

        # Specific regression: V3_PROFILE timing + copy_slots + audit_lookup with v3_simulation disabled.
        diag_req = bits['timing'] | bits['copy_slots'] | bits['audit_lookup']
        no_sim = diag_req & (plugin_src_masks['v3_memory'] | plugin_src_masks['v3_rendering'] |
                             plugin_src_masks['v3_diagnostics'])
        self.assertFalse(is_valid(no_sim, True))
        self.assertEqual(sanitize_subset(no_sim, True), bits['timing'])

    def test_no_stray_mp_rva_literals(self):
        pattern = re.compile(r'\b0x0*5c9d(?:578|6d0)[uUlL]*\b', re.IGNORECASE)
        offenders = []
        for path in sorted(PERFORMANCE.rglob('*')):
            if path.suffix not in {'.cpp', '.c', '.hpp', '.h', '.inc'}:
                continue
            relative = path.relative_to(PERFORMANCE).as_posix()
            if (path.stem.endswith('_test') or path.stem == 'test' or
                    relative in {'scheduling/mp_state.hpp', 'scheduling/integration.cpp',
                                 'population/module.cpp', 'population/api.h'}):
                continue
            text = path.read_text(encoding='utf-8')
            for lineno, line in enumerate(text.splitlines(), 1):
                if pattern.search(line):
                    offenders.append(f'{relative}:{lineno}: {line.strip()}')
        self.assertEqual(
            offenders, [],
            'Production performance sources must read MP state via scheduling/mp_state.hpp:\n' +
            '\n'.join(offenders),
        )
