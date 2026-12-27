"""Windows benchmark launcher. Players use V3Performance/Play.exe."""

import hashlib
import os
from pathlib import Path
import subprocess

import psutil

ROOT = Path(__file__).resolve().parent
LOCAL = ROOT / '.local'
EXE = Path(r'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries\victoria3.exe')
EXE_HASH = 'e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25'
TASK_MODE = (4 | 2048 | 32768 | 2097152 | 268435456 | 2147483648 |
             (1 << 32) | (1 << 33) | (1 << 34) | (1 << 35) | (1 << 36) |
             (1 << 38) | (1 << 40) | (1 << 41) | (1 << 42) |
             (1 << 43) | (1 << 44) | (1 << 45) |
             (1 << 49) | (1 << 50) | (1 << 52) | (1 << 53) | (1 << 54) |
             (1 << 55) | (1 << 58) | (1 << 60) | (1 << 61))  # Must match feature::player.
COMMAND_ID_MODE = TASK_MODE | (1 << 63)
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


def launch(exe, *, tuned=True, test_args=(), trace=None, command_id_index=False, command_id_audit=False):
    if (command_id_index or command_id_audit) and not (tuned and test_args and trace):
        raise ValueError('命令 ID 实验需要记录引擎数据的 tuned 基准')
    check_game(exe)
    cmd = [str(exe), *test_args]
    env = os.environ.copy()
    # Only explicit arguments may opt the child process into an experiment.
    for key in ('V3PERF_TEST_TRACE', 'V3PERF_TASK_TEST', 'V3PERF_COMMAND_AUDIT'):
        env.pop(key, None)
    if command_id_audit:
        env['V3PERF_COMMAND_AUDIT'] = '1'
    if tuned:
        env['V3PERF_ACTIVE'] = '1'
        env.update(ALLOCATOR)
    else:
        env.pop('V3PERF_ACTIVE', None)
    info = subprocess.STARTUPINFO()
    if test_args:
        env['TMP'] = env['TEMP'] = str(LOCAL)
        if tuned and trace:
            env['V3PERF_TEST_TRACE'] = str(trace)
            if command_id_index:
                env['V3PERF_TASK_TEST'] = str(COMMAND_ID_MODE)
        info.dwFlags = subprocess.STARTF_USESHOWWINDOW
        info.wShowWindow = 0
    return psutil.Popen(cmd, cwd=exe.parent, env=env, startupinfo=info)
