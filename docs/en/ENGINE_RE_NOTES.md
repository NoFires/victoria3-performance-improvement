# Victoria 3 1.15.3 engine reverse engineering notes

[简体中文](../ENGINE_RE_NOTES.md) | **English** · [Home](../../README.en.md)

These notes summarize static analysis and runtime observations of the Windows x64 executable for Victoria 3 `1.15.3`. They cover verified addresses, structure offsets, calling conventions, lock ordering, approaches ruled out, and benchmark methodology. All executable addresses are relative virtual addresses (RVAs) calculated from the preferred image base `0x140000000`.

## 1. Target executable and validation

| Property | Verified value |
|---|---|
| Executable | `victoria3.exe` (Steam, Windows x64, `1.15.3`) |
| File size | `100,431,480` bytes |
| SHA-256 | `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25` |
| Preferred image base | `0x140000000` |
| Calling convention | Microsoft x64 ABI, first four integer arguments in `RCX, RDX, R8, R9`, 32 bytes of shadow space |
| Hook validation | `V3Run()` checks the file size and SHA-256 first. Verify exact byte signatures at every MinHook entry point and critical call site before installing hooks. New modules require **24-byte** entry signatures. Reject the hook on any mismatch. |

## 2. Verified global state, structure offsets, and subsystem RVAs

### 2.1 Global pointers and multiplayer roles

| RVA or object | Meaning and verified offsets |
|---|---|
| `0x5c9d578` | **Multiplayer role byte**, verified at `0x0f9ed4d..0x0f9ed77`. Values are `0` for single player, `1` for client, and `2` for host. Most simulation optimizations and pacing logic require a relaxed atomic load to return zero. |
| `0x5c70d70` | Global `app` pointer. `[app+0x588] == 4` means a game is in progress. The client list at `[app+0x568]` has length at `+0x574` and **requires the lock at `[app+0x590]`**. `[app+0x608]` points to `logic`. |
| `logic` (`[app+0x608]`) | `+0x08` holds the current game time as an `int32_t` count of `CDate` hours. Each tick advances **6 hours**, or four ticks per game day. `+0x70` holds the `int32_t` speed index (`0..4`, with `4` for Speed 5). `+0x150` holds the `uint8_t` flag `first_start_pending`. `+0x108` and `+0x114` hold the command sequence array `uint32_t* serial` and its length. The path `0x1097ed6 -> 0x14795b0 -> 0x1465710` executes `lock inc dword ptr [rax+rbx*4]`. |
| `0x5c70d28` | Global pause object `pause_obj`. `[pause_obj+0x20] == 0` means the game is unpaused. |
| `0x5c9d6db` | Global simulation flag. A nonzero byte means the simulation is running. |
| `0x5c9d6c0` | Command queue pointer. Counters at `+0x0c`, `+0x24`, and `+0x6c` indicate whether the queue has drained. |
| `0x5c45ae8` | Global `CGameSynchronizationManager` pointer. `+0x80` holds `uint32_t sync_tick`, `+0xc8` holds `uint8_t already_dumped`, and `+0xd0` is the one-shot latch for an out-of-sync (OOS) dialog and dump. It suppresses repeat dumps **without stopping the simulation or disconnecting players**. |
| `0x5c44c68` | `int32_t MP_LAG_TICKS_BOUNDS`, the maximum lag in ticks the host permits a client. |
| `0x544cf90` | Global `CJominiFileTransferManager`. The `int32_t` at `+0x5c` counts active file transfers. |
| `0x5c403cd` / `0x543a574` | Render thread's world-lock request flag and render demand flag. The fast path at `0x147be00` checks both. |
| `0x5436bb0` / `0x5beb4c0` | Built-in mimalloc options table and global commit counter. Each entry occupies 32 bytes. Indices `3/15/23` correspond to `eager_commit`, `decommit_delay`, and `segment_decommit_delay`, respectively. |

### 2.2 Scheduling, frame pacing, world lock, and UI

