"""Run all or selected offline regression groups from source, without a game install."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
# Each group names the existing build.ps1 fixtures and unittest targets.
GROUPS = {
    '20': ('Investment goods', ['economy/eval_goods'], []),
    '26': ('Freight and simulation speed', ['economy/invest_eval_fast'],
           ['tests.test_issue26', 'tests.test_v3.MultiSpeedComparisonTest']),
    '27': ('Wartime routes and naval visibility',
           ['ai/astar_fast', 'ai/formation_astar_fast', 'ai/supply_astar_fast', 'map/diorama_opt'], []),
    '28': ('Launcher, upgrade and packaging', ['launcher/play', 'launcher/updater'],
           ['tests.test_release_archive', 'tests.test_steam_launch', 'tests.test_framework_upgrade']),
    'plugins': ('Official plugins, selection closure and settings visibility',
                ['tests/official_selection'],
                ['tests.test_official_plugins']),
    '30': ('Tooltip lifetime', ['gui/gui_update_fast'], []),
    'mp': ('4:Counters, resync and session reset',
           ['diag/infra_sync_fix', 'diag/load_crash_guard', 'scheduling/session_reset'], ['tests.test_mp']),
    'save': ('Save replay and comparison', ['memory/stream_save', 'memory/save_capacity'],
             ['tests.test_v3.MeasureTest', 'tests.test_benchmark_save', 'tests.test_compare_custom']),
    'memory': ('Memory pressure and task storage', ['memory/low_mem_gfx', 'memory/task_pool'], []),
}


def compiler():
    config = ROOT / '.local/toolchain.txt'
    path = os.getenv('V3_TOOLCHAIN')
    if not path and config.is_file():
        path = next((s.strip() for s in config.read_text('utf-8-sig').splitlines() if s.strip()), None)
    if path:
        return Path(path) / 'g++.exe'
    return Path(shutil.which('g++.exe') or 'C:/msys64/ucrt64/bin/g++.exe')


def build_inputs(target, lines):
    # Use the same translation units and import libraries as the full build.
    if target.startswith('tests/'):
        source = target + '_test.cpp'
    else:
        prefix = 'src/' if target.startswith('launcher/') else 'src/performance/'
        source = prefix + target + '_test.cpp'
    matches = [s.split() for s in lines if s.strip().startswith('Build-Target ' + source + ' ')]
    if len(matches) != 1:
        raise ValueError(f'Expected one Build-Target for {source}, found {len(matches)}')
    return [arg for arg in matches[0] if arg.endswith('.cpp') or arg.startswith('-l') or arg.startswith('-D') or arg == '.local/hook_registry.o']


def native(case, target, folder, gxx, inputs):
    exe = folder / (Path(target).name + '.exe')
    env = {**os.environ, 'PATH': str(gxx.parent) + os.pathsep + os.environ['PATH']}
    flags = ['-std=c++20', '-O2', '-static', '-I', 'third_party/minhook/include']
    if case == 'mp':
        flags.append('-DV3_PROFILE')  # Includes synchronized two-thread fixtures.
    resolved_inputs = []
    pre_cmds = []
    for item in inputs:
        if item == '.local/hook_registry.o':
            obj = folder / 'hook_registry.o'
            gcc = gxx.with_name('gcc.exe')
            pre_cmds.append([gcc, '-std=c11', '-O2', '-DV3_TASK_QUEUE', '-c',
                             'src/framework/src/hook_registry.c', '-o', obj])
            resolved_inputs.append(obj)
        else:
            resolved_inputs.append(item)
    try:
        for cmd in (*pre_cmds, [gxx, *flags, *resolved_inputs, '-o', exe], [exe]):
            subprocess.run(cmd, cwd=ROOT, env=env, check=True, timeout=180,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print((exc.stdout or b'').decode(errors='replace'), file=sys.stderr)
        print(f'FAIL [{case}] {target}: {exc}', file=sys.stderr)
        return False
    print(f'PASS [{case}] {target}', flush=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('groups', nargs='*', help=' '.join(GROUPS) + ' (default: all)')
    args = parser.parse_args()
    cases = list(dict.fromkeys(args.groups or GROUPS))
    for key in cases:
        if key not in GROUPS:
            parser.error(f'unknown group {key!r}, choose from {" ".join(GROUPS)}')
    gxx = compiler()
    if not gxx.is_file():
        parser.error('Set V3_TOOLCHAIN or .local/toolchain.txt to the MSYS2 UCRT64 bin directory')
    lines = (ROOT / 'build.ps1').read_text('utf-8-sig').splitlines()
    targets = [(key, target, build_inputs(target, lines)) for key in cases for target in GROUPS[key][1]]
    failed = []
    with tempfile.TemporaryDirectory(prefix='v3-regression-') as tmp, ThreadPoolExecutor(4) as pool:
        jobs = [(key, pool.submit(native, key, target, Path(tmp), gxx, inputs))
                for key, target, inputs in targets]
        for key in cases:
            title, _, tests = GROUPS[key]
            print(f'[{key}] {title}', flush=True)
            if tests and subprocess.run([sys.executable, '-B', '-m', 'unittest', *tests], cwd=ROOT).returncode:
                failed.append(key)
        failed.extend(key for key, job in jobs if not job.result())
    if failed:
        sys.exit('Failed groups: ' + ', '.join(sorted(set(failed))))
    print(f'PASS {len(cases)} groups, {len(jobs)} native fixtures')


if __name__ == '__main__':
    main()
