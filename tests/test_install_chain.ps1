#requires -Version 5.1
# Only data fixtures are installed. No executable or DLL is launched.
param([switch]$WithJunction)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$local = [IO.Directory]::CreateDirectory((Join-Path $repoRoot '.local')).FullName
$root = Join-Path $local ('chain-test-' + [guid]::NewGuid().ToString('N'))
$installer = Join-Path $root 'install_chain.ps1'
$package = Join-Path $root 'dist-chain'
$manifest = Join-Path $package 'chain.sha256'
$game = Join-Path $root ('Victoria 3 [test] ' + [char]0x6e38)
$bin = Join-Path $game 'binaries'
$exe = Join-Path $bin 'victoria3.exe'
$core = Join-Path $bin 'V3Performance'
$marker = Join-Path $core '.chain-install'
$log = Join-Path $core 'v3perf_error.log'
$version = Join-Path $bin 'version.dll'
$saved = Join-Path $bin 'version_orig.dll'
$files = 'version.dll', 'V3Performance/V3Performance.dll', 'V3Performance/Play.exe',
    'V3Performance/V3Scheduler.dll', 'V3Performance/V3TaskQueue.dll', 'V3Performance/V3Memory.dll'
$install = { & $installer -GameDir $game }
$uninstall = { & $installer -GameDir $bin -Uninstall }

