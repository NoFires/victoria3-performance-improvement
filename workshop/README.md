**This Workshop item has no patch files. Subscribing alone won't install the patch.** [Download the latest patch from GitHub](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) and install it manually as shown below.

If this mod helps you, please click **Subscribe** so other players facing late-game slowdowns can find it. Thanks for your support!

# Engine Performance Optimization

This patch cuts weekly stalls by speeding up construction, investment, trade and population calculations.

## How it works

- **Construction and investment.** The patch splits long queues into smaller jobs and indexes project counts. In single-player, cores calculate investment priorities in parallel and the game applies results in its original order.
- **Trade and population.** The game reuses treaty and cost lookups within each update, copies fewer goods tables and batches migration and employment updates.
- **War and maps.** Troops and supplies need fewer repeated route calculations. Distant models resume updating when you zoom in.
- **Speed 5 and memory.** Idle frames skip redundant drawing and UI updates. On systems with up to 17 GiB of physical memory, texture streaming and incremental release of save buffers reduce peaks without changing graphics settings.
- **Multiplayer.** The patch speeds up sync checks and state reconstruction when players join. Some simulation improvements apply only in single-player.

## How much faster is the game?

**Five saves, 120 days each at Speed 5.** In single-player, v0.5.0 reached **1.43× to 4.97×** the unpatched speed. Each line shows elapsed time on the same PC, before and after installing the patch.

- **1894** · Great Britain — 26.78 → 17.22 s (**1.55×**)
- **1902** · Multi-front war — 34.26 → 21.70 s (**1.58×**)
- **1920** · [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) — 50.99 → 35.60 s (**1.43×**)
- **1878** · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) — 258.41 → 100.43 s (**2.57×**)
- **2009** · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) — 297.05 → 59.78 s (**4.97×**)

The 1894 and 1902 saves both used [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). The 1878 save came from a multiplayer campaign and was replayed in single-player.

Player assignments changed in the 1878 comparison and mod files changed in the 2009 comparison.

**How long does a weekly update take?** In the 2009 save, days with a weekly update took **1.76 seconds on average, down from 14.10**. The slowest took 2.60 seconds, down from 109.96.

**Multiplayer.** Both PCs ran the 1878 Victorian Century save with v0.5.0.

- **Intel Core i7-12700H (laptop)**　**2.85×** its unpatched speed
- **AMD Ryzen 7 9700X (desktop)**　**1.96×** its unpatched speed

The unpatched baseline covers 50.25 game days. The patched averages cover about 20 minutes, including time after a desync.

**16 GB laptop test (v0.5.4).** Over 60 days on the 1878 VC save at default settings, private bytes held near 14.0 GiB and peaked at 14.95 GiB during autosave, down 1.20 and 1.92 GiB from v0.5.1. The direct-launch fix reduced page faults by 22.8%.

Results vary with your hardware, save and mods. [See the full benchmarks and test conditions](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/RESULTS.md)

## How to install

1. Under **Assets** on the page linked above, download the **V3Performance-** ZIP and `SHA256SUMS.txt`. Verify the ZIP's SHA-256. Skip the `Source code` archives.
2. Close the game and launcher. In your Steam Library, right-click Victoria 3, choose Manage → Browse local files and open `binaries`.
3. **Already have version.dll or an older patch?** Check the [installation and upgrade guide](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.en.md#installation) before replacing or renaming anything. For a clean install, extract `version.dll` and the entire `V3Performance` folder into `binaries`.
4. With Steam open, run `binaries\V3Performance\Play.exe`. To launch directly from Steam, exit Steam completely and run `V3Performance\Setup_Steam_Launch.cmd`. It backs up your launch options and can restore them.
5. Standard installations update automatically. `Play.exe` checks for updates in the background and installs them after you quit. To opt out, write `auto_update=off` in `V3Performance\update_config.txt`.

[Check activation and troubleshoot](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/TROUBLESHOOTING.md) · [Report an issue](https://github.com/NoFires/victoria3-performance-improvement/issues)

## Before you play

**Seeing screen tearing?** Turn on **VSync** in the game's graphics settings.

**Why does the frame rate drop when I leave Speed 5 running?** The patch gives the simulation more CPU time while you're idle. Move the mouse, click or pause to restore the normal refresh rate.

**Can multiplayer still go out of sync?** Yes. In a two-PC test, v0.6.0 with only built-in plugins ran 581 days at Speed 5 without a desync. Match game, patch, plugin and mod versions and load order. Include redacted logs and relevant `oos` records from both players when reporting a desync.

**How do I uninstall it?** Exit the game, launcher and Steam. Undo one-click launch setup with the same script. Remove only the files listed in the ZIP for your installed version. Keep settings and third-party plugins. Restore any renamed DLL as explained in the guide. Unsubscribing leaves the patch installed.

## Compatibility and download

**Keep playing your current save in single-player or multiplayer**, with the same rules and visual detail.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Victoria 3 1.15.3 · Steam · 64-bit Windows
