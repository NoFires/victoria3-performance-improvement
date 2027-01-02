# Release highlights

[简体中文](../CHANGELOG.md) | **English** · [Home](../../README.en.md)

The [release log](../CHANGELOG.md) holds the full history. These highlights cover changes through v0.6.0.

## v0.6.0 · 2027-01-02

For Steam Victoria 3 1.15.3 on Windows x64. The standard ZIP expands to **20 files** (`V3Performance-v0.6.0-win64-v3-1.15.3.zip`). **Standard `v0.5.4–v0.5.7` installations can update automatically**: after the previous updater swaps in the new `Play.exe`, the next launch waits up to 5 seconds to download and complete all 20 files and clean up retired DLLs (falling back safely without blocking launch if slow or offline). Manual overwrites of `v0.1.0–v0.5.3` also clean up the four retired legacy files offline once the layout is complete.

- **Unified native mod host and five built-in performance plugins.** Merges [PR #33](https://github.com/NoFires/victoria3-performance-improvement/pull/33): `V3ModFramework.dll` is now the sole host, retiring standalone `V3Performance.dll`, `V3Memory.dll`, and `V3Scheduler.dll` in favor of five built-in plugins (`v3_scheduler`, `v3_memory`, `v3_simulation`, `v3_rendering`, and opt-in `v3_diagnostics`) running on the same public plugin interfaces as third-party plugins. Also ships `invest_stage2_fast` small-batch inline execution (`-14.5%` cumulative `0x167fca0` time).
- **Full public plugin services, on-demand Mod Settings, and heavy examples.** Exposes all 9 public service families (task, memory diagnostics, game data, VFS, native GUI, DXGI graphics, map overlay, session, and config), capability/trust enforcement, fault isolation, and standalone heavy C++ examples (`11_dispatch_cpp`, `12_gfx_overlay_cpp`) in the source repository. Pure built-in installs and ordinary Workshop mods keep the vanilla main menu and vanilla multiplayer checksum (`c055`) with zero menu or graphics hooks; installing any third-party native plugin enables the bilingual Mod Settings panel in both the main menu and the in-game Esc menu.
- **Cross-generation auto-upgrade, self-repair, and `-userdir` fix.** Adds 5-second prelaunch self-repair with background reuse, 2-failure cooldown, and non-blocking offline degradation; automatic offline cleanup of the 4 retired legacy files; verified legacy chained `v3mod_framework.dll` takeover; SHA-256 `trust/*.allow` renewal preserving quarantine markers; a non-version-locked updater ready for future `V3ModFramework\` directory migration; and MSVC-argv parsing for outer-quoted `"-userdir=..."` paths with spaces.
- **1.15.3 live single-player, GUI, and two-PC multiplayer verification.** On the 1894 120-day Speed 5 benchmark (vanilla `132.478 s` / pre-migration `main` `17.548 s` `7.55×` / `v0.6.0` pure perf `17.664 s` `7.50×`, `-4.03%` working set, `same_simulation=true`, zero added/removed errors), `v0.6.0` matched pre-migration performance with bit-identical bidirectional save reloads; examples 11/12 passed with built-ins ON, OFF, and `overlay_enabled=0` plus live Win32 mouse/keyboard GUI checks across zh-CN/en-US and `1.1`/`1.3` scales; and a live two-PC multiplayer smoke test (`v0.6.0` pure built-in on host + client, checksum `c055`) ran **`1836.1.1 -> 1837.8.4.6` (581 days / 83 weekly ticks)** with identical final ticks, no `oos/` folder, and zero errors. See [results](RESULTS.md#v060-framework-unification-and-live-acceptance).

## v0.5.7 · 2027-01-01

For Steam Victoria 3 1.15.3 on Windows x64. Standard `v0.5.5` and `v0.5.6` installations can update automatically. If you still use `v0.5.4`, [install the full ZIP manually](../../README.en.md#upgrading-and-uninstalling) so `V3ModFramework.dll` is included.

- **Root-cause fix for expired timed-modifier crashes.** Completed root-cause analysis and refactoring for [#30](https://github.com/NoFires/victoria3-performance-improvement/issues/30): single-player and multiplayer always run full UI refreshes while tooltips are open, and even with no tooltip open, UI walk skipping never crosses a game tick or an active command (cross-tick pacing remains handled by Speed-5 frame pacing). Setting `V3PERF_GUI_TICKS=0` now disables UI walk skipping completely. Retesting on the reporter's save is still welcomed.
- **Faster startup/loading and lower memory peaks.** Adds a safe missing-file lookup cache for immutable game, DLC and Workshop directories (cutting first-tick startup by ~23 s on 1902 and 1920 saves and end-to-end VC 1878 runtime by `23.95 s` / `-16.1%`), a fixed-address on-demand GUI animation state arena that avoids growth-time double memory spikes, pressure-gated idle worker memory reclamation, lazy skipping of debug-only 3D meshes, and deduplication of repetitive non-critical mod log spam (while keeping sync and critical logs intact).
- **Late-game simulation and save serialization.** Speeds up state-trade tail iterations and repeated evaluations, autonomous investment pricing, AI military travel-time estimates, redundant post-command refreshes, population transfer/merge hot paths, and dynamic token lookups during saves—preserving gameplay rules, calculation precision and save format.
- **Plugin manager parity and verification.** Aligns `v3mf_manager.py` plugin discovery with the built-in host across both `V3Performance\plugins\` and `V3ModFramework\plugins\`, adds offline `doctor` diagnostics and compatibility tests for earlier public plugin interfaces. Live VC 1878 checks passed 1.73M runtime shadow and canary comparisons with `0` mismatches and matched the unpatched save with zero new errors; two-PC multiplayer retesting is pending.

## v0.5.6 · 2027-01-01

For Steam Victoria 3 1.15.3 on Windows x64. Standard `v0.5.5` installations can update automatically. If you still use `v0.5.4`, [install the full ZIP manually](../../README.en.md#upgrading-and-uninstalling) so the framework is included.

- **Tooltip stability.** To address a possible cause of the crash in [#30](https://github.com/NoFires/victoria3-performance-improvement/issues/30), single-player and multiplayer now refresh the full widget tree and clear the cache used to skip that work while a tooltip is open. This reduces the risk of retaining a reference to an expired timed modifier. Idle refresh intervals are unchanged when no tooltip is open. The reporter’s save was unavailable, so a retest on that save is still needed.
- **Single-player investment estimates.** [PR #20](https://github.com/NoFires/victoria3-performance-improvement/pull/20) prepares goods data up front to reduce copying when an estimate already has valid orders and needs no breakdown. Order generation, detailed estimates and multiplayer keep the previous behavior.

## v0.5.5 · 2027-01-01

For Steam Victoria 3 1.15.3 on Windows x64.

**Upgrading from `v0.5.4`**. The standard ZIP now includes `V3Performance/V3ModFramework.dll` for a total of ten files. The old updater skips the framework. The game will still launch, but please [install the complete ZIP manually](../../README.en.md#upgrading-and-uninstalling) once. Source-built plugin installations skip standard ZIP updates.

- **Wartime crashes.** Regular, formation and supply pathfinding check routes before writing results. Supply routes also check port connections. Naval battle models clear cached updates when the fog-of-war object changes and use native refreshes on invalid data. The cause of the [RA crash in #27](https://github.com/NoFires/victoria3-performance-improvement/issues/27) remains unconfirmed. If it recurs, follow the [troubleshooting guide](TROUBLESHOOTING.md) and share your actions, the exception code and the call stack.
- **Plugin compatibility.** By default, the framework loads compatible plugins installed manually in `plugins`. To scan enabled mods’ `native` folders, set `scan_enabled_mods=1` under `[discovery]` in `binaries\V3ModFramework\framework.ini`. Set `V3PERF_MOD_FRAMEWORK=0` to disable the framework.
- **Investment evaluation.** Following [the Freight report in #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26), investment evaluation falls back to the game if a relevant price function entry point changes after initialization. [Benchmark tools](BENCHMARKING.md) can compare runs across game speeds.
- **Simulation.** State trade reuses goods buffers in both serial and parallel stages. Employment updates narrow the search by building and profession. Dense goods tables use AVX2 or SSE2 depending on CPU support. AI actions are selected in batches, and investment priority calculations wake workers on demand.
- **Multiplayer and testing.** The new state trade, employment and AI optimizations default to on for single-player, hosts and clients. Two-PC verification is pending. The [120-day war save comparison](RESULTS.md#v055-wartime-regression) matched the simulation reference with no changes in errors. A fresh RA 10.9 game reached July 1836. The original crash save was unavailable. The [pre-merge PR #28 measurements](RESULTS.md#v055-pre-merge-single-player-comparison) cover single-player only.

## v0.5.4 · 2026-12-30

For Steam Victoria 3 1.15.3 on Windows x64. The standard ZIP expands from 6 to **9 files** with built-in chain forwarding and bilingual one-click Steam launch scripts.

> **Important notices & maintenance cadence**
> - **Slower update cadence:** With `v0.5.4` complete, the author's recent optimization ideas are mostly tapped out. **Updates will be less frequent going forward**, focusing mainly on maintenance, major game-version adaptation and community-reported bug fixes.
> - **Auto-update is ON by default:** `Play.exe` checks GitHub Releases silently in the background (zero networking in game DLLs, ≤ 4 s total probe budget, offline launches never block) and atomically swaps the 9 allowlisted files after the game exits. Opt out with `--no-update` (or `-no-update`) **before `--`** in Steam launch options, `V3PERF_NO_UPDATE=1`, or `auto_update=off` in `V3Performance/update_config.txt`. **All multiplayer players must stay on the same version.**
> - **Steam one-click scripts:** Adds `V3Performance/Setup_Steam_Launch.cmd` and `V3Performance/设置Steam一键启动.cmd`. Close Steam first; the script backs up `localconfig.vdf.v3perf.bak`, preserves existing launch args, and supports one-click restore.
> - **Anti-tearing:** Enable **VSync** in Victoria 3 graphics settings to avoid screen tearing during Speed-5 transitions.

- **Background auto-updater and bilingual Steam launch scripts (9 files).** Native WinHTTP (`System32`, redirects disabled) probes env proxy (`HTTPS_PROXY`/`HTTP_PROXY`/`ALL_PROXY`) → Windows system proxy → direct → `127.0.0.1:{7890,7897,10808,10809}` (`200 ms`). Enforces official GitHub host allowlists, `1.15.3` match, `BCrypt` SHA-256 verification against `SHA256SUMS.txt` (archive and members), zip-slip/ZIP64 rejection, `.update_backup/` backup, 9-file atomic replacement on exit (never touching `version_orig.dll`, `chain_dll.txt`, or `update_config.txt`), full rollback, and `V3Performance/updater.log`. Ships `Setup_Steam_Launch.cmd`, `设置Steam一键启动.cmd`, and `setup_steam_launch.ps1` (VDF parser, BOM-safe UTF-8, running-Steam guard, `%command%` wrapper preservation).
- **Stage B smoothness, zoom streaming and war response.** `tex_upload_pace` (`0x3c89120`, default `24 MiB/16 ms` or `6`/16 ms, `V3PERF_TEX_UPLOAD_BUDGET_MB=0` disables) cuts zoom-burst upload time by **`-51.6%` (`326.54 → 158.07 ms`) / uploads `-65.9%` (`246 → 84`)**. `pace` uses a smooth EWMA ramp (`>= 16 ms`), single-player `QS_ALLINPUT` wake, `yield=256`, and retains `50/150 ms` idle defaults (`frames_rendered` `2,819 → 1,638`, `-41.9%`). `diorama_opt` adds 10% hidden-side hysteresis and fixes `logic+0x08` (`CDate`); `marker_diff` drops threshold `8 → 0` (`119 → 85,937` hits, **`722×`**); `military_cache` expands from `4 → 7` `0x2315890` bindings plus `logic+0x08`. Adds `formation_astar_fast` (`0xcbff00`, `891/891` shadow `0` mismatch), `navy_ai_prep_fast` (`0x167e0f0`, `15,782/15,782` shadow `0` mismatch), and missing `supply_astar_fast` callers (`0xcc145d`, `0x1558183`, `self+0x28=0`).
- **Physical 16 GB laptop verification and direct-launch `mimalloc` fix.** Calling `v3::memory::prepare_environment()` in `version.cpp` `DllMain` (`kActivateByEnv`) plus `V3ApplyMemoryDefaults()` restores `mem_ready=1`, `(0, 10, 100)`, `aband=1`. On the 14C/20T 16 GB laptop (VC 1878 60d auto Clean Release, `SAV0103`, disk settings untouched), steady `Private Bytes` hit **`14,377.7 MiB`** (`-1.20 GiB` vs `v0.5.1`, `~-3.90 GiB` vs `v0.5.0`), autosave peak hit **`15,305.4 MiB`** (`-1.92 GiB` vs `v0.5.1`, inside 16 GB RAM), `WS` `3,309.8 / 3,612.0 MiB`, and `pf_60d` **`359,704`** (`-22.8%` vs pre-fix `466,003`, `-9.1%` vs `v0.5.1`). See [RESULTS.md](RESULTS.md).
- **Multiplayer sync tightening, public-net transfer and Release Debug logs.** Pure vanilla `1.15.3` (`V3PERF_ACTIVE=0`) hit native `55:MilitaryFormations` OOS after **`25 s` (day 7, `1878.10.8.12`)**. Four-way `seed_trace` (`593/593`) and PE `0x147fa50` analysis showed `pool_rebalance` (`12,6 → 14,4`) deterministically shifted `[pool+0x648]+1` chunk boundaries (`15` vs `13` vs `11`), hitting the same 7-category OOS at `tick=3288 (1881.1.1.6)`. `v0.5.4` defaults `pool_rebalance` **OFF** (`V3PERF_POOL_REBALANCE=1` SP opt-in) and restricts `trade_grain`/`ai_lpt` to SP, restoring **`3,323` ticks (`830.75` days / `22.6` min, `>118×` vanilla game days)** in sync. Release `join_transfer` enables `due()=16 ms` polling, `5 → 1 ms` sleep and `chunk <= 491,520 B` / `sim 2 → 3` (`V3PERF_MP_NET_OPT=0` disables; vanilla `0x3670689` already sets `NetTick` to `ABOVE_NORMAL`). Release `v3perf_error.log` adds `ram_total_mb`/`ram_avail_mb`/`low_mem_mode`/`cpu_logical`/`cmd_taskthreads`/`env_overrides` (26 keys), 32-entry `oos_diff` (`+ (+N_more)` + `cnt_mismatch`), `[diag_sync]` (with `first_diff_h`), `[diag_runtime]` `last_h`/`gen`, `[diag_mp_modules]`, `[diag_net_opt]` and 8-entry `discon`. Bug report template updated to request both host+client logs, `oos/` and `updater.log`.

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
