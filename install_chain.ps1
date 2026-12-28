#requires -Version 5.1
# Only an explicit installation authorizes the existing game-local version.dll.
param([string]$GameDir, [switch]$Uninstall)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'chain_binding.ps1')
$gameHash = 'e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25'
$files = @('V3Performance/Play.exe', 'V3Performance/V3Performance.dll',
    'V3Performance/V3Scheduler.dll', 'V3Performance/V3TaskQueue.dll',
    'V3Performance/V3Memory.dll', 'version.dll')
$original = 'version_orig.dll'
$receipt = 'V3Performance/.chain-install'

function Assert-GameClosed {
    if (Get-Process -Name victoria3 -ErrorAction SilentlyContinue) { throw 'Close Victoria 3 first.' }
}
function Get-PlainDirectory([string]$Path) {
    $dir = Get-Item -LiteralPath $Path -Force
    if ($dir -isnot [IO.DirectoryInfo]) { throw "Expected a directory: $Path" }
    for ($item = $dir; $item; $item = $item.Parent) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Directory link: $item" }
    }
    return $dir.FullName
}
function Get-PlainHash([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item -isnot [IO.FileInfo] -or !$item.Length -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a non-empty regular file: $Path"
    }
    return (Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
}
function Assert-Hash([string]$Path, [string]$Digest) {
    if ((Get-PlainHash $Path) -ne $Digest) { throw "SHA-256 mismatch: $Path" }
}

# Inspect only bytes from the existing version.dll. Do not load or execute it.
function Get-VersionComponentHash([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item -isnot [IO.FileInfo] -or $item.Length -lt 512 -or $item.Length -gt 512MB -or
        $item.LinkType -eq 'HardLink' -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Expected a regular x64 version.dll without links.'
    }
    $data = [IO.File]::ReadAllBytes($Path)
    $invalid = 'Expected an x64 DLL with a supported Windows version export.'
    if ([BitConverter]::ToUInt16($data, 0) -ne 0x5a4d) { throw $invalid }
    $pe = [BitConverter]::ToInt32($data, 60)
    if ($pe -lt 64 -or $pe + 144 -gt $data.Length -or
        [BitConverter]::ToUInt32($data, $pe) -ne 0x4550 -or
        [BitConverter]::ToUInt16($data, $pe+4) -ne 0x8664 -or
        !([BitConverter]::ToUInt16($data, $pe+22) -band 0x2000) -or
        [BitConverter]::ToUInt16($data, $pe+24) -ne 0x20b -or
        ![BitConverter]::ToUInt32($data, $pe+132)) { throw $invalid }
    $count = [BitConverter]::ToUInt16($data, $pe+6)
    $optional = [BitConverter]::ToUInt16($data, $pe+20)
    $sections = $pe + 24 + $optional
    if (!$count -or $count -gt 96 -or $optional -lt 120 -or $sections + 40*$count -gt $data.Length) {
        throw $invalid
    }

    # Convert an image address into a bounded file offset. Never follow raw pointers.
    function Get-SectionOffset([long]$Address, [long]$Bytes) {
        for ($i = 0; $i -lt $count; $i++) {
            $s = $sections + 40*$i
            $delta = $Address - [BitConverter]::ToUInt32($data, $s+12)
            $length = [BitConverter]::ToUInt32($data, $s+16)
            $raw = [BitConverter]::ToUInt32($data, $s+20)
            if ($delta -ge 0 -and $delta + $Bytes -le $length -and
                $raw + $delta + $Bytes -le $data.Length) { return [int]($raw + $delta) }
        }
        throw $invalid
    }

    $table = [BitConverter]::ToUInt32($data, $pe+136)
    if (!$table -or [BitConverter]::ToUInt32($data, $pe+140) -lt 40) { throw $invalid }
    $exports = Get-SectionOffset $table 40
    $functions = [BitConverter]::ToUInt32($data, $exports+20)
    $named = [BitConverter]::ToUInt32($data, $exports+24)
    if (!$named -or !$functions -or $named -gt 65536 -or $functions -gt 65536) { throw $invalid }
    $addresses = Get-SectionOffset ([BitConverter]::ToUInt32($data, $exports+28)) (4*$functions)
    $names = Get-SectionOffset ([BitConverter]::ToUInt32($data, $exports+32)) (4*$named)
    $ordinals = Get-SectionOffset ([BitConverter]::ToUInt32($data, $exports+36)) (2*$named)
    $supported = '^(GetFileVersionInfo(ByHandle|(Size)?(Ex)?[AW])|Ver(FindFile|InstallFile|LanguageName|QueryValue)[AW])\z'
    for ($j = 0; $j -lt $named; $j++) {
        $offset = Get-SectionOffset ([BitConverter]::ToUInt32($data, $names+4*$j)) 1
        $end = [Array]::IndexOf($data, [byte]0, $offset, [Math]::Min(32, $data.Length-$offset))
        if ($end -le $offset -or [Text.Encoding]::ASCII.GetString($data, $offset, $end-$offset) -cnotmatch $supported) {
            continue
        }
        $index = [BitConverter]::ToUInt16($data, $ordinals+2*$j)
        if ($index -ge $functions) { throw $invalid }
        $target = [BitConverter]::ToUInt32($data, $addresses+4*$index)
        if (!$target) { continue }
        $null = Get-SectionOffset $target 1
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($sha.ComputeHash($data)).Replace('-', '') }
        finally { $sha.Dispose() }
    }
    throw $invalid
}

