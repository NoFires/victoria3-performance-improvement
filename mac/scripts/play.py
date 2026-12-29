#!/usr/bin/env python3
"""带性能补丁启动 Victoria 3（macOS arm64）。

用法: play.py [--check] [游戏参数...]
  --check   只检查补丁和游戏版本，不启动
其余参数原样传给游戏。补丁日志写在 .local/play.log。
"""
import os
import platform
import re
import shutil
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GAME = Path.home() / 'Library/Application Support/Steam/steamapps/common/Victoria 3'
EXE = GAME / 'binaries/victoria3.app/Contents/MacOS/victoria3'
DYLIB = ROOT / 'dist-mac/libv3perf.dylib'
SOURCE = ROOT / 'mac/src/main.cpp'
STAGE = ROOT / '.local/play'
LOG = ROOT / '.local/play.log'
APP_ID = '529340'
CPU_ARM64 = 0x0100000c
LC_UUID = 0x1b


class Problem(Exception):
    pass


def game_uuid(path):
    """读出 Mach-O（通用或单架构）里 arm64 部分的 LC_UUID。"""
    with path.open('rb') as f:
        magic, count = struct.unpack('>II', f.read(8))
        start = 0
        if magic in (0xcafebabe, 0xcafebabf):
            layout = '>IIQQII' if magic == 0xcafebabf else '>IIIII'
            for _ in range(count):
                cpu, _, offset = struct.unpack(layout, f.read(struct.calcsize(layout)))[:3]
                if cpu == CPU_ARM64:
                    start = offset
                    break
            else:
                raise Problem('游戏程序里没有 arm64 版本。')
        f.seek(start)
        magic, cpu, _, _, ncmds, size, _, _ = struct.unpack('<8I', f.read(32))
        if magic != 0xfeedfacf or cpu != CPU_ARM64:
            raise Problem('无法识别游戏程序格式。')
        commands = f.read(size)
    position = 0
    for _ in range(ncmds):
        command, length = struct.unpack_from('<II', commands, position)
        if command == LC_UUID:
            return commands[position + 8:position + 24]
        position += length
    raise Problem('游戏程序里没有 UUID。')


def supported_uuid(source):
    match = re.search(r'kGameUuid\[16\]\s*=\s*\{([^}]*)\}', source.read_text('utf-8'))
    values = [int(v, 0) for v in match[1].split(',') if v.strip()] if match else []
    if len(values) != 16:
        raise Problem(f'无法从 {source} 读出 kGameUuid。')
    return bytes(values)


def verify():
    if os.environ.get('DYLD_INSERT_LIBRARIES'):
        raise Problem('环境里已经设置了 DYLD_INSERT_LIBRARIES，本启动器不做合并。请先清除它再运行\n'
                      '（fish: set -e DYLD_INSERT_LIBRARIES；zsh/bash: unset DYLD_INSERT_LIBRARIES）。')
    if platform.machine() != 'arm64':
        raise Problem('请在原生 arm64 终端里运行（当前可能在 Rosetta 下）。')
    if not DYLIB.is_file():
        raise Problem(f'找不到补丁 {DYLIB}，请先运行 sh mac/build.sh。')
    if not EXE.is_file():
        raise Problem(f'找不到游戏程序 {EXE}。')
    if game_uuid(EXE) != supported_uuid(SOURCE):
        raise Problem('游戏已更新，和补丁支持的版本不一致，本次不启动。\n'
                      '想玩请直接从 Steam 启动原版；补丁要针对新版本重新验证后才能用。')


def launch(arguments):
    # 注入一份副本: 游戏运行时重新编译，不会改到它正在用的文件。
    STAGE.mkdir(parents=True, exist_ok=True)
    library = STAGE / DYLIB.name
    fresh = STAGE / (DYLIB.name + '.new')
    shutil.copyfile(DYLIB, fresh)
    os.replace(fresh, library)
    env = dict(os.environ, SteamAppId=APP_ID, SteamGameId=APP_ID,
               DYLD_INSERT_LIBRARIES=str(library), V3PERF_LOG=str(LOG))
    print(f'启动游戏，补丁日志: {LOG}', flush=True)
    os.chdir(GAME / 'binaries')
    os.execve(str(EXE), [str(EXE), *arguments], env)


def main(argv):
    # 不用 argparse: 游戏的单横线参数（如 -handsoff）会被它当成 -h。
    if '-h' in argv or '--help' in argv:
        print(__doc__)
        return 0
    try:
        verify()
        if '--check' in argv:
            print('检查通过: 补丁和游戏版本一致。')
            return 0
        launch(argv)
    except Problem as problem:
        print(problem, file=sys.stderr)
        return 1
    except (OSError, struct.error) as error:
        print(f'启动失败: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
