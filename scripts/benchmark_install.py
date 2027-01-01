"""Read-only preflight for the standard Victoria 3 benchmark."""

from pathlib import Path
import stat

import v3
from benchmark_package import (LEGACY_DLLS, LEGACY_MODULES, LEGACY_NOTICE, MODULES,
                               OPTIONAL_FRAMEWORK, PLUGIN_FILES, RETIRED_DLLS, RUNTIME)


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


def _present(path):
    # A broken link counts as present so it cannot silently select a smaller package.
    try:
        path.lstat()
    except FileNotFoundError:
        return False
    return True


def _file_hash(path):
    try:
        info = path.lstat()
        if (not stat.S_ISREG(info.st_mode) or not info.st_size or
                getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise ValueError(f'需要非空的普通文件：{path}')
        return v3.digest(path)
    except OSError as exc:
        raise ValueError(f'无法校验文件：{path}') from exc


def _check_launch_token(folder):
    if _present(folder / 'V3Performance/.launch_armed'):
        raise ValueError('检测到 V3Performance/.launch_armed，已取消基准测试以免误激活或消耗启动凭证')


def runtime_files(folder):
    if not any(_present(folder / name) for name in RETIRED_DLLS):
        return RUNTIME
    if any(_present(folder / name) for name in PLUGIN_FILES):
        raise ValueError('检测到新旧性能模块混装，请完整部署同一构建')
    return LEGACY_DLLS


def diagnostic_build(exe: Path, *, require_snapshot=False) -> bool:
    """Read diagnostics in the shared runtime or in both DLLs of a legacy build."""
    folder = exe.parent / 'V3Performance'
    queue = (folder / 'V3TaskQueue.dll').read_bytes()
    core = (folder / 'V3Performance.dll').read_bytes() if runtime_files(folder) == LEGACY_DLLS else queue
    entry = b'V3FlushDiagnostics\0'
    unified = entry in core
    if unified != (entry in queue):
        raise ValueError('V3Performance.dll 与 V3TaskQueue.dll 诊断接口不匹配，请完整部署同一构建')
    if unified:
        if b'valuation,3,' not in queue:
            raise ValueError('V3TaskQueue.dll 缺少 Wave 3 估价诊断，请完整部署新版 -TaskTiming 构建')
        # Earlier review builds exported the same symbol but needed separate
        # opt-ins. A window alone would silently omit two required files.
        if 'V3PERF_INVESTMENT_TIMING\0'.encode('utf-16le') in queue:
            raise ValueError('旧诊断版需要单独选择采集项，请完整部署新版 -TaskTiming 构建')
    elif any(symbol in module for module in (core, queue)
             for symbol in (b'V3FlushWeekly\0', b'V3FlushProfile\0')):
        raise ValueError('旧诊断版不支持统一采集，请完整部署新版 -TaskTiming 构建')
    if require_snapshot and (not unified or b'mp_snapshot' not in core):
        raise ValueError('A matching TaskTiming installation with MP snapshots is required')
    return unified


def verify_install(exe: Path, *, tuned: bool) -> dict:
    """Allow an unmodified game only for the baseline. Never consume a pending token."""
    folder = exe.parent
    _check_launch_token(folder)
    host = folder / 'version.dll'
    if not _present(host):
        if tuned or any(_present(folder / path) for path in (*MODULES[1:], *LEGACY_MODULES[1:], LEGACY_NOTICE)):
            raise ValueError('标准版安装不完整，缺少 version.dll')
        return {}

    dist = v3.ROOT / 'dist'
    # Reject mixed source builds even if the selected subset matches the installation.
    runtime_files(dist / 'V3Performance')
    modules = MODULES
    if runtime_files(folder / 'V3Performance') == LEGACY_DLLS:
        modules = LEGACY_MODULES
        if _present(dist / OPTIONAL_FRAMEWORK) or _present(folder / OPTIONAL_FRAMEWORK):
            modules = (*modules, OPTIONAL_FRAMEWORK)
    if _present(dist / LEGACY_NOTICE) or _present(folder / LEGACY_NOTICE):
        modules = (*modules, LEGACY_NOTICE)
    verified = {}
    for path in modules:
        installed = _file_hash(folder / path)
        if installed != _file_hash(dist / path):
            raise ValueError(f'已安装文件与正式构建不符：{path}')
        verified[str(path)] = installed
    _check_launch_token(folder)
    return verified