| Subsystem | RVA | Behavior and key details |
|---|---|---|
| Task queue | `0x3e1f510` / `0x3e1f700` / `0x237d440` | Batch notification (`notify_batch`), slot wakeup (`signal_slot`), and task wait (`wait_task`). The task allocator vtable is at `0x4b30798` (`0x3e22c40` / `0x3e22d80`). |
| Voluntary lock release | `0x147bb50` / `0x147bc0b` / `0x147bcd0` / `0x147be00` | RAII constructor, `MinLockTime` check, destructor, and `render_if_needed`. Across 11 call sites, most observations during the 120-day test showed `enabled=0, limited=1`. |
| World lock | `0x36af840` | The engine's main reader-writer lock. Acquired by `ExecuteGameCommand` (`0x1097d23`), hot-join serialization (`0x36950c9`), save loading (`0x3689710`), and `on_graphics` (`0x23dc8b0`). |
| Command execution | `0x1097c70` | `ExecuteGameCommand(cmd, id, nested)` first checks validity via `cmd->vt[+0x18](cmd)` at `0x1097cfc`. A zero return **silently skips both lock acquisition and execution**. Only successful execution increments `serial[0]` at `0x1097ed6`. To detect dropped multiplayer clicks, `pace.cpp` compares `serial[0]` before and after execution. Never call `vt[+0x18]` a second time. |
| Session loop | `0x3677430` | At `0x3677467`, the loop polls `[rdi+0x3e8]->vt[+0x18]()` at `[0x4b32080] = 0.083333 s` (12 Hz). At `0x36777b4` it calls `0x3672b50` to process queued commands. At `0x36777e4` it calls `0x3660f70` to signal the network condition variable. At `0x3677832` it calls `0x6c2360` to sleep for `1 ms` if time since last activity is `< [0x4b32088] = 0.1 s`, otherwise `5 ms`. |
| Pacing and rendering | `0x0f9ecf0` / `0x23dc8b0` | `on_poll` returns to `0x0f9d874` and reads the progress counter at `p+0xd8` and pending flag at `p+0x10a`. `on_graphics` returns to `0x36ace86`. |
| GUI widget tree | `0x38cfe00` / `0x38d6550` | Main `gui_update_fast` entry (return address `0x239e88d`) and two tree traversals (return addresses `0x38cfe8b` and `0x38cfeae`). The tooltip count is at `gui_ctx+0x1c4`, focus pointers at `+0x110/+0x698`, and `dirty_150` flags at `+0x448->+0x150->+0x58/+0x60`. Restore the original 16-bit visit stamp at `+0x4bc` when skipping both traversals. |

### 2.3 Economy, construction, population, AI, and map

| Module | Key RVAs | ABI and data structures |
|---|---|---|
| `queue_eval_fast` | `0x0918e00`, `0x08f78f0`, `0x0dda1c0`, `0x1867ba0`, `0x08c60a0`, `0x09649b0`, `0x08f72b0` | `0x0dda1c0` writes the 16-byte `DdaOut16 {i32 f00, i32 f04, i64 f08}`. **Only the low 40 bits of `flags_r9` are valid. Mask off the upper 24 bits of stale stack data with `& 0xFFFFFFFFFFULL`.** `0x08f78f0` toggles the validity byte at `entry+0x40` (returns to `0x096e8ba` / `0x096ea8d`). `0x08c60a0` scans `[queue+0x60]` (length `i32[+0x6c]`, stride `0x48`). At `0x09649b0`, the domestic branch sums `inv+0xba0` and `inv+0xb28`. The foreign branch uses FNV-1a over four little-endian bytes to query the Robin Hood table at `inv+0x290` (`mask=i32[+0x29c]`, `max_probe=u8[+0x2a0]`, stride `0x28`). The jump table for `0x08f72b0` is at `0x08f76e0`. Fall back to the original routine for `f04` outside 0..6. |
| `state_trades_fast` | `0xde08e0`, `0x941960`, `0xdd6260` | Within `UpdateStateTrades`, `0xdd6260(state, out, good)` writes `*out` and returns `out` in `RAX`. |
| `market_delta_fast` | `0x10434d0`, `0xc89450` | Market goods delta calculations at call sites `0x1043329` / `0x1043dfd`. Preserve signed 64-bit fixed-point overflow and clamping behavior exactly. |
| `migration_commit` | `0x15997f0`, `0x14ecae0`, `0x14ef070` | Market traversal, state-level migration commits, and share calculation. |
| `cnpm_fast` | `0xe5edd0` | Cultural and political movement evaluation (returns to `0xe5c324`). Verify that the executable's TLS index is zero before reading the host TLS block. |
| `pop_set_fast` | `0x0fb4c60/e10`, `0x0e65b10/cd0` | Add and remove pops in interest groups and political movements. A shadow index replaces the linear search during removal with an `O(1)` swap with the last element. |
| `astar_fast` / `supply_astar_fast` | `0xCBEE30` (passability helper `0x1528450`), `0x165c4c0`, `0x16e1e40`, `0x0cbe060/4a0/e30`, `0x0cc14c0` | Land and naval strategic A* and the two supply A* variants. Cache passability and routes within `UpdateAI`. |
| `map_diorama_opt` / `military_cache` | `0x282a600`, `0x28a3ec0`, `0x28b81a0`, `0x1a86640/720/810/aa0`, `0x2314460`, `0x231b270` | Main map update, naval battle and distant object rebuilds, four uncached military panel bindings, and their invalidation points. |

