<div align="center">

# V3 Performance

[简体中文](README.md) | **English**

**Performance patch and native mod framework for Victoria 3**

Steam `1.15.3` · Windows x64

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

**[Subscribe to Engine Performance Optimization on the Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3865560872&l=english)** to help more players discover the mod.<br>
Subscribing won't install the patch. [Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) and follow the [installation guide](#installation).

[Native mod development](#native-mod-development) · [Benchmarks](#benchmarks) · [Troubleshooting](#troubleshooting) · [Optimizations](#optimizations) · [Changelog](docs/en/CHANGELOG.md) · [Development](#development)

</div>

V3 Performance speeds up construction, investment, trade and population updates to shorten weekly stalls in single-player and multiplayer. It runs in memory, preserves simulation rules and leaves game files and existing saves untouched. With the same game version and mod setup, you can continue a campaign with the patch enabled or disabled.

**v0.6.0** uses [V3ModFramework](src/framework/README.md) to load five built-in plugins and any approved third-party plugins. Scheduling, memory, simulation and rendering optimizations are on by default. Diagnostics are optional. The standard package includes everything needed for the performance improvements. [Release notes](docs/en/CHANGELOG.md)

## Benchmarks

**v0.6.0** ran 120 days at Speed 5 in 17.66 seconds on an 1894 save with two naval mods. The same run took 132.48 seconds unpatched and 17.55 seconds before the framework change. Both patched runs matched the original simulation and error reports. The team also tested loading saves in both directions. [Test conditions and results](docs/en/RESULTS.md#v060-framework-unification-and-live-acceptance)

### Five 120-day saves

In these earlier **v0.5.0** single-player tests, Speed 5 reached **1.43× to 4.97×** the original speed. All runs used the same PC, DX11 and default settings after a one-month warm-up. Autosaves ran every six months in the first three rows and monthly in the last two. Each row shows unpatched → patched. Compare within rows, as the baseline differs from the v0.6.0 run.

<!-- benchmarks:start -->

| Save and mods | Elapsed (s) | Speedup | Game days/s | Weekly update day avg. (s) | Weekly update day peak (s) | CPU cycle change |
|---|---:|---:|---:|---:|---:|---:|
| **1894 · Lightweight save**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `26.78 → 17.22` | **1.55×** | `4.48 → 6.97` | `0.483 → 0.350` | `0.568 → 0.437` | **-23.6%** |
| **1902 · Multi-front war**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `34.26 → 21.70` | **1.58×** | `3.50 → 5.53` | `0.598 → 0.418` | `0.653 → 0.467` | **-29.9%** |
| **1920 · Late game with a major mod**<br>*[工业与财富 / Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)* | `50.99 → 35.60` | **1.43×** | `2.35 → 3.37` | `1.070 → 0.790` | `1.405 → 0.962` | **-22.9%** |
| **1878 · Multiplayer save**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* | `258.41 → 100.43` | **2.57×** | `0.46 → 1.19` | `4.912 → 1.858` | `6.928 → 3.365` | **-49.6%** |
| **2009 · Modern-day scenario**<br>*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* | `297.05 → 59.78` | **4.97×** | `0.40 → 2.01` | `14.102 → 1.762` | `109.960 → 2.602` | **-61.2%** |

<!-- benchmarks:end -->

All five comparisons use the original unpatched baselines. Player assignments changed for 1878, and the mod files changed for 2009. [Results and validation](docs/en/RESULTS.md#five-120-day-scenarios) · [Reproduction guide](docs/en/BENCHMARKING.md) · [Long-run tests](docs/en/RESULTS.md#long-run-stability-and-known-differences)

## Installation

For **Victoria 3 1.15.3 on Steam, Windows x64**. Close the game and Paradox launcher. In the Steam library, right-click Victoria 3, select **Manage → Browse local files**, then open the `binaries` folder containing `victoria3.exe`.

> [!IMPORTANT]
> **Check the folder first. Never overwrite an existing `version.dll`.** If you see `V3Performance`, `plugins\V3PerformanceLoader.dll` or `version_orig.dll`, start with [upgrading and uninstalling](#upgrading-and-uninstalling). Leave unfamiliar files in place until you know which package installed them.

### Choose one installation

Choose one entry. The release ZIP includes both standard installation and chain forwarding.

| Existing setup | Installation |
|---|---|
| No `version.dll` | [Standard package](#standard-package) |
| Trusted third-party `version.dll` that supports renaming and delayed loading | [Chain forwarding](#chain-forwarding) with the standard package |
| Trusted host that loads a specified plugin early in startup | [Plugin](#plugin) built from source, with the original loader in place |

If the loader requires its original name and cannot load a plugin, leave it in place.

### Standard package

1. Open the [latest release](https://github.com/NoFires/victoria3-performance-improvement/releases/latest). Under **Assets**, download the ZIP starting with `V3Performance-` and the matching `SHA256SUMS.txt`. Skip both `Source code` archives. [Verify the ZIP](docs/en/TROUBLESHOOTING.md#verify-the-download-and-installation).
2. Extract the ZIP outside the game folder. Copy `version.dll` and the entire `V3Performance` folder into `binaries`. Cancel if prompted to merge folders or replace files.
3. **Standard `v0.6.0` package (20 files).** Each built-in plugin has its own DLL and `plugin.json`. The game already supplies `victoria3.exe`. Check the files below against the archive, then go to [launch and verification](#launch-and-verification).

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll
└── V3Performance\
    ├── Play.exe
    ├── V3TaskQueue.dll
    ├── V3ModFramework.dll
    ├── plugins\
    │   ├── v3_scheduler\     v3_scheduler.dll + plugin.json
    │   ├── v3_memory\        v3_memory.dll + plugin.json
    │   ├── v3_simulation\    v3_simulation.dll + plugin.json
    │   ├── v3_rendering\     v3_rendering.dll + plugin.json
    │   └── v3_diagnostics\   v3_diagnostics.dll + plugin.json
    ├── content_packs\v3mf.settings\
    │   ├── gui\V3MFSettings.gui
    │   ├── localization\english\v3mf_settings_l_english.yml
    │   └── localization\simp_chinese\v3mf_settings_l_simp_chinese.yml
    ├── 设置Steam一键启动.cmd
    ├── Setup_Steam_Launch.cmd
    └── setup_steam_launch.ps1
```

### Chain forwarding

Close the game and back up the third-party DLL and its configuration outside the game directory. Rename the DLL to `version_orig.dll`, then follow the [standard installation](#standard-package). Forwarding stays active when you temporarily disable optimizations.

For a custom name, leave the renamed DLL in `binaries`. Write its filename, such as `my_loader.dll`, on a single UTF-8 line in `V3Performance\chain_dll.txt`. Paths, `..`, project DLL names and `steam_api64.dll` are reserved.

### Plugin

Check that your host can load `plugins\V3PerformanceLoader.dll` early in `victoria3.exe` and keep it loaded until exit. Follow the [plugin deployment guide](docs/en/CONTRIBUTING.md#optional-plugin-entry-for-an-existing-third-party-versiondll), deploy with `-Plugin`, then enable the plugin according to your host's instructions. Keep both `dist` and `dist-plugin` from that build for removal. The standard ZIP does not include the plugin. Update from source to preserve your third-party loader.

### Launch and verification

Keep Steam open and run **`binaries\V3Performance\Play.exe`**. If the Paradox launcher appears, choose your playset and start the game within 15 minutes.

- **Steam launch options** — Exit Steam completely before running `V3Performance\Setup_Steam_Launch.cmd`. It backs up and preserves existing arguments and can restore them. For manual setup use `"<game path>\binaries\V3Performance\Play.exe" --steam-wrap -- %command%`.
- **Launch modes** — `Play.exe` defaults to Steam. Use `--launcher` or `--dowser` for the Paradox launcher, or `--direct` or `--quick` to start with the current playset. Check mods and DLC before loading a save.
- **Verify activation** — Find this session by timestamp in `V3Performance\v3perf_error.log`. Look for `stage=runtime` and `reason=session_active` in the same record. Check `v3mf.log` and `plugins.last.tsv` for individual plugins. [Verify plugin and chain entries](docs/en/TROUBLESHOOTING.md#check-whether-the-patch-is-active)

### Upgrading and uninstalling

**Standard installations update automatically.** `Play.exe` checks for updates in the background. The updater verifies, backs up and installs files after the game exits and rolls back on failure. To opt out, add `--no-update` before `--` in Steam launch options or write `auto_update=off` in `V3Performance\update_config.txt`. [Update troubleshooting](docs/en/TROUBLESHOOTING.md#auto-updater-steam-one-click-setup-and-screen-tearing)

- **Standard v0.5.4–v0.5.7** can update automatically. The new `Play.exe` tries to fetch missing plugins and menu assets on the next launch. If offline or interrupted, check the complete archive and `updater.log`.
- **Earlier versions or manual upgrades** — Close the game and launcher. Back up the old archive, settings, logs and user data outside the game directory. Use the old archive and checksums to identify files to move aside. Copy one complete [standard package](#standard-package). Preserve user settings, approvals, third-party plugins and backups. Stop at unknown conflicts. If verification fails, move aside the new files and restore the backup.
- **Standalone framework receipt or a chain pointing to `v3mod_framework.dll`** — Stop manual installation and follow [legacy migration](docs/en/CONTRIBUTING.md#legacy-migration) to avoid loading two hosts.
- **Source builds** — Use the matching [deployment and removal commands](docs/en/CONTRIBUTING.md#deployment-and-removal). Uninstall the previous entry before switching modes.

**Manual removal** — Close the game and launcher. If you configured Steam launch options, exit Steam and restore them with the script or undo your manual changes. Remove only files supplied by your installed archive. Keep user data and third-party plugins. For chain forwarding, back up and move aside your custom `chain_dll.txt`, then rename the original loader back to `version.dll`.

## Troubleshooting

Look up the current session’s `reason` in the [troubleshooting guide](docs/en/TROUBLESHOOTING.md#startup-and-loading-errors). If the game directory is read-only, check `%TEMP%\v3perf_error.log`.

When [reporting an issue](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md), include the time, reproduction steps and redacted log excerpts. Include both peers’ logs for multiplayer, relevant `oos` records for desyncs and `updater.log` for update failures. Mention any missing logs.

## FAQ

**Can multiplayer still go out of sync?** Yes. In one [two-PC test](docs/en/RESULTS.md#v060-framework-unification-and-live-acceptance), v0.6.0 ran 581 game days at Speed 5 with only built-in plugins and no desync. Other setups may differ. Match game, patch, plugin and mod versions and load order on all machines.

**Why does the frame rate drop at Speed 5?** Idle frames take less CPU time so the simulation can advance faster. Input or pausing restores normal refresh. Open tooltips receive full updates. Enable VSync if you see tearing. [Refresh settings](docs/en/TROUBLESHOOTING.md#idle-speed-5-refresh-intervals)

**How do I manage plugins?** Only load trusted plugins. Review approvals in the [plugin manager](src/framework/README.md#授权与解除隔离) after installing or upgrading. `V3PERF_MOD_FRAMEWORK=0` disables third-party plugins only. [Configure built-ins separately](docs/en/TROUBLESHOOTING.md#built-in-and-third-party-plugin-settings). Mod Settings stays hidden with only built-ins or regular Workshop mods.

**How do I temporarily disable the patch?** Close the game and launcher. Undo any Steam launch option calling `Play.exe`. Let the 15-minute activation token expire, then start from the Steam library and [check the log](docs/en/TROUBLESHOOTING.md#in-game-problems).

## Optimizations

| Area | Main changes |
|---|---|
| Construction and investment | Index queues and calculate investment priorities in parallel in single-player, then commit in the original order |
| Trade and population | Reuse treaty and cost lookups and batch migration and employment updates |
| War and multiplayer | Reduce repeated route, supply and formation work and speed up sync checks and joins |
| Scheduling and rendering | Split long jobs and reduce idle refreshes while keeping map, battle and interface details visible |
| Memory and saves | On systems with up to 17 GiB of physical memory, stream textures and free save buffers in stages without changing graphics settings |

See the [architecture guide](docs/en/ARCHITECTURE.md#21-the-original-27-feature-bits) for the **27 features** in the default mask and their activation conditions.

## Development

[Contributing](docs/en/CONTRIBUTING.md) · [Architecture](docs/en/ARCHITECTURE.md) · [Engine notes and RVAs](docs/en/ENGINE_RE_NOTES.md) · [Roadmap](docs/en/ROADMAP_SPECS.md) · [Benchmarking](docs/en/BENCHMARKING.md)

### Native mod development

Start with the [C API](src/framework/include/v3mf.h) or the [C++20 wrapper](src/framework/include/v3mf.hpp). The [plugin guide](src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md) covers manifests, dependencies and loading options in Chinese.

| Goal | Example |
| --- | --- |
| Run a callback every frame and register a console command | [Hello Tick (C)](src/framework/examples/01_hello_tick_c/hello_tick.c) |
| Ship a plugin with a Paradox mod and provide a service to other plugins | [Mod Companion (C++)](src/framework/examples/02_mod_with_dll_cpp/) |

**Plugin development.** [Clone the repository and build an example](src/framework/README.md#从仓库使用公共插件接口). Headers, templates and guides are maintained in the repository. There is no separate developer download.

Scheduling and allocation work draws on [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris). Runtime hooks use [MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4).

## License

Run `Play.exe --licenses` to read the project and third-party licenses without starting the game.

[MIT + No Capture 1.1](LICENSE) is a source-available license with additional use restrictions. V3ModFramework uses the [MIT license](src/framework/LICENSE). MinHook retains its [BSD-2-Clause license](third_party/minhook/LICENSE.txt).