function Write-Fixture([string]$Path, [string]$Text) {
    $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Path))
    [IO.File]::WriteAllText($Path, $Text)
}
# A metadata-only PE fixture. One export points to an inert forwarder string.
# There are no code bytes or executable sections.
function Write-VersionFixture([string]$Path, [string]$Export = 'VerLanguageNameW',
                              [int]$Machine = 0x8664, [int]$Target = 0x1080) {
    $bytes = [byte[]]::new(1024)
    function Put-Field([int]$Offset, [int]$Value) {
        [BitConverter]::GetBytes($Value).CopyTo($bytes, $Offset)
    }
    Put-Field 0 0x5a4d
    Put-Field 60 64
    Put-Field 64 0x4550
    Put-Field 68 (0x10000 + $Machine)
    Put-Field 84 0x200000f0
    Put-Field 88 0x20b
    Put-Field 196 16
    Put-Field 200 0x1000
    Put-Field 204 0x100
    Put-Field 340 0x1000
    Put-Field 344 512
    Put-Field 348 512
    Put-Field 532 1
    Put-Field 536 1
    Put-Field 540 0x1040
    Put-Field 544 0x1044
    Put-Field 548 0x1048
    Put-Field 576 $Target
    Put-Field 580 0x1050
    [Text.Encoding]::ASCII.GetBytes($Export).CopyTo($bytes, 592)
    [Text.Encoding]::ASCII.GetBytes('fixture.Inert').CopyTo($bytes, 640)
    [IO.File]::WriteAllBytes($Path, $bytes)
}
function Get-FixtureHash([string]$Path) { return (Get-FileHash -LiteralPath $Path).Hash.ToLowerInvariant() }
function Assert-Fixture([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}
function Assert-Rejected([scriptblock]$Action, [string]$ErrorText) {
    try { & $Action | Out-Null } catch {
        if ($_.Exception.Message -notlike "*$ErrorText*") { throw }
        return
    }
    throw "Expected rejection: $ErrorText"
}
function Assert-NoStage {
    Assert-Fixture (!(Get-ChildItem -LiteralPath $bin -Force -Filter '.v3-chain-*')) 'Incomplete cleanup'
}
function Assert-Original {
    Assert-Fixture ((Get-FixtureHash $version) -eq $originalHash) 'Wrong original'
    Assert-Fixture (!(Test-Path -LiteralPath $saved)) 'Stale backup'
    Assert-Fixture (!(Test-Path -LiteralPath $marker)) 'Stale receipt'
    Assert-NoStage
}
function Assert-Installed {
    Assert-Fixture ((Get-FixtureHash $saved) -eq $originalHash) 'Original changed'
    $stamp = 'V3Performance-Chain-v2 ' + (Get-FixtureHash $manifest).ToUpperInvariant() + ' ' +
             $originalHash.ToUpperInvariant() + ' ' + (Get-FixtureHash $version).ToUpperInvariant()
    Assert-Fixture ((Read-ChainReceipt $marker) -ceq $stamp) 'Receipt mismatch'
    foreach ($name in $files) {
        Assert-Fixture ((Get-FixtureHash (Join-Path $bin $name)) -eq (Get-FixtureHash (Join-Path $package $name))) "Changed $name"
    }
    Assert-NoStage
}
function Assert-LockedRollback([string]$Path, [scriptblock]$Action) {
    $handle = [IO.File]::Open($Path, 'Open', 'Read', 'Read')
    try {
        $rejected = $false
        try { & $Action | Out-Null } catch { $rejected = $true }
        Assert-Fixture $rejected 'Locked file was moved'
    } finally { $handle.Dispose() }
}

try {
    $null = [IO.Directory]::CreateDirectory($root)
    $binding = Join-Path $root 'chain_binding.ps1'
    [IO.File]::Copy((Join-Path $repoRoot 'chain_binding.ps1'), $binding)
    . $binding
    Write-Fixture $exe 'game fixture'
    Write-VersionFixture $version
    $originalHash = Get-FixtureHash $version
    $standard = Join-Path $package 'standard.sha256'
    $lines = foreach ($file in $files) {
        $path = Join-Path $package $file
        if ($file -eq 'version.dll') {
            Write-Fixture $path ('\\?\GLOBALROOT\SystemRoot\System32\version.dll' + [char]0)
        } else { Write-Fixture $path $file }
        (Get-FixtureHash $path) + '  ' + $file
    }
    $normal = ($lines -join "`n") + "`n"
    Write-Fixture $manifest $normal
    $real = [IO.File]::ReadAllText((Join-Path $repoRoot 'install_chain.ps1'))
    $expected = 'e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25'
    Write-Fixture $installer $real
    Assert-Rejected $install 'Unsupported Victoria'
    Write-Fixture $installer ($real.Replace($expected, (Get-FixtureHash $exe)))
    Write-Fixture $standard $originalHash
    Assert-Rejected $install 'standard proxy'
    Write-Fixture $standard (Get-FixtureHash $exe)
    foreach ($invalid in @($normal.Replace('version.dll', '../outside.dll'),
            ($normal + $originalHash + '  version_orig.dll'), ($lines[0] + "`n"), ($normal + $lines[0]))) {
        Write-Fixture $manifest $invalid
        Assert-Rejected $install 'chain.sha256'
    }
    Write-Fixture $manifest $normal
    $entry = Join-Path $package 'version.dll'
    [IO.File]::Copy($entry, $version, $true)
    Assert-Rejected $install 'chain to this package'
    Write-VersionFixture $version
    $oldEntry = [IO.File]::ReadAllBytes($entry)
    $oldHash = Get-FixtureHash $entry
    Write-Fixture $entry 'wrong binding'
    Write-Fixture $manifest ($normal.Replace($oldHash, (Get-FixtureHash $entry)))
    Assert-Rejected $install 'portable system binding'
    Assert-Original
    [IO.File]::WriteAllBytes($entry, $oldEntry)
    Write-Fixture $manifest $normal
    $packagedOriginal = Join-Path $package 'version_orig.dll'
    Write-Fixture $packagedOriginal 'never ship'
    Assert-Rejected $install 'Unexpected third-party'
    [IO.File]::Delete($packagedOriginal)
    Write-Fixture $version 'not a library'
    Assert-Rejected $install 'regular x64'
    Write-VersionFixture $version -Export 'UnrelatedName'
    Assert-Rejected $install 'supported Windows version export'
    Write-VersionFixture $version -Machine 0x14c
    Assert-Rejected $install 'supported Windows version export'
    Write-VersionFixture $version -Target 0
    Assert-Rejected $install 'supported Windows version export'
    Write-VersionFixture $version -Target 0x6000
    Assert-Rejected $install 'supported Windows version export'
    Write-VersionFixture $version
    $payload = Join-Path $package 'V3Performance/Play.exe'
    Write-Fixture $payload 'changed'
    Assert-Rejected $install 'SHA-256 mismatch'
    Write-Fixture $payload 'V3Performance/Play.exe'
    foreach ($name in 'dxgi.dll', 'winhttp.dll', 'DLLs.config.json', 'Koaloader.config.json',
                        'version_orig.dll', 'V3Performance.addon64') {
        $other = Join-Path $bin $name
        Write-Fixture $other 'occupied'
        Assert-Rejected $install 'Conflicting entry'
        Assert-Fixture ([IO.File]::ReadAllText($other) -eq 'occupied') 'Existing file changed'
        [IO.File]::Delete($other)
    }
    $plugin = Join-Path $bin 'plugins/V3PerformanceLoader.dll'
    Write-Fixture $plugin 'old plugin'
    Assert-Rejected $install 'ordinary plugin'
    [IO.File]::Delete($plugin)
    $unrelated = Join-Path $bin 'plugins/Other.dll'
    Write-Fixture $unrelated 'unrelated'
    if ($WithJunction) {
        $linkTarget = [IO.Directory]::CreateDirectory((Join-Path $root 'other')).FullName
        $null = New-Item -ItemType Junction -Path $core -Target $linkTarget
        try { Assert-Rejected $install 'Directory link' }
        finally { [IO.Directory]::Delete($core, $false) }
    }
    Assert-Original
    & {
        function Read-Host([string]$Prompt) {
            if ($Prompt.StartsWith('Enter ')) { return '"' + $game + '"' }
            return 'NO'
        }
        Assert-Rejected { & $installer } 'cancelled'
    }
    Assert-Original
    Assert-LockedRollback $version $install
    Assert-Original
    Assert-Fixture (!(Test-Path -LiteralPath $core)) 'Partial core after failed install'
    $previous = Join-Path $core '.reshade-install'
    Write-Fixture $previous 'foreign'
    Assert-Rejected $install 'occupied'
    Assert-Fixture ([IO.File]::ReadAllText($previous) -eq 'foreign') 'Foreign receipt changed'
    [IO.File]::Delete($previous)
    [IO.Directory]::Delete($core, $false)
    [IO.File]::SetAttributes($payload, [IO.FileAttributes]::ReadOnly)
    try { & $install }
    finally { [IO.File]::SetAttributes($payload, [IO.FileAttributes]::Normal) }
    Assert-Installed
    Assert-Rejected $install 'chain to this package'
    Write-Fixture $log 'keep'
    $old = [IO.File]::ReadAllBytes($marker)
    $stamp = Read-ChainReceipt $marker
    Write-Fixture $marker 'other owner'
    Assert-Rejected $uninstall 'Invalid chain receipt'
    [IO.File]::Delete($marker)
    Write-ChainReceipt $marker ($stamp.Replace((Get-FixtureHash $manifest).ToUpperInvariant(), ('A' * 64)))
    Assert-Rejected $uninstall 'original matching'
    [IO.File]::WriteAllBytes($marker, $old)
    Write-VersionFixture $saved -Export 'GetFileVersionInfoA'
    Assert-Rejected $uninstall 'SHA-256 mismatch'
    Write-VersionFixture $saved
    $play = Join-Path $core 'Play.exe'
    Write-Fixture $play 'changed'
    Assert-Rejected $uninstall 'SHA-256 mismatch'
    Write-Fixture $play 'V3Performance/Play.exe'
    [IO.File]::SetAttributes($play, [IO.FileAttributes]::ReadOnly)
    try { Assert-Rejected $uninstall 'read-only package file' }
    finally { [IO.File]::SetAttributes($play, [IO.FileAttributes]::Normal) }
    Assert-Installed
    Assert-LockedRollback $saved $uninstall
    Assert-Installed
    Assert-LockedRollback $marker $uninstall
    Assert-Installed
    & $uninstall
    Assert-Original
    $firstHash = $originalHash
    Write-VersionFixture $version -Export 'GetFileVersionInfoSizeExA'
    $originalHash = Get-FixtureHash $version
    Assert-Fixture ($firstHash -ne $originalHash) 'Expected distinct original files'
    & $install
    Assert-Installed
    Assert-Fixture ([IO.File]::ReadAllText($manifest) -ceq $normal) 'Package manifest changed'
    Write-Fixture $exe 'Steam updated the game'
    & $uninstall
    Assert-Original
    Assert-Fixture ([IO.File]::ReadAllText($log) -eq 'keep') 'Log was erased'
    Assert-Fixture ([IO.File]::ReadAllText($unrelated) -eq 'unrelated') 'Unrelated file was erased'
    Write-Output 'PASS chain install, file checks, conflict refusal, rollback, restore and upgrade'
} finally {
    $actual = [IO.Path]::GetFullPath($root)
    if ([IO.Path]::GetDirectoryName($actual) -eq $local -and
        [IO.Path]::GetFileName($actual) -match '^chain-test-[a-f0-9]{32}$' -and
        (Test-Path -LiteralPath $actual)) {
        Remove-Item -LiteralPath $actual -Recurse -Force
    }
}
