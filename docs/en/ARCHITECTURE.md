# V3Performance architecture

[简体中文](../ARCHITECTURE.md) | **English** · [Home](../../README.en.md)

This guide covers the #33 development branch, its five built-in performance plugins and startup sequence, built-in `V3ModFramework.dll` unified native mod host, silent auto-updater and bilingual Steam launcher wrapper, the original 27 feature bits and role-based optimizations, Project Alice-style SoA/SIMD additions, retired experiments, runtime diagnostics and offline tests. It targets Victoria 3 **1.15.3 on Steam for Windows x64**. See the [engine notes](ENGINE_RE_NOTES.md) for image checks and relative virtual addresses (RVAs), the [roadmap](ROADMAP_SPECS.md) for proposals, and the [contribution guide](CONTRIBUTING.md) for development requirements.

Keep public, redacted architecture notes, research findings and plans in `docs/`. Keep private test saves, raw logs, intermediate builds and local toolchain settings in the Git-ignored `.local/` directory.

## 1. Modules and startup

The standard package on this branch adds **20 files** under `<Victoria 3>\binaries\`. It leaves the original game files intact. A normal Steam launch without an activation flag or token only uses the proxy's forwarding functions.

```text
<Victoria 3>\binaries\
├── version.dll                       # Forwards Windows version APIs
└── V3Performance\
    ├── Play.exe                      # Launcher, --steam-wrap wrapper and silent exit-time updater
    ├── V3TaskQueue.dll               # Shared runtime, V3Run, task queue and low-level execution
    ├── V3ModFramework.dll            # Plugin host and public plugin interfaces
    ├── plugins\
    │   ├── v3_scheduler\              # v3_scheduler.dll + plugin.json
    │   ├── v3_memory\                 # v3_memory.dll + plugin.json
    │   ├── v3_simulation\             # v3_simulation.dll + plugin.json
    │   ├── v3_rendering\              # v3_rendering.dll + plugin.json
    │   └── v3_diagnostics\            # v3_diagnostics.dll + plugin.json
    ├── content_packs\v3mf.settings\  # Settings GUI and two localization files
    ├── 设置Steam一键启动.cmd         # Chinese Steam launch-option installer/uninstaller (-Lang zh)
    ├── Setup_Steam_Launch.cmd        # English Steam launch-option installer/uninstaller (-Lang en)
    └── setup_steam_launch.ps1        # Bilingual KeyValues VDF surgical editor (-Lang auto|zh|en)
```

**Upgrading to the plugin layout.** The player release archive is named `V3Performance-<tag>-win64-v3-1.15.3.zip` (without the `-runtime` suffix; `-v3-1.15.3` marks the target game version, with no separate trampoline archive needed for this release). Online `v0.5.4–v0.5.7` updaters swap in the new `Play.exe` directly, and the next launch completes the 20-file layout automatically within a 5-second prelaunch budget (falling back to background continuation on timeout or offline). After manually overwriting `v0.1.0–v0.5.3`, `Play.exe` removes the 4 retired files (`V3Performance.dll`, `V3Scheduler.dll`, `V3Memory.dll`, `MinHook-LICENSE.txt`) offline only when all required files are already present. Future transitions to `V3ModFramework\` handle compatibility forwarding, system-language prompts and SHA-256-verified renewal of valid third-party `trust\` approvals (changed or quarantined plugins still require re-approval, and the original `trust\` folder is backed up).

**Auto-updater and network isolation.** None of the game DLLs perform networking. Only `Play.exe` (`src/launcher/updater.{hpp,cpp}`) checks `https://api.github.com/repos/NoFires/victoria3-performance-improvement/releases/latest` silently in a background thread after launching the game (dynamic `winhttp.dll`/`bcrypt.dll`/`ws2_32.dll`, `<= 4 s` probe budget, zero blocking when offline). Proxy fallback checks environment variables, Windows IE/system proxy, direct connection, and `127.0.0.1:{7890,7897,10808,10809}` (`200 ms` TCP probe). It enforces `WINHTTP_OPTION_REDIRECT_POLICY_NEVER`, strict repo-scoped HTTPS allowlists, non-version-locked asset matching (accepting any valid `-v3-<ver>.zip`, suffix-free `-win64.zip` and legacy `-runtime.zip` fallback; preferring the current game version then the highest version within one root, and strictly preferring `V3ModFramework-*` across roots), release selection for `remote > current` or `remote == current` when repairing or cross-root upgrading, `BCrypt` SHA-256 verification against `SHA256SUMS.txt`, and scalar RFC 1951 Inflate with zip-slip/wrap/ZIP64 checks. When files are missing or the game build mismatches, `Play.exe` reuses the same background job for up to `5 s` to attempt synchronous prelaunch repair (recording `.repair_cooldown.txt` after two consecutive same-version failures and clearing it on success). Once the game exits, it atomically replaces only the allowlisted release files (`Play.exe -> Play.exe.old` with full rollback on error). Files such as `version_orig.dll`, `chain_dll.txt`, and `update_config.txt` are never touched. Disable with `--no-update` (before `--`), `V3PERF_NO_UPDATE=1`, or `auto_update=off` in `V3Performance\update_config.txt`; `V3PERF_TEST_TRACE` skips checks automatically.

**Steam wrapper (`--steam-wrap -- <target> [args...]`).** `src/launcher/steam/setup_steam_launch.ps1` sets Steam app `529340` `LaunchOptions` to `"<Play.exe>" --steam-wrap -- %command%` (prepending before existing `%command%` wrappers, backing up `localconfig.vdf.v3perf.bak` once). `Play.exe` cleans `Play.exe.old`, reads `V3PERF_NO_UPDATE` before `clear_experiment_env()`, runs preflight, sets `V3PERF_ACTIVE=1`, writes `.launch_armed`, forwards everything after `--` verbatim (passing `lpApplicationName=nullptr` for bare `PATH` wrappers), and applies any staged update after the game exits (~10 s grace if the launcher closes without starting the game).

The build embeds the project, MinHook and V3ModFramework licenses in `Play.exe` via `src/launcher/licenses.rc`. Run `Play.exe --licenses` to view them before game validation. Packaging verifies all three resources. Historical seven-file benchmark records remain readable.

**Optional plugin entry.** The source build also produces 20 files in `dist-plugin/`. This layout replaces the project's `version.dll` with `plugins\V3PerformanceLoader.dll` and keeps the same 19 files in `V3Performance\`. Use the [plugin deployment instructions](CONTRIBUTING.md) only with an existing trusted third-party `version.dll` and a compatible host that loads the plugin early and keeps it loaded until the game exits. Install only one entry. The plugin uses the same activation checks and has no system API forwarders. Verify `bootstrap=plugin_entry` in this session's `session_active` record.

### Built-in chain forwarding

The single standard `dist/version.dll` now includes chain forwarding directly, removing the separate chain ZIP and DPAPI installer. The ordinary plugin still depends on a host loading `plugins\V3PerformanceLoader.dll`. Test each direction independently and install only one project entry.

