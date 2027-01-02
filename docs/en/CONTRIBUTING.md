# Contributing to V3 Performance

[简体中文](../CONTRIBUTING.md) | **English** · [Home](../../README.en.md)

## Core requirements

1. **Preserve gameplay rules.** Keep AI decisions, economic results and random number sequences consistent.
2. **Keep saves compatible both ways.** With the same game and mod setup, the game should load existing saves with the patch and load saves made with the patch after it is disabled.
3. **Avoid substantial visual degradation.** Small differences are acceptable if maps, battles and UI remain legible.

## Engineering requirements

- Apply optimizations in memory. Leave existing files and saves untouched.
- Before enabling a change by default, run the standard 120-day comparison. [scripts/compare.py](../../scripts/compare.py) must report `same_simulation: true` and empty `added_errors` and `removed_errors` objects.
- Until a simulation shortcut passes real two-client tests without desyncs, check the multiplayer flag at `[base + 0x5c9d578]` and use original behavior in multiplayer.
- Verify each hook’s entry or call-site signature before enabling it. Prefer 24 bytes. Roll back the batch on core hook failure. Optional `mp_gui_diag` hooks can fail individually.
- Share approved [benchmark saves](../save/README.md) through Git LFS only.
- Keep machine-specific paths, usernames, Steam IDs, private fixtures and raw logs out of commits. Use placeholders in documentation.

## Project layout

- The root holds the [English](../../README.en.md) and [Chinese](../../README.md) home pages, [build.ps1](../../build.ps1) and [deploy.ps1](../../deploy.ps1).
- [src/](../../src/) separates [engine optimizations](../../src/performance/), the [native mod framework and public plugin interfaces](../../src/framework/README.md), the [DLL entry point](../../src/bootstrap/), the [launcher and Steam scripts](../../src/launcher/) and [shared headers](../../src/shared/).
- [scripts/](../../scripts/) contains Python tools and helpers, including [benchmarking](../../scripts/benchmark.py) and [population extraction](../../scripts/extract_pops.py).
- [tests/](../../tests/) holds Python tests and the [deployment test](../../tests/test_deploy.ps1).
- [docs/](../) holds Chinese guides, results and release notes. English guides use the same filenames in [docs/en/](./).

## Build and deploy

Use Windows x64, PowerShell, MSYS2 UCRT64 with GCC 13+ (C++20) and Python 3.11+ (CI uses 3.12). The build searches `-Toolchain`, `V3_TOOLCHAIN`, `.local/toolchain.txt`, `PATH` and the default UCRT64 folder, in that order.

The script uses Ninja from `PATH` or installs it under `.local/ninja/` with pip. Install Ninja and Zig ahead of time for offline builds. Compilation runs in parallel and reuses objects in `.local/native/` when flags and dependencies match. Both configurations share output paths, so build them in sequence. An unchanged build should print `ninja: no work to do.` and still run all native tests.

After upgrading Zig in place, move `.local/native/` aside before rebuilding. Ninja may otherwise reuse the previous framework DLL. To also bypass optional ccache, set `$env:CCACHE_DISABLE = '1'` in the current shell.

