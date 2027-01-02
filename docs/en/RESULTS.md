# Benchmark results and limitations

[简体中文](../RESULTS.md) | **English** · [Home](../../README.en.md) · [Reproduction guide](BENCHMARKING.md)

## v0.6.0 framework unification and live acceptance

Live verification of [PR #33](https://github.com/NoFires/victoria3-performance-improvement/pull/33) on Steam Victoria 3 `1.15.3` (Windows x64, DX11) across all seven RFC §5.2 acceptance checks:

- **1894 120-day Speed 5 comparison (12+6 workers, 18 DLCs, two naval mods):** vanilla `132.478 s` (`0.906 d/s`), pre-migration `main` (`1b66b9f`) `17.548 s` (`6.839 d/s`, `7.55×`, WS `-3.39%`), `v0.6.0` pure built-in `17.664 s` (`6.794 d/s`, `7.50×`, `+0.66%` within single-run noise, WS `-4.03%`), and `v0.6.0` with examples 11/12 installed but disabled `17.729 s` (`6.769 d/s`, `7.47×`, WS `-5.54%`). All patched groups achieved `same_simulation=true` and empty `added_errors` / `removed_errors`.
- **Bidirectional save reload (`1894.7.1`, 120-day window `1894.8.1 -> 1894.11.29`):** `v0.6.0` loading a vanilla save (`17.697 s`) and vanilla loading a `v0.6.0` save (`131.742 s`) produced bit-identical `state_sha256` (`afa8a1c8b00c77d5...`) with zero crashes and no simulation/framework errors.
- **Heavy examples 11/12 & live Win32 `SendInput` GUI checks (`2560x1440`):** pure built-in runs kept the vanilla main menu and vanilla checksum (`c055`) with zero menu/GFX hooks; examples 11/12 passed with built-ins ON, all five built-ins OFF, and `overlay_enabled=0` (zero `v3mf.gfx.v1` subscriptions); live mouse/keyboard clicks verified Simplified Chinese & English UI, `1.1` & `1.3` non-default GUI scales, live `CONFIG_CHANGED` persistence, `dispatch.user.ini` (`units=27`), `F8` toggle (`visible=1/0`), `overlay rtv built 2560x1440`, in-game Esc Mod Settings, and `session reset gen=2..6`. (`12_gfx_overlay_cpp` is a pure SDK synthetic overlay demo without bundled ImGui; third-party UI mods overriding `frontend_main.gui` were not tested separately.)
- **Two-PC multiplayer smoke test (pure built-in, checksum `c055`):** desktop host and laptop client both ran `v0.6.0` pure built-in (4 default plugins, `v3_diagnostics` disabled). Client auto-joined in `0.114 s` and both advanced continuously at Speed 5 from `1836.1.1` to **`1837.8.4.6` (581 game days / 83 weekly ticks)** with identical final ticks, absent `oos/` directories, `0 B` `multiplayer.log`, and zero errors or crashes.
- **Live upgrade & uninstall:** `v0.5.7 -> v0.6.0` via `deploy.ps1 -Migrate` passed `20/20` SHA-256 checks, retired the 3 old DLLs, passed `doctor` (`13 OK / 0 PROBLEM`), and `deploy.ps1 -Uninstall` left zero residual package files with `steam_api64.dll` untouched.

## v0.5.5 wartime regression

On 1.15.3 with DX11, Naval Treaty Expanded and Iron & Steam, one `--war 1` run per build completed normally. After a one-month warm-up, 120 days took 33.898 s on vanilla and 22.517 s on the release candidate. Observed peak private commit was 14,890.9 and 14,717.4 MiB respectively. These figures compare the full patch to vanilla.

The July 1, 1902 saves differed in 110 naval tooltip tokens after header and clock normalization (`same_save_state=false`). Both matched the existing simulation reference after the scenario-specific token check (`same_simulation=true`). No errors were added or removed. This scenario did not use RA or multiplayer.

## v0.5.5 pre-merge single-player comparison

The author of [PR #28](https://github.com/NoFires/victoria3-performance-improvement/pull/28) ran the *Victorian Century* 1878 save on the same PC on the same day, **one 60-day run per configuration**. These pre-merge results cover the PR build only. The final release and multiplayer require separate verification.

| Configuration | Time (s) | CPU cycles (billions) | Steady / peak private commit (MiB) | Page faults |
|---|---:|---:|---:|---:|
| Vanilla 1.15.3 | 140.966 | 1,552.29 | 18,962.2 / 21,436.8 | 330,753 |
| Pre-merge baseline `71e116f` | 55.470 | 735.51 | 18,858.3 / 21,236.9 | 140,451 |
| Serial buffer pool and employment changes | 55.230 | 746.25 | 18,856.5 / 21,207.4 | 152,046 |
| Three result comparisons enabled | 55.171 | 751.67 | 18,861.5 / 21,280.2 | 157,975 |
| PR build with serial and parallel buffer reuse, comparisons off | 54.409 | 736.38 | 18,814.8 / 21,201.2 | 163,532 |

Relative to `71e116f`, elapsed time fell by 1.061 s (about 1.9%), peak private commit fell by 35.7 MiB, and faults **rose by 23,081** (about 16.4%). The roughly 50% drop in faults applies only to the vanilla comparison. The total includes soft and hard faults and cannot establish disk traffic. A single run cannot establish repeatable gains or isolate individual changes.

The author also reported 3,167,740 comparisons across three modules with no recorded mismatches. Vanilla and PR autosaves differed in 28 bytes of header, local time and naval tooltip data. Their normalized hashes matched. The author also loaded the two example plugins together in one process.

## v0.5.4 verification and multiplayer control

This section summarizes the `v0.5.4` direct-launch `mimalloc` fix on a physical 16 GB laptop, Stage B smoothness and military checks, and the dual-PC vanilla vs. patched multiplayer control tests. Keep metrics separate across machines and saves.

### Physical 16 GB laptop (VC 1878 60d + `SAV0103`, default `auto`)

On a 14C/20T, 16 GB RAM laptop with zero `V3PERF_*` overrides, the two-layer `mimalloc` default fix logged `mem_ready=1` and `mimalloc_opts=0,10,100` while leaving `pdx_settings.json` unchanged on disk:

- **Steady-state `Private Bytes`:** **14,377.7 MiB** (`-1.20 GiB` vs. `v0.5.1`, `-3.90 GiB` cumulative vs. `v0.5.0`).
- **Compressed autosave peak (`SAV0103`):** **15,305.4 MiB** (`-1.92 GiB` vs. `v0.5.1`, staying within 16 GB physical RAM).
- **`Working Set` median / peak:** **3,309.8 / 3,612.0 MiB**.
- **60-day page faults (`pf_60d`):** **359,704** (`-22.8%` after the direct-launch `mimalloc` fix).

### Stage B smoothness and military checks

- **`tex_upload_pace` (low-memory `0x3c89120` token bucket):** zoom burst time **326.54 → 158.07 ms (`-51.6%`)**, uploads **246 → 84 (`-65.9%`)**.
- **`marker_diff`:** hits **119 → 85,937 (`722×`)**.
- **Shadow checks:** `formation_astar_fast` **891/891** (`0` mismatches) and `navy_ai_prep_fast` **15,782/15,782** (`0` mismatches).
- **`pace`:** smooth EWMA ramp keeps 50/150 ms unattended Speed 5 pacing while `QS_ALLINPUT` wakes immediately on player input with zero dropped clicks.

### Dual-PC multiplayer control and `pool_rebalance` isolation

Same *Victorian Century* 1878 save (host 8C/16T `12,6`, client 14C/20T `taskthreads=12` -> `10,4`, `delay=45`, `60 FPS`):

| Run | Configuration | Result |
|---|---|---|
| Pure vanilla `1.15.3` (`V3PERF_ACTIVE=0`) | Passive proxy only (no hooks, no extra flags) | Hit `55:MilitaryFormations` OOS after **25 s (~day 7, `1878.10.8.12`)** (`RANDOM_COUNT` and `Counters` equal) |
| `V3DEFVER1` (pre-fix `pool_rebalance=1`) | `trade_refined=0`, `lpt_sorted=0`, host `pool_cfg=12,6→14,4` vs. client `10,4→10,4` | Deterministically reproduced `tick=3288 (1881.1.1.6)` 7-category OOS (`[7,8,9,10,17,32,52]`). Four-way `seed_trace` (`593/593`) matched the client with both disabled peers; only the host `12→14` split diverged (`h=60277608`: `0x5c76ed0` `MergeSmallPops`, `0x5c76a50` `DissolveMicroPops`). |
| `pool_rebalance=0` (`v0.5.4` equivalent) | `pool_hook=0` (`12,6` / `10,4`), `trade_grain` & `ai_lpt` SP-only | **3,323 consecutive ticks (`830.75` days / `22.6` min, `>118×` vanilla)** with zero OOS and `593/593` exact `seed_trace` parity, before hitting the legacy `tick=3324 (1881.1.10.6)` 13-category OOS. |

Because `pool_rebalance` runs at startup (`0x3e1f7d0`) before `mp_role` exists and shifts `0x147fa50` worker-count chunking on `1881.1.1.0`, **`v0.5.4` defaults `pool_rebalance` OFF** (opt-in via `V3PERF_POOL_REBALANCE=1` or explicit `V3PERF_TASK_N`/`V3PERF_TASK_BN`) and keeps `trade_grain`/`ai_lpt` single-player only (`role==0`).

## v0.5.3 Tier-1 memory and stability

These single-PC runs used the 32 GiB desktop against `v0.5.2` (`8d25fa9`) with `texture_streaming: false` on disk and no `-debug_mode` (so both `font_map_ro` and compressed `SAV0103` `stream_save` ran). Keep these desktop deltas separate from the earlier 16 GB laptop table below.

- **`-TaskTiming` telemetry (`V3PERF_LOW_MEM=1`, `V3PERF_BUILDING_EVAL_SHADOW=1`, `exit=0`).** `shader_reflect_mini`: `replaced=5039 skipped=0 unexpected=0 cbuffers=19553 vars=436324 mini_bytes=6,618,117` (`6.31 MiB`). `font_map_ro`: `mapped=52 unmapped=52 fallbacks=0 sharing_denied=0 mapped_bytes=188,748,776` (`180.0 MiB`). `tex_share` (before → after SHA-256): `hits 7 → 80`, `bytes 0.43 → 32.92 MiB`, `stored 426 → 4,959`, `full 3,860 → 0`. `building_eval_fast`: `988,696` shadow checks with `0` mismatches. `stream_save`: `78` segments / `221,081,719 B`, `seek_fails=0`. `load_crash_guard`: `hook=1 guarded=0`.

| Desktop clean Release (`V3PERF_LOW_MEM=1`) | 60d time (`d/s`) | `pf60` faults | `Private` med/peak MiB | `allPrivPk` / `peak_pf` MiB | `WS` med/peak MiB | `miCom` med/peak MiB | `GPU` Ded/Shr/Com MiB |
|---|---:|---:|---:|---:|---:|---:|---:|
| `v0.5.2 (10,0)` | 47.593 s (1.261) | 197,547 | 15,498.7 / 15,544.8 | 16,478.6 / 16,478.6 | 9,367.7 / 9,787.9 | 7,272.6 / 8,275.8 | 6,094 / 198 / 6,601 |
| Tier-1 `(10,0)` (retired) | 48.493 s (1.237) | 818,231 (4.14×) | 15,069.4 / 15,125.2 | 15,747.3 / 16,039.9 | 8,862.2 / 9,298.2 | 7,027.2 / 8,017.5 | 6,216 / 40 / 6,586 |
| Revised `(10,25)` | 47.997 s (1.250) | 182,882 (−7.4%) | 15,125.1 / 15,169.0 | 16,076.8 / 16,137.4 | 8,789.7 / 9,266.6 | 7,060.1 / 8,078.3 | 6,342 / 42 / 6,632 |
| Revised `(10,100)` (default) | 47.891 s (1.253) | 188,303 (−4.7%) | 15,030.3 / 15,078.5 | 15,956.9 / 15,994.4 | 8,825.3 / 9,285.5 | 7,058.7 / 8,029.6 | 6,229 / 42 / 6,554 |

`(10, 100)` eliminates the `4.14×` 32 MiB segment-boundary soft-fault thrashing seen with `(10, 0)` while reducing `Private Bytes` by `468.4 MiB`, `allPrivPk` by `521.7 MiB`, `peak_pf` by `484.2 MiB`, `WS` by `542.4 / 502.4 MiB`, `miCom` by `213.9 / 246.2 MiB` and `GPU Commit` by `46.7 MiB`. Compressed `SAV0103` saves (`50,106,180 B`, `testzip=None`) differed only in `10 B` of volatile timestamp/naval tokens, and `pdx_settings.json` stayed `texture_streaming: false`.

Standard 32 GB VC 1878 60d regression stayed flat (`48.231 s` / `1.244 d/s` vs `48.206 s` / `1.245 d/s`), while `shader_reflect_mini` saved `124.8 MiB` median Private (`16,282.2 → 16,157.4`), `173.5 MiB` `privMax`, `135.1 MiB` `peak_pf` and `316.2 MiB` median WS (`9,734.0 → 9,417.8`), matching `sim=231cc0ab641f` (`err=81,117` vs `81,145`; the first attempt hit exit `0x37d0fe2` after 378 ticks, the retry exited `0`).

## v0.5.2 memory tests

Four single-player replays per save used a 32 GiB PC with low-memory mode forced on. The comparison build already included earlier memory improvements. The [detailed results](../RESULTS.md#mimalloc-段复用地图边界与并行存档) isolate the last round of changes to the allocator, map and save buffers.

| Save | Peak private commit | Median private commit | Private working set | Page faults per second |
|---|---:|---:|---:|---:|
| 1894 naval mods | −257.7 MiB | −29.3 MiB | −0.3 MiB | −17.0% |
| Victorian Century 1878 | −623.0 MiB | −68.1 MiB | +0.2 MiB | +1.9% |

The standard 120-day comparison matched on simulation state, save state and error logs. The larger save showed differences in naval tooltip identifiers and log counts. One comparison run crashed during UI initialization before the first tick and was repeated. The crash remains unresolved. These runs do not establish a speedup, a lower crash rate on physical 16 GB machines or multiplayer stability.

## Wave 1, Wave 2 and 16 GB memory tests

The VC 1878 and 16 GB laptop tests predate the supply pathfinding cache fix. The 1894 replay below includes the fix. Only offline tests forced allocation failures.

### VC 1878 single-player and multiplayer

The 9700X desktop ran 60 game days with `V3PERF_SPIN_PARK_US=0`. Both comparisons use this series’ `v0.5.0` baseline. The historical Wave 3 figures below come from a separate run.

| Configuration | Time for 60 days | Change vs. baseline | Changes and checks |
|---|---:|---:|---|
| `v0.5.0` | 54.877 s | — | Baseline for this series |
| Wave 1 | 52.240 s | +5.05% throughput | CPU Sets and hybrid-core priorities. `invest_priority_fast` pruned 5,580/5,581 cases (99.98%). All 11,149/11,149 shadow checks matched. |
| Wave 2 | **52.043 s** (1.153 days/s) | −5.16% elapsed time | All 1,807,655/1,807,655 `invest_eval_fast` shadow checks matched. `multicore_boost` split three `UpdateStateTrades` batches into smaller jobs, scheduled `UpdateAI` longest processing time first (LPT) and rebalanced the N/BN pools. `ABANDONED_PAGE_DECOMMIT=1` was enabled. |

From baseline to Wave 2, effective core use rose from 3.859 to 3.993 (+3.5%) and the working set fell by 207 MiB. All 7/7 saves matched byte for byte (`231cc0ab641f`).

With a 9700X host, the 12700H client (6P+8E, 16 GB) averaged **0.7639 days/s** over 1,235.75 days, **6.0%** above the `v0.5.0` client average of 0.7205 days/s. Both rates cover full client runs. Neither measures the common synchronized interval. The test recorded zero `4:Counters` differences. This finding covers only that desync category.

### 16 GB memory tests

| Measure | Conditions and finding |
|---|---|
| `low_mem_gfx` | At ≤17 GiB of physical RAM, `auto` temporarily enables texture streaming with a 2048 MiB budget. Forcing it on the desktop reduced memory use by 3.2 GiB. |
| `stream_save` | The desktop test used a 32 KiB ring buffer and released 78 segments during compression. The 221,084,399 B compressed `SAV0103` save matched the simulation and reloaded without loss. Peak reductions beyond `save_capacity` were 202.0 MiB for `priv_max`, 122.9 MiB for `peak_pagefile` and 108.2 MiB for `miCommit`. |
| DX11 memory | The render thread calls `IDXGIDevice3::Trim()` via the backend at `[0x5c71208]` on minimize, after 30 seconds paused or on a new load generation. No isolated savings were reported. |
| Lazy TLS initialization | Release `V3TaskQueue.dll` shrank from 3,123,712 B to 762,880 B (−75.6%). Its `.rdata` section shrank by 92.3%. |
| Startup synchronization | With `Local\V3PerfTasksReady_<pid>`, the 9700X logged `pool_cfg=12,6->14,4` and `pool_late=0`. |

### Clean Release on the 16 GB laptop

The 6P+8E laptop used the default `auto` mode with no environment overrides and compressed autosaves. The table compares the complete configuration with the laptop baseline. Desktop savings above are separate.

| Metric | Earlier baseline | Clean Release | Change |
|---|---:|---:|---:|
| Steady-state Private Bytes over 60 days | 18,363.9 MiB | **15,609.1 MiB** | −2.70 GiB |
| Steady-state `peak_pf` over 60 days | 18,419.8 MiB | **15,655.9 MiB** | −2.70 GiB |
| Peak `miCommit` | 10,244.7 MiB | 9,556.0 MiB | −688.7 MiB |
| Page faults over 60 days | — | — | −14.4% |
| Time for 60 days | 80.093 s | 80.281 s | Nearly unchanged |

During a compressed autosave, `priv` peaked at 17,155.4 MiB and `pf` at 17,276.0 MiB. The latter remained 1.12 GiB below the earlier steady-state `peak_pf`. The 50,451,669 B `autosave.v3` returned `testzip=null`. After exit, `pdx_settings.json` still held `quality="medium"` and `texture_streaming=false`.

**Allocator settings.** The default keeps `MIMALLOC_ABANDONED_PAGE_DECOMMIT=1`. Wave 2 briefly tried `(10,0)` in low-memory mode; later Tier-1 testing showed `4.14×` soft-fault thrashing on 32 MiB segment boundaries, so **`v0.5.3` unifies both standard and low-memory modes at `(10,100)`** (see [v0.5.3 results](#v053-tier-1-memory-and-stability)). Tests ruled out `(0,0)` (OOM crash `0xCA5437`, exit crash, `4.1×` faults) and `(5,25)` (`+84 MiB` peak `miCommit`, `+0.51 s`).

### Low-memory mode and autosave peaks

The 1894 naval campaign ran on a 32 GB PC with DX11 and eight mounted DLC directories. The patched runs forced low-memory mode. The 120-day benchmark used uncompressed saves and ran once per configuration. Peak process commit reached 17,072.6 MiB with the patch disabled, 14,394.3 MiB on development build `72e7a42` and 14,155.3 MiB after the changes. Compared with that development build, median Private Bytes rose 14.7 MiB and elapsed time rose from 16.994 to 17.179 seconds. Simulation and save digests matched, with no changes in the error counts.

In a separate monthly compressed save test, peak commit fell from 14,201 to 14,163 MiB. Both archives passed CRC checks. Only the minute of the save timestamp differed in the decompressed game state. With the patch disabled, both new save formats loaded and advanced 16 ticks. These single runs cannot establish a reduction in long-session crash rates on 16 GB systems.

## v0.5.0 Single-player and multiplayer highlights

`v0.5.0` supports **both single-player and multiplayer** on Steam Victoria 3 `1.15.3` (Windows x64). See the full [Chinese `v0.5.0` section](../RESULTS.md#v050-联机与单机实测) for per-phase breakdowns.

The 1878 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) save took **51.173 seconds for 60 days** at Speed 5, down from 156.525 seconds unpatched (**3.06×**, 1.173 days/s). That is 7.4% less time than the 55.259 seconds recorded with `v0.4.2`. All 11,158 Wave 3 shadow checks matched. The 265,129,325-byte save matched after excluding 66 naval tooltip tokens.

The two-player test used the same save. The unpatched rate covers 50.25 game days of an earlier run. The full-run `v0.5.0` rates below include time after the first divergence. In the common 830.5 days before it, the client averaged 0.7139 days/s and the host 1.0421 days/s. The last column measures only the checksum operation that runs every three days.

| Machine | Days simulated | Unpatched → `v0.5.0` (days/s) | Speedup | `v0.4.4` → `v0.5.0` (days/s) | `check6` time vs. `v0.4.4` (ms) |
|---|---:|---:|---:|---:|---:|
| Laptop client (14C/20T) | 951.75 | 0.253 → 0.7205 | **2.85×** | 0.469 → 0.7205 (1.54×) | 589.4 → 136.4 (4.32×) |
| Desktop host (8C/16T) | 1,452.50 | 0.579 → 1.1328 | **1.96×** | 0.808 → 1.1328 (1.40×) | 223.6 → 67.8 (3.30×) |

With `infra_sync_fix` enabled, the previous `4:Counters` (`travel_connection`) desync did not recur. The client stayed in sync for 3,323 ticks (about 831 days or 19.4 minutes), up from 1,038 ticks. At tick 3,324 (`1881.1.10`, 21.6 minutes), a `RANDOM_COUNT` divergence appeared. The host logged its first desync at 1,534.8 seconds. At game hour `60277776`, six game hours before the client reported the mismatch, the client had consumed 194 fewer random draws. Command counts still matched. These records do not establish the cause.

## Five 120-day scenarios

All five [Speed 5 results](../../README.en.md#five-120-day-saves) compare `v0.5.0` with the original unpatched baselines on the same PC using DX11. Simulation ran at **1.43×–4.97×** the original rate and used **22.9%–61.2% fewer CPU cycles**.

| Save and mods | Unpatched → `v0.5.0` (s) | Speedup | Game days/s | Normal day avg. (s) | Weekly update day avg. (s) | Weekly update day peak (s) | CPU cycle change |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1894 · Great Britain<br>[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) | 26.782 → 17.224 | **1.55×** | 4.48 → 6.97 | 0.177 → 0.107 | 0.483 → 0.350 | 0.568 → 0.437 | -23.6% |
| 1902 · Multi-front war<br>[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) | 34.263 → 21.702 | **1.58×** | 3.50 → 5.53 | 0.234 → 0.142 | 0.598 → 0.418 | 0.653 → 0.467 | -29.9% |
| 1920 · Late game<br>[Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) | 50.985 → 35.600 | **1.43×** | 2.35 → 3.37 | 0.318 → 0.215 | 1.070 → 0.790 | 1.405 → 0.962 | -22.9% |
| 1878 · Multiplayer save replayed solo<br>[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) | 258.408 → 100.428 | **2.57×** | 0.46 → 1.19 | 1.698 → 0.668 | 4.912 → 1.858 | 6.928 → 3.365 | -49.6% |
| 2009 · Modern-day scenario<br>[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) | 297.052 → 59.777 | **4.97×** | 0.40 → 2.01 | 0.556 → 0.290 | 14.102 → 1.762 | 109.960 → 2.602 | -61.2% |

In 2009, weekly update days averaged 1.762 seconds, down from 14.102. The slowest fell from 109.960 to 2.602 seconds. These figures describe individual update days within the 120-day run.

All five runs exited normally. The first three simulation checks matched. For 1878, Steam login changed the player assignments, and the same-day unpatched save matched at the first monthly checkpoint. For 2009, the Workshop files had updated. The last two ratios include these changes in test conditions.

See the [full measurements and earlier runs](../RESULTS.md#五组-120-天实测), [available saves](../save/README.md) and [reproduction guide](BENCHMARKING.md). The public CLI measures 60 days for the 1878 save and has no option for the 2009 save. Raw local archives are not distributed.

## Long-run stability and known differences

Both full-century campaigns ran from the same neutral observer seed per campaign (`1836.2.1 → 1936.1.1`, `36,469` game days) under v0.4.1 with yearly autosaves (older autosaves pruned on a rolling basis). All four runs (400 simulated years total) exited cleanly (`exit=0`) with zero crashes.

Both campaigns diverged late in the century (`same_sim=FALSE` at `1936.1.1`) for reasons not yet identified: annual error counts matched in `95/100` years on unmodded `1.15.3` (diverging in `1925` and `1933–1935`) and in `59/100` years on *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* (locked across `1836–1865` and `1876–1903`, diverging from `1904` onward). Short 120-day hash matches therefore do not establish identical simulation over a century.

| Century campaign | Unpatched `base` | `V3Performance v0.4.1` | Comparison and notes |
|---|---|---|---|
| **Unmodded 1.15.3 (no mods)** | `9,493.33 s` (`158.22 min`, `3.842 d/s`, normal `0.211 s/d`, weekly avg `0.553 s` / peak `1.805 s`, `171,208.8 Gcyc`, peak private `17.84 GiB`) | **`6,099.00 s`** (`101.65 min`, `5.980 d/s`, normal `0.130 s/d`, weekly avg `0.389 s` / peak `1.499 s`, `129,824.4 Gcyc`, peak private `17.44 GiB`) | **`1.557×`** (**`-56.57 min`** saved, **`-24.2%`** CPU cycles, `-0.40 GiB` peak private; steady `1.53×–1.57×` across all 10 decades; `95/100` years matching annual error counts, `same_sim=FALSE` at year 100, final save `218.61 / 218.96 MB`, `0/0` missing functions, `21/21` assertions). |
| **[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) (VC)** | `20,185.73 s` (`336.43 min`, `1.81 d/s`, normal `0.428 s/d`, weekly avg `1.306 s` / peak `3.902 s`, `344,284.0 Gcyc`, peak private `20.11 GiB`) | **`11,444.88 s`** (`190.75 min`, `3.19 d/s`, normal `0.230 s/d`, weekly avg `0.813 s` / peak `2.874 s`, `232,001.5 Gcyc`, peak private `20.18 GiB`) | **`1.764×`** (**`-145.7 min`** / `2h 26m` saved, **`-32.6%`** CPU cycles, `+0.07 GiB` peak private; `1.57×–1.92×` across all 10 decades; `59/100` years matching annual error counts, divergence from `1904`, `same_sim=FALSE` at year 100, final save `345.10 / 344.75 MB`, `2/2` missing functions, `22/23` assertions). |

<details>
<summary><b>1836–1936 decade-by-decade breakdown (Unmodded 1.15.3 and Victorian Century)</b></summary>

#### Unmodded 1.15.3 (`base → v0.4.1`)

| Decade (days) | Elapsed (s) | Speedup | Days/s | Normal day avg. (s/d) | Weekly avg. (s) | Weekly peak (s) | `Gcyc` (`% Δ`) | Peak private (GiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `1836–1846` (`3,619`) | `617.9 → 394.6` | **1.57×** | `5.86 → 9.17` | `0.148 → 0.089` | `0.299 → 0.221` | `0.835 → 0.736` | `9,782 → 7,688` (`-21.4%`) | `15.41 → 15.39` |
| `1846–1856` (`3,650`) | `713.5 → 464.3` | **1.54×** | `5.12 → 7.86` | `0.168 → 0.105` | `0.358 → 0.261` | `0.968 → 0.852` | `11,948 → 9,311` (`-22.1%`) | `15.72 → 15.45` |
| `1856–1866` (`3,650`) | `804.6 → 512.7` | **1.57×** | `4.54 → 7.12` | `0.188 → 0.115` | `0.413 → 0.292` | `0.936 → 0.803` | `13,504 → 10,208` (`-24.4%`) | `15.84 → 15.71` |
| `1866–1876` (`3,650`) | `784.2 → 500.1` | **1.57×** | `4.66 → 7.30` | `0.180 → 0.110` | `0.425 → 0.302` | `0.998 → 0.870` | `13,537 → 10,379` (`-23.3%`) | `16.05 → 15.77` |
| `1876–1886` (`3,650`) | `867.6 → 554.2` | **1.57×** | `4.21 → 6.59` | `0.197 → 0.120` | `0.481 → 0.340` | `1.182 → 0.979` | `15,023 → 11,550` (`-23.1%`) | `16.32 → 16.17` |
| `1886–1896` (`3,650`) | `912.3 → 583.3` | **1.56×** | `4.00 → 6.26` | `0.203 → 0.124` | `0.535 → 0.373` | `1.223 → 1.024` | `16,616 → 12,692` (`-23.6%`) | `16.63 → 16.22` |
| `1896–1906` (`3,650`) | `980.7 → 640.1` | **1.53×** | `3.72 → 5.70` | `0.214 → 0.134` | `0.594 → 0.425` | `1.347 → 1.143` | `18,012 → 13,941` (`-22.6%`) | `16.82 → 16.47` |
| `1906–1916` (`3,650`) | `1,136.0 → 735.3` | **1.55×** | `3.21 → 4.96` | `0.245 → 0.152` | `0.711 → 0.497` | `1.480 → 1.195` | `21,252 → 16,106` (`-24.2%`) | `17.84 → 17.44` |
| `1916–1926` (`3,650`) | `1,280.2 → 814.2` | **1.57×** | `2.85 → 4.48` | `0.272 → 0.166` | `0.825 → 0.564` | `1.756 → 1.494` | `24,142 → 17,880` (`-25.9%`) | `17.23 → 16.93` |
| `1926–1936` (`3,650`) | `1,396.3 → 900.1` | **1.55×** | `2.61 → 4.06` | `0.298 → 0.185` | `0.892 → 0.619` | `1.805 → 1.499` | `27,393 → 20,069` (`-26.7%`) | `17.65 → 17.06` |

#### [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) (`base → v0.4.1`)

| Decade (days) | Elapsed (s) | Speedup | Days/s | Normal day avg. (s/d) | Weekly avg. (s) | Weekly peak (s) | `Gcyc` (`% Δ`) | Peak private (GiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `1836–1846` (`3,619`) | `851.7 → 542.5` | **1.57×** | `4.25 → 6.67` | `0.201 → 0.123` | `0.430 → 0.306` | `1.187 → 1.003` | `13,836 → 10,532` (`-23.9%`) | `16.43 → 16.21` |
| `1846–1856` (`3,650`) | `1,064.0 → 667.6` | **1.59×** | `3.43 → 5.47` | `0.246 → 0.146` | `0.565 → 0.401` | `1.367 → 1.167` | `17,825 → 13,236` (`-25.7%`) | `16.75 → 16.63` |
| `1856–1866` (`3,650`) | `1,225.1 → 731.2` | **1.68×** | `2.98 → 4.99` | `0.271 → 0.152` | `0.722 → 0.490` | `1.524 → 1.201` | `20,728 → 14,778` (`-28.7%`) | `17.14 → 16.85` |
| `1866–1876` (`3,650`) | `1,602.8 → 922.8` | **1.74×** | `2.28 → 3.96` | `0.341 → 0.187` | `1.028 → 0.648` | `1.743 → 1.407` | `27,400 → 18,717` (`-31.7%`) | `17.75 → 17.36` |
| `1876–1886` (`3,650`) | `2,322.2 → 1,206.9` | **1.92×** | `1.57 → 3.02` | `0.481 → 0.239` | `1.565 → 0.878` | `3.530 → 2.135` | `38,382 → 23,770` (`-38.1%`) | `18.46 → 17.80` |
| `1886–1896` (`3,650`) | `2,327.7 → 1,303.2` | **1.79×** | `1.57 → 2.80` | `0.480 → 0.258` | `1.587 → 0.955` | `3.902 → 2.129` | `40,591 → 26,264` (`-35.3%`) | `18.88 → 18.24` |
| `1896–1906` (`3,650`) | `2,610.1 → 1,425.0` | **1.83×** | `1.40 → 2.56` | `0.540 → 0.284` | `1.765 → 1.027` | `3.202 → 2.368` | `44,291 → 28,691` (`-35.2%`) | `19.11 → 18.53` |
| `1906–1916` (`3,650`) | `2,749.8 → 1,498.1` | **1.84×** | `1.33 → 2.44` | `0.574 → 0.296` | `1.829 → 1.096` | `3.182 → 2.874` | `46,302 → 30,181` (`-34.8%`) | `19.69 → 19.17` |
| `1916–1926` (`3,650`) | `2,563.6 → 1,605.1` | **1.60×** | `1.42 → 2.27` | `0.528 → 0.319` | `1.747 → 1.162` | `3.602 → 2.648` | `44,701 → 32,769` (`-26.7%`) | `20.02 → 19.45` |
| `1926–1936` (`3,650`) | `2,868.7 → 1,542.2` | **1.86×** | `1.27 → 2.37` | `0.613 → 0.298` | `1.823 → 1.171` | `3.370 → 2.480` | `50,230 → 33,064` (`-34.2%`) | `20.11 → 20.18` |

</details>

See also the [Chinese long-run table](../RESULTS.md#百年稳定性测试与已知差异).

## Archive

The [historical index](../RESULTS.md#历史测试索引) includes earlier versions, isolated experiments and discarded approaches. Check the mod set, autosave schedule and time window before comparing versions. [Cross-CPU measurements](../RESULTS.md#跨-cpu-验证) and [offline kernel results](../RESULTS.md#离线部分和证据) are separate from in-game speedups.