- The [entry](../../src/bootstrap/version.cpp) and [dispatch table](../../src/bootstrap/version_chain.hpp) pre-resolve all 17 native exports from `GetSystemDirectoryW` + `\version.dll` via `INIT_ONCE` on the worker thread before calling `LoadLibraryExW` on the partner DLL. This avoids hardcoded `.idata` paths, stays compatible with Wine/Proton, and avoids calling `LoadLibraryW` under the loader lock. Same-thread reentry and missing exports use the cached system pointers; partner failures preserve the returned value and `GetLastError()`.
- Partner selection reads `V3Performance\chain_dll.txt` first (regular file, `<= 4096 B`, UTF-8 with optional BOM, ignoring blank lines and `#` comments, validating one safe single-level `.dll` filename without path separators, `..`, control characters, project DLL names, or `steam_api64.dll`), falling back to `version_orig.dll` when absent or comment-only. Invalid configs log `chain_config_invalid`, missing explicit targets log `partner_missing`, and a missing implicit `version_orig.dll` returns silently with no log; none block `StartPerformance`.
- `DllMain` checks only the `victoria3.exe` basename (case-insensitive) plus activation markers and chain candidates (`version_orig.dll` or `chain_dll.txt`). With neither present, it returns immediately with zero worker threads and zero logs. When a chain candidate exists, direct Steam launches, `V3PERF_ACTIVE=0`, and game-update days still forward the partner DLL while `V3TaskQueue.dll` continues enforcing the `1.15.3` size and SHA-256 checks.
- The partner's own `DllMain` still runs under [Windows loader restrictions](https://learn.microsoft.com/en-us/windows/win32/dlls/dllmain). Check one launch PID for `stage=version_chain` (`reason=chain_ready`, or `reason=chain_loaded_no_overrides` when no exports match) alongside `stage=runtime` and `reason=session_active`.

### 1.1 Standard launch sequence

```mermaid
flowchart TD
    A["Play.exe parses arguments and checks the game, entry, runtime, host and enabled built-in plugins"] --> B{"Launch route"}
    B -->|"No arguments or --steam alone"| T["Write a 900-second .launch_armed token"]
    B -->|"--steam with arguments"| F["Launch directly with arguments or cancel"]
    T -->|"Token written"| E["ShellExecuteW requests steam://rungameid/529340"]
    T -->|"Write failed"| F
    E -->|"Request failed, attempt token cleanup"| F
    B -->|"--direct or --quick"| D["Set activation and allocator variables, start victoria3.exe with arguments"]
    B -->|"--launcher, --dowser or arguments without a mode"| C{"Is dowser.exe present?"}
    C -->|"Yes"| LCH["Prepare the child environment, try to write a token, start dowser.exe with arguments"]
    C -->|"No, without arguments"| T
    C -->|"No, with arguments"| F
    LCH -->|"Creation or early exit check failed"| F
    F -->|"Accept"| D
    LCH -->|"If the launcher starts the game"| G["victoria3.exe loads the local version.dll"]
    D --> G
    E -->|"If Steam starts the game"| G
    S["Launch from Steam library"] --> G
    G --> H{"V3PERF_ACTIVE=1, or unset with a token file?"}
    H -->|"No"| I["Forward 17 Windows version APIs only"]
    H -->|"Yes"| J["CreateThread runs StartPerformance outside the loader lock"]
    J -->|"No inherited activation and invalid token"| I
    J -->|"Resolve activation and load the shared runtime"| K["V3TaskQueue.dll calls V3Run"]
    K -->|"Check the game build and requested mask, publish boot data"| L["V3ModFramework.dll"]
    L -->|"Early initialization"| P["Enabled built-in plugins register their services"]
    P -->|"Combine available policies and validate the effective mask"| Q["V3TaskQueue.dll prepares shared tasks and hooks"]
    Q -->|"Signal the startup event"| M["Sample activity, check alerts and record counters as configured"]
```

In `v0.4.3`, opening `Play.exe` without arguments requests launch through Steam. Release `v0.4.2` started `dowser.exe` directly. Mode flags are case-insensitive and must be unquoted. The last flag wins. Other arguments, including `--help`, retain their order.

Before creating a game or `dowser.exe` process, `Play.exe` sets `V3PERF_ACTIVE=1`. With `v3_memory` enabled, it fills in missing defaults for four `MIMALLOC_*` variables. It temporarily supplies missing `SteamAppId` and `SteamGameId` values only when creating `dowser.exe`. It watches for an exit for up to five seconds. A nonzero exit offers direct launch. A zero exit triggers a check for a running launcher or game for up to three more seconds. If the token write fails, `dowser.exe` can still start, but an existing launcher may miss the environment changes. Before offering direct launch, `Play.exe` tries to remove any token it wrote for this attempt.

Steam URI requests are asynchronous. `ok_steam_uri` only confirms Windows accepted the request. Activation relies on the one-time token. The launcher and Steam services may still be unavailable.

On activation the standard `version.dll` entry creates the manual-reset event `Local\V3PerfTasksReady_<pid>`. The first intercepted game call to `GetCommandLineW` waits up to five seconds after checking activation, giving `V3StartTasks` time to install hooks before renderer and worker-pool creation. Failure paths also signal the event. Check `tex_applied`, `tex_stream_late`, `pool_cfg` and `pool_late` in a profiling build to verify what took effect.

### 1.2 Module responsibilities and constraints

