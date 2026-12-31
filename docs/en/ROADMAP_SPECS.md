# Roadmap and engineering specifications

[简体中文](../ROADMAP_SPECS.md) | **English** · [Home](../../README.en.md)

These proposals target `victoria3.exe` 1.15.3 (`e7fe351a...`). Review status appears with each proposal. Stage M3B still needs a separate protocol review. All work must meet the three core requirements, engineering standards and submission checks in the [contribution guide](CONTRIBUTING.md). See the [architecture](ARCHITECTURE.md) for shipped features and the [engine notes](ENGINE_RE_NOTES.md) for build-specific details.

## 1. Weekly stalls, phase 2 — `W8-INV-SCORE`

### 1.1 Remaining cost of autonomous investment scoring

`queue_eval_fast` (bit 61) cut time in `0x0918e00` from 28.28 s to 2.12 s (13.3×). In *[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* 2009, the `HandleAutonomousInvestment` task (profile key `0x5c73650`) still spent about 8.27 s outside `0x0927dd0`. In *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* 1878, `0x167fca0` took about 9.1 s of wall time and `0x164d390` consumed about 11.36 s of CPU time.

Workers under `0x167fca0` frequently call `0x09649b0` and `0x08c60a0` **outside the scope of `0x0918e00`**. The path runs through `0x167f6b0 → 0x166afe0 → 0x166b2d0 → 0x164d390` and also reaches the calls via `0x166cae5`.

- At `0x164d731`, the chain is `0x8c6540 → 0x09649b0(owner, btype, state) → 0x08c60a0 × 2`.
- At `0x164d75a`, `0x16a8420` walks all foreign investors at `owner+0x300` and calls `0x09649b0` for each.

The current `queue_eval_fast` activates `tl_scope` only inside `0x0918e00`. The workers therefore fall back to the original O(Q) or O(B) linear scans. During `0x167fca0` the queues are read-only. There are no `0x08f78f0` state flips, pushes, pops or reallocations. Each worker writes only to its own disjoint candidate slots.

### 1.2 Two-step plan (Gate 1 passed)

**Step 1. Measure the cost in a profiling build.** In `queue_eval_fast.cpp` under `#ifdef V3_PROFILE`, time the ungated fallback paths in `on_08c60a0` and `on_09649b0` with QPC. This needs no new hooks and leaves release builds unchanged. Use `wall_profile` with `V3PERF_INNER_HOOKS=1` and the probes `inner_08e3930`, `inner_167fca0`, `inner_166b2d0` and `inner_164d390`. Separate queue scan cost (A) from arithmetic inside `0x164d390` (B) and `0x166b2d0` (C).

Release v0.4.2 already collects `ungated_08c60a0_calls`, `ungated_09649b0_calls` and `ungated_0dda1c0_calls` in `QevDiagSnapshot`. Player logs also include `inv_167fca0_ms` in daily telemetry. Use these existing measurements to establish call volumes and timing.

**Step 2A. If scans dominate, add a read-only worker fast path keyed by `score_epoch`.** Target `0x167fca0(void* pool_rcx, int32_t mode_edx)` in single-player only (`[base+0x5c9d578] == 0`). The review requires both safeguards below.

1. On entry, call `g_score_epoch.fetch_add(1, acq_rel)` before `g_score_depth.fetch_add(1, acq_rel)`. On exit, decrement `g_score_depth` before incrementing `g_score_epoch` again. Workers may use a separate `score_epoch` slot only when `!tl_scope.active() && g_score_depth.load(acquire) == 1 && mp_flag == 0`. Fall back immediately on reentry or concurrency with `depth > 1`. Never enable `0x0dda1c0`, `0x1867ba0` or `0x08f72b0` outside `0x0918e00`.
2. Both `src/performance/profiling/wall_profile.cpp` and `src/performance/diag/mp_gui_diag.cpp` can own `0x167fca0`. Share a callback or enforce mutually exclusive ownership to prevent a second `MH_CreateHook`.

**Step 2B. If arithmetic dominates,** profile frequent scalar queries in `0x164d390` (`0x1653190`, `0x148aa40`, `0x67f9d0`, `0x67c1e0` and `0x2c55170`). Check for redundant incremental recalculation when `0x167fca0` runs with `mode==2`.

### 1.3 Verified 24-byte PE signatures for W8-INV-SCORE (13 of 13)

| RVA | Role | Verified entry bytes |
|---|---|---|
| `0x167fca0` | Parallel investment candidate scoring | `488bc4488958208950104889480855565741544155415641` |
| `0x167f6b0` | Parallel work item callback | `48895c240848896c2410565741564883ec30498bf84c8bf2` |
| `0x16bc650` | Filtered parallel dispatch for `mode==2` | `48895c240848896c2410488974241848897c242041564881` |
| `0x16bc800` | Full parallel dispatch | `48895c240848896c2410488974241848897c242041564881` |
| `0x166afe0` | Outer candidate evaluation | `40535657415641574881ec900100004d8bf1498bd8488bf9` |
| `0x166cb90` | Secondary candidate evaluation branch | `48895c2418488954241055565741544155415641574881ec` |
| `0x166b2d0` | Per-country or per-investor scoring loop | `488bc448895808488950105556574154415541564157488d` |
| `0x164d390` | Building profitability and queue occupancy | `48895c24084c894c24204c89442418895424105556574154` |
| `0x16a8420` | Aggregate foreign investors’ queue occupancy | `48895c24104889742418574883ec20488b9900030000488b` |
| `0x08e3930` | Main autonomous investment flow | `48895c2410555657415641574883ec60410fb64028498bf0` |
| `0x08e3df0` | Autonomous investment helper | `40534883ec20448b8170020000488bd941ffc04489817002` |
| `0x09292a0` | Autonomous investment postprocessing | `48895c240848896c24184889742420574881ec7001000048` |
| `0x09bbbc0` | `HandleAutonomousInvestment` implementation | `4c8bdc4d89431849894b085641544881ece80000004c8b02` |

## 2. Multiplayer Stage M2 — `mp_resync_guard`

### 2.1 State carried between sessions

The single-player check `[base+0x5c9d578] == 0` protects stateful optimizations in v0.4.2, but there is no common reset across the session lifecycle. Loading a save, returning to the main menu, joining a running game, resynchronizing after an out-of-sync (OOS) event or switching between single-player and multiplayer can leave stale state.

- Global tables such as the `SRWLOCK`-protected shadow tables in `pop_set_fast` face an ABA risk if another save reuses heap addresses and low ID bits.
- Worker threads retain their `thread_local` caches and epochs across sessions.

### 2.2 Lifecycle hooks

All six 24-byte signatures have been checked. None overlaps a Stage M1 or v0.4.2 hook. The proposal uses five primary sites and keeps one host-only alternative.

| Symbol | RVA | Verified entry bytes | ABI and trigger |
|---|---|---|---|
| `NGameState::SetAccessToDestroyed` | `0x36af7a0` | `40534883ec2065488b042558000000bb705b000048031880` | `void()` during teardown and inside `SaveMgr_Load` at `0x3689783`. |
| `NGameState::SetAccessToInitialized` | `0x36af6f0` | `40534883ec2065488b042558000000bb705b000048031880` | `void()` during initialization of a new or loaded game (`0xafc7b9` and `0x368981a`). |
| `SaveMgr_Load` | `0x3689710` | `48895c24104c8944241856574154415641574881ecf00000` | `bool(mgr, path, cb)` around the load operation. Reset before and after the call. |
| `CStartOOSResyncCommand::Execute` | `0x2ddf700` | `48895c24085556574154415541564157488d6c24d94881ec` | `void(cmd)` at OOS resync on both host (`mp==2`) and client (`mp==1`). Prefer this over the host-only site. |
| `OOSResyncReset` (alternative) | `0x2de9c50` | `48895c2408574883ec2066c781d00000000001488bd980b9` | `void(sync_mgr)` on the host only at `0x2ddf805`. |
| `CHotJoinSyncCommand::Execute` | `0x2ddd900` | `4c8bdc49895b0849896b1849897320574881ec8000000048` | `void(cmd)` on hot join synchronization. Reset before and after the call. |

### 2.3 Session generations and two-level cleanup (Gate 1 lock ordering)

Clearing only the calling thread's TLS leaves stale data on other workers. Add `alignas(64) std::atomic<uint64_t> g_session_gen{1}` in `session_reset.hpp` and invoke `reset_all_caches()` at the five primary sites.

1. **Advance the generation** with `g_session_gen.fetch_add(1, acq_rel)`.
2. **Clear global state synchronously.** Use only atomic writes or the patch's own leaf locks. Never acquire a game lock.
   - `pop_set_fast` (60) clears each `.map` under its own leaf lock, `g_ig_table->lock` or `g_mov_table->lock`.
   - `supply_astar_fast` (58) increments `g_updateai_epoch`.
   - `state_trades_fast` (49) increments `g_scope.trade_epoch`.
   - `military_gui_cache` (42) increments `sel_epoch`.
   - `pace` (32, 52, 53) increments `cmd_epoch` and uses atomic flags to reset `WarmupTracker`, `last_dispatch_qpc`, `dispatch_seq/completed_seq` and `pacing_armed`.
3. **Clear TLS lazily on each thread.** At entry to each of the nine modules below, run `if (tl_seen_gen != cur_gen) { tl_seen_gen = cur_gen; reset_tls(); }`.
   - `astar_fast` (43), `supply_astar_fast` (58), `migration_commit_fast` (50), `queue_eval_fast` (61), `state_trades_fast` (49), `migration` (11, 45), `military_gui_cache` (42), `map_diorama_opt` (40) and `gui_update_fast` (53).
   - For `queue_eval_fast` advance all five `tl_scope` generations and clear indexes and memoized values.

**Multiplayer policy for the 27 default bits**

| Group | Features | Policy |
|---|---|---|
| 4 unrestricted | `wait` (2), `release_short_label` (33), `yield_fast_skip` (38), `fast_isqrt` (36) | No multiplayer check at `0x5c9d578`. |
| 19 Tier 1 | `copy_slots`, `modifiers`, `pricing_grain`, `market_grain`, `construction_grain`, `diplomacy_fast`, `map_diorama_opt`, `marker_diff_fast`, `military_gui_cache`, `astar_fast`, `pop_qual_fast`, `migration_direct_lookup`, `state_trades_fast`, `migration_commit_fast`, `cnpm_fast`, `market_delta_fast`, `supply_astar_fast`, `pop_set_fast`, `queue_eval_fast` | Keep `[base+0x5c9d578] == 0` until M2 cleanup is in place and real two-machine tests show zero OOS events. |
| 4 Tier 2 | `smart_pace` (32), `adaptive_pace` (52), `gui_update_skip` (53), `compact_save` (21) | Keep single-player only. Discrete UI updates risk tick skew, and save buffers can interact with network hot join streams. |

## 3. Multiplayer Stages M3A and M3B

### 3.1 Stage M3A — `mp_join_fast` for unmodified clients (Gate 1 passed)

The design targets faster lobby joins and hot joins without requiring clients to install the patch.

1. **Compress faster on the host.** Hook zlib's `deflateInit2_` at `0x424db70`. The engine wrapper at `0x3ba7780` forces `method=8, windowBits=-15, memLevel=9, strategy=0`. Set `level = 1` (`Z_BEST_SPEED`) only in the TLS scopes of `HostHotJoin_Save` (`0x2de35e0`) and `HostHotJoin_PackSend` (`0x2de3870`). Preserve raw RFC 1951 DEFLATE streams for unmodified clients using `inflateInit2_` at `0x424b420`. A compatible `libdeflate` implementation is a possible later alternative.
2. **Cache a compressed save for the same game instant.** Between `HostHotJoin_Save` and `HostHotJoin_PackSend`, key an L1 host cache of `join_save_{}` ZIP bytes by `(save_date, checksum, uncompressed_len, sha256)`. Reuse them for simultaneous joins or reconnects at the same instant to avoid repeating serialization and single-threaded compression.
3. **Respect packet limits and poll faster only during transfers.** The review sets the following constraints.
   - In `GetTransferConfig` (`0x3668d60`), do not bypass `0x3668e75` to force 1,024,000 bytes. That exceeds the 524,288-byte (`0x80000`) limit at `0x3b6cc68`. Cap `filechunksize` at **491,520 bytes (`0x78000`)** and increase `simultaneouschunks` as appropriate.
   - For `CJominiFastFileTransfer` (`0x4aabd88`), retain standard 1 KiB (`0x400`) chunks for unmodified peers. Raise the current 256-chunk burst limit per tick at `0x3667ea0` via a function hook. Avoid raw `.text` byte patches.
   - When `*(int32_t*)(base + 0x544cf90 + 0x5c) > 0` or an atomic count maintained by `FTMgr_Create` and `FTMgr_Remove` shows active transfers, reduce the polling interval at `0x3677430` from 83.33 ms to 4–8 ms and clamp the 5 ms sleep in `pace.cpp::on_sleep` (`0x3677837`) to 1 ms. Restore normal polling and sleep when idle to avoid extra CPU use.
4. **Share hooks with Stage M1.** `mp_gui_diag` already owns `0x366bae0`, `0x3695090` and `0x3b6cb60`. Use `set_xfer_start_observer`, `set_hotjoin_ser_observer` and `set_steam_send_observer` respectively. Do not call `MH_CreateHook` twice for a site.

#### Verified 24-byte PE signatures for Stage M3A

| Symbol | RVA | Verified bytes |
|---|---|---|
| `deflateInit2_` | `0x424db70` | `4053574154415641574883ec20488b84248000000041bf01` |
| `EngineDeflateWrap` | `0x3ba7780` | `4056574881ecb800000033ffc744243858000000b8020000` |
| `HostHotJoin_Save` | `0x2de35e0` | `48895c2408488974241855574156488d6c24b94881ec0001` |
| `HostHotJoin_PackSend` | `0x2de3870` | `48895c2410488974241848897c2420554154415541564157` |
| `SaveMgr_Save` | `0x3689550` | `48895c241848897424204889542410574154415541564157` |
| `ClientJoin_Tick` | `0x2de4c20` | `48895c2418555657488d6c24b94881ec90000000488bd933` |
| `ClientFT_Callback` | `0x2de6ae0` | `488bc44889580848897018488978205541564157488da838` |
| `ClientHotJoin_Apply` | `0x2de5760` | `488bc448895808488970104c89401855574156488d68d848` |
| `GetTransferConfig` | `0x3668d60` | `48895c240848896c2418565741564881ec800000008be945` |
| `InitTransferCfg` | `0x3668990` | `48895c2410488974241855574156488d6c24b94881ecd000` |
| `FTMgr_Remove` | `0x366c030` | `48895c24084889742418574881ec80000000488bf2488bf9` |
| `NetTick_3677430` | `0x3677430` | `48895c24185556574154415541564157488bec4881ec8000` |
| `SteamMaxPktCheck` | `0x3b6cc68` | `4181f9000008000f86c30000004c897d20488d4550488945` |

### 3.2 Stage M3B — local save reuse and delta synchronization (separate Gate 1 protocol review pending)

This proposal targets 50–250 MB multiplayer saves after M1, M2 and M3A are stable. Both endpoints must have V3Performance installed to use it.

- **Index by content.** Index all `.v3` files under `<User Documents>\Paradox Interactive\Victoria 3\save games\` by SHA-256. This identifies identical saves or earlier baselines regardless of filename or autosave slot.
- **Negotiate support.** If the peer lacks the patch or fails to respond within 300 ms, fall back to the standard full `join_save_{}` ZIP transfer.
- **Reuse or reconstruct.** If the client already has `target_sha256`, send only a small reference. If it has a recent `base_sha256`, send a compressed delta with the magic header `V3P_DLT1`. After reconstruction in `ClientFT_Callback` (`0x2de6ae0`), the client must verify `target_sha256` before passing a byte-identical original ZIP to `0x3ba91a0` (`inflate`). Request the full transfer on any verification failure.

## 4. Interactive GUI verification harness

Observer-mode benchmarks miss repeated panel changes, complex tooltips, camera zoom and clicks across countries. These interactions need dedicated regression tests for `military_gui_cache`, tooltip invalidation under `gui_update_skip`, `tooltip_bypass` and silently dropped multiplayer clicks.

### 4.1 Visible-window stress tests

**Setup.** Run a visible DX11 window as a major power such as Great Britain or a major belligerent. Disable observer mode. Leave `V3PERF_TEST_TRACE` unset to exercise the normal player logging path.

**Scripted actions**

1. Repeatedly open and switch between military formations (`0x1a86640/720/810/aa0`), construction, markets, politics, interest groups and diplomacy.
2. Hover continuously over state building lists, fronts and sea nodes to exercise `gui_ctx+0x1c4 > 0` and `tooltip_bypass`. Check that tooltips update without stale content or hangs.
3. Zoom from the global map into dense cities and straits and back out. Check that the map rebuild skip count (`map430_skips`) stops increasing immediately on zoom-in. Confirm same-frame 3D restoration and inspect screenshots for missing or untextured models.
4. Toggle frequently between Speed 5 and pause. Use `WM_NULL` probes to check that main-thread message latency stays below 50 ms.

**Acceptance checks using the exit snapshot in `v3perf_error.log` and the process result**

- Exit code 0 and no `runtime_crash`, `astar_fallback_detected` or `mimalloc_opts_mismatch` events.
- No `gfx` stalls in `[diag_freezes]`, or at minimum no alerts for stalls of 1,500 ms or more.
- Positive `gui_hits`, `gui_upd_runs` and `gui_upd_skips` counts, plus a positive tooltip maximum (`tt_max` in `[diag_gui_pace]`, with the daily `tooltip_max` field logged as `tt`).
- In multiplayer or LAN tests, no unexpected drops in `ClickDropEntry` and zero OOS events.
- A regular-expression scan finds no personal user paths or plaintext Steam IDs.
