# V3 Performance troubleshooting

[简体中文](../TROUBLESHOOTING.md) | **English** · [Home](../../README.en.md)

For Victoria 3 1.15.3 on Steam (Windows x64). In `v0.4.3`, opening `Play.exe` without arguments requests launch through Steam. Use `--launcher` or `--dowser` to open the Paradox launcher directly.

## Check whether the patch is active

1. Keep Steam running and open `Victoria 3\binaries\V3Performance\Play.exe`. If the launcher appears, start the game within 15 minutes.
2. Open `Victoria 3\binaries\V3Performance\v3perf_error.log`. If the folder is read-only, check `%TEMP%\v3perf_error.log`.
3. Use `timestamp_utc` to find this launch. **An entry containing both `stage=runtime` and `reason=session_active` confirms that the patch is running.** Neither `launch_attempt` nor `launch_result` alone confirms activation.

Successful launches also produce log entries. If the current session is missing, check whether you started the game directly from the Steam library, then look up nearby `reason` values below. If no log was created, record the exact dialog text and how you launched the game.

For the [optional plugin built from source](CONTRIBUTING.md), also look for `bootstrap=plugin_entry` in the same `session_active` record. If you only see an error with `stage=plugin_entry`, use its `reason` to check the launch token or core module. For launcher records alone, verify that your host loads `plugins\V3PerformanceLoader.dll` early in the game process and keeps it loaded. Leave the existing third-party `version.dll` in place.

When using [built-in chain forwarding](../../README.en.md#chain-forwarding), find a second record with the same `pid` and `stage=version_chain` (`reason=chain_ready`, or `reason=chain_loaded_no_overrides` if the partner exports none of the 17 APIs). If only `session_active` appears, check `version_orig.dll` or `V3Performance\chain_dll.txt`. If only `version_chain` appears, check how you launched the game. Disabling optimizations still loads the partner DLL.

## Verify the download and installation

[Identify your installation](../../README.en.md#choose-one-installation) first. This ZIP example applies only to the standard release. [Remove a prior installation](../../README.en.md#upgrading-and-uninstalling) using its original method before switching.

- Close the game. Download the Windows ZIP and `SHA256SUMS.txt` from the [same release](https://github.com/NoFires/victoria3-performance-improvement/releases). Open PowerShell in the download folder and substitute the actual filename below.

  ```powershell
  Get-FileHash -Algorithm SHA256 -LiteralPath '.\V3Performance-v0.4.3-win64-v3-1.15.3.zip'
  ```

- Compare `Hash` with the line for **that ZIP filename** in the checksum file, ignoring case. If they differ, stop and download the archive again. Each DLL has its own checksum in the same file.
- The standard archive contains six files. Check that `victoria3.exe`, `version.dll` and the `V3Performance\` folder sit directly inside `binaries\`. Do not overwrite another plugin's `version.dll`. See the [installation instructions](../../README.en.md) for the folder layout.

## Startup and loading errors

| Symptom or log field | What to do |
|---|---|
| No game or launcher after a Steam request | `ok_steam_uri` only confirms Windows accepted the request. Check that the game is not already starting before trying `.\Play.exe --direct`. `.\Play.exe --launcher` opens the Paradox launcher directly. |
| Game arguments are missing | Use direct launch, for example `.\Play.exe --direct -debug_mode`. Arguments without a mode flag go to `dowser.exe`. If you supply extra arguments with `--steam` or the requested launcher is missing, choose direct launch with those arguments or cancel. |
| `exe_not_found` or `create_process_failed` | Extract the full archive. Check that `victoria3.exe` is one folder above `Play.exe` and that the game starts from Steam. |
| `size_mismatch` or `sha256_mismatch` | The game executable differs from the supported build. Check the Steam branch, game version and plugins that modify the executable. |
| `open_failed` or `hash_failed` | Check read permissions. Close the game and any programs holding the file open, then retry. |
| `smart_app_control_blocked` or `0xc0e90002` | Review Protection History in Windows Security. Verify the download source and checksums. If the block persists, leave protection enabled and report the filename and error code. |
| `dll_corrupt_or_blocked`, `load_v3performance_failed` or `missing_v3run_export` | Check `dll_name`, `dll_subreason` and `dll_win32_error` if present. Look for missing, quarantined or mixed-version files. Verify the standard ZIP outside the game directory. Repair the plugin entry with its matching build. |
| `chain_config_invalid`, `partner_missing` or `partner_load_failed` | Verify `V3Performance\chain_dll.txt` contains a single UTF-8 `.dll` filename without paths, `..` or reserved names, and confirm the target x64 DLL exists and loads. Chain errors do not block `V3Performance`. |
| `receipt_invalid` (legacy chain install) | If an older `V3Performance\.chain-install` remains, uninstall with that older chain package first before switching to the unified standard release. |
| `armed_token_invalid_or_expired` | Close the launcher, run `Play.exe` again and enter the game within 15 minutes. |
| `write_armed_token_failed` or `steam_uri_launch_failed` | Check that the patch folder is writable and Steam is running. Use the direct-launch option if offered. |
| `armed_token_cleanup_failed` | A token may remain valid after a failed launch. Close the launcher and wait until more than 15 minutes have passed since token creation before testing with the patch off. |
| `infra_sync_fix_skipped` | Only the multiplayer infrastructure fix was skipped. Other optimizations remain active. Compare the updated `V3TaskQueue.dll` checksum and startup logs on all PCs. This cause of `4:Counters` desyncs remains possible if any PC skipped the fix. |
| `prepare_*`, `mh_*` or `v3start_tasks_failed` | Find the first failure for this launch. Check the game version and other DLL plugins. Include the failed module and surrounding log lines in your report. |

## In-game problems

Keep the original save and test a copy. Use the same game version, mod playset and load order for both runs. To disable the patch, exit the game and launcher. Check that Steam launch options omit `Play.exe`, the game does not inherit `V3PERF_ACTIVE=1` and any unused token has expired. Start from the Steam library and check for a new `session_active` entry.

| Symptom | What to check |
|---|---|
| Save fails to load or progress looks wrong | Record whether the patch was active when saving and loading. If the old save loads, save to a new slot with the patch active, then load that slot with the patch off. Keep the original intact. |
| Choppy Speed 5 rendering or stale UI | Idle single-player Speed 5 reduces refresh frequency. Move the mouse, pause or switch to speeds 1–4. If normal refresh does not resume, note the speed, zoom level, open panel and custom `V3PERF_*` settings. |
| Weekly stalls or crashes | Record the in-game date, real time, time zone and whether an autosave ran. Check nearby entries for `reason=diag_alert` or `stage=runtime_crash`. Note whether the issue also occurs with the patch off. |
| Multiplayer desync (OOS), slow join or disconnect | Record the host and client patch status, mod setup and stage of the session. Check both game versions. If possible, compare with the patch disabled on both sides. Multiplayer automatically disables some optimizations. |

## Report a problem

Use the [issue template](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md) to describe the steps, expected behavior and actual result. Include only log lines around the incident. If the current log no longer covers that time, check `v3perf_error.prev.log` in the same folder.

Review logs and screenshots before posting. Remove usernames, personal paths, Steam IDs, chat and other players' details. Keep versions, timestamps, error codes and module names. You do not need to publish a full save or log.
