<div align="center">

# V3 Performance

[简体中文](README.md) | **English**

**A native runtime performance patch for Victoria 3 1.15.3 on Steam (Windows x64)**

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

[Benchmarks](#benchmarks) · [Installation](#installation) · [Troubleshooting](#troubleshooting) · [Optimizations](#optimizations) · [Changelog](docs/en/CHANGELOG.md) · [Development](#development)

</div>

V3 Performance uses MinHook to optimize thread scheduling, rendering at Speed 5 and simulation work at runtime. It targets late-game slowdowns, especially weekly construction updates in large modded campaigns.

In five saves, Speed 5 ran **40%–180% faster** and used **21%–46% fewer CPU cycles**. In *Cold War Project*, the slowest weekly update took **15.91 seconds**, down from **109.96 seconds**.

## Benchmarks

These are **v0.4.1** results on the same machine with DX11 and default settings. Each run measured 120 game days after a month of warm-up. Both builds used the same autosave schedule per save, every six months for the first three rows and monthly for the last two.

Values show **base → patched**. The lightweight save is a Great Britain campaign. The 1878 *Victorian Century* save came from a multiplayer campaign and was benchmarked in single-player.

<!-- benchmarks:start -->

| Save and mods | Elapsed (s) | Speedup | Game days/s | Weekly update day avg. (s) | Weekly update day peak (s) | CPU cycle change |
|---|---:|---:|---:|---:|---:|---:|
| **1894 · Lightweight save**<br>*Naval Treaty Expanded* + *Iron & Steam: Naval Overhaul* | `26.78 → 17.75` | **1.51×** | `4.48 → 6.76` | `0.483 → 0.362` | `0.568 → 0.438` | **-21.1%** |
| **1902 · Multi-front war**<br>*Naval Treaty Expanded* + *Iron & Steam: Naval Overhaul* | `34.26 → 22.85` | **1.50×** | `3.50 → 5.25` | `0.598 → 0.441` | `0.653 → 0.494` | **-26.2%** |
| **1920 · Late game with a major mod**<br>*工业与财富 / Industry & Wealth v3.0 DEV* | `50.99 → 36.45` | **1.40×** | `2.35 → 3.29` | `1.070 → 0.825` | `1.405 → 0.995` | **-20.7%** |
| **1878 · Multiplayer save**<br>*Victorian Century* | `258.41 → 115.45` | **2.24×** | `0.46 → 1.04` | `4.912 → 2.148` | `6.928 → 3.463` | **-45.6%** |
| **2009 · Modern-day scenario**<br>*Cold War Project v0.3.1* | `297.05 → 105.92` | **2.80×** | `0.40 → 1.13` | `14.102 → 3.869` | `109.960 → 15.911` | **-33.1%** |

<!-- benchmarks:end -->

All five simulation checks matched. The 1894 and 2009 saves also matched after normalizing save metadata. See [results and long-run limitations](docs/en/RESULTS.md) and [how to reproduce the tests](docs/en/BENCHMARKING.md).

## Design principles

- **Preserve gameplay rules.** Keep AI decisions, economic calculations and random events governed by the original rules.
- **Keep saves compatible in both directions.** With the same game version and mods, existing saves should load with the patch and saves made with it should load after removal.
- **Avoid a substantial loss of visual quality.** Small differences are acceptable if the map, battles and interface remain legible. Idle Speed 5 reduces the refresh rate until you interact or pause.

The patch runs in memory and leaves existing game files and saves intact. If the game build fails validation, `Play.exe` reports the problem and exits. If a core hook fails validation at runtime, the patch rolls back that batch of optimizations.

## Installation

1. Confirm that you have **Victoria 3 1.15.3 on Steam for Windows x64**.
2. Download `V3Performance-*-win64-v3-1.15.3.zip` from [Releases](https://github.com/NoFires/victoria3-performance-improvement/releases). Check the archive against the same release’s `SHA256SUMS.txt`.
3. The standard archive contains six files. Extract `version.dll` and the entire `V3Performance` folder directly into `Victoria 3\binaries\`. Avoid an extra folder level. If another plugin owns `version.dll`, do not overwrite it.
4. Keep Steam running and open `V3Performance\Play.exe`. If the Paradox launcher appears, choose your playset and start the game within 15 minutes.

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

**Optional plugin.** If you already have a trusted host that loads `plugins\V3PerformanceLoader.dll` early and keeps it loaded until the game exits, see [plugin deployment from source](docs/en/CONTRIBUTING.md). Install only one entry and keep the third-party `version.dll` in place.

**Confirm activation.** Find the current session by `timestamp_utc` in `V3Performance\v3perf_error.log`. Look for `stage=runtime` and `reason=session_active` in the same entry. For the optional plugin, also check for `bootstrap=plugin_entry` in that entry.

| Action | How |
|---|---|
| Launch through Steam | In `v0.4.3`, opening `Play.exe` without arguments has the same effect as `Play.exe --steam`. It writes a one-time 15-minute token and requests launch via `steam://rungameid/529340`. |
| Skip the launcher | `Play.exe --direct` and `Play.exe --quick` start `victoria3.exe` with the existing mod configuration. Append game arguments as in `Play.exe --direct -continuelastsave`. |
| Pass arguments | Arguments without a mode flag go to `launcher\dowser.exe`. Use `--launcher` or `--dowser` to select it explicitly. The fixed Steam link takes no arguments. With `--steam` and extra arguments, choose direct launch with those arguments or cancel. |
| Temporarily disable | Close the game and launcher. Check that Steam launch options omit `Play.exe` and the game does not inherit `V3PERF_ACTIVE=1`. Wait more than 15 minutes after the last `Play.exe` run for any pending token to expire. Launch from the Steam library and check for a new `session_active` record. The `launcher_platform=steam` field alone cannot confirm deactivation. |
| Uninstall | Exit the game and back up any logs you need. For the standard package, remove only the patch’s `version.dll` and `V3Performance` folder. For the optional plugin, follow the [source deployment instructions](docs/en/CONTRIBUTING.md) and use `./deploy.ps1 -Plugin -Uninstall` with the matching build. Leave the third-party `version.dll` in place. |

## Troubleshooting

Open `V3Performance\v3perf_error.log` or, if the game folder is unwritable, `%TEMP%\v3perf_error.log`. Find `reason` for the affected session.

| Symptom | First check |
|---|---|
| Game executable missing | Check that `victoria3.exe` sits one directory above `Play.exe`. |
| Size or hash mismatch | Confirm the Steam build is 1.15.3. |
| DLL missing or blocked, including `0xc0e90002` | Verify the archive and check Windows Security’s protection history. |
| No game or launcher after a Steam request | `ok_steam_uri` only confirms Windows accepted the request. Check that the game is not already starting before trying `Play.exe --direct`. Use `Play.exe --launcher` to start the Paradox launcher directly. |
| Hook failure | Check for competing overlays or other injected modules. |

See the [full troubleshooting guide](docs/en/TROUBLESHOOTING.md). To [report a problem](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md), include the time, steps to reproduce and a redacted log excerpt. Mention if no log was created.

## FAQ

**Will Speed 5 make the interface less responsive?**

After the first four game days, idle single-player Speed 5 normally renders every 50 ms, up to 150 ms during heavy ticks. Static interface data refreshes once per game day. Input, opening a panel, pausing or returning to speeds 1–4 restores normal refresh behavior.

| Variable | What it controls | Range | Default |
|---|---|---|---|
| `V3PERF_PACE_MS` | Base render interval | 0–100 ms | 50 ms |
| `V3PERF_PACE_MAX_MS` | Heavy-tick limit | 50–250 ms | 150 ms |
| `V3PERF_GUI_TICKS` | Static UI refresh interval | 1–8 ticks | 4 ticks |

**What about mods and multiplayer?**

Tests include Industry & Wealth, Victorian Century and Cold War Project. Mods that change the executable may fail validation. We recommend the same `v0.4.3` package, game version and mod load order for the host and all clients. Existing single-player restrictions still apply. In an [earlier VC 1878 multiplayer test](docs/RESULTS.md#双机进房与首周推进), sync check 264 found differences in seven categories including Pops, even though military formation records matched at that point. Desyncs remain possible.

**Why is memory use similar?**

DX11 driver allocations, terrain and loading buffers still account for much of the memory footprint. Tests showed roughly 0.1%–2.0% lower memory use with the existing models and texture budget.

## Optimizations

There is one `v0.4.3` release package. Run `Play.exe` as usual. The [original mask](native/scheduling/features.hpp) still selects **27 features**. Three additional optimizations activate automatically according to your role.

- **Ship queues.** Single-player games, hosts and clients deduplicate entries per traversal and reuse ship statistics within each refresh.
- **Military formations.** Single-player games, hosts and clients sort pending regions after parallel tasks finish.
- **Join state rebuild.** Only the host reuses lookup work for combat unit modifiers when rebuilding local state as a player joins.

The release keeps summary counters. It excludes M3A ZIP and transfer experiments, raw formation samples and experimental timing probes. See the [architecture guide](docs/en/ARCHITECTURE.md) for activation conditions.

| Area | What changes |
|---|---|
| Construction queue and weekly updates | Add O(1) queue-count indices, foreign-investment bucketing, tooltip-free fast paths (`queue_eval_fast`) and finer construction parallelism (`construction_grain`) to cut heavy late-game weekly peaks (such as *Cold War Project* `109.96 s → 15.91 s`) without changing build order or results. |
| Rendering and scheduling | Pace idle Speed-5 frames (`smart_pace`, `adaptive_pace`), skip redundant idle UI tree walks (`gui_update_skip`), avoid redundant lock yields and short-label allocations (`yield_fast_skip`, `release_short_label`), calibrate waits (`wait`), suggest available physical cores to Windows (`V3Scheduler.dll`), and tune mimalloc decommit delays (`V3Memory.dll`). |
| Economy, trade and markets | Reuse read-only trade-treaty and goods-cost queries within state trade scopes (`state_trades_fast`), inline unchanged market delta work with zero heap allocations (`market_delta_fast`), and refine pricing and market parallelism (`pricing_grain`, `market_grain`). |
| Population and politics | Batch economic migration commits with zero-copy lookups (`migration_commit_fast`, `migration_direct_lookup`, `copy_slots`), maintain O(1) pop-set removal indices (`pop_set_fast`), parallelize movement evaluation with deterministic merge order (`cnpm_fast`), and streamline pop qualification updates (`pop_qual_fast`). |
| AI, pathfinding and diplomacy | Reuse A* generation markers, passability and supply-route caches (`astar_fast`, `supply_astar_fast`), remove temporary diplomacy allocations (`diplomacy_fast`), use exact SSE2 integer square roots (`fast_isqrt`), and refine modifier parallelism (`modifiers`). |
| Map, interface and saves | Defer out-of-view and fog diorama syncs without dropping models (`map_diorama_opt`), short-circuit unchanged map markers (`marker_diff_fast`), cache read-only military panel queries (`military_gui_cache`), and pre-reserve compressed save buffers (`compact_save`). |

- **Launch preflight and read-only diagnostics (`v0.4.2`):** `Play.exe` verifies all five DLLs (including Smart App Control checks) and offers direct-launch fallback on failure, while built-in `mp_gui_diag` records weekly breakdowns, stall peaks and GUI/multiplayer errors to `v3perf_error.log` without changing gameplay or counting toward the 27 feature bits.

## Development

### Single-player AI benchmark

On an unmodded 1836 save, the two CPU optimizations together improved simulation speed by **6.89%** over the upstream build (median of four paired 120-day runs at speed 5).

- **Country and naval AI look up actions that are due.** Action periods repeat every 600 scheduling steps, so each ordered action list needs just one table. The game still selects variable periods from current conditions. Naval AI reads only the two action types it uses.
- **Regional AI filters objectives before scoring.** Each day the CPU groups countries by rank and records their regions in two sets of bitmaps. One includes all local countries, the other excludes confirmed subjects. If every lower-ranked country in a region is a subject, the AI can skip the checks for subjugation and protection while still considering friendship. The game evaluates and scores the remaining options in their original order.

Build with `./build.ps1 -AiSchedule` and add `--ai-schedule region-cpu` to the custom-save benchmark. [Run the benchmark](docs/en/BENCHMARKING.md#experimental-single-player-ai-filter) · [See all eight runs](docs/RESULTS.md#单机-ai-动作与地区目标实验)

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
