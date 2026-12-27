# Release highlights

[简体中文](../CHANGELOG.md) | **English** · [Home](../../README.en.md)

The [release log](../CHANGELOG.md) holds the full history. These highlights cover changes through v0.4.3.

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
