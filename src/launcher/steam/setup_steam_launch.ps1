param(
    [ValidateSet('menu', 'install', 'uninstall', 'status', 'rollback')]
    [string]$Action = 'menu',
    [string]$SteamRoot = '',
    [string]$PlayExe = '',
    [string]$SteamId3 = '',
    [string]$OnlyIfCurrentMatches = '',
    [string]$SnapshotPath = '',
    [switch]$SkipSteamCheck,
    [switch]$ForceShutdown,
    [ValidateSet('auto', 'zh', 'en')]
    [string]$Lang = 'auto'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$script:AppId = '529340'
$script:SteamId64Base = [uint64]76561197960265728
$script:Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
try {
    [Console]::OutputEncoding = $script:Utf8NoBom
    $OutputEncoding = $script:Utf8NoBom
} catch {
}
$script:IsZh = if ($Lang -eq 'zh') {
    $true
} elseif ($Lang -eq 'en') {
    $false
} else {
    ([System.Globalization.CultureInfo]::CurrentUICulture.Name -like 'zh*')
}

function Msg {
    param([string]$Zh, [string]$En)
    if ($script:IsZh) { return $Zh }
    return $En
}

function Unescape-VdfString {
    param([string]$Text)
    $sb = New-Object System.Text.StringBuilder($Text.Length)
    for ($i = 0; $i -lt $Text.Length; $i++) {
        $ch = $Text[$i]
        if ($ch -eq '\' -and ($i + 1) -lt $Text.Length) {
            $next = $Text[$i + 1]
            switch ($next) {
                '\' { [void]$sb.Append('\'); $i++ }
                '"' { [void]$sb.Append('"'); $i++ }
                'n' { [void]$sb.Append("`n"); $i++ }
                't' { [void]$sb.Append("`t"); $i++ }
                'r' { [void]$sb.Append("`r"); $i++ }
                default {
                    [void]$sb.Append('\')
                    [void]$sb.Append($next)
                    $i++
                }
            }
        } else {
            [void]$sb.Append($ch)
        }
    }
    return $sb.ToString()
}

function Escape-VdfString {
    param([string]$Text)
    $sb = New-Object System.Text.StringBuilder($Text.Length + 16)
    for ($i = 0; $i -lt $Text.Length; $i++) {
        $ch = $Text[$i]
        switch ($ch) {
            '\' { [void]$sb.Append('\\') }
            '"' { [void]$sb.Append('\"') }
            "`n" { [void]$sb.Append('\n') }
            "`t" { [void]$sb.Append('\t') }
            "`r" { [void]$sb.Append('\r') }
            default { [void]$sb.Append($ch) }
        }
    }
    return $sb.ToString()
}

function Read-VdfTokens {
    param([string]$Text)
    $tokens = New-Object System.Collections.Generic.List[object]
    $len = $Text.Length
    $i = 0
    if ($len -gt 0 -and $Text[0] -eq [char]0xFEFF) {
        $i = 1
    }
    while ($i -lt $len) {
        $ch = $Text[$i]
        if ([char]::IsWhiteSpace($ch)) {
            $i++
            continue
        }
        if ($ch -eq '/' -and ($i + 1) -lt $len -and $Text[$i + 1] -eq '/') {
            $i += 2
            while ($i -lt $len -and $Text[$i] -ne "`n") {
                $i++
            }
            continue
        }
        if ($ch -eq '{' -or $ch -eq '}') {
            $tokens.Add([pscustomobject]@{
                Kind  = $ch.ToString()
                Value = $ch.ToString()
                Start = $i
                End   = $i + 1
            })
            $i++
            continue
        }
        if ($ch -eq '"') {
            $start = $i
            $i++
            $rawStart = $i
            $closed = $false
            while ($i -lt $len) {
                $c = $Text[$i]
                if ($c -eq '\' -and ($i + 1) -lt $len) {
                    $i += 2
                    continue
                }
                if ($c -eq '"') {
                    $rawEnd = $i
                    $i++
                    $closed = $true
                    $raw = $Text.Substring($rawStart, $rawEnd - $rawStart)
                    $tokens.Add([pscustomobject]@{
                        Kind  = 'str'
                        Value = (Unescape-VdfString -Text $raw)
                        Start = $start
                        End   = $i
                    })
                    break
                }
                $i++
            }
            if (-not $closed) {
                throw (Msg "VDF 解析失败：offset $start 处引号未闭合。" "VDF parse failed: unclosed quote at offset $start.")
            }
            continue
        }
        if ($ch -eq '[') {
            $start = $i
            $i++
            while ($i -lt $len -and $Text[$i] -ne ']') {
                $i++
            }
            if ($i -ge $len) {
                throw (Msg "VDF 解析失败：offset $start 处条件标签未闭合。" "VDF parse failed: unclosed condition tag at offset $start.")
            }
            $i++
            $tokens.Add([pscustomobject]@{
                Kind  = 'cond'
                Value = $Text.Substring($start, $i - $start)
                Start = $start
                End   = $i
            })
            continue
        }
        $start = $i
        while ($i -lt $len -and -not [char]::IsWhiteSpace($Text[$i]) -and
               $Text[$i] -ne '{' -and $Text[$i] -ne '}' -and $Text[$i] -ne '"') {
            $i++
        }
        $tokens.Add([pscustomobject]@{
            Kind  = 'str'
            Value = $Text.Substring($start, $i - $start)
            Start = $start
            End   = $i
        })
    }
    return $tokens
}

function Parse-VdfObjectBody {
    param(
        [System.Collections.Generic.List[object]]$Tokens,
        [ref]$Index,
        [bool]$StopAtBrace
    )
    $children = New-Object System.Collections.Generic.List[object]
    while ($Index.Value -lt $Tokens.Count) {
        $tok = $Tokens[$Index.Value]
        if ($tok.Kind -eq '}') {
            if (-not $StopAtBrace) {
                throw (Msg "VDF 解析失败：offset $($tok.Start) 处出现多余的 '}'。" "VDF parse failed: unexpected '}' at offset $($tok.Start).")
            }
            return $children
        }
        if ($tok.Kind -ne 'str') {
            throw (Msg "VDF 解析失败：offset $($tok.Start) 处期望键名，实际为 '$($tok.Kind)'。" "VDF parse failed: expected key name at offset $($tok.Start), got '$($tok.Kind)'.")
        }
        $keyTok = $tok
        $Index.Value++
        if ($Index.Value -ge $Tokens.Count) {
            throw (Msg "VDF 解析失败：键 '$($keyTok.Value)' 缺少对应的值或区块。" "VDF parse failed: key '$($keyTok.Value)' is missing a value or block.")
        }
        $nextTok = $Tokens[$Index.Value]
        if ($nextTok.Kind -eq 'cond') {
            $Index.Value++
            if ($Index.Value -ge $Tokens.Count) {
                throw (Msg "VDF 解析失败：键 '$($keyTok.Value)' 在条件标签后缺少值或区块。" "VDF parse failed: key '$($keyTok.Value)' is missing a value or block after condition tag.")
            }
            $nextTok = $Tokens[$Index.Value]
        }
        if ($nextTok.Kind -eq '{') {
            $openTok = $nextTok
            $Index.Value++
            $sub = Parse-VdfObjectBody -Tokens $Tokens -Index $Index -StopAtBrace $true
            if ($Index.Value -ge $Tokens.Count -or $Tokens[$Index.Value].Kind -ne '}') {
                throw (Msg "VDF 解析失败：区块 '$($keyTok.Value)' (offset $($openTok.Start)) 缺少闭合 '}'。" "VDF parse failed: section '$($keyTok.Value)' (offset $($openTok.Start)) is missing closing '}'.")
            }
            $closeTok = $Tokens[$Index.Value]
            $Index.Value++
            $children.Add([pscustomobject]@{
                Kind       = 'section'
                Key        = $keyTok.Value
                KeyStart   = $keyTok.Start
                KeyEnd     = $keyTok.End
                OpenStart  = $openTok.Start
                CloseStart = $closeTok.Start
                CloseEnd   = $closeTok.End
                Children   = $sub
            })
        } elseif ($nextTok.Kind -eq 'str') {
            $Index.Value++
            if ($Index.Value -lt $Tokens.Count -and $Tokens[$Index.Value].Kind -eq 'cond') {
                $Index.Value++
            }
            $children.Add([pscustomobject]@{
                Kind       = 'pair'
                Key        = $keyTok.Value
                KeyStart   = $keyTok.Start
                KeyEnd     = $keyTok.End
                Value      = $nextTok.Value
                ValueStart = $nextTok.Start
                ValueEnd   = $nextTok.End
            })
        } else {
            throw (Msg "VDF 解析失败：键 '$($keyTok.Value)' 后出现非法标记 '$($nextTok.Kind)' (offset $($nextTok.Start))。" "VDF parse failed: unexpected token '$($nextTok.Kind)' after key '$($keyTok.Value)' (offset $($nextTok.Start)).")
        }
    }
    if ($StopAtBrace) {
        throw (Msg "VDF 解析失败：文件结束前区块未闭合。" "VDF parse failed: unclosed section at end of file.")
    }
    return $children
}

function Parse-Vdf {
    param([string]$Text)
    $tokens = Read-VdfTokens -Text $Text
    $idx = 0
    return Parse-VdfObjectBody -Tokens $tokens -Index ([ref]$idx) -StopAtBrace $false
}

function Find-VdfChild {
    param(
        [System.Collections.Generic.List[object]]$Children,
        [string]$Key,
        [string]$Kind
    )
    foreach ($node in $Children) {
        if ($node.Kind -eq $Kind -and [string]::Equals($node.Key, $Key, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $node
        }
    }
    return $null
}

function Get-LineIndentAt {
    param(
        [string]$Text,
        [int]$Offset
    )
    $lineStart = $Offset
    while ($lineStart -gt 0 -and $Text[$lineStart - 1] -ne "`n" -and $Text[$lineStart - 1] -ne "`r") {
        $lineStart--
    }
    $end = $lineStart
    while ($end -lt $Offset -and ($Text[$end] -eq ' ' -or $Text[$end] -eq "`t")) {
        $end++
    }
    return $Text.Substring($lineStart, $end - $lineStart)
}

function Get-VdfNewline {
    param([string]$Text)
    if ($Text.Contains("`r`n")) {
        return "`r`n"
    }
    return "`n"
}

function Resolve-SteamRootPath {
    param([string]$ExplicitRoot)
    if (-not [string]::IsNullOrWhiteSpace($ExplicitRoot)) {
        return ($ExplicitRoot.Trim() -replace '/', '\').TrimEnd('\')
    }
    foreach ($regSpec in @(
        @{ Path = 'HKCU:\Software\Valve\Steam'; Name = 'SteamPath' },
        @{ Path = 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam'; Name = 'InstallPath' },
        @{ Path = 'HKLM:\SOFTWARE\Valve\Steam'; Name = 'InstallPath' }
    )) {
        try {
            $props = Get-ItemProperty -LiteralPath $regSpec.Path -Name $regSpec.Name -ErrorAction Stop
            $val = [string]$props.($regSpec.Name)
            if (-not [string]::IsNullOrWhiteSpace($val)) {
                return ($val.Trim() -replace '/', '\').TrimEnd('\')
            }
        } catch {
        }
    }
    return ''
}

function Resolve-PlayExePath {
    param(
        [string]$ExplicitPlayExe,
        [string]$ResolvedSteamRoot
    )
    if (-not [string]::IsNullOrWhiteSpace($ExplicitPlayExe)) {
        $p = [System.IO.Path]::GetFullPath($ExplicitPlayExe.Trim())
        if (-not (Test-Path -LiteralPath $p -PathType Leaf)) {
            throw (Msg "未找到指定的 Play.exe：$p" "Specified Play.exe not found: $p")
        }
        return $p
    }
    $parent = Split-Path -Parent $PSScriptRoot
    $candidates = New-Object System.Collections.Generic.List[string]
    $candidates.Add((Join-Path $PSScriptRoot 'Play.exe'))
    $candidates.Add((Join-Path $parent 'V3ModFramework\Play.exe'))
    $candidates.Add((Join-Path $parent 'V3Performance\Play.exe'))
    $candidates.Add((Join-Path $PSScriptRoot 'V3ModFramework\Play.exe'))
    $candidates.Add((Join-Path $PSScriptRoot 'V3Performance\Play.exe'))
    if (-not [string]::IsNullOrWhiteSpace($ResolvedSteamRoot)) {
        $candidates.Add((Join-Path $ResolvedSteamRoot 'steamapps\common\Victoria 3\binaries\V3ModFramework\Play.exe'))
        $candidates.Add((Join-Path $ResolvedSteamRoot 'steamapps\common\Victoria 3\binaries\V3Performance\Play.exe'))
        $libVdf = Join-Path $ResolvedSteamRoot 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $libVdf -PathType Leaf) {
            try {
                $libText = [System.IO.File]::ReadAllText($libVdf, [System.Text.Encoding]::UTF8)
                $libRoot = Parse-Vdf -Text $libText
                $libsSec = Find-VdfChild -Children $libRoot -Key 'libraryfolders' -Kind 'section'
                if ($libsSec) {
                    foreach ($entry in $libsSec.Children) {
                        if ($entry.Kind -ne 'section') { continue }
                        $pathNode = Find-VdfChild -Children $entry.Children -Key 'path' -Kind 'pair'
                        if ($pathNode -and -not [string]::IsNullOrWhiteSpace($pathNode.Value)) {
                            $libPath = ($pathNode.Value -replace '/', '\').TrimEnd('\')
                            $candidates.Add((Join-Path $libPath 'steamapps\common\Victoria 3\binaries\V3ModFramework\Play.exe'))
                            $candidates.Add((Join-Path $libPath 'steamapps\common\Victoria 3\binaries\V3Performance\Play.exe'))
                        }
                    }
                }
            } catch {
            }
        }
    }
    foreach ($cand in $candidates) {
        if (Test-Path -LiteralPath $cand -PathType Leaf) {
            return [System.IO.Path]::GetFullPath($cand)
        }
    }
    throw (Msg "无法自动定位 Play.exe，请将本脚本放在 Play.exe 所在安装目录内（如 V3Performance 或 V3ModFramework），或通过 -PlayExe 指定。" "Could not locate Play.exe automatically. Place this script next to Play.exe (e.g. inside V3Performance or V3ModFramework) or pass -PlayExe.")
}

function Get-SteamAccounts {
    param([string]$Root)
    $accounts = New-Object System.Collections.Generic.List[object]
    $seen = New-Object 'System.Collections.Generic.HashSet[string]'
    $loginVdf = Join-Path $Root 'config\loginusers.vdf'
    if (Test-Path -LiteralPath $loginVdf -PathType Leaf) {
        $text = [System.IO.File]::ReadAllText($loginVdf, [System.Text.Encoding]::UTF8)
        $ast = Parse-Vdf -Text $text
        $usersSec = Find-VdfChild -Children $ast -Key 'users' -Kind 'section'
        if ($usersSec) {
            foreach ($u in $usersSec.Children) {
                if ($u.Kind -ne 'section') { continue }
                if ($u.Key -notmatch '^\d+$') { continue }
                $id64 = [uint64]0
                if (-not [uint64]::TryParse($u.Key, [ref]$id64) -or $id64 -lt $script:SteamId64Base) {
                    continue
                }
                $id3 = ($id64 - $script:SteamId64Base).ToString()
                $cfgPath = Join-Path $Root "userdata\$id3\config\localconfig.vdf"
                if (-not (Test-Path -LiteralPath $cfgPath -PathType Leaf)) {
                    continue
                }
                $personaNode = Find-VdfChild -Children $u.Children -Key 'PersonaName' -Kind 'pair'
                $acctNode = Find-VdfChild -Children $u.Children -Key 'AccountName' -Kind 'pair'
                $recentNode = Find-VdfChild -Children $u.Children -Key 'MostRecent' -Kind 'pair'
                $tsNode = Find-VdfChild -Children $u.Children -Key 'Timestamp' -Kind 'pair'
                $ts = [int64]0
                if ($tsNode) { [void][int64]::TryParse($tsNode.Value, [ref]$ts) }
                [void]$seen.Add($id3)
                $accounts.Add([pscustomobject]@{
                    SteamId3    = $id3
                    AccountName = if ($acctNode) { $acctNode.Value } else { '' }
                    PersonaName = if ($personaNode) { $personaNode.Value } else { '' }
                    MostRecent  = ($recentNode -and $recentNode.Value -eq '1')
                    Timestamp   = $ts
                    LocalConfig = $cfgPath
                })
            }
        }
    }
    $userDataDir = Join-Path $Root 'userdata'
    if ($accounts.Count -eq 0 -and (Test-Path -LiteralPath $userDataDir -PathType Container)) {
        foreach ($dir in Get-ChildItem -LiteralPath $userDataDir -Directory) {
            if ($dir.Name -notmatch '^\d+$' -or $seen.Contains($dir.Name)) { continue }
            $cfgPath = Join-Path $dir.FullName 'config\localconfig.vdf'
            if (Test-Path -LiteralPath $cfgPath -PathType Leaf) {
                $accounts.Add([pscustomobject]@{
                    SteamId3    = $dir.Name
                    AccountName = ''
                    PersonaName = ''
                    MostRecent  = $false
                    Timestamp   = [int64]0
                    LocalConfig = $cfgPath
                })
            }
        }
    }
    return $accounts
}

function Select-SteamAccount {
    param(
        [string]$Root,
        [string]$ExplicitId3,
        [bool]$Interactive
    )
    if (-not [string]::IsNullOrWhiteSpace($ExplicitId3)) {
        $id3 = $ExplicitId3.Trim()
        if ($id3 -notmatch '^\d+$') {
            throw (Msg "参数 -SteamId3 必须为纯数字：$ExplicitId3" "Parameter -SteamId3 must be digits only: $ExplicitId3")
        }
        $cfgPath = Join-Path $Root "userdata\$id3\config\localconfig.vdf"
        if (-not (Test-Path -LiteralPath $cfgPath -PathType Leaf)) {
            throw (Msg "未找到账号 $id3 的 localconfig.vdf：$cfgPath" "localconfig.vdf not found for account ${id3}: $cfgPath")
        }
        return [pscustomobject]@{
            SteamId3    = $id3
            AccountName = ''
            PersonaName = ''
            MostRecent  = $false
            LocalConfig = $cfgPath
        }
    }

    $accounts = @(Get-SteamAccounts -Root $Root)
    if ($accounts.Count -eq 0) {
        throw (Msg "在 '$Root\userdata' 下未找到任何包含 config\localconfig.vdf 的 Steam 账号。" "No Steam accounts with config\localconfig.vdf found under '$Root\userdata'.")
    }
    if ($accounts.Count -eq 1) {
        return $accounts[0]
    }
    $recent = @($accounts | Where-Object { $_.MostRecent })
    if ($Interactive) {
        Write-Host (Msg '检测到多个 Steam 账号：' 'Multiple Steam accounts detected:') -ForegroundColor Cyan
        for ($i = 0; $i -lt $accounts.Count; $i++) {
            $a = $accounts[$i]
            $tag = if ($a.MostRecent) { Msg ' [最近登录]' ' [Most Recent]' } else { '' }
            $label = if ($a.PersonaName) { "$($a.PersonaName) ($($a.AccountName))" } elseif ($a.AccountName) { $a.AccountName } else { "SteamID3 $($a.SteamId3)" }
            Write-Host "  [$($i + 1)] $label — ID3=$($a.SteamId3)$tag"
        }
        $defaultHint = if ($recent.Count -eq 1) {
            $defIdx = $accounts.IndexOf($recent[0]) + 1
            Msg "（直接回车选 [$defIdx]）" " (press Enter for [$defIdx])"
        } else { '' }
        $choice = Read-Host ((Msg '请选择账号编号' 'Select account number') + $defaultHint)
        if ([string]::IsNullOrWhiteSpace($choice) -and $recent.Count -eq 1) {
            return $recent[0]
        }
        $sel = 0
        if (-not [int]::TryParse($choice, [ref]$sel) -or $sel -lt 1 -or $sel -gt $accounts.Count) {
            throw (Msg "无效的账号编号：$choice" "Invalid account number: $choice")
        }
        return $accounts[$sel - 1]
    }
    if ($recent.Count -eq 1) {
        return $recent[0]
    }
    throw (Msg "检测到多个 Steam 账号且无法唯一确定 MostRecent，请通过 -SteamId3 指定。" "Multiple Steam accounts found without a unique MostRecent entry; please pass -SteamId3.")
}

function Assert-SteamStopped {
    param(
        [string]$Root,
        [bool]$Interactive,
        [bool]$AllowShutdown
    )
    $procs = @(Get-Process -Name 'steam' -ErrorAction SilentlyContinue)
    if ($procs.Count -eq 0) {
        return
    }
    $shouldShutdown = $AllowShutdown
    if (-not $shouldShutdown -and $Interactive) {
        $ans = Read-Host (Msg '检测到 Steam 正在运行；继续修改前必须先退出 Steam。是否自动发送关闭请求？(Y/N)' 'Steam is currently running and must exit before localconfig.vdf can be modified. Send a graceful shutdown request? (Y/N)')
        $shouldShutdown = ($ans -match '^[Yy]')
    }
    if (-not $shouldShutdown) {
        Write-Host (Msg '错误：检测到 Steam 正在运行，已拒绝写入 localconfig.vdf（防止 Steam 退出时覆盖）。请先完全退出 Steam 后重试。' 'Error: Steam is running. Refusing to modify localconfig.vdf (Steam overwrites it on exit). Please close Steam completely and try again.') -ForegroundColor Red
        exit 2
    }
    $steamExe = Join-Path $Root 'steam.exe'
    if (-not (Test-Path -LiteralPath $steamExe -PathType Leaf)) {
        Write-Host (Msg "错误：Steam 正在运行，但未找到 '$steamExe'，无法自动关闭。请手动退出 Steam 后重试。" "Error: Steam is running, but '$steamExe' was not found. Please exit Steam manually and try again.") -ForegroundColor Red
        exit 2
    }
    Write-Host (Msg '正在请求 Steam 优雅退出...' 'Requesting Steam to shut down gracefully...') -ForegroundColor Yellow
    Start-Process -FilePath $steamExe -ArgumentList '-shutdown' | Out-Null
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    while ([DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 500
        if (@(Get-Process -Name 'steam' -ErrorAction SilentlyContinue).Count -eq 0) {
            Write-Host (Msg 'Steam 已退出。' 'Steam has exited.') -ForegroundColor Green
            return
        }
    }
    Write-Host (Msg '错误：等待 Steam 退出超时（20 秒），已中止写入。请手动完全退出 Steam 后重试。' 'Error: timed out waiting for Steam to exit (20 s). Aborting write; please close Steam manually and try again.') -ForegroundColor Red
    exit 2
}

$script:WrapPrefixPattern = '(?i)(?:"[^"]*?Play\.exe"|[^\s"]*?Play\.exe)(?:\s+--?[a-z0-9-]+)*\s+--?steam-wrap(?:\s+--?[a-z0-9-]+)*\s+--\s*'
$script:WrapPlayCapturePattern = '(?i)(?:"([^"]*?Play\.exe)"|([^\s"]*?Play\.exe))(?:\s+--?[a-z0-9-]+)*\s+--?steam-wrap(?:\s+--?[a-z0-9-]+)*\s+--\s*'

function Get-NormalizedExePath {
    param([string]$RawPath)
    if ([string]::IsNullOrWhiteSpace($RawPath)) {
        return ''
    }
    $trimmed = $RawPath.Trim()
    if ($trimmed.Length -ge 2 -and $trimmed[0] -eq '"' -and $trimmed[$trimmed.Length - 1] -eq '"') {
        $trimmed = $trimmed.Substring(1, $trimmed.Length - 2)
    }
    $trimmed = $trimmed.Replace('/', '\')
    try {
        return [System.IO.Path]::GetFullPath($trimmed)
    } catch {
        return $trimmed
    }
}

function Get-WrappedPlayExeFromLaunchOptions {
    param([string]$Current)
    if ([string]::IsNullOrWhiteSpace($Current)) {
        return $null
    }
    $m = [regex]::Match($Current, $script:WrapPlayCapturePattern)
    if (-not $m.Success) {
        return $null
    }
    if ($m.Groups[1].Success) {
        return $m.Groups[1].Value
    }
    if ($m.Groups[2].Success) {
        return $m.Groups[2].Value
    }
    return $null
}

function Write-VdfSnapshotAtomic {
    param(
        [string]$SourcePath,
        [string]$DestPath
    )
    $srcItem = Get-Item -LiteralPath $SourcePath -Force
    if ($srcItem.PSIsContainer -or ($srcItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
        throw (Msg "源 VDF 文件无效：$SourcePath" "Source VDF file is invalid: $SourcePath")
    }
    $destParent = Split-Path -Parent $DestPath
    if (-not [string]::IsNullOrWhiteSpace($destParent) -and -not (Test-Path -LiteralPath $destParent -PathType Container)) {
        New-Item -ItemType Directory -Path $destParent -Force | Out-Null
    }
    $bytes = [System.IO.File]::ReadAllBytes($SourcePath)
    $tmp = "$DestPath.snap.tmp.$PID"
    try {
        [System.IO.File]::WriteAllBytes($tmp, $bytes)
        if (Test-Path -LiteralPath $DestPath -PathType Leaf) {
            [System.IO.File]::Replace($tmp, $DestPath, [NullString]::Value)
        } else {
            Move-Item -LiteralPath $tmp -Destination $DestPath -Force
        }
    } finally {
        if (Test-Path -LiteralPath $tmp -PathType Leaf) {
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
        }
    }
}

function Restore-VdfFromSnapshotAtomic {
    param(
        [string]$SnapshotFile,
        [string]$TargetCfgPath
    )
    if (-not (Test-Path -LiteralPath $SnapshotFile -PathType Leaf)) {
        throw (Msg "未找到可用于回滚的 VDF 快照文件：$SnapshotFile" "VDF rollback snapshot not found: $SnapshotFile")
    }
    $snapItem = Get-Item -LiteralPath $SnapshotFile -Force
    if ($snapItem.PSIsContainer -or ($snapItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -or $snapItem.Length -le 0) {
        throw (Msg "VDF 快照文件无效或为空：$SnapshotFile" "VDF rollback snapshot is invalid or empty: $SnapshotFile")
    }
    $rawBytes = [System.IO.File]::ReadAllBytes($SnapshotFile)
    $snapText = [System.Text.Encoding]::UTF8.GetString($rawBytes)
    $ast = Parse-Vdf -Text $snapText
    $rootSec = Find-VdfChild -Children $ast -Key 'UserLocalConfigStore' -Kind 'section'
    if (-not $rootSec) {
        throw (Msg "VDF 快照缺少根区块 'UserLocalConfigStore'，已拒绝回滚。" "VDF snapshot is missing root section 'UserLocalConfigStore'; refusing rollback.")
    }
    $tmp = "$TargetCfgPath.v3perf.rb.tmp.$PID"
    try {
        [System.IO.File]::WriteAllBytes($tmp, $rawBytes)
        if (Test-Path -LiteralPath $TargetCfgPath -PathType Leaf) {
            [System.IO.File]::Replace($tmp, $TargetCfgPath, [NullString]::Value)
        } else {
            Move-Item -LiteralPath $tmp -Destination $TargetCfgPath -Force
        }
        $afterBytes = [System.IO.File]::ReadAllBytes($TargetCfgPath)
        $sha = [System.Security.Cryptography.SHA256]::Create()
        try {
            $expectedHash = [System.BitConverter]::ToString($sha.ComputeHash($rawBytes))
            $actualHash = [System.BitConverter]::ToString($sha.ComputeHash($afterBytes))
        } finally {
            $sha.Dispose()
        }
        if ($afterBytes.Length -ne $rawBytes.Length -or $actualHash -ne $expectedHash) {
            throw (Msg "VDF 回滚校验失败：文件内容校验不一致。" "VDF rollback verification failed: content checksum mismatch.")
        }
    } finally {
        if (Test-Path -LiteralPath $tmp -PathType Leaf) {
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
        }
    }
}

function Build-InstalledLaunchOptions {
    param(
        [string]$Current,
        [string]$TargetPlayExe
    )
    $wrapper = '"' + $TargetPlayExe + '" --steam-wrap -- '
    if ([string]::IsNullOrWhiteSpace($Current)) {
        return $wrapper + '%command%'
    }
    $m = [regex]::Match($Current, $script:WrapPrefixPattern)
    if ($m.Success) {
        $keepNoUpdate = [regex]::IsMatch($m.Value, '(?i)(?:^|\s)--?no-update(?:\s|$)')
        $newWrap = if ($keepNoUpdate) {
            '"' + $TargetPlayExe + '" --no-update --steam-wrap -- '
        } else {
            $wrapper
        }
        return $Current.Substring(0, $m.Index) + $newWrap + $Current.Substring($m.Index + $m.Length)
    }
    if ($Current.IndexOf('%command%', [System.StringComparison]::OrdinalIgnoreCase) -ge 0) {
        return $wrapper + $Current.Trim()
    }
    return $wrapper + '%command% ' + $Current.Trim()
}

function Build-UninstalledLaunchOptions {
    param([string]$Current)
    if ([string]::IsNullOrEmpty($Current)) {
        return [pscustomobject]@{ Changed = $false; Value = '' }
    }
    $m = [regex]::Match($Current, $script:WrapPrefixPattern)
    if (-not $m.Success) {
        return [pscustomobject]@{ Changed = $false; Value = $Current }
    }
    $remainder = $Current.Substring(0, $m.Index) + $Current.Substring($m.Index + $m.Length)
    if ($remainder -match '^\s*%command%\s*$') {
        $remainder = ''
    } elseif ($remainder -match '^\s*%command%\s+(.*)$') {
        $remainder = $Matches[1].Trim()
    } else {
        $remainder = $remainder.Trim()
    }
    return [pscustomobject]@{ Changed = $true; Value = $remainder }
}

function Get-CurrentLaunchOptions {
    param([string]$Text)
    $ast = Parse-Vdf -Text $Text
    $node = $null
    $path = @('UserLocalConfigStore', 'Software', 'Valve', 'Steam', 'apps', $script:AppId)
    $children = $ast
    foreach ($segment in $path) {
        $node = Find-VdfChild -Children $children -Key $segment -Kind 'section'
        if (-not $node) {
            return [pscustomobject]@{ HasValue = $false; Value = '' }
        }
        $children = $node.Children
    }
    $pair = Find-VdfChild -Children $children -Key 'LaunchOptions' -Kind 'pair'
    if (-not $pair) {
        return [pscustomobject]@{ HasValue = $false; Value = '' }
    }
    return [pscustomobject]@{ HasValue = $true; Value = $pair.Value }
}

function Set-LaunchOptionsInVdfText {
    param(
        [string]$Text,
        [string]$NewValue
    )
    $ast = Parse-Vdf -Text $Text
    $path = @('UserLocalConfigStore', 'Software', 'Valve', 'Steam', 'apps', $script:AppId)
    $nl = Get-VdfNewline -Text $Text
    $escaped = Escape-VdfString -Text $NewValue
    $quotedNew = '"' + $escaped + '"'

    $rootSec = Find-VdfChild -Children $ast -Key $path[0] -Kind 'section'
    if (-not $rootSec) {
        throw (Msg "localconfig.vdf 缺少根区块 'UserLocalConfigStore'，已拒绝修改。" "localconfig.vdf is missing root section 'UserLocalConfigStore'; refusing to modify.")
    }

    $currentSec = $rootSec
    $depthFound = 1
    for ($i = 1; $i -lt $path.Length; $i++) {
        $child = Find-VdfChild -Children $currentSec.Children -Key $path[$i] -Kind 'section'
        if (-not $child) {
            break
        }
        $currentSec = $child
        $depthFound = $i + 1
    }

    if ($depthFound -eq $path.Length) {
        $pair = Find-VdfChild -Children $currentSec.Children -Key 'LaunchOptions' -Kind 'pair'
        if ($pair) {
            $updated = $Text.Substring(0, $pair.ValueStart) + $quotedNew + $Text.Substring($pair.ValueEnd)
        } else {
            $closeIndent = Get-LineIndentAt -Text $Text -Offset $currentSec.CloseStart
            $childIndent = $closeIndent + "`t"
            $insertAt = $currentSec.CloseStart
            $lineStart = $insertAt
            while ($lineStart -gt 0 -and $Text[$lineStart - 1] -ne "`n" -and $Text[$lineStart - 1] -ne "`r") {
                $lineStart--
            }
            $inlineClose = ($Text.Substring($lineStart, $insertAt - $lineStart).Trim().Length -gt 0)
            $snippet = if ($inlineClose) {
                $nl + $childIndent + '"LaunchOptions"' + "`t`t" + $quotedNew + $nl + $closeIndent
            } else {
                $childIndent + '"LaunchOptions"' + "`t`t" + $quotedNew + $nl
            }
            $targetOffset = if ($inlineClose) { $insertAt } else { $lineStart }
            $updated = $Text.Substring(0, $targetOffset) + $snippet + $Text.Substring($targetOffset)
        }
    } else {
        $closeIndent = Get-LineIndentAt -Text $Text -Offset $currentSec.CloseStart
        $insertAt = $currentSec.CloseStart
        $lineStart = $insertAt
        while ($lineStart -gt 0 -and $Text[$lineStart - 1] -ne "`n" -and $Text[$lineStart - 1] -ne "`r") {
            $lineStart--
        }
        $inlineClose = ($Text.Substring($lineStart, $insertAt - $lineStart).Trim().Length -gt 0)
        $sb = New-Object System.Text.StringBuilder
        if ($inlineClose) { [void]$sb.Append($nl) }
        $openDepth = 0
        for ($i = $depthFound; $i -lt $path.Length; $i++) {
            $ind = $closeIndent + ("`t" * ($i - $depthFound + 1))
            [void]$sb.Append($ind + '"' + $path[$i] + '"' + $nl)
            [void]$sb.Append($ind + '{' + $nl)
            $openDepth++
        }
        $leafInd = $closeIndent + ("`t" * ($openDepth + 1))
        [void]$sb.Append($leafInd + '"LaunchOptions"' + "`t`t" + $quotedNew + $nl)
        for ($k = $openDepth; $k -ge 1; $k--) {
            $ind = $closeIndent + ("`t" * $k)
            [void]$sb.Append($ind + '}' + $nl)
        }
        if ($inlineClose) { [void]$sb.Append($closeIndent) }
        $targetOffset = if ($inlineClose) { $insertAt } else { $lineStart }
        $updated = $Text.Substring(0, $targetOffset) + $sb.ToString() + $Text.Substring($targetOffset)
    }

    # Re-parse the entire modified document before committing to disk.
    $verify = Get-CurrentLaunchOptions -Text $updated
    if (-not $verify.HasValue -or $verify.Value -ne $NewValue) {
        throw (Msg "内部校验失败：修改后的 LaunchOptions 回读不一致，已中止写入。" "Internal verification failed: updated LaunchOptions read-back mismatch; aborting write.")
    }
    return $updated
}

function Write-LocalConfigAtomic {
    param(
        [string]$Path,
        [string]$Content,
        [bool]$CreateBackup
    )
    if ($CreateBackup) {
        $bak = $Path + '.v3perf.bak'
        if (-not (Test-Path -LiteralPath $bak -PathType Leaf)) {
            Copy-Item -LiteralPath $Path -Destination $bak -Force
            Write-Host (Msg "已备份原配置：$bak" "Backed up original config: $bak") -ForegroundColor DarkGray
        }
    }
    $tmp = "$Path.v3perf.tmp.$PID"
    try {
        [System.IO.File]::WriteAllText($tmp, $Content, $script:Utf8NoBom)
        if (Test-Path -LiteralPath $Path -PathType Leaf) {
            [System.IO.File]::Replace($tmp, $Path, [NullString]::Value)
        } else {
            Move-Item -LiteralPath $tmp -Destination $Path -Force
        }
    } finally {
        if (Test-Path -LiteralPath $tmp -PathType Leaf) {
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
        }
    }
}

function Invoke-Action {
    param(
        [string]$SelectedAction,
        [bool]$Interactive
    )
    $root = Resolve-SteamRootPath -ExplicitRoot $SteamRoot
    if ([string]::IsNullOrWhiteSpace($root) -or -not (Test-Path -LiteralPath $root -PathType Container)) {
        throw (Msg "未找到 Steam 安装目录，请通过 -SteamRoot 指定。" "Steam installation directory not found; please pass -SteamRoot.")
    }
    $acct = Select-SteamAccount -Root $root -ExplicitId3 $SteamId3 -Interactive $Interactive
    $cfgPath = $acct.LocalConfig
    $bakPath = $cfgPath + '.v3perf.bak'

    if ($SelectedAction -eq 'status') {
        $text = [System.IO.File]::ReadAllText($cfgPath, [System.Text.Encoding]::UTF8)
        $cur = Get-CurrentLaunchOptions -Text $text
        $installed = $cur.HasValue -and [regex]::IsMatch($cur.Value, $script:WrapPrefixPattern)
        $statusText = if ($installed) { 'installed' } else { 'not_installed' }
        $emptyText = Msg '<空>' '<empty>'
        $noneText = Msg '<无>' '<none>'
        Write-Host (Msg "Steam 目录：$root" "Steam directory: $root")
        Write-Host (Msg "账号 SteamID3：$($acct.SteamId3)" "Account SteamID3: $($acct.SteamId3)")
        Write-Host "STATUS=$statusText"
        Write-Host (Msg "当前 LaunchOptions：$(if ($cur.HasValue -and $cur.Value) { $cur.Value } else { $emptyText })" "Current LaunchOptions: $(if ($cur.HasValue -and $cur.Value) { $cur.Value } else { $emptyText })")
        Write-Host (Msg "备份文件：$(if (Test-Path -LiteralPath $bakPath -PathType Leaf) { $bakPath } else { $noneText })" "Backup file: $(if (Test-Path -LiteralPath $bakPath -PathType Leaf) { $bakPath } else { $noneText })")
        return
    }

    if ($SelectedAction -ne 'install' -and -not [string]::IsNullOrWhiteSpace($OnlyIfCurrentMatches)) {
        throw (Msg "参数 -OnlyIfCurrentMatches 仅支持与 -Action install 配合使用。" "Parameter -OnlyIfCurrentMatches is only valid with -Action install.")
    }

    if ($SelectedAction -eq 'rollback') {
        if (-not $SkipSteamCheck) {
            Assert-SteamStopped -Root $root -Interactive $Interactive -AllowShutdown $ForceShutdown.IsPresent
        }
        $explicitSnap = -not [string]::IsNullOrWhiteSpace($SnapshotPath)
        $snapFile = if ($explicitSnap) {
            [System.IO.Path]::GetFullPath($SnapshotPath.Trim())
        } else {
            $cfgPath + '.v3switch.snap'
        }
        Restore-VdfFromSnapshotAtomic -SnapshotFile $snapFile -TargetCfgPath $cfgPath
        if (-not $explicitSnap -and (Test-Path -LiteralPath $snapFile -PathType Leaf)) {
            Remove-Item -LiteralPath $snapFile -Force -ErrorAction SilentlyContinue
        }
        Write-Host (Msg '已从切换前快照原子回滚 localconfig.vdf！' 'Atomically rolled back localconfig.vdf from pre-switch snapshot!') -ForegroundColor Green
        Write-Host (Msg "账号 SteamID3：$($acct.SteamId3)" "Account SteamID3: $($acct.SteamId3)")
        Write-Host "ROLLED_BACK=$cfgPath"
        return
    }

    $resolvedPlay = ''
    if ($SelectedAction -eq 'install') {
        # Resolve Play.exe before stopping Steam so missing binaries fail fast.
        $resolvedPlay = Resolve-PlayExePath -ExplicitPlayExe $PlayExe -ResolvedSteamRoot $root
    }

    if (-not $SkipSteamCheck) {
        Assert-SteamStopped -Root $root -Interactive $Interactive -AllowShutdown $ForceShutdown.IsPresent
    }

    $text = [System.IO.File]::ReadAllText($cfgPath, [System.Text.Encoding]::UTF8)
    $cur = Get-CurrentLaunchOptions -Text $text

    if ($SelectedAction -eq 'install') {
        if (-not [string]::IsNullOrWhiteSpace($OnlyIfCurrentMatches)) {
            $wrappedPlay = Get-WrappedPlayExeFromLaunchOptions -Current $cur.Value
            if ([string]::IsNullOrWhiteSpace($wrappedPlay)) {
                Write-Host (Msg '当前未启用 Steam 一键启动包装，按 -OnlyIfCurrentMatches 策略跳过写入。' 'Steam launch wrapper is not currently enabled; skipping update due to -OnlyIfCurrentMatches.') -ForegroundColor Yellow
                Write-Host 'SKIPPED=not_installed'
                return
            }
            $normCurrent = Get-NormalizedExePath -RawPath $wrappedPlay
            $normExpected = Get-NormalizedExePath -RawPath $OnlyIfCurrentMatches
            $normTarget = Get-NormalizedExePath -RawPath $resolvedPlay
            if (-not [string]::Equals($normCurrent, $normExpected, [System.StringComparison]::OrdinalIgnoreCase)) {
                $candidateVal = Build-InstalledLaunchOptions -Current $cur.Value -TargetPlayExe $resolvedPlay
                if ([string]::Equals($normCurrent, $normTarget, [System.StringComparison]::OrdinalIgnoreCase) -and
                    $cur.HasValue -and $cur.Value -eq $candidateVal) {
                    Write-Host (Msg 'Steam 一键启动已指向目标路径且无需重复修改（幂等）。' 'Steam one-click launch already targets the new Play.exe (no changes needed).') -ForegroundColor Green
                    Write-Host "LaunchOptions=$candidateVal"
                    return
                }
                Write-Host (Msg "当前启动路径（$normCurrent）与 -OnlyIfCurrentMatches（$normExpected）不匹配，已跳过写入。" "Current wrapped Play.exe ($normCurrent) does not match -OnlyIfCurrentMatches ($normExpected); skipping update.") -ForegroundColor Yellow
                Write-Host 'SKIPPED=mismatch'
                return
            }
        }

        $newVal = Build-InstalledLaunchOptions -Current $cur.Value -TargetPlayExe $resolvedPlay
        if ($cur.HasValue -and $cur.Value -eq $newVal) {
            Write-Host (Msg 'Steam 一键启动已配置且无需重复修改（幂等）。' 'Steam one-click launch is already configured (no changes needed).') -ForegroundColor Green
            Write-Host "LaunchOptions=$newVal"
            return
        }
        $updated = Set-LaunchOptionsInVdfText -Text $text -NewValue $newVal
        $snapFile = if (-not [string]::IsNullOrWhiteSpace($SnapshotPath)) {
            [System.IO.Path]::GetFullPath($SnapshotPath.Trim())
        } else {
            $cfgPath + '.v3switch.snap'
        }
        Write-VdfSnapshotAtomic -SourcePath $cfgPath -DestPath $snapFile
        try {
            Write-LocalConfigAtomic -Path $cfgPath -Content $updated -CreateBackup $true
            $readBackText = [System.IO.File]::ReadAllText($cfgPath, [System.Text.Encoding]::UTF8)
            $readBack = Get-CurrentLaunchOptions -Text $readBackText
            if (-not $readBack.HasValue -or $readBack.Value -ne $newVal) {
                throw (Msg '写入后回读 localconfig.vdf 校验失败。' 'Post-write localconfig.vdf read-back verification failed.')
            }
        } catch {
            try {
                Restore-VdfFromSnapshotAtomic -SnapshotFile $snapFile -TargetCfgPath $cfgPath
            } catch {
            }
            throw
        }
        $playDirName = Split-Path -Leaf (Split-Path -Parent $resolvedPlay)
        if ([string]::IsNullOrWhiteSpace($playDirName)) { $playDirName = 'Play.exe' }
        Write-Host (Msg '已成功配置 Victoria 3 (AppID 529340) Steam 一键启动！' 'Successfully configured Victoria 3 (AppID 529340) Steam one-click launch!') -ForegroundColor Green
        Write-Host (Msg "账号 SteamID3：$($acct.SteamId3)" "Account SteamID3: $($acct.SteamId3)")
        Write-Host "LaunchOptions=$newVal"
        Write-Host "SNAPSHOT=$snapFile"
        Write-Host (Msg "提示：现在可直接从 Steam 点「开始游戏」启动（含后台静默自动更新）。如需关闭自动更新，请在启动项的 -- 之前添加 --no-update（例如 `"...Play.exe`" --no-update --steam-wrap -- %command%），或在 $playDirName\update_config.txt 写入 auto_update=off。" "Tip: You can now launch directly from Steam with silent background auto-updates. To disable auto-update, place --no-update BEFORE -- (e.g. `"...Play.exe`" --no-update --steam-wrap -- %command%), or set auto_update=off in $playDirName\update_config.txt.") -ForegroundColor Cyan
        return
    }

    if ($SelectedAction -eq 'uninstall') {
        $res = Build-UninstalledLaunchOptions -Current $cur.Value
        if (-not $res.Changed) {
            Write-Host (Msg '未检测到 Steam 一键启动包装，无需卸载。' 'No Steam launch wrapper detected; nothing to uninstall.') -ForegroundColor Yellow
            return
        }
        $updated = Set-LaunchOptionsInVdfText -Text $text -NewValue $res.Value
        Write-LocalConfigAtomic -Path $cfgPath -Content $updated -CreateBackup $false
        $emptyText = Msg '<空>' '<empty>'
        Write-Host (Msg '已成功卸载 Steam 一键启动包装并还原原参数！' 'Successfully removed the Steam launch wrapper and restored original options!') -ForegroundColor Green
        Write-Host (Msg "账号 SteamID3：$($acct.SteamId3)" "Account SteamID3: $($acct.SteamId3)")
        Write-Host "LaunchOptions=$(if ($res.Value) { $res.Value } else { $emptyText })"
        return
    }
}

try {
    $isInteractive = ($Action -eq 'menu')
    if ($isInteractive) {
        Write-Host (Msg '=== Victoria 3 Performance Improvement — Steam 一键启动配置 ===' '=== Victoria 3 Performance Improvement - Steam Launch Setup ===') -ForegroundColor Cyan
        Write-Host (Msg '  [1] 安装 / 更新 Steam 一键启动项（推荐）' '  [1] Install / update Steam launch option (recommended)')
        Write-Host (Msg '  [2] 查看当前配置状态' '  [2] Show current status')
        Write-Host (Msg '  [3] 卸载一键启动项并还原原参数' '  [3] Uninstall wrapper and restore original options')
        Write-Host (Msg '  [0] 退出' '  [0] Exit')
        $pick = Read-Host (Msg '请输入选项编号 [1]' 'Select an option [1]')
        if ([string]::IsNullOrWhiteSpace($pick)) { $pick = '1' }
        switch ($pick.Trim()) {
            '1' { Invoke-Action -SelectedAction 'install' -Interactive $true }
            '2' { Invoke-Action -SelectedAction 'status' -Interactive $true }
            '3' { Invoke-Action -SelectedAction 'uninstall' -Interactive $true }
            '0' { exit 0 }
            default { throw (Msg "无效选项：$pick" "Invalid option: $pick") }
        }
    } else {
        Invoke-Action -SelectedAction $Action -Interactive $false
    }
} catch {
    Write-Host ((Msg '错误：' 'Error: ') + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
