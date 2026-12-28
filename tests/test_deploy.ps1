# Offline deployment tests. All game files and release artifacts are inert fixtures.
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$localRoot = [IO.Directory]::CreateDirectory((Join-Path $repoRoot '.local')).FullName
$root = Join-Path $localRoot ('deploy-test-' + [guid]::NewGuid().ToString('N'))
$game = Join-Path $root 'Victoria 3'
$bin = Join-Path $game 'binaries'
$exe = Join-Path $bin 'victoria3.exe'
$version = Join-Path $bin 'version.dll'
$loader = Join-Path $bin 'plugins\V3PerformanceLoader.dll'
$other = Join-Path $bin 'plugins\Other.dll'
$core = Join-Path $bin 'V3Performance'
$deploy = Join-Path $root 'deploy.ps1'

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
    Write-Fixture $deploy ($source.Replace($expected, (Get-FileHash -LiteralPath $exe).Hash))
    $modules = 'Play.exe','V3Performance.dll','V3Memory.dll','V3TaskQueue.dll','V3Scheduler.dll'
    $notice = Join-Path $core 'MinHook-LICENSE.txt'
    foreach ($dist in 'dist','dist-plugin') {
        foreach ($file in $modules) { Write-Fixture (Join-Path $root "$dist\V3Performance\$file") "$dist/$file" }
    }
    Write-Fixture (Join-Path $root 'dist\version.dll') 'normal'
    Write-Fixture (Join-Path $root 'dist-plugin\plugins\V3PerformanceLoader.dll') 'plugin'

    foreach ($conflict in (Join-Path $bin 'version_orig.dll'), (Join-Path $core '.chain-install')) {
        Write-Fixture $conflict 'chain'
        Assert-Rejected { & $deploy -GameDir $game -Plugin } 'Existing version chain'
        Assert-Rejected { & $deploy -GameDir $game -Uninstall } 'Existing version chain'
        [IO.File]::Delete($conflict)
    }
    [IO.Directory]::Delete($core, $false)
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

    & $deploy -GameDir $game -Plugin
    Assert-Fixture ([IO.File]::ReadAllText($loader) -eq 'plugin') 'Wrong plugin entry'
    Assert-Fixture (@(Get-ChildItem -LiteralPath $core).Count -eq $modules.Count) 'Unexpected plugin files'
    foreach ($file in $modules) {
        Assert-Fixture ([IO.File]::ReadAllText((Join-Path $core $file)) -eq "dist-plugin/$file") "Wrong $file"
    }
    Write-Fixture $other 'unrelated'
    Assert-Rejected { & $deploy -GameDir $bin -Uninstall } 'Plugin loader already present'
    $livePlay = Join-Path $core 'Play.exe'
    Write-Fixture $livePlay 'changed'
    Assert-Rejected { & $deploy -GameDir $bin -Plugin -Uninstall } 'Different installed build'
    Assert-Fixture ((Test-Path -LiteralPath $loader) -and @(Get-ChildItem -LiteralPath $core).Count -eq $modules.Count) 'Partial uninstall'
    Write-Fixture $livePlay 'dist-plugin/Play.exe'
    # Allow hash verification but block the last move to exercise rollback on Windows.
    $locked = [IO.File]::Open($livePlay, 'Open', 'Read', 'Read')
    try {
        $rejected = $false
        try { & $deploy -GameDir $bin -Plugin -Uninstall } catch { $rejected = $true }
        Assert-Fixture $rejected 'Uninstalled a locked file'
    } finally { $locked.Dispose() }
    Assert-Fixture ((Test-Path -LiteralPath $loader) -and @(Get-ChildItem -LiteralPath $core).Count -eq $modules.Count) 'Rollback failed'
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

    & $deploy -GameDir $game
    Assert-Fixture ([IO.File]::ReadAllText($version) -eq 'normal') 'Wrong standard entry'
    Assert-Fixture ([IO.File]::ReadAllText($livePlay) -eq 'dist/Play.exe') 'Wrong standard module'
    Assert-Fixture (@(Get-ChildItem -LiteralPath $core).Count -eq $modules.Count) 'Unexpected standard files'
    & $deploy -GameDir $bin -Uninstall
    Assert-Fixture (!(Test-Path -LiteralPath $version) -and !(Test-Path -LiteralPath $core)) 'Standard files left behind'
    Assert-Fixture ([IO.File]::ReadAllText($other) -eq 'unrelated') 'Unrelated plugin removed'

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
    Write-Output 'PASS standard and plugin install, verification, conflict checks and uninstall'
} finally {
    if (Test-Path -LiteralPath $root) {
        $resolved = (Resolve-Path -LiteralPath $root).ProviderPath
        if ((Split-Path -Parent $resolved) -ne $localRoot -or $resolved -ne $root) { throw 'Unexpected test path' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
