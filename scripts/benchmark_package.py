"""File identities shared by the benchmark and the offline multiplayer reader."""

from pathlib import Path


ROOT = Path('V3Performance')
PLUGINS = ('v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics')
PLUGIN_FILES = tuple(f'plugins/{name}/{file}' for name in PLUGINS
                     for file in (f'{name}.dll', 'plugin.json'))
RUNTIME = ('V3TaskQueue.dll', 'V3ModFramework.dll', *PLUGIN_FILES)
MODULES = (Path('version.dll'), *(ROOT / file for file in (
    'Play.exe', *RUNTIME, '设置Steam一键启动.cmd', 'Setup_Steam_Launch.cmd', 'setup_steam_launch.ps1',
    'content_packs/v3mf.settings/gui/V3MFSettings.gui',
    'content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml',
    'content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml',
)))

# Old runs recorded fewer hashes, with an optional framework and license.
RETIRED_DLLS = ('V3Performance.dll', 'V3Memory.dll', 'V3Scheduler.dll')
LEGACY_DLLS = (*RETIRED_DLLS, 'V3TaskQueue.dll')
LEGACY_MODULES = (Path('version.dll'), ROOT / 'Play.exe', *(ROOT / name for name in LEGACY_DLLS))
OPTIONAL_FRAMEWORK = ROOT / 'V3ModFramework.dll'
LEGACY_NOTICE = ROOT / 'MinHook-LICENSE.txt'
