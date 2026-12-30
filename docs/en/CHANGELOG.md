# Release highlights

[简体中文](../CHANGELOG.md) | **English** · [Home](../../README.en.md)

The [release log](../CHANGELOG.md) holds the full history. These highlights cover changes through v0.5.3.

## v0.5.3 · 2026-12-30

For Steam Victoria 3 1.15.3 on Windows x64. Adds five zero-compromise memory and stability optimizations plus six robustness fixes on top of `v0.5.2`, and unifies allocator decommit delays at `(10, 100)`. See [benchmark details](RESULTS.md#v053-tier-1-memory-and-stability) and [architecture notes](ARCHITECTURE.md#peak-memory-on-16-gb-systems).

- **`shader_reflect_mini` (SP+MP, `V3PERF_SHADER_REFLECT_MINI=0`).** Replaces D3D11 shader reflection objects at `0x3c9c5f0` with a single-allocation COM stub keeping only descriptor, input parameters and sorted binding lookups (`5,039` shaders replaced, `19,553` dead cbuffers / `436,324` variables dropped, `6.31 MiB` retained, `unexpected=0`).
- **`font_map_ro` (low-memory, non-`-debug_mode`, `V3PERF_FONT_MAP_RO=0|1`).** Maps loose font files at `0x3ab0cd8` with `FILE_SHARE_READ` write denial and `PAGE_READONLY` / `FILE_MAP_READ` (`52/52` fonts / `180.0 MiB` mapped, `fallbacks=0`), unmapping via a custom allocator and falling back cleanly on sharing violations, archives or size mismatches.
- **SHA-256 `tex_share` (low-memory, `V3PERF_TEX_SHARE=0`).** Replaces the 64 MiB copy pool with scalar FIPS 180-4 SHA-256 and an `8,192`-slot table (`< 2 MiB`), deduplicating identical immutable SRV textures including `count==2` pairs (`80` hits / `32.92 MiB`, `full=0`).
- **`load_crash_guard` (SP+MP, `V3PERF_LOAD_CRASH_GUARD=0`).** Guards `0x1925d40` when `app`, `logic` or `[logic+0x120]` is null by returning the engine's sentinel `[0x5ca72f8]`.
- **`building_eval_fast` (SP+MP, `V3PERF_BUILDING_EVAL_FAST=0`).** Halves redundant `shared_ptr` atomic ops at `0x1868f70` (`4 → 2`, `988,696` shadow checks with `0` mismatches).
- **Allocator and Track A fixes.** Standard and low-memory modes now both default to `(10, 100)` (`MIMALLOC_DECOMMIT_DELAY=10`, `MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`, keeping explicit overrides), fixing `4.14×` soft-fault thrashing observed with `(10, 0)` after memory reductions. Also adds `mesh_share` `close_lock → lock` shutdown sync, decouples `modifier_pool` from `V3PERF_FORCE_TEX_STREAM=0`, parses full signed 32-bit segment delay overrides in `options.hpp`, uses `new (std::nothrow)` in `invest_priority_fast` and `pop_set_fast`, switches `infra_parallel` to `SRWLOCK` (`atexit=0`), and guards `WIN32_LEAN_AND_MEAN`/`NOMINMAX` in `font_map_ro.hpp`.
- **Desktop checks (not yet re-run on the 16 GB laptop).** With `V3PERF_LOW_MEM=1` (no `-debug_mode`, VC 1878 60d + `SAV0103`), `(10, 100)` reduced `Private Bytes` by `468.4 MiB`, `allPrivPk` by `521.7 MiB`, `peak_pf` by `484.2 MiB`, `WS` by `542.4 MiB`, `GPU Commit` by `46.7 MiB` and `pf60` by `4.7%` (`47.891 s`, `pdx_settings.json` untouched). Standard 32 GB VC 1878 60d stayed flat (`48.231 s` vs `48.206 s`) while saving `124.8 MiB` Private and `316.2 MiB` WS (`sim=231cc0ab641f`).

## v0.5.2 · 2026-12-30

For Steam Victoria 3 1.15.3 on Windows x64. Low-memory mode is automatic on 16 GB PCs. Single-player saves reserve space by task, map workers allocate border buffers on demand, and city rendering can briefly reuse one idle allocator slot when memory allows. Pathfinding, construction scoring and population updates also use less temporary storage. The multiplayer infrastructure fix remains unchanged.

[Single-player tests](RESULTS.md#v052-memory-tests) showed lower peak private commit, with little change in private working set. Page faults fell on the 1894 save and rose slightly on the larger 1878 save. Long-term stability on a physical 16 GB PC and two-machine multiplayer remain unverified.

## v0.5.1 · 2026-12-29

For Steam Victoria 3 1.15.3 on Windows x64. **Low-memory mode turns on automatically on 16 GB systems.**

- On systems with up to 17 GiB of RAM, the patch temporarily enables a 2048 MiB texture streaming cache if streaming was off. It asks DX11 to release unused resources when available commit drops to 2 GiB. Low-memory mode sizes uncompressed single-player save buffers to fit the data. Compressed single-player saves release segments as compression consumes them on all systems.
- Single-player investment evaluation skips ineligible branches and combines goods pricing calculations while preserving the order of random draws. The scheduler favors performance cores, splits state trade tasks into smaller batches and starts longer AI updates first.
- Each worker uses a smaller supply route cache. If pathfinding cannot allocate its temporary arrays, it discards the partial state and falls back to the original routine. The updated v0.5.1 package runs state infrastructure updates serially on both host and client to avoid concurrent writes behind one cause of `4:Counters` desyncs. Single-player keeps parallel updates. If this fix cannot be installed, the patch logs `infra_sync_fix_skipped` and keeps other optimizations running. Download the refreshed package and check that all players use the same SHA-256 manifest.

### Verified

In a 120-day replay of an 1894 save on a 32 GB PC with low-memory mode forced on, peak process commit fell by **2.85 GiB** versus the disabled patch. Save state, simulation state and error counts matched. Compared with development build `72e7a42`, which already included low-memory mode, peak commit fell by **239 MiB** in the uncompressed test and **38 MiB** in the compressed test. Each was measured once. Both saves loaded with the patch disabled and advanced another 16 ticks.

An earlier two-PC test saw no further `4:Counters` mismatches. Other desyncs remain possible. Long-term crash rates for this build on 16 GB hardware have yet to be measured.

## v0.5.0 · 2026-12-29

Supports **single-player and multiplayer** on Steam Victoria 3 1.15.3 (Windows x64). The standard ZIP includes chain forwarding. If you already have a third-party `version.dll`, read the [installation guide](../../README.en.md#installation) and check whether it supports renaming and deferred loading.

- **Lock-free 3-day OOS checksum acceleration (`oos_checksum_fast`).** Hooks `0x3e4b180` (skips the global RWLock using the immutable startup `max_token` with inline 2B Fletcher-16) and `0x3de69f0` (unrolled `<= 8 B` path plus division-free `4096 B` chunked folding preserving `0xffff`). Both hooks compile to zero-frame leaf functions (`push=0`, `sub rsp=0`, `call=0`, `emutls=0`, `lock=0`), compose cleanly with `formation_trace`, and can be toggled via `V3PERF_OOS_CHECKSUM_FAST=0` / `V3PERF_OOS_FLETCHER=0`. Also accelerates binary save serialization.
- **Wave 3 autonomous investment parallelism (`invest_priority_fast`).** Intercepts `0x166b2d0` via MinHook (enabled with `queue_eval_fast`, deferred under `wall_profile`), clones `cand` across a persistent worker pool for countries with `64–512` states, guards reentrancy with non-blocking `g_wave3_busy`, and keeps `0x166d010` PRNG consumption strictly serial in original order (`V3PERF_WAVE3=0`, `V3PERF_WAVE3_MIN_STATES`, `V3PERF_WAVE3_SHADOW=1`).
- **Multiplayer-safe idle GUI and render pacing (`pace` / `gui_update_fast`).** Applies wall-clock `50 ms` (20 Hz) rendering and `0x38cfe00` skip on idle Speed-5 `mp_role == 1 || 2` without touching `on_poll`/`on_sleep` or using the single-player 4-tick rule. Wakes in `<1 ms` via `MsgWaitForMultipleObjects(..., QS_ALLINPUT)`, a `150 ms` foreground input grace window, and `tt_cnt`/`cmd_epoch`/`dirty_150`/`focus_same` (`V3PERF_MP_PACE_MS=0` or `[25, 100]` ms).
- **Zero-copy `UpdateStateTrades` (`0xda4650`) snapshots and `emutls` cleanup.** Replaces heap `GoodsMap` deep copies on `simulate_flag == 1` with 32B stack snapshots and RAII restoration (`84%` hit rate; `V3PERF_STATE_TRADES_P1=0`), and removes unused Release `thread_local` / per-call atomic counters from `goods_price_fast`, `oos_checksum_fast`, and `state_trades_p1`.
- **Vanilla 1.15.3 multiplayer race fix (`infra_sync_fix`).** `CTickTask_UpdateStateInfrastructure` (`0xdde080`) mutates shared `[edge+4]` and `[world+0x4958]` without locking across parallel chunks, causing asymmetric-core `4:Counters` (`travel_connection`) desyncs. Switching bit 0 to deterministic serial bit 1 (`2`) in multiplayer only (`mp_role == 1 || 2`, `V3PERF_INFRA_SERIAL=0`) prevents concurrent writes in this task. Single-player keeps its original execution path.

### Verified

The [five 120-day Speed 5 runs](RESULTS.md#five-120-day-scenarios) reached **1.43×–4.97×** the original unpatched speed, with **22.9%–61.2% fewer CPU cycles**.

- **1894 and 1902** used [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). Great Britain took 17.224 seconds (1.55×), and the multi-front war took 21.702 seconds (1.58×).
- **1920 · [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)** took 35.600 seconds, down from 50.985 (1.43×).
- **1878 · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)** took 100.428 seconds, down from 258.408 (2.57×).
- **2009 · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)** took 59.777 seconds, down from 297.052 (4.97×). Weekly update days averaged 1.762 seconds, down from 14.102.

The 1878 save also took 51.173 seconds for 60 days, down from 156.525 (**3.06×**). All 11,158 Wave 3 shadow checks matched. The saves matched after excluding 66 naval tooltip tokens.

In the [two-player test](RESULTS.md#v050-single-player-and-multiplayer-highlights), the laptop client reached **2.85×** the unpatched rate and the desktop host reached **1.96×**. The previous `4:Counters` desync did not recur. Both machines stayed in sync for 3,323 ticks before a `RANDOM_COUNT` desync at tick 3,324.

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
