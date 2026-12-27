# Running and reproducing benchmarks

[简体中文](../BENCHMARKING.md) | **English** · [Home](../../README.en.md)

[Results](../../RESULTS.en.md) · [Build and deployment](../../CONTRIBUTING.en.md) · [Original measurement tables](../../RESULTS.md)

The README reports **five 120-day tests of v0.4.1 under DX11**. The repository includes the test code and summarized results. See [benchmark saves](../save/README.md) for availability and on-demand Git LFS downloads. Game files, mods and raw run directories are not distributed. You can run the offline unit tests from a fresh checkout. Reproducing historical runs requires additional inputs.

## Scenarios and inputs

The table lists the options currently supported by [benchmark.py](../../benchmark.py). Use the same options for both `base` and `tuned`. Selecting a year still requires the matching files.

| README scenario | Options | Current measurement window | Required inputs and limitations |
|---|---|---|---|
| 1894 · Lightweight save | `--year 1894 --navy-copy` | 120 days | `warm/save games/input.v3` must match `INPUT_HASH`. Supply the two pinned naval mods. |
| 1902 · Multi-front war | `--war 1` | 120 days | January war save, matching run manifest, and copies of the naval mods. The July save is a separate scenario. |
| 1920 · Late game with a major mod | `--year 1920` | 120 days | Save, manifest, and matching mod under `iw1920`. |
| 1878 · Multiplayer save | `--year 1878` | **60 days** | Requires the save, manifest, and mod under `vc1878`. This command cannot reproduce the 120-day window in the README. |
| 2009 · Modern-day scenario | No CLI option | N/A | Historical results only. |

Paths are relative to the local `.local/` directory. All scenarios require `warm/pdx_settings.json` and a populated `warm/shadercache`. Naval scenarios also require `warm/content_load.json` and matching copies under `navy/`. See `fixture_save()` and `replay()` for input validation. The current script saves every six months. The historical 1878 and 2009 runs used monthly autosaves.

## Run a comparison

1. Use Windows x64, Victoria 3 1.15.3 on Steam, Python 3.11+, and `psutil`. Check that `EXE` in [v3.py](../../v3.py) points to your game executable. The deployment script's `-GameDir` option leaves that path unchanged.
2. Prepare matching inputs, deploy the release build using the [contributing guide](../../CONTRIBUTING.en.md), and keep the same `dist` contents throughout. Close the game and check that no unused launch token remains. Run one test at a time because the script moves and reuses the shader cache.
3. For the 1894 scenario, run the following commands from the repository root. Note the directory printed after each run and substitute those paths in the comparison command.

```powershell
python -B benchmark.py base --year 1894 --navy-copy
python -B benchmark.py tuned --year 1894 --navy-copy
python -B compare.py ".local/<base_run>" ".local/<tuned_run>"
```

One A/B pair measures the difference for that pair alone. For an ABBA test, run a second pair in the order `tuned → base`. Pass the baseline directory first to both comparisons. Keep each result, the run order, and the aggregation method.

Keep the hardware, graphics backend, mod contents and load order, autosave interval, and worker count fixed. Warm up for the first month, then measure the scenario's window from the first day of the next month. Record elapsed time, game days per second, CPU cycles, and the slowest weekly update. Divide baseline time by tuned time to calculate speedup.

## Isolate an optimization

The standard commands run the default feature set. At startup, `benchmark.py` clears inherited `V3PERF_*` variables. `Play.exe` also clears experimental settings. Setting `V3PERF_TASK_TEST` in the shell alone has no effect.

The public CLI has no option to select a single experimental feature. A development harness must pass both `V3PERF_TEST_TRACE` and `V3PERF_TASK_TEST` to the game process at launch. Check the recorded mode in column 9 of `engine.csv` (`r[8]` in [compare.py](../../compare.py)) against the intended bitmask before attributing any gain to a single optimization.

## Preserve the complete error history

The game keeps five rotated error logs. During a replay, `benchmark.py` copies closed segments to `error-history/`. At exit, it records their ordered SHA-256 digests followed by the digest of the final `error.log` in `run.json`. Keep the entire run directory together locally.

Comparison requires an explicit integer exit code of zero. Each rotation counts once, including segments with identical contents. Errors cover the whole run, including warm-up and the wait for the checkpoint. Repeat runs with a missing segment, lost rotation or digest mismatch. A legacy run without a manifest must have `error.log`, no archive directory and fewer than five consecutively numbered backup logs.

## Interpret the results

- **Simulation.** Check that [compare.py](../../compare.py) reports `same_simulation` as true and both `added_errors` and `removed_errors` as `{}`. Empty differences mean the runs had matching errors. Existing errors may remain.
- **Save state.** `same_save_state` compares normalized state after removing variable header fields and local timestamp metadata. The simulation comparison also normalizes known tooltip tokens for applicable scenarios. Neither check establishes byte-for-byte file equality.
- **Save compatibility and visuals.** Follow the [pre-submission checks](../../CONTRIBUTING.en.md) to test loading saves in both directions and compare the same scene with and without the patch.
- **Long-term stability.** Report crashes, divergence, and missing control runs separately. The [century-long tests](../../RESULTS.en.md) and 120-day benchmarks answer different questions.

## Read-only Speed 5 timer

[tick_timer.py](../../tick_timer.py) measures an existing game or reads saved logs. It never starts, pauses or closes the game. Choose one command.

```powershell
python -B tick_timer.py --live
python -B tick_timer.py --history "<logs>\dedicated_server.1.log" "<logs>\dedicated_server.log" --start 1894-02-01 --days 120
```

- Live mode requires one running game and a `dedicated_server.log` that records ticks. It looks under Windows Documents by default. Use `--log` to select another file. If the speed is unknown, switch to Speed 4 and back to 5. Timing starts on the first of the month following the first new Speed 5 tick. The 120-day window includes 481 timestamps. A pause, speed change or gap resets the window. The timer stops after ten minutes.
- For history, pass one or more logs from the same session in chronological order. Timestamps have one-second resolution. Omit `--start` for the same next-month rule. `--days` defaults to 120. Both modes use 365-day game years.
- `days_per_second` reports simulation speed. Live timing uses log arrival times, which may be affected by buffering. Filtered events, process resource samples and `results.json` stay in `.local/ticks_*/`. History only prints results. Neither mode verifies patch activation or simulation equivalence.
