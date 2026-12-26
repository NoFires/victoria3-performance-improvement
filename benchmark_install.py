"""Read-only preflight for the standard Victoria 3 benchmark."""

from pathlib import Path
import stat

import v3


MODULES = tuple(map(Path, (
    'version.dll', 'V3Performance/Play.exe', 'V3Performance/V3Performance.dll',
    'V3Performance/V3TaskQueue.dll', 'V3Performance/V3Memory.dll',
    'V3Performance/V3Scheduler.dll', 'V3Performance/MinHook-LICENSE.txt',
)))


def resolve_exe(game_dir: Path | None) -> Path:
    """Resolve an explicit game root, binaries directory, or executable."""
    if game_dir is None:
        return v3.EXE
    path = Path(game_dir).resolve()
    if path.is_dir():
        root_exe = path / 'binaries/victoria3.exe'
        path = root_exe if root_exe.is_file() else path / 'victoria3.exe'
    if path.name.lower() != 'victoria3.exe' or not path.is_file():
        raise ValueError(f'指定的游戏路径中找不到 victoria3.exe：{game_dir}')
    return path


def _file_hash(path):
    try:
        info = path.lstat()
        if (not stat.S_ISREG(info.st_mode) or not info.st_size or
                getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise ValueError(f'需要非空的普通文件：{path}')
        return v3.digest(path)
    except OSError as exc:
        raise ValueError(f'无法校验文件：{path}') from exc


def verify_install(exe: Path, *, tuned: bool) -> dict:
    """Allow an unmodified game only for the baseline. Never consume a pending token."""
    folder = exe.parent
    token = folder / 'V3Performance/.launch_armed'
    if token.exists() or token.is_symlink():
        raise ValueError('检测到 V3Performance/.launch_armed，已取消基准测试以免误激活或消耗启动凭证')
    host = folder / 'version.dll'
    if not host.exists() and not host.is_symlink():
        if tuned:
            raise ValueError('优化组需要先安装标准版 version.dll')
        return {}

    verified = {}
    for path in MODULES:
        installed = _file_hash(folder / path)
        if installed != _file_hash(v3.ROOT / 'dist' / path):
            raise ValueError(f'已安装文件与正式构建不符：{path}')
        verified[str(path)] = installed
    return verified
