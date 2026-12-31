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
$env:Path = "$toolchain;$env:Path"
$env:TMP = $env:TEMP = (Resolve-Path .local).Path
function Build-Target {
    & "$toolchain\g++.exe" -std=c++20 -O3 -Wall -Wextra -static -s '-Wl,--no-insert-timestamp' @args
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $args" }
}
Build-Target -shared native/scheduling/worker.cpp '-Wl,--out-implib,.local/scheduler.a' -o "$out\V3Scheduler.dll"
Build-Target -shared native/memory/options.cpp native/memory/task_objects.cpp '-Wl,--out-implib,.local/memory.a' -o "$out\V3Memory.dll"
$mh = 'third_party\minhook'
foreach ($source in 'buffer', 'hook', 'trampoline', 'hde\hde64') {
    $obj = Split-Path $source -Leaf
    & "$toolchain\gcc.exe" -O2 -I "$mh\include" -c "$mh\src\$source.c" -o ".local\$obj.o"
    if ($LASTEXITCODE -ne 0) { throw "MinHook compilation failed: $source" }
}
$traceFlags = @()
$traceSource = @()
if ($TaskTiming) {
    $traceFlags = @('-DV3_PROFILE')
    foreach ($unit in 'weekly_trace', 'valuation', 'wave3') {
        Build-Target "native/profiling/${unit}_test.cpp" @traceFlags -o ".local/${unit}_test.exe"
        & ".local/${unit}_test.exe"
        if ($LASTEXITCODE -ne 0) { throw "$unit test failed" }
    }
    Build-Target native/profiling/predictions_test.cpp -o .local/predictions_test.exe
    & .local\predictions_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Prediction test failed" }
    Build-Target native/profiling/schedule_trace_test.cpp @traceFlags -o .local/schedule_trace_test.exe
    & .local\schedule_trace_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Schedule trace test failed" }
    Build-Target native/scheduling/dependency_join_test.cpp @traceFlags -I "$mh\include" -o .local/dependency_join_test.exe
    & .local\dependency_join_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Dependency join test failed" }
    Build-Target native/memory/join_deflate_test.cpp native/memory/join_deflate.cpp native/memory/stream_save.cpp @traceFlags -I "$mh\include" -lcrypt32 -o .local/join_deflate_test.exe
    & .local\join_deflate_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Join compression test failed" }
    Build-Target native/ai/mp_unlock_test.cpp @traceFlags -o .local/mp_unlock_test.exe
    & .local\mp_unlock_test.exe
    if ($LASTEXITCODE -ne 0) { throw "MP unlock test failed" }
    Build-Target native/ai/updateai_commit_probe_test.cpp @traceFlags -o .local/updateai_commit_probe_test.exe
    & .local\updateai_commit_probe_test.exe
    if ($LASTEXITCODE -ne 0) { throw "UpdateAI commit probe test failed" }
    Build-Target native/diag/formation_trace_test.cpp @traceFlags -I "$mh\include" -o .local/formation_trace_test.exe
    $originalTrace = $env:V3PERF_FORMATION_TRACE
    try {
        $env:V3PERF_FORMATION_TRACE = (New-Item -ItemType Directory -Path ".local\formation-$([guid]::NewGuid().ToString('N'))").FullName
        & .local\formation_trace_test.exe
        if ($LASTEXITCODE -ne 0) { throw "Formation trace test failed" }
    } finally {
        $env:V3PERF_FORMATION_TRACE = $originalTrace
    }
    $traceSource = @('native/profiling/weekly.cpp', 'native/profiling/valuation.cpp',
                     'native/profiling/tasks.cpp', 'native/profiling/handoffs.cpp',
                     'native/profiling/dispatch.cpp', 'native/profiling/search.cpp',
                     'native/profiling/calls.cpp', 'native/profiling/stages.cpp',
                     'native/profiling/ai.cpp', 'native/profiling/opt_probe.cpp',
                     'native/profiling/wall_profile.cpp', 'native/scheduling/dependency_join.cpp',
                     'native/ai/updateai_commit_probe.cpp',
                     'native/diag/frame_telemetry.cpp', '-lcrypt32')
} else {
    Build-Target native/memory/join_rebuild_test.cpp -I "$mh\include" -o .local/join_rebuild_test.exe
    & .local\join_rebuild_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Join rebuild test failed" }
}
Build-Target native/memory/combat_join_test.cpp @traceFlags -o .local/combat_join_test.exe
& .local\combat_join_test.exe
if ($LASTEXITCODE -ne 0) { throw "Combat join test failed" }
Build-Target native/diag/region_order_test.cpp @traceFlags -I "$mh\include" -o .local/region_order_test.exe
& .local\region_order_test.exe
if ($LASTEXITCODE -ne 0) { throw "Region order test failed" }
Build-Target native/diag/auto_resync_test.cpp @traceFlags -o .local/auto_resync_test.exe
& .local\auto_resync_test.exe
if ($LASTEXITCODE -ne 0) { throw "Auto resync test failed" }
Build-Target native/scheduling/session_reset_test.cpp native/scheduling/session_reset.cpp @traceFlags -I "$mh\include" -o .local/session_reset_test.exe
& .local\session_reset_test.exe
if ($LASTEXITCODE -ne 0) { throw "Session reset test failed" }
Build-Target -shared native/scheduling/tasks.cpp native/scheduling/session_reset.cpp native/scheduling/pace.cpp native/scheduling/join_transfer.cpp native/scheduling/multicore_boost.cpp native/diag/mp_gui_diag.cpp native/map/diorama_opt.cpp native/map/marker_diff.cpp native/gui/military_cache.cpp native/gui/gui_update_fast.cpp native/population/parallel.cpp native/population/migration.cpp native/population/migration_commit.cpp native/population/cnpm_fast.cpp native/population/pop_fast.cpp native/population/employment_commit_fast.cpp native/population/pop_set_fast.cpp native/economy/state_trades_fast.cpp native/economy/state_trades_soa.cpp native/economy/employment_soa_fast.cpp native/economy/market_delta_fast.cpp native/economy/goods_price_fast.cpp native/economy/queue_eval_fast.cpp native/economy/invest_priority_fast.cpp native/economy/invest_eval_fast.cpp native/economy/building_eval_fast.cpp native/memory/save_capacity.cpp native/memory/oos_checksum_fast.cpp native/memory/low_mem_gfx.cpp native/memory/shader_reflect_mini.cpp native/memory/font_map_ro.cpp native/memory/particle_pages.cpp native/memory/stream_save.cpp native/ai/fast_paths.cpp native/ai/astar_fast.cpp native/ai/supply_astar_fast.cpp native/ai/formation_astar_fast.cpp native/ai/action_runtime_fast.cpp native/ai/navy_ai_prep_fast.cpp native/ai/ship_queue_batch_fast.cpp native/memory/join_deflate.cpp @traceFlags @traceSource -I "$mh\include" .local/memory.a .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -luser32 '-Wl,--out-implib,.local/tasks.a' -o "$out\V3TaskQueue.dll"
# Keep both notices in the launcher, including on an incremental rebuild.
& "$toolchain\windres.exe" -I . -i native/licenses.rc -O coff -o .local/licenses.o
if ($LASTEXITCODE -ne 0) { throw "License resource compilation failed" }
foreach ($folder in $out, 'dist-plugin\V3Performance') {
    $legacyNotice = Join-Path $folder 'MinHook-LICENSE.txt'
    if (Test-Path -LiteralPath $legacyNotice -PathType Leaf) {
        Remove-Item -LiteralPath $legacyNotice
    }
}
Build-Target -shared native/engine.cpp @traceFlags .local/scheduler.a .local/memory.a .local/tasks.a -lcrypt32 -o "$out\V3Performance.dll"
Build-Target -mwindows -municode native/play.cpp native/updater.cpp .local/licenses.o -lcrypt32 -o "$out\Play.exe"
Build-Target -shared native/bootstrap/version.cpp -Wno-cast-function-type -o dist/version.dll
$pyCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pyCmd) { $pyCmd = Get-Command python3 -ErrorAction SilentlyContinue }
if (-not $pyCmd) { throw "Python 3.11+ is required to build V3ModFramework.dll." }
& $pyCmd.Source -B -X utf8 V3ModFramework/tools/v3mf_build.py --bootstrap-zig --host --no-update-manifest --werror
if ($LASTEXITCODE -ne 0) { throw "V3ModFramework host build failed" }
Copy-Item -LiteralPath 'V3ModFramework\dist\v3mod_framework.dll' -Destination "$out\V3ModFramework.dll" -Force
# Keep the optional adapter out of dist, including for scripts/benchmark.py's file checks.
New-Item -ItemType Directory -Force -Path 'dist-plugin/plugins', 'dist-plugin/V3Performance' | Out-Null
Build-Target -shared native/bootstrap/version.cpp -DV3_PLUGIN_ENTRY -Wno-cast-function-type '-Wl,--exclude-all-symbols' -o dist-plugin/plugins/V3PerformanceLoader.dll
foreach ($name in 'Play.exe', 'V3Performance.dll', 'V3Scheduler.dll', 'V3Memory.dll', 'V3TaskQueue.dll', 'V3ModFramework.dll') {
    Copy-Item -LiteralPath (Join-Path $out $name) -Destination 'dist-plugin/V3Performance' -Force
}
$steamCmd = (-join [char[]]@(0x8BBE,0x7F6E)) + 'Steam' + (-join [char[]]@(0x4E00,0x952E,0x542F,0x52A8)) + '.cmd'
foreach ($tool in $steamCmd, 'Setup_Steam_Launch.cmd', 'setup_steam_launch.ps1') {
    $srcTool = Join-Path 'tools' $tool
    Copy-Item -LiteralPath $srcTool -Destination $out -Force
    Copy-Item -LiteralPath $srcTool -Destination 'dist-plugin/V3Performance' -Force
}

