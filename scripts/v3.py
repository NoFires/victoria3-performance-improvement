"""Windows benchmark launcher. Players use V3Performance/Play.exe."""

import hashlib
import os
from pathlib import Path
import subprocess

import psutil

import action_batch

ROOT = Path(__file__).resolve().parents[1]
LOCAL = ROOT / '.local'
EXE = Path(r'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries\victoria3.exe')
EXE_HASH = 'e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25'
STEAM_APP_ID = '529340'  # native/play_launch.hpp::kSteamAppId
TASK_MODE = (4 | 2048 | 32768 | 2097152 | 268435456 | 2147483648 |
             (1 << 32) | (1 << 33) | (1 << 34) | (1 << 35) | (1 << 36) |
             (1 << 38) | (1 << 40) | (1 << 41) | (1 << 42) |
             (1 << 43) | (1 << 44) | (1 << 45) |
             (1 << 49) | (1 << 50) | (1 << 52) | (1 << 53) | (1 << 54) |
             (1 << 55) | (1 << 58) | (1 << 60) | (1 << 61))  # Must match feature::player.
ALLOCATOR = {
    'MIMALLOC_EAGER_COMMIT': '0',
    'MIMALLOC_DECOMMIT_DELAY': '10',
    'MIMALLOC_SEGMENT_DECOMMIT_DELAY': '100',
}


def digest(path):
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def check_game(exe):
    if exe.name.lower() != 'victoria3.exe' or digest(exe) != EXE_HASH:
        raise ValueError('游戏版本与本机验证的 1.15.3 不同，已取消启动。')
    if any((p.info['name'] or '').lower() == 'victoria3.exe'
           for p in psutil.process_iter(['name'])):
        raise RuntimeError('已有 V3 进程，未启动或修改任何游戏。')


def launch(exe, *, tuned=True, test_args=(), trace=None, visible=False, ai_schedule=None):
    if ai_schedule is not None and (not tuned or not test_args or not trace
                                    or ai_schedule not in action_batch.MODES):
        raise ValueError('Invalid AI schedule benchmark')
    check_game(exe)
    cmd = [str(exe), *test_args]
    env = os.environ.copy()
    env.pop('V3PERF_ACTION_BATCH', None)
    env.pop('V3PERF_REGION_STOCK', None)
    if test_args:
        # Keep benchmark-only changes local to the child process.
        env = {k: v for k, v in env.items() if not k.startswith(('MIMALLOC_', 'V3PERF_'))}
    if tuned:
        env['V3PERF_ACTIVE'] = '1'
        env.update(ALLOCATOR)
    else:
        env.pop('V3PERF_ACTIVE', None)
        env.pop('V3PERF_TEST_TRACE', None)
        if test_args:
            # A pending Play.exe token must never activate a benchmark baseline.
            env['V3PERF_ACTIVE'] = '0'
    info = subprocess.STARTUPINFO()
    if test_args:
        # Match the game's Play.exe direct launch without changing the parent or Steam files.
        env.setdefault('SteamAppId', STEAM_APP_ID)
        env.setdefault('SteamGameId', STEAM_APP_ID)
        env['TMP'] = env['TEMP'] = str(LOCAL)
        if tuned and trace:
            env['V3PERF_TEST_TRACE'] = str(trace)
            if ai_schedule:
                env['V3PERF_ACTION_BATCH'] = str(action_batch.MODES[ai_schedule])
                if action_batch.MODES[ai_schedule] & action_batch.REGION:
                    env['V3PERF_REGION_STOCK'] = '1'
        if not visible:
            info.dwFlags = subprocess.STARTF_USESHOWWINDOW
            info.wShowWindow = 0
    return psutil.Popen(cmd, cwd=exe.parent, env=env, startupinfo=info)