### 2.4 Stage M1 diagnostics

The following 12 `mp_gui_diag` hook sites were verified against `1.15.3`.

| Hook | RVA | Verified 24-byte entry signature | ABI and data structures |
|---|---|---|---|
| `pdx_log` | `0x3e560f0` | `48895c240848896c24104889742418574881ec8000000049` | `void(file, line, cat, level, PdxStringView*)`. Layout of `PdxStringView` is `{+0x00 ptr, +0x08 u32 len, +0x0c u8 not_null_term}`. |
| `oos_detected` | `0x2ddfc10` | `48895c2408488974241848897c242055488bec4883ec6048` | `void(ctx)`. Reads the latch at `[0x5c45ae8]+0xd0`. |
| `oos_dump` | `0x2de95a0` | `48895c24104c894424185556574154415541564157488d6c` | `CheckAndDumpOOS(mgr, remote, meta)`. Local array at `mgr+0x08/+0x14`, remote array at `remote+0x00/+0x0c`, category names at `mgr+0x50/+0x5c` (32-byte MSVC `std::string` with small-string optimization, heap pointer when `cap>15`), tick at `mgr+0x80`, and dump flag at `mgr+0xc8`. |
| `nakama_fin` | `0x3b6f790` | `48895c240848897424185557415441564157488d6c24c948` | `CNakamaNetContext::FinishDisconnect(net_ctx)`. |
| `nakama_handle` | `0x3b7a3f0` | `48895c2408488974241855574156488d6c24b94881ec9000` | `HandleDisconnection(evt)`. Read `int32_t state = *(evt+0x08)`. Bytes 11–14 are `55 57 41 56`. |
| `steam_p2p_fail` | `0x3b6d780` | `48895c2410488974241848897c2420554154415541564157` | `void(ctx, err)`. The SteamID at `*(u64*)(err+0x00)` is logged only as a hash. The error code is at `*(u8*)(err+0x08)`. |
| `mp_host_gate` | `0x0f9eb50` | `48895c241048896c241856574154415641574883ec504c8b` | `uint8_t(sync_mgr)`. A return value of 1 at `0x0f9ec6e: setge bl` blocks game progress. **Never traverse `[app+0x568]` without the lock.** |
| `sess_cmd_exec` | `0x3672b50` | `488bc488501048894808555356574154415541564157488d` | `uint8_t(session, flag)`. Executes queued multiplayer commands. `0x3673496` logs invalid-command OOS events. |
| `hotjoin_ser` | `0x3695090` | `48895c2408488974241048897c24185541564157488d6c24` | `uint8_t(self, out_buf)`. Serializes hot-join and shared saves while holding world lock `0x36af840` (acquired at `0x36950c9`). |
| `xfer_start` | `0x366bae0` | `48895c2408488974241848897c2420554154415541564157` | `void*(mgr, info)`. Creates a file transfer. |
| `steam_send` | `0x3b6cb60` | `48894c24085541544155415641574881ecf0000000488d6c` | `uint8_t(ctx, peer, data, u32 size, u8 reliable)`. When the buffer is full, retries with `Sleep(1)` at `0x3b6ce86` / `0x3b6d142`. |
| `inv_score_167` | `0x167fca0` | `488bc4488958208950104889480855565741544155415641` | `uintptr_t(pool, i32 mode)`. Measures autonomous investment scoring time. Install only when both `timing` and `wall_profile` are disabled. |

### 2.5 Lock ordering and multiplayer disconnects during stalls

Neither `CNakamaNetContext` nor `CSteamNetContext` directly acquires the world lock at `0x36af840`. The session loop at `0x3677430` does acquire it at `0x1097d23` through `0x3672b50 -> 0x1097c70`.

Long weekly updates, main-thread UI traversals at `0x38cfe00`, and host-side hot-join serialization at `0x3695090` can hold that lock long enough to block the session loop. The loop then cannot reach network polling at `0x3677480`, heartbeat and packet handling at `0x367d460/840`, or the network condition variable signal at `0x3660f70`. Possible outcomes include a Nakama heartbeat timeout (`0x3b70510`), a Steam P2P failure (`0x3b6d780`), or the host stalling at `MP_LAG_TICKS_BOUNDS`.

