# V3 Performance troubleshooting

[简体中文](../TROUBLESHOOTING.md) | **English** · [Home](../../README.en.md)

For Victoria 3 1.15.3 on Steam (Windows x64). The `v0.6.0` standard package contains **20 files** (including the built-in `V3ModFramework.dll` unified native mod host, five built-in performance plugins, settings menu assets and bilingual Steam launch-option scripts `Setup_Steam_Launch.cmd`, `设置Steam一键启动.cmd`, and `setup_steam_launch.ps1`). `Play.exe` checks for updates silently in the background after launching the game and swaps files after exit. Opening `Play.exe` without arguments requests launch through Steam; use `--launcher` or `--dowser` to open the Paradox launcher directly.

## Check whether the patch is active

1. Keep Steam running and open `Victoria 3\binaries\V3Performance\Play.exe`. If the launcher appears, start the game within 15 minutes.
2. Open `Victoria 3\binaries\V3Performance\v3perf_error.log`. If the folder is read-only, check `%TEMP%\v3perf_error.log`.
3. Use `timestamp_utc` to find this launch. **An entry containing both `stage=runtime` and `reason=session_active` confirms that the patch is running.** Neither `launch_attempt` nor `launch_result` alone confirms activation.

Successful launches also produce log entries. If the current session is missing, check whether you started the game directly from the Steam library, then look up nearby `reason` values below. If no log was created, record the exact dialog text and how you launched the game.

For the [optional plugin built from source](CONTRIBUTING.md), also look for `bootstrap=plugin_entry` in the same `session_active` record. If you only see an error with `stage=plugin_entry`, use its `reason` to check the launch token or core module. For launcher records alone, verify that your host loads `plugins\V3PerformanceLoader.dll` early in the game process and keeps it loaded. Leave the existing third-party `version.dll` in place.