Build-Target native/build_id_test.cpp -lcrypt32 -o .local/build_id_test.exe
Build-Target native/diag/mp_gui_diag_test.cpp @traceFlags -o .local/mp_gui_diag_test.exe
Build-Target native/diag/infra_sync_fix_test.cpp @traceFlags -I "$mh\include" -o .local/infra_sync_fix_test.exe
Build-Target native/diag/load_crash_guard_test.cpp @traceFlags -I "$mh\include" -o .local/load_crash_guard_test.exe
Build-Target native/diag/seed_trace_test.cpp @traceFlags -I "$mh\include" -o .local/seed_trace_test.exe
Build-Target native/diag/frame_telemetry_test.cpp @traceFlags -o .local/frame_telemetry_test.exe
# Local fixture host for tests/bootstrap.py. Never shipped.
Build-Target native/bootstrap/entry_test.cpp -o .local/bootstrap_test.exe
# Local chain-forwarding fixtures for tests/chain.py. Never shipped.
New-Item -ItemType Directory -Force -Path '.local/chain-test' | Out-Null
Build-Target native/bootstrap/chain_host_test.cpp -o .local/chain-test/host.exe
Build-Target -shared -Wno-cast-function-type native/bootstrap/chain_fixture.cpp -o .local/chain-test/partner.dll
Build-Target -shared -Wno-cast-function-type -DV3_PARTNER_ID=2 native/bootstrap/chain_fixture.cpp -o .local/chain-test/partner2.dll
Build-Target -shared -Wno-cast-function-type -DV3_NO_VERSION_EXPORTS native/bootstrap/chain_fixture.cpp -o .local/chain-test/partner_no_exports.dll
Build-Target native/play_test.cpp native/updater.cpp -o .local/play_test.exe
Build-Target native/updater_test.cpp native/updater.cpp @traceFlags -o .local/updater_test.exe
Build-Target native/scheduling/integration.cpp .local/scheduler.a -o .local/scheduler_test.exe
Build-Target native/scheduling/topology_test.cpp @traceFlags -o .local/topology_test.exe
Build-Target native/scheduling/multicore_boost_test.cpp @traceFlags -o .local/multicore_boost_test.exe
Build-Target native/scheduling/queue_test.cpp @traceFlags -o .local/queue_test.exe
Build-Target native/scheduling/join_transfer_test.cpp @traceFlags -o .local/join_transfer_test.exe
Build-Target native/scheduling/pace_test.cpp @traceFlags -o .local/pace_test.exe
Build-Target native/map/diorama_opt_test.cpp -o .local/diorama_opt_test.exe
Build-Target native/map/marker_diff_test.cpp -o .local/marker_diff_test.exe
Build-Target native/gui/military_cache_test.cpp @traceFlags -I "$mh\include" -o .local/military_cache_test.exe
Build-Target native/gui/gui_update_fast_test.cpp -o .local/gui_update_fast_test.exe
Build-Target native/ai/fast_paths_test.cpp -o .local/ai_fast_test.exe
Build-Target native/ai/action_batch_test.cpp @traceFlags -o .local/action_batch_test.exe
Build-Target native/ai/astar_fast_test.cpp @traceFlags -I "$mh\include" -o .local/astar_fast_test.exe
Build-Target native/ai/supply_astar_fast_test.cpp @traceFlags -o .local/supply_astar_fast_test.exe
Build-Target native/ai/formation_astar_fast_test.cpp @traceFlags -o .local/formation_astar_fast_test.exe
Build-Target native/ai/navy_ai_prep_fast_test.cpp @traceFlags -o .local/navy_ai_prep_fast_test.exe
Build-Target native/ai/ship_queue_batch_fast_test.cpp -o .local/ship_queue_batch_fast_test.exe
Build-Target native/population/pop_fast_test.cpp -o .local/pop_fast_test.exe
Build-Target native/population/employment_commit_fast_test.cpp -o .local/employment_commit_fast_test.exe
Build-Target native/population/pop_set_fast_test.cpp -o .local/pop_set_fast_test.exe
Build-Target native/population/cnpm_fast_test.cpp -o .local/cnpm_fast_test.exe
Build-Target native/population/cnpm_pool_test.cpp -DV3_PROFILE -I "$mh\include" -o .local/cnpm_pool_test.exe
& .local\cnpm_pool_test.exe
if ($LASTEXITCODE -ne 0) { throw "CNPM pool test failed" }
Build-Target native/wait/test.cpp -o .local/wait_test.exe
Build-Target native/memory/task_pool_test.cpp -o .local/task_pool_test.exe
Build-Target native/memory/save_capacity_test.cpp -o .local/save_capacity_test.exe
Build-Target native/memory/oos_checksum_fast_test.cpp @traceFlags -o .local/oos_checksum_fast_test.exe
Build-Target native/memory/low_mem_gfx_test.cpp @traceFlags -o .local/low_mem_gfx_test.exe
Build-Target native/memory/tex_upload_pace_test.cpp @traceFlags -I "$mh\include" -o .local/tex_upload_pace_test.exe
Build-Target native/memory/tex_share_test.cpp @traceFlags -o .local/tex_share_test.exe
Build-Target native/memory/shader_reflect_mini_test.cpp native/memory/shader_reflect_mini.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/shader_reflect_mini_test.exe
Build-Target native/memory/font_map_ro_test.cpp native/memory/font_map_ro.cpp @traceFlags -I "$mh\include" .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/font_map_ro_test.exe
Build-Target native/memory/particle_pages_test.cpp -o .local/particle_pages_test.exe
Build-Target native/memory/stream_save_test.cpp @traceFlags -o .local/stream_save_test.exe
Build-Target native/population/growth_test.cpp -o .local/growth_test.exe
Build-Target native/population/migration_test.cpp -o .local/migration_test.exe
Build-Target native/population/migration_commit_test.cpp @traceFlags -o .local/migration_commit_test.exe
Build-Target native/population/cultural_communities_test.cpp @traceFlags -o .local/cultural_communities_test.exe
Build-Target native/economy/auto_place_test.cpp @traceFlags -o .local/auto_place_test.exe
Build-Target native/economy/state_trades_fast_test.cpp @traceFlags -o .local/state_trades_fast_test.exe
Build-Target native/economy/state_trades_soa_test.cpp @traceFlags -o .local/state_trades_soa_test.exe
Build-Target native/economy/employment_soa_fast_test.cpp @traceFlags -o .local/employment_soa_fast_test.exe
Build-Target native/economy/employment_candidates_test.cpp -o .local/employment_candidates_test.exe
Build-Target native/economy/market_delta_fast_test.cpp @traceFlags -o .local/market_delta_fast_test.exe
Build-Target native/economy/goods_price_fast_test.cpp -o .local/goods_price_fast_test.exe
Build-Target native/economy/queue_eval_fast_test.cpp @traceFlags -o .local/queue_eval_fast_test.exe
Build-Target native/economy/invest_priority_fast_test.cpp @traceFlags -o .local/invest_priority_fast_test.exe
Build-Target native/economy/invest_eval_fast_test.cpp @traceFlags -o .local/invest_eval_fast_test.exe
Build-Target native/economy/building_eval_fast_test.cpp @traceFlags -o .local/building_eval_fast_test.exe
$env:Path = "$(Resolve-Path $out);$env:Path"

