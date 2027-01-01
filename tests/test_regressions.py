"""Keep offline groups connected to the build as test dependencies evolve."""

import unittest

from tests.regressions import GROUPS, ROOT, build_inputs


class RegressionTargetsTest(unittest.TestCase):
    def test_groups_reference_existing_fixtures(self):
        lines = (ROOT / 'build.ps1').read_text('utf-8-sig').splitlines()
        for key, (_, targets, _) in GROUPS.items():
            for target in targets:
                with self.subTest(group=key, target=target):
                    inputs = build_inputs(target, lines)
                    self.assertTrue(inputs[0].endswith('_test.cpp'))
                    for source in inputs:
                        if source.endswith('.cpp'):
                            self.assertTrue((ROOT / source).is_file(), source)

    def test_extra_link_inputs_and_missing_or_ambiguous_targets(self):
        line = ('Build-Target src/performance/scheduling/reset_test.cpp src/other.cpp '
                '@traceFlags -lpsapi -o .local/reset.exe')
        self.assertEqual(build_inputs('scheduling/reset', [line]),
                         ['src/performance/scheduling/reset_test.cpp', 'src/other.cpp', '-lpsapi'])
        for bad in ([], [line, line]):
            with self.assertRaises(ValueError):
                build_inputs('scheduling/reset', bad)
