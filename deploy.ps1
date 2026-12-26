param(
    [switch]$Uninstall,
    [string]$GameDir = $env:V3_GAME_DIR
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
$release = Join-Path $PSScriptRoot 'dist'
$entry = Join-Path $bin 'version.dll'
$core = Join-Path $bin 'V3Performance'
if (Get-Process -Name victoria3 -ErrorAction SilentlyContinue) { throw 'Victoria 3 is still running.' }
$files = @('version.dll', 'V3Performance\V3Performance.dll', 'V3Performance\V3Memory.dll',
           'V3Performance\V3TaskQueue.dll',
           'V3Performance\V3Scheduler.dll', 'V3Performance\Play.exe')
if ($Uninstall) {
    # Older builds deployed a separate notice. Only move a verified matching copy.
    $legacy = 'V3Performance\MinHook-LICENSE.txt'
    if ((Test-Path -LiteralPath (Join-Path $release $legacy)) -and
        (Test-Path -LiteralPath (Join-Path $bin $legacy))) { $files += $legacy }
    $backup = Join-Path $PSScriptRoot ('.local\removed-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    foreach ($file in $files) {
        $live = Join-Path $bin $file
        if ((Get-FileHash -LiteralPath $live).Hash -ne (Get-FileHash -LiteralPath (Join-Path $release $file)).Hash) {
            throw "Different installed build, leaving files untouched: $live"
        }
    }
    New-Item -ItemType Directory -Path (Join-Path $backup 'V3Performance') | Out-Null
    foreach ($file in $files) {
        Move-Item -LiteralPath (Join-Path $bin $file) -Destination (Join-Path $backup $file)
    }
    if (-not (Get-ChildItem -Force -LiteralPath $core)) { Remove-Item -LiteralPath $core }
    Write-Output "Removed V3Performance to $backup"
    return
}
if ((Get-FileHash -LiteralPath (Join-Path $bin 'victoria3.exe')).Hash -ne
    'E7FE351A1428A6FC402C3C3369E682671A3483C76CEBC1969DF50C84E8056A25') {
    throw 'Unsupported game build.'
}
if ((Test-Path -LiteralPath $entry) -or (Test-Path -LiteralPath $core)) {
    throw 'Existing bootstrap or module folder found. Nothing overwritten.'
}
New-Item -ItemType Directory -Path $core | Out-Null
foreach ($file in ($files[1..($files.Count - 1)] + $files[0])) {
    $src = Join-Path $release $file
    $dest = Join-Path $bin $file
    [System.IO.File]::Copy($src, $dest, $false)
    if ((Get-FileHash -LiteralPath $src).Hash -ne (Get-FileHash -LiteralPath $dest).Hash) {
        throw "Verification failed: $dest"
    }
}
Write-Output "Installed and verified $entry and $core"