# The population model is an offline correctness test, deliberately excluded from dist.
Build-Target -shared native/population/module.cpp '-Wl,--out-implib,.local/population.a' -o .local/population.dll
Build-Target native/population/test.cpp .local/population.a -o .local/population_test.exe
Build-Target native/pop_test.cpp -lcrypt32 -o .local/pop_test.exe
foreach ($test in @('.local\build_id_test.exe', '.local\mp_gui_diag_test.exe', '.local\infra_sync_fix_test.exe', '.local\load_crash_guard_test.exe', '.local\seed_trace_test.exe', '.local\frame_telemetry_test.exe', '.local\play_test.exe', '.local\updater_test.exe', '.local\queue_test.exe', '.local\join_transfer_test.exe', '.local\pace_test.exe', '.local\diorama_opt_test.exe', '.local\marker_diff_test.exe', '.local\military_cache_test.exe', '.local\gui_update_fast_test.exe', '.local\ai_fast_test.exe', '.local\action_batch_test.exe', '.local\astar_fast_test.exe', '.local\supply_astar_fast_test.exe', '.local\formation_astar_fast_test.exe', '.local\navy_ai_prep_fast_test.exe', '.local\ship_queue_batch_fast_test.exe', '.local\pop_fast_test.exe', '.local\employment_commit_fast_test.exe', '.local\pop_set_fast_test.exe', '.local\cnpm_fast_test.exe', '.local\wait_test.exe', '.local\task_pool_test.exe',
                    '.local\save_capacity_test.exe', '.local\oos_checksum_fast_test.exe', '.local\low_mem_gfx_test.exe', '.local\tex_upload_pace_test.exe', '.local\tex_share_test.exe', '.local\shader_reflect_mini_test.exe', '.local\font_map_ro_test.exe', '.local\particle_pages_test.exe', '.local\stream_save_test.exe', '.local\growth_test.exe', '.local\migration_test.exe', '.local\migration_commit_test.exe', '.local\state_trades_fast_test.exe', '.local\state_trades_soa_test.exe', '.local\employment_soa_fast_test.exe', '.local\market_delta_fast_test.exe', '.local\goods_price_fast_test.exe', '.local\queue_eval_fast_test.exe', '.local\invest_priority_fast_test.exe', '.local\invest_eval_fast_test.exe', '.local\building_eval_fast_test.exe', '.local\scheduler_test.exe', '.local\topology_test.exe', '.local\multicore_boost_test.exe',
                    '.local\cultural_communities_test.exe', '.local\auto_place_test.exe', '.local\employment_candidates_test.exe', '.local\population_test.exe', '.local\pop_test.exe')) {
    & $test
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $test" }
}
