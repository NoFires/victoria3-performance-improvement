# Engine Performance Optimization

This patch cuts weekly stalls by speeding up construction, investment, trade and population calculations.

## How it works

The patch helps the engine share work across CPU cores and avoid repeating calculations while keeping the original simulation rules.

- **Parallel processing.** The engine breaks long construction queues and market updates across states into smaller jobs. Cores that finish early can pick up more work.
- **Memory reuse and caching.** During a trade update, the engine reuses treaty and goods cost lookups and avoids copying entire tables of goods when simulating trades.
- **Markets and pops.** The engine reuses earlier calculations for goods that haven't changed, processes migration in batches and speeds up employment updates.
- **Weekly updates.** An index lets the engine look up project counts without scanning entire construction queues. Multiple cores calculate investment priorities in parallel, then the game processes the results in the original order.
- **Rendering at Speed 5.** While you're idle, the game draws fewer frames and skips redundant interface updates, leaving more CPU time for the simulation.
- **Low-memory & anti-OOM optimizations.** On PCs with 17 GB RAM or less, low-memory mode turns on automatically without modifying your saved graphics config or reducing visual detail. It enables runtime texture streaming with upload pacing (`-51.6%` zoom burst time), frees compressed save chunks as they are written, trims unused shader reflection data, maps font files read-only, and deduplicates immutable rendering resources—keeping the 16 GB laptop autosave peak at `14.95 GiB`.
- **War response & smooth zooming.** Speeds up formation pathfinding, naval AI prep and supply pathfinding to cut mobilization stalls, boosts marker short-circuit hits `722×`, wakes hidden diorama entities immediately on zoom-in, and smooths Speed-5 frame-rate transitions.
- **Multiplayer & diagnostics.** Reduces sync-check waiting, speeds up public-network join transfers, and fixes a multicore desync plus a chunk-boundary early desync. Release logs now include hardware/env details, sync status and 32-entry desync diffs for easier reporting.

## How much faster is the game?

**Five saves, 120 days each at Speed 5.** In single-player, v0.5.0 reached **1.43× to 4.97×** the unpatched speed. Each line shows elapsed time on the same PC, before and after installing the patch.

- **1894** · Great Britain — 26.78 → 17.22 s (**1.55×**)
- **1902** · Multi-front war — 34.26 → 21.70 s (**1.58×**)
- **1920** · [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) — 50.99 → 35.60 s (**1.43×**)
- **1878** · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) — 258.41 → 100.43 s (**2.57×**)
- **2009** · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) — 297.05 → 59.78 s (**4.97×**)

The 1894 and 1902 saves both used [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). The 1878 save came from a multiplayer campaign and was replayed in single-player.

**How long does a weekly update take?** In the 2009 save, days with a weekly update took **1.76 seconds on average, down from 14.10**. The slowest took 2.60 seconds, down from 109.96.

**Multiplayer.** Both computers ran the same 1878 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) save with v0.5.0.

- **Intel Core i7-12700H (laptop)**　**2.85×** its unpatched speed
- **AMD Ryzen 7 9700X (desktop)**　**1.96×** its unpatched speed

The unpatched average covers an earlier run of 50.25 game days. The patched average covers about 20 minutes.

**16 GB laptop test (v0.5.4).** In a 60-day run on the 1878 VC save (with autosave, pure defaults, graphics config untouched), steady Private Bytes reached `14.0 GiB` (`-1.20 GiB` vs v0.5.1), autosave peak hit `14.95 GiB` (`-1.92 GiB` vs v0.5.1, inside 16 GB RAM), and page faults fell `22.8%` after the direct-launch allocator fix.

**Other single-player tests.** In a 60-day run on the 1878 save, v0.5.0 cut the time from 2 minutes 37 seconds to 51 seconds (**3.06×**). In an unmodded 1836 campaign, eight years took 314.30 seconds with v0.4.3, down from 458.64 (**1.46×**).

Results vary with your hardware, save and mods. [See the full benchmarks and test conditions](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/RESULTS.md)

## How to install

1. Open the [latest release](https://github.com/NoFires/victoria3-performance-improvement/releases/latest). Under **Assets**, download the ZIP starting with **V3Performance-** and `SHA256SUMS.txt`. Verify the ZIP's SHA-256 and skip both `Source code` archives.
2. Close the game and launcher. In your Steam Library, right-click Victoria 3, choose Manage → Browse local files and open `binaries`.
3. **Already have version.dll or an older patch?** Check the [installation and upgrade guide](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.en.md#installation) before replacing or renaming anything. For a clean install, extract `version.dll` and the entire `V3Performance` folder into `binaries`.
4. Keep Steam running and start the game through `binaries\V3Performance\Play.exe` each time you play—or **close Steam completely first** and run `V3Performance\Setup_Steam_Launch.cmd` (`设置Steam一键启动.cmd` for Chinese) to configure or restore Steam launch options in one click (backs up `localconfig.vdf.v3perf.bak`).
5. **Turn on VSync in the game's graphics settings** to avoid screen tearing.
6. **Auto-update notice (ON by default):** `Play.exe` silently checks GitHub for updates in the background (zero networking in game DLLs, offline launches never block) and atomically swaps files after exit. Opt out by adding `--no-update` before `--` in Steam launch options, or setting `auto_update=off` in `V3Performance\update_config.txt`. **All multiplayer players must stay on the same version.**
7. **Maintenance cadence:** With `v0.5.4` complete, recent optimization ideas are mostly exhausted, so updates will be less frequent—focusing mainly on maintenance, major game-version adaptation and community bug fixes.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [Check activation and troubleshoot](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/TROUBLESHOOTING.md) · [Report an issue](https://github.com/NoFires/victoria3-performance-improvement/issues)

## Before you play

**Seeing screen tearing?** Turn on **VSync** in the game's graphics settings. Leaving VSync off can easily cause tearing when frame rates ramp back up during Speed 5 and mouse interactions.

**Why does the frame rate drop when I leave Speed 5 running?** The patch gives the simulation more CPU time while you're idle. Move the mouse, click or pause to restore the normal refresh rate.

**Can multiplayer still go out of sync?** Yes. Pure vanilla 1.15.3 hit a `MilitaryFormations` desync on game day 7 (`~25 s`). Version 0.5.4 tightens worker-pool and multicore boundaries and stayed in sync for **3,323 ticks (~831 in-game days / 22.6 min)** before a pre-existing desync occurred. Keep everyone on the same patch, game version, mods and load order. When reporting multiplayer issues, attach both host and client `V3Performance\v3perf_error.log`, the `oos/` folder and `updater.log` (if updater-related).

**How do I uninstall it?** Close the game, launcher and Steam. If you used the one-click Steam setup script, run its uninstall option first to restore launch options, then remove only the nine files from the ZIP. If you renamed a third-party DLL, follow the guide to restore it. Unsubscribing leaves the patch installed.

## Compatibility and download

**Keep playing your current save in single-player or multiplayer**, with the same rules and visual detail.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Victoria 3 1.15.3 · Steam · 64-bit Windows
**Manual installation required. Subscribing alone won't activate the patch.**
