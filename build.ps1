param([switch]$TaskTiming, [string]$Toolchain = $env:V3_TOOLCHAIN)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not $Toolchain -and (Test-Path -LiteralPath '.local\toolchain.txt')) {
    $Toolchain = (Get-Content -LiteralPath '.local\toolchain.txt' | Where-Object { $_.Trim() } | Select-Object -First 1)
    if ($Toolchain) { $Toolchain = $Toolchain.Trim() }
}
if (-not $Toolchain) {
    $gxx = Get-Command g++.exe -ErrorAction SilentlyContinue
    if ($gxx) { $Toolchain = Split-Path -Parent $gxx.Source }
}
if (-not $Toolchain) { $Toolchain = 'C:\msys64\ucrt64\bin' }
if (-not (Test-Path -LiteralPath (Join-Path $Toolchain 'g++.exe'))) {
    throw "MSYS2 UCRT64 g++.exe not found in '$Toolchain'. Pass -Toolchain, set V3_TOOLCHAIN, or write the path to .local/toolchain.txt."
}
$out = 'dist\V3Performance'
New-Item -ItemType Directory -Force -Path $out, '.local' | Out-Null
$pyCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pyCmd) { $pyCmd = Get-Command python3 -ErrorAction SilentlyContinue }
$env:Path = "$toolchain;$env:Path"
$env:TMP = $env:TEMP = (Resolve-Path .local).Path
if (-not $pyCmd) { $pyCmd = Get-Command python -ErrorAction SilentlyContinue }
if (-not $pyCmd) { throw "Python 3.11+ is required to build V3ModFramework.dll." }
$native = '.local/native'
New-Item -ItemType Directory -Force -Path $native | Out-Null
$ninja = (Get-Command ninja.exe -ErrorAction SilentlyContinue).Source
if (-not $ninja) {
    $ninja = '.local/ninja/bin/ninja.exe'
    if (-not (Test-Path -LiteralPath $ninja)) {
        & $pyCmd.Source -m pip install --only-binary=:all: --target .local/ninja 'ninja>=1.11'
        if ($LASTEXITCODE -ne 0) { throw "Install Ninja or add ninja.exe to PATH." }
    }
}

$graph = [Text.StringBuilder]::new()
$objects = @{}
$hash = [Security.Cryptography.SHA256]::Create()
function Get-BuildKey([string]$text) {
    $bytes = $hash.ComputeHash([Text.Encoding]::UTF8.GetBytes($text))
    return [BitConverter]::ToString($bytes, 0, 8).Replace('-', '')
}
function Write-BuildStamp($name, $text) {
    $key = Get-BuildKey $text
    $file = "$native/$name"
    if (!(Test-Path $file) -or (Get-Content $file -Raw) -ne $key) {
        Set-Content $file $key -Encoding Ascii -NoNewline
    }
}
# Ninja checks commands and GCC depfiles. Also invalidate on in-place toolchain updates.
$tools = foreach ($name in 'gcc', 'g++', 'as', 'ld', 'windres') {
    $exe = Get-Item -LiteralPath "$Toolchain\$name.exe"
    "$($exe.FullName) $($exe.Length) $($exe.LastWriteTimeUtc.Ticks)"
}
Write-BuildStamp toolchain "$tools $env:CPATH $env:CPLUS_INCLUDE_PATH $env:C_INCLUDE_PATH $env:LIBRARY_PATH"
$cache = if (!$env:CCACHE_DISABLE -and (Get-Command ccache.exe -ErrorAction SilentlyContinue)) { 'ccache.exe ' } else { '' }
[void]$graph.AppendLine("builddir = $native")

