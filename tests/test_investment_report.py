"""Synthetic fixtures for the investment diagnostics."""

from pathlib import Path
import tempfile
import unittest

from investment_report import check_header, read_valuations
from weekly_tasks import read_week


class InvestmentReportTest(unittest.TestCase):
    # Keep the fixture's field order independent of the parser.
    batch = dict(calls=3, parallel_calls=1, states=64, caller_states=16, helper_states=48,
                 retries=21, helpers=3, wait_ticks=7, commit_ticks=10, parallel_ticks=20,
                 commit_states=40, helper_evals=9, helper_kind1=5, helper_estimates=11,
                 helper_estimate_ticks=26, attributed_evals=4, attributed_kind1=2,
                 attributed_estimates=2, attributed_estimate_ticks=9)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / 'report.csv'

    def write(self, rows):
        self.path.write_text('\n'.join(rows) + '\n', encoding='utf-8')

    def fixture(self, days=60):
        start = 61412688
        end = start + days * 24
        count = days * 4
        weekly = [f'week,2,13,1000,{start},{end}']
        for i in range(count + 3):
            hour, begin = start + 6 * (i - 1), 101000 + 200 * i
            weekly.append(f'tick,{i},{hour},{hour},{begin},{begin+30},0')
            if i < 3:
                calls = 2 if i == 0 else 1
                weekly.append(f'task,{i},{0x5C73650},1,20,0,0,3,8,{calls},6')
        self.write(weekly)
        args = dict(pid=13, start=start, end=end)
        trace = read_week(self.path, **args, origin=100, times=[1 + i * .2 for i in range(count+1)])
        self.args = dict(trace=trace, **args)
        self.rows = [f'valuation,2,13,1000,{start},{end}']
        self.rows += [f'{start+6*i},0,0,0,0,0,0,0,0' for i in range(count)]
        self.rows[1:4] = [f'{start},2,7,3,4,15,3,0,5', f'{start+6},1,2,1,1,3,1,0,8',
                          f'{start+12},1,0,0,0,0,0,0,0']

    def read(self, rows=None):
        self.write(self.rows if rows is None else rows)
        return read_valuations(self.path, **self.args)

    def wave3_fixture(self, days=60, enabled=True):
        self.fixture(days)
        self.args['wave3'] = 'on' if enabled else 'off'
        self.rows[0] = self.rows[0].replace('valuation,2,', 'valuation,3,') + f',{int(enabled)}'
        self.rows[1:] = [r + ',0' * 19 for r in self.rows[1:]]

    def wave3_row(self, index, **values):
        fields = dict.fromkeys(self.batch, 0)
        fields.update(values)
        return ','.join([*self.rows[index + 1].split(',')[:9], *map(str, fields.values())])

    def test_wave3_join_and_weighted_metrics(self):
        for days in (60, 120):
            self.wave3_fixture(days)
            self.rows[1] = self.wave3_row(0, **self.batch)
            # Dispatch can succeed even if the caller claims all available work.
            self.rows[2] = self.wave3_row(1, calls=2, parallel_calls=2, states=256,
                                          caller_states=256, wait_ticks=9, parallel_ticks=19)
            self.rows[3] = self.wave3_row(2, calls=1)
            # Helpers can work outside the selected investment candidate scope.
            self.rows[4] = self.wave3_row(3, calls=2, parallel_calls=1, states=512, helpers=2,
                                          helper_states=512, parallel_ticks=21, commit_ticks=4,
                                          helper_evals=8, helper_kind1=2, helper_estimates=8,
                                          helper_estimate_ticks=7, commit_states=7)
            result = self.read()
            row = result['rows'][0]['wave3']
            self.assertTrue(row['enabled'])
            self.assertEqual(row['nonparallel_calls'], 2)
            self.assertAlmostEqual(row['hit_pct'], 100 / 3)
            self.assertEqual(row['helper_state_pct'], 75)
            self.assertEqual(row['wait_pct'], 35)
            self.assertEqual(row['helper_estimate_ms'], 26)
            self.assertEqual(row['attributed_estimate_ms'], 9)
            self.assertEqual(result['rows'][1]['wave3']['helper_state_pct'], 0)
            self.assertEqual(result['rows'][2]['wave3']['hit_pct'], 0)
            self.assertIsNone(result['rows'][2]['wave3']['wait_pct'])
            self.assertEqual(result['rows'][3]['estimates'], 0)
            totals = result['totals']
            self.assertEqual(totals['estimates'], 5)  # Never add attributed helpers a second time.
            self.assertEqual(totals['estimate_ticks'], 18)
            wave = totals['wave3']
            self.assertEqual(wave['hit_pct'], 50)
            self.assertEqual(wave['nonparallel_calls'], 4)
            self.assertEqual(wave['helpers'], 5)
            self.assertEqual(wave['parallel_ms'], 60)
            self.assertEqual(wave['commit_ms'], 14)
            self.assertEqual(wave['wait_ms'], 16)
            self.assertAlmostEqual(wave['wait_pct'], 1600 / 60)
            self.assertAlmostEqual(wave['helper_state_pct'], 56000 / 832)
            self.assertEqual(wave['helper_estimates'], 19)
            self.assertEqual(wave['attributed_estimates'], 2)

    def test_no_wave3_evidence_is_not_a_measured_zero(self):
        self.fixture()
        self.assertNotIn('wave3', self.read()['totals'])
        for enabled in (False, True):
            self.wave3_fixture(enabled=enabled)
            wave = self.read()['totals']['wave3']
            self.assertIs(wave['enabled'], enabled)
            self.assertIsNone(wave['hit_pct'])
            self.assertIsNone(wave['helper_state_pct'])
            self.assertIsNone(wave['wait_pct'])
        self.wave3_fixture(enabled=False)
        self.rows[1] = self.wave3_row(0, calls=1)
        with self.assertRaisesRegex(ValueError, 'Wave 3'):
            self.read()

    def test_wave3_version_and_configuration_binding(self):
        self.fixture()
        old = self.rows
        self.wave3_fixture()
        args = {k: v for k, v in self.args.items() if k != 'trace'}
        self.assertEqual(check_header(self.rows[0] + '\r\n', **args), 1000)
        for update in (dict(pid=False), dict(start=0), dict(end=24), dict(wave3='off'),
                       dict(wave3=True), dict(wave3=''), dict(wave3=None)):
            with self.subTest(update=update), self.assertRaises(ValueError):
                check_header(self.rows[0], **(args | update))
        for i, value in enumerate(('not-valuation', '2', '12', '0', '1', '2', '2')):
            fields = self.rows[0].split(',')
            fields[i] = value
            with self.subTest(i=i), self.assertRaises(ValueError):
                self.read([','.join(fields), *self.rows[1:]])
        for rows in (old, [self.rows[0], *old[1:]], [*self.rows, self.rows[-1]],
                     self.rows[:-1], [self.rows[0], self.rows[1] + ',0', *self.rows[2:]]):
            with self.assertRaises(ValueError):
                self.read(rows)
        self.args.pop('wave3')
        with self.assertRaises(ValueError):
            self.read()

    def test_wave3_inconsistent_work_or_attribution(self):
        self.wave3_fixture()
        for changes in (
                dict(calls=0), dict(calls=2**32), dict(parallel_calls=0), dict(helpers=0), dict(helpers=7),
                dict(helper_states=1, caller_states=63), dict(caller_states=17),
                dict(states=63, caller_states=15), dict(states=513, caller_states=465),
                dict(caller_states=64, helper_states=0, helpers=0),
                dict(retries=65), dict(commit_states=65), dict(wait_ticks=21),
                dict(commit_ticks=11), dict(wait_ticks=0, parallel_ticks=0),
                dict(helper_evals=-1), dict(helper_estimate_ticks=2**64),
                dict(helper_kind1=10), dict(attributed_evals=8), dict(attributed_kind1=4),
                dict(attributed_estimates=5), dict(attributed_estimate_ticks=16),
                dict(attributed_kind1=0), dict(attributed_estimate_ticks=0),
                dict(attributed_estimates=4), dict(attributed_evals=7),
                dict(helper_kind1=2), dict(helper_estimate_ticks=9), dict(helper_estimate_ticks=61),
                dict(helper_evals=4)):
            line = self.wave3_row(0, **(self.batch | changes))
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.read([self.rows[0], line, *self.rows[2:]])
        for update in (dict(helpers=1), dict(wait_ticks=1), dict(commit_ticks=1),
                       dict(parallel_ticks=2), dict(helper_evals=1)):
            with self.subTest(update=update), self.assertRaises(ValueError):
                self.read([self.rows[0], self.wave3_row(0, **update), *self.rows[2:]])

    def test_valuation_join_and_weighted_cost(self):
        for days in (60, 120):
            self.fixture(days)
            result = self.read()
            rows, totals = result['rows'], result['totals']
            self.assertEqual(len(rows), days * 4)
            self.assertEqual(rows[0]['hour'], self.args['start'])
            self.assertEqual(rows[-1]['hour'], self.args['end'] - 6)
            self.assertEqual(rows[0]['estimate_ms'], 15)  # parallel sum can exceed wall time
            self.assertEqual(rows[0]['mode2_ms'], 6)
            self.assertEqual(rows[0]['us_per_estimate'], 3750)
            self.assertIsNone(rows[2]['us_per_estimate'])
            self.assertEqual(totals['candidates'], 13)
            self.assertEqual(totals['estimates'], 5)
            self.assertEqual(totals['estimate_ticks'], 18)
            self.assertEqual(totals['max_workers'], 3)
            self.assertEqual(totals['worker_samples'], 4)
            self.assertAlmostEqual(totals['us_per_estimate'], 3600)

    def test_estimate_time_bounded_by_workers_and_calls(self):
        self.fixture()
        for estimates, workers, ticks in ((1, 1, 6000), (1, 3, 7), (4, 3, 19)):
            self.rows[1] = f"{self.args['start']},2,7,3,{estimates},{ticks},{workers},0,5"
            with self.subTest(ticks=ticks), self.assertRaisesRegex(ValueError, 'tick 0'):
                self.read()
        # Recover six QPC ticks even though (6 / 10000) * 10000 rounds down.
        self.rows[0] = self.rows[0].replace(',1000,', ',10000,')
        self.args['trace']['qpf'] = 10000
        self.args['trace']['frames'][0]['mode2'][0x5C73650] = (2, 6 / 10000)
        self.rows[1] = f"{self.args['start']},2,7,3,4,18,3,0,5"
        self.assertEqual(self.read()['rows'][0]['estimate_ticks'], 18)

    def test_wave3_estimate_time_separates_attributed_helpers(self):
        self.wave3_fixture()
        self.rows[1] = self.rows[1].replace(',15,3,0,5', ',15,1,0,5')
        self.rows[1] = self.wave3_row(0, **self.batch)
        # One direct worker used all six ticks. Two helpers contributed nine more.
        self.assertEqual(self.read()['rows'][0]['estimate_ticks'], 15)
        for attributed in (8, 13):
            self.rows[1] = self.wave3_row(0, **(self.batch | dict(attributed_estimate_ticks=attributed)))
            with self.subTest(attributed=attributed), self.assertRaisesRegex(ValueError, 'tick 0'):
                self.read()

    def test_valuation_window_and_trace(self):
        self.fixture()
        self.args['trace']['shift'] = 0
        with self.assertRaises(ValueError):
            self.read()
        self.fixture()
        for rows in (self.rows[:-1], self.rows + [self.rows[-1]], self.rows[1:],
                     self.rows[:1] + self.rows[2:4] + self.rows[1:2] + self.rows[4:]):
            with self.assertRaises(ValueError):
                self.read(rows)
        for i, value in enumerate(('other', '1', '14', '999', '0', '0')):
            fields = self.rows[0].split(',')
            fields[i] = value
            with self.subTest(i=i), self.assertRaises(ValueError):
                self.read([','.join(fields), *self.rows[1:]])
        self.args['trace']['frames'][0].pop('mode2')
        with self.assertRaises(ValueError):
            self.read()

    def test_valuation_counter_invariants(self):
        self.fixture()
        for counts in ('3,7,3,4,15,3,0,5', '2,7,8,4,15,3,0,5', '2,7,0,4,15,3,0,5',
                       '2,7,3,0,15,3,0,5', '2,7,3,4,0,3,0,5', '2,7,3,4,15,257,0,300',
                       '2,7,3,4,15,0,0,5', '2,7,3,4,15,3,1,5', '2,7,3,4,-1,3,0,5',
                       '2,7,3,4,15,3,0', '2,7,3,4,15,24,3,0,5', '2,7,3,4,15,3,0,2',
                       '2,7,0,0,0,0,0,0', '2,0,0,0,0,0,0,1', f'2,7,3,4,{2**64},3,0,5'):
            with self.subTest(counts=counts), self.assertRaises(ValueError):
                self.read([self.rows[0], f"{self.args['start']},{counts}", *self.rows[2:]])

    def test_complete_window_without_estimates_keeps_passes(self):
        self.fixture()
        self.rows[1] = f"{self.args['start']},2,0,0,0,0,0,0,0"
        self.rows[2] = f"{self.args['start']+6},1,0,0,0,0,0,0,0"
        totals = self.read()['totals']
        self.assertEqual(totals['passes'], 4)
        self.assertEqual(totals['estimates'], 0)
        self.assertIsNone(totals['estimate_ms'])
        self.assertIsNone(totals['us_per_estimate'])

    def test_native_pass_counter_width(self):
        self.fixture()
        self.args['trace']['frames'][0]['mode2'][0x5C73650] = (2**32, .006)
        self.rows[1] = f"{self.args['start']},{2**32},7,3,4,15,3,0,5"
        with self.assertRaisesRegex(ValueError, 'tick 0'):
            self.read()


if __name__ == '__main__':
    unittest.main()
