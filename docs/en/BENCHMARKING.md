# Running and reproducing benchmarks

[简体中文](../BENCHMARKING.md) | **English** · [Home](../../README.en.md)

[Results](RESULTS.md) · [Build and deployment](CONTRIBUTING.md) · [Original measurement tables](../RESULTS.md)

## Benchmark a local save

A local save does not require the historical `warm/` fixtures. [Build and deploy the standard release](CONTRIBUTING.md) and keep its matching `dist/` directory. Run the game once with the intended mod playset to generate `pdx_settings.json` and `content_load.json`. Close the game and keep Steam running. From the repository root, replace the placeholders and run these commands in order.

```powershell
$game = '<Victoria 3>'
$save = '<path-to-save.v3>'
python -B scripts/benchmark.py base  --game-dir "$game" --save "$save"
python -B scripts/benchmark.py tuned --game-dir "$game" --save "$save"
python -B scripts/compare.py ".local/<base_run>" ".local/<tuned_run>"
```

- `--game-dir` accepts the game root, `binaries` or `victoria3.exe`. Settings default to the game user directory under Windows Documents. To override it, add `--user-dir "<Victoria 3 user directory>"` to both runs. Use `--visible` consistently and leave the game untouched. Do not combine `--save` with a pinned scenario.
- Both runs check installed files against the SHA-256 hashes in the matching `dist/` build. Current builds embed license notices in `Play.exe` and have six files. Older builds also require a matching `V3Performance/MinHook-LICENSE.txt` in both locations. `scripts/compare.py` accepts archived runs from either layout. If the patch was installed for the baseline, both runs must list the same files and hashes.
- The runner accepts dated `SAV0100` text and `SAV0103` binary saves. Each run gets a private copy of the save, settings and playset. Installed mod content is read in place. Keep the workspace separate from the inputs. Runs share a dedicated shader cache and must run sequentially. The runner checks the installation and any pending `.launch_armed` token before preparation and again before launch. A pending token stops the run without being consumed. The workspace lock does not cover `Play.exe`. Avoid launching the game in parallel. Keep the `error_log_sha256` manifest in `run.json` and the corresponding logs for both custom runs.
- Timing starts on the first of the following month and lasts 120 game days on a 365-day calendar. The game continues to the day after the next half-yearly autosave. For example, a January 1843 save measures February 1 to June 1 and compares the July 1 checkpoint.
- Both preset and local saves require one complete DLC list ending at the Mod heading. Presets must also load exactly the expected mods in order. Adjacent headings explicitly declare an empty list. The comparison checks both the declared files (`dlc`) and the folders mounted under the game’s DLC directory (`mounted_dlc`). Missing or ambiguous evidence, store lookup failures and differences between runs invalidate the comparison.
- Use the run directories printed by both commands. The comparison checks input hashes, mods, DLC, workers, renderer, dates and engine evidence. Historical naval token exceptions never apply to local saves. A zero counter does not establish that an optimization worked. Keep saves, settings, absolute mod paths and logs private in `.local/`. Redact any identifying details before sharing results.

### Set and verify worker threads

Single-player `base` and `tuned` runs use the game defaults. New runs record `null` for both `taskthreads_requested` and `taskthreads`. The multiplayer runner still accepts `--taskthreads`. Older archives retain their recorded requests and command checks.

Check `cpus` and `worker_counts` in `run.json` and the corresponding reports. The runner reads the logical processor count with Windows `GetNativeSystemInfo` and checks both `Spawning` lines from the game. A system reporting 16 logical processors should log 12 normal and 6 below-normal workers even when Python reports 8. Missing or conflicting counts fail verification.

The single-player runner archives closed startup segments only. If an observed file disappears before the runner reads its final contents, the run is invalid. Keep the copies under `debug-startup/` and the ordered `startup_log_sha256` manifest in `run.json`. Offline checks verify the segments against the manifest and use them alongside `debug.log` and its numbered rotations to check workers, the renderer, DLC and mods. Retained logs must still confirm a normal exit. Keep these files private.

The game logs both counts before creating the pools. Since v0.5.1, `multicore_boost` can redistribute workers while keeping the same total. Inspect `pool_hook`, `pool_late` and `pool_cfg` in the same process's summary. A planned redistribution such as `12,5->13,4` does not establish the final counts.

### Check scheduler and graphics evidence

Before comparing slow ticks, check these fields in the run manifest and its report. Offline verification uses the archived inputs, logs and engine trace.

