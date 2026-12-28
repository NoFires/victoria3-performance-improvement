"""Synthetic fixtures for the investment diagnostics."""

from pathlib import Path
import tempfile
import unittest

from investment_report import read_valuations
from weekly_tasks import read_week


class InvestmentReportTest(unittest.TestCase):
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
        self.rows[1] = f"{self.args['start']},2,0,0,0,0,0,0,0"
        self.rows[2] = f"{self.args['start']+6},1,0,0,0,0,0,0,0"
        with self.assertRaisesRegex(ValueError, 'No investment estimates'):
            self.read()

    def test_native_pass_counter_width(self):
        self.fixture()
        self.args['trace']['frames'][0]['mode2'][0x5C73650] = (2**32, .006)
        self.rows[1] = f"{self.args['start']},{2**32},7,3,4,15,3,0,5"
        with self.assertRaisesRegex(ValueError, 'tick 0'):
            self.read()


if __name__ == '__main__':
    unittest.main()
