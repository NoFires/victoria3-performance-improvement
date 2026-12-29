# Engine Performance Optimization

**Take your campaign all the way to 1936.**

Remember how quickly the calendar flew by in 1836? A few decades later, your factories are booming, your trade routes span the globe, and Speed 5 stalls on the same day every week. In a heavily modded game, a single weekly update can take nearly two minutes.

This native engine patch speeds up Victoria 3's simulation and cuts weekly stalls for **both single-player and multiplayer**. You can keep playing your current save.

**Subscribing alone won't activate the patch.** This Workshop item contains only a guide and cover art. Install the patch manually.
**Victoria 3 1.15.3 · Steam · Win64 · Single-player & Multiplayer**

[Download the latest patch from GitHub Releases](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)
Scroll down to **Assets** and download the ZIP starting with **V3Performance-** and the `SHA256SUMS.txt` file. Skip both `Source code` archives.

## How much faster is Speed 5?

On a 2009 *Cold War Project* save, simulating the same 120 days took **1 minute 46 seconds instead of 4 minutes 57 seconds**. That's about 64% less time.

- The average day with a weekly update went from **14.10 to 3.87 seconds**.
- The slowest of those days went from **109.96 to 15.91 seconds**.

Benchmarks below compare calendar speed against unpatched runs of the same saves.

**Vanilla · SP 8 years · Patch v0.4.3**

- 1836 start · 458.64 → 314.30 s · **1.46×**

**Modded save · SP 60 days · Patch v0.5.0 (with Wave 3)**

- 1878 Victorian Century · 156.53 → 51.17 s · **3.06×** (1.173 d/s, -7.4% vs v0.4.2's 55.26 s; 11,158/11,158 shadow checks, bit-exact 265 MB save)

**Modded saves · SP 120 days each · Patch v0.4.1**

- 1894 Great Britain · 26.78 → 17.75 s · **1.51×**
- 1902 War on multiple fronts · 34.26 → 22.85 s · **1.50×**
- 1920 Industry & Wealth · 50.99 → 36.45 s · **1.40×**
- 1878 Victorian Century · 258.41 → 115.45 s · **2.24×**
- 2009 Cold War Project · 297.05 → 105.92 s · **2.80×**

**Multiplayer · 1878 Victorian Century · 2-PC 20-min test · Patch v0.5.0**

- Client laptop (14C/20T) · 0.253 → 0.7205 d/s · **2.85×** (**+53.6% / 1.54×** vs v0.4.4's 0.469; 951.75d / 2.6y; check6 589.4 → 136.4 ms / **4.32×**)
- Host desktop (8C/16T) · 0.579 → 1.1328 d/s · **1.96×** (**+40.2% / 1.40×** vs v0.4.4's 0.808; 1,452.50d / ~4y; check6 223.6 → 67.8 ms / **3.30×**)

The 1894 and 1902 saves use Iron & Steam and Naval Treaty Expanded. Results depend on your hardware, save size and mod list.

[See the benchmarks and test conditions](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/RESULTS.md)

## What gets faster?

- **Construction and private investment.** Fewer repeated queue and project checks; v0.5.0 adds Wave 3 parallel priority precompute to cut weekly stalls.
- **Markets and pops.** Faster goods pricing, trade, migration and employment; v0.5.0 adds in-place zero-copy snapshots for `0xda4650` state trades.
- **CPU scheduling and MP checksums.** Less thread waiting and hybrid P+E core tuning; v0.5.0 adds lock-free 3-day OOS checks (also speeding up binary saves).
- **Idle Speed 5 pacing.** Lower screen/UI refresh when idle in SP; v0.5.0 adds MP-safe 50 ms wall-clock GUI pacing with <1 ms wake-up on input.

## Gameplay, saves and graphics

- **Same rules.** The engine keeps the original AI decision rules, economic formulas and random number sequence.
- **Keep your campaign.** The patch runs in memory and leaves existing game files and saves intact. Keep the same game version and mods to continue your campaign after uninstalling.
- **Keep the detail.** Buildings, texture resolution and map details stay intact.

## Multiplayer

**Multiplayer acceleration and sync fixes are supported.** Use the same patch version, game version, mods and load order on host and all clients.

- 15 deterministic/rendering optimizations plus 5 new MP/shared optimizations run in MP; see MP benchmarks above.
- Fixes a vanilla 1.15.3 multicore race in `0xdde080` that caused `4:Counters` (`travel_connection`) desyncs (SP stays parallel).
- In the 20-min test above, the client's clean sync streak rose **3.2×** from 1,038 to **3,323/3,323 ticks (831 days / 19.4 min)**, with host zero desyncs through 1500.5 s. One late `[0:RANDOM_COUNT]` divergence hit at `tick=3324` (21.6 min, 1881.1.10; host logged `oos=1/1534.8s`), tracked for follow-up. Other mods may differ.

## First-time installation

1. Open the [latest release](https://github.com/NoFires/victoria3-performance-improvement/releases/latest). Under **Assets**, download the patch ZIP with **win64** in its name and `SHA256SUMS.txt`. Check the ZIP's SHA-256 against the file.
2. Close the game and Paradox Launcher. In your Steam Library, right-click Victoria 3, choose Manage → Browse local files and open the `binaries` folder containing `victoria3.exe`.
3. **Already have version.dll or an older install?** Do not overwrite it. The standard ZIP supports built-in chain forwarding: rename a third-party `version.dll` to `version_orig.dll`, or list its filename on one line in `V3Performance\chain_dll.txt`. Check the [installation and upgrade guide](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.en.md#installation) before upgrading or switching modes.
4. For a clean install, copy `version.dll` and the entire `V3Performance` folder from the ZIP into `binaries`.
5. Keep Steam running and launch the game through `binaries\V3Performance\Play.exe` each time you want the patch active.

**Is it running?** Open `V3Performance\v3perf_error.log` and look for this launch. The patch is active if `stage=runtime` and `reason=session_active` appear on the same line.

**Uninstalling?** Close the game and launcher. Remove only the six files from the original ZIP. If you renamed a third-party DLL, follow the guide to restore it. Unsubscribing leaves the manually installed patch in place.

## Source and feedback

[Get the latest patch](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [Troubleshooting](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/en/TROUBLESHOOTING.md) · [Report an issue](https://github.com/NoFires/victoria3-performance-improvement/issues)

Share your results in the comments. Include your CPU, campaign year, major mods and how long the same month took with and without the patch. That helps players with similar setups know what to expect.

If the patch helped you reach 1936, consider rating it, adding it to your favorites or sharing it with your multiplayer group.

The source code and build process are public. The project uses the MITNC-1.1 license. MinHook uses BSD-2-Clause.