[void]$graph.AppendLine(@'
rule compile
  command = $compiler $flags -MD -MF $out.d -c $in -o $out
  deps = gcc
  depfile = $out.d
  description = COMPILE $in
rule link
  command = g++.exe -static -s -Wl,--no-insert-timestamp $flags
  description = LINK $out
rule resources
  command = windres.exe -I . -i $in -O coff -o $out
  description = RC $in
'@)
# The framework host is independent of the performance DLLs.
$fw = 'src/framework'
$fwFiles = Get-ChildItem "$fw/src", "$fw/include", "$fw/sdk", "$fw/third_party/minhook" -Recurse -File -Include *.c,*.h,*.hpp,*.inc,*.def |
    ForEach-Object { $_.FullName.Substring($PSScriptRoot.Length + 1).Replace('\', '/').Replace(' ', '$ ') }
# A removed source disappears from Ninja's input list. Include the list itself in the stamp.
Write-BuildStamp framework "$fwFiles $env:PYTHONPATH"
[void]$graph.AppendLine('rule framework')
[void]$graph.AppendLine("  command = `"$($pyCmd.Source)`" -B -X utf8 $fw/tools/v3mf_build.py --bootstrap-zig --host --no-update-manifest --werror")
[void]$graph.AppendLine("  description = BUILD V3ModFramework")
[void]$graph.AppendLine("build $fw/dist/v3mod_framework.dll $fw/dist/version.dll`: framework $fw/tools/v3mf_build.py $fwFiles $native/framework")

$mh = 'third_party\minhook'
foreach ($source in 'buffer', 'hook', 'trampoline', 'hde/hde64') {
    $obj = Split-Path $source -Leaf
    [void]$graph.AppendLine("build .local/$obj.o: compile third_party/minhook/src/$source.c | $native/toolchain")
    [void]$graph.AppendLine("  compiler = ${cache}gcc.exe")
    [void]$graph.AppendLine("  flags = -O2 -Ithird_party/minhook/include")
}
# Share hook ownership between the framework and every task-engine hook.
[void]$graph.AppendLine("build .local/hook_registry.o: compile src/framework/src/hook_registry.c | $native/toolchain")
[void]$graph.AppendLine("  compiler = ${cache}gcc.exe")
[void]$graph.AppendLine("  flags = -std=c11 -Wall -Wextra -O2 -DV3_TASK_QUEUE")
$taskHooks = @('-DV3_TASK_QUEUE', 'src/performance/scheduling/task_hooks.cpp', '.local/hook_registry.o',
               '-Wl,--wrap=MH_CreateHook', '-Wl,--wrap=MH_RemoveHook', '-Wl,--wrap=MH_EnableHook',
               '-Wl,--wrap=MH_DisableHook', '-Wl,--wrap=MH_Uninitialize')
[void]$graph.AppendLine("build .local/licenses.o: resources src/launcher/licenses.rc | LICENSE third_party/minhook/LICENSE.txt src/framework/LICENSE $native/toolchain")

# Keep each source's full relative path. The same file can have multiple macro sets.
function Build-Target {
    if ($args[-2] -ne '-o') { throw "Expected -o <target>: $args" }
    $target = $args[-1].Replace('\', '/')
    $params = $args[0..($args.Count - 3)]
    $flags = $params -cnotmatch '^(-shared$|-l|-Wl,)|^[^-].*\.(cpp|a|o)$'
    $variant = Get-BuildKey "$flags"
    $extra = ''
    # Preserve library order and output spelling: MinGW derives the DLL image base from its path.
    $link = foreach ($file in $params) {
        if ($file -match '^-Wl,--out-implib,(.+)$') {
            $extra = " | $($Matches[1])"
        }
        if (-not $file.EndsWith('.cpp')) {
            if ($file -notin $flags -or $file -in '-municode', '-mwindows') { $file }
            continue
        }
        $obj = "$native/$variant/$file.o"
        if (-not $objects.ContainsKey($obj)) {
            $objects[$obj] = $true
            [void]$graph.AppendLine("build ${obj}: compile $file | $native/toolchain")
            [void]$graph.AppendLine("  compiler = ${cache}g++.exe")
            [void]$graph.AppendLine("  flags = -std=c++20 -O3 -Wall -Wextra -static $flags")
        }
        $obj
    }
    $inputs = @($link) -notmatch '^-'
    [void]$graph.AppendLine("build $target${extra}: link $inputs | $native/toolchain")
    [void]$graph.AppendLine("  flags = $link -o $($args[-1])")
}

Build-Target -shared src/performance/scheduling/worker.cpp '-Wl,--out-implib,.local/scheduler.a' -o "$out\V3Scheduler.dll"
Build-Target -shared src/performance/memory/options.cpp src/performance/memory/task_objects.cpp '-Wl,--out-implib,.local/memory.a' -o "$out\V3Memory.dll"
$traceFlags = @()
$traceSource = @()
if ($TaskTiming) {
    $traceFlags = @('-DV3_PROFILE')
    foreach ($unit in 'weekly_trace', 'valuation', 'wave3') {
        Build-Target "src/performance/profiling/${unit}_test.cpp" @traceFlags -o ".local/${unit}_test.exe"
    }
    Build-Target src/performance/profiling/predictions_test.cpp -o .local/predictions_test.exe
    Build-Target src/performance/profiling/schedule_trace_test.cpp @traceFlags -o .local/schedule_trace_test.exe
    Build-Target src/performance/scheduling/dependency_join_test.cpp @traceFlags -I "$mh\include" -o .local/dependency_join_test.exe
    Build-Target src/performance/memory/join_deflate_test.cpp src/performance/memory/join_deflate.cpp src/performance/memory/stream_save.cpp @traceFlags -I "$mh\include" -lcrypt32 -o .local/join_deflate_test.exe
    Build-Target src/performance/ai/mp_unlock_test.cpp @traceFlags -o .local/mp_unlock_test.exe
    Build-Target src/performance/ai/updateai_commit_probe_test.cpp @traceFlags -o .local/updateai_commit_probe_test.exe
    Build-Target src/performance/diag/formation_trace_test.cpp @traceFlags -I "$mh\include" -o .local/formation_trace_test.exe
    $traceSource = @('src/performance/profiling/weekly.cpp', 'src/performance/profiling/valuation.cpp',
                     'src/performance/profiling/tasks.cpp', 'src/performance/profiling/handoffs.cpp',
                     'src/performance/profiling/dispatch.cpp', 'src/performance/profiling/search.cpp',
                     'src/performance/profiling/calls.cpp', 'src/performance/profiling/stages.cpp',
                     'src/performance/profiling/ai.cpp', 'src/performance/profiling/opt_probe.cpp',
                     'src/performance/profiling/wall_profile.cpp', 'src/performance/scheduling/dependency_join.cpp',
                     'src/performance/ai/updateai_commit_probe.cpp',
                     'src/performance/diag/frame_telemetry.cpp', '-lcrypt32')
} else {
    Build-Target src/performance/memory/join_rebuild_test.cpp -I "$mh\include" -o .local/join_rebuild_test.exe
}
Build-Target src/performance/memory/combat_join_test.cpp @traceFlags -o .local/combat_join_test.exe
Build-Target src/performance/diag/region_order_test.cpp @traceFlags -I "$mh\include" -o .local/region_order_test.exe
Build-Target src/performance/diag/auto_resync_test.cpp @traceFlags -o .local/auto_resync_test.exe
Build-Target src/performance/scheduling/session_reset_test.cpp src/performance/scheduling/session_reset.cpp src/performance/memory/mi_worker_collect.cpp @traceFlags -I "$mh\include" -lpsapi -o .local/session_reset_test.exe
Build-Target -shared @taskHooks src/performance/scheduling/tasks.cpp src/performance/scheduling/session_reset.cpp src/performance/scheduling/pace.cpp src/performance/scheduling/join_transfer.cpp src/performance/scheduling/multicore_boost.cpp src/performance/diag/mp_gui_diag.cpp src/performance/diag/log_filter.cpp src/performance/map/diorama_opt.cpp src/performance/map/marker_diff.cpp src/performance/gui/military_cache.cpp src/performance/gui/gui_update_fast.cpp src/performance/population/parallel.cpp src/performance/population/migration.cpp src/performance/population/migration_commit.cpp src/performance/population/cnpm_fast.cpp src/performance/population/pop_fast.cpp src/performance/population/employment_commit_fast.cpp src/performance/population/pop_set_fast.cpp src/performance/population/pop_rewrite_fast.cpp src/performance/population/pop_aux_fast.cpp src/performance/economy/state_trades_fast.cpp src/performance/economy/state_trades_soa.cpp src/performance/economy/employment_soa_fast.cpp src/performance/economy/market_delta_fast.cpp src/performance/economy/goods_price_fast.cpp src/performance/economy/queue_eval_fast.cpp src/performance/economy/invest_priority_fast.cpp src/performance/economy/invest_eval_fast.cpp src/performance/economy/eval_goods.cpp src/performance/economy/invest_stage2_fast.cpp src/performance/economy/post_cmd_refresh_fast.cpp src/performance/economy/building_eval_fast.cpp src/performance/memory/save_capacity.cpp src/performance/memory/oos_checksum_fast.cpp src/performance/memory/low_mem_gfx.cpp src/performance/memory/shader_reflect_mini.cpp src/performance/memory/font_map_ro.cpp src/performance/memory/particle_pages.cpp src/performance/memory/stream_save.cpp src/performance/memory/vfs_neg_cache.cpp src/performance/memory/gui_anim_pool.cpp src/performance/memory/mi_worker_collect.cpp src/performance/memory/debug_mesh_skip.cpp src/performance/memory/token_lookup_fast.cpp src/performance/memory/gfx_driver_opt.cpp src/performance/ai/fast_paths.cpp src/performance/ai/astar_fast.cpp src/performance/ai/supply_astar_fast.cpp src/performance/ai/formation_astar_fast.cpp src/performance/ai/action_runtime_fast.cpp src/performance/ai/ai_a39_fast.cpp src/performance/ai/navy_ai_prep_fast.cpp src/performance/ai/ship_queue_batch_fast.cpp src/performance/memory/join_deflate.cpp @traceFlags @traceSource -I "$mh\include" .local/memory.a .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -luser32 -lpsapi -luuid '-Wl,--out-implib,.local/tasks.a' -o "$out\V3TaskQueue.dll"
Build-Target -shared src/performance/engine.cpp @traceFlags .local/scheduler.a .local/memory.a .local/tasks.a -lcrypt32 -o "$out\V3Performance.dll"
Build-Target -mwindows -municode src/launcher/play.cpp src/launcher/updater.cpp .local/licenses.o -lcrypt32 -o "$out\Play.exe"
Build-Target -shared src/bootstrap/version.cpp -Wno-cast-function-type -o dist/version.dll
Build-Target -shared src/bootstrap/version.cpp -DV3_PLUGIN_ENTRY -Wno-cast-function-type '-Wl,--exclude-all-symbols' -o dist-plugin/plugins/V3PerformanceLoader.dll
Build-Target src/shared/build_id_test.cpp -lcrypt32 -o .local/build_id_test.exe
Build-Target src/performance/diag/mp_gui_diag_test.cpp @traceFlags -o .local/mp_gui_diag_test.exe
Build-Target src/performance/diag/infra_sync_fix_test.cpp @traceFlags -I "$mh\include" -o .local/infra_sync_fix_test.exe
Build-Target src/performance/diag/load_crash_guard_test.cpp @traceFlags -I "$mh\include" -o .local/load_crash_guard_test.exe
Build-Target src/performance/diag/seed_trace_test.cpp @traceFlags -I "$mh\include" -o .local/seed_trace_test.exe
Build-Target src/performance/diag/frame_telemetry_test.cpp @traceFlags -o .local/frame_telemetry_test.exe
# Local fixture host for tests/bootstrap.py. Never shipped.
Build-Target src/bootstrap/entry_test.cpp -o .local/bootstrap_test.exe
# Local chain-forwarding fixtures for tests/chain.py. Never shipped.
Build-Target src/bootstrap/chain_host_test.cpp -o .local/chain-test/host.exe
Build-Target -shared -Wno-cast-function-type src/bootstrap/chain_fixture.cpp -o .local/chain-test/partner.dll
Build-Target -shared -Wno-cast-function-type -DV3_PARTNER_ID=2 src/bootstrap/chain_fixture.cpp -o .local/chain-test/partner2.dll
Build-Target -shared -Wno-cast-function-type -DV3_NO_VERSION_EXPORTS src/bootstrap/chain_fixture.cpp -o .local/chain-test/partner_no_exports.dll
Build-Target src/launcher/play_test.cpp src/launcher/updater.cpp -o .local/play_test.exe
Build-Target src/launcher/updater_test.cpp src/launcher/updater.cpp @traceFlags -o .local/updater_test.exe
Build-Target src/performance/scheduling/integration.cpp .local/scheduler.a -o .local/scheduler_test.exe
Build-Target src/performance/scheduling/topology_test.cpp @traceFlags -o .local/topology_test.exe
Build-Target src/performance/scheduling/multicore_boost_test.cpp @traceFlags -o .local/multicore_boost_test.exe
Build-Target src/performance/scheduling/queue_test.cpp @traceFlags -o .local/queue_test.exe
Build-Target src/performance/scheduling/join_transfer_test.cpp @traceFlags -o .local/join_transfer_test.exe
Build-Target src/performance/scheduling/pace_test.cpp @traceFlags -o .local/pace_test.exe
Build-Target src/performance/map/diorama_opt_test.cpp -o .local/diorama_opt_test.exe
Build-Target src/performance/map/marker_diff_test.cpp -o .local/marker_diff_test.exe
Build-Target src/performance/gui/military_cache_test.cpp @traceFlags -I "$mh\include" -o .local/military_cache_test.exe
Build-Target src/performance/gui/gui_update_fast_test.cpp @traceFlags -I "$mh\include" -o .local/gui_update_fast_test.exe
Build-Target src/performance/ai/fast_paths_test.cpp -o .local/ai_fast_test.exe
Build-Target src/performance/ai/action_batch_test.cpp @traceFlags -o .local/action_batch_test.exe
Build-Target src/performance/ai/astar_fast_test.cpp @traceFlags -I "$mh\include" -o .local/astar_fast_test.exe
Build-Target src/performance/ai/supply_astar_fast_test.cpp @traceFlags -o .local/supply_astar_fast_test.exe
Build-Target src/performance/ai/formation_astar_fast_test.cpp @traceFlags -o .local/formation_astar_fast_test.exe
Build-Target src/performance/ai/ai_a39_fast_test.cpp @traceFlags -o .local/ai_a39_fast_test.exe
Build-Target src/performance/ai/navy_ai_prep_fast_test.cpp @traceFlags -o .local/navy_ai_prep_fast_test.exe
Build-Target src/performance/ai/ship_queue_batch_fast_test.cpp -o .local/ship_queue_batch_fast_test.exe
Build-Target src/performance/population/pop_fast_test.cpp -o .local/pop_fast_test.exe
Build-Target src/performance/population/employment_commit_fast_test.cpp -o .local/employment_commit_fast_test.exe
Build-Target src/performance/population/pop_set_fast_test.cpp -o .local/pop_set_fast_test.exe
Build-Target src/performance/population/pop_rewrite_fast_test.cpp src/performance/population/pop_rewrite_fast.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/pop_rewrite_fast_test.exe
Build-Target src/performance/population/pop_aux_fast_test.cpp src/performance/population/pop_aux_fast.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/pop_aux_fast_test.exe
Build-Target src/performance/population/cnpm_fast_test.cpp -o .local/cnpm_fast_test.exe
Build-Target src/performance/population/cnpm_pool_test.cpp -DV3_PROFILE -I "$mh\include" -o .local/cnpm_pool_test.exe
Build-Target src/performance/wait/test.cpp -o .local/wait_test.exe
Build-Target src/performance/memory/task_pool_test.cpp -o .local/task_pool_test.exe
Build-Target src/performance/memory/save_capacity_test.cpp -o .local/save_capacity_test.exe
Build-Target src/performance/memory/oos_checksum_fast_test.cpp @traceFlags -o .local/oos_checksum_fast_test.exe
Build-Target src/performance/memory/low_mem_gfx_test.cpp @traceFlags -o .local/low_mem_gfx_test.exe
Build-Target src/performance/memory/tex_upload_pace_test.cpp @traceFlags -I "$mh\include" -o .local/tex_upload_pace_test.exe
Build-Target src/performance/memory/tex_share_test.cpp @traceFlags -o .local/tex_share_test.exe
Build-Target src/performance/memory/shader_reflect_mini_test.cpp src/performance/memory/shader_reflect_mini.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/shader_reflect_mini_test.exe
Build-Target src/performance/memory/font_map_ro_test.cpp src/performance/memory/font_map_ro.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/font_map_ro_test.exe
Build-Target src/performance/memory/particle_pages_test.cpp -o .local/particle_pages_test.exe
Build-Target src/performance/memory/stream_save_test.cpp @traceFlags -o .local/stream_save_test.exe
Build-Target src/performance/memory/vfs_neg_cache_test.cpp @traceFlags -o .local/vfs_neg_cache_test.exe
Build-Target src/performance/memory/gui_anim_pool_test.cpp src/performance/memory/gui_anim_pool.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/gui_anim_pool_test.exe
Build-Target src/performance/memory/mi_worker_collect_test.cpp src/performance/memory/mi_worker_collect.cpp @traceFlags -lpsapi -o .local/mi_worker_collect_test.exe
Build-Target src/performance/memory/debug_mesh_skip_test.cpp src/performance/memory/debug_mesh_skip.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/debug_mesh_skip_test.exe
Build-Target src/performance/memory/token_lookup_fast_test.cpp src/performance/memory/token_lookup_fast.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/token_lookup_fast_test.exe
Build-Target src/performance/memory/gfx_driver_opt_test.cpp @traceFlags -o .local/gfx_driver_opt_test.exe
Build-Target src/performance/diag/log_filter_test.cpp @traceFlags -o .local/log_filter_test.exe
Build-Target src/performance/population/growth_test.cpp -o .local/growth_test.exe
Build-Target src/performance/population/migration_test.cpp -o .local/migration_test.exe
Build-Target src/performance/population/migration_commit_test.cpp @traceFlags -o .local/migration_commit_test.exe
Build-Target src/performance/population/cultural_communities_test.cpp @traceFlags -o .local/cultural_communities_test.exe
Build-Target src/performance/economy/auto_place_test.cpp @traceFlags -o .local/auto_place_test.exe
Build-Target src/performance/economy/state_trades_fast_test.cpp @traceFlags -o .local/state_trades_fast_test.exe
Build-Target src/performance/economy/state_trades_soa_test.cpp @traceFlags -o .local/state_trades_soa_test.exe
Build-Target src/performance/economy/employment_soa_fast_test.cpp @traceFlags -o .local/employment_soa_fast_test.exe
Build-Target src/performance/economy/employment_candidates_test.cpp -o .local/employment_candidates_test.exe
Build-Target src/performance/economy/market_delta_fast_test.cpp @traceFlags -o .local/market_delta_fast_test.exe
Build-Target src/performance/economy/goods_price_fast_test.cpp -o .local/goods_price_fast_test.exe
Build-Target src/performance/economy/queue_eval_fast_test.cpp @traceFlags -o .local/queue_eval_fast_test.exe
Build-Target src/performance/economy/invest_priority_fast_test.cpp @traceFlags -o .local/invest_priority_fast_test.exe
Build-Target src/performance/economy/invest_eval_fast_test.cpp @traceFlags -o .local/invest_eval_fast_test.exe
Build-Target src/performance/economy/eval_goods_test.cpp @traceFlags -o .local/eval_goods_test.exe
Build-Target src/performance/economy/invest_stage2_fast_test.cpp src/performance/economy/invest_stage2_fast.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/invest_stage2_fast_test.exe
Build-Target src/performance/economy/post_cmd_refresh_fast_test.cpp @traceFlags -o .local/post_cmd_refresh_fast_test.exe
Build-Target src/performance/economy/building_eval_fast_test.cpp @traceFlags -o .local/building_eval_fast_test.exe
# The population model is an offline correctness test, deliberately excluded from dist.
Build-Target -shared src/performance/population/module.cpp '-Wl,--out-implib,.local/population.a' -o .local/population.dll
Build-Target src/performance/population/test.cpp .local/population.a -o .local/population_test.exe
Build-Target src/performance/population/pop_test.cpp -lcrypt32 -o .local/pop_test.exe

Build-Target -shared tests/hook_service.cpp -DV3_TEST_OBSERVER_DLL -I "$mh\include" -o "$native/hook-service/observer.dll"
Build-Target -shared @taskHooks tests/hook_service.cpp -DV3_TEST_TASK_DLL -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o "$native/hook-service/V3TaskQueue.dll"
Build-Target tests/hook_service.cpp -I "$mh\include" -luser32 -o "$native/hook-service/check.exe"

$hash.Dispose()
$file = "$native/build.ninja"
[IO.File]::WriteAllText((Join-Path $PSScriptRoot $file), $graph.ToString(), [Text.UTF8Encoding]::new($false))
$jobs = [Environment]::ProcessorCount
# FreePhysicalMemory is in KiB. Budget one GiB per job for the largest -O3 units.
$freeKB = (Get-CimInstance Win32_OperatingSystem -Property FreePhysicalMemory -ErrorAction SilentlyContinue).FreePhysicalMemory
if ($freeKB) { $jobs = [Math]::Min($jobs, [Math]::Max(1, [int][Math]::Floor($freeKB / 1MB))) }
Write-Host "Ninja: $jobs jobs, $($objects.Count) distinct C++ objects"
& $ninja -f $file -j $jobs
if ($LASTEXITCODE -ne 0) { throw "Native build failed" }

foreach ($folder in $out, 'dist-plugin\V3Performance') {
    foreach ($asset in @(
        'content_packs/v3mf.settings/gui/V3MFSettings.gui'
        'content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml'
        'content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml'
    )) {
        $target = Join-Path $folder $asset
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        Copy-Item -LiteralPath (Join-Path $fw $asset) -Destination $target -Force
    }
    $legacyNotice = Join-Path $folder 'MinHook-LICENSE.txt'
    if (Test-Path -LiteralPath $legacyNotice -PathType Leaf) {
        Remove-Item -LiteralPath $legacyNotice
    }
}
Copy-Item -LiteralPath 'src\framework\dist\v3mod_framework.dll' -Destination "$out\V3ModFramework.dll" -Force
# Keep the optional adapter out of dist, including for scripts/benchmark.py's file checks.
New-Item -ItemType Directory -Force -Path 'dist-plugin/plugins', 'dist-plugin/V3Performance' | Out-Null
foreach ($name in 'Play.exe', 'V3Performance.dll', 'V3Scheduler.dll', 'V3Memory.dll', 'V3TaskQueue.dll', 'V3ModFramework.dll') {
    Copy-Item -LiteralPath (Join-Path $out $name) -Destination 'dist-plugin/V3Performance' -Force
}
$steamCmd = (-join [char[]]@(0x8BBE,0x7F6E)) + 'Steam' + (-join [char[]]@(0x4E00,0x952E,0x542F,0x52A8)) + '.cmd'
foreach ($tool in $steamCmd, 'Setup_Steam_Launch.cmd', 'setup_steam_launch.ps1') {
    $srcTool = Join-Path 'src/launcher/steam' $tool
    Copy-Item -LiteralPath $srcTool -Destination $out -Force
    Copy-Item -LiteralPath $srcTool -Destination 'dist-plugin/V3Performance' -Force
}
# Tests run even when all binaries are up to date.
# Offline test with two independent MinHook engines and the actual host.
$hookTest = Join-Path '.local' ('hook-service-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path "$hookTest\V3ModFramework\plugins" | Out-Null
Copy-Item -LiteralPath "$native/hook-service/observer.dll" -Destination "$hookTest\V3ModFramework\plugins"
Copy-Item -LiteralPath "$native/hook-service/V3TaskQueue.dll", "$native/hook-service/check.exe" -Destination $hookTest
Copy-Item -LiteralPath "$out\V3ModFramework.dll" -Destination "$hookTest\V3ModFramework.dll" -Force
Push-Location -LiteralPath $hookTest
try {
    foreach ($order in 'task-first', 'host-first') {
        & $pyCmd.Source -B -X utf8 "$PSScriptRoot/src/framework/tests/fixture_grants.py" observer
        if ($LASTEXITCODE -ne 0) { throw "Observer test grant failed" }
        & .\check.exe $order
        if ($LASTEXITCODE -ne 0) { throw "Hook service test failed ($order)" }
    }
} finally { Pop-Location }
$testDir = (Resolve-Path -LiteralPath $hookTest).Path
if ((Split-Path -Parent $testDir) -eq (Resolve-Path -LiteralPath '.local').Path -and
    (Split-Path -Leaf $testDir) -match '^hook-service-[a-f0-9]{32}$') {
    Remove-Item -LiteralPath $testDir -Recurse -Force
}
if ($TaskTiming) {
    foreach ($unit in 'weekly_trace', 'valuation', 'wave3') {
        & ".local/${unit}_test.exe"
        if ($LASTEXITCODE -ne 0) { throw "$unit test failed" }
    }
    & .local\predictions_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Prediction test failed" }
    & .local\schedule_trace_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Schedule trace test failed" }
    & .local\dependency_join_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Dependency join test failed" }
    & .local\join_deflate_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Join compression test failed" }
    & .local\mp_unlock_test.exe
    if ($LASTEXITCODE -ne 0) { throw "MP unlock test failed" }
    & .local\updateai_commit_probe_test.exe
    if ($LASTEXITCODE -ne 0) { throw "UpdateAI commit probe test failed" }
    $originalTrace = $env:V3PERF_FORMATION_TRACE
    try {
        $env:V3PERF_FORMATION_TRACE = (New-Item -ItemType Directory -Path ".local\formation-$([guid]::NewGuid().ToString('N'))").FullName
        & .local\formation_trace_test.exe
        if ($LASTEXITCODE -ne 0) { throw "Formation trace test failed" }
    } finally {
        $env:V3PERF_FORMATION_TRACE = $originalTrace
    }
} else {
    & .local\join_rebuild_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Join rebuild test failed" }
}
& .local\combat_join_test.exe
if ($LASTEXITCODE -ne 0) { throw "Combat join test failed" }
& .local\region_order_test.exe
if ($LASTEXITCODE -ne 0) { throw "Region order test failed" }
& .local\auto_resync_test.exe
if ($LASTEXITCODE -ne 0) { throw "Auto resync test failed" }
& .local\session_reset_test.exe
if ($LASTEXITCODE -ne 0) { throw "Session reset test failed" }
& .local\cnpm_pool_test.exe
if ($LASTEXITCODE -ne 0) { throw "CNPM pool test failed" }
$env:Path = "$(Resolve-Path $out);$env:Path"
foreach ($test in @('.local\build_id_test.exe', '.local\mp_gui_diag_test.exe', '.local\infra_sync_fix_test.exe', '.local\load_crash_guard_test.exe', '.local\seed_trace_test.exe', '.local\frame_telemetry_test.exe', '.local\play_test.exe', '.local\updater_test.exe', '.local\queue_test.exe', '.local\join_transfer_test.exe', '.local\pace_test.exe', '.local\diorama_opt_test.exe', '.local\marker_diff_test.exe', '.local\military_cache_test.exe', '.local\gui_update_fast_test.exe', '.local\ai_fast_test.exe', '.local\action_batch_test.exe', '.local\astar_fast_test.exe', '.local\supply_astar_fast_test.exe', '.local\formation_astar_fast_test.exe', '.local\ai_a39_fast_test.exe', '.local\navy_ai_prep_fast_test.exe', '.local\ship_queue_batch_fast_test.exe', '.local\pop_fast_test.exe', '.local\employment_commit_fast_test.exe', '.local\pop_set_fast_test.exe', '.local\pop_rewrite_fast_test.exe', '.local\pop_aux_fast_test.exe', '.local\cnpm_fast_test.exe', '.local\wait_test.exe', '.local\task_pool_test.exe',
                    '.local\save_capacity_test.exe', '.local\oos_checksum_fast_test.exe', '.local\low_mem_gfx_test.exe', '.local\tex_upload_pace_test.exe', '.local\tex_share_test.exe', '.local\shader_reflect_mini_test.exe', '.local\font_map_ro_test.exe', '.local\particle_pages_test.exe', '.local\stream_save_test.exe', '.local\vfs_neg_cache_test.exe', '.local\gui_anim_pool_test.exe', '.local\mi_worker_collect_test.exe', '.local\debug_mesh_skip_test.exe', '.local\token_lookup_fast_test.exe', '.local\gfx_driver_opt_test.exe', '.local\log_filter_test.exe', '.local\growth_test.exe', '.local\migration_test.exe', '.local\migration_commit_test.exe', '.local\state_trades_fast_test.exe', '.local\state_trades_soa_test.exe', '.local\employment_soa_fast_test.exe', '.local\market_delta_fast_test.exe', '.local\goods_price_fast_test.exe', '.local\queue_eval_fast_test.exe', '.local\invest_priority_fast_test.exe', '.local\invest_eval_fast_test.exe', '.local\eval_goods_test.exe', '.local\invest_stage2_fast_test.exe', '.local\post_cmd_refresh_fast_test.exe', '.local\building_eval_fast_test.exe', '.local\scheduler_test.exe', '.local\topology_test.exe', '.local\multicore_boost_test.exe',
                    '.local\cultural_communities_test.exe', '.local\auto_place_test.exe', '.local\employment_candidates_test.exe', '.local\population_test.exe', '.local\pop_test.exe')) {
    & $test
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $test" }
}