Assert-GameClosed
$interactive = !$PSBoundParameters.ContainsKey('GameDir')
if ($interactive) {
    $GameDir = (Read-Host 'Enter the Victoria 3 game folder or binaries folder').Trim().Trim('"')
}
if ([string]::IsNullOrWhiteSpace($GameDir)) { throw 'No game directory selected.' }
$bin = Get-PlainDirectory $GameDir
if (Test-Path -LiteralPath (Join-Path $bin 'binaries')) {
    $bin = Get-PlainDirectory (Join-Path $bin 'binaries')
}
$exe = Join-Path $bin 'victoria3.exe'
$version = Join-Path $bin 'version.dll'
$saved = Join-Path $bin $original
$core = Join-Path $bin 'V3Performance'
$marker = Join-Path $bin $receipt
$package = Get-PlainDirectory (Join-Path $PSScriptRoot 'dist-chain')
$manifest = Join-Path $package 'chain.sha256'
$manifestHash = Get-PlainHash $manifest
$expected = @{}
foreach ($line in [IO.File]::ReadAllLines($manifest)) {
    if ($line -cnotmatch '^([a-f0-9]{64})  (.+)$' -or $Matches[2] -cnotin $files -or
        $expected.ContainsKey($Matches[2])) { throw 'Invalid chain.sha256.' }
    $expected[$Matches[2]] = $Matches[1]
}
if ($expected.Count -ne $files.Count) { throw 'Incomplete chain.sha256.' }
$entryHash = $expected['version.dll'].ToUpperInvariant()

