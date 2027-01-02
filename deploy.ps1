param(
    [switch]$Uninstall,
    [string]$GameDir = $env:V3_GAME_DIR,
    [switch]$Plugin,
    [string]$ChainName,
    [ValidateNotNullOrEmpty()][string]$UpgradeFrom,
    [switch]$Migrate,
    [string]$BackupRoot,
    [string]$PythonExe
)
$ErrorActionPreference = 'Stop'
if ($Migrate -and ($Uninstall -or $Plugin)) {
    throw 'Cannot combine -Migrate with -Uninstall or -Plugin.'
}
if ($UpgradeFrom -and ($Uninstall -or $ChainName)) {
    throw 'Cannot combine -UpgradeFrom with -Uninstall or -ChainName. Keep the existing entry mode.'
}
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
    'v3mod_framework.dll',
    'V3PerformanceLoader.dll',
    'v3_scheduler.dll',
    'v3_memory.dll',
    'v3_simulation.dll',
    'v3_rendering.dll',
    'v3_diagnostics.dll',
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

function Assert-RegularDirectory([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if (!$item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular directory: $Path"
    }
}

function Remove-EmptyDirectories([string[]]$Paths) {
    foreach ($path in $Paths) {
        if ([IO.Directory]::Exists($path)) {
            Assert-RegularDirectory $path
            if (!(Get-ChildItem -LiteralPath $path -Force)) { [IO.Directory]::Delete($path, $false) }
        }
    }
}

# Entries are moved first and restored last, including after a partial backup.
function Restore-Deployment([string]$Backup, [string[]]$Files) {
    for ($i = $Files.Count - 1; $i -ge 0; --$i) {
        [IO.File]::Move((Join-Path $Backup $Files[$i]), (Join-Path $bin $Files[$i]))
    }
}

function Backup-Deployment([string[]]$Files) {
    $backup = Join-Path $PSScriptRoot ('.local\removed-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fffffff'))
    New-Item -ItemType Directory -Path $backup | Out-Null
    $moved = @()
    try {
        foreach ($file in $Files) {
            $target = Join-Path $backup $file
            [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
            [IO.File]::Move((Join-Path $bin $file), $target)
            $moved += $file
        }
    } catch {
        Restore-Deployment $backup $moved
        throw
    }
    return $backup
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
$framework = 'V3Performance\V3ModFramework.dll'
$common = @($bootstrap, 'V3Performance\V3TaskQueue.dll', 'V3Performance\Play.exe',
            "V3Performance\$steamCmd", 'V3Performance\Setup_Steam_Launch.cmd',
            'V3Performance\setup_steam_launch.ps1')
$retired = @('V3Performance\V3Performance.dll', 'V3Performance\V3Memory.dll', 'V3Performance\V3Scheduler.dll')

$settings = 'V3Performance\content_packs\v3mf.settings'
$assets = @("$settings\gui\V3MFSettings.gui",
            "$settings\localization\english\v3mf_settings_l_english.yml",
            "$settings\localization\simp_chinese\v3mf_settings_l_simp_chinese.yml")
$dirs = @($core, "$core\plugins")
$official = @()
foreach ($id in 'v3_scheduler','v3_memory','v3_simulation','v3_rendering','v3_diagnostics') {
    $folder = "V3Performance\plugins\$id"
    $dirs += Join-Path $bin $folder
    $official += @("$folder\$id.dll", "$folder\plugin.json")
}
$files = $common + $framework + $official + $assets

# Classify the trusted old distribution, never the contents of the live plugin tree.
function Get-PreviousFiles([string]$Source) {
    $expected = $files
    if (Test-Path -LiteralPath (Join-Path $Source $retired[0])) {
        $expected = $common + $retired
        if (Test-Path -LiteralPath (Join-Path $Source $framework)) {
            $expected += $framework
            if (Test-Path -LiteralPath (Join-Path $Source $assets[0])) { $expected += $assets }
        }
    }
    foreach ($file in ($files + $retired)) {
        $present = Test-Path -LiteralPath (Join-Path $Source $file) -PathType Leaf
        if ($present -ne ($file -in $expected)) { throw "Mixed or incomplete release layout: $file" }
    }
    return $expected
}

if ($Plugin) { $dirs += $plugins }
$pack = Join-Path $bin $settings
$dirs += @((Join-Path $core 'content_packs'), $pack, "$pack\gui", "$pack\localization",
           "$pack\localization\english", "$pack\localization\simp_chinese")
$missing = @()
foreach ($dir in $dirs) {
    if (Test-Path -LiteralPath $dir) { Assert-RegularDirectory $dir }
    else { $missing += $dir }
}
if ($Uninstall) {
    $files = @(Get-PreviousFiles $release | Where-Object { $_ -notin $assets })
    # v0.5.4's updater skips the new framework when upgrading directly from nine files.
    if (!(Test-Path -LiteralPath (Join-Path $bin $framework))) {
        $files = @($files | Where-Object { $_ -ne $framework })
    }
    # A changed GUI or localization file belongs to the player. Keep it in place.
    foreach ($file in $assets) {
        $live = Join-Path $bin $file
        $source = Join-Path $release $file
        if ((Test-Path -LiteralPath $live) -and (Test-Path -LiteralPath $source) -and
            (Assert-RegularFile $live).Length -and (Get-DeploymentHash $live) -eq (Get-DeploymentHash $source)) {
            $files += $file
        }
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
    $toMove = @($files)
    if ($moveChainConfig) { $toMove += $chainConfigRel }
    $backup = Backup-Deployment $toMove
    try {
        if ($restoreName) {
            [IO.File]::Move((Join-Path $bin $restoreName), $version)
        }
    } catch {
        Restore-Deployment $backup $toMove
        throw
    }
    [array]::Reverse($dirs)
    Remove-EmptyDirectories $dirs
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
if ($Migrate) {
    $migrateScript = Join-Path $PSScriptRoot 'scripts\v3_migrate.py'
    if (-not (Test-Path -LiteralPath $migrateScript -PathType Leaf)) {
        throw "Migration script not found: $migrateScript. Use a full repository checkout; leaving existing files untouched."
    }
    $resolvedPython = $null
    $pythonPrefix = @()
    if ($PythonExe) {
        if (-not (Test-Path -LiteralPath $PythonExe -PathType Leaf)) {
            throw "Python 3.11+ executable not found at -PythonExe '$PythonExe'. Required for scripts/v3_migrate.py; leaving existing files untouched."
        }
        $resolvedPython = (Get-Item -LiteralPath $PythonExe).FullName
    } else {
        foreach ($cand in 'python', 'python3') {
            $cmd = Get-Command $cand -ErrorAction SilentlyContinue
            if ($cmd -and $cmd.Source) {
                $resolvedPython = $cmd.Source
                break
            }
        }
        if (-not $resolvedPython) {
            $pyLauncher = Get-Command 'py' -ErrorAction SilentlyContinue
            if ($pyLauncher -and $pyLauncher.Source) {
                $resolvedPython = $pyLauncher.Source
                $pythonPrefix = @('-3')
            }
        }
    }
    if (-not $resolvedPython) {
        throw 'Python 3.11+ is required to run scripts/v3_migrate.py for legacy migration. Install Python or pass -PythonExe; leaving existing files untouched.'
    }
    $pkgDir = $release
    $stagedPkg = $null
    $stagedPrevSums = $null
    try {
        if (-not (Test-Path -LiteralPath (Join-Path $release 'SHA256SUMS.txt') -PathType Leaf)) {
            $stagedPkg = Join-Path ([IO.Path]::GetTempPath()) ('v3perf-mig-pkg-' + [guid]::NewGuid().ToString('N'))
            New-Item -ItemType Directory -Path $stagedPkg | Out-Null
            $sumLines = New-Object System.Collections.Generic.List[string]
            foreach ($file in $files) {
                $src = Join-Path $release $file
                $digest = (Get-DeploymentHash $src).ToLowerInvariant()
                $dst = Join-Path $stagedPkg $file
                [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dst)) | Out-Null
                [IO.File]::Copy($src, $dst, $false)
                $posix = $file.Replace('\', '/')
                $sumLines.Add("$digest  $posix")
            }
            [IO.File]::WriteAllText((Join-Path $stagedPkg 'SHA256SUMS.txt'),
                (($sumLines -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
            $pkgDir = $stagedPkg
        }
        $effectiveBackup = if ($BackupRoot) { $BackupRoot } else { Join-Path $PSScriptRoot '.local\migrate-backups' }
        $migArgs = @($pythonPrefix + @('-B', '-X', 'utf8', $migrateScript, 'apply', '--binaries', $bin, '--package', $pkgDir, '--backup-root', $effectiveBackup))
        if ($ChainName) {
            $migArgs += @('--preserve-version-dll-as', $ChainName)
        }
        if ($UpgradeFrom) {
            Assert-RegularDirectory $UpgradeFrom
            $previous = (Get-Item -LiteralPath $UpgradeFrom).FullName
            if ($previous.TrimEnd('\') -eq $bin.TrimEnd('\')) {
                throw 'Expected the previous release folder, not the live installation.'
            }
            $prevSums = Join-Path $previous 'SHA256SUMS.txt'
            if (Test-Path -LiteralPath $prevSums) {
                $null = Assert-RegularFile $prevSums
                $migArgs += @('--previous-sums', $prevSums)
            } else {
                $prevFiles = Get-PreviousFiles $previous
                $prevLines = New-Object System.Collections.Generic.List[string]
                foreach ($file in $prevFiles) {
                    $src = Join-Path $previous $file
                    $digest = (Get-DeploymentHash $src).ToLowerInvariant()
                    $posix = $file.Replace('\', '/')
                    $prevLines.Add("$digest  $posix")
                }
                $stagedPrevSums = Join-Path ([IO.Path]::GetTempPath()) ('v3perf-prev-sums-' + [guid]::NewGuid().ToString('N') + '.txt')
                [IO.File]::WriteAllText($stagedPrevSums,
                    (($prevLines -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
                $migArgs += @('--previous-sums', $stagedPrevSums)
            }
        }
        & $resolvedPython @migArgs
        $migCode = $LASTEXITCODE
    } finally {
        if ($stagedPrevSums -and (Test-Path -LiteralPath $stagedPrevSums)) {
            Remove-Item -LiteralPath $stagedPrevSums -Force -ErrorAction SilentlyContinue
        }
        if ($stagedPkg -and (Test-Path -LiteralPath $stagedPkg)) {
            Remove-Item -LiteralPath $stagedPkg -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
    if ($migCode -eq 0) {
        Write-Output "Migrated and verified installation in $bin via scripts/v3_migrate.py"
        return
    }
    if ($migCode -eq 2) {
        throw 'Migration completed with unresolved conflicts (exit 2). Both copies and the legacy root were preserved; resolve conflicts before removing the old folder.'
    }
    if ($migCode -eq 3) {
        throw 'Migration preflight blocked (exit 3); leaving existing files untouched.'
    }
    throw "Migration failed (exit $migCode); check backup and state logs."
}
if (Test-Path -LiteralPath (Join-Path $bin 'V3ModFramework\install_receipt.json')) {
    throw 'Existing legacy framework receipt. Run deploy.ps1 -Migrate (requires Python 3.11+ and scripts/v3_migrate.py) or rehearse migration before changing entries.'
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
if ($UpgradeFrom) {
    Assert-RegularDirectory $UpgradeFrom
    $previous = (Get-Item -LiteralPath $UpgradeFrom).FullName
    if ($previous.TrimEnd('\') -eq $bin.TrimEnd('\')) {
        throw 'Expected the previous release folder, not the live installation.'
    }
    if (Test-Path -LiteralPath $chainConfigPath) {
        $partner = Read-ChainConfig $chainConfigPath
        if ($partner) {
            $path = Join-Path $bin $partner
            if (!(Test-Path -LiteralPath $path)) { throw "Chain target missing: $path" }
            $null = Get-DeploymentHash $path
        }
    }
    $oldFiles = @()
    foreach ($file in (Get-PreviousFiles $previous)) {
        $live = Join-Path $bin $file
        $old = Join-Path $previous $file
        if (($file -eq $framework -or $file -in $assets) -and !(Test-Path -LiteralPath $live)) { continue }
        if (!(Test-Path -LiteralPath $old) -or (Get-DeploymentHash $live) -ne (Get-DeploymentHash $old)) {
            throw "Different installed build, leaving files untouched: $live"
        }
        $oldFiles += $file
    }
    foreach ($file in $files) {
        if ($file -notin $oldFiles -and (Test-Path -LiteralPath (Join-Path $bin $file))) {
            throw "Different installed build, leaving files untouched: $file"
        }
    }
} elseif ($ChainName) {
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
$backup = $null
try {
    foreach ($dir in $missing) { New-Item -ItemType Directory -Path $dir | Out-Null }
    if ($UpgradeFrom) { $backup = Backup-Deployment $oldFiles }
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
    if ($backup) { Restore-Deployment $backup $oldFiles }
    [array]::Reverse($missing)
    Remove-EmptyDirectories $missing
    throw
}
if ($UpgradeFrom) {
    Write-Output "Upgraded and verified $entry and $core. Previous files: $backup"
} elseif ($ChainName) {
    Write-Output "Installed and verified $entry (chained to $ChainName) and $core"
} else {
    Write-Output "Installed and verified $entry and $core"
}
