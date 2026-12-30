"""Reproducible single-player settings and observations, with no device names or paths."""

import json
import re

from benchmark_startup import debug_logs, startup_logs
from v3 import TASK_MODE, digest


DISPLAY_MODES = ('borderless_fullscreen', 'windowed', 'fullscreen')
FPS_CAPS = ('off', '30', '60', '90', '120', '144', '165')
RENDER_FIELDS = ('display_mode', 'fps_cap', 'vsync', 'vulkan_requested')
SAMPLE_FIELDS = ('scheduler_samples', 'scheduler_active_samples', 'max_ideal_cores')
REPORT_FIELDS = (*RENDER_FIELDS, 'visible', 'renderer', 'scheduler_requested', 'task_mode', *SAMPLE_FIELDS)


def input_config(folder, *, tuned, vulkan):
    """Read the pre-launch copy. The game can rewrite pdx_settings.json on exit."""
    settings = json.loads((folder / 'input_settings.json').read_text('utf-8-sig'))
    if not isinstance(settings, dict) or not isinstance(settings.get('Graphics', {}), dict):
        raise ValueError('Invalid Graphics settings')
    graphics = settings.get('Graphics', {})
    display = graphics.get('display_mode')
    cap = graphics.get('setting_framerate_cap')
    vsync = graphics.get('vsync')
    # Only report known game enums. Unknown preferences must not leak arbitrary strings.
    return dict(display_mode=display if display in DISPLAY_MODES else None,
                fps_cap=cap if cap in FPS_CAPS else None,
                vsync=vsync if type(vsync) is bool else None, vulkan_requested=vulkan,
                scheduler_requested='default' if tuned else 'off')


def selected_renderer(debug):
    """The logger and its selection message must be on the same line."""
    selected = []
    for source, message, backend in (('gfx_dx11_master_context', 'adapter', 'DX11'),
                                     ('gfx_vk_master_context', 'device', 'Vulkan')):
        prefix = rf'(?:\[\d\d:\d\d:\d\d\])?(?:\[{source}\.cpp:\d+\]:|{source}\.cpp)'
        if re.search(rf'^{prefix}[ \t]+Selected {message}:', debug, re.M):
            selected.append(backend)
    if len(selected) > 1:
        raise ValueError('Conflicting renderer evidence')
    return selected[0] if selected else None


def scheduler_metrics(records):
    """Column four counts threads given ideal-processor hints during one sample."""
    if not records or any(len(row) < 4 or not row[3].isdecimal() for row in records):
        raise ValueError('Invalid scheduler samples')
    counts = [int(row[3]) for row in records]
    if not any(counts):
        raise ValueError('Failed to verify active scheduler')
    return dict(scheduler_samples=len(counts), scheduler_active_samples=sum(n > 0 for n in counts),
                max_ideal_cores=max(counts))


def capture_observations(folder, meta):
    paths = [*startup_logs(folder, meta), *debug_logs(folder / 'logs')]
    debug = '\n\n'.join(p.read_text('utf8', errors='replace') for p in paths)
    meta['renderer'] = selected_renderer(debug)
    if not meta['renderer'] or (meta['vulkan_requested'] and meta['renderer'] != 'Vulkan'):
        raise ValueError('Cannot confirm the requested graphics backend')
    if meta['allocator']:
        rows = [line.split(',') for line in (folder / 'engine.csv').read_text().splitlines()]
        if (meta['task_mode'] != TASK_MODE or not rows or
                any(len(r) != 75 or int(r[0]) != meta['pid'] or int(r[8]) != TASK_MODE for r in rows)):
            raise ValueError('Incomplete scheduler trace or unexpected PID or task mode')
        meta.update(scheduler_metrics(rows))


def verify_config(folder, meta, stats):
    """Recheck archived inputs and raw observations without consulting the live installation."""
    if not any(k in meta for k in (*RENDER_FIELDS, 'renderer', 'scheduler_requested', 'worker_counts', *SAMPLE_FIELDS)):
        return  # Older archives only have the observations reconstructed by inspect_run.
    if (type(meta.get('visible')) is not bool or not stats.get('renderer') or not stats.get('worker_counts') or
            digest(folder / 'input_settings.json') != meta.get('settings_sha256')):
        raise ValueError('Incomplete or changed benchmark configuration')
    expected = input_config(folder, tuned=bool(meta['allocator']), vulkan='-vulkan' in meta['command'])
    if expected['vulkan_requested'] and stats['renderer'] != 'Vulkan':
        raise ValueError('Vulkan request and selected renderer differ')
    expected['renderer'] = stats['renderer']
    if meta['allocator']:
        if stats.get('task_mode') != TASK_MODE:
            raise ValueError('Unexpected task mask for default scheduling')
        expected.update({key: stats[key] for key in SAMPLE_FIELDS})
    elif any(key in meta for key in SAMPLE_FIELDS):
        raise ValueError('Unexpected scheduler samples on the baseline')
    if any(key not in meta or type(meta[key]) is not type(value) or meta[key] != value
           for key, value in expected.items()):
        raise ValueError('Recorded configuration disagrees with settings, command or logs')
    stats.update(expected, visible=meta['visible'])
