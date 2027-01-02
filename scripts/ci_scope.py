"""Select CI checks without using a partial diff for a main-branch review."""

import json
import os
from pathlib import Path
import subprocess


DEV = 'feat/v3mf-v2-platform'


PYTHON_TESTED_DOCS = (
    b'docs/ARCHITECTURE.md',
    b'docs/V3MF_OFFICIAL_PLUGINS.md',
)


def scope_for_paths(paths):
    code = [p for p in paths if not p.endswith(b'.md') or p in PYTHON_TESTED_DOCS]
    if not code:
        return 'docs'
    if all((p in PYTHON_TESTED_DOCS or
            (p.endswith(b'.py') and not p.startswith(b'src/framework/') and
             p not in (b'tests/bootstrap.py', b'tests/chain.py', b'scripts/ci_scope.py')))
           for p in code):
        return 'python'
    # Host, shared headers, fixture_grants.py and settings visibility also feed build.ps1.
    if all(p.startswith((b'src/framework/examples/', b'src/framework/tests/')) and
           p not in (b'src/framework/tests/fixture_grants.py',
                     b'src/framework/tests/test_settings_visibility.py')
           for p in code):
        return 'framework'
    return 'all'


def development_base(repo, sha):
    # A draft uses push CI. Once ready, test the actual main merge instead.
    endpoint = f'repos/{repo}/pulls?state=open&base=main&head={repo.split("/")[0]}:{DEV}'
    try:
        pulls = json.loads(subprocess.check_output(['gh', 'api', endpoint], timeout=10))
        for pr in pulls:
            if not pr['draft'] and pr['head']['sha'] == sha:
                current = json.loads(subprocess.check_output(
                    ['gh', 'api', f'repos/{repo}/pulls/{pr["number"]}'], timeout=10))
                if current['mergeable'] is True and current['head']['sha'] == sha and not current['draft']:
                    return 'defer'
        # A cancelled push may contain changes absent from the latest commit.
        runs = json.loads(subprocess.check_output([
            'gh', 'api', f'repos/{repo}/actions/workflows/release.yml/runs'
            f'?branch={DEV}&event=push&status=success&per_page=1'], timeout=10))
        for run in runs['workflow_runs']:
            return run['head_sha']
    except (OSError, subprocess.SubprocessError, ValueError, KeyError) as error:
        print('Cannot determine previous checks, running full CI:', error)
    return None


def select(event, payload, repo):
    if event == 'pull_request':
        pr = payload['pull_request']
        if (pr['base']['ref'] == 'main' and pr['draft'] and pr['head']['ref'] == DEV and
                pr['head']['repo']['full_name'] == repo):
            return 'defer'
        base = 'HEAD^1'  # First parent of GitHub's test merge.
    elif event == 'push' and payload['ref'] == 'refs/heads/' + DEV:
        if payload.get('created') or payload.get('forced'):
            return 'all'
        base = development_base(repo, payload['after'])
        if base == 'defer':
            return 'defer'
        if not base or base == payload['after']:
            return 'all'
    else:
        return 'all'
    diff = subprocess.run(['git', 'diff', '--no-renames', '--name-only', '-z', base, 'HEAD'],
                          stdout=subprocess.PIPE)
    if diff.returncode:
        return 'all'
    return scope_for_paths(diff.stdout.split(b'\0')[:-1])


if __name__ == '__main__':
    data = json.loads(Path(os.environ['GITHUB_EVENT_PATH']).read_text(encoding='utf-8'))
    scope = select(os.environ['GITHUB_EVENT_NAME'], data, os.environ['GITHUB_REPOSITORY'])
    print('CI checks:', scope)
    with open(os.environ['GITHUB_OUTPUT'], 'a') as output:
        print('scope=' + scope, file=output)
