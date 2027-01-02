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

Starting with `v0.5.5`, one installation of **V3 Performance** enables both engine optimizations and the native mod framework. The performance improvements work without any plugins.

- **Performance patch.** Speeds up construction, investment, trade, population and mobilization calculations, reduces late-game weekly stalls and lowers peak memory use on 16 GB systems. Supports single-player and multiplayer.
- **Native mod framework.** The built-in [V3ModFramework](src/framework/README.md) loads compatible DLL plugins through a shared entry point in dependency order. Mod authors can use C or C++ to register commands, schedule work on the main thread and share services across plugins.

> [!IMPORTANT]
> **Installing and upgrading to v0.6.0**
> - **Upgrades.** Standard `v0.5.4–v0.5.7` installations can update automatically: after swapping in the new `Play.exe`, the next launch downloads and fills in all 20 files automatically and cleans up retired DLLs (and safely continues offline if unreachable). Manual overwrites of `v0.1.0–v0.5.3` automatically clean up retired files once the package is complete.
> - **Third-party native plugins.** Review approvals in the [plugin manager](src/framework/tools/v3mf_manager.py) before the first launch and after upgrades. By default the host looks in `binaries\V3Performance\plugins\` and the legacy `binaries\V3ModFramework\plugins\` folder. To scan enabled mods’ `native\` folders too, set `scan_enabled_mods=1` under `[discovery]` in `framework.ini`. Only load plugins you trust.
> - **Automatic updates.** The standard `Play.exe` checks in the background by default and installs updates after the game exits. Source-built plugin installations skip standard ZIP updates. **All multiplayer participants should use matching patch and plugin versions.**
> - **Anti-tearing reminder:** Enable **VSync** in Victoria 3 graphics settings to avoid screen tearing when frame rates ramp back up during Speed-5 interactions.
> - **Bilingual Steam one-click setup:** Includes `Setup_Steam_Launch.cmd` and `设置Steam一键启动.cmd` to configure or restore Steam launch options with automatic backup.

Starting in `v0.6.0`, the five built-in performance plugins ship with the player package (**20 files**) and use the same public plugin interfaces as third-party plugins. `V3PERF_MOD_FRAMEWORK=0` or `enabled=0` under `[general]` in `framework.ini` disables third-party native plugins only. [Toggle individual built-in plugins](docs/en/TROUBLESHOOTING.md#built-in-and-third-party-plugin-settings) under `[plugins]`; diagnostics are opt-in. Built-in plugins and ordinary Workshop mods alone keep the vanilla menu and vanilla checksum (`c055`) with the mod settings menu hidden. The historical benchmarks below refer to the versions shown.

**Read the [installation guide](#installation) before copying files.** Keep any existing `version.dll` in `binaries` until you identify it. Launch the game with `V3Performance\Play.exe` (or configure Steam directly via the setup script).

## Benchmarks

### v0.5.0 Single-player and multiplayer benchmarks

At **Speed 5 in single-player**, five 120-day runs reached **1.43×–4.97×** the unpatched speed and used **22.9%–61.2%** fewer CPU cycles. In the 2009 save, days with a weekly update took **1.76 seconds on average, down from 14.10**. [Compare all five saves](#five-120-day-saves).

These tests used the same 1878 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) save. Multiplayer averages cover 50.25 game days in the earlier unpatched run and about 20 minutes per machine with `v0.5.0`, including time after divergence. Over the common 830.5 days before the first counter difference, the client averaged **0.7139 days/s** and the host **1.0421 days/s**. The `check6` timings compare the three-day sync check with `v0.4.4`.

| Scenario and measurement window | Unpatched → `v0.5.0` | vs. unpatched | vs. earlier patch | Save and sync checks |
|---|---:|---:|---|---|
| **Single-player** · 60 days<br>Speed 5 with Wave 3 | 156.53 → 51.17 s<br>0.383 → 1.173 days/s | **3.06×** | `v0.4.2` took 55.26 s<br>**7.4%** less time | All 11,158 shadow checks matched. The 265 MB save matched byte for byte after excluding 66 naval tooltip tokens. |
| **Laptop client** · 14C/20T<br>951.75 days in 1,321.00 s | 0.253 → 0.7205 days/s | **2.85×** | `v0.4.4` ran at 0.469 days/s<br>**1.54×** (+53.6%) | `check6` fell from 589.4 to 136.4 ms (**4.32×**). Consecutive ticks in sync rose from 1,038 to 3,323 (**3.2×**, 19.4 minutes). |
| **Desktop host** · 8C/16T<br>1,452.50 days in 1,282.26 s | 0.579 → 1.1328 days/s | **1.96×** | `v0.4.4` ran at 0.808 days/s<br>**1.40×** (+40.2%) | `check6` fell from 223.6 to 67.8 ms (**3.30×**). The host logged no desyncs through 1,500.5 s and its first desync at 1,534.8 s. |

The previous `4:Counters` desync did not recur. Both machines stayed in sync for 3,323 ticks (about 831 game days). A `RANDOM_COUNT` desync occurred at tick 3,324. [See timings, save checks and sync results](docs/en/RESULTS.md#v050-single-player-and-multiplayer-highlights).

### Five 120-day saves

All five runs used the same PC, DX11, Speed 5 and default settings. Each measured 120 days after a one-month warm-up, with autosaves every six months for the first three rows and monthly for the last two. Values show **unpatched → `v0.5.0`**.

The 1894 save is a Great Britain campaign. The 1878 multiplayer save was replayed in single-player.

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

### v0.4.3 Speed 5 benchmarks

| Save and mods | Elapsed (s) | Speedup | Game days/s | Weekly update day avg. (s) | Weekly update day peak (s) | CPU cycle change |
|---|---:|---:|---:|---:|---:|---:|
| **1836 · Unmodded**<br>8 years | `458.64 → 314.30` | **1.46×** | `6.37 → 9.29` | `0.286 → 0.227` | `0.818 → 0.718` | — |
| **1878 · Multiplayer save**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*, 270 days in single-player | `418.52 → 261.36` | **1.60×** | `0.65 → 1.03` | `3.594 → 2.277` | `5.217 → 3.722` | — |

## Design principles

- **Preserve gameplay rules.** Keep AI decisions, economic calculations and random events governed by the original rules.
- **Keep saves compatible in both directions.** With the same game version and mods, existing saves should load with the patch and saves made with it should load after removal.
- **Avoid a substantial loss of visual quality.** Small differences are acceptable if the map, battles and interface remain legible. Idle Speed 5 reduces the refresh rate until you interact or pause.

The patch runs in memory and leaves existing game files and saves intact. If the game build fails validation, `Play.exe` reports the problem and exits. If a core hook fails validation at runtime, the patch rolls back that batch of optimizations.

## Installation

For **Victoria 3 1.15.3 on Steam, Windows x64**. Close the game and Paradox launcher. In the Steam library, right-click Victoria 3, select **Manage → Browse local files**, then open the `binaries` folder containing `victoria3.exe`.

> [!IMPORTANT]
> **Check the folder first. Never overwrite an existing `version.dll`.** If you see `V3Performance`, `plugins\V3PerformanceLoader.dll` or `version_orig.dll`, start with [upgrading and uninstalling](#upgrading-and-uninstalling). Leave unfamiliar files in place until you know which package installed them.

### Choose one installation

**The Releases page provides a single standard ZIP with built-in chain forwarding.** The plugin build is built from source. Use one entry at a time. All paths below start in `binaries`.

| What you have | Choose | What happens to `version.dll` |
|---|---|---|
| A first installation with no `version.dll` | [Standard package](#standard-package) from Releases | Adds the project's `version.dll` |
| A trusted `version.dll` that can be renamed and loaded later, with no suitable plugin host | [Standard package (built-in chain forwarding)](#chain-forwarding) from the same release ZIP | Rename the original to `version_orig.dll` (or write a custom single-line `.dll` filename in `V3Performance\chain_dll.txt`) before copying |
| A trusted `version.dll` and a tool that supports loading a specific plugin at game startup | [Plugin](#plugin) built from source | Keeps the original name and location |

The filename alone tells you nothing about plugin support. Check the component's documentation. If it needs its original name and you have no compatible host, leave your setup intact.

### Standard package

1. Open the [latest release](https://github.com/NoFires/victoria3-performance-improvement/releases/latest). Under **Assets**, download the ZIP starting with `V3Performance-` and the matching `SHA256SUMS.txt`. Skip both `Source code` archives. [Verify the ZIP](docs/en/TROUBLESHOOTING.md#verify-the-download-and-installation).
2. Extract the ZIP outside the game folder. Copy `version.dll` and the entire `V3Performance` folder into `binaries`. Cancel if prompted to merge folders or replace files.
3. **Standard `v0.6.0` package (20 files).** Each built-in plugin has its own DLL and `plugin.json`. The game already supplies `victoria3.exe`. Check the files below against the archive, then go to [launch and verification](#launch-and-verification).

The standard `version.dll` or optional `plugins\V3PerformanceLoader.dll` entry starts the shared runtime `V3TaskQueue.dll`. It verifies the game build and starts `V3ModFramework.dll`, which loads enabled plugins through the public plugin interfaces.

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

If `binaries\` already holds a trusted third-party `version.dll` that tolerates renaming and delayed initialization, **no second archive or installer is needed**. Close the game and back up the original file and settings outside the game folder:

1. **Simplest setup (recommended):** Rename the existing third-party `version.dll` in `binaries\` to **`version_orig.dll`**, then extract the single standard ZIP (copying this package's `version.dll` and `V3Performance\` folder). No installer or extra configuration is required (source deployments can also use `./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll`).
2. **Custom filename**  Keep the renamed loader in `binaries\`. Write its filename, such as `my_loader.dll`, on one line in `binaries\V3Performance\chain_dll.txt` using UTF-8. Select one trusted DLL. Do not enter a path or put a legacy loader in `plugins\`. Update the entry if you rename the file again. Names containing `..`, project DLL names and `steam_api64.dll` are reserved.
3. **Direct launch and forwarding.** When you start the game directly from Steam, `version.dll` still forwards calls to the renamed partner DLL. Optimizations require a supported game build. Loaders that support a plugin entry can also use the source-built option below.

### Plugin

Check that your host can load `plugins\V3PerformanceLoader.dll` early in `victoria3.exe` and keep it loaded until exit. Follow the [plugin deployment guide](docs/en/CONTRIBUTING.md#optional-plugin-entry-for-an-existing-third-party-versiondll), deploy with `-Plugin`, then enable the plugin according to your host's instructions. Keep both `dist` and `dist-plugin` from that build for removal. The standard ZIP does not include the plugin. Update from source to preserve your third-party loader.

### Launch and verification

Keep Steam open and run **`binaries\V3Performance\Play.exe`**. If the Paradox launcher appears, choose your playset and start the game within 15 minutes.

- **One-click Steam launch setup (recommended).** **Close Steam completely first** (the script refuses to write while `steam.exe` is running), then run `V3Performance\Setup_Steam_Launch.cmd` (or `设置Steam一键启动.cmd` for Chinese). It backs up `localconfig.vdf.v3perf.bak`, preserves existing launch options and `%command%` wrappers, and supports one-click uninstall/restore. You can also set Steam launch options manually to `"<game-path>\binaries\V3Performance\Play.exe" --steam-wrap -- %command%`.
- **Standard package auto-update (on by default).** `Play.exe` checks the official GitHub releases and verifies the ZIP and its files against `SHA256SUMS.txt`. After the game exits, the updater backs up files to `.update_backup\` and replaces only that version’s allowlisted files, preserving forwarding settings, update preferences and your plugins. It rolls back on failure and logs the outcome in `V3Performance\updater.log`.
  - **Opt out:** Add `--no-update` (or `-no-update`) **before `--`** in Steam launch options (e.g. `"...Play.exe" --no-update --steam-wrap -- %command%`), set `V3PERF_NO_UPDATE=1`, or put `auto_update=off` in `V3Performance\update_config.txt`. **Keep all multiplayer players on the same version.**
- **Anti-tearing.** Enable **VSync** in Victoria 3 graphics settings to prevent screen tearing during Speed-5 transitions.

Find this launch by `timestamp_utc` in `V3Performance\v3perf_error.log`. Every mode requires **`stage=runtime` and `reason=session_active` in one record**. For the plugin, check that record for `bootstrap=plugin_entry`. When chain forwarding is configured, find a second record with the same `pid` and `stage=version_chain` (`reason=chain_ready`, or `reason=chain_loaded_no_overrides` if the partner exports none of the 17 APIs). Check the original component's behavior in the game as well.

- **Launch options.** In v0.4.3, opening `Play.exe` launches through Steam by default, like `Play.exe --steam`. Use `--launcher` or `--dowser` to open the Paradox launcher. Arguments without a mode also go there. The Steam link accepts no arguments. With extra arguments after `--steam`, choose direct launch with those arguments or cancel.
- **Skip the launcher.** `Play.exe --direct` or `--quick` uses your existing mod configuration. For example, run `Play.exe --direct -continuelastsave`. Check the active playset and DLC before loading a save.
- **Temporarily disable optimizations.** Close the game and launcher. Ensure Steam launch options omit `Play.exe` and the game does not inherit `V3PERF_ACTIVE=1`. Wait more than 15 minutes after the last `Play.exe` run, launch from the Steam library and check for the absence of a new `session_active` record. The `launcher_platform=steam` field alone is inconclusive. If `version_orig.dll` or `V3Performance\chain_dll.txt` is present, the proxy still loads and forwards the partner DLL.

### Upgrading and uninstalling

Exit the game and launcher. Back up the old package, logs, settings and user data outside the game folder. Before switching entry types, remove the previous entry as described below. For a source upgrade using the same entry, save the matching old build and pass its folder to `-UpgradeFrom`.

**Upgrading to `v0.6.0`.** The standard player ZIP is named `V3Performance-<tag>-win64-v3-1.15.3.zip` (without the `-runtime` suffix; `-v3-1.15.3` marks the target game version, and no separate trampoline archive is needed). The auto-updater is not locked to one game version, so future releases can still update automatically after the game itself updates.

- **Automatic upgrade from `v0.5.4–v0.5.7`.** Existing updaters swap in the new `Play.exe` directly. On the next launch, `Play.exe` waits up to 5 seconds to download and fill in any missing built-in plugins and menu files (falling back to background download on timeout or offline without blocking launch, then applying on exit).
- **Manual overwrite of `v0.1.0–v0.5.3`.** Once all required files are present, `Play.exe` automatically removes the retired `V3Performance.dll`, `V3Memory.dll`, `V3Scheduler.dll` and `MinHook-LICENSE.txt` offline (leaving legacy files untouched while the layout is incomplete).
- **Directory transition and plugin approvals.** When a future release moves to `V3ModFramework\`, the updater handles compatibility forwarding automatically with prompts in your system language. Valid third-party `trust\` approvals renew automatically when the migrated DLL SHA-256 matches with no quarantine markers (changed or quarantined plugins still need re-approval in the manager, and the original `trust\` folder is backed up).

If you need to inspect or migrate a legacy standalone framework receipt manually:

1. Compare the old installation with its archive and checksums and move only verified package files out of the game folder. Preserve settings, approvals, third-party plugins, root logs (`v3perf_error.log`, `v3mf.log`, `updater.log`), reserved `logs\`/`cache\` extension subdirectories and backups in both `V3Performance\` and `V3ModFramework\`. If a legacy standalone/chained framework receipt or `v3mod_framework.dll` chain entry is still present, stop manual copying and run `scripts/v3_migrate.py` (or `v3mf_manager.py migrate`) from a full checkout so two hosts are never loaded.
2. Copy all 20 files from a single release into the [standard layout](#standard-package). Stop if an existing file has unknown ownership. Keep the originals until startup and settings are verified. If the upgrade fails, remove only the files added in this step and restore the backup.

| Installed version | Removal |
|---|---|
| Standard | Match the original archive and remove only files shipped with that version. Keep existing settings, plugins and user data. If you used the Steam launch script, close Steam and run its uninstall option first (or remove `--steam-wrap -- %command%` manually). If chaining, back up and move `chain_dll.txt` out of the game directory (if created) and rename `version_orig.dll` (or your custom filename) back to `version.dll`. For scripted deployments use the [matching build](docs/en/CONTRIBUTING.md), which restores the partner DLL automatically. |
| Plugin | Follow the [plugin instructions](docs/en/CONTRIBUTING.md#optional-plugin-entry-for-an-existing-third-party-versiondll) with `-Plugin -Uninstall` from the original build. Keep the third-party `version.dll` and other plugins. |

If only logs remain in `V3Performance`, move them elsewhere and move the empty folder out before installing the standard package or plugin. Investigate any unfamiliar files first.

## Troubleshooting

Open `V3Performance\v3perf_error.log` or, if the game folder is unwritable, `%TEMP%\v3perf_error.log`. Find `reason` for the affected session.

| Symptom | First check |
|---|---|
| Game executable missing | Check that `victoria3.exe` sits one directory above `Play.exe`. |
| Size or hash mismatch | Confirm the Steam build is 1.15.3. |
| DLL missing or blocked, including `0xc0e90002` | Verify the archive and check Windows Security’s protection history. |
| No game or launcher after a Steam request | `ok_steam_uri` only confirms Windows accepted the request. Check that the game is not already starting before trying `Play.exe --direct`. Use `Play.exe --launcher` to start the Paradox launcher directly. |
| `chain_config_invalid` or `partner_*` when chaining | Check `V3Performance\chain_dll.txt` (UTF-8, single safe `.dll` filename, no paths or reserved names) and verify the target DLL exists and loads. Chain failures do not block `V3Performance`. |
| Hook failure | Check for competing overlays or other injected modules. |

See the [full troubleshooting guide](docs/en/TROUBLESHOOTING.md). To [report a problem](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md), include the time, steps to reproduce and a redacted log excerpt (**for multiplayer, attach both host and client `V3Performance\v3perf_error.log`; for OOS, include `Documents\Paradox Interactive\Victoria 3\oos\`; for updater issues, include `V3Performance\updater.log`**). Release logs now record `ram_total_mb`, `ram_avail_mb`, `low_mem_mode`, `cpu_logical`, `cmd_taskthreads`, `env_overrides` (26 keys), `[diag_sync]`, 32-entry `oos_diff`, `[diag_mp_modules]`, `[diag_net_opt]` and up to 8 `discon` records. Mention if no log was created.

## FAQ

**Will Speed 5 make the interface less responsive?**

After the first four game days, idle single-player Speed 5 normally renders every 50 ms, up to 150 ms during heavy ticks. Input, opening a panel, pausing or returning to speeds 1–4 restores normal refresh behavior. In `v0.5.0`, idle Speed-5 multiplayer adds wall-clock `50 ms` (20 Hz) render and UI-walk pacing (`V3PERF_MP_PACE_MS`, `0` disables or `[25, 100]` ms) without touching network polling, waking in `<1 ms` on input or command changes. Starting in `v0.5.7`, tooltips always trigger full widget refreshes, and even with no tooltip open, `gui_update_skip` only skips repeat walks within the same quiescent simulation tick (cross-tick throttling stays in frame pacing). Setting `V3PERF_GUI_TICKS=0` disables UI-walk skipping completely.

| Variable | What it controls | Range | Default |
|---|---|---|---|
| `V3PERF_PACE_MS` | Base render interval | 0–100 ms | 50 ms |
| `V3PERF_PACE_MAX_MS` | Heavy-tick limit | 50–250 ms | 150 ms |
| `V3PERF_GUI_TICKS` | Idle same-tick UI-walk skip switch (`0` disables) | 0–8 | 4 |

**What about mods and multiplayer?**

- **Mods.** Tests include [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737), [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272), [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030), [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). Mods that change the executable may fail validation.
- **Multiplayer.** Match game, patch, native plugin and mod versions and load order on every machine. `v0.6.0` passed a 581-day (83 weekly ticks) two-PC Speed 5 multiplayer smoke test with zero OOS on the pure built-in layout (see [v0.6.0 results](docs/en/RESULTS.md#v060-framework-unification-and-live-acceptance)). `migration_direct_lookup`, `trade_grain` and `ai_lpt` remain single-player only. `pool_rebalance` defaults to off. The [earlier modded two-PC results](docs/en/RESULTS.md#v054-verification-and-multiplayer-control) cover `v0.5.4`.

**Why is memory use similar?**

DX11 driver allocations, terrain and loading buffers still account for much of the memory footprint. Tests with the original texture budget showed roughly 0.1%–2.0% lower memory use. On the 16 GB test laptop, low-memory mode enabled texture streaming automatically; steady-state Private Bytes fell by 2.70 GiB over the 60-day test, with graphics settings unchanged on disk. `v0.5.3` adds shader reflection slimming, read-only font mapping, SHA-256 texture deduplication and unified `(10, 100)` decommit delays; see [v0.5.3 highlights](docs/en/CHANGELOG.md#v053--2026-12-30) and [desktop re-tests](docs/en/RESULTS.md#v053-tier-1-memory-and-stability).

## Optimizations

**Changes in `v0.6.0`** ([changelog](docs/en/CHANGELOG.md#v060--2027-01-02) · [verification](docs/en/RESULTS.md#v060-framework-unification-and-live-acceptance))

- **Unified native mod host and five built-in performance plugins (20 files).** `V3ModFramework.dll` is now the sole host, retiring standalone `V3Performance.dll`, `V3Memory.dll` and `V3Scheduler.dll` in favor of five built-in plugins sharing the public plugin interfaces; also ships `invest_stage2_fast` small-batch inline execution (`-14.5%` cumulative `0x167fca0` time).
- **Public plugin services and on-demand Mod Settings.** Exposes all 9 public service families, capability/trust enforcement and fault isolation. Pure built-in installs keep the vanilla UI and vanilla checksum (`c055`), while adding any third-party native plugin enables the bilingual Mod Settings panel in both the main menu and the in-game Esc menu.
- **Seamless upgrades and live verification.** Standard `v0.5.4–v0.5.7` installs auto-upgrade with 5-second prelaunch self-repair and automatic retired-DLL cleanup; the updater is no longer version-locked; outer-quoted `"-userdir=..."` parsing is fixed. Verified at `7.50×` on the 1894 120-day save (no regression vs pre-migration `main`), bit-identical bidirectional save loads, live Win32 mouse/keyboard GUI checks, and a 581-day (83 weekly ticks) two-PC zero-OOS multiplayer run.

**Changes in `v0.5.7`** ([changelog](docs/en/CHANGELOG.md#v057--2027-01-01))

- **Root-cause fix for expired timed-modifier crashes.** Refactored UI walk skipping so tooltips, tick changes and active commands always trigger full refreshes; `V3PERF_GUI_TICKS=0` now disables UI walk skipping completely.
- **Faster startup/loading and lower memory peaks.** Adds safe missing-file lookup caching (~23 s faster first-tick startup on 1902/1920, `-16.1%` end-to-end on VC 1878), fixed-address on-demand GUI animation state storage, pressure-gated idle worker memory reclamation, lazy skipping of debug-only 3D meshes and repetitive non-critical mod log deduplication.
- **Late-game simulation, saves and plugin diagnostics.** Optimizes state trade, autonomous investment, AI travel-time estimates, post-command refreshes, population transfer/merge paths and save token lookups, while aligning plugin manager discovery with the host and adding offline diagnostics. Live VC 1878 verification passed 1.73M runtime checks with `0` mismatches and matched the unpatched save.

**Changes in `v0.5.6`** ([changelog](docs/en/CHANGELOG.md#v056--2027-01-01))

- While a tooltip is open, single-player and multiplayer now refresh all widgets and clear the cache used to skip that work. This reduces the risk of retaining a reference to an expired timed modifier. [Crash #30](https://github.com/NoFires/victoria3-performance-improvement/issues/30) still needs a retest on the reporter’s save.
- Single-player investment estimates copy less goods data when orders are supplied and no breakdown is needed. Multiplayer follows the previous path.

**Changes in `v0.5.5`** ([changelog](docs/en/CHANGELOG.md#v055--2027-01-01) · [pre-merge single-player comparison](docs/en/RESULTS.md#v055-pre-merge-single-player-comparison))

- Pathfinding validates routes and supply port connections before writing results. Naval battle models use native refreshes on invalid visibility data. The cause of the [RA wartime crash in #27](https://github.com/NoFires/victoria3-performance-improvement/issues/27) remains unconfirmed.
- State trade reuses temporary buffers in serial and parallel stages. Employment updates narrow the search by building and profession. AI actions are selected in batches. Following [the Freight report in #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26), investment evaluation falls back to the game if another plugin changes a relevant price function entry point after initialization.
- The PR #28 author ran the VC 1878 save once per configuration for 60 game days before the merge. Relative to `71e116f`, elapsed time fell from 55.470 s to 54.409 s and page faults rose from 140,451 to 163,532. A single run cannot establish repeatable gains.

**Changes in `v0.5.4`** ([changelog](docs/en/CHANGELOG.md#v054--2026-12-30) · [test results and conditions](docs/en/RESULTS.md))

- **Auto-updater and bilingual Steam launch scripts (9 files).** `Play.exe` checks GitHub Releases silently in the background (native WinHTTP, allowlisted hosts, `BCrypt` SHA-256, 9-file atomic swap on exit with rollback, zero DLL networking; opt out via `--no-update` / `V3PERF_NO_UPDATE=1` / `update_config.txt`). Adds `Setup_Steam_Launch.cmd`, `设置Steam一键启动.cmd` and `setup_steam_launch.ps1`.
- **Stage B smoothness, zoom streaming and war response.** `tex_upload_pace` (`0x3c89120` token bucket, default `24 MiB/16 ms`) cuts zoom-burst upload time by **`-51.6%` (`326.54 → 158.07 ms`) / count `-65.9%`**; `marker_diff` hits rise **`722×`** (`119 → 85,937`); `military_cache` expands to 7 `0x2315890` bindings; adds `formation_astar_fast` and `navy_ai_prep_fast` (`0` shadow mismatches) plus missing `supply_astar_fast` callers; smooth EWMA frame ramp and single-player `QS_ALLINPUT` wake.
- **Physical 16 GB laptop verification and direct-launch `mimalloc` fix.** Auto Clean Release on VC 1878 60d achieved **`14,377.7 MiB`** steady `Private Bytes` (`-1.20 GiB` vs `v0.5.1`, `~-3.90 GiB` vs `v0.5.0`), **`15,305.4 MiB`** autosave peak (`-1.92 GiB` vs `v0.5.1`, inside 16 GB RAM), and `pf_60d` **`359,704`** (`-22.8%` after the direct-launch fix).
- **Multiplayer sync tightening, public-net transfer and Release Debug logs.** Pure vanilla `1.15.3` desynced on day 7 (`25 s`, `MilitaryFormations`); `pool_rebalance` now defaults OFF (`V3PERF_POOL_REBALANCE=1` SP opt-in) and `trade_grain`/`ai_lpt` are SP-only, restoring **`3,323` ticks (`830.75` days)** in sync. Release `join_transfer` enables `16 ms` early polling and `5 → 1 ms` sleeps (`V3PERF_MP_NET_OPT=0` disables). Release `v3perf_error.log` adds host/client environment fields, `[diag_sync]`, 32-entry `oos_diff`, `[diag_mp_modules]`, `[diag_net_opt]` and 8-entry `discon`.

**Changes in `v0.5.3`** ([test results and conditions](docs/en/RESULTS.md#v053-tier-1-memory-and-stability))

- Adds shader reflection slimming (SP+MP), read-only font file mapping (low-memory, non-`-debug_mode`), SHA-256 immutable DX11 texture deduplication, a load-time null guard and redundant atomic halving in investment evaluation, with no loss of quality or gameplay rules.
- Unifies `MIMALLOC_DECOMMIT_DELAY=10` and `MIMALLOC_SEGMENT_DECOMMIT_DELAY=100` across standard and low-memory modes (eliminating `(10, 0)` segment-boundary soft-fault thrashing), alongside six robustness fixes.

**Changes in `v0.5.2`** ([test results and conditions](docs/en/RESULTS.md#v052-memory-tests))

- Low-memory mode reduces temporary storage for single-player saves and map borders. When memory allows, city rendering can briefly reuse one idle segment. This mode is automatic on systems with up to 17 GiB of RAM.
- Pathfinding, construction scoring, population updates and migration sorting use less temporary memory. Multiplayer keeps the v0.5.1 infrastructure fix.

There is one `v0.6.0` release package with the unified native mod framework, five built-in performance plugins, settings menu assets and chain forwarding (20 files). Run `Play.exe` as usual. The [original mask](src/performance/scheduling/features.hpp) still selects **27 features**, alongside automatic role-based optimizations:

- **Lock-free OOS checksum acceleration (`oos_checksum_fast`).** Hooks `0x3e4b180` (skips the global RWLock with inline 2B Fletcher-16) and `0x3de69f0` (`<= 8 B` unrolled path plus `4096 B` chunked folding preserving `0xffff`) as zero-frame leaf functions, cutting client `check6_ms` compared with `v0.4.4` from `589.4 ms` to **`136.4 ms`** (`4.32×`) and host from `223.6 ms` to **`67.8 ms`** (`3.30×`) while also speeding up binary saves.
- **Wave 3 autonomous investment parallelism (`invest_priority_fast`).** Hooks `0x166b2d0` (with `queue_eval_fast`, deferred under `wall_profile`, now single-player only in source) to precompute `64–512`-state countries in parallel and commit PRNG-bearing state serially in original order, cutting single-player VC 1878 60-day runtime from `55.26 s` in `v0.4.2` to **`51.17 s`** (**`3.06×`** vs vanilla).
- **Multiplayer-safe idle GUI and render pacing.** Applies `50 ms` (20 Hz) wall-clock render and UI-walk pacing on idle Speed-5 `mp_role == 1 || 2` with `<1 ms` wake on input, focus, or command changes (without touching network polling or lockstep).
- **Zero-copy `UpdateStateTrades` (`0xda4650`) snapshots.** Uses 32B stack snapshots and RAII restoration on `simulate_flag == 1` (`84%` hit rate) to avoid heap `GoodsMap` deep copies, and removes unused Release `emutls` and diagnostic lock overhead from hot paths.
- **Multiplayer infrastructure updates (`infra_sync_fix`).** Switches `CTickTask_UpdateStateInfrastructure` (`0xdde080`) to serial execution (flag `2`) in multiplayer to avoid concurrent writes to travel connections. Single-player keeps its original path. The `4:Counters` (`travel_connection`) desync did not recur in the two-player test.
- **Hybrid-core and laptop pacing.** Disables Win11 EcoQoS throttling, retains parked cores during topology discovery, appends a recommended `-taskthreads` automatically on hybrid P+E CPUs without altering pure Steam launches or homogeneous CPUs, and yields periodically inside the frame-limiter spin site (`0x0682060`).
- **Stateless economy and employment fast paths** (bit-exact, enabled with `market_delta_fast` / `pop_qual_fast` for `role <= 2`): `goods_price_fast` (`0x148b030`, `0x148b170`, `0x148a380`, `0x148a570`) and `employment_commit_fast` (`jobs` `0xa39bd0`, `support` `0xe79b80`, `dependents` `0xe709e0`, portable SSE2 `erase_id` `0x95b640`).
- **Ship queues.** Single-player games, hosts and clients deduplicate entries per traversal and reuse ship statistics within each refresh.
- **Military formations.** Single-player games, hosts and clients sort pending regions after parallel tasks finish.
- **Join state rebuild.** Only the host reuses lookup work for combat unit modifiers when rebuilding local state as a player joins.

The release keeps summary counters. It excludes M3A ZIP and transfer experiments, raw formation samples and experimental timing probes. See the [architecture guide](docs/en/ARCHITECTURE.md) for activation conditions.

Current release builds enable investment goods preparation (`eval_goods`) by default in single-player. It reduces copying only for estimates with supplied orders and no breakdown. The game handles order generation and multiplayer calculations as usual.

| Area | What changes |
|---|---|
| Construction queue and weekly updates | Use queue counts, foreign-investment buckets and cached validation results (`queue_eval_fast`) alongside finer construction parallelism (`construction_grain`). The full patch reduced the slowest weekly update day in *[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* from `109.96 s` to `2.60 s`. |
| Rendering and scheduling | Pace idle Speed-5 frames (`smart_pace`, `adaptive_pace`), skip redundant idle UI tree walks (`gui_update_skip`), avoid redundant lock yields and short-label allocations (`yield_fast_skip`, `release_short_label`), calibrate waits (`wait`), suggest available physical cores to Windows (`v3_scheduler`), and tune mimalloc decommit delays (`v3_memory`). |
| Economy, trade and markets | Reuse read-only trade-treaty and goods-cost queries within state trade scopes (`state_trades_fast`), inline unchanged market delta work with zero heap allocations (`market_delta_fast`), and refine pricing and market parallelism (`pricing_grain`, `market_grain`). |
| Population and politics | Batch economic migration commits with zero-copy lookups (`migration_commit_fast`, `migration_direct_lookup`, `copy_slots`), index pop sets for removal (`pop_set_fast`), parallelize movement evaluation with deterministic merge order (`cnpm_fast`), and streamline pop qualification updates (`pop_qual_fast`). |
| AI, pathfinding and diplomacy | Reuse A* generation markers, passability and supply-route caches (`astar_fast`, `supply_astar_fast`), remove temporary diplomacy allocations (`diplomacy_fast`), use exact SSE2 integer square roots (`fast_isqrt`), and refine modifier parallelism (`modifiers`). |
| Map, interface and saves | Defer out-of-view and fog diorama syncs without dropping models (`map_diorama_opt`), short-circuit unchanged map markers (`marker_diff_fast`), cache read-only military panel queries (`military_gui_cache`), and pre-reserve compressed save buffers (`compact_save`). |

- **Launch preflight and read-only diagnostics (`v0.4.2`+):** `Play.exe` verifies the entry point, core runtime and enabled module DLLs before launch (the original five core DLLs in `v0.4.2`–`v0.5.7`, or `V3TaskQueue.dll`, `V3ModFramework.dll` and enabled built-in plugin manifests starting in `v0.6.0`, including Smart App Control checks) and offers direct-launch fallback on failure, while built-in `mp_gui_diag` records weekly breakdowns, stall peaks and GUI/multiplayer errors to `v3perf_error.log` without changing gameplay or counting toward the 27 feature bits.

## Development

English guides cover the main workflows. The Chinese references hold the full experiment history and ongoing engineering notes. Use the language link at the top of each guide to switch.

[Contributing](docs/en/CONTRIBUTING.md) · [Architecture](docs/en/ARCHITECTURE.md) · [Engine notes and RVAs](docs/en/ENGINE_RE_NOTES.md) · [Roadmap](docs/en/ROADMAP_SPECS.md) · [Benchmarking](docs/en/BENCHMARKING.md)

### Native mod development

Start with the [C API](src/framework/include/v3mf.h) or the [C++20 wrapper](src/framework/include/v3mf.hpp). The [plugin guide](src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md) covers manifests, dependencies and loading options in Chinese.

| Goal | Example |
| --- | --- |
| Run a callback every frame and register a console command | [Hello Tick (C)](src/framework/examples/01_hello_tick_c/hello_tick.c) |
| Ship a plugin with a Paradox mod and provide a service to other plugins | [Mod Companion (C++)](src/framework/examples/02_mod_with_dll_cpp/) |

For issues with plugin discovery or initialization, start with the [framework host](src/framework/src/host_core.c).

### Project layout

| Component | Source |
| --- | --- |
| Engine optimizations | [src/performance/](src/performance/) groups simulation, memory and scheduling code by feature. Start with [engine.cpp](src/performance/engine.cpp) and [task initialization](src/performance/scheduling/tasks.cpp) |
| Native mod host, public plugin interfaces and examples | [src/framework/](src/framework/README.md) |
| `version.dll` entry point and third-party loader forwarding | [src/bootstrap/](src/bootstrap/) |
| `Play.exe`, updater and Steam launch scripts | [src/launcher/](src/launcher/) |
| Shared build IDs, logging and launch settings | [src/shared/](src/shared/) |

**Plugin development.** [Clone the repository and build an example](src/framework/README.md#从仓库使用公共插件接口). Headers, templates and guides are maintained in the repository. There is no separate developer download.

Run [build.ps1](build.ps1) and [deploy.ps1](deploy.ps1) from the repository root. [scripts/](scripts/) contains benchmark, comparison and diagnostic tools. [tests/](tests/) covers integration and script tests. Native unit tests live with their components. See the [contribution guide](docs/en/CONTRIBUTING.md#project-layout) for the full layout.

[docs/](docs/) contains Chinese guides and experiment reports, with English guides in [docs/en/](docs/en/). Keep private saves, raw logs and local settings in the Git-ignored `.local/` directory.

### Build and test

Use Windows x64, MSYS2 UCRT64 with GCC 13+, PowerShell and Python 3.11+. For a fresh production build and offline tests, run these commands from the repository root.

```powershell
python -m pip install psutil
./build.ps1
python -B -m unittest
python -B -m unittest tests.bootstrap
```

Both profiling and production builds write to `dist`. Save the matching `dist` or `dist-plugin` folder before rebuilding an installed copy. Use `./deploy.ps1 -GameDir $gameDir -UpgradeFrom $oldDist` to keep the same entry type. Add `-Plugin` for the optional plugin entry. [Benchmark saves](docs/save/README.md) use Git LFS and are optional for developers. The offline population kernel is experimental and excluded from runtime performance results.

Scheduling and allocation work draws on [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris). Runtime hooks use [MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4).

## License

Run `Play.exe --licenses` to read the project and third-party licenses without starting the game.

[MIT + No Capture 1.1](LICENSE) is a source-available license with additional use restrictions. V3ModFramework uses the [MIT license](src/framework/LICENSE). MinHook retains its [BSD-2-Clause license](third_party/minhook/LICENSE.txt).
