param(
    [switch]$Uninstall,
    [string]$GameDir = $env:V3_GAME_DIR,
    [switch]$Plugin
)
$ErrorActionPreference = 'Stop'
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
if ((Test-Path -LiteralPath (Join-Path $bin 'version_orig.dll')) -or
    (Test-Path -LiteralPath (Join-Path $core '.chain-install'))) {
    throw 'Existing version chain. Use its matching uninstaller before changing entries.'
}
if (Get-Process -Name victoria3 -ErrorAction SilentlyContinue) { throw 'Victoria 3 is still running.' }
if ($Plugin) {
    $release = Join-Path $PSScriptRoot 'dist-plugin'
    $bootstrap = $loader
} elseif (Test-Path -LiteralPath (Join-Path $bin $loader)) {
    throw 'Plugin loader already present. Use -Plugin -Uninstall before switching modes.'
}
$entry = Join-Path $bin $bootstrap
$files = @($bootstrap, 'V3Performance\V3Performance.dll', 'V3Performance\V3Memory.dll',
           'V3Performance\V3TaskQueue.dll',
           'V3Performance\V3Scheduler.dll', 'V3Performance\Play.exe')

function Get-DeploymentHash([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -or !$item.Length -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a non-empty regular file: $Path"
    }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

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
    $backup = Join-Path $PSScriptRoot ('.local\removed-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fffffff'))
    New-Item -ItemType Directory -Path (Join-Path $backup 'V3Performance') | Out-Null
    if ($Plugin) { New-Item -ItemType Directory -Path (Join-Path $backup 'plugins') | Out-Null }
    $moved = @()
    try {
        foreach ($file in $files) {
            Move-Item -LiteralPath (Join-Path $bin $file) -Destination (Join-Path $backup $file)
            $moved = @($file) + $moved
        }
    } catch {
        foreach ($file in $moved) {
            Move-Item -LiteralPath (Join-Path $backup $file) -Destination (Join-Path $bin $file)
        }
        throw
    }
    if (-not (Get-ChildItem -Force -LiteralPath $core)) { Remove-Item -LiteralPath $core }
    Write-Output "Removed V3Performance to $backup"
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
if ((Test-Path -LiteralPath $entry) -or (Test-Path -LiteralPath $core)) {
    throw 'Existing bootstrap or module folder found. Nothing overwritten.'
}
$hashes = @{}
foreach ($file in $files) {
    $hashes[$file] = Get-DeploymentHash (Join-Path $release $file)
}
# Keep the loader out of the plugin search path until every file is verified.
$copied = @()
$pending = Join-Path $core 'entry.tmp'
New-Item -ItemType Directory -Path $core | Out-Null
try {
    if ($Plugin -and !(Test-Path -LiteralPath $plugins)) {
        New-Item -ItemType Directory -Path $plugins | Out-Null
    }
    foreach ($file in $files) {
        $dest = if ($file -eq $bootstrap) { $pending } else { Join-Path $bin $file }
        [IO.File]::Copy((Join-Path $release $file), $dest, $false)
        $copied = @($dest) + $copied
        if ((Get-DeploymentHash $dest) -ne $hashes[$file]) { throw "Verification failed: $dest" }
    }
    [IO.File]::Move($pending, $entry)
} catch {
    foreach ($dest in $copied) { Remove-Item -LiteralPath $dest -Force }
    if (!(Get-ChildItem -Force -LiteralPath $core)) { Remove-Item -LiteralPath $core }
    throw
}
Write-Output "Installed and verified $entry and $core"
