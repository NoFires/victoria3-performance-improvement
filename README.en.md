<div align="center">

# V3 Performance

[简体中文](README.md) | **English**

**A native runtime performance patch for Victoria 3 1.15.3 on Steam (Windows x64)**

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

[Benchmarks](#benchmarks) · [Installation](#installation) · [Troubleshooting](#troubleshooting) · [Optimizations](#optimizations) · [Changelog](docs/en/CHANGELOG.md) · [Development](#development)

</div>

V3 Performance uses MinHook to optimize thread scheduling, Speed-5 rendering, multiplayer checksums and simulation work at runtime for **both single-player and multiplayer**. It targets late-game slowdowns, especially weekly construction updates in large modded campaigns.

Across five 120-day single-player saves, Speed 5 ran **`1.43×–2.80×`** faster (**`-23%–46%`** CPU cycles; *[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* weekly peak **`109.96 → 15.91 s` / `6.91×`**), `v0.4.3` unmodded 8-year ran **`1.46×`** (`458.64 → 314.30 s`), and `v0.5.0` *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* 1878 SP 60-day reached **`3.06×`** (`156.53 → 51.17 s`). In a 20-minute heterogeneous MP test, the laptop client reached **`2.85×`** (**`1.54×`** vs `v0.4.4`, `check6` **`4.32×`**) and the desktop host reached **`1.96×`** (**`1.40×`** vs `v0.4.4`, `check6` **`3.30×`**), while `infra_sync_fix` eliminated the vanilla `0xdde080` race and extended zero-desync ticks **`3.2×`** to **`3,323/3,323` (`19.4` min)**.

## Benchmarks

### v0.5.0 Single-player and multiplayer benchmarks

| Scenario / side | Baseline → `v0.5.0` | Speedup | Checks / sync notes |
|---|---:|---:|---|
| **1878 · SP 60-day** (*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*, with Wave 3) | `156.53 → 51.17 s` (`1.173 d/s`) | **3.06×** (`7.4%` faster than `v0.4.2` `55.26 s`) | `11,158/11,158` zero-diff shadow; byte-identical 265 MB save |
| **1878 · MP client** (14C/20T laptop, 20 min, `951.75 d`) | `0.253 → 0.7205 d/s` | **2.85×** (**`+53.6% / 1.54×`** vs `v0.4.4` `0.469 d/s`) | `check6` `589.4 → 136.4 ms` (**`4.32×`**); zero-desync `1,038 → 3,323/3,323` ticks (**`3.2×`** / `19.4 min`) |
| **1878 · MP host** (8C/16T desktop, 20 min, `1,452.50 d`) | `0.579 → 1.1328 d/s` | **1.96×** (**`+40.2% / 1.40×`** vs `v0.4.4` `0.808 d/s`) | `check6` `223.6 → 67.8 ms` (**`3.30×`**); `oos=0` through `1500.5 s` (`oos=1/1534.8s` after client `tick=3324`) |

`infra_sync_fix` eliminates the vanilla `1.15.3` `0xdde080` multiplayer race causing `4:Counters` (`travel_connection`) desyncs; a separate late `[0:RANDOM_COUNT]` divergence appeared at `tick=3324` (`1881.1.10`, `21.6` min) and remains under investigation. See [full results](docs/RESULTS.md#v050-联机与单机实测) and [English summary](docs/en/RESULTS.md).

### Five 120-day saves

Same Windows x64 machine, DX11, default settings, 120 game days after a one-month warm-up (half-year autosaves for the first three rows, monthly for the last two). **Rows `1894`, `1902`, and `1920` are Release `v0.5.0` against the unchanged baselines; rows `1878` and `2009` retain their original same-baseline `v0.4.1` pairs** due to cross-day environment drift, pending same-branch/same-version retests.

Values show **base → patched**. The lightweight save is a Great Britain campaign. The 1878 *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* save came from a multiplayer campaign and was benchmarked in single-player.

<!-- benchmarks:start -->

| Save and mods | Elapsed (s) | Speedup | Game days/s | Weekly update day avg. (s) | Weekly update day peak (s) | CPU cycle change |
|---|---:|---:|---:|---:|---:|---:|
| **1894 · Lightweight save**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `26.78 → 17.22` | **1.55×** | `4.48 → 6.97` | `0.483 → 0.350` | `0.568 → 0.437` | **-23.6%** |
| **1902 · Multi-front war**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `34.26 → 21.70` | **1.58×** | `3.50 → 5.53` | `0.598 → 0.418` | `0.653 → 0.467` | **-29.9%** |
| **1920 · Late game with a major mod**<br>*[工业与财富 / Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)* | `50.99 → 35.60` | **1.43×** | `2.35 → 3.37` | `1.070 → 0.790` | `1.405 → 0.962` | **-22.9%** |
| **1878 · Multiplayer save**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* | `258.41 → 115.45` | **2.24×** | `0.46 → 1.04` | `4.912 → 2.148` | `6.928 → 3.463` | **-45.6%** |
| **2009 · Modern-day scenario**<br>*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* | `297.05 → 105.92` | **2.80×** | `0.40 → 1.13` | `14.102 → 3.869` | `109.960 → 15.911` | **-33.1%** |

<!-- benchmarks:end -->

All five simulation checks matched. The 1894 and 2009 saves also matched after normalizing save metadata. See [results and long-run limitations](docs/en/RESULTS.md) and [how to reproduce the tests](docs/en/BENCHMARKING.md).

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

1. Get the standard ZIP (for example, `V3Performance-v0.5.0-win64-v3-1.15.3.zip`) and `SHA256SUMS.txt` from the [same release](https://github.com/NoFires/victoria3-performance-improvement/releases). [Verify the ZIP](docs/en/TROUBLESHOOTING.md#verify-the-download-and-installation).
2. Extract the ZIP outside the game folder. Copy `version.dll` and the entire `V3Performance` folder into `binaries`. Cancel if prompted to merge folders or replace files.
3. Check the layout below and skip to [launch and verification](#launch-and-verification). The archive contains six files. The game already supplies `victoria3.exe`.

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll
└── V3Performance\
    ├── Play.exe
    ├── V3Performance.dll
    ├── V3Scheduler.dll
    ├── V3TaskQueue.dll
    └── V3Memory.dll
```

### Chain forwarding

If `binaries\` already holds a trusted third-party `version.dll` that tolerates renaming and delayed initialization, **no second archive or installer is needed**. Close the game and back up the original file and settings outside the game folder:

1. **Simplest setup (recommended):** Rename the existing third-party `version.dll` in `binaries\` to **`version_orig.dll`**, then extract the single standard ZIP (copying this package's `version.dll` and `V3Performance\` folder). No installer or extra configuration is required (source deployments can also use `./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll`).
2. **Custom filename:** If you prefer another name (or `version_orig.dll` is already taken), write one line containing the renamed `.dll` filename (for example, `my_loader.dll`) into `binaries\V3Performance\chain_dll.txt` (UTF-8; blank lines and `#` comments are ignored; path separators, `..`, project DLL names, and `steam_api64.dll` are rejected).
3. **Direct launches, updates, and plugin option:** Even when launching vanilla directly from Steam without `Play.exe`—or on a future game update day—our `version.dll` continues forwarding the renamed partner DLL (`V3Performance.dll` still enforces `1.15.3` strictly and refuses to activate incompatible optimizations). If your loader natively supports a `plugins\` folder, you can still build `-Plugin` from source (`plugins\V3PerformanceLoader.dll`).

### Plugin

Check that your host can load `plugins\V3PerformanceLoader.dll` early in `victoria3.exe` and keep it loaded until exit. Follow the [plugin deployment guide](docs/en/CONTRIBUTING.md#optional-plugin-entry-for-an-existing-third-party-versiondll), deploy with `-Plugin`, then enable the plugin according to your host's instructions. Keep both `dist` and `dist-plugin` from that build for removal. The standard ZIP does not include the plugin.

### Launch and verification

Keep Steam open and run **`binaries\V3Performance\Play.exe`**. If the Paradox launcher appears, choose your playset and start the game within 15 minutes.

Find this launch by `timestamp_utc` in `V3Performance\v3perf_error.log`. Every mode requires **`stage=runtime` and `reason=session_active` in one record**. For the plugin, check that record for `bootstrap=plugin_entry`. When chain forwarding is configured, find a second record with the same `pid` and `stage=version_chain` (`reason=chain_ready`, or `reason=chain_loaded_no_overrides` if the partner exports none of the 17 APIs). Check the original component's behavior in the game as well.

- **Launch options.** In v0.4.3, opening `Play.exe` launches through Steam by default, like `Play.exe --steam`. Use `--launcher` or `--dowser` to open the Paradox launcher. Arguments without a mode also go there. The Steam link accepts no arguments. With extra arguments after `--steam`, choose direct launch with those arguments or cancel.
- **Skip the launcher.** `Play.exe --direct` or `--quick` uses your existing mod configuration. For example, run `Play.exe --direct -continuelastsave`. Check the active playset and DLC before loading a save.
- **Temporarily disable optimizations.** Close the game and launcher. Ensure Steam launch options omit `Play.exe` and the game does not inherit `V3PERF_ACTIVE=1`. Wait more than 15 minutes after the last `Play.exe` run, launch from the Steam library and check for the absence of a new `session_active` record. The `launcher_platform=steam` field alone is inconclusive. If `version_orig.dll` or `V3Performance\chain_dll.txt` is present, the proxy still loads and forwards the partner DLL.

### Upgrading and uninstalling

Close the game and launcher and back up any logs you need. **Remove the old installation before upgrading or switching.** For a source build, uninstall before rebuilding.

| Installed version | Removal |
|---|---|
| Standard | Match the original archive and remove only the six project files shown above. If chaining, remove `chain_dll.txt` (if created) and rename `version_orig.dll` (or your custom filename) back to `version.dll`. For scripted deployments use the [matching build](docs/en/CONTRIBUTING.md), which restores the partner DLL automatically. |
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

See the [full troubleshooting guide](docs/en/TROUBLESHOOTING.md). To [report a problem](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md), include the time, steps to reproduce and a redacted log excerpt. Mention if no log was created.

## FAQ

**Will Speed 5 make the interface less responsive?**

After the first four game days, idle single-player Speed 5 normally renders every 50 ms, up to 150 ms during heavy ticks. Static interface data refreshes once per game day. Input, opening a panel, pausing or returning to speeds 1–4 restores normal refresh behavior. In `v0.5.0`, idle Speed-5 multiplayer adds wall-clock `50 ms` (20 Hz) render and UI-walk pacing (`V3PERF_MP_PACE_MS`, `0` disables or `[25, 100]` ms) without touching network polling, waking in `<1 ms` on input or command changes.

| Variable | What it controls | Range | Default |
|---|---|---|---|
| `V3PERF_PACE_MS` | Base render interval | 0–100 ms | 50 ms |
| `V3PERF_PACE_MAX_MS` | Heavy-tick limit | 50–250 ms | 150 ms |
| `V3PERF_GUI_TICKS` | Static UI refresh interval | 1–8 ticks | 4 ticks |

**What about mods and multiplayer?**

Tests include [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737), [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272), [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030), [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). Mods that change the executable may fail validation. Both **single-player and multiplayer** are supported; we recommend the same `v0.5.0` package, game version and mod load order for the host and all clients. Fifteen deterministic and local rendering optimizations now run for `role <= 2` (single-player, client, and host), while `migration_direct_lookup` remains single-player only. In the `v0.5.0` 20-minute heterogeneous VC 1878 MP run, the client sustained **`0.7205 d/s`** (`0.253 → 0.7205`, **`2.85×`** vs baseline, **`+53.6% / 1.54×`** vs `v0.4.4` `0.469 d/s`, `check6` **`589.4 → 136.4 ms` / `4.32×`**) over `951.75` days, and the host sustained **`1.1328 d/s`** (`0.579 → 1.1328`, **`1.96×`** vs baseline, **`+40.2% / 1.40×`** vs `v0.4.4` `0.808 d/s`, `check6` **`223.6 → 67.8 ms` / `3.30×`**; `oos=0` through `1500.5 s` before `oos=1/1534.8s` after client `tick=3324`) over `1,452.50` days; `infra_sync_fix` eliminated the vanilla `4:Counters` (`travel_connection`) desync and lifted the zero-desync streak **`3.2×`** to **`3,323/3,323` ticks (`831` days / `19.4` min)**, with a separate late `[0:RANDOM_COUNT]` divergence at `tick=3324` (`1881.1.10`, `21.6` min) remaining under investigation. See [results](docs/en/RESULTS.md).

**Why is memory use similar?**

DX11 driver allocations, terrain and loading buffers still account for much of the memory footprint. Tests showed roughly 0.1%–2.0% lower memory use with the existing models and texture budget.

## Optimizations

There is one `v0.5.0` release package with built-in chain forwarding. Run `Play.exe` as usual. The [original mask](native/scheduling/features.hpp) still selects **27 features**, alongside automatic role-based optimizations:

- **Lock-free OOS checksum acceleration (`oos_checksum_fast`).** Hooks `0x3e4b180` (skips the global RWLock with inline 2B Fletcher-16) and `0x3de69f0` (`<= 8 B` unrolled path plus `4096 B` chunked folding preserving `0xffff`) as zero-frame leaf functions, cutting client `check6_ms` from `589.4 ms` to **`136.4 ms`** (`4.32×`) and host from `223.6 ms` to **`67.8 ms`** (`3.30×`) while also speeding up binary saves.
- **Wave 3 autonomous investment parallelism (`invest_priority_fast`).** Hooks `0x166b2d0` (with `queue_eval_fast`, deferred under `wall_profile`) to precompute `64–512`-state countries in parallel and commit PRNG-bearing state serially in original order, cutting single-player VC 1878 60-day runtime from `55.26 s` to **`51.17 s`** (**`3.06×`** vs vanilla).
- **Multiplayer-safe idle GUI and render pacing.** Applies `50 ms` (20 Hz) wall-clock render and UI-walk pacing on idle Speed-5 `mp_role == 1 || 2` with `<1 ms` wake on input, focus, or command changes (without touching network polling or lockstep).
- **Zero-copy `UpdateStateTrades` (`0xda4650`) snapshots.** Uses 32B stack snapshots and RAII restoration on `simulate_flag == 1` (`84%` hit rate) to avoid heap `GoodsMap` deep copies, and removes unused Release `emutls` and diagnostic lock overhead from hot paths.
- **Vanilla `0xdde080` multiplayer race fix (`infra_sync_fix`).** Switches `CTickTask_UpdateStateInfrastructure` to deterministic serial bit `2` in multiplayer only (zero slowdown, single-player unchanged) to eliminate asymmetric-core `4:Counters` (`travel_connection`) desyncs.
- **Hybrid-core and laptop pacing.** Disables Win11 EcoQoS throttling, retains parked cores during topology discovery, appends a recommended `-taskthreads` automatically on hybrid P+E CPUs without altering pure Steam launches or homogeneous CPUs, and yields periodically inside the frame-limiter spin site (`0x0682060`).
- **Stateless economy and employment fast paths** (bit-exact, enabled with `market_delta_fast` / `pop_qual_fast` for `role <= 2`): `goods_price_fast` (`0x148b030`, `0x148b170`, `0x148a380`, `0x148a570`) and `employment_commit_fast` (`jobs` `0xa39bd0`, `support` `0xe79b80`, `dependents` `0xe709e0`, portable SSE2 `erase_id` `0x95b640`).
- **Ship queues.** Single-player games, hosts and clients deduplicate entries per traversal and reuse ship statistics within each refresh.
- **Military formations.** Single-player games, hosts and clients sort pending regions after parallel tasks finish.
- **Join state rebuild.** Only the host reuses lookup work for combat unit modifiers when rebuilding local state as a player joins.

The release keeps summary counters. It excludes M3A ZIP and transfer experiments, raw formation samples and experimental timing probes. See the [architecture guide](docs/en/ARCHITECTURE.md) for activation conditions.

| Area | What changes |
|---|---|
| Construction queue and weekly updates | Add O(1) queue-count indices, foreign-investment bucketing, tooltip-free fast paths (`queue_eval_fast`) and finer construction parallelism (`construction_grain`) to cut heavy late-game weekly peaks (such as *[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* `109.96 s → 15.91 s`) without changing build order or results. |
| Rendering and scheduling | Pace idle Speed-5 frames (`smart_pace`, `adaptive_pace`), skip redundant idle UI tree walks (`gui_update_skip`), avoid redundant lock yields and short-label allocations (`yield_fast_skip`, `release_short_label`), calibrate waits (`wait`), suggest available physical cores to Windows (`V3Scheduler.dll`), and tune mimalloc decommit delays (`V3Memory.dll`). |
| Economy, trade and markets | Reuse read-only trade-treaty and goods-cost queries within state trade scopes (`state_trades_fast`), inline unchanged market delta work with zero heap allocations (`market_delta_fast`), and refine pricing and market parallelism (`pricing_grain`, `market_grain`). |
| Population and politics | Batch economic migration commits with zero-copy lookups (`migration_commit_fast`, `migration_direct_lookup`, `copy_slots`), maintain O(1) pop-set removal indices (`pop_set_fast`), parallelize movement evaluation with deterministic merge order (`cnpm_fast`), and streamline pop qualification updates (`pop_qual_fast`). |
| AI, pathfinding and diplomacy | Reuse A* generation markers, passability and supply-route caches (`astar_fast`, `supply_astar_fast`), remove temporary diplomacy allocations (`diplomacy_fast`), use exact SSE2 integer square roots (`fast_isqrt`), and refine modifier parallelism (`modifiers`). |
| Map, interface and saves | Defer out-of-view and fog diorama syncs without dropping models (`map_diorama_opt`), short-circuit unchanged map markers (`marker_diff_fast`), cache read-only military panel queries (`military_gui_cache`), and pre-reserve compressed save buffers (`compact_save`). |

- **Launch preflight and read-only diagnostics (`v0.4.2`):** `Play.exe` verifies all five DLLs (including Smart App Control checks) and offers direct-launch fallback on failure, while built-in `mp_gui_diag` records weekly breakdowns, stall peaks and GUI/multiplayer errors to `v3perf_error.log` without changing gameplay or counting toward the 27 feature bits.

## Development

English guides cover the main workflows. The Chinese references hold the full experiment history and ongoing engineering notes. Use the language link at the top of each guide to switch.

[Contributing](docs/en/CONTRIBUTING.md) · [Architecture](docs/en/ARCHITECTURE.md) · [Engine notes and RVAs](docs/en/ENGINE_RE_NOTES.md) · [Roadmap](docs/en/ROADMAP_SPECS.md) · [Benchmarking](docs/en/BENCHMARKING.md)

### Project layout

- [native/](native/) contains engine optimizations and C++ tests. Run [build.ps1](build.ps1) and [deploy.ps1](deploy.ps1) from the repository root.
- [scripts/](scripts/) contains benchmark, comparison and diagnostic tools. [tests/](tests/) holds Python tests and the PowerShell deployment test.
- [docs/](docs/) contains Chinese guides and experiment reports, with English guides in [docs/en/](docs/en/). Keep private saves, raw logs and local settings in the Git-ignored `.local/` directory.

### Build and test

Use Windows x64, MSYS2 UCRT64 with GCC 13+, PowerShell and Python 3.11+. For a fresh production build and offline tests, run these commands from the repository root.

```powershell
python -m pip install psutil
./build.ps1
python -B -m unittest
python -B -m unittest tests.bootstrap
```

Both profiling and production builds write to `dist`. Read the [upgrade instructions](docs/en/CONTRIBUTING.md#build-and-deploy) before rebuilding an installed copy. [Benchmark saves](docs/save/README.md) use Git LFS and are optional for developers. The offline population kernel is experimental and excluded from runtime performance results.

Scheduling and allocation work draws on [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris). Runtime hooks use [MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4).

## License

Run `Play.exe --licenses` to read the project and third-party licenses without starting the game.

[MIT + No Capture 1.1](LICENSE) is a source-available license with additional use restrictions. MinHook retains its [BSD-2-Clause license](third_party/minhook/LICENSE.txt).
