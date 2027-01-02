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

Ninja comes from `PATH` or a local pip installation under `.local/ninja/`. Install Ninja and Zig in advance for offline builds. After upgrading Zig in place, wait for builds to finish and move `.local/native/` aside. To bypass ccache, set `$env:CCACHE_DISABLE = '1'`.

**Before rebuilding an existing installation**, save its matching `dist` or `dist-plugin` outside the build directory for upgrade or removal. Both configurations share output directories. Run the following from the repository root, profiling first and production last. Stop on failure.

```powershell
python -m pip install psutil
python -B -m unittest
./tests/test_deploy.ps1

./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap
./build.ps1
python -B -m unittest tests.bootstrap tests.chain
```

The build redirects `TEMP` and `TMP` into `.local`. Restore them or open a fresh shell before rerunning Python discovery. For targeted offline regressions, use `python -B -m tests.regressions` with optional [group names](../../tests/regressions.py), such as `28 plugins mp save`. For hook, SDK or plugin tooling changes, run `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror` under `src/framework/`. Offline results cannot establish in-game compatibility or multiplayer synchronization.

### Deployment and removal

**Stop here for offline work. Never deploy or replace DLLs while the game is running.** Close the game and launcher. In Steam, select Manage → Browse local files. Set `$gameDir` to the `binaries` folder containing `victoria3.exe` and choose one action.

| Action | Command |
|---|---|
| Fresh standard installation | `./deploy.ps1 -GameDir $gameDir` |
| [Chain forwarding](#built-in-chain-forwarding) | `./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll` |
| [Plugin entry](#optional-plugin-entry-for-an-existing-third-party-versiondll) | `./deploy.ps1 -GameDir $gameDir -Plugin` |
| Upgrade the same entry | `./deploy.ps1 -GameDir $gameDir -UpgradeFrom $oldDist`, adding `-Plugin` for a plugin installation |
| Remove with the matching build | `./deploy.ps1 -GameDir $gameDir -Uninstall`, adding `-Plugin` for a plugin installation |

Point `$oldDist` at the previous distribution, never the live game folder. Omit `-ChainName` during upgrades. The [deployment script](../../deploy.ps1) verifies installed hashes, rejects mixed or unknown files and backs up replaced files in `.local/removed-*`. If interrupted, check backups before retrying. Uninstall before switching entries. Preserve user settings, modified menu assets, logs and other plugins.

### Optional plugin entry for an existing third-party version.dll

Keep both output directories from the same build. Use `dist-plugin` only with a trusted host that loads `plugins\V3PerformanceLoader.dll` early in `victoria3.exe` and keeps it loaded until exit. Leave the existing `version.dll` in place. Launch via `V3Performance\Play.exe` and check for `bootstrap=plugin_entry` in the current [activation record](TROUBLESHOOTING.md#check-whether-the-patch-is-active).

### Built-in chain forwarding

Use `-ChainName` only for a trusted loader that supports renaming and delayed loading. It cannot be combined with `-Plugin`. Custom names go in `V3Performance\chain_dll.txt`. The script restores the original loader on uninstall. Check `stage=version_chain` and `stage=runtime` / `reason=session_active` in the same process. Verify the other DLL's behavior, loading saves, exiting and forwarding with optimizations disabled.

### Legacy migration

Place the trusted new `SHA256SUMS.txt` next to the unpacked `version.dll`. Rehearse on temporary copies with `python -B scripts/rehearse_upgrade.py "$gameDir" "<new package>" --previous-sums "<old checksums>"`. Omit the old checksums for a fresh install or a standalone framework alone.

From a full checkout, use `./deploy.ps1 -GameDir $gameDir -Migrate`, adding `-UpgradeFrom $oldDist` for a previous standard package. Neither `-Plugin` nor `-Uninstall` can be combined with migration. [v3_migrate.py](../../scripts/v3_migrate.py) and `v3mf_manager.py migrate` support `plan`, `apply`, `status`, `resume` and `rollback`.

Standalone and chained frameworks require a matching receipt and entry DLL. Recognized data-only directories are handled separately. Conflicts preserve both copies and halt cleanup. Keep third-party plugins, `binaries\freight` and trust backups. A migrated plugin can retain an existing grant only if its ID, old path key and DLL hash match, with no conflict or quarantine marker. Unquarantined external `mod` grants can carry over unchanged. Review `reapproval_required`.

## Adding an optimization

1. Confirm the exact [game build, ABI, layout and locks](ENGINE_RE_NOTES.md). Check for conflicts with other hooks, including diagnostics and profiling.
2. Add a bit in [features.hpp](../../src/performance/scheduling/features.hpp). Keep retired bits 47, 48, 51, 56, 57 and 59 reserved. Declare dependencies and exclusions in `valid()` and add compile-time checks in [queue_test.cpp](../../src/performance/scheduling/queue_test.cpp).
3. Keep hot paths free of heap allocations. Fall back on invalid inputs, errors or reentry. Isolate portable logic. Test boundaries, concurrency and multiplayer fallback in `src/performance/<subsystem>/<feature>_test.cpp` and register tests in [build.ps1](../../build.ps1). Resolve warnings even though `-Werror` is off.
4. Follow the [benchmark guide](BENCHMARKING.md). Verify the actual mode in `engine.csv` before attributing gains. Standard commands clear experiment variables. Compare base, default and candidate under the same conditions.
5. Promote only repeatable improvements with matching simulation and error checks. Update `feature::player`, `TASK_MODE` in [scripts/v3.py](../../scripts/v3.py), tests and comparison tools. Preserve historical CSV compatibility.

## Before submitting

- **Simulation** — describe the affected logic and provide comparison results.
- **Save handling** — load an old save with the patch, save separately, disable the patch, reload and continue. Hashes alone cannot verify this.
- **Rendering** — compare the same scene at different zoom levels and in motion. Check legibility and normal refresh after idle Speed 5, input and pause.
- **Code** — Run Python and deployment tests, plus both builds and their entry tests for native changes. Keep local outputs out of commits.
- **Documentation** — Record reusable findings in the relevant Chinese reference. Update affected English instructions. After changing the five scenarios in [RESULTS.md](../RESULTS.md), run `python -B scripts/check_docs.py --sync` and inspect both home pages.

```powershell
python -m pip install -r scripts/docs-requirements.txt
python -B scripts/check_docs.py
```

The [workflow](../../.github/workflows/release.yml) runs full checks on ready PRs targeting `main`, including documentation-only changes. Only same-repository drafts from `feat/v3mf-v2-platform` defer checks. Ordinary branch pushes, including merges into `main`, do not trigger this workflow. Manual runs and `v*` tag pushes validate and package the standard ZIP. Publication requires a `refs/tags/v*` ref.

[Architecture](ARCHITECTURE.md) · [Roadmap](ROADMAP_SPECS.md) · [Results](RESULTS.md) · [Troubleshooting](TROUBLESHOOTING.md)

Contributions are published under the [project license](../../LICENSE). MinHook retains its [BSD-2-Clause license](../../third_party/minhook/LICENSE.txt).