| Fields | Interpretation |
|---|---|
| `scheduler_requested`, `task_mode` | Baselines turn patch scheduling off. Tuned runs request the default scheduler and verify the task mask against column nine of `engine.csv`. |
| `scheduler_samples`, `scheduler_active_samples`, `max_ideal_cores` | Across the entire tuned trace, these count all samples, samples with positive column four and the peak number of threads given ideal-processor hints per sample. The first sample can be zero. An all-zero trace fails verification. Hints cannot establish CPU utilization or speedup. |
| `visible`, `vulkan_requested`, `renderer` | The first two fields record launch requests. The observed backend requires a device selection message from the matching renderer on the same log line. Missing or conflicting evidence invalidates the comparison. |
| `display_mode`, `fps_cap`, `vsync` | Preferences from the verified pre-launch `input_settings.json`. Unspecified or unknown values appear as `null`, distinct from explicit `"off"` or `false`. Measure actual frame rates separately. |

Run `python -B -m unittest tests.test_benchmark_save tests.test_benchmark_install tests.test_benchmark_custom tests.test_compare_custom tests.test_benchmark_threads tests.test_benchmark_config` for offline checks with synthetic data and no game launch.

## Scenarios and inputs

The [five 120-day runs](RESULTS.md#five-120-day-scenarios) compare the original unpatched baselines with `v0.5.0` under DX11. The repository includes the test code and summarized results. See [benchmark saves](../save/README.md) for availability and on-demand Git LFS downloads. Game files, mods and raw run directories are not distributed. You can run the offline unit tests from a fresh checkout. Reproducing historical runs requires additional inputs.

The table lists the options currently supported by [scripts/benchmark.py](../../scripts/benchmark.py). Use the same options for both `base` and `tuned`. Selecting a year still requires the matching files.

| README scenario | Options | Current measurement window | Required inputs and limitations |
|---|---|---|---|
| 1894 · Lightweight save | `--year 1894 --navy-copy` | 120 days | `warm/save games/input.v3` must match `INPUT_HASH`. Supply [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). |
| 1902 · Multi-front war | `--war 1` | 120 days | January war save, matching run manifest, and copies of [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). The July save is a separate scenario. |
| 1920 · Late game with a major mod | `--year 1920` | 120 days | Save, manifest, and matching [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) files under `iw1920`. |
| 1878 · Multiplayer save | `--year 1878` | **60 days** | Requires the save, manifest, and [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) files under `vc1878`. This command cannot reproduce the 120-day window in the README. |
| 2009 · Modern-day scenario | No CLI option | N/A | [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030). See the results table for measurements. |

Paths are relative to the local `.local/` directory. All scenarios require `warm/pdx_settings.json` and a populated `warm/shadercache`. Naval scenarios also require `warm/content_load.json` and matching copies under `navy/`. See `fixture_save()` and `replay()` for input validation. The current script saves every six months. The 120-day runs for 1878 and 2009 used monthly autosaves.

When repeating a test on another day, keep the Steam login state the same and check player slots, mod files and load order. Workshop updates can change the input files. If you reuse a baseline, record any changes and the last checkpoint at which the saves matched.

## Run a comparison

1. Use Windows x64, Victoria 3 1.15.3 on Steam, Python 3.11+, and `psutil`. If the game is outside the [default location](../../scripts/v3.py), add `--game-dir "<Victoria 3>"` to both runs.
2. Prepare matching inputs, deploy the release build using the [contributing guide](CONTRIBUTING.md), and keep the same `dist` contents throughout. Close the game and check that no unused launch token remains. Run one test at a time because the script moves and reuses the shader cache.
3. For the 1894 scenario, run the following commands from the repository root. Note the directory printed after each run and substitute those paths in the comparison command.

```powershell
python -B scripts/benchmark.py base --year 1894 --navy-copy
python -B scripts/benchmark.py tuned --year 1894 --navy-copy
python -B scripts/compare.py ".local/<base_run>" ".local/<tuned_run>"
```

One A/B pair measures the difference for that pair alone. For an ABBA test, run a second pair in the order `tuned → base`. Pass the baseline directory first to both comparisons. Keep each result, the run order, and the aggregation method.

Keep the hardware, graphics backend, mod contents and load order, autosave interval, and worker count fixed. Warm up for the first month, then measure the scenario's window from the first day of the next month. Record elapsed time, game days per second, CPU cycles, and the slowest weekly update. Divide baseline time by tuned time to calculate speedup.

## Diagnose slow ticks and autonomous investment

Close the game and uninstall any previous build with its matching files as described in [Contributing](CONTRIBUTING.md). Follow the local save setup above. This single-player example uses the standard entry. Keep this build to uninstall it before rebuilding for production.

```powershell
$gameDir = '<Victoria 3>\binaries'
$save = '<path-to-save.v3>'
./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap tests.test_benchmark_timing tests.test_weekly_tasks tests.test_investment_report
./deploy.ps1 -GameDir $gameDir
python -B scripts/benchmark.py tuned --game-dir "$gameDir" --save "$save"
python -B scripts/weekly_tasks.py ".local/<run>" --offset 4 --details
```

Use the same `tuned` command with either build. The production build writes `results.json`. A `-TaskTiming` build automatically captures all three traces over the scenario's usual 60 or 120 days and writes `weekly.json`. Only `tuned` accepts a diagnostic installation. The last command rechecks the archive and prints per-tick details.

Before copying inputs, the runner checks the matching `V3FlushDiagnostics` interface in the engine and task DLLs and the task DLL's valuation format. Rebuild and deploy both modules together. The runner rejects older builds with individually selectable traces even when the interface name matches. The multiplayer runner also checks the interface pair before launch and requires snapshot support for nonzero modes.

A complete capture contains individual task intervals in `engine.csv.timings`, investment counters in `engine.csv.weekly.valuation` and per-tick totals in `engine.csv.weekly`. Invalid traces stop publication before any file is opened. A temporary file error allows a retry from the first unpublished file. The weekly summary is published last.

- In `weekly.json`, `days` breaks each day into four ticks and `hours` groups tasks by time of day. Elapsed time includes outer tasks, unattributed execution and the gap before the next tick. Nested calls are included in their parents.
- `--offset` counts days from the start modulo seven. By default the report selects the slowest group by **mean full-day duration**, then compares its midnight ticks with the other six groups. Use the same offset across runs.
- `task_timing.tasks` lists peak and mean duration per call. Use the zero-based `max_tick` for the selected window and the one-based `max_sequence` for the source row. The timeline shares timestamps with task totals. Counts and elapsed counter units must match for every task in every tick, including the three guards. Guards are excluded from the report.
- Check `valuation.rows` for candidates, evaluations and estimates per tick. Equal scoring pass counts can hide different workloads. Mode 2 is part of scoring. Equal mode 2 and scoring call counts require equal elapsed counter totals. Concurrent worker times in `estimate_ms` overlap. Use `us_per_estimate` to examine cost per call and keep worker totals separate from wall time.
- After subtracting attributed helper work, direct estimate time cannot exceed mode 2 time multiplied by the smaller of direct workers and direct estimates. A complete window with no estimates keeps its task report and returns `null` for `estimate_ms` and `us_per_estimate`. Exclude it from valuation comparisons.
- The current run uses the default parallel state evaluation policy. Starting with v0.5.1, it skips unreachable outcomes while keeping the original draw order. The inner goods loop has a separate optimization. Keep the same build and inputs when comparing work counts. Offline verification still supports earlier partial captures, v3 archives with parallel evaluation disabled and v2 archives without helper statistics.

- Compare `valuation.totals.wave3` with each tick's `valuation.rows[i].wave3`. The dispatch rate `hit_pct` includes fallbacks in its denominator. Check `helper_state_pct` for actual work and `helpers` for the sum of active helpers across dispatches. Disabled hooks yield zero counts and undefined ratios are null. `parallel_ms` includes the caller's join time `wait_ms` and retries. The serial commit loop is timed separately in `commit_ms`, including iteration when no states are committed. The extra scan for branch statistics runs after both timers stop.
- The `helper_*` counters cover all helper work. Only work submitted from the measured candidate contributes to `attributed_*`. That subset is already included in the candidate totals. Keep these diagnostic runs separate from performance comparisons.
- Keep the full run directory locally. Reanalysis verifies file hashes, run evidence and a unique tick alignment within 80 ms. Investment data also requires a −6 game-hour shift and matching mode 2 counts. Recapture incomplete or older traces. Probes add overhead and profiling builds handle some features such as ship queues differently. `compare.py` rejects these diagnostic runs. Use a separate production build and paired benchmarks for speed claims.

## Isolate an optimization

The standard commands run the default feature set. At startup, `scripts/benchmark.py` clears inherited `V3PERF_*` variables. `Play.exe` keeps only the `V3PERF_` preferences for `PACE_MS`, `PACE_MAX_MS`, `MP_PACE_MS`, `GUI_TICKS`, `AUTO_TASKTHREADS`, `LOW_MEM` and `MOD_FRAMEWORK`. A running Steam or launcher process retains its own environment. Setting `V3PERF_TASK_TEST` in the shell alone has no effect.

The public CLI has no option to select a single experimental feature. A development harness must pass both `V3PERF_TEST_TRACE` and `V3PERF_TASK_TEST` to the game process at launch. Check the recorded mode in column 9 of `engine.csv` (`r[8]` in [scripts/compare.py](../../scripts/compare.py)) against the intended bitmask before attributing any gain to a single optimization.

## Preserve the complete error history

The game keeps five rotated error logs. During a replay, `scripts/benchmark.py` copies closed segments to `error-history/`. At exit, it records their ordered SHA-256 digests followed by the digest of the final `error.log` in `run.json`. Keep the entire run directory together locally.

Comparison requires an explicit integer exit code of zero. Each rotation counts once, including segments with identical contents. Errors cover the whole run, including warm-up and the wait for the checkpoint. Repeat runs with a missing segment, lost rotation or digest mismatch. A legacy run without a manifest must have `error.log`, no archive directory and fewer than five consecutively numbered backup logs.

## Interpret the results

- **Memory.** `private_mib` and `working_set_mib` are medians within the timed window. `peak_private_mib` and `peak_working_set_mib` report the highest Windows process counters observed across the run, including loading and subsequent saves. Match `peak_private_observed_s` against `ticks.csv` to locate the first sample that reported the final private commit peak. Samples are about 0.2 seconds apart. Archives without peak counters omit these three fields. New captures append cumulative page faults and private working set bytes to data.csv. `page_faults` counts soft and hard faults between the first and last timed samples. `private_working_set_mib` is the median when every timed sample is available.
- **Simulation.** Check that [scripts/compare.py](../../scripts/compare.py) reports `same_simulation` as true and both `added_errors` and `removed_errors` as `{}`. Empty differences mean the runs had matching errors. Existing errors may remain.
- **Save state.** `same_save_state` compares normalized state after removing variable header fields and local timestamp metadata. The simulation comparison also normalizes known tooltip tokens for applicable scenarios. Neither check establishes byte-for-byte file equality. The July 1902 check accepts two independently verified naval blocks. Each block size selects one pinned digest and one exact tooltip signature, with 106 or 110 occurrences of a single current token. Custom saves use neither exception.
- **Save compatibility and visuals.** Follow the [pre-submission checks](CONTRIBUTING.md) to test loading saves in both directions and compare the same scene with and without the patch.
- **Long-term stability.** Report crashes, divergence, and missing control runs separately. The [century-long tests](RESULTS.md) and 120-day benchmarks answer different questions.

## Read-only Speed 5 timer

[scripts/tick_timer.py](../../scripts/tick_timer.py) measures an existing game or reads saved logs. It never starts, pauses or closes the game. Choose one command.

```powershell
python -B scripts/tick_timer.py --live
python -B scripts/tick_timer.py --history "<logs>\dedicated_server.1.log" "<logs>\dedicated_server.log" --start 1894-02-01 --days 120
```

- Live mode requires one running game and a `dedicated_server.log` that records ticks. On Windows it checks the Documents folder by default. Use `--log` to select another file. If the speed is unknown, switch to Speed 4 and back to 5. Timing starts on the first of the month following the first new Speed 5 tick. The 120-day window includes 481 timestamps. A pause, speed change or gap resets the window. The timer stops after ten minutes.
- On macOS, install Python 3.11+ and `psutil`, then run `python3 -B scripts/tick_timer.py --live`. Live mode looks for the native `victoria3` process and reads `~/Documents/Paradox Interactive/Victoria 3/logs/dedicated_server.log` by default. For a separate user directory, pass its log with `--log`. Memory reporting is limited to median resident size (`rss_mib`). Windows-only CSV fields stay empty. This read-only timer does not load the Win64 patch.
- For history, pass one or more logs from the same session in chronological order. Timestamps have one-second resolution. Omit `--start` for the same next-month rule. `--days` defaults to 120. Both modes use 365-day game years.
- `days_per_second` reports simulation speed. Live timing uses log arrival times, which may be affected by buffering. Filtered events, process resource samples and `results.json` stay in `.local/ticks_*/`. History only prints results. Neither mode verifies patch activation or simulation equivalence.
- **Cross-speed correctness checks:** The strict Speed-5 verifier (`tick_times()`) still rejects non-Speed-5 ticks. To check consistency across Speeds 1–5, mid-run speed changes, repeated pauses or chained third-party DLLs (such as Freight), run `python -B scripts/compare.py --multi-speed <run_a> <run_b>` (backed by `tick_times_any_speed()`). It aligns runs on identical game dates and 6-hour ticks, checks saves and error logs, and extracts `session_active`, `stage=version_chain`, `[diag_mp_modules]` and `[diag_invest_eval]` from `v3perf_error.log` to separate vanilla, chained DLLs and V3 Performance.
