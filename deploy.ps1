param(
    [switch]$Uninstall,
    [string]$GameDir = $env:V3_GAME_DIR,
    [switch]$Plugin,
    [string]$ChainName
)
$ErrorActionPreference = 'Stop'
if ($Plugin -and $ChainName) {
    throw 'Cannot combine -Plugin with -ChainName.'
}
if (-not $GameDir) {
    $GameDir = 'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries'
}
$bin = $GameDir
if (Test-Path -LiteralPath (Join-Path $bin 'binaries\victoria3.exe')) {
    $bin = Join-Path $bin 'binaries'
}
if (-not (Test-Path -LiteralPath (Join-Path $bin 'victoria3.exe'))) {
    throw "victoria3.exe not found in '$bin'. Pass -GameDir <path-to-Victoria3-or-binaries> or set V3_GAME_DIR."
}
$bin = (Get-Item -LiteralPath $bin).FullName
$release = Join-Path $PSScriptRoot 'dist'
$bootstrap = 'version.dll'
$loader = 'plugins\V3PerformanceLoader.dll'
$plugins = Join-Path $bin 'plugins'
$version = Join-Path $bin 'version.dll'
$core = Join-Path $bin 'V3Performance'
$chainConfigRel = 'V3Performance\chain_dll.txt'
$chainConfigPath = Join-Path $bin $chainConfigRel
$reservedChainNames = @(
    'version.dll',
    'V3Performance.dll',
    'V3Scheduler.dll',
    'V3TaskQueue.dll',
    'V3Memory.dll',
    'V3ModFramework.dll',
    'V3PerformanceLoader.dll',
    'steam_api64.dll'
)