When using [built-in chain forwarding](../../README.en.md#chain-forwarding), find a second record with the same `pid` and `stage=version_chain` (`reason=chain_ready`, or `reason=chain_loaded_no_overrides` if the partner exports none of the 17 APIs). If only `session_active` appears, check `version_orig.dll` or `V3Performance\chain_dll.txt`. If only `version_chain` appears, check how you launched the game. Disabling optimizations still loads the partner DLL.

## Verify the download and installation

[Identify your installation](../../README.en.md#choose-one-installation) first. The ZIP example below uses the standard `v0.6.0` release. For an existing installation, review the [upgrade instructions](../../README.en.md#upgrading-and-uninstalling) before moving any files.

- Close the game. Download the Windows ZIP and `SHA256SUMS.txt` from the [same release](https://github.com/NoFires/victoria3-performance-improvement/releases). Open PowerShell in the download folder and substitute the actual filename below.

  ```powershell
  Get-FileHash -Algorithm SHA256 -LiteralPath '.\V3Performance-v0.6.0-win64-v3-1.15.3.zip'
  ```

- Compare `Hash` with the line for **that ZIP filename** in the checksum file, ignoring case. If they differ, stop and download the archive again. Each DLL has its own checksum in the same file.
- **Standard `v0.6.0` package (20 files).** The player package uses `V3Performance-<tag>-win64-v3-1.15.3.zip` (without the `-runtime` suffix; `-v3-1.15.3` indicates the target game version, with no separate trampoline archive needed). Check that `victoria3.exe`, `version.dll` and `V3Performance\` sit directly inside `binaries\` and preserve any third-party `version.dll`; see [standard package](../../README.en.md#standard-package). Standard `v0.5.4–v0.5.7` installs update automatically and complete missing files on the next launch. Manual overwrites of `v0.1.0–v0.5.3` clean up the three retired DLLs and `MinHook-LICENSE.txt` offline once the package is complete. The updater is not locked to one game version, so future releases still update automatically after game updates. Keep settings, approvals, third-party plugins, user data and backups, and use DLLs and manifests from one build.

## Built-in and third-party plugin settings

`version.dll` or the optional `plugins\V3PerformanceLoader.dll` entry loads the shared runtime `V3TaskQueue.dll`. The runtime verifies the game build and starts `V3ModFramework.dll`. The host then loads the plugins through the public plugin interfaces. A `session_active` record confirms runtime startup. Check `v3mf.log` and `plugins.last.tsv` for the status of individual plugins.

Fresh installs read `framework.ini` from `binaries\V3Performance\`. Existing installs keep using `binaries\V3ModFramework\` if present. Close the game, merge the settings below and restart. Use `1` to enable a plugin or `0` to disable it. These are the normal startup defaults.

```ini
[plugins]
v3_scheduler=1
v3_memory=1
v3_simulation=1
v3_rendering=1
v3_diagnostics=0
```

- **Disable third-party plugins.** Set `V3PERF_MOD_FRAMEWORK=0` or put `enabled=0` under `[general]`. The host and built-in plugins stay active. Control scheduling, memory, simulation, rendering and diagnostics individually using the IDs above. If an enabled plugin still fails to load, check the `disabled` list under `[plugins]` and review the log. Enable diagnostics only when needed.
- **Missing or mismatched files.** For `plugin_manifest_missing` or `bundle_mismatch`, verify that `<ID>.dll` and `plugin.json` in `V3Performance\plugins\<ID>\` come from the same build. Repair the package while preserving user files and settings in each folder.
- **Missing mod settings.** The menu appears when startup detects a third-party native plugin. Individually disabled or failed plugins still count. Official plugins and ordinary Workshop mods alone leave it hidden. Check whether third-party plugins are disabled globally, whether `[config] menu=0` is set and whether the GUI and both language files exist under `V3Performance\content_packs\v3mf.settings\`. Setting `V3MF_FRAMEWORK_DIR` overrides both configuration and menu resource locations.

## Auto-updater, Steam one-click setup and screen tearing

- **Silent auto-updater (default ON).** Only `Play.exe` checks GitHub in the background; game DLLs never access the network. Logs go to `V3Performance\updater.log` (no proxy credentials or personal paths). Any swap failure rolls back cleanly without affecting gameplay. When files are missing or the game build mismatches, `Play.exe` waits up to 5 seconds to try synchronous prelaunch repair (continuing in the background on timeout or offline without blocking launch); two consecutive same-version failures record `.repair_cooldown.txt` to avoid loops and clear it on success.
  - **How to disable:** add `--no-update` (or `-no-update`) **before `--`** in Steam Launch Options, set `V3PERF_NO_UPDATE=1`, or add `auto_update=off` to `V3Performance\update_config.txt`.
  - **Multiplayer note:** updates apply after game exit. **Keep the host and all clients on the same version for multiplayer.**
- **Bilingual Steam launch-option script.** Exit Steam completely first, then double-click `V3Performance\Setup_Steam_Launch.cmd` (English) or `设置Steam一键启动.cmd` (Chinese) to install or uninstall. It saves a one-time `localconfig.vdf.v3perf.bak` backup and preserves existing arguments. Exit code `2` means Steam is still running.
- **Screen tearing:** enable **VSync** in Victoria 3 graphics settings (or G-Sync / FreeSync / VSync in your GPU driver panel) if you see horizontal tearing.

## Reading Release multiplayer debug logs (`v3perf_error.log`)

Starting in `v0.5.4`, standard Release builds record the following redacted fields without requiring a profiling build:

- **Session header:** `ram_total_mb`, `ram_avail_mb`, `low_mem_mode`, `cpu_logical`, `cmd_taskthreads`, and explicit `env_overrides`.
- **`[diag_runtime]` tail:** `last_h` (last game hour) and `gen` (session generation).
- **`[diag_sync]`:** `checks`, `equal`, `first_tick`, `last_tick`, `first_diff_tick`, `first_diff_h` (preserved on host `oos_detected`), `oos_role`, `oos_gen`.
- **`oos_diff:`:** up to **32** divergent categories `[idx:cat local!=remote]` (`(+N_more)` if truncated, `cnt_mismatch=L:R` on length mismatch).
- **`[diag_mp_modules]` & `[diag_net_opt]`:** real hook/mode status (`infra_fix`, `oos_fast`, `multicore_boost` `pool_hook`/`trade_hook`/`lpt_hook`, `form_astar_cfg`/`navy_prep_cfg`/`bldg_eval_cfg`, `low_mem`, `shader_mini`, `font_ro`, and `net_opt`/`cfg`/`polls`/`xfer_standalone`).
- **`discon`:** up to **8** recent disconnect/reconnect events (anonymous `peer` hash).

When filing a multiplayer report, attach `V3Performance\v3perf_error.log` from **both host and client**, the `Documents\Paradox Interactive\Victoria 3\oos\` folder on desync, and `V3Performance\updater.log` for auto-updater issues. Also note `V3PERF_POOL_REBALANCE=1` is opt-in only (default OFF in `v0.5.4` to avoid `tick=3288` desyncs).

## Startup and loading errors

| Symptom or log field | What to do |
|---|---|
| No game or launcher after a Steam request | `ok_steam_uri` only confirms Windows accepted the request. Check that the game is not already starting before trying `.\Play.exe --direct`. `.\Play.exe --launcher` opens the Paradox launcher directly. |
| Game arguments are missing | Use direct launch, for example `.\Play.exe --direct -debug_mode`. Arguments without a mode flag go to `dowser.exe`. If you supply extra arguments with `--steam` or the requested launcher is missing, choose direct launch with those arguments or cancel. |
| `exe_not_found` or `create_process_failed` | Extract the full archive. Check that `victoria3.exe` is one folder above `Play.exe` and that the game starts from Steam. |
| `size_mismatch` or `sha256_mismatch` | The game executable differs from the supported build. Check the Steam branch, game version and plugins that modify the executable. |
| `open_failed` or `hash_failed` | Check read permissions. Close the game and any programs holding the file open, then retry. |
| `smart_app_control_blocked` or `0xc0e90002` | Review Protection History in Windows Security. Verify the download source and checksums. If the block persists, leave protection enabled and report the filename and error code. |
| `dll_corrupt_or_blocked`, `load_v3taskqueue_failed`, `plugin_manifest_missing` or `missing_v3run_export` | Check `dll_name`, `dll_subreason` and `dll_win32_error` if present. Look for missing, quarantined or mixed-version files. Verify the standard ZIP outside the game directory. Repair the plugin entry with its matching build. |
| `chain_config_invalid`, `partner_missing` or `partner_load_failed` | Verify `V3Performance\chain_dll.txt` contains a single UTF-8 `.dll` filename without paths, `..` or reserved names, and confirm the target x64 DLL exists and loads. Chain errors do not block `V3Performance`. |
| `receipt_invalid` (legacy chain install) | If an older `V3Performance\.chain-install` remains, uninstall with that older chain package first before switching to the unified standard release. |
| `armed_token_invalid_or_expired` | Close the launcher, run `Play.exe` again and enter the game within 15 minutes. |
| `write_armed_token_failed` or `steam_uri_launch_failed` | Check that the patch folder is writable and Steam is running. Use the direct-launch option if offered. |
| `armed_token_cleanup_failed` | A token may remain valid after a failed launch. Close the launcher and wait until more than 15 minutes have passed since token creation before testing with the patch off. |
| `infra_sync_fix_skipped` | Only the multiplayer infrastructure fix was skipped. Other optimizations remain active. Compare the updated `V3TaskQueue.dll` checksum and startup logs on all PCs. This cause of `4:Counters` desyncs remains possible if any PC skipped the fix. |
| `prepare_*`, `mh_*` or `v3start_tasks_failed` | Find the first failure for this launch. Check the game version and other DLL plugins. Include the failed module and surrounding log lines in your report. |

## In-game problems

Keep the original save and test a copy. Use the same game version, mod playset and load order for both runs. To disable the patch, exit the game and launcher. Check that Steam launch options omit `Play.exe`, the game does not inherit `V3PERF_ACTIVE=1` and any unused token has expired. Wait over 15 minutes after the last `Play.exe` run, launch from the Steam library and confirm there is no new `session_active` entry.

| Symptom | What to check |
|---|---|
| Save fails to load or progress looks wrong | Record whether the patch was active when saving and loading. If the old save loads, save to a new slot with the patch active, then load that slot with the patch off. Keep the original intact. |
| Choppy Speed 5 rendering or stale UI | Idle single-player Speed 5 reduces refresh frequency. Move the mouse, pause or switch to speeds 1–4. If normal refresh does not resume, note the speed, zoom level, open panel and custom `V3PERF_*` settings. |
| Weekly stalls or crashes | Record the in-game date, real time, time zone and whether an autosave ran. Check nearby entries for `reason=diag_alert` or `stage=runtime_crash`. Note whether the issue also occurs with the patch off. |
| Multiplayer desync (OOS), slow join or disconnect | Record the host and client patch status, mod setup and stage of the session. Check both game versions. If possible, compare with the patch disabled on both sides. Multiplayer automatically disables some optimizations. |

### Idle Speed 5 refresh intervals

Environment variables override plugin settings. Restart after changes. Input or pausing should restore normal refresh.

| Variable | Default | Effective range and purpose |
|---|---|---|
| `V3PERF_PACE_MS` | 50 ms | Single-player base interval, 0–100 ms |
| `V3PERF_PACE_MAX_MS` | 150 ms | Single-player heavy-load limit, 16–250 ms and at least the base interval |
| `V3PERF_MP_PACE_MS` | 50 ms | Multiplayer interval, 0 disables pacing and positive values are clamped to 25–100 ms. Network polling stays unchanged. |
| `V3PERF_GUI_TICKS` | 4 | 0, `off` or `false` disables skipping. Values 1–8 allow redundant walks to be skipped only within the same idle tick and with no tooltip open. |

## Report a problem

Use the [issue template](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md) to describe the steps, expected behavior and actual result. Include only log lines around the incident. If the current log no longer covers that time, check `v3perf_error.prev.log` in the same folder.

Review logs and screenshots before posting. Remove usernames, personal paths, Steam IDs, chat and other players' details. Keep versions, timestamps, error codes and module names. You do not need to publish a full save or log.