**Install only one project entry.** Close the game and launcher before deployment. For the [plugin](#optional-plugin-entry-for-an-existing-third-party-versiondll) entry or [built-in chain forwarding](#built-in-chain-forwarding), stop before the standard deployment command and use the matching instructions below.

**Upgrading or uninstalling the standard entry?** Before rebuilding, save the matching `dist` or `dist-plugin` folder outside the build directory as `$oldDist`, set `$gameDir` to the installed `binaries` directory, and run `./deploy.ps1 -GameDir $gameDir -UpgradeFrom $oldDist` (add `-Plugin` for the plugin entry; chained setups keep their existing configuration). The script recognizes 9-, 10-, 13-, and 20-file layouts, verifies every installed file's SHA-256 before moving old files to `.local/removed-*`, and refuses to overwrite unfamiliar files or unverified dual-root setups. For uninstalling, run `./deploy.ps1 -GameDir $gameDir -Uninstall` with the matching build.

**Migration & rehearsal.** Use [scripts/rehearse_upgrade.py](../../scripts/rehearse_upgrade.py) for disposable read-only rehearsals, and [scripts/v3_migrate.py](../../scripts/v3_migrate.py) (also available via `v3mf_manager.py migrate <plan|apply|resume|rollback|status>` in a full checkout; sparse checkouts of `src/framework/` still work without it) for transactional legacy migration with resume/rollback. Legacy `V3ModFramework\` directories are only removed after verifying `install_receipt.json` and the entry SHA-256 (any `Play.exe` or `V3TaskQueue.dll` blocks removal); same-path content conflicts preserve both copies and halt old-root cleanup; `binaries\freight\` and third-party plugins are protected; migrated third-party plugins invalidate old `trust\*.allow` grants and require explicit re-approval. Core runtime logs (`v3perf_error.log`, `v3mf.log`, `updater.log`) remain in the active data root for tool compatibility, while `logs\` and `cache\` are reserved extension/plugin subdirectories migrated losslessly alongside root logs.

Run commands from the repository root. `python -B -m unittest` discovers `tests/test_*.py` (including `tests.test_release_archive`, which checks cross-file parity for the 20-file release manifest and 14 reserved chain DLL names). To run one module, use a command such as `python -B -m unittest tests.test_mp`. The deployment test uses temporary files. Run `tests/bootstrap.py` separately after each build because it checks the compiled files. Offline test suites do not replace real-game launch, multi-plugin runtime, or two-PC multiplayer verification.

**Fresh installation or reinstall.** Both builds write to `dist`. Build the [unified profiling version](BENCHMARKING.md#diagnose-slow-ticks-and-autonomous-investment) first and production last. Stop if a step fails.

```powershell
$gameDir = '<Victoria 3>\binaries'  # Replace with the actual path
python -m pip install psutil
python -B -m unittest
./tests/test_deploy.ps1
./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap
./build.ps1
python -B -m unittest tests.bootstrap
# Stop here for offline testing, the plugin entry or chain forwarding.
./deploy.ps1 -GameDir $gameDir
```

### Optional plugin entry for an existing third-party version.dll

Source builds also produce `dist-plugin/`. Use it only with a trusted host that loads `binaries\plugins\V3PerformanceLoader.dll` early in `victoria3.exe` and keeps it loaded until the process exits. The presence of `version.dll` alone does not establish plugin support. This project neither installs nor configures a host. The standard release still uses `dist/`.

Each development output contains **20 files**. The entry differs (`version.dll` vs. `plugins\V3PerformanceLoader.dll`), and the 19 files under `V3Performance\` are identical: `Play.exe`, the three Steam scripts, `V3TaskQueue.dll`, `V3ModFramework.dll`, five built-in plugin pairs (`<id>.dll` + `plugin.json`), and three `content_packs\v3mf.settings\` menu assets. Builds no longer emit the retired `V3Performance.dll`, `V3Memory.dll`, or `V3Scheduler.dll`. Run `V3Performance\Play.exe --licenses` to read the embedded project, MinHook and V3ModFramework licenses. Incremental builds remove the old `MinHook-LICENSE.txt` from both output directories. If both the old build and the installation contain this file, uninstall verifies it along with the other files before moving anything. If only the installation has a copy, uninstall leaves it in place.

Complete the offline checks above, skip the standard deployment command and keep both output directories from the same build. Close the game before deploying.

```powershell
./deploy.ps1 -GameDir $gameDir -Plugin
```

Start through `V3Performance\Play.exe` as usual and check this session's log in the [troubleshooting guide](TROUBLESHOOTING.md). Install only one project entry at a time. To upgrade or switch modes, close the game and run `./deploy.ps1 -GameDir $gameDir -Plugin -Uninstall` with the matching old build before rebuilding. The script verifies all hashes before moving the project files. It leaves the third-party `version.dll`, other plugins and logs in place. If only logs remain, move them elsewhere and remove the empty `V3Performance` directory before reinstalling. Check unfamiliar files before moving them.

### Built-in chain forwarding

The standard `dist/version.dll` includes chain forwarding directly, so there is only one release ZIP. When deploying alongside a trusted third-party `version.dll`, rename it to `version_orig.dll` (or write a custom single-line `.dll` filename in `V3Performance\chain_dll.txt`, avoiding the 14 reserved project/system DLL names including `v3mod_framework.dll` and the five `v3_*.dll` built-in plugins) before copying the 20 standard files, or use `deploy.ps1 -ChainName`:

```powershell
# Atomically rename the existing third-party version.dll and restore it on uninstall
./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll
./deploy.ps1 -GameDir $gameDir -Uninstall

# Or use a custom name (also writes V3Performance\chain_dll.txt)
./deploy.ps1 -GameDir $gameDir -ChainName custom_third.dll
./deploy.ps1 -GameDir $gameDir -Uninstall
```

- `./build.ps1` builds `.local/chain-test/{host.exe, partner.dll, partner2.dll, partner_no_exports.dll}`. Run `python -B -m unittest tests.bootstrap tests.chain` to exercise the real `dist/version.dll` across default forwarding, custom `chain_dll.txt` parsing/rejection, zero-export DLLs, missing/failed loads, non-`victoria3.exe` hosts, and mismatched game builds.
- `./tests/test_deploy.ps1` tests `-ChainName version_orig.dll`, custom `-ChainName`, invalid names, mutual exclusion with `-Plugin`, and install/uninstall rollback using temporary fixtures.
- For live testing, use an isolated copy and verify `stage=version_chain` alongside `stage=runtime`/`reason=session_active`, the partner DLL's behavior, save loading, exit, and direct launches with optimizations disabled. Keep third-party files, local paths and raw logs out of commits.

## Adding an optimization

1. Confirm the exact [game build, ABI, layout and locks](ENGINE_RE_NOTES.md). Check for conflicts with other hooks, including diagnostics and profiling.
2. Add a bit in [features.hpp](../../src/performance/scheduling/features.hpp). Keep retired bits 47, 48, 51, 56, 57 and 59 reserved. Declare dependencies and exclusions in `valid()` and add compile-time checks in [queue_test.cpp](../../src/performance/scheduling/queue_test.cpp).
3. Keep hot paths free of heap allocations. Fall back on invalid inputs, errors or reentry. Isolate portable logic, test boundaries, concurrency and multiplayer fallback, and register tests in [build.ps1](../../build.ps1). Resolve warnings even though `-Werror` is off.
4. Follow the [benchmark guide](BENCHMARKING.md). Verify the actual mode in `engine.csv` before attributing gains. Standard commands clear experiment variables. Compare base, default and candidate under the same conditions.
5. Promote only repeatable improvements with matching simulation and error checks. Update `feature::player`, `TASK_MODE` in [scripts/v3.py](../../scripts/v3.py), tests and comparison tools. Preserve historical CSV compatibility.

## Before submitting

- **Simulation** — describe the affected logic and provide comparison results.
- **Save handling** — load an old save with the patch, save separately, disable the patch, reload and continue. Hashes alone cannot verify this.
- **Rendering** — compare the same scene at different zoom levels and in motion. Check legibility and normal refresh after idle Speed 5, input and pause.
- **Code** — run both builds and Python tests. Exclude generated files, game data and local paths.
- **Documentation** — update the relevant Chinese reference with reusable findings and verification steps. English guides summarize the workflows. Update affected instructions when they change. Keep raw benchmark tables in [docs/RESULTS.md](../RESULTS.md). `scripts/check_docs.py` runs on Python 3.11+ (including Python 3.13 via a built-in surrogate-free `GithubSlugger` compatibility fallback with golden anchor checks).

```powershell
python -m pip install -r scripts/docs-requirements.txt
python -B scripts/check_docs.py
```

[Architecture](ARCHITECTURE.md) · [Roadmap](ROADMAP_SPECS.md) · [Results](RESULTS.md) · [Troubleshooting](TROUBLESHOOTING.md)

Contributions are published under the [project license](../../LICENSE). MinHook retains its [BSD-2-Clause license](../../third_party/minhook/LICENSE.txt).
