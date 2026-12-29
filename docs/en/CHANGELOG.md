# Release highlights

[简体中文](../CHANGELOG.md) | **English** · [Home](../../README.en.md)

The [release log](../CHANGELOG.md) holds the full history. These highlights cover changes through v0.5.0.

## v0.5.0 · 2026-12-29

Supports **both single-player and multiplayer** on Steam Victoria 3 1.15.3 (Windows x64). The single standard archive keeps built-in chain forwarding: rename an existing third-party `version.dll` to `version_orig.dll` (or write a custom single-line `.dll` filename in `V3Performance\chain_dll.txt`) before copying this package.

- **Lock-free 3-day OOS checksum acceleration (`oos_checksum_fast`).** Hooks `0x3e4b180` (skips the global RWLock using the immutable startup `max_token` with inline 2B Fletcher-16) and `0x3de69f0` (unrolled `<= 8 B` path plus division-free `4096 B` chunked folding preserving `0xffff`). Both hooks compile to zero-frame leaf functions (`push=0`, `sub rsp=0`, `call=0`, `emutls=0`, `lock=0`), compose cleanly with `formation_trace`, and can be toggled via `V3PERF_OOS_CHECKSUM_FAST=0` / `V3PERF_OOS_FLETCHER=0`. Also accelerates binary save serialization.
- **Wave 3 autonomous investment parallelism (`invest_priority_fast`).** Intercepts `0x166b2d0` via MinHook (enabled with `queue_eval_fast`, deferred under `wall_profile`), clones `cand` across a persistent worker pool for countries with `64–512` states, guards reentrancy with non-blocking `g_wave3_busy`, and keeps `0x166d010` PRNG consumption strictly serial in original order (`V3PERF_WAVE3=0`, `V3PERF_WAVE3_MIN_STATES`, `V3PERF_WAVE3_SHADOW=1`).
- **Multiplayer-safe idle GUI and render pacing (`pace` / `gui_update_fast`).** Applies wall-clock `50 ms` (20 Hz) rendering and `0x38cfe00` skip on idle Speed-5 `mp_role == 1 || 2` without touching `on_poll`/`on_sleep` or using the single-player 4-tick rule. Wakes in `<1 ms` via `MsgWaitForMultipleObjects(..., QS_ALLINPUT)`, a `150 ms` foreground input grace window, and `tt_cnt`/`cmd_epoch`/`dirty_150`/`focus_same` (`V3PERF_MP_PACE_MS=0` or `[25, 100]` ms).
- **Zero-copy `UpdateStateTrades` (`0xda4650`) snapshots and `emutls` cleanup.** Replaces heap `GoodsMap` deep copies on `simulate_flag == 1` with 32B stack snapshots and RAII restoration (`84%` hit rate; `V3PERF_STATE_TRADES_P1=0`), and removes unused Release `thread_local` / per-call atomic counters from `goods_price_fast`, `oos_checksum_fast`, and `state_trades_p1`.
- **Vanilla 1.15.3 multiplayer race fix (`infra_sync_fix`).** `CTickTask_UpdateStateInfrastructure` (`0xdde080`) mutates shared `[edge+4]` and `[world+0x4958]` without locking across parallel chunks, causing asymmetric-core `4:Counters` (`travel_connection`) desyncs. Switching bit 0 to deterministic serial bit 1 (`2`) in multiplayer only (`mp_role == 1 || 2`, `V3PERF_INFRA_SERIAL=0`) eliminates `4:Counters` with zero throughput regression.
- **Verified.** Single-player 120-day Release `v0.5.0` retests (unchanged baselines) reached **`1.55×`** on `1894` (`26.782 → 17.224 s`, `-23.6%` CPU, `same_save_state=TRUE`), **`1.58×`** on `1902` (`34.263 → 21.702 s`, `-29.9%` CPU, `same_sim=TRUE`), and **`1.43×`** on `1920` (`50.985 → 35.600 s`, `-22.9%` CPU, `same_sim=TRUE`), each `2.4%–5.3%` faster than `v0.4.1`; `1878` (Steam online slot `14={ country=95 }`) and `2009` (Workshop auto-updated to `v0.3.3`) retain their original `v0.4.1` same-baseline pairs alongside standalone `v0.5.0` observations in [RESULTS.md](../RESULTS.md#五组-120-天实测). Single-player [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 60-day time dropped from `55.26 s` (`v0.4.2`) to **`51.17 s` (`1.173 d/s`, `3.06×` vs vanilla `156.53 s`)** with `11,158/11,158` zero-diff shadow checks and byte-identical 265 MB saves. In a 20-minute heterogeneous [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 MP run, the laptop client sustained **`0.7205 d/s`** over `951.75` days (`0.253 → 0.7205`, **`2.85×`** vs baseline, **`+53.6% / 1.54×`** vs `v0.4.4` `0.469 d/s`; `check6_ms` `589.4 → 136.4 ms` / **`4.32×`**), the desktop host sustained **`1.1328 d/s`** over `1,452.5` days (`0.579 → 1.1328`, **`1.96×`** vs baseline, **`+40.2% / 1.40×`** vs `v0.4.4` `0.808 d/s`; `check6_ms` `223.6 → 67.8 ms` / **`3.30×`**, `oos=0` through `uptime_s=1500.5` before recording `oos=1/1534.8s` after the client's late `tick=3324` divergence), and zero-desync streak reached **`3,323/3,323` ticks** (`831` days / `19.4` min, **`3.2×`** vs `v0.4.4`) with `4:Counters` gone; a separate late `[0:RANDOM_COUNT]` divergence appeared at `tick=3324` (`1881.1.10`, `21.6` min) and remains under investigation.

## v0.4.3 · 2026-12-27

`Play.exe` now starts through Steam by default. Use `--launcher` for the Paradox launcher or `--direct` to start the game directly. The standard archive contains the launcher and five DLLs. Run `Play.exe --licenses` to view the bundled notices.

This update fixes population task assignment when a worker cannot start, rechecks session state after callbacks and preserves the full 32-bit multiplayer command count. Player logs retain the longest freeze and identify client-side difference reports. Only profiling builds pair sync checks with game time and break down join times. This refresh keeps the 27 existing features and enables ship queue batching and formation region ordering in both single-player and multiplayer. The host also accelerates state rebuilds when a player joins. Download v0.4.3 again if you installed the earlier package. All players should use the same updated ZIP. A prior multiplayer run diverged on check 264. The combined release still needs a full two-machine run, and occasional exit crashes remain under investigation.

## v0.4.2 · 2026-12-26

The launcher now checks all five DLLs before startup, reports blocked or invalid files and offers direct launch if the Paradox launcher fails. Runtime logs include activation, slow frames, weekly updates, GUI errors, multiplayer desync and disconnect diagnostics. The main license changed to [MIT + No Capture 1.1](../../LICENSE). MinHook keeps its original license.

## v0.4.1 · 2026-12-26

Construction and investment queue lookups now reuse indexed counts. The default launcher supports playset selection, direct launch and Steam launch. See [measured results](RESULTS.md).

## v0.4.0 · 2026-12-26

Eight additions cover trade, migration, frame pacing, UI refresh, political movements, market calculations, supply routes and population sets. Added crash reports, activation records and exit summaries.

## v0.3.1 · 2026-12-24

Added structured startup logs, Windows builds and releases, and custom deployment paths. Fixed version checks, a 64-bit forwarding signature and several multiplayer fallbacks.

## v0.3.0 · 2026-12-24

Added pathfinding, qualifications and migration optimizations. Improved pacing during long ticks and tested four save scenarios.

## v0.2.0 · 2026-12-23

Added lock, distant entity, marker and military UI optimizations.

## v0.1.0 · 2026-12-20

First release for Victoria 3 1.15.3, with a launcher, runtime bootstrap, physical-core scheduling hints, memory settings and Speed 5 pacing.
