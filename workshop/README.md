# Engine Performance Optimization

This patch cuts weekly stalls by speeding up construction, investment, trade and population calculations.

## How it works

The patch helps the engine share work across CPU cores and avoid repeating calculations while keeping the original simulation rules.

- **Parallel processing.** The engine breaks long construction queues and market updates across states into smaller jobs. Cores that finish early can pick up more work.
- **Memory reuse & Project Alice-style SoA.** During trade and employment updates, thread-local pools and flat CSR SoA indices eliminate millions of temporary `GoodsMap` heap allocations and `O(N²)` scans while runtime AVX2/SSE2 vector dispatch accelerates dense price updates.
- **Markets & weekly updates.** Reuses unchanged goods calculations, batches migration, indexes construction project counts without full-queue scans, and evaluates investment priorities across cores in original order.
- **Rendering at Speed 5.** While idle, the game draws fewer frames and skips redundant UI walks, leaving more CPU time for simulation.
- **Low-memory & anti-OOM.** On PCs with <= 17 GB RAM, low-memory mode activates automatically without altering saved graphics configs or visual detail—enabling paced texture streaming (`-51.6%` zoom burst time), streaming save compression, slimmed shader reflection, read-only font mapping and resource deduplication (`14.95 GiB` 16 GB laptop autosave peak).
- **Unified Native Mod Framework (`v0.6.0`).** Ships `V3ModFramework.dll` built in, automatically loading native plugins from `V3Performance\plugins\` and `<mod>\native\*.dll` inside enabled Paradox mods with frame-level SEH rollback.
- **Multiplayer & diagnostics.** Cuts sync-check waiting, tunes public-net join transfers, fixes multicore/chunk desyncs, and logs hardware/env, sync status and 32-entry desync diffs.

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

**16 GB laptop (v0.5.4) & v0.6.0 SoA/SIMD tests.** On the 16 GB laptop (1878 VC 60d, pure defaults), steady Private Bytes hit `14.0 GiB` and autosave peak stayed at `14.95 GiB` (`-1.92 GiB` vs v0.5.1). In v0.6.0 desktop same-day testing, 60 days on 1878 VC dropped from `140.97 s` stock to `54.41 s` (**2.59×**, `-52.6%` CPU cycles, `-50.6%` page faults, 3.17M shadow checks with `0` mismatches, byte-exact 265 MB save; peak Wave 3 setup reached `51.17 s` / **3.06×**). Unmodded 1836 8-year run: `458.64 → 314.30 s` (**1.46×**).

Results vary with your hardware, save and mods. [See the full benchmarks and test conditions](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/RESULTS.md)

## How to install

1. Open the [latest release](https://github.com/NoFires/victoria3-performance-improvement/releases/latest). Under **Assets**, download the **V3Performance-** ZIP and `SHA256SUMS.txt` (skip `Source code` archives) and verify SHA-256.
2. Close the game and launcher. In Steam, right-click Victoria 3 → Manage → Browse local files → open `binaries`.
3. **Existing version.dll or older patch?** Read the [installation and upgrade guide](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.en.md#installation) first. For a clean install, copy `version.dll` and `V3Performance\` (10 files total) into `binaries`.
4. Launch via `binaries\V3Performance\Play.exe` with Steam open—or **close Steam completely** and run `V3Performance\Setup_Steam_Launch.cmd` (`设置Steam一键启动.cmd` for Chinese) to set or restore Steam launch options in one click.
5. **Enable VSync** in graphics settings to prevent tearing.
6. **Auto-update (ON by default):** `Play.exe` checks GitHub silently (zero DLL networking; swaps the 10 allowlisted files after exit). Opt out with `--no-update` before `--` or `auto_update=off` in `V3Performance\update_config.txt`. **Keep all MP players on the same version.**

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [Check activation and troubleshoot](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/TROUBLESHOOTING.md) · [Report an issue](https://github.com/NoFires/victoria3-performance-improvement/issues)

## Before you play

**Seeing screen tearing?** Turn on **VSync** in the game's graphics settings. Leaving VSync off can easily cause tearing when frame rates ramp back up during Speed 5 and mouse interactions.

**Why does the frame rate drop when I leave Speed 5 running?** The patch gives the simulation more CPU time while you're idle. Move the mouse, click or pause to restore the normal refresh rate.

**Can multiplayer still go out of sync?** Yes. Vanilla 1.15.3 hit a `MilitaryFormations` desync on day 7 (`~25 s`), while v0.5.4+ stayed in sync for **3,323 ticks (~831 days / 22.6 min)**. Keep everyone on the same patch, game version, mods and load order. Attach both host and client `V3Performance\v3perf_error.log`, `oos/` and `updater.log` when reporting issues.

**How do I uninstall it?** Close the game, launcher and Steam. If you used the one-click Steam setup script, run its uninstall option first to restore launch options, then remove only the ten files from the ZIP. If you renamed a third-party DLL, follow the guide to restore it. Unsubscribing leaves the patch installed.

## Compatibility and download

**Keep playing your current save in single-player or multiplayer**, with the same rules and visual detail.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Victoria 3 1.15.3 · Steam · 64-bit Windows
**Manual installation required. Subscribing alone won't activate the patch.**
