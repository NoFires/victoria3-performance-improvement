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
- [native/](../../native/) contains C++ modules and their tests. [scripts/](../../scripts/) contains Python tools and helpers, including [benchmarking](../../scripts/benchmark.py) and [population extraction](../../scripts/extract_pops.py).
- [tests/](../../tests/) holds Python tests and the [deployment test](../../tests/test_deploy.ps1).
- [docs/](../) holds Chinese guides, results and release notes. English guides use the same filenames in [docs/en/](./).

## Build and deploy

Use Windows x64, PowerShell, MSYS2 UCRT64 with GCC 13+ (C++20) and Python 3.11+ (CI uses 3.12). The build searches `-Toolchain`, `V3_TOOLCHAIN`, `.local/toolchain.txt`, `PATH` and the default UCRT64 folder, in that order.

**Install only one project entry.** Close the game and launcher before deployment. For the [plugin](#optional-plugin-entry-for-an-existing-third-party-versiondll) or [chain](#experimental-chain-entry) entry, stop before the standard deployment command and use the matching instructions below.

**Upgrading or uninstalling the standard entry?** Before rebuilding, set `$gameDir` to the installed binaries directory and run `./deploy.ps1 -GameDir $gameDir -Uninstall` with the matching old `dist`. The script verifies hashes and moves files to a local backup. Check for leftover logs and back them up. Installation refuses to overwrite an existing `version.dll` or `V3Performance` directory.

Run commands from the repository root. `python -B -m unittest` discovers `tests/test_*.py`. To run one module, use a command such as `python -B -m unittest tests.test_mp`. The deployment test uses temporary files. Run `tests/bootstrap.py` separately after each build because it checks the compiled files.

**Fresh installation or reinstall.** Both builds write to `dist`. Build the profiling version first and production last. Stop if a step fails.

```powershell
$gameDir = '<Victoria 3>\binaries'  # Replace with the actual path
python -m pip install psutil
python -B -m unittest
./tests/test_deploy.ps1
./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap
./build.ps1
python -B -m unittest tests.bootstrap
# Stop here for offline testing, the plugin entry or the chain entry.
./deploy.ps1 -GameDir $gameDir
```

### Optional plugin entry for an existing third-party version.dll

Source builds also produce `dist-plugin/`. Use it only with a trusted host that loads `binaries\plugins\V3PerformanceLoader.dll` early in `victoria3.exe` and keeps it loaded until the process exits. The presence of `version.dll` alone does not establish plugin support. This project neither installs nor configures a host. The standard release still uses `dist/`.

Each output contains six files. The entry differs, and the five files under `V3Performance\` are identical. Run `V3Performance\Play.exe --licenses` to read the embedded project and MinHook licenses. Incremental builds remove the old `MinHook-LICENSE.txt` from both output directories. If both the old build and the installation contain this file, uninstall verifies it along with the other files before moving anything. If only the installation has a copy, uninstall leaves it in place.

Complete the offline checks above, skip the standard deployment command and keep both output directories from the same build. Close the game before deploying.

```powershell
./deploy.ps1 -GameDir $gameDir -Plugin
```

Start through `V3Performance\Play.exe` as usual and check this session's log in the [troubleshooting guide](TROUBLESHOOTING.md). Install only one project entry at a time. To upgrade or switch modes, close the game and run `./deploy.ps1 -GameDir $gameDir -Plugin -Uninstall` with the matching old build before rebuilding. The script verifies all hashes before moving the project files. It leaves the third-party `version.dll`, other plugins and logs in place. If only logs remain, move them elsewhere and remove the empty `V3Performance` directory before reinstalling. Check unfamiliar files before moving them.

### Experimental chain entry

For Steam Windows x64 1.15.3 single-player, check the [chain guide](../../README-CHAIN.md#english) first. The trusted third-party `version.dll` must tolerate renaming and delayed initialization. Uninstall any previous entry with its own package. If a file such as `dxgi.dll` conflicts, check which package installed it and which plugins depend on it. Leave shared files in place. Complete the production build above in 64-bit PowerShell with UCRT64. **Skip `./deploy.ps1`.** Building and packaging require no access to the player's DLL.

```powershell
./build_chain.ps1
./build_chain.ps1 -TestOnly
python -B -m unittest tests.bootstrap tests.chain tests.test_package_chain
./tests/test_install_chain.ps1
python -B scripts/package_chain.py local
```

- `dist-chain/` shares five byte-identical files with `dist/` and `dist-plugin/`. Both manifests cover only project files. `chain.sha256` must have exactly six lines.
- `-TestOnly` builds a separate entry restricted to the offline host. Two mock DLLs and separate receipts exercise the same entry, including two delegated APIs, 15 system fallbacks, reentry, concurrency, error codes, changed files, invalid receipts and activation checks. The installer test uses temporary files. Add `-WithJunction` where supported.
- [Packaging](../../scripts/package_chain.py) enforces a 14-file archive and rejects extra files, obsolete manifests and installation receipts. The example writes `release_out/V3Performance-local-chain-win64-v3-1.15.3.zip`. CI validates the chain files and hashes against the standard build without producing a chain archive. Pull requests publish no archives. Public releases ship only the standard package. Keep local builds, third-party files and receipts out of commits.

For a live test, use an isolated copy. Confirm conflicts stop installation before any files move. Extract the ZIP outside the game, back up the original DLL and record its SHA-256. Run `Install.cmd`, launch `V3Performance\Play.exe` and check [both log records for the same process](ARCHITECTURE.md#experimental-chain-entry). Verify the third-party feature, load a save and exit. Repeat with optimizations disabled. Before upgrading or switching entries, close the game and launcher, run the same package's `Uninstall.cmd` under the installing Windows account and verify the restored DLL's hash. Test different system drives, accounts and third-party DLLs separately.

## Adding an optimization

1. Confirm the exact [game build, ABI, layout and locks](ENGINE_RE_NOTES.md). Check for conflicts with other hooks, including diagnostics and profiling.
2. Add a bit in [features.hpp](../../native/scheduling/features.hpp). Keep retired bits 47, 48, 51, 56, 57 and 59 reserved. Declare dependencies and exclusions in `valid()` and add compile-time checks in [queue_test.cpp](../../native/scheduling/queue_test.cpp).
3. Keep hot paths free of heap allocations. Fall back on invalid inputs, errors or reentry. Isolate portable logic, test boundaries, concurrency and multiplayer fallback, and register tests in [build.ps1](../../build.ps1). Resolve warnings even though `-Werror` is off.
4. Follow the [benchmark guide](BENCHMARKING.md). Verify the actual mode in `engine.csv` before attributing gains. Standard commands clear experiment variables. Compare base, default and candidate under the same conditions.
5. Promote only repeatable improvements with matching simulation and error checks. Update `feature::player`, `TASK_MODE` in [scripts/v3.py](../../scripts/v3.py), tests and comparison tools. Preserve historical CSV compatibility.

## Before submitting

- **Simulation** — describe the affected logic and provide comparison results.
- **Save handling** — load an old save with the patch, save separately, disable the patch, reload and continue. Hashes alone cannot verify this.
- **Rendering** — compare the same scene at different zoom levels and in motion. Check legibility and normal refresh after idle Speed 5, input and pause.
- **Code** — run both builds and Python tests. Exclude generated files, game data and local paths.
- **Documentation** — update the relevant Chinese reference with reusable findings and verification steps. English guides summarize the workflows. Update affected instructions when they change. Keep raw benchmark tables in [docs/RESULTS.md](../RESULTS.md).

```powershell
python -m pip install -r scripts/docs-requirements.txt
python -B scripts/check_docs.py
```

[Architecture](ARCHITECTURE.md) · [Roadmap](ROADMAP_SPECS.md) · [Results](RESULTS.md) · [Troubleshooting](TROUBLESHOOTING.md)

Contributions are published under the [project license](../../LICENSE). MinHook retains its [BSD-2-Clause license](../../third_party/minhook/LICENSE.txt).
