"""Issue #26: compare synthetic checkpoints and diagnostics, without running Freight."""

import datetime as dt
from pathlib import Path
import tempfile
import unittest

import compare
from tests import test_v3


CHAIN = (
    '===== V3Performance Version Chain (v0.5.4) =====\n'
    'pid={pid}\nstage=version_chain\nreason=chain_ready\n'
    'partner_name=freight.dll\npartner_exports=1\nsystem_fallbacks=16\n'
)


def session(hook=0, trip=0, mismatches=0, mask='0x0'):
    return (
        '===== V3Performance Runtime Session (v0.5.4) =====\n'
        'pid={pid}\nstage=runtime\nreason=session_active\n'
        '[diag_mp_modules] infra_fix=1 oos_fast=1/1/1\n'
        f'[diag_invest_eval] enabled=1 shadow=1 ext_hook={hook} tripped={trip} '
        f'shadow_checked=42 shadow_mismatches={mismatches} diff_mask={mask}\n'
    )


def fixed_speed(index, step):
    start = dt.datetime(1843, 2, 1)
    return [f'0,Changing game speed to: {index}'] + [
        f'{1 + step * i},Processing Tick: {start + dt.timedelta(hours=6 * i):%Y.%m.%d.%H}'
        for i in range(5)]


class FreightComparisonTest(unittest.TestCase):
    def test_same_configuration_across_speeds_and_long_pauses(self):
        # Two 31-second pauses before the next game tick must not add game time.
        switched = [
            '0,Changing game speed to: 0', '1,Processing Tick: 1843.02.01.00',
            '2,Paused: true', '33,Paused: false', '34,Changing game speed to: 2',
            '35,Paused: true', '66,Paused: false', '67,Processing Tick: 1843.02.01.06',
            '68,Changing game speed to: 4', '69,Processing Tick: 1843.02.01.12',
            '70,Processing Tick: 1843.02.01.18', '71,Processing Tick: 1843.02.02.00',
        ]
        for mode, log in [('vanilla', ''), ('v3perf_only', session()),
                          ('chain_only', CHAIN), ('v3perf_chained', CHAIN + session())]:
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                test_v3.MultiSpeedComparisonTest._make_run(
                    root / 'one', pid=1, speed_lines=fixed_speed(0, 4),
                    v3perf_log=log.format(pid=1) or None)
                cases = [(fixed_speed(2, 2), [2], 0, 8), (fixed_speed(4, 1), [4], 0, 4),
                         (switched, [0, 2, 4], 2, 70)]
                for pid, (lines, speeds, pauses, seconds) in enumerate(cases, 2):
                    test_v3.MultiSpeedComparisonTest._make_run(
                        root / str(pid), pid=pid, speed_lines=lines,
                        v3perf_log=log.format(pid=pid) or None)
                    result = compare.compare_multi_speed(root / 'one', root / str(pid))
                    self.assertEqual(result['attribution'], f'{mode}_vs_{mode}')
                    self.assertEqual(result['aligned_ticks'], 5)
                    self.assertEqual(result['right']['speeds'], speeds)
                    self.assertEqual(result['right']['pause_events'], pauses)
                    self.assertEqual(result['right']['seconds'], seconds)
                    self.assertTrue(result['same_simulation'])
                    self.assertTrue(result['same_fast_paths'])
                    self.assertFalse(result['added_errors'])
                    self.assertFalse(result['removed_errors'])

    def test_error_counts_survive_matching_checkpoint(self):
        with tempfile.TemporaryDirectory() as temp:
            left, right = Path(temp) / 'freight', Path(temp) / 'combined'
            test_v3.MultiSpeedComparisonTest._make_run(
                left, pid=10, speed_lines=fixed_speed(4, 1), v3perf_log=CHAIN.format(pid=10),
                error_text='[00:00:01]old\n[00:00:02]repeat\n')
            test_v3.MultiSpeedComparisonTest._make_run(
                right, pid=20, speed_lines=fixed_speed(4, 1),
                v3perf_log=(CHAIN + session()).format(pid=20),
                error_text='[00:00:03]repeat\n[00:00:04]repeat\n')
            result = compare.compare_multi_speed(left, right)
            self.assertTrue(result['same_simulation'])
            self.assertEqual(result['added_errors'], {'repeat': 1})
            self.assertEqual(result['removed_errors'], {'old': 1})

    def test_investment_fallback_visible_even_with_matching_checkpoint(self):
        for hook, mismatches, mask in [(1, 0, '0x0'), (0, 1, '0x24')]:
            with self.subTest(hook=hook), tempfile.TemporaryDirectory() as temp:
                left, right = Path(temp) / 'before', Path(temp) / 'after'
                test_v3.MultiSpeedComparisonTest._make_run(
                    left, pid=10, speed_lines=fixed_speed(4, 1),
                    v3perf_log=(CHAIN + session()).format(pid=10))
                tripped = (CHAIN + session(hook, 1, mismatches, mask)).format(pid=20)
                test_v3.MultiSpeedComparisonTest._make_run(
                    right, pid=20, speed_lines=fixed_speed(4, 1),
                    v3perf_log=tripped + session().format(pid=201))
                result = compare.compare_multi_speed(left, right)
                self.assertTrue(result['same_simulation'])
                self.assertFalse(result['same_fast_paths'])
                diag = result['right']['v3perf']['diag_invest_eval']
                self.assertEqual(diag['ext_hook'], str(hook))
                self.assertEqual(diag['tripped'], '1')
                self.assertEqual(diag['shadow_mismatches'], str(mismatches))
                self.assertEqual(diag['diff_mask'], mask)
