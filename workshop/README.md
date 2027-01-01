**This Workshop item has no patch files. Subscribing alone won't install the patch.** [Download the latest patch from GitHub](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) and install it manually as shown below.

If this mod helps you, please click **Subscribe** so other players facing late-game slowdowns can find it. Thanks for your support!

# Engine Performance Optimization

This patch cuts weekly stalls by speeding up construction, investment, trade and population calculations.

## How it works

The patch helps the engine share work across CPU cores and avoid repeating calculations while keeping the original simulation rules.

- **Parallel processing.** The engine breaks long construction queues and market updates across states into smaller jobs. Cores that finish early can pick up more work.
- **Memory reuse and caching.** During a trade update, the engine reuses treaty and goods cost lookups and avoids copying entire tables of goods when simulating trades.
- **Markets and pops.** The engine reuses earlier calculations for goods that haven't changed, processes migration in batches and speeds up employment updates.
- **Weekly updates.** An index lets the engine look up project counts without scanning entire construction queues. Multiple cores calculate investment priorities in parallel, then the game processes the results in the original order.
- **Rendering at Speed 5.** While you're idle, the game draws fewer frames and skips redundant interface updates, leaving more CPU time for the simulation.
- **Low-memory mode.** This mode turns on automatically with 17 GB of RAM or less. It streams textures, batches uploads, frees each save chunk after compression and reuses identical resources. Graphics settings stay unchanged. Texture upload bursts when zooming in took 51.6% less time.
- **War response & zooming.** Faster pathfinding for troops and supplies and faster naval AI cut mobilization stalls. In tests, map markers skipped redundant work 722× as often. Hidden models return as you zoom in, and frame rates change smoothly at Speed 5.
- **Multiplayer & diagnostics.** Sync checks run every three game days. Checks and joins are faster. The patch fixes multicore and chunk-boundary desyncs. Logs include hardware, sync status and 32 desync entries.

## How much faster is the game?

**Five saves, 120 days each at Speed 5.** In single-player, v0.5.0 reached **1.43× to 4.97×** the unpatched speed. Each line shows elapsed time on the same PC, before and after installing the patch.

- **1894** · Great Britain — 26.78 → 17.22 s (**1.55×**)
- **1902** · Multi-front war — 34.26 → 21.70 s (**1.58×**)
- **1920** · [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) — 50.99 → 35.60 s (**1.43×**)
- **1878** · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) — 258.41 → 100.43 s (**2.57×**)
- **2009** · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) — 297.05 → 59.78 s (**4.97×**)

The 1894 and 1902 saves both used [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). The 1878 save came from a multiplayer campaign and was replayed in single-player.

**How long does a weekly update take?** In the 2009 save, days with a weekly update took **1.76 seconds on average, down from 14.10**. The slowest took 2.60 seconds, down from 109.96.

**Multiplayer.** Both PCs ran the 1878 Victorian Century save with v0.5.0.

- **Intel Core i7-12700H (laptop)**　**2.85×** its unpatched speed
- **AMD Ryzen 7 9700X (desktop)**　**1.96×** its unpatched speed

The unpatched average covers an earlier run of 50.25 game days. The patched average covers about 20 minutes.

**16 GB laptop test (v0.5.4).** Over 60 days on the 1878 VC save at default settings, private bytes held near 14.0 GiB and peaked at 14.95 GiB during autosave, down 1.20 and 1.92 GiB from v0.5.1. The direct-launch fix reduced page faults by 22.8%.

**Other single-player tests.** In a 60-day run on the 1878 save, v0.5.0 cut the time from 2 minutes 37 seconds to 51 seconds (**3.06×**). In an unmodded 1836 campaign, eight years took 314.30 seconds with v0.4.3, down from 458.64 (**1.46×**).

Results vary with your hardware, save and mods. [See the full benchmarks and test conditions](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/RESULTS.md)

## How to install

1. Under **Assets** on the page linked above, download the **V3Performance-** ZIP and `SHA256SUMS.txt`. Verify the ZIP's SHA-256. Skip the `Source code` archives.
2. Close the game and launcher. In your Steam Library, right-click Victoria 3, choose Manage → Browse local files and open `binaries`.
3. **Already have version.dll or an older patch?** Check the [installation and upgrade guide](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.en.md#installation) before replacing or renaming anything. For a clean install, extract `version.dll` and the entire `V3Performance` folder into `binaries`.
4. With Steam open, run `binaries\V3Performance\Play.exe`. To launch directly from Steam, exit Steam completely and run `V3Performance\Setup_Steam_Launch.cmd`. It backs up your launch options and can restore them.
5. **Turn on VSync in the game's graphics settings** to avoid screen tearing.
6. **Auto-updates are on by default.** `Play.exe` checks GitHub in the background at launch and installs updates after you quit. Game DLLs stay offline. To opt out, add `--no-update` before `--` in Steam launch options or set `auto_update=off` in `V3Performance\update_config.txt`. **Everyone in multiplayer needs the same version.**
7. **Maintenance.** After v0.5.4, updates will be less frequent and focus on game compatibility and bug fixes.

[Check activation and troubleshoot](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/TROUBLESHOOTING.md) · [Report an issue](https://github.com/NoFires/victoria3-performance-improvement/issues)

## Before you play

**Seeing screen tearing?** Turn on **VSync** in the game's graphics settings.

**Why does the frame rate drop when I leave Speed 5 running?** The patch gives the simulation more CPU time while you're idle. Move the mouse, click or pause to restore the normal refresh rate.

**Can multiplayer still go out of sync?** Yes. Vanilla 1.15.3 hit a `MilitaryFormations` desync on day 7 (~25 s). With tighter limits on parallel work, v0.5.4 stayed in sync for **3,323 ticks (~831 game days / 22.6 min)** before a known desync. Match patch and game versions, mods and load order. Include the host's and client's `V3Performance\v3perf_error.log` and `oos/` folders, plus `updater.log` for update issues.

**How do I uninstall it?** Exit the game, launcher and Steam. Undo any one-click Steam setup with the same script, then remove only the nine files from the ZIP. Follow the guide to restore any renamed DLL. Unsubscribing leaves the patch installed.

## Compatibility and download

**Keep playing your current save in single-player or multiplayer**, with the same rules and visual detail.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Victoria 3 1.15.3 · Steam · 64-bit Windows