**Never acquire an engine lock inside a diagnostic hook, lifecycle reset callback, or custom cache critical section.** Use only non-nested leaf locks implemented with `std::atomic_flag` or a private `SRWLOCK`.

## 3. Verified pitfalls and approaches ruled out

1. **Double rounding of large mimalloc allocations (`0x4404A20` / `0x4408FA0`).** For requests over `16 MiB`, `0x4404AD6` calls `0x4408FA0` to round up in `1 MiB` increments below `32 MiB` and `4 MiB` increments at or above it. At `0x4401D98`, the allocator adds a `64 KiB` metadata header `H`. The normal OS path at `0x44085C5` then applies `R(B+H)` again. A `113 MiB` payload grows to `116.0625 MiB`, then `120 MiB`.

   Changing first-pass rounding globally affects `usable_size` and in-place `realloc` (`0x43FFF27`). Changing only the allocation path breaks release accounting (`0x4408D1D`) and the whole-segment cache boundary at `B=32 MiB` (`0x440AB27` / `0x4402959`). Static analysis found at most two affected terrain work maps, with a theoretical saving of just `8 MiB`. That does not justify changing the global allocator.

2. **DX11 private commit of about 9.5 GiB.** Compared with rendering disabled, DX11 adds roughly `7.8–8.0 GiB` of private commit. Analysis traced this to WDDM/D3DKMT driver backing allocations and ruled out `KERNEL32!VirtualAlloc` and leaks in modular ships or dioramas. All mimalloc allocations over `16 MiB` support required terrain work maps, river parsing, and object grids (`0x84BF1B`, `0x3C1EA8A`, `0xC9F70E`, `0x2F08A2B`, `0x2EFCB02`). No single object of `200 MiB` or more could be reclaimed without loss.

3. **Volatile register `R11D` in leaf function `0xC988C0`.** Map rebuild code at `0x28B8496..0x28B84DA` keeps its loop index in `R11D` across `call 0xC988C0`. A normal C++ wrapper can clobber that register, causing a map crash or data corruption. **Do not hook this function directly.**

4. **Shared diplomacy queries at `0x9431B0` / `0x943280` → `0xC097C0` and `0x942D10`.** The first 16 bytes of `0x9431B0` and `0x943280` match. Distinguishing them requires checking at least 27 bytes. A false result from the outer call does not imply a false result from `0xC097C0`. In `0x942D10`, a virtual call at `0x942D81` separates two calls to `0xC2A690`. Hash writes and object resets also occur between the two map queries. Eliminating repeated calls would be unsafe.

5. **Steam's 512 KiB packet limit and `CJominiFastFileTransfer` throughput.** At `0x3b6cc68`, `CSteamNetContext::NetSendPacket` checks `cmp r9d, 0x80000` and rejects packets over `524,288 B`. The `ULTRA` preset in `GetTransferConfig` (`0x3668d60`) specifies `1,024,000 × 3`, so the engine lowers it at `0x3668e75` (`cmp ebp, 4`). **Do not bypass that check to force 1,024,000-byte packets.**

   When `config->fast_flag != 0`, the engine creates `CJominiFastFileTransfer` (`0x4aabd88`). It ignores `filechunksize` and `simultaneouschunks`, uses fixed `0x400` (`1 KiB`) chunks at `0x366bcc2`, and caps each tick at `256` chunks (`0x3667ea0: cmp r8d, 0x100`). With an `83.33 ms` polling interval, throughput tops out at about `3.07 MB/s`.

6. **Goldberg LAN sessions use `CSteamNetContext` (`iface_type == 2`).** The engine identifies the interface as Steam (type `2` instead of `4`). The downgrade at `0x3668e75` and the `0x80000` packet limit at `0x3b6cc68` still apply. Account for Steam's limits when designing LAN transfer optimizations.

7. **Client array lock at `[app+0x590]` in `mp_host_gate` (`0x0f9eb50`).** At `0x0f9ebab`, the engine acquires this lock before traversing the client array at `[app+0x568]`. **External hooks must never traverse this array without the lock.** A disconnect or reconnect could otherwise cause a race or use-after-free crash.

