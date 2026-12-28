#requires -Version 5.1
# Private to the installing Windows user. No paths or partner identity in the ZIP.
Add-Type -AssemblyName System.Security
function Write-ChainReceipt([string]$Path, [string]$Stamp) {
    $plain = [Text.Encoding]::ASCII.GetBytes($Stamp)
    $blob = [Security.Cryptography.ProtectedData]::Protect(
        $plain, $null, [Security.Cryptography.DataProtectionScope]::CurrentUser)
    $file = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try { $file.Write($blob, 0, $blob.Length) } finally { $file.Dispose() }
}
function Read-ChainReceipt([string]$Path) {
    try {
        $item = Get-Item -Force -LiteralPath $Path -ErrorAction Stop
        if ($item -isnot [IO.FileInfo] -or !$item.Length -or $item.Length -gt 16384 -or
            ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Invalid file.' }
        $plain = [Security.Cryptography.ProtectedData]::Unprotect(
            [IO.File]::ReadAllBytes($Path), $null, [Security.Cryptography.DataProtectionScope]::CurrentUser)
        return [Text.Encoding]::ASCII.GetString($plain)
    } catch { throw 'Invalid chain receipt.' }
}

function Assert-SystemVersionBinding([string]$Package) {
    if (![Environment]::Is64BitProcess) { throw 'Run the installer with 64-bit PowerShell.' }
    # Only the OS-owned version library. Resolve the static import independently
    # and fail before moving anything if the local OS cannot provide it.
    $system = [IO.Path]::Combine([Environment]::SystemDirectory, 'version.dll')
    $binding = '\\?\GLOBALROOT\SystemRoot\System32\version.dll'
    $image = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $Package 'version.dll')))
    if ($image.IndexOf($binding + [char]0, [StringComparison]::Ordinal) -lt 0) {
        throw 'This package does not use the portable system binding.'
    }
    $file = [IO.File]::OpenRead($binding)
    try { $check = (Get-FileHash -InputStream $file -Algorithm SHA256).Hash }
    finally { $file.Dispose() }
    if ($check -ne (Get-FileHash -LiteralPath $system -Algorithm SHA256).Hash) {
        throw 'Could not confirm the Windows system version library.'
    }
}
