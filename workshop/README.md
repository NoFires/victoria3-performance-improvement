# Engine Performance Optimization

**See your favorite campaign through to 1936.**

In 1836, a month flies by at Speed 5. A few decades later, you're staring at the same date while the world settles its accounts for the week.

This patch cuts weekly stalls by speeding up construction, investment, trade and population calculations. **Keep playing your current save in single-player or multiplayer**, with the same rules and visual detail.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Victoria 3 1.15.3 · Steam · 64-bit Windows
**Manual installation required. Subscribing alone won't activate the patch.**

## How much time can you save?

**Five saves, 120 days each at Speed 5.** In single-player, v0.5.0 reached **1.43× to 4.97×** the unpatched speed. Each line shows elapsed time on the same PC, before and after installing the patch.

- **1894** · Great Britain — 26.78 → 17.22 s (**1.55×**)
- **1902** · Multi-front war — 34.26 → 21.70 s (**1.58×**)
- **1920** · [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) — 50.99 → 35.60 s (**1.43×**)
- **1878** · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) — 258.41 → 100.43 s (**2.57×**)
- **2009** · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) — 297.05 → 59.78 s (**4.97×**)

The 1894 and 1902 saves both used [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). The 1878 save came from a multiplayer campaign and was replayed in single-player.

**How long does a weekly update take?** In the 2009 save, days with a weekly update took **1.76 seconds on average, down from 14.10**. The slowest took 2.60 seconds, down from 109.96.

**In a two-player game** using the same 1878 save, the laptop client averaged **2.85×** its unpatched speed and the desktop host averaged **1.96×**. The unpatched average covers an earlier run of 50.25 game days. The patched average covers about 20 minutes.

**Other single-player tests.** In a 60-day run on the 1878 save, v0.5.0 cut the time from 2 minutes 37 seconds to 51 seconds (**3.06×**). In an unmodded 1836 campaign, eight years took 314.30 seconds with v0.4.3, down from 458.64 (**1.46×**).

Results vary with your hardware, save and mods. [See the full benchmarks and test conditions](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/RESULTS.md)

## ⚙️ How does the patch work?

The patch helps the engine share work across CPU cores and avoid repeating calculations while keeping the original simulation rules.

- **Parallel processing.** The engine breaks long construction queues and market updates across states into smaller jobs. Cores that finish early can pick up more work.
- **Memory reuse and caching.** During a trade update, the engine reuses treaty and goods cost lookups and avoids copying entire tables of goods when simulating trades.
- **Markets and pops.** The engine reuses earlier calculations for goods that haven't changed, processes migration in batches and speeds up employment updates.
- **Weekly updates.** An index lets the engine look up project counts without scanning entire construction queues. Multiple cores calculate investment priorities in parallel, then the game processes the results in the original order.
- **Rendering at Speed 5.** While you're idle, the game draws fewer frames and skips redundant interface updates, leaving more CPU time for the simulation.
- **Multiplayer.** Threads spend less time waiting on each other during sync checks. This speeds up the checks that run every three in-game days and helps the engine write save data faster. The patch also fixes a multicore issue that could put players out of sync.

## How to install

1. Open the [latest release](https://github.com/NoFires/victoria3-performance-improvement/releases/latest). Under **Assets**, download the ZIP starting with **V3Performance-** and `SHA256SUMS.txt`. Verify the ZIP's SHA-256 and skip both `Source code` archives.
2. Close the game and launcher. In your Steam Library, right-click Victoria 3, choose Manage → Browse local files and open `binaries`.
3. **Already have version.dll or an older patch?** Check the [installation and upgrade guide](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.en.md#installation) before replacing or renaming anything. For a clean install, extract `version.dll` and the entire `V3Performance` folder into `binaries`.
4. Keep Steam running and start the game through `binaries\V3Performance\Play.exe` each time you play.

## Before you play

**Why does the frame rate drop when I leave Speed 5 running?** The patch gives the simulation more CPU time while you're idle. Move the mouse, click or pause to restore the normal refresh rate.

**Can multiplayer still go out of sync?** Yes. Version 0.5.0 fixes one cause of desyncs. Our two PCs stayed in sync for about 831 in-game days before a different desync occurred. We recommend that everyone use the same patch, game version, mods and load order.

**How do I uninstall it?** Close the game and launcher. Remove only the six files from the ZIP. If you renamed a third-party DLL, follow the guide to restore it. Unsubscribing leaves the patch installed.

[Download the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [Check activation and troubleshoot](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/TROUBLESHOOTING.md) · [Report an issue](https://github.com/NoFires/victoria3-performance-improvement/issues)