8. **`CheckAndDumpOOS` (`0x2de95a0`) runs on every synchronization check.** It returns early at `0x2de962a` when `memcmp == 0`. To avoid reporting a false OOS event, a diagnostic hook must verify **both `*(uint8_t*)(mgr + 0xc8) == 0` and an actual checksum mismatch**.

9. **Four-day UI grace period.** Enabling `smart_pace` or `gui_update_skip` on the first day can move asynchronous UI initialization commands such as `CGenerateDnaCommand` across tick boundaries and change the simulation. Both `pace` and `gui_update_fast` preserve full-rate updates for the first 16 ticks (96 game hours or four days).

10. **Entry points starting with AVX VEX instructions, such as `0x28A4E40`.** MinHook's HDE64 decoder may mishandle relocation of a leading VEX-encoded `vmovss`. Verify trampoline relocation before installing a hook at such an entry point.

11. **`v0.5.5` Project Alice-style SoA/SIMD modules and ruled-out candidates.**
    - **`state_trades_soa` (`role <= 2`):** Phase 1 hooks serial `0xdd7670` (`ret = 0xda6010`), reusing `[state+0x1dd0]` from `batch1` (`0xdd70d1`) to skip 64 redundant `0xdd5320` calls and computing `0xdd5b80(state, 0)` inline via signed `64×64→128` fixed-point multiplication (`0x29f16b11c6d1e109`). Phase 2 hooks `0xda5940` and `0x8a2ce0` at both call sites in `.text`—serial `0xda5b4b` (`ret = 0xda5b50` / destroy `0xda6033`) and parallel `0xde1acb` (`ret = 0xde1ad0` / destroy `0xde1b8a`)—recycling an FLS 4-frame `8 × 0x50 B` `GoodsMap` pool (`PackFramePool`) with stack-watermark exception reaping and chained `0x148b170` calls.
    - **`employment_soa_fast` (`role <= 2`):** Phase 1 hooks `0xbbd2d0` with an FLS flat CSR SoA (`FlatPopCsr`). Phase 2 adds two x64 naked trampolines inside `0xbbe860`: Point A (`0xbbf269 → 0xbbf300`, `FlatJobIndex` + `alt_job_idx` minimum index) and Point B (`0xbbf5fd → 0xbbf754`, checking `[rbp+0x1108] == pops_raw` because `0xbbf3a5` overwrites `[rbp+0x1100]`, preserving the 8-slot `[rbp-0x60]` SBO and `*(float*)(base + 0x4b32090)` growth factor).
    - **`goods_price_fast` AVX2/SSE2, `action_runtime_fast` (`0x1638b90` via `navy_ai_prep_fast` `0x167e0f0` single-hook proxy), and `invest_eval_fast` `PrologueGuard` (`0xc8d450`/`0xc8d1d0`/`0xc8d8a0`).**
    - **Investment goods preparation (`eval_goods`).** Earlier PR `#20` runs were within measurement noise (`+0.44%` / `-0.66%`). Current release builds enable this path by default for single-player estimates with supplied orders and no breakdown. The engine handles order generation. Multiplayer and profiling builds use the original pathway.
    - **Deferred population work.** In `UpdatePopGrowth` (`0xe6c1e0`), `0xe6f730(pop, nullptr)` (`ret = 0xe6c21e`) spans `2,511 B` with 20+ subcalls (unsuitable for full C++ reimplementation), while its multicore contention points are three pairs of atomic refcount ops (`0xe6f781`/`0xe700b3`, `0xe6fad8`/`0xe6fbb5`, `0xe6fc20`/`0xe6fc76`) plus country `lock add` at `0xe6c478`/`0xe6c47d`.

## 4. Benchmarks and long-term stability

### 4.1 Five 120-day scenarios

The [English results overview](RESULTS.md) and [original measurement tables](../RESULTS.md#五组-120-天实测) cover DX11 elapsed time, game days per second, peak weekly update time, CPU cycles, and simulation checks. The [benchmarking guide](BENCHMARKING.md) lists required inputs, measurement windows, and limitations of the public scripts.

### 4.2 Century-long campaigns

The [long-term results](RESULTS.md#long-run-stability-and-known-differences) record full 1836–1936 baseline-vs-v0.4.1 comparisons for both unmodded `1.15.3` (`1.557×`, `-24.2%` CPU cycles) and *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* (`1.764×`, `-145.7 min`, `-32.6%` CPU cycles), all completing with zero crashes (`exit=0`), alongside late-century divergence in both campaigns (`same_sim=FALSE` at year 100). Matching short-term hashes cannot establish long-term simulation equivalence.