| Module | Source | Behavior |
|---|---|---|
| `Play.exe` | `src/launcher/play.cpp`, `src/shared/play_launch.hpp` | Checks the game build, x64 PE headers and nonzero sizes up to 64 MiB for `version.dll`, the runtime, host, enabled official plugin DLLs and `plugins\V3PerformanceLoader.dll` when present. Checks that each enabled plugin has a nonempty manifest. Computes SHA-256 with `CryptHashCertificate2` and checks loading policy with `LoadLibraryExW(..., DONT_RESOLVE_DLL_REFERENCES)`. Reports possible Smart App Control blocks (Win32 `4551` / `0xC0E90002` and `577`) in English and Chinese. |
| `version.dll` | `src/bootstrap/version.cpp` | Forwards 17 exports to `%SystemRoot%\System32\version.dll` with built-in chain forwarding. `DllMain` checks activation and chain candidates using stack buffers only, returning immediately when neither applies. When active without `V3_PLUGIN_ENTRY`, `DllMain` atomically replaces the `GetCommandLineW` IAT slot (`0x456f7b8`) so the main thread appends a recommended hybrid-core `-taskthreads=<rec>` outside the loader lock when absent (leaving pure Steam launches, homogeneous CPUs, `V3PERF_TEST_TRACE`, and `V3PERF_AUTO_TASKTHREADS=0` untouched; token validation is read-only). `StartPerformance` consumes `.launch_armed` and loads `V3TaskQueue.dll`. |
| `V3TaskQueue.dll` | `src/performance/engine.cpp`, `scheduling/tasks.cpp`, `memory/task_objects.cpp` | `V3Run` verifies the game size and SHA-256 and coordinates host initialization, basic diagnostics, the startup event and periodic sampling. The shared runtime retains the task object pool, shared state and hot paths. The pool must remain available to thread exit callbacks. |
| `V3ModFramework.dll` | `src/framework/src/host_core.c`, `src/framework/include/v3mf.h` | Performs early initialization on the bootstrap thread. The first `PeekMessageW` binds the main thread, dispatches `main_ready` and loads remaining plugins. The host checks the installed path, ID and DLL and manifest digests against the built-in bundle. An invalid reserved ID is skipped as `bundle_mismatch`. Third-party plugins still require grants and dependency checks. A handled callback fault quarantines the affected binary and stops its dependents. |
| Shared task execution | `src/performance/scheduling/tasks.cpp` and subsystem implementations | Checks `v3::feature::valid(mode)` and verifies machine-code signatures, typically 24 bytes, before `MH_CreateHook`. Core preparation failure rolls back the batch with `MH_Uninitialize()`. `mp_gui_diag::prepare` skips individual failed diagnostic sites. Starting in `v0.4.4`, 15 deterministic and local rendering optimizations run for `role <= 2` (while `migration_direct_lookup` stays single-player only), `market_delta_fast` and `pop_qual_fast` also attach `goods_price_fast` (`0x148b030`/`148b170`/`148a380`/`148a570`) and `employment_commit_fast` (`0xa39bd0`/`e79b80`/`e709e0`/`95b640` portable SSE2), and `smart_pace` adds periodic `SwitchToThread()` yields in the frame-limiter spin site `0x0682060`. `v0.5.0` adds `oos_checksum_fast` (`0x3e4b180`/`0x3de69f0`), Wave 3 `invest_priority_fast` (`0x166b2d0`, enabled with `queue_eval_fast` and excluded under `wall_profile`), `state_trades_fast` P1 (`0xda4650` in-place snapshot), safe multiplayer idle GUI/render wall-clock pacing (`pace`/`gui_update_fast`), and `infra_sync_fix` (serial bit `2` at `0xdde080` in multiplayer). Retains `V3StartTasks`, `V3TaskStats(19)`, `V3ExtraStats(43)`, `V3FormatDiagSummary` and `V3HasPendingDiagAlert`. |
| `v3_scheduler` | `src/performance/scheduling/worker.cpp`, `topology.hpp` | Samples once per second and restores thread hints at exit. Disables Win11 EcoQoS (`PowerThrottling`) dynamically, reads `GetProcessDefaultCpuSets` and `GetSystemCpuSetInformation` (retaining parked cores while excluding cores allocated exclusively to other processes), and sets `SetThreadIdealProcessorEx` hints without altering hard affinity masks or explicit thread CPU sets. |
| `v3_memory` | `src/performance/memory/options.cpp` | Supplies missing allocator defaults, calls `V3ApplyMemoryDefaults` and preserves explicit settings. Reports three allocator options and four memory counters. Selects `compact_save`, `pool` and exclusive `memory_only` mode. |
| `v3_simulation` | `src/performance/plugins/v3_simulation.cpp` | Selects task, economy, population, AI, military, multiplayer and player-only policies. The shared task queue executes the selected paths. |
| `v3_rendering` | `src/performance/plugins/v3_rendering.cpp` | Selects pacing, GUI, map and scene caching policies. Recheck cache validity after input, selection, command or session changes. |
| `v3_diagnostics` | `src/performance/plugins/v3_diagnostics.cpp` | Selects supported profiling bits and writes `engine.csv`. Counters, probes and `V3FlushDiagnostics` stay in the shared runtime. Startup, crash and plugin-load logs remain available when disabled. |

### Plugin activation and invalidation

1. Each official plugin uses the public `v3mf_plugin_load` entry during early initialization, reads [`v3perf.boot.v1`](../../src/framework/sdk/v3mf_performance.h) and registers an immutable service table. Callers check table size and ABI version. The requested mask limits each plugin's selection. Available services determine the effective mode. Section 2.1 lists the full set of 27 default bits. The runtime intersects the requested bits with the union of the available masks. It skips `V3StartTasks` when the result is zero or `memory_only`.

   A fresh install reads `V3Performance\framework.ini`. If the legacy data directory remains, check `V3ModFramework\framework.ini` first. The `V3MF_FRAMEWORK_DIR` override takes precedence in isolated tests.

