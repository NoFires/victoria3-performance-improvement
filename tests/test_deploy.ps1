# Offline deployment tests. All game files and release artifacts are inert fixtures.
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$localRoot = [IO.Directory]::CreateDirectory((Join-Path $repoRoot '.local')).FullName
$root = Join-Path $localRoot ('deploy-test-' + [guid]::NewGuid().ToString('N'))
$game = Join-Path $root 'Victoria 3'
$bin = Join-Path $game 'binaries'
$exe = Join-Path $bin 'victoria3.exe'
$version = Join-Path $bin 'version.dll'
$versionOrig = Join-Path $bin 'version_orig.dll'
$customPartner = Join-Path $bin 'custom_third.dll'
$loader = Join-Path $bin 'plugins\V3PerformanceLoader.dll'
$other = Join-Path $bin 'plugins\Other.dll'
$core = Join-Path $bin 'V3Performance'
$chainCfg = Join-Path $core 'chain_dll.txt'
$deploy = Join-Path $root 'deploy.ps1'
$deployFail = Join-Path $root 'deploy_fail.ps1'

function Write-Fixture([string]$Path, [string]$Text) {
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Path)) | Out-Null
    [IO.File]::WriteAllText($Path, $Text)
}
function Assert-Fixture([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}
function Assert-Rejected([scriptblock]$Action, [string]$Reason) {
    try { & $Action | Out-Null } catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        return
    }
    throw "Deployment should have failed: $Reason"
}
function Assert-OtherFiles {
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Third-party version.dll changed'
    Assert-Fixture ([IO.File]::ReadAllText($other) -eq 'unrelated') 'Other plugin changed'
}

