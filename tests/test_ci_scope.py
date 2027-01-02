import subprocess
import unittest
from unittest.mock import patch

from scripts import ci_scope as ci


class CiScopeTest(unittest.TestCase):
    repo = 'owner/repo'
    push = {'ref': 'refs/heads/' + ci.DEV, 'before': 'cancelled', 'after': 'new'}

    def test_files(self):
        for paths, expected in (
            ([b'README.md'], 'docs'),
            ([b'docs/ARCHITECTURE.md'], 'python'),
            ([b'docs/V3MF_OFFICIAL_PLUGINS.md', b'README.md'], 'python'),
            ([b'notes.md', b'scripts/example.py'], 'python'),
            ([b'src/framework/examples/a.c', b'src/framework/tests/test_devkit.c'], 'framework'),
            ([b'src/framework/tests/fixture_grants.py'], 'all'),
            ([b'src/framework/tests/test_settings_visibility.py'], 'all'),
            ([b'src/framework/tools/v3mf_build.py'], 'all'),
            ([b'tests/chain.py'], 'all'),
            ([b'tests/bootstrap.py'], 'all'),
            ([b'.github/workflows/release.yml'], 'all'),
            ([b'scripts/ci_scope.py'], 'all'),
            ([b'deleted.cpp', b'renamed.md'], 'all'),
        ):
            with self.subTest(paths=paths):
                self.assertEqual(ci.scope_for_paths(paths), expected)

    @patch('scripts.ci_scope.subprocess.run')
    def test_only_own_development_draft_defers_to_push(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, b'src/core.cpp\0')
        head = {'repo': {'full_name': self.repo}, 'ref': ci.DEV}
        pr = {'base': {'ref': 'main'}, 'head': head, 'draft': True}
        for draft, repo, expected in ((True, self.repo, 'defer'), (False, self.repo, 'all'),
                                      (True, 'fork/repo', 'all')):
            head['repo']['full_name'] = repo
            pr['draft'] = draft
            self.assertEqual(ci.select('pull_request', {'pull_request': pr}, self.repo), expected)

    @patch('scripts.ci_scope.subprocess.run')
    def test_main_pr_scopes_by_changed_paths(self, run):
        head = {'repo': {'full_name': self.repo}, 'ref': 'docs/readme-tweak'}
        pr = {'base': {'ref': 'main'}, 'head': head, 'draft': False}
        for stdout, expected in (
            (b'README.md\0docs/TROUBLESHOOTING.md\0', 'docs'),
            (b'scripts/release_notes.py\0README.md\0', 'python'),
            (b'src/framework/examples/01_hello_tick_c/hello_tick.c\0', 'framework'),
            (b'src/shared/build_id_parse.hpp\0', 'all'),
        ):
            run.return_value = subprocess.CompletedProcess([], 0, stdout)
            self.assertEqual(ci.select('pull_request', {'pull_request': pr}, self.repo), expected)
            self.assertEqual(run.call_args.args[0][-2:], ['HEAD^1', 'HEAD'])
        run.return_value = subprocess.CompletedProcess([], 128)
        self.assertEqual(ci.select('pull_request', {'pull_request': pr}, self.repo), 'all')

    def test_full_validation(self):
        for ref in ('refs/heads/main', 'refs/tags/v1.2.3'):
            self.assertEqual(ci.select('push', {'ref': ref}, self.repo), 'all')
        self.assertEqual(ci.select('workflow_dispatch', self.push, self.repo), 'all')
        self.assertEqual(ci.select('push', dict(self.push, forced=True), self.repo), 'all')

    @patch('scripts.ci_scope.subprocess.check_output')
    def test_confirm_ready_pr_for_same_commit(self, api):
        api.side_effect = ['[{"draft":false,"head":{"sha":"new"},"number":1}]',
                           '{"draft":false,"mergeable":true,"head":{"sha":"new"}}']
        self.assertEqual(ci.select('push', self.push, self.repo), 'defer')
        api.side_effect = ['[{"draft":false,"head":{"sha":"old"},"number":1}]',
                           '{"workflow_runs":[]}']
        self.assertEqual(ci.select('push', self.push, self.repo), 'all')

    @patch('scripts.ci_scope.subprocess.run')
    @patch('scripts.ci_scope.subprocess.check_output')
    def test_cancelled_push_and_shallow_history(self, api, run):
        api.side_effect = ['[]', '{"workflow_runs":[{"head_sha":"green"}]}'] * 2
        run.return_value = subprocess.CompletedProcess([], 0, b'code.cpp\0notes.md\0')
        self.assertEqual(ci.select('push', self.push, self.repo), 'all')
        self.assertEqual(run.call_args.args[0][-2:], ['green', 'HEAD'])
        run.return_value = subprocess.CompletedProcess([], 128)
        self.assertEqual(ci.select('push', self.push, self.repo), 'all')
        pr = {'base': {'ref': ci.DEV}}
        run.return_value = subprocess.CompletedProcess([], 0, b'notes.md\0')
        self.assertEqual(ci.select('pull_request', {'pull_request': pr}, self.repo), 'docs')
        self.assertEqual(run.call_args.args[0][-2:], ['HEAD^1', 'HEAD'])
