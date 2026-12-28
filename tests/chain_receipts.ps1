# Test inputs only. These receipts match the isolated test host and builds.
param([Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'chain_binding.ps1')
$test=Join-Path $root '.local/chain-test'
$entry=(Get-FileHash -LiteralPath (Join-Path $test 'version.dll')).Hash
$one=(Get-FileHash -LiteralPath (Join-Path $test 'partner.dll')).Hash
$two=(Get-FileHash -LiteralPath (Join-Path $test 'partner2.dll')).Hash
if ($one -eq $two) { throw 'Fixtures must have different behavior.' }
$manifest='0'*64
$prefix="V3Performance-Chain-v2 $manifest"
Write-ChainReceipt (Join-Path $Output 'one') "$prefix $one $entry"
Write-ChainReceipt (Join-Path $Output 'two') "$prefix $two $entry"
Write-ChainReceipt (Join-Path $Output 'malformed') "$prefix $one"
Write-ChainReceipt (Join-Path $Output 'old-entry') "$prefix $one $manifest"
[IO.File]::WriteAllText((Join-Path $Output 'damaged'), 'corrupted')