function Test-SafeChainName([string]$Name) {
    if ([string]::IsNullOrEmpty($Name) -or $Name.Trim() -ne $Name -or $Name.Length -gt 128) {
        throw "Invalid -ChainName '$Name': expected a single .dll filename (1-128 chars)."
    }
    if ($Name -eq '.' -or $Name -eq '..' -or $Name.Contains('..') -or
        $Name.IndexOfAny([char[]]@('\', '/', ':', '*', '?', '"', '<', '>', '|')) -ge 0) {
        throw "Invalid -ChainName '$Name': path separators, wildcards, and '..' are not allowed."
    }
    foreach ($ch in $Name.ToCharArray()) {
        if ([int]$ch -lt 0x20) {
            throw "Invalid -ChainName '$Name': control characters are not allowed."
        }
    }
    if ($Name.Length -le 4 -or -not $Name.EndsWith('.dll', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Invalid -ChainName '$Name': filename must end with .dll and have a non-empty stem."
    }
    foreach ($reserved in $reservedChainNames) {
        if ($Name.Equals($reserved, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Invalid -ChainName '$Name': reserved filename."
        }
    }
    return $Name
}

function Get-DeploymentHash([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -or !$item.Length -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a non-empty regular file: $Path"
    }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

function Assert-RegularFile([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular file: $Path"
    }
    return $item
}

function Read-ChainConfig([string]$Path) {
    $item = Assert-RegularFile $Path
    if ($item.Length -gt 4096) {
        throw "Invalid chain_dll.txt: file exceeds 4096 bytes ($Path)."
    }
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes -contains 0) {
        throw "Invalid chain_dll.txt: NUL byte is not allowed ($Path)."
    }
    $utf8 = [Text.UTF8Encoding]::new($false, $true)
    try {
        $text = $utf8.GetString($bytes)
    } catch {
        throw "Invalid chain_dll.txt: file is not valid UTF-8 ($Path)."
    }
    if ($text.Length -gt 0 -and $text[0] -eq [char]0xFEFF) {
        $text = $text.Substring(1)
    }
    foreach ($line in ($text -split "`r?`n")) {
        $trimmed = $line.Trim()
        if (-not $trimmed -or $trimmed.StartsWith('#')) { continue }
        return (Test-SafeChainName $trimmed)
    }
    return $null
}

if ($ChainName) {
    $ChainName = Test-SafeChainName $ChainName
}
if (Test-Path -LiteralPath (Join-Path $core '.chain-install')) {
    throw 'Existing legacy chain receipt (.chain-install). Use its matching uninstaller before changing entries.'
}
if (Get-Process -Name victoria3 -ErrorAction SilentlyContinue) { throw 'Victoria 3 is still running.' }
if ($Plugin) {
    $release = Join-Path $PSScriptRoot 'dist-plugin'
    $bootstrap = $loader
    if (Test-Path -LiteralPath $chainConfigPath) {
        throw 'Existing chain_dll.txt found. Uninstall standard chain mode before switching to -Plugin.'
    }
} elseif (Test-Path -LiteralPath (Join-Path $bin $loader)) {
    throw 'Plugin loader already present. Use -Plugin -Uninstall before switching modes.'
}
$entry = Join-Path $bin $bootstrap
$steamCmd = (-join [char[]]@(0x8BBE,0x7F6E)) + 'Steam' + (-join [char[]]@(0x4E00,0x952E,0x542F,0x52A8)) + '.cmd'
$files = @($bootstrap, 'V3Performance\V3Performance.dll', 'V3Performance\V3Memory.dll',
           'V3Performance\V3TaskQueue.dll', 'V3Performance\V3ModFramework.dll',
           'V3Performance\V3Scheduler.dll', 'V3Performance\Play.exe',
           "V3Performance\$steamCmd", 'V3Performance\Setup_Steam_Launch.cmd',
           'V3Performance\setup_steam_launch.ps1')

if ($Plugin -and (Test-Path -LiteralPath $plugins)) {
    $dir = Get-Item -LiteralPath $plugins -Force
    if (!$dir.PSIsContainer -or ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular directory: $plugins"
    }
}
if ($Uninstall) {
    if ((Get-Item -LiteralPath $core -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Refusing to remove files through a directory link: $core"
    }
    # v0.5.4's updater skips the new framework when upgrading directly from nine files.
    $framework = 'V3Performance\V3ModFramework.dll'
    if (!(Test-Path -LiteralPath (Join-Path $bin $framework))) {
        $files = @($files | Where-Object { $_ -ne $framework })
    }
    # Older builds deployed a separate notice. Only move a verified matching copy.
    $legacy = 'V3Performance\MinHook-LICENSE.txt'
    if ((Test-Path -LiteralPath (Join-Path $release $legacy)) -and
        (Test-Path -LiteralPath (Join-Path $bin $legacy))) { $files += $legacy }
    foreach ($file in $files) {
        $live = Join-Path $bin $file
        if ((Get-DeploymentHash $live) -ne (Get-DeploymentHash (Join-Path $release $file))) {
            throw "Different installed build, leaving files untouched: $live"
        }
    }
    $restoreName = $null
    $moveChainConfig = $false
    if (-not $Plugin) {
        $hasChainConfig = Test-Path -LiteralPath $chainConfigPath
        $cfgName = if ($hasChainConfig) { Read-ChainConfig $chainConfigPath } else { $null }
        if ($ChainName) {
            if ($cfgName -and -not $cfgName.Equals($ChainName, [StringComparison]::OrdinalIgnoreCase)) {
                throw "chain_dll.txt ($cfgName) does not match -ChainName ($ChainName). Leaving files untouched."
            }
            $restoreName = $ChainName
        } elseif ($cfgName) {
            $restoreName = $cfgName
        } elseif (Test-Path -LiteralPath (Join-Path $bin 'version_orig.dll')) {
            $restoreName = 'version_orig.dll'
        }
        if ($restoreName) {
            $partnerPath = Join-Path $bin $restoreName
            if (-not (Test-Path -LiteralPath $partnerPath)) {
                throw "Chain target missing, leaving files untouched: $partnerPath"
            }
            $null = Assert-RegularFile $partnerPath
        }
        if ($hasChainConfig) {
            $moveChainConfig = $true
        }
    }
    $backup = Join-Path $PSScriptRoot ('.local\removed-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fffffff'))
    New-Item -ItemType Directory -Path (Join-Path $backup 'V3Performance') | Out-Null
    if ($Plugin) { New-Item -ItemType Directory -Path (Join-Path $backup 'plugins') | Out-Null }
    $toMove = @($files)
    if ($moveChainConfig) { $toMove += $chainConfigRel }
    $moved = @()
    try {
        foreach ($file in $toMove) {
            Move-Item -LiteralPath (Join-Path $bin $file) -Destination (Join-Path $backup $file)
            $moved = @($file) + $moved
        }
        if ($restoreName) {
            [IO.File]::Move((Join-Path $bin $restoreName), $version)
        }
    } catch {
        foreach ($file in $moved) {
            Move-Item -LiteralPath (Join-Path $backup $file) -Destination (Join-Path $bin $file)
        }
        throw
    }
    if (-not (Get-ChildItem -Force -LiteralPath $core)) { Remove-Item -LiteralPath $core }
    if ($restoreName) {
        Write-Output "Removed V3Performance to $backup and restored $restoreName to version.dll"
    } else {
        Write-Output "Removed V3Performance to $backup"
    }
    return
}
if ((Get-FileHash -LiteralPath (Join-Path $bin 'victoria3.exe')).Hash -ne
    'E7FE351A1428A6FC402C3C3369E682671A3483C76CEBC1969DF50C84E8056A25') {
    throw 'Unsupported game build.'
}
if ($Plugin) {
    $proxy = Join-Path $PSScriptRoot 'dist\version.dll'
    if (!(Test-Path -LiteralPath $proxy -PathType Leaf)) { throw 'Build the standard and plugin entries before deploying.' }
    if (!(Test-Path -LiteralPath $version -PathType Leaf) -or !(Get-Item -LiteralPath $version -Force).Length -or
        ((Get-DeploymentHash $version) -eq (Get-DeploymentHash $proxy))) {
        throw 'Plugin mode requires an existing third-party version.dll and a compatible plugin host.'
    }
    Write-Output 'The existing host must load plugins\V3PerformanceLoader.dll. Verify bootstrap=plugin_entry in this session.'
}
$hashes = @{}
foreach ($file in $files) {
    $hashes[$file] = Get-DeploymentHash (Join-Path $release $file)
}
$partnerDest = $null
if ($ChainName) {
    if (Test-Path -LiteralPath $core) {
        throw 'Existing bootstrap or module folder found. Nothing overwritten.'
    }
    if (!(Test-Path -LiteralPath $version)) {
        throw 'Chain mode requires an existing third-party version.dll.'
    }
    $existingHash = Get-DeploymentHash $version
    if ($existingHash -eq $hashes[$bootstrap]) {
        throw 'Existing version.dll already matches this build. Nothing overwritten.'
    }
    $partnerDest = Join-Path $bin $ChainName
    if (Test-Path -LiteralPath $partnerDest) {
        throw "Chain target already exists: $partnerDest"
    }
} elseif ((Test-Path -LiteralPath $entry) -or (Test-Path -LiteralPath $core)) {
    throw 'Existing bootstrap or module folder found. Nothing overwritten.'
}
# Keep the entry out of the load path until every file is verified.
$copied = @()
$renamedPartner = $false
$wroteChainConfig = $false
$pending = Join-Path $core 'entry.tmp'
New-Item -ItemType Directory -Path $core | Out-Null
try {
    if ($Plugin -and !(Test-Path -LiteralPath $plugins)) {
        New-Item -ItemType Directory -Path $plugins | Out-Null
    }
    if ($ChainName) {
        [IO.File]::Move($version, $partnerDest)
        $renamedPartner = $true
        if (-not $ChainName.Equals('version_orig.dll', [StringComparison]::OrdinalIgnoreCase)) {
            [IO.File]::WriteAllText($chainConfigPath, "$ChainName`n", [Text.UTF8Encoding]::new($false))
            $wroteChainConfig = $true
        }
    }
    foreach ($file in $files) {
        $dest = if ($file -eq $bootstrap) { $pending } else { Join-Path $bin $file }
        [IO.File]::Copy((Join-Path $release $file), $dest, $false)
        $copied = @($dest) + $copied
        if ((Get-DeploymentHash $dest) -ne $hashes[$file]) { throw "Verification failed: $dest" }
    }
    [IO.File]::Move($pending, $entry)
} catch {
    foreach ($dest in $copied) {
        if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Force }
    }
    if ($wroteChainConfig -and (Test-Path -LiteralPath $chainConfigPath)) {
        Remove-Item -LiteralPath $chainConfigPath -Force
    }
    if ($renamedPartner -and (Test-Path -LiteralPath $partnerDest) -and -not (Test-Path -LiteralPath $version)) {
        [IO.File]::Move($partnerDest, $version)
    }
    if ((Test-Path -LiteralPath $core) -and -not (Get-ChildItem -Force -LiteralPath $core)) {
        Remove-Item -LiteralPath $core
    }
    throw
}
if ($ChainName) {
    Write-Output "Installed and verified $entry (chained to $ChainName) and $core"
} else {
    Write-Output "Installed and verified $entry and $core"
}