try {
    Write-Fixture $exe 'supported fixture'
    # Substitute only the expected digest in the isolated copy, keeping the real hash check.
    $source = [IO.File]::ReadAllText((Join-Path $repoRoot 'deploy.ps1'))
    $expected = 'E7FE351A1428A6FC402C3C3369E682671A3483C76CEBC1969DF50C84E8056A25'
    $patched = $source.Replace($expected, (Get-FileHash -LiteralPath $exe).Hash)
    Write-Fixture $deploy $patched
    # Variant that fails at final entry commit to exercise full install rollback.
    $sentinel = '[IO.File]::Move($pending, $entry)'
    Assert-Fixture ($patched.Contains($sentinel)) 'Missing entry commit sentinel in deploy.ps1'
    Write-Fixture $deployFail ($patched.Replace($sentinel, "throw 'injected commit failure'"))

    $steamCmd = (-join [char[]]@(0x8BBE,0x7F6E)) + 'Steam' + (-join [char[]]@(0x4E00,0x952E,0x542F,0x52A8)) + '.cmd'
    $common = @('Play.exe','V3TaskQueue.dll',$steamCmd,'Setup_Steam_Launch.cmd','setup_steam_launch.ps1')
    $retired = @('V3Performance.dll','V3Memory.dll','V3Scheduler.dll')
    $official = @()
    foreach ($id in 'v3_scheduler','v3_memory','v3_simulation','v3_rendering','v3_diagnostics') {
        $official += @("plugins\$id\$id.dll", "plugins\$id\plugin.json")
    }
    $modules = $common + 'V3ModFramework.dll' + $official
    $settings = 'content_packs\v3mf.settings'
    $assets = @("$settings\gui\V3MFSettings.gui",
                "$settings\localization\english\v3mf_settings_l_english.yml",
                "$settings\localization\simp_chinese\v3mf_settings_l_simp_chinese.yml")
    $notice = Join-Path $core 'MinHook-LICENSE.txt'
    Assert-Fixture (($modules + $assets).Count -eq 19) 'Expected 20 files including the entry'
    foreach ($dist in 'dist','dist-plugin') {
        foreach ($file in ($modules + $assets)) { Write-Fixture (Join-Path $root "$dist\V3Performance\$file") "$dist/$file" }
    }
    Write-Fixture (Join-Path $root 'dist\version.dll') 'normal'
    Write-Fixture (Join-Path $root 'dist-plugin\plugins\V3PerformanceLoader.dll') 'plugin'

    $legacyReceipt = Join-Path $core '.chain-install'
    Write-Fixture $legacyReceipt 'legacy'
    Assert-Rejected { & $deploy -GameDir $game -Plugin } 'legacy chain receipt'
    Assert-Rejected { & $deploy -GameDir $game -Uninstall } 'legacy chain receipt'
    Assert-Rejected { & $deploy -GameDir $game -ChainName 'version_orig.dll' } 'legacy chain receipt'
    [IO.File]::Delete($legacyReceipt)
    [IO.Directory]::Delete($core, $false)

    # -ChainName validation and mutual exclusion with -Plugin.
    Assert-Rejected { & $deploy -GameDir $game -Plugin -ChainName 'version_orig.dll' } 'Cannot combine'
    Assert-Rejected { & $deploy -GameDir $game -Migrate -Uninstall } 'Cannot combine'
    Assert-Rejected { & $deploy -GameDir $game -Migrate -Plugin } 'Cannot combine'
    foreach ($bad in '../a.dll', 'sub\a.dll', 'sub/a.dll', 'version.dll', 'V3Performance.dll',
                     'V3Scheduler.dll', 'V3TaskQueue.dll', 'V3Memory.dll', 'V3ModFramework.dll',
                     'v3mod_framework.dll', 'V3PerformanceLoader.dll', 'v3_scheduler.dll',
                     'v3_memory.dll', 'v3_simulation.dll', 'v3_rendering.dll', 'v3_diagnostics.dll',
                     'steam_api64.dll', 'foo.txt', '.dll', 'a..b.dll', ' version_orig.dll') {
        Assert-Rejected { & $deploy -GameDir $game -ChainName $bad } 'Invalid -ChainName'
    }

    Write-Fixture $exe 'wrong build'
    Assert-Rejected { & $deploy -GameDir $game -Plugin } 'Unsupported game build'
    Write-Fixture $exe 'supported fixture'
    Assert-Rejected { & $deploy -GameDir $bin -Plugin } 'third-party'
    Write-Fixture $version ''
    Assert-Rejected { & $deploy -GameDir $bin -Plugin } 'third-party'
    Write-Fixture $version 'normal'
    Assert-Rejected { & $deploy -GameDir $bin -Plugin } 'third-party'
    Write-Fixture $version 'external'
    Assert-Rejected { & $deploy -GameDir $game } 'Nothing overwritten'
    $play = Join-Path $root 'dist-plugin\V3Performance\Play.exe'
    Write-Fixture $play ''
    Assert-Rejected { & $deploy -GameDir $bin -Plugin } 'non-empty'
    Assert-Fixture (!(Test-Path -LiteralPath $core)) 'Partial installation after invalid package'
    Write-Fixture $play 'dist-plugin/Play.exe'

    # Reject -Plugin when chain_dll.txt exists.
    Write-Fixture $chainCfg "custom_third.dll`n"
    Assert-Rejected { & $deploy -GameDir $game -Plugin } 'chain_dll.txt'
    [IO.File]::Delete($chainCfg)
    [IO.Directory]::Delete($core, $false)

    & $deploy -GameDir $game -Plugin
    Assert-Fixture (Test-Path -LiteralPath $exe -PathType Leaf) 'Missing sandbox executable'
    & (Join-Path $repoRoot 'src\framework\tools\install_runtime.ps1') -Action install -GameDir $game
    Assert-Fixture (!(Test-Path -LiteralPath (Join-Path $bin 'V3ModFramework'))) 'Unexpected legacy framework root'
    Assert-Fixture (!(Test-Path -LiteralPath $chainCfg)) 'Standalone installer preempted bundled host'
    Assert-Fixture ([IO.File]::ReadAllText($loader) -eq 'plugin') 'Wrong plugin entry'
    Assert-Fixture (@(Get-ChildItem -LiteralPath $core -File -Recurse).Count -eq ($modules + $assets).Count) 'Unexpected plugin files'
    foreach ($file in ($modules + $assets)) {
        Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "dist-plugin/$file") "Wrong $file"
    }
    Write-Fixture $other 'unrelated'
    Assert-Rejected { & $deploy -GameDir $bin -Uninstall } 'Plugin loader already present'
    $livePlay = Join-Path $core 'Play.exe'
    Write-Fixture $livePlay 'changed'
    Assert-Rejected { & $deploy -GameDir $bin -Plugin -Uninstall } 'Different installed build'
    Assert-Fixture ((Test-Path -LiteralPath $loader) -and @(Get-ChildItem -LiteralPath $core -File -Recurse).Count -eq ($modules + $assets).Count) 'Partial uninstall'
    Write-Fixture $livePlay 'dist-plugin/Play.exe'
    # Allow hash verification but block the last move to exercise rollback on Windows.
    $locked = [IO.File]::Open($livePlay, 'Open', 'Read', 'Read')
    try {
        $rejected = $false
        try { & $deploy -GameDir $bin -Plugin -Uninstall } catch { $rejected = $true }
        Assert-Fixture $rejected 'Uninstalled a locked file'
    } finally { $locked.Dispose() }
    Assert-Fixture ((Test-Path -LiteralPath $loader) -and @(Get-ChildItem -LiteralPath $core -File -Recurse).Count -eq ($modules + $assets).Count) 'Rollback failed'
    Assert-OtherFiles
    & $deploy -GameDir $bin -Plugin -Uninstall
    Assert-OtherFiles
    Write-Fixture $loader 'occupied'
    Assert-Rejected { & $deploy -GameDir $game -Plugin } 'Nothing overwritten'
    Assert-Fixture ([IO.File]::ReadAllText($loader) -eq 'occupied') 'Existing loader overwritten'
    Remove-Item -LiteralPath $loader
    & $deploy -GameDir $bin -Plugin
    Write-Fixture (Join-Path $core 'user.log') 'keep'
    Write-Fixture $notice 'unowned'
    & $deploy -GameDir $game -Plugin -Uninstall
    Assert-OtherFiles
    Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core 'user.log')) -eq 'keep') 'User log removed'
    Assert-Fixture ([IO.File]::ReadAllText($notice) -eq 'unowned') 'Unverified notice removed'
    Remove-Item -LiteralPath $notice
    Remove-Item -LiteralPath (Join-Path $core 'user.log')
    Remove-Item -LiteralPath $core
    Remove-Item -LiteralPath $version

    # Standard install / uninstall.
    & $deploy -GameDir $game
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'Wrong standard entry'
    Assert-Fixture ([IO.File]::ReadAllText($livePlay) -eq 'dist/Play.exe') 'Wrong standard module'
    Assert-Fixture (@(Get-ChildItem -LiteralPath $core -File -Recurse).Count -eq ($modules + $assets).Count) 'Unexpected standard files'
    foreach ($file in $assets) {
        Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "dist/$file") "Wrong $file"
    }
    & $deploy -GameDir $bin -Uninstall
    Assert-Fixture (!(Test-Path -LiteralPath $version) -and !(Test-Path -LiteralPath $core)) 'Standard files left behind'
    Assert-Fixture ([IO.File]::ReadAllText($other) -eq 'unrelated') 'Unrelated plugin removed'

    # Refuse to remove a modified host or plugin before moving the entry.
    & $deploy -GameDir $game
    $framework = Join-Path $core 'V3ModFramework.dll'
    Write-Fixture $framework 'changed'
    Assert-Rejected { & $deploy -GameDir $game -Uninstall } 'Different installed build'
    Assert-Fixture (Test-Path -LiteralPath $version) 'Entry moved before framework verification'
    Write-Fixture $framework 'dist/V3ModFramework.dll'
    $manifest = Join-Path $core $official[1]
    Write-Fixture $manifest 'changed manifest'
    Assert-Rejected { & $deploy -GameDir $game -Uninstall } 'Different installed build'
    Assert-Fixture (Test-Path -LiteralPath $version) 'Entry moved before manifest verification'
    Write-Fixture $manifest "dist/$($official[1])"
    & $deploy -GameDir $game -Uninstall
    Assert-Fixture (!(Test-Path -LiteralPath $version) -and !(Test-Path -LiteralPath $core)) 'Standard uninstall failed'

    # Unified chain mode: missing / self-matching / existing target rejections.
    Assert-Rejected { & $deploy -GameDir $game -ChainName 'version_orig.dll' } 'third-party version.dll'
    Write-Fixture $version 'normal'
    Assert-Rejected { & $deploy -GameDir $game -ChainName 'version_orig.dll' } 'already matches'
    Write-Fixture $version 'external'
    Write-Fixture $versionOrig 'occupied'
    Assert-Rejected { & $deploy -GameDir $game -ChainName 'version_orig.dll' } 'already exists'
    Remove-Item -LiteralPath $versionOrig

    # Default chain target (version_orig.dll): rollback, install, auto-restore uninstall.
    Assert-Rejected { & $deployFail -GameDir $game -ChainName 'version_orig.dll' } 'injected commit failure'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Partner not restored on rollback'
    Assert-Fixture (!(Test-Path -LiteralPath $versionOrig) -and !(Test-Path -LiteralPath $core)) 'Leftover files after rollback'

    & $deploy -GameDir $game -ChainName 'version_orig.dll'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'Wrong chained standard entry'
    Assert-Fixture ([IO.File]::ReadAllText($versionOrig) -eq 'external') 'Wrong renamed version_orig.dll'
    Assert-Fixture (!(Test-Path -LiteralPath $chainCfg)) 'chain_dll.txt should not be written for version_orig.dll'
    Assert-Fixture (@(Get-ChildItem -LiteralPath $core -File -Recurse).Count -eq ($modules + $assets).Count) 'Unexpected chain files'
    & $deploy -GameDir $bin -Uninstall
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'version_orig.dll not restored'
    Assert-Fixture (!(Test-Path -LiteralPath $versionOrig) -and !(Test-Path -LiteralPath $core)) 'Chain files left behind'

    # Manual rename workflow: standard install without -ChainName leaves version_orig.dll intact and uninstall restores it.
    [IO.File]::Move($version, $versionOrig)
    & $deploy -GameDir $game
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'Wrong manual-chain entry'
    Assert-Fixture ([IO.File]::ReadAllText($versionOrig) -eq 'external') 'Manual version_orig.dll altered'
    & $deploy -GameDir $game -Uninstall
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Manual version_orig.dll not restored'
    Assert-Fixture (!(Test-Path -LiteralPath $versionOrig) -and !(Test-Path -LiteralPath $core)) 'Manual chain leftovers'

    # Custom chain target (custom_third.dll): rollback, chain_dll.txt creation, mismatch rejection, locked rollback, cleanup & restore.
    Assert-Rejected { & $deployFail -GameDir $game -ChainName 'custom_third.dll' } 'injected commit failure'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Custom partner not restored on rollback'
    Assert-Fixture (!(Test-Path -LiteralPath $customPartner) -and !(Test-Path -LiteralPath $core)) 'Custom leftovers after rollback'

    & $deploy -GameDir $game -ChainName 'custom_third.dll'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'Wrong custom-chain entry'
    Assert-Fixture ([IO.File]::ReadAllText($customPartner) -eq 'external') 'Wrong renamed custom_third.dll'
    Assert-Fixture ([IO.File]::ReadAllText($chainCfg).Trim() -eq 'custom_third.dll') 'Wrong chain_dll.txt contents'
    $cfgBytes = [IO.File]::ReadAllBytes($chainCfg)
    Assert-Fixture (-not ($cfgBytes.Length -ge 3 -and $cfgBytes[0] -eq 0xEF -and $cfgBytes[1] -eq 0xBB -and $cfgBytes[2] -eq 0xBF)) 'Unexpected UTF-8 BOM in chain_dll.txt'

    Assert-Rejected { & $deploy -GameDir $game -Uninstall -ChainName 'other_third.dll' } 'does not match'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal' -and (Test-Path -LiteralPath $chainCfg)) 'Mismatch uninstall modified files'

    $lockedCustom = [IO.File]::Open($livePlay, 'Open', 'Read', 'Read')
    try {
        $rejected = $false
        try { & $deploy -GameDir $game -Uninstall } catch { $rejected = $true }
        Assert-Fixture $rejected 'Uninstalled custom chain while locked'
    } finally { $lockedCustom.Dispose() }
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal' -and [IO.File]::ReadAllText($customPartner) -eq 'external' -and (Test-Path -LiteralPath $chainCfg)) 'Custom chain uninstall rollback failed'

    & $deploy -GameDir $game -Uninstall
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Custom partner not restored'
    Assert-Fixture (!(Test-Path -LiteralPath $customPartner) -and !(Test-Path -LiteralPath $chainCfg) -and !(Test-Path -LiteralPath $core)) 'Custom chain leftovers'

    # Reject NUL byte anywhere in chain_dll.txt on uninstall.
    & $deploy -GameDir $game -ChainName 'custom_third.dll'
    [IO.File]::WriteAllBytes($chainCfg, [byte[]]([Text.Encoding]::UTF8.GetBytes("# comment`n") + 0 + [Text.Encoding]::UTF8.GetBytes("custom_third.dll`n")))
    Assert-Rejected { & $deploy -GameDir $game -Uninstall } 'NUL byte'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal' -and (Test-Path -LiteralPath $chainCfg)) 'NUL chain_dll.txt modified files'
    [IO.File]::WriteAllText($chainCfg, "custom_third.dll`n", [Text.UTF8Encoding]::new($false))
    & $deploy -GameDir $game -Uninstall -ChainName 'custom_third.dll'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Explicit custom partner not restored'
    Assert-Fixture (!(Test-Path -LiteralPath $customPartner) -and !(Test-Path -LiteralPath $chainCfg) -and !(Test-Path -LiteralPath $core)) 'Explicit custom chain leftovers'
    Remove-Item -LiteralPath $version

    # Standard upgrades retain the partner. An older framework in the chain
    # would initialize a second host, so it must be migrated separately.
    $receipt = Join-Path $bin 'V3ModFramework\install_receipt.json'
    $previous = Join-Path $root 'previous-chain'
    Copy-Item -LiteralPath (Join-Path $root 'dist') -Destination $previous -Recurse
    Write-Fixture $version 'external'
    & $deploy -GameDir $bin -ChainName 'custom_third.dll'
    Write-Fixture $receipt 'unknown'
    Assert-Rejected { & $deploy -GameDir $bin -UpgradeFrom $previous } 'legacy framework'
    [IO.File]::Delete($receipt)
    $oldData = Join-Path $bin 'V3ModFramework\framework.ini'
    Write-Fixture $oldData 'preserve old data'
    Write-Fixture $chainCfg 'v3mod_framework.dll'
    Assert-Rejected { & $deploy -GameDir $bin -UpgradeFrom $previous } 'reserved filename'
    Write-Fixture $chainCfg 'missing.dll'
    Assert-Rejected { & $deploy -GameDir $bin -UpgradeFrom $previous } 'Chain target missing'
    Write-Fixture $chainCfg 'custom_third.dll'
    Assert-Rejected { & $deploy -GameDir $bin -UpgradeFrom "$bin\" } 'previous release folder'
    Assert-Rejected { & $deployFail -GameDir $bin -UpgradeFrom $previous } 'injected commit failure'
    Assert-Fixture ([IO.File]::ReadAllText($chainCfg) -eq 'custom_third.dll') 'Lost chain during rollback'
    & $deploy -GameDir $bin -UpgradeFrom $previous
    Assert-Fixture ([IO.File]::ReadAllText($customPartner) -eq 'external') 'Lost chain partner during upgrade'
    Assert-Fixture ([IO.File]::ReadAllText($oldData) -eq 'preserve old data') 'Changed legacy user data'
    [IO.File]::Delete($oldData)
    [IO.Directory]::Delete([IO.Path]::GetDirectoryName($receipt), $false)
    & $deploy -GameDir $bin -Uninstall
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'external') 'Lost upgraded chain on uninstall'
    Remove-Item -LiteralPath $version

    # Upgrade the historical 9, 10 and 13 file layouts. New plugin names can be
    # occupied by an unrelated plugin even if the directory looks official.
    foreach ($count in 9,10,13) {
        $old = Join-Path $root "legacy-$count\dist"
        $legacy = $common + $retired
        if ($count -ge 10) { $legacy += 'V3ModFramework.dll' }
        if ($count -eq 13) { $legacy += $assets }
        foreach ($base in $old,$bin) {
            Write-Fixture (Join-Path $base 'version.dll') 'legacy entry'
            foreach ($file in $legacy) { Write-Fixture (Join-Path $base "V3Performance\$file") "legacy/$file" }
        }
        $oldDeploy = Join-Path $root "legacy-$count\deploy.ps1"
        Write-Fixture $oldDeploy $patched
        & $oldDeploy -GameDir $bin -Uninstall
        Assert-Fixture (!(Test-Path -LiteralPath $version) -and !(Test-Path -LiteralPath $core)) "Legacy $count uninstall failed"
        Copy-Item -LiteralPath (Join-Path $old 'version.dll') -Destination $bin
        Copy-Item -LiteralPath (Join-Path $old 'V3Performance') -Destination $bin -Recurse
        $custom = Join-Path $core 'plugins\v3_scheduler\preferences.ini'
        Write-Fixture $custom 'custom settings'
        Write-Fixture $manifest 'foreign manifest'
        Assert-Rejected { & $deploy -GameDir $bin -UpgradeFrom $old } 'Different installed build'
        Assert-Fixture ([IO.File]::ReadAllText($manifest) -eq 'foreign manifest') 'Replaced an unowned manifest'
        [IO.File]::Delete($manifest)
        $retiredDll = Join-Path $core 'V3Memory.dll'
        Write-Fixture $retiredDll 'changed'
        Assert-Rejected { & $deploy -GameDir $bin -UpgradeFrom $old } 'Different installed build'
        Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'legacy entry') 'Changed legacy entry before validation'
        Write-Fixture $retiredDll 'legacy/V3Memory.dll'
        Assert-Rejected { & $deployFail -GameDir $bin -UpgradeFrom $old } 'injected commit failure'
        foreach ($file in $legacy) {
            Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "legacy/$file") "Lost $file on rollback"
        }
        Assert-Fixture (!(Test-Path -LiteralPath $manifest)) 'Plugin left behind after rollback'
        & $deploy -GameDir $bin -UpgradeFrom $old
        foreach ($file in $retired) {
            Assert-Fixture (!(Test-Path -LiteralPath (Join-Path $core $file))) "Left obsolete $file"
        }
        foreach ($file in $official) {
            Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "dist/$file") "Missing $file"
        }
        & $deploy -GameDir $bin -Uninstall
        Assert-Fixture ([IO.File]::ReadAllText($custom) -eq 'custom settings') 'Removed user plugin settings'
        [IO.File]::Delete($custom)
        foreach ($dir in ("$core\plugins\v3_scheduler","$core\plugins",$core)) {
            [IO.Directory]::Delete($dir, $false)
        }
    }

    # Upgrade only files verified against a matching old release. Stage the entry last.
    foreach ($dist in 'dist','dist-plugin') {
        $plugin = $dist -eq 'dist-plugin'
        $entry = if ($plugin) { $loader } else { $version }
        $old = Join-Path $root "old-$dist"
        $oldEntry = if ($plugin) { 'plugins\V3PerformanceLoader.dll' } else { 'version.dll' }
        $originalEntry = if ($plugin) { 'plugin' } else { 'normal' }
        if ($plugin) { Write-Fixture $version 'external' }
        & $deploy -GameDir $bin -Plugin:$plugin
        Copy-Item -LiteralPath (Join-Path $root $dist) -Destination $old -Recurse
        Write-Fixture (Join-Path $root "$dist\$oldEntry") 'new entry'
        Write-Fixture (Join-Path $root "$dist\V3Performance\Play.exe") 'new play'
        $custom = Join-Path $core 'plugins\v3_unrelated\plugin.json'
        $ini = Join-Path $core 'framework.ini'
        $extra = Join-Path $core "$settings\gui\custom.gui"
        $gui = Join-Path $core $assets[0]
        Write-Fixture $custom 'third-party'
        Write-Fixture $ini 'user settings'
        Write-Fixture $extra 'player resource'
        Write-Fixture $gui 'player edit'
        Assert-Rejected { & $deploy -GameDir $bin -Plugin:$plugin -UpgradeFrom $old } 'Different installed build'
        Assert-Fixture ([IO.File]::ReadAllText($entry) -eq $originalEntry) 'Entry moved before asset verification'
        Assert-Fixture ([IO.File]::ReadAllText($gui) -eq 'player edit') 'Changed resource overwritten'
        Write-Fixture $gui "$dist/$($assets[0])"
        Assert-Rejected { & $deployFail -GameDir $bin -Plugin:$plugin -UpgradeFrom $old } 'injected commit failure'
        Assert-Fixture ([IO.File]::ReadAllText($entry) -eq $originalEntry) 'Upgrade entry not restored'
        foreach ($file in ($modules + $assets)) {
            Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "$dist/$file") "Rollback lost $file"
        }
        # The plugin layout must never claim a legacy DLL from a mixed package.
        $mixed = Join-Path $old 'V3Performance\V3Memory.dll'
        Write-Fixture $mixed 'unknown'
        Assert-Rejected { & $deploy -GameDir $bin -Plugin:$plugin -UpgradeFrom $old } 'Mixed or incomplete'
        [IO.File]::Delete($mixed)
        foreach ($file in $assets) { [IO.File]::Delete((Join-Path $old "V3Performance\$file")) }
        Assert-Rejected { & $deploy -GameDir $bin -Plugin:$plugin -UpgradeFrom $old } 'Mixed or incomplete'
        foreach ($file in $assets) { Write-Fixture (Join-Path $old "V3Performance\$file") "$dist/$file" }
        & $deploy -GameDir $bin -Plugin:$plugin -UpgradeFrom $old
        Assert-Fixture ([IO.File]::ReadAllText($entry) -eq 'new entry') 'Upgrade entry missing'
        Assert-Fixture ([IO.File]::ReadAllText($livePlay) -eq 'new play') 'Upgrade module missing'
        Assert-Fixture ([IO.File]::ReadAllText($gui) -eq "$dist/$($assets[0])") 'Upgrade resource missing'
        Write-Fixture $gui 'player edit'
        & $deploy -GameDir $bin -Plugin:$plugin -Uninstall
        Assert-Fixture ([IO.File]::ReadAllText($gui) -eq 'player edit') 'Uninstall removed modified content'
        Assert-Fixture ([IO.File]::ReadAllText($custom) -eq 'third-party') 'Uninstall removed third-party plugin'
        Assert-Fixture ([IO.File]::ReadAllText($ini) -eq 'user settings') 'Uninstall removed settings'
        Assert-Fixture ([IO.File]::ReadAllText($extra) -eq 'player resource') 'Uninstall removed unrelated content'
        Assert-Fixture (!(Test-Path -LiteralPath (Join-Path $core $assets[1]))) 'Managed resource remained'
        if ($plugin) { Assert-OtherFiles; [IO.File]::Delete($version) }
        Write-Fixture (Join-Path $root "$dist\$oldEntry") $originalEntry
        Write-Fixture (Join-Path $root "$dist\V3Performance\Play.exe") "$dist/Play.exe"
        foreach ($file in ($gui,$custom,$ini,$extra)) { [IO.File]::Delete($file) }
        foreach ($dir in ("$settings\gui",$settings,'content_packs','plugins\v3_unrelated','plugins')) {
            [IO.Directory]::Delete((Join-Path $core $dir), $false)
        }
        [IO.Directory]::Delete($core, $false)
    }

    # Legacy packages had a seventh file. Verify it before moving even the entry.
    foreach ($dist in 'dist','dist-plugin') {
        $plugin = $dist -eq 'dist-plugin'
        $entry = if ($plugin) { $loader } else { $version }
        if ($plugin) { Write-Fixture $version 'external' }
        & $deploy -GameDir $game -Plugin:$plugin
        Write-Fixture (Join-Path $root "$dist\V3Performance\MinHook-LICENSE.txt") "$dist/notice"
        Write-Fixture $notice 'changed'
        Assert-Rejected { & $deploy -GameDir $game -Plugin:$plugin -Uninstall } 'Different installed build'
        Assert-Fixture (Test-Path -LiteralPath $entry) 'Entry moved before legacy verification'
        Assert-Fixture ([IO.File]::ReadAllText($notice) -eq 'changed') 'Changed notice overwritten'
        foreach ($file in $modules) {
            Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "$dist/$file") "Changed $file"
        }
        Write-Fixture $notice "$dist/notice"
        & $deploy -GameDir $game -Plugin:$plugin -Uninstall
        Assert-Fixture (!(Test-Path -LiteralPath $entry) -and !(Test-Path -LiteralPath $core)) 'Legacy files left behind'
        if ($plugin) { Assert-OtherFiles }
    }

    # Transactional legacy migration (-Migrate -> scripts/v3_migrate.py) and missing-Python guard.
    Remove-Item -LiteralPath $version -Force -ErrorAction SilentlyContinue
    $legacyRoot = Join-Path $bin 'V3ModFramework'
    $legacyIni = Join-Path $legacyRoot 'framework.ini'
    $legacyPlugin = Join-Path $legacyRoot 'plugins\third_party\tp.dll'
    $freightIni = Join-Path $bin 'freight\freight.ini'
    Write-Fixture $version 'legacy-standalone-proxy'
    $legacyEntryHash = (Get-FileHash -LiteralPath $version -Algorithm SHA256).Hash.ToLowerInvariant()
    $receiptObj = @{
        schema_version = 1
        mode = 'standalone'
        installed_dll_name = 'version.dll'
        installed_dll_sha256 = $legacyEntryHash
    } | ConvertTo-Json -Depth 4
    Write-Fixture (Join-Path $legacyRoot 'install_receipt.json') $receiptObj
    Write-Fixture $legacyIni "[general]`nlog_level = debug`n"
    Write-Fixture $legacyPlugin 'third-party-native-bytes'
    Write-Fixture $freightIni "economy_beta = 0`n"

    # Without scripts/v3_migrate.py copied yet, -Migrate must fail cleanly without touching files.
    Assert-Rejected { & $deploy -GameDir $game -Migrate } 'Migration script not found'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'legacy-standalone-proxy') 'Missing script altered entry'

    $migScriptDest = Join-Path $root 'scripts\v3_migrate.py'
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($migScriptDest)) | Out-Null
    Copy-Item -LiteralPath (Join-Path $repoRoot 'scripts\v3_migrate.py') -Destination $migScriptDest -Force

    # Missing Python must fail cleanly without overwriting legacy installation.
    Assert-Rejected { & $deploy -GameDir $game -Migrate -PythonExe (Join-Path $root 'no_such_python.exe') } 'Python 3.11+'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'legacy-standalone-proxy') 'Missing Python altered entry'
    Assert-Fixture (Test-Path -LiteralPath (Join-Path $legacyRoot 'install_receipt.json')) 'Missing Python altered receipt'

    # Full -Migrate run with external backup root migrates user assets and protects binaries\freight\.
    $migBackup = Join-Path $root 'migrate-backups'
    [IO.Directory]::CreateDirectory($migBackup) | Out-Null
    & $deploy -GameDir $game -Migrate -BackupRoot $migBackup
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'Migrated entry mismatch'
    Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core 'framework.ini')) -eq "[general]`nlog_level = debug`n") 'Migrated framework.ini lost'
    Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core 'plugins\third_party\tp.dll')) -eq 'third-party-native-bytes') 'Migrated third-party plugin lost'
    Assert-Fixture ([IO.File]::ReadAllText($freightIni) -eq "economy_beta = 0`n") 'binaries/freight modified by migration'
    Assert-Fixture (!(Test-Path -LiteralPath $legacyRoot)) 'Verified legacy V3ModFramework root remained after clean migration'

    # -Migrate -UpgradeFrom must reject invalid/missing paths and synthesize previous-sums
    # from a local build.ps1 dist layout (no SHA256SUMS.txt) for in-place upgrade migration.
    Remove-Item -LiteralPath $version -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $core -Recurse -Force -ErrorAction SilentlyContinue
    $oldMigDist = Join-Path $root 'old-dist-10'
    $oldMigFiles = @(
        'version.dll',
        'V3Performance\V3TaskQueue.dll',
        'V3Performance\Play.exe',
        "V3Performance\$steamCmd",
        'V3Performance\Setup_Steam_Launch.cmd',
        'V3Performance\setup_steam_launch.ps1',
        'V3Performance\V3Performance.dll',
        'V3Performance\V3Memory.dll',
        'V3Performance\V3Scheduler.dll',
        'V3Performance\V3ModFramework.dll'
    )
    foreach ($rel in $oldMigFiles) {
        Write-Fixture (Join-Path $oldMigDist $rel) "old10/$rel"
        Write-Fixture (Join-Path $bin $rel) "old10/$rel"
    }
    Write-Fixture (Join-Path $core 'framework.ini') "[general]`nlog_level = warn`n"

    try {
        & $deploy -GameDir $game -Migrate -UpgradeFrom (Join-Path $root 'missing-upgrade-dir') -BackupRoot $migBackup | Out-Null
        throw 'Deployment should have failed: missing -UpgradeFrom'
    } catch {
        if ($_.Exception.Message -notmatch 'Cannot find path|找不到路径') { throw }
    }
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'old10/version.dll') 'Missing -UpgradeFrom altered entry'
    Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core 'V3Performance.dll')) -eq 'old10/V3Performance\V3Performance.dll') 'Missing -UpgradeFrom altered core'

    Assert-Rejected { & $deploy -GameDir $game -Migrate -UpgradeFrom $version -BackupRoot $migBackup } 'Expected a regular directory'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'old10/version.dll') 'File -UpgradeFrom altered entry'

    Assert-Rejected { & $deploy -GameDir $game -Migrate -UpgradeFrom $bin -BackupRoot $migBackup } 'Expected the previous release folder'
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'old10/version.dll') 'Live-bin -UpgradeFrom altered entry'

    & $deploy -GameDir $game -Migrate -UpgradeFrom $oldMigDist -BackupRoot $migBackup
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'In-place -Migrate -UpgradeFrom entry mismatch'
    Assert-Fixture (!(Test-Path -LiteralPath (Join-Path $core 'V3Performance.dll'))) 'Retired V3Performance.dll remained after -Migrate -UpgradeFrom'
    Assert-Fixture (!(Test-Path -LiteralPath (Join-Path $core 'V3Memory.dll'))) 'Retired V3Memory.dll remained after -Migrate -UpgradeFrom'
    Assert-Fixture (!(Test-Path -LiteralPath (Join-Path $core 'V3Scheduler.dll'))) 'Retired V3Scheduler.dll remained after -Migrate -UpgradeFrom'
    Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core 'plugins\v3_scheduler\v3_scheduler.dll')) -eq 'dist/plugins\v3_scheduler\v3_scheduler.dll') 'New bundled plugin missing after -Migrate -UpgradeFrom'
    Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core 'framework.ini')) -eq "[general]`nlog_level = warn`n") 'User framework.ini lost during -Migrate -UpgradeFrom'
    Assert-Fixture ([IO.File]::ReadAllText($freightIni) -eq "economy_beta = 0`n") 'binaries/freight modified during -Migrate -UpgradeFrom'

    Write-Output 'PASS standard, chain, plugin and migration install, verification, conflict checks, rollback and uninstall'
} finally {
    if (Test-Path -LiteralPath $root) {
        $resolved = (Resolve-Path -LiteralPath $root).ProviderPath
        if ((Split-Path -Parent $resolved) -ne $localRoot -or $resolved -ne $root) { throw 'Unexpected test path' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