if ($Uninstall) {
    # A Steam game update must not prevent a verified restore.
    $null = Get-PlainDirectory $core
    $expected[$receipt] = Get-PlainHash $marker
    $stamp = Read-ChainReceipt $marker
    if ($stamp -cnotmatch '\AV3Performance-Chain-v2 ([0-9A-F]{64}) ([0-9A-F]{64}) ([0-9A-F]{64})\z' -or
        $Matches[1] -cne $manifestHash -or $Matches[3] -cne $entryHash) {
        throw 'Use the original matching chain package.'
    }
    $expected[$original] = $Matches[2]
    $source = $bin
    foreach ($name in ($files + $receipt)) {
        if ([IO.File]::GetAttributes((Join-Path $bin $name)) -band [IO.FileAttributes]::ReadOnly) {
            throw "Cannot remove a read-only package file: $name"
        }
    }
    Assert-Hash $saved $expected[$original]
} else {
    if ((Get-PlainHash $exe) -ne $gameHash) { throw 'Unsupported Victoria 3 build. Requires Steam 1.15.3.' }
    $null = Get-PlainDirectory (Join-Path $package 'V3Performance')
    $standard = Join-Path $package 'standard.sha256'
    $null = Get-PlainHash $standard
    $proxy = [IO.File]::ReadAllText($standard).Trim()
    $originalHash = Get-PlainHash $version
    if ($originalHash -eq $entryHash) { throw 'Refusing to chain to this package.' }
    if ($proxy -cnotmatch '^[a-f0-9]{64}$' -or $originalHash -eq $proxy -or $entryHash -eq $proxy) {
        throw 'Invalid standard digest or attempt to use the standard proxy.'
    }
    if (Test-Path -LiteralPath (Join-Path $package $original)) { throw 'Unexpected third-party file in package.' }
    $blocked = @($original, 'dxgi.dll', 'winhttp.dll', 'DLLs.config.json', 'Koaloader.config.json',
        'Koaloader.dll', 'ReShade32.dll', 'ReShade64.dll', 'd3d9.dll', 'd3d10.dll', 'd3d11.dll',
        'd3d12.dll', 'opengl32.dll')
    $keepCore = $false
    foreach ($item in Get-ChildItem -LiteralPath $bin -Force) {
        if ($item.Name -in $blocked -or $item.Name -match '\.addon(32|64)?$|^\.v3-chain-') {
            throw "Conflicting entry: $($item.Name)"
        }
        if ($item.Name -eq 'plugins') {
            $plugins = Get-PlainDirectory $item.FullName
            if (Test-Path -LiteralPath (Join-Path $plugins 'V3PerformanceLoader.dll')) {
                throw 'Uninstall the ordinary plugin first.'
            }
        }
        if ($item.Name -eq 'V3Performance') {
            $null = Get-PlainDirectory $core
            $keepCore = $true
            foreach ($left in Get-ChildItem -LiteralPath $core -Force) {
                if ($left.Name -notin @('v3perf_error.log', 'v3perf_error.prev.log') -or $left.PSIsContainer -or
                        ($left.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                    throw 'V3Performance is occupied. Use the original uninstaller first.'
                }
            }
        }
    }
    $source = $package
}
Assert-Hash $manifest $manifestHash
foreach ($name in $files) { Assert-Hash (Join-Path $source $name) $expected[$name] }

if (!$Uninstall) {
    Assert-SystemVersionBinding $package
    if ((Get-VersionComponentHash $version) -cne $originalHash) { throw 'Original file changed. No files moved.' }
    Write-Host "Existing version component: $version"
    Write-Host "SHA-256: $originalHash"
    if ($interactive -and (Read-Host 'Type YES only if you trust this component and want to install') -cne 'YES') {
        throw 'Installation cancelled. No files moved.'
    }
    $expected[$original] = $originalHash
    $stamp = "V3Performance-Chain-v2 $manifestHash $originalHash $entryHash"
}

# Move only within the game volume. The original never enters disposable staging.
$stage = Join-Path $bin ('.v3-chain-' + [guid]::NewGuid().ToString('N'))
$undo = [Collections.Stack]::new()
$created = $false
$keepStage = $false
function Move-VerifiedFile([string]$From, [string]$To, [string]$Digest) {
    [IO.File]::Move($From, $To)
    $undo.Push(@($From, $To))
    Assert-Hash $To $Digest
}
$managed = @($receipt) + $files
$null = New-Item -ItemType Directory -Path $stage
try {
    if (!$Uninstall) {
        foreach ($name in $files) {
            $temp = Join-Path $stage ([IO.Path]::GetFileName($name))
            [IO.File]::Copy((Join-Path $source $name), $temp, $false)
            [IO.File]::SetAttributes($temp, [IO.FileAttributes]::Normal)
            Assert-Hash $temp $expected[$name]
        }
        $stagedReceipt = Join-Path $stage '.chain-install'
        Write-ChainReceipt $stagedReceipt $stamp
        if ((Read-ChainReceipt $stagedReceipt) -cne $stamp) { throw 'Cannot verify installation receipt.' }
        $expected[$receipt] = Get-PlainHash (Join-Path $stage '.chain-install')
    } else {
        [array]::Reverse($managed)
    }
    Assert-GameClosed
    if (!$Uninstall -and !$keepCore) {
        $null = New-Item -ItemType Directory -Path $core
        $created = $true
    }
    foreach ($name in $managed) {
        $live = Join-Path $bin $name
        $temp = Join-Path $stage ([IO.Path]::GetFileName($name))
        if ($Uninstall) {
            Move-VerifiedFile $live $temp $expected[$name]
            if ($name -eq 'version.dll') { Move-VerifiedFile $saved $version $expected[$original] }
        } else {
            if ($name -eq 'version.dll') { Move-VerifiedFile $version $saved $expected[$original] }
            Move-VerifiedFile $temp $live $expected[$name]
        }
    }
} catch {
    $keepStage = $true
    while ($undo.Count) {
        $move = $undo.Pop()
        [IO.File]::Move($move[1], $move[0])
    }
    if ($created) { [IO.Directory]::Delete($core, $false) }
    $keepStage = $false
    throw
} finally {
    if ($keepStage) { Write-Warning "Rollback incomplete. Recovery files: $stage" }
    else {
        foreach ($name in $managed) { [IO.File]::Delete((Join-Path $stage ([IO.Path]::GetFileName($name)))) }
        [IO.Directory]::Delete($stage, $false)
    }
}
if ($Uninstall) {
    if (!(Get-ChildItem -LiteralPath $core -Force)) { [IO.Directory]::Delete($core, $false) }
    Write-Output 'Uninstalled. The original version.dll is back in place.'
} else {
    Write-Output 'Installed. Keep this exact package for uninstall and use V3Performance\Play.exe.'
}