2. Set `v3_rendering=0` or `disabled=id1,id2` under `[plugins]` in the active configuration and restart to apply changes. Scheduling, memory, simulation and rendering default to enabled. Diagnostics default to enabled only when `V3PERF_TEST_TRACE` is set. Explicit disables take priority. `V3PERF_TASK_TEST` applies only during recording. Profiling bits require `V3_PROFILE`. Explicit masks suppress scheduling samples unless `mp_resync_guard` is selected and `V3PERF_TEST_SCHEDULER=1`.
3. In the bundled host, `V3PERF_MOD_FRAMEWORK=0` or `[general] enabled=0` disables third-party loading. Official plugins still use the host. Recording skips third-party plugins by default. Set `V3PERF_MOD_FRAMEWORK=1` to opt in when allowed by configuration. Scanning enabled mods for `native\` requires `[discovery] scan_enabled_mods=1`. The settings menu stays hidden by default with only built-in plugins or ordinary Workshop content.
4. Verify the build, plugin identity and service availability before activation. If early host setup fails, the runtime logs `early_init_unavailable`, signals the waiting thread and stops initialization. Never call missing or incompatible services. Roll back the core batch if hook preparation fails. On session changes, hot join and resync, invalidate population, supply, trade, military GUI, pacing and memory state synchronously before notifying plugins. Consumers must check the session generation, discard stale references and query withdrawn services again before use.

[`v3perf.game.v1`](../../src/framework/sdk/v3mf_services.h) exposes session, GUI and resource services. Use `session_gen()` to detect world changes. `is_singleplayer()` checks both multiplayer flags and does not establish that a world is ready. Call `invalidate_vfs_neg_cache()` after publishing resources to invalidate cached misses. Call `mark_gui_dirty()` after changing UI data to advance the refresh epoch without writing to widgets.

### 1.3 Ideal processor hints

Wave 1 filters Windows CPU Sets by process defaults and, for a single processor group, the process affinity mask. It ranks physical cores by descending `EfficiencyClass`, giving performance cores to the busiest normal-or-higher priority threads before background workers. Threads with explicit CPU Sets keep their placement. These hints do not pin threads.

## 2. Feature bits

[features.hpp](../../src/performance/scheduling/features.hpp) defines `v3::feature::player = 3816307413915568132ULL`. The table lists paths that require no additional bits in the default configuration. In release builds `v3_simulation` selects player policies from the original request `requested == feature::player`. Disabling the renderer or memory plugin alone does not change that decision. Since `v0.5.0`, 18 deterministic and local rendering bits allow `role <= 2`, with `smart_pace` and `gui_update_skip` using wall-clock idle pacing in multiplayer. This applies to normal `Play.exe` sessions and benchmarks with the same mask, independent of trace recording. The historical five-save results cover the configuration tested at the time.

| Optimization | Single-player | Host | Client | Scope |
|---|---|---|---|---|
| Ship queue | Yes | Yes | Yes | Deduplicate full IDs per traversal and reuse ship statistics within one refresh. Keep native building refreshes and version updates. |
| Join state rebuild | No | Yes | No | Reuse lookup work for combat unit modifiers only during the host's hot-join rebuild. |
| Military formation region order | Yes | Yes | Yes | Sort pending regions by template index after native parallel tasks finish. Keep the same members. |
| Lock-free OOS checksum (`oos_checksum_fast`) | Yes | Yes | Yes | `0x3e4b180` reads immutable `max_token` lock-free with inline 2B Fletcher-16; `0x3de69f0` unrolls short buffers and uses division-free `4096 B` chunked folding (preserving `0xffff`). Both are zero-frame leaf functions and compose cleanly with `formation_trace`. Toggles: `V3PERF_OOS_CHECKSUM_FAST=0`, `V3PERF_OOS_FLETCHER=0`. |
| Infrastructure task MP serialization (`infra_sync_fix`) | No (pass-through) | Yes | Yes | Hooks `CTickTask_UpdateStateInfrastructure` (`0xdde080`); for `mp_role == 1 \|\| 2`, replaces parallel bit `0` with deterministic serial bit `2`, preventing unlocked concurrent writes to `[edge+4]` / `[world+0x4958]` that cause `4:Counters` desyncs. Toggle: `V3PERF_INFRA_SERIAL=0`. |
| Investment goods preparation ([`eval_goods`](../../src/performance/economy/eval_goods.cpp)) | Yes | No | No | Reduces copies for estimates with supplied orders and no breakdown. Without supplied orders, the engine decides whether to generate them. `-TaskTiming` leaves the entry to diagnostic probes. Entry validation or hook setup failure skips only this module. |

Check `[diag_mp_unlock] mask=0x60 ship_hook=1` and `[diag_region_order] enabled=1` for installation. `[ship_queue_batch]` and `[diag_join_combat]` report actual usage. Release excludes M3A ZIP and transfer experiments, raw formation samples and experimental timing probes. We recommend using the same package on both ends. In an earlier [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 test, sync check 264 reported differences in seven categories including Pops while military formation records matched. Region ordering cannot guarantee that the entire game stays in sync.

### Wave 1 and Wave 2 in the current source

Both investment optimizations share `queue_eval_fast` (bit 61), skip `wall_profile` and use the original code in multiplayer. Wave 3 refers to the existing `v0.5.0` switch for `invest_priority_fast`.

- **Wave 1** prunes an `invest_priority_fast` evaluation branch only when the threshold rules out that mode. The caller still rechecks candidates and consumes random draws in the original state order.
- **Wave 2** fuses the `invest_eval_fast` goods pricing loop at `0x0c87400` and reuses the validated goods count and indices. Tooltips, a locked database or invalid input select the original path. In profiling builds `V3PERF_INVEST_EVAL_SHADOW=1` compares against native calculations, keeps the reference output and disables the fast path on a mismatch.
- **Wave 2 scheduling** uses `multicore_boost` to refine dynamic chunks in three `UpdateStateTrades` batches (**single-player `role==0` only in `v0.5.4`**) and dispatches whitelisted `UpdateAI` outliers longest processing time first (LPT, **single-player `role==0` only in `v0.5.4`**). `CTickTask` order stays intact. Startup **`pool_rebalance` is now defaulted OFF in `v0.5.4`** (enabled only via explicit `V3PERF_POOL_REBALANCE=1` or valid `V3PERF_TASK_N`/`V3PERF_TASK_BN` without `V3PERF_POOL_REBALANCE=0`) because changing worker-pool counts shifts `0x147fa50` chunking and triggered the `tick=3288` OOS. `V3PERF_SPIN_PARK_US` defaults to `0`.
- **Stage B, `mimalloc`, networking, and Release MP debug (`v0.5.4`):** `pace` adds an `alpha=1/4` EWMA ramp and single-player `QS_ALLINPUT` immediate wake (keeping 50/150 ms defaults and `yield=256`); `tex_upload_pace` throttles `0x3c89120` in low-memory mode (`24 MiB / 6` uploads per `16 ms`, `<= 25 ms` bounded wait); `diorama_opt` moves hysteresis to the hidden side `[cutoff, 1.1*cutoff]` and reads `logic+0x08` (`CDate`); `marker_diff` short-circuits `< 8` entries safely; `formation_astar_fast` and `navy_ai_prep_fast` accelerate pathing/prep without TLS bloat; `join_transfer` optimizes public-internet join transfers (redundant `V3PERF_NET_BOOST` removed since vanilla `NetTick` is already `ABOVE_NORMAL`); `version.cpp` + `options.cpp` apply two-layer `(0, 10, 100)` `mimalloc` defaults synchronously while preserving custom overrides; and Release diagnostics add sanitized `ram_total_mb`/`low_mem_mode`/`cpu_logical`/`cmd_taskthreads`/`env_overrides`, `32`-entry `oos_diff` (`+N_more`, `cnt_mismatch`), `8`-entry `discon`, `last_h`/`gen`, `[diag_sync]` (preserving host `first_diff_h` with 4000-spin OOS lock), RAII `XferStartScope`, `[diag_mp_modules]`, and `[diag_net_opt]`.
- **Thread discovery** enumerates the current process first and falls back to the system snapshot if the native iterator is unavailable or fails. Existing placement, ranking and restoration rules still apply.
- **DX11 mesh buffers** in low-memory mode can share immutable vertex or index data on the same device during initial loading. A hit requires a matching descriptor and complete byte comparison. Each wrapper owns a separate reference. Temporary comparison data is capped at 24 MiB and released on the next render callback after 1.5 seconds without a new copy, or when the device retires. Shutdown uses strict `close_lock → lock` ordering to wait for in-flight COM `Release()` calls before freeing session state.
- **Wave 2 memory** defaults to `MIMALLOC_ABANDONED_PAGE_DECOMMIT=1`, a `10 ms` page delay and a **`100 ms` segment delay** (`(10, 100)`) in both standard and low-memory modes (`options.hpp::expected_segment_delay()` parses full signed 32-bit decimal overrides). An earlier `(10, 0)` low-memory default caused `4.14×` soft-fault thrashing when memory reductions landed near a 32 MiB segment boundary and has been retired. Existing allocator overrides take priority. In single-player DX11, one native cache slot may retain up to 7 MiB for a repeatedly released city map table only when memory allows and page/segment delays are explicitly overridden to `(10, 0)` ms; native expiry checks can reclaim it after 80 ms. Low-memory mode also packs identical particle dispatch tables into shared mappings and fits more modifiers into each native allocation before the pool is first used (decoupled from `V3PERF_FORCE_TEX_STREAM=0`, gated on single-player `0x5c9d578 == 0`). In single-player map construction it reuses the candidate list but resets its length for each state before estimating adjacency capacity. For eligible single-player binary ZIP saves it reserves 64 KiB for trailing country fields and folds the next growth into full first writes of the state and interest group sections. The population estimate uses only completed blocks and the current write. The engine still grows the buffer if needed. In low-memory single-player mode, border workers reserve output for the filtered row count. Binary ZIP saves also use smaller initial buffers for seven worker paths and a single-use, session-scoped capacity hint for the first country, state and interest group chunks.

### Peak memory on 16 GB systems

- **Texture streaming and DX11 trimming.** With `V3PERF_LOW_MEM=auto`, `low_mem_gfx` activates when detected total physical memory is positive and at most 17 GiB. If streaming is off, the hook at `0x3c5da70` temporarily applies `texture_streaming=true` with a 2048 MiB cache, restores both fields on return and leaves `pdx_settings.json` untouched. The render thread checks the Clausewitz DX11 backend at `[base + 0x5c71208]`. It calls `IDXGIDevice3::Trim()` once on minimization, after 30 seconds of continuous pause or on a post-load generation change, then releases the interface. Low-memory mode also samples available commit at most once a second. At or below 2 GiB it requests one trim and waits for at least 3 GiB of headroom before rearming. Windows low physical memory also triggers a trim. Sustained pressure is coalesced and 30 successful normal samples rearm this trigger. A backend change or failed interface query permits a retry on the next sample.
- **Uncompressed saves.** For single-player formats 0/1, low-memory mode checks all 78 completed sections and the native growth request. If the reusable buffer needs to grow, it reserves the total size plus 4 MiB rounded up to a 4 KiB boundary only when that is smaller than the projected native capacity.
- **Streaming saves.** `stream_save` follows `compact_save` by default regardless of RAM. For single-player formats 2/3 the hook allocates a 32 KiB history ring on entry to `0x3686130` and validates segments at `0x1473594` before taking ownership. The native ZIP function at `0x3ba8dd0` reads a virtual read-only `IFile`, releasing consumed segments through `0x14a4c40`. A failure before transfer allows native fallback. Invalid ZIP input after transfer triggers cleanup and failure. The first 25 bytes at `0x14735b0` remain reserved for `save_capacity`. The ring doubles as scratch space for ownership and range validation before ZIP reads. The stream detaches its descriptors before their storage is returned.
- **ZIP hook ownership.** Release uses `stream_save`. With `-DV3_PROFILE` keep `stream_hook_zip = (mode & feature::mp_join_fast) == 0`. Only `mp_join_fast` delegates the hook to `join_deflate`, which forwards local saves to `stream_save::dispatch_zip`. Ordinary single-player `-TaskTiming` still needs its ZIP hook.
- **Immutable DX11 texture deduplication (`tex_share`).** Enabled in low-memory DX11 mode (`V3PERF_TEX_SHARE=0`). Hooks `0x3c94d80` (`ret == 0x3c911a4`) for same-device `IMMUTABLE`, SRV-only, non-MSAA resources (`owns_resource == 1`, `[4 KiB, 8 MiB]`). Replaces the 64 MiB copy pool with scalar FIPS 180-4 SHA-256 (`"V3TXSHA1"` domain tag over `Key`, canonical subresource metadata and all bytes) plus 96 B edge samples in an `8,192`-slot table (`< 2 MiB`), covering `count==2` pairs with `close_lock → lock` teardown sync and 1.5 s idle release.
- **Shader reflection slimming (`shader_reflect_mini`).** Enabled in SP+MP (`V3PERF_SHADER_REFLECT_MINI=0`). Hooks `0x3c9c5f0` (sole `D3DReflect` call at `0x3c9ca99`), leaves `[shader+0x30]` VS DXBC intact, replaces `[shader+0x28]` with a single-`malloc` atomic-refcounted COM `MiniReflection` (desc, input params, sorted binding lookups preserving original indices; caps `256` inputs / `1024` bindings), and calls `real->Release()`. Unexpected slots increment a counter and return `E_NOTIMPL`/`nullptr`/`E_NOINTERFACE`.
- **Read-only font mapping (`font_map_ro`).** Enabled in low-memory non-`-debug_mode` launches (`V3PERF_FONT_MAP_RO=0|1`). Hooks `0x3ab0cd8` (naked stub preserving `eflags` and all 14 GPRs including live `edi=0xffffffff`), reads the resolved UTF-8 OS path directly from `[orig_rsp+0x40]` (never calling `0x3e43270` or taking `VFS_mtx`), opens with `FILE_SHARE_READ` write denial, maps `PAGE_READONLY` / `FILE_MAP_READ`, tracks up to `256` handles in a leaf-locked `SRWLOCK` table, unmaps outside the lock via a custom allocator, and delegates unknown pointers to `0x5439dc0`. Sharing violations, archives, size mismatches and full tables fall back to native heap copies.
- **Load crash guard (`load_crash_guard`) and investment atomic reduction (`building_eval_fast`).** Both default on in SP+MP: `load_crash_guard` (`V3PERF_LOAD_CRASH_GUARD=0`) guards `0x1925d40` by returning the engine sentinel `[0x5ca72f8]` when `app`, `logic` or `[logic+0x120]` is null; `building_eval_fast` (`V3PERF_BUILDING_EVAL_FAST=0`) hooks `0x1868f70` to halve redundant `shared_ptr` atomic ops (`4 → 2`, two `lock` instructions in Release) while preserving destruction (`0x798ad0`) and fixed-point arithmetic.
- **TLS and `.rdata`.** Large A*, supply path, state trade and queue evaluation caches allocate on first use per thread. This keeps large TLS initialization templates out of `V3TaskQueue.dll`. Hot queue evaluation hooks use trivially destructible thread-local state and leave destructor registration to the separate allocation function. The two A* paths share scratch storage per thread and delegate nested searches to the engine. Supply route segments grow in pages of 256 and retain the last two local epochs of demand. If the epoch cache allocation fails, `tls_epoch_pass_cache()` returns null before clearing entries. Supply pathfinding uses its per-search cache or queries native passability if that allocation also fails.

### 2.1 The original 27 feature bits

**MP gate** lists the `[base + 0x5c9d578]` role check: `No` = always active, `<= 2` = single-player/client/host, `SP only` = single-player (`== 0`) only. Source paths are relative to `src/performance/`. TLS means thread-local storage.

| Subsystem | Bit | Constant | Implementation | MP gate | Mechanism |
|---|---:|---|---|:---:|---|
| Scheduling | 2 | `wait` | `scheduling/tasks.cpp`, `wait/` | No | Calibrates a short spin wait at `0x237d440` to reduce task wake-up jitter. |
| Scheduling | 33 | `release_short_label` | `scheduling/pace.cpp` | No | Avoids building a fixed 19-byte label at a frequent voluntary lock release site (`0x147bb50`). |
| Scheduling | 38 | `yield_fast_skip` | `scheduling/pace.cpp` | No | Skips no-op yields with `enabled=0, limited=1` and skips `0x147be00` when rendering is not requested. |
| Pacing and UI | 32 | `smart_pace` | `scheduling/pace.cpp` | `<= 2` (tiered) | In single-player, targets 50 ms between frames (20 Hz) at Speed 5 without input after 96 hours. In `v0.5.0`, multiplayer (`mp_role == 1 \|\| 2`) uses pure wall-clock idle pacing (default `50 ms`, `V3PERF_MP_PACE_MS=0` or `[25, 100]`, never touching `on_poll`/`on_sleep`) with `MsgWaitForMultipleObjects(..., QS_ALLINPUT)` and `150 ms` foreground input wake-up (`<1 ms` recovery). |
| Pacing and UI | 52 | `adaptive_pace` | `scheduling/pace.cpp` | SP only | Requires bit 32. Gradually extends the frame interval up to 150 ms by default (`V3PERF_PACE_MAX_MS`) while expensive ticks run. |
| Pacing and UI | 53 | `gui_update_skip` | `gui/gui_update_fast.cpp` | `<= 2` (tiered) | Requires bit 32; `pace.cpp` hooks `0x1097c70` for `cmd_epoch`. Skips redundant walks only at idle Speed 5 with `tt_cnt == 0`, stable focus/roots and the exact same quiescent simulation instant (`tick_date` and `cmd_epoch` unchanged, `!ActivityScope::busy(cmd_epoch)`). Strictly all-or-nothing across both roots (restoring `ctx+0x4bc` only when both skip); zero tooltip skipping (`tt_skip=0/N`), `emutls=0`, and `V3PERF_GUI_TICKS=0` disables skipping completely. Cross-tick render throttling stays in `smart_pace`/`adaptive_pace`. |
| Pacing and UI | 42 | `military_gui_cache` | `gui/military_cache.cpp` | `<= 2` | Adds a 2,048-slot TLS cache for four uncached military panel bindings (`0x1a86640/720/810/aa0`). Commands and selection changes invalidate it immediately. |
| Memory and saves | 21 | `compact_save` | `memory/save_capacity.cpp` | SP only | Reserves buffer capacity for local saves to avoid repeated copying as large buffers grow. |
| Population | 11 | `copy_slots` | `population/migration.cpp` | `<= 2` | Reuses migration lookup buffers to avoid repeated allocations. |
| Population | 45 | `migration_direct_lookup` | `population/migration.cpp` | SP only | Requires bit 11. Reads the original table directly during single-player read-only migration queries; multiplayer matches `-TaskTiming FULL` via `copy_slots` and `copy_or_forward`. |
| Population | 50 | `migration_commit_fast` | `population/migration_commit.cpp` | `<= 2` | Caches country, culture, discrimination and destination scores in TLS during economic migration commits (`0x15997f0`, `0x14ecae0`, `0x14ef070`). |
| Population | 44 | `pop_qual_fast` | `population/pop_fast.cpp` | `<= 2` | Speeds up pop qualification calculations at `0xE7A330` and `0xE83730`; in `v0.4.4`, also attaches `employment_commit_fast` (`0xa39bd0`, `0xe79b80`, `0xe709e0`, `0x95b640`). |
| Population | 54 | `cnpm_fast` | `population/cnpm_fast.cpp` | `<= 2` | Evaluates cultural and political movement generation in parallel at `0xe5edd0` with deterministic merging and a check on TLS slot 0. |
| Population | 60 | `pop_set_fast` | `population/pop_set_fast.cpp` | `<= 2` | Uses `SRWLOCK`-protected shadow indexes for interest group and movement pop sets (`0x0fb4c60/e10`, `0x0e65b10/cd0`) for O(1) swap-and-pop removal. |
| Economy | 15 | `modifiers` | `population/parallel.cpp` | `<= 2` | Tunes parallel task sizes for modifier updates. |
| Economy | 28 | `pricing_grain` | `population/parallel.cpp` | `<= 2` | Tunes the chunk size for parallel price updates. |
| Economy | 31 | `market_grain` | `population/parallel.cpp` | `<= 2` | Tunes the chunk size for parallel market updates. |
| Economy | 34 | `construction_grain` | `population/parallel.cpp` | `<= 2` | Tunes the chunk size for parallel construction updates. |
| Economy | 49 | `state_trades_fast` | `economy/state_trades_fast.cpp` | `<= 2` | Uses fixed-size TLS caches for `0x941960` and `0xdd6260` within `UpdateStateTrades` (`0xde08e0`), invalidated by generation and role changes. `v0.5.0` adds optional P1 (`0xda4650`) using a 32-byte stack snapshot and RAII restore instead of copying 8 heap `GoodsMap`s (`V3PERF_STATE_TRADES_P1=0` to disable). |
| Economy | 55 | `market_delta_fast` | `economy/market_delta_fast.cpp` | `<= 2` | Inlines market goods delta evaluation (`0x10434d0`, `0xc89450`) without heap allocation; in `v0.4.4`, also attaches `goods_price_fast` (`0x148b030`, `0x148b170`, `0x148a380`, `0x148a570`). |
| Economy | 61 | `queue_eval_fast` | `economy/queue_eval_fast.cpp` | `<= 2` | Seven hooks within `0x0918e00` use O(1) TLS indexes for multinational queue counts, single-queue scans (`0x08c60a0`), cross-border investment buckets (`0x09649b0`) and checks without tooltips (`0x08f72b0`, `0x0dda1c0`, `0x1867ba0`). `0x08f78f0` tracks state changes incrementally. `v0.5.0` also attaches Wave 3 `invest_priority_fast` (`0x166b2d0`, now single-player only and skipped under `wall_profile`): a persistent worker pool clones `cand` to precompute `64–512` state countries in parallel (non-blocking `g_wave3_busy` guard) and commits the inline `0x166d010` PRNG serially on the calling thread (`V3PERF_WAVE3=0`, `V3PERF_WAVE3_MIN_STATES`, `V3PERF_WAVE3_SHADOW=1`). |
| AI and paths | 35 | `diplomacy_fast` | `ai/fast_paths.cpp` | `<= 2` | Speeds up AI diplomacy scoring and common relationship lookups. |
| AI and paths | 36 | `fast_isqrt` | `ai/fast_paths.cpp` | No | Stateless, bit-exact integer square roots for fixed-point arithmetic. |
| AI and paths | 43 | `astar_fast` | `ai/astar_fast.cpp` | `<= 2` | Land and naval strategic A* reuses a thread-local open set and passability cache at `0xCBEE30`, with helper `0x1528450`. |
| AI and paths | 58 | `supply_astar_fast` | `ai/supply_astar_fast.cpp` | `<= 2` | Accelerates both supply A* searches and caches passability and routes throughout `UpdateAI` (`0x165c4c0`, `0x16e1e40`). |
| Map | 40 | `map_diorama_opt` | `map/diorama_opt.cpp` | `<= 2` | Skips naval battle synchronization when no battle is active and skips `0x28b81a0` rebuilds at high altitude. Zooming in restores native rebuilds on the same frame. |
| Map | 41 | `marker_diff_fast` | `map/marker_diff.cpp` | `<= 2` | Compares map marker changes and avoids refreshing unchanged markers. |

### 2.2 Diagnostic and experimental bits

`v3::feature::valid()` rejects an empty mask, unknown bits and the following diagnostic modes in non-profiling builds. A build with `-DV3_PROFILE` supports them subject to these rules.

- `timing` (7) is required for `render_budget`, `short_label`, `wake`, `observe_calls`, `trivial_action`, `observe_save`, `pulse_filter`, `fast_rate`, `country_grain`, `audit_lookup`, `direct_lookup`, `audit_distance`, `fast_distance` and `widget_counts`. It conflicts with `smart_pace`, `release_short_label`, `opt_probe`, `yield_fast_skip` and `smart_lock_gate`.
- `observe_calls` conflicts with `construction_grain`, `diplomacy_fast` and `fast_isqrt`. It is required for `trivial_action`, `pulse_filter`, `fast_rate`, `country_grain`, `audit_distance`, `fast_distance` and `widget_counts`. The two distance modes are mutually exclusive.
- `audit_lookup`, `direct_lookup` and the production `migration_direct_lookup` all require `copy_slots`. Select at most one. `observe_save` conflicts with `compact_save`.
- Select at most one search mode (`observe_search`, `pause_search` or `adaptive_search`). None can run with `pricing_grain` or `market_grain`.
- `opt_probe` (37) conflicts with `timing`, `wall_profile`, `map_diorama_opt` and `military_gui_cache`. `wall_profile` (46) conflicts with `timing` and `opt_probe` and skips inner probes that overlap active optimizations.
- `mp_join_fast` (63) requires `mp_resync_guard` (62) and conflicts with `timing`. It shares the sleep hook with `smart_pace` (32) but works without it. Without bit 32 the session command callback samples the multiplayer role, while frame and weekly task data remain unavailable.

Both builds accept an explicit bit 62 for session resets. Release also installs the reset hooks for the player mask, but only the explicit bit 62 mode switches to full migration table copies. Release rejects bit 63. Starting in `v0.4.4`, 18 deterministic and local rendering bits apply to `role <= 2`. `adaptive_pace`, `compact_save` and `migration_direct_lookup` remain single-player only. See section 2.1 for multiplayer pacing and GUI skip conditions.

`-TaskTiming` keeps explicit controls. With a trace and bit 62, select `V3PERF_MP_UNLOCK=32` plus bit 61 for ship queues or `V3PERF_MP_UNLOCK=64` plus bit 63 for the host rebuild. Use `96` for both only with `16140901068790824960`. In profiling builds, region sorting applies only to multiplayer and requires `V3PERF_REGION_ORDER=1` with bit 62. Raw formation traces require a separate output directory.

Other switches outside the default mask include `batch` (0–1), `pool` (3), `growth` (4), `init_rows` (5), `memory_only` (6, standalone), `migration` (8), `quick_wait` (14, incompatible with `wait`) and `smart_lock_gate` (39, requires `smart_pace`).

### 2.3 Retired experiments and negative results

| Bit or experiment | Intended optimization | Outcome |
|---|---|---|
| 47, `migration_fast` | Earlier migration fast path | Removed after replacement by `migration_direct_lookup` (45) and `migration_commit_fast` (50). |
| 48, `investment_fast` | Lock-free `0x1868f70` and a one-slot cache at `0x929a10` | Removed because gains fell below measurement noise. |
| 51, `state_trades_inplace` | In-place `UpdateStateTrades` | Removed due to complex state interactions and no net benefit. |
| 56, `investment_parallel_fast` | Parallel investment pool branch | Removed after benchmarks recorded zero executions of that branch. |
| 57, `map_marker_idle_skip` | Skip idle map marker updates | Removed due to possible visual lag and overlap with `gui_update_skip` and `marker_diff_fast`. |
| 59, `tariff_cache_fast` | Tariff cache | Removed after isolated runs showed no consistent net benefit. |
| Former 61, `enqueue_eval_fast` | Cache enqueue evaluation | Increased time by 1.598 s in isolation. Removed and reassigned bit 61 to `queue_eval_fast`. |
| 39, `smart_lock_gate` | Suppress unconditional lock release at `0x1480316` | Slower by 0.647 s in 1894 and 0.913 s in 1902. Still selectable, excluded from `player`. |
| `pop_religion_dedup` / `pop_remove_sse2` | Deduplication and SSE2 removal | Removed after isolated 1902 regressions of 0.154 s and 0.496 s respectively. |
| `vc_task_grain` / `invest_dedup` | Country chunk sizes and investment deduplication | In [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878, the longest tasks were inside individual countries or markets. Deduplication found only 103 matches. Both were removed. |

### 2.4 Implementation pitfalls (`v0.5.0`)

- **MinGW UCRT64 `thread_local` emits `__emutls_get_address`**: Avoid `thread_local` counters or unbatched atomic `fetch_add` on multi-million-call hot paths (`goods_price_fast`, `oos_checksum_fast`, `state_trades_p1`); verify `emutls=0` and `lock=0` via `-S` assembly checks (plus zero-frame leaf checks for `push`/`sub rsp`/`call`).
- **Vanilla `1.15.3` `CTickTask_UpdateStateInfrastructure` (`0xdde080`) data race**: Parallel chunking by `workers + 1` reorders adjacent-state updates across machines with different core counts, causing non-idempotent `travel_connection` (`idx=18`) deltas and unlocked `[world+0x4958]` races that surface as `4:Counters` OOS. Serialize `0xdde080` via bit `2` in multiplayer (`infra_sync_fix`); post-hoc `[world+0x4958]` sorting (`region_order`) alone runs too late. The infrastructure hook is installed separately after the core hooks are active. On failure, `infra_sync_fix_skipped` indicates that this machine retains the original update path while other optimizations remain active.
- **Profile diagnostics**: `-DV3_PROFILE` builds also emit `[diag_oos_fast]`, `[diag_infra_fix]`, `[state_trades_p1]`, `[diag_wave3]`, `[diag_invest_eval]`, `[multicore_boost]`, `[low_mem_gfx]` and `[stream_save]`. Release strips hot-path telemetry.

## 3. Runtime diagnostics in v0.4.3

`V3Performance\v3perf_error.log` covers activation, stalls, errors, multiplayer events, crashes and shutdown without additional configuration.

### 3.1 Logging and rotation

`src/shared/diag_log.hpp` writes to `<Victoria 3>\binaries\V3Performance\v3perf_error.log` or, if unavailable, `%TEMP%\v3perf_error.log`. Logs exceeding 2 MiB (2,097,152 bytes) rotate to `v3perf_error.prev.log`.

1. **Startup.** `src/launcher/play.cpp` records `launch_started`, `launch_attempt`, `launch_result`, `dll_corrupt_or_blocked` and `smart_app_control_blocked` as applicable. `src/bootstrap/version.cpp` reports invalid tokens or sets the activation source (environment or token). `V3Run()` logs `session_active`.
2. **Player snapshots.** `src/performance/engine.cpp` runs these checks only with `!record && mode != memory_only`, avoiding additional snapshot writes during `V3PERF_TEST_TRACE` benchmarks.
   - Every second, `V3HasPendingDiagAlert()` checks for out-of-sync (OOS) events, `Out of sync! Invalid command`, Nakama or Steam disconnects and stalls of at least 1,500 ms. Pending events trigger a `diag_alert` snapshot. Stall alerts have a 15-second cooldown.
   - Every 60 seconds, activity detection fingerprints `task[0..18]`, `extra[0]`, `extra[2..21]` and `extra[24..42]`. It excludes `frames_rendered` and `gui_upd_skips/runs`, which can advance during pauses and menus. Only a changed fingerprint triggers `periodic_snapshot`.
3. **Crashes and shutdown.** In `src/performance/diag/runtime_diag.hpp`, VEH/UEF use the atomic `g_crash_logged` guard and `static char buf[kReportBytes]` (16 KiB) to avoid duplicate reports and limit stack use during `STACK_OVERFLOW`. `log_session_exit()` records final state at process exit.

**Counter format.** The runtime reads **62 slots** from `V3TaskStats[19]` and `V3ExtraStats[43]`. [format_runtime_counters](../../src/shared/build_id_parse.hpp) emits **49 fields** from six task slots (`3, 4, 15, 17, 18, 0`) and all 43 extra slots, including `trade_*`, `mc_*`, `gui_upd_*`, `cnpm_*`, `mkt_*`, `sup_*`, `pop_*` and `qev_*`. The activity fingerprint uses a separate selection.

### 3.2 Stage M1 read-only telemetry in `src/performance/diag/mp_gui_diag`

- **Hook coverage.** Eleven standard sites and one optional site at `0x167fca0` each have a 24-byte signature check. The last site is excluded when `timing` or `wall_profile` is active to avoid conflicts with `wall_profile.cpp`. `hooks_mask` records successful sites. An individual preparation failure skips that site without blocking `V3StartTasks`.
- **Shared observers.** Three atomic `set_*_observer()` slots at `0x366bae0` (`xfer_start`), `0x3695090` (`hotjoin_ser`) and `0x3b6cb60` (`steam_send`) let Stage M3 reuse existing hooks.
- **Crash handling.** Four non-nested leaf locks use `std::atomic_flag` and bounded `SpinGuard(flag, 2000)` acquisition. If a worker crashes holding a lock, `V3FormatDiagSummary` can skip the affected section after a short spin.
- **Fixed-size storage.** The following buffers avoid heap allocation.
  - `first_14_days[14]`, `top_8_slowest_days[8]` and a seven-bin histogram (under 250 ms to at least 15 s) exclude pauses and main-menu time. Daily records include `dur_ms`, `qev_0918_ms`, `inv_167fca0_ms`, `gfx_ms` and `sess_cmd_ms`.
  - `queue_eval_fast::diag_snapshot()` aggregates release-build performance counter (QPC) timings for `on_0918e00` (calls, total and peak) plus `mp_bypass`, `tooltip_bypass` and `ungated_08c60a0/09649b0/0dda1c0` counts.
  - `LogEntry[64]` deduplicates `CPdxLog::Log` via FNV-1a over `(file_basename_hash, line, cat, level)`. Input is capped at 65,536 bytes and copies at 191 bytes. It strips line breaks and replaces Windows user paths with `\Users\<user>\`.
  - `FreezeEntry[32]` records `gfx`, `sess_cmd`, `hotjoin_ser` and `day_tick` stalls of at least 250 ms. `OosReport` stores up to 16 divergent checksum categories. `DisconnectEntry[8]` stores `fnv1a_32_u64` hashes of Steam IDs. `ClickDropEntry[16]` tracks silently dropped multiplayer clicks.
- **Summary sections.** `V3FormatDiagSummary` emits `[diag_runtime]`, `[diag_days_first14]`, `[diag_days_top8]`, `[diag_qev_inv]`, `[diag_gui_pace]`, `[diag_mp]`, `[diag_freezes]` and `[diag_pdx_logs]`.

### 3.3 Task random draw tracing (`-DV3_PROFILE`)

`seed_trace` is off by default. Set `V3PERF_SEED_TRACE=1` and optionally limit logical hours to the inclusive range `V3PERF_SEED_TRACE_WIN=<first>,<last>`. It shares an existing task timing hook or hooks `0x1480100` directly. A 4,096-entry ring records `RANDOM_COUNT` and command counts before and after each task, keyed by session generation, logical hour, role and task RVA. Reentrant calls are skipped. `[diag_seed_trace]` reports writes and drops. `[seed_trace]` lists up to 32 recent entries with nonzero random draw deltas. Align sessions and logical hours before comparing peers. Release collects no seed trace.

## 4. Offline test matrix

The table lists selected tests. See [build.ps1](../../build.ps1) for the full list. Both release and `-TaskTiming` builds run `eval_goods_test`. The profiling build keeps the valuation probe in game. Run the Python tests separately via `python -B -m unittest discover -s tests -t . -p "test_*.py"`. The tests do not require a running game. Keep `-t .` so discovery imports `tests/__init__.py` and adds `scripts/` to the import path.

| Area | Test targets | Count | Coverage |
|---|---|---:|---|
| Launcher and diagnostics | `build_id_test`, `mp_gui_diag_test`, `infra_sync_fix_test`, `load_crash_guard_test`, `seed_trace_test`, `auto_resync_test`, `play_test` | 7 | Load crash guard, seed windows and ring, automatic resync, PE parsing, counter formatting including all 43 extra slots, runtime snapshots, `0xdde080` flag/role/env gating, pause exclusion from first 14 and slowest 8 days, FNV deduplication, `\Users\<user>\` redaction, eight-thread concurrency, `.launch_armed` and clock skew, default Steam and `--direct`/`--launcher` argument parsing, `dowser` fallback and Smart App Control errors |
| Scheduling, waiting and pacing | `scheduler_test`, `topology_test`, `multicore_boost_test`, `queue_test`, `pace_test`, `wait_test` | 6 | Pool quotas and LPT, CPU set ordering, `feature::valid()` exclusions, `player` mask, 96-hour grace period, multiplayer wall-clock idle pacing and calibrated waits |
| Map and UI | `diorama_opt_test`, `marker_diff_test`, `military_cache_test`, `gui_update_fast_test` | 4 | Same-frame restoration at close zoom, marker differences, 2,048-slot TLS cache invalidation, single-player 4-tick and multiplayer wall-clock widget traversal skipping and `0x4bc` stamps |
| AI and paths | `ai_fast_test`, `action_batch_test`, `astar_fast_test`, `supply_astar_fast_test`, `ship_queue_batch_fast_test` | 5 | Ship queue deduplication and refresh scope, bit-exact `isqrt` boundaries, A* open sets and fallback, both supply searches and `UpdateAI` caches |
| Population and migration | `pop_fast_test`, `employment_commit_fast_test`, `pop_set_fast_test`, `cnpm_fast_test`, `cnpm_pool_test`, `growth_test`, `migration_test`, `migration_commit_test`, `population_test`, `pop_test` | 10 | Qualifications and SSE2 employment commits, O(1) shadow indexes for interest groups and movements, CNPM pool growth, work stealing, late helpers and deterministic merging, migration lookups and commits, offline population model |
| Economy and markets | `state_trades_fast_test`, `employment_candidates_test`, `market_delta_fast_test`, `goods_price_fast_test`, `queue_eval_fast_test`, `invest_priority_fast_test`, `invest_eval_fast_test`, `building_eval_fast_test`, `eval_goods_test` | 9 | Investment goods eligibility, capacity, ownership and fallback without supplied orders, building eval atomic refcount halving and release, investment pruning and goods pricing, Trade cache generations and `0xda4650` P1 in-place snapshot restore, employment candidate bucketing, fixed-point overflow and clamping, `goods_price_fast` map ops, Robin Hood key isolation and `QevDiagSnapshot`, Wave 3 `0x166b2d0` eligibility/reentrancy/PRNG split and shadow parallel checks |
| Memory and saves | `task_pool_test`, `save_capacity_test`, `oos_checksum_fast_test`, `low_mem_gfx_test`, `tex_share_test`, `shader_reflect_mini_test`, `font_map_ro_test`, `particle_pages_test`, `stream_save_test` | 9 | Shared particle pages, cross-thread release, texture override restoration, trim triggers, SHA-256 texture deduplication, mini shader reflection COM lookups, read-only font mapping and sharing fallback, save stream readback, Concurrent task object pooling, save buffer reservation, Fletcher-16 `0xffff` chunked folding and lock-free token writes |
| Session lifecycle | `session_reset_test` | 1 | Signature rejection, rollback, cross-thread invalidation and exception unwinding |
| Joining and formations | `combat_join_test`, `region_order_test` | 2 | Fixed-point combat modifiers, region membership and ordering |
| Release only | `join_rebuild_test` | +1 | Host rebuild signature checks, rollback on partial installation and cleanup on exceptions |
| Profiling only | `predictions_test`, `schedule_trace_test`, `dependency_join_test`, `join_deflate_test`, `mp_unlock_test`, `updateai_commit_probe_test`, `formation_trace_test`, `weekly_trace_test`, `valuation_test`, `wave3_test` | +10 | Predictions, schedule tracing, dependency joins, compression, transfer limits, experiment selection, AI changes and formation sampling |
| Python | `tests/test_v3.py` (28), `tests/test_extract_pops.py` (2) | 30 | Build checks, historical CSV formats spanning 32–92 columns, rotated log archives, digest checks, exit status, naval battle token normalization, Mod digests and population extraction |
| Multiplayer scripts | `tests/test_mp.py`, `tests/test_formation_compare.py` | 77 | Startup options, activation evidence, shared intervals and missing data |
| Benchmark scripts | `tests/test_benchmark_*.py`, `tests/test_compare_custom.py`, `tests/test_pop_delta.py`, `tests/test_tick_timer.py` | 77 | Fixture setup, saves, comparisons, population deltas and tick timing |
