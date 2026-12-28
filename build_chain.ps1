#requires -Version 5.1
# A single package for supported Victoria 3 installations. No partner file at build time.
[CmdletBinding()]
param([switch]$TestOnly, [string]$Toolchain = $env:V3_TOOLCHAIN)
$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not $Toolchain -and (Test-Path -LiteralPath '.local\toolchain.txt')) {
    $Toolchain = (Get-Content -LiteralPath '.local\toolchain.txt' | Where-Object { $_.Trim() } | Select-Object -First 1)
    if ($Toolchain) { $Toolchain = $Toolchain.Trim() }
}
if (-not $Toolchain) {
    $gxx = Get-Command g++.exe -ErrorAction SilentlyContinue
    if ($gxx) { $Toolchain = Split-Path -Parent $gxx.Source }
}
if (-not $Toolchain) { $Toolchain = (Join-Path $env:SystemDrive 'msys64\ucrt64\bin') }
if (-not (Test-Path -LiteralPath (Join-Path $Toolchain 'g++.exe'))) {
    throw "MSYS2 UCRT64 g++.exe not found in '$Toolchain'. Pass -Toolchain, set V3_TOOLCHAIN, or write the path to .local/toolchain.txt."
}
$build = if ($TestOnly) { '.local/chain-test' } else { '.local/chain-build' }
$null = [IO.Directory]::CreateDirectory((Join-Path $PSScriptRoot $build))
function Get-Digest([string]$Name) {
    (Get-FileHash -Algorithm SHA256 -LiteralPath $Name).Hash.ToLowerInvariant()
}
function Build-ChainTarget {
    & "$Toolchain/g++.exe" -std=c++20 -O3 -Wall -Wextra -Wno-cast-function-type -static -s '-Wl,--no-insert-timestamp' @args
    if ($LASTEXITCODE) { throw 'Chain build failed' }
}
$savedPath=$env:Path
$savedTmp=$env:TMP
$savedTemp=$env:TEMP
try {
    $env:Path="$Toolchain;$env:Path"
    $env:TMP=$env:TEMP=(Resolve-Path -LiteralPath $build).Path
    $config=@('// Production builds accept only the supported Victoria 3 executable.')
    if ($TestOnly) {
        Build-ChainTarget native/bootstrap/chain_host_test.cpp -o "$build/host.exe"
        Build-ChainTarget -shared native/bootstrap/chain_fixture.cpp -o "$build/partner.dll"
        $config += '#define V3_CHAIN_FIXTURE_SHA256 "' + (Get-Digest "$build/host.exe") + '"'
        Build-ChainTarget -shared -DFIXTURE_TWO native/bootstrap/chain_fixture.cpp -o "$build/partner2.dll"
    }
    [IO.File]::WriteAllLines((Join-Path $env:TMP 'chain_config.h'), [string[]]$config, [Text.Encoding]::ASCII)
    Build-ChainTarget -shared -DV3_CHAIN_ENTRY "-I$build" native/bootstrap/version.cpp native/bootstrap/chain_system.S -lcrypt32 -o "$build/version.dll"
    if ($TestOnly) { return }
    $standard=Get-Digest 'dist/version.dll'
    $out='dist-chain'
    $files='Play.exe','V3Performance.dll','V3Scheduler.dll','V3TaskQueue.dll','V3Memory.dll'
    foreach ($file in $files) {
        if ((Get-Digest "dist/V3Performance/$file") -ne (Get-Digest "dist-plugin/V3Performance/$file")) {
            throw "Standard and plugin builds differ: $file"
        }
    }
    if (Test-Path -LiteralPath "$out/version_orig.dll") { throw 'Keep third-party files out of dist-chain.' }
    New-Item -Type Directory -Path "$out/V3Performance" -Force | Out-Null
    Copy-Item -LiteralPath "$build/version.dll" -Destination "$out/version.dll" -Force
    $lines = @(((Get-Digest "$out/version.dll") + '  version.dll'))
    foreach ($file in $files) {
        $name="V3Performance/$file"
        Copy-Item -LiteralPath "dist/$name" -Destination "$out/$name" -Force
        $lines += (Get-Digest "$out/$name") + "  $name"
    }
    $dir = (Resolve-Path -LiteralPath $out).Path
    [IO.File]::WriteAllText((Join-Path $dir 'standard.sha256'), $standard)
    [IO.File]::WriteAllText((Join-Path $dir 'chain.sha256'), ($lines -join "`n") + "`n")
    Write-Output 'Built dist-chain. Retain the matching installer for rollback.'
} finally {
    $env:TMP=$savedTmp
    $env:TEMP=$savedTemp
    $env:Path=$savedPath
}
