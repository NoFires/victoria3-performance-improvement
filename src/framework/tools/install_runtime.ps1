param(
    [ValidateSet('menu', 'install', 'uninstall', 'status')]
    [string]$Action = 'menu',
    [string]$GameDir = ''
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$BundleRoot = Split-Path -Parent $ScriptDir
$FrameworkDllName = 'v3mod_framework.dll'
$VersionDllName = 'version.dll'
$ReceiptRel = 'V3ModFramework\install_receipt.json'
$SteamCmdZh = (-join [char[]]@(0x8BBE, 0x7F6E)) + 'Steam' + (-join [char[]]@(0x4E00, 0x952E, 0x542F, 0x52A8)) + '.cmd'
$OfficialPluginIds = @('v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics')
$ReleaseManifestFiles = @(
    'version.dll',
    'V3Performance\Play.exe',
    'V3Performance\V3TaskQueue.dll',
    'V3Performance\V3ModFramework.dll',
    'V3Performance\content_packs\v3mf.settings\gui\V3MFSettings.gui',
    'V3Performance\content_packs\v3mf.settings\localization\english\v3mf_settings_l_english.yml',
    'V3Performance\content_packs\v3mf.settings\localization\simp_chinese\v3mf_settings_l_simp_chinese.yml',
    "V3Performance\$SteamCmdZh",
    'V3Performance\Setup_Steam_Launch.cmd',
    'V3Performance\setup_steam_launch.ps1'
)
foreach ($pluginId in $OfficialPluginIds) {
    $ReleaseManifestFiles += "V3Performance\plugins\$pluginId\$pluginId.dll"
    $ReleaseManifestFiles += "V3Performance\plugins\$pluginId\plugin.json"
}
# Exact 14 reserved DLL filenames (case-insensitive) synchronized across all tools.
$ReservedChainNames = @(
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

function Test-V3PerformanceInstalled {
    param([string]$V3pDir)
    return (Test-Path -LiteralPath (Join-Path $V3pDir 'V3TaskQueue.dll') -PathType Leaf) -or
           (Test-Path -LiteralPath (Join-Path $V3pDir 'V3Performance.dll') -PathType Leaf) -or
           (Test-Path -LiteralPath (Join-Path $V3pDir 'Play.exe') -PathType Leaf)
}

function Get-ReleaseManifestAudit {
    param([string]$BinDir)
    $present = 0
    $missing = @()
    foreach ($rel in $ReleaseManifestFiles) {
        if (Test-Path -LiteralPath (Join-Path $BinDir $rel) -PathType Leaf) {
            $present += 1
        } else {
            $missing += $rel
        }
    }
    return [pscustomobject]@{
        Total   = $ReleaseManifestFiles.Count
        Present = $present
        Missing = $missing
    }
}

function Test-SafeChainPartnerName {
    param([string]$Name)
    if ([string]::IsNullOrWhiteSpace($Name) -or $Name.Trim() -ne $Name -or $Name.Length -le 4 -or $Name.Length -gt 128) {
        return $false
    }
    if ($Name.Contains('..') -or $Name.IndexOfAny([char[]]@('\', '/', ':', '*', '?', '"', '<', '>', '|')) -ge 0) {
        return $false
    }
    foreach ($ch in $Name.ToCharArray()) {
        if ([int]$ch -lt 0x20) {
            return $false
        }
    }
    if (-not $Name.EndsWith('.dll', [StringComparison]::OrdinalIgnoreCase)) {
        return $false
    }
    foreach ($reserved in $ReservedChainNames) {
        if ($Name.Equals($reserved, [StringComparison]::OrdinalIgnoreCase)) {
            return $false
        }
    }
    return $true
}

function Find-Vic3GameDir {
    param([string]$ExplicitDir)
    if ($ExplicitDir -and (Test-Path -LiteralPath (Join-Path $ExplicitDir 'binaries\victoria3.exe'))) {
        return (Resolve-Path -LiteralPath $ExplicitDir).Path
    }
    $candidates = @(
        'D:\SteamLibrary\steamapps\common\Victoria 3',
        'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3',
        'C:\Program Files\Steam\steamapps\common\Victoria 3',
        'E:\SteamLibrary\steamapps\common\Victoria 3',
        'F:\SteamLibrary\steamapps\common\Victoria 3'
    )
    try {
        $steamReg = Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue
        if ($steamReg -and $steamReg.SteamPath) {
            $sp = $steamReg.SteamPath -replace '/', '\'
            $candidates = @((Join-Path $sp 'steamapps\common\Victoria 3')) + $candidates
            $vdf = Join-Path $sp 'steamapps\libraryfolders.vdf'
            if (Test-Path -LiteralPath $vdf) {
                $lines = Get-Content -LiteralPath $vdf -Encoding UTF8 -ErrorAction SilentlyContinue
                foreach ($ln in $lines) {
                    if ($ln -match '"path"\s+"([^"]+)"') {
                        $lib = $Matches[1] -replace '\\\\', '\'
                        $candidates += (Join-Path $lib 'steamapps\common\Victoria 3')
                    }
                }
            }
        }
    } catch {}

    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $c 'binaries\victoria3.exe')) {
            return (Resolve-Path -LiteralPath $c).Path
        }
    }
    return ''
}

function Get-FileSha256Lower {
    param([string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Test-Vic3Running {
    $proc = Get-Process -Name 'victoria3' -ErrorAction SilentlyContinue
    return ($null -ne $proc)
}

function Show-FrameworkStatus {
    param([string]$TargetGameDir)
    $bin = Join-Path $TargetGameDir 'binaries'
    $v3pDir = Join-Path $bin 'V3Performance'
    $hasTaskQueue = Test-Path -LiteralPath (Join-Path $v3pDir 'V3TaskQueue.dll') -PathType Leaf
    $hasV3P = Test-V3PerformanceInstalled -V3pDir $v3pDir
    $receiptPath = Join-Path $bin $ReceiptRel
    $bundled = Test-Path -LiteralPath (Join-Path $v3pDir 'V3ModFramework.dll') -PathType Leaf
    $hasLegacyHostDll = Test-Path -LiteralPath (Join-Path $bin $FrameworkDllName) -PathType Leaf
    $hasLegacyDir = Test-Path -LiteralPath (Join-Path $bin 'V3ModFramework') -PathType Container
    $audit = Get-ReleaseManifestAudit -BinDir $bin
    $branchFile = Join-Path $TargetGameDir 'caligula_branch.txt'
    $ver = if (Test-Path -LiteralPath $branchFile) { (Get-Content -LiteralPath $branchFile -TotalCount 1).Trim() } else { 'unknown' }

    Write-Host "------------------------------------------------------------" -ForegroundColor Cyan
    Write-Host " 游戏目录       : $TargetGameDir"
    Write-Host " 游戏分支版本   : $ver"
    Write-Host " V3TaskQueue    : $(if ($hasTaskQueue) { '已就绪 (binaries\V3Performance\V3TaskQueue.dll)' } else { '未检测到' })"
    Write-Host " V3Performance  : $(if ($bundled) { '已安装 (内置宿主)' } elseif ($hasV3P) { '已安装 (旧版结构，将使用 chain_dll.txt 无损链式共存)' } else { '未检测到 (将使用独立 version.dll 代理模式)' })"
    if ($bundled) {
        Write-Host " 标准发行清单   : $($audit.Present) / $($audit.Total) 项已就位" -ForegroundColor $(if ($audit.Missing.Count -eq 0) { 'Green' } else { 'Yellow' })
        if ($audit.Missing.Count -gt 0) {
            Write-Host " 缺失清单项     : $($audit.Missing -join ', ')" -ForegroundColor Yellow
        }
        Write-Host " V3ModFramework : 随 V3Performance 标准运行包一体安装和更新" -ForegroundColor Green
        if ($hasLegacyDir -or $hasLegacyHostDll -or (Test-Path -LiteralPath $receiptPath)) {
            Write-Host " [提示] 检测到旧 binaries\V3ModFramework 或 v3mod_framework.dll 与内置宿主并存，请运行 v3mf_manager.py migrate 迁移并在迁移后重新审核 trust/ 授权。" -ForegroundColor Yellow
        }
    } elseif (Test-Path -LiteralPath $receiptPath) {
        $rcp = Get-Content -LiteralPath $receiptPath -Raw -Encoding UTF8 | ConvertFrom-Json
        Write-Host " V3ModFramework : 已安装 (模式=$($rcp.mode), 时间=$($rcp.installed_at))" -ForegroundColor Green
    } else {
        Write-Host " V3ModFramework : 未安装" -ForegroundColor Yellow
    }
    Write-Host "------------------------------------------------------------" -ForegroundColor Cyan
}

function Install-V3MF {
    param([string]$TargetGameDir)
    if (Test-Vic3Running) {
        throw "检测到 victoria3.exe 正在运行，请先关闭游戏后再安装！"
    }
    $bin = Join-Path $TargetGameDir 'binaries'
    if (-not (Test-Path -LiteralPath $bin)) {
        throw "未找到 binaries 目录: $bin"
    }
    $fwDir = Join-Path $bin 'V3ModFramework'
    $v3pDir = Join-Path $bin 'V3Performance'
    if (Test-Path -LiteralPath (Join-Path $v3pDir 'V3ModFramework.dll') -PathType Leaf) {
        $audit = Get-ReleaseManifestAudit -BinDir $bin
        Write-Host "检测到内置宿主 V3Performance\V3ModFramework.dll，禁止写入第二宿主 v3mod_framework.dll。" -ForegroundColor Yellow
        Write-Host "标准发行清单完整度: $($audit.Present) / $($audit.Total) 项。请随 V3Performance 标准包更新；若存在旧 V3ModFramework 目录请运行 v3mf_manager.py migrate。"
        return
    }
    $pluginsDir = Join-Path $fwDir 'plugins'
    New-Item -ItemType Directory -Force -Path $pluginsDir | Out-Null

    $iniPath = Join-Path $fwDir 'framework.ini'
    $receiptPath = Join-Path $fwDir 'install_receipt.json'
    $prevReceipt = $null
    if (Test-Path -LiteralPath $receiptPath) {
        try { $prevReceipt = Get-Content -LiteralPath $receiptPath -Raw -Encoding UTF8 | ConvertFrom-Json } catch {}
    }

    $hasV3P = Test-V3PerformanceInstalled -V3pDir $v3pDir

    $srcChainDll = Join-Path $BundleRoot "bin\$FrameworkDllName"
    $srcProxyDll = Join-Path $BundleRoot "bin\$VersionDllName"
    if (-not (Test-Path -LiteralPath $srcChainDll)) { $srcChainDll = Join-Path $BundleRoot "dist\$FrameworkDllName" }
    if (-not (Test-Path -LiteralPath $srcProxyDll)) { $srcProxyDll = Join-Path $BundleRoot "dist\$VersionDllName" }

    $nowIso = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)

    if ($hasV3P) {
        if (-not (Test-Path -LiteralPath $srcChainDll)) {
            throw "安装包中缺少 $srcChainDll"
        }
        $dstDll = Join-Path $bin $FrameworkDllName
        Copy-Item -LiteralPath $srcChainDll -Destination $dstDll -Force

        $chainTxt = Join-Path $v3pDir 'chain_dll.txt'
        $hadChain = Test-Path -LiteralPath $chainTxt
        $prevVal = if ($hadChain) { (Get-Content -LiteralPath $chainTxt -Raw -Encoding UTF8).Trim() } else { '' }

        if ($prevReceipt -and $prevReceipt.mode -eq 'chain') {
            $origHadChain = [bool]$prevReceipt.had_chain_dll_txt
            $origChainVal = [string]$prevReceipt.previous_chain_dll_txt
        } else {
            $origHadChain = $hadChain
            $origChainVal = $prevVal
        }

        $nextDll = ''
        if ($prevVal -and (Test-SafeChainPartnerName -Name $prevVal)) {
            $nextDll = $prevVal
        }

        if (-not (Test-Path -LiteralPath $iniPath)) {
            $iniContent = "; V3ModFramework 默认配置文件`r`n[general]`r`nenabled = true`r`nlog_level = info`r`nconsole = false`r`n`r`n[chain]`r`nnext_dll = $nextDll`r`n`r`n[plugins]`r`ndisabled = `r`n"
            [System.IO.File]::WriteAllText($iniPath, $iniContent, $utf8NoBom)
        }
        [System.IO.File]::WriteAllText($chainTxt, "$FrameworkDllName`n", $utf8NoBom)

        $receiptObj = [ordered]@{
            schema_version         = 1
            mode                   = 'chain'
            installed_at           = $nowIso
            game_dir               = $TargetGameDir
            installed_dll          = $dstDll
            installed_dll_name     = $FrameworkDllName
            installed_dll_sha256   = (Get-FileSha256Lower $dstDll)
            had_chain_dll_txt      = $origHadChain
            previous_chain_dll_txt = $origChainVal
            chained_next_dll       = $nextDll
        }
        [System.IO.File]::WriteAllText($receiptPath, (($receiptObj | ConvertTo-Json -Depth 4) + "`n"), $utf8NoBom)
        Write-Host "[成功] 已按 V3Performance 链式共存模式完成安装（未修改 V3Performance 任何原有文件）！" -ForegroundColor Green
    } else {
        if (-not (Test-Path -LiteralPath $srcProxyDll)) {
            throw "安装包中缺少 $srcProxyDll"
        }
        $dstVer = Join-Path $bin $VersionDllName
        $backedUp = $false
        $backupName = ''
        $nextDll = ''

        if ($prevReceipt -and $prevReceipt.mode -eq 'standalone') {
            $backedUp = [bool]$prevReceipt.backed_up_version_orig
            $backupName = [string]$prevReceipt.backup_version_orig_name
            $nextDll = [string]$prevReceipt.chained_next_dll
        } elseif (Test-Path -LiteralPath $dstVer) {
            $origCandidate = Join-Path $bin 'version_orig.dll'
            if (Test-Path -LiteralPath $origCandidate) {
                $ts = (Get-Date).ToUniversalTime().ToString('yyyyMMddHHmmss')
                $origCandidate = Join-Path $bin "version_orig.bak_$ts.dll"
            }
            Move-Item -LiteralPath $dstVer -Destination $origCandidate -Force
            $backedUp = $true
            $backupName = Split-Path -Leaf $origCandidate
            $nextDll = $backupName
        }

        Copy-Item -LiteralPath $srcProxyDll -Destination $dstVer -Force
        if (-not (Test-Path -LiteralPath $iniPath)) {
            $iniContent = "; V3ModFramework 默认配置文件`r`n[general]`r`nenabled = true`r`nlog_level = info`r`nconsole = false`r`n`r`n[chain]`r`nnext_dll = $nextDll`r`n`r`n[plugins]`r`ndisabled = `r`n"
            [System.IO.File]::WriteAllText($iniPath, $iniContent, $utf8NoBom)
        }

        $receiptObj = [ordered]@{
            schema_version           = 1
            mode                     = 'standalone'
            installed_at             = $nowIso
            game_dir                 = $TargetGameDir
            installed_dll            = $dstVer
            installed_dll_name       = $VersionDllName
            installed_dll_sha256     = (Get-FileSha256Lower $dstVer)
            backed_up_version_orig   = $backedUp
            backup_version_orig_name = $backupName
            chained_next_dll         = $nextDll
        }
        [System.IO.File]::WriteAllText($receiptPath, (($receiptObj | ConvertTo-Json -Depth 4) + "`n"), $utf8NoBom)
        Write-Host "[成功] 已按独立 version.dll 代理模式完成安装！" -ForegroundColor Green
    }
}

function Uninstall-V3MF {
    param([string]$TargetGameDir)
    if (Test-Vic3Running) {
        throw "检测到 victoria3.exe 正在运行，请先关闭游戏后再卸载！"
    }
    $bin = Join-Path $TargetGameDir 'binaries'
    $fwDir = Join-Path $bin 'V3ModFramework'
    $receiptPath = Join-Path $bin $ReceiptRel
    if (-not (Test-Path -LiteralPath $receiptPath)) {
        throw "未找到安装收据 $receiptPath，无需卸载或非本安装器部署。"
    }
    $rcp = Get-Content -LiteralPath $receiptPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)

    if ($rcp.mode -eq 'chain') {
        $dstDll = Join-Path $bin $FrameworkDllName
        if (Test-Path -LiteralPath $dstDll) { Remove-Item -LiteralPath $dstDll -Force }
        $chainTxt = Join-Path $bin 'V3Performance\chain_dll.txt'
        if ($rcp.had_chain_dll_txt -and $rcp.previous_chain_dll_txt) {
            [System.IO.File]::WriteAllText($chainTxt, "$($rcp.previous_chain_dll_txt)`n", $utf8NoBom)
        } elseif (Test-Path -LiteralPath $chainTxt) {
            $cur = (Get-Content -LiteralPath $chainTxt -Raw -Encoding UTF8).Trim()
            if ($cur.ToLowerInvariant() -eq $FrameworkDllName.ToLowerInvariant()) {
                Remove-Item -LiteralPath $chainTxt -Force
            }
        }
    } elseif ($rcp.mode -eq 'standalone') {
        $dstVer = Join-Path $bin $VersionDllName
        if (Test-Path -LiteralPath $dstVer) { Remove-Item -LiteralPath $dstVer -Force }
        if ($rcp.backed_up_version_orig -and $rcp.backup_version_orig_name) {
            $bak = Join-Path $bin $rcp.backup_version_orig_name
            if (Test-Path -LiteralPath $bak) {
                Move-Item -LiteralPath $bak -Destination $dstVer -Force
            }
        }
    }

    Remove-Item -LiteralPath $receiptPath -Force
    Write-Host "[成功] 已无痕卸载 V3ModFramework 宿主并还原原有配置（保留 V3ModFramework\plugins 与日志供备份）！" -ForegroundColor Green
}

$ResolvedGameDir = Find-Vic3GameDir -ExplicitDir $GameDir
if (-not $ResolvedGameDir -and $Action -eq 'menu') {
    Write-Host "未能自动定位 Steam 版《维多利亚 3》目录。" -ForegroundColor Yellow
    $inputDir = Read-Host "请粘贴含有 binaries\victoria3.exe 的 Victoria 3 根目录路径"
    $ResolvedGameDir = Find-Vic3GameDir -ExplicitDir $inputDir.Trim('"')
}
if (-not $ResolvedGameDir) {
    throw "无法找到有效的 Victoria 3 游戏目录（需包含 binaries\victoria3.exe）。"
}

if ($Action -eq 'status') {
    Show-FrameworkStatus -TargetGameDir $ResolvedGameDir
    exit 0
}
if ($Action -eq 'install') {
    Install-V3MF -TargetGameDir $ResolvedGameDir
    exit 0
}
if ($Action -eq 'uninstall') {
    Uninstall-V3MF -TargetGameDir $ResolvedGameDir
    exit 0
}

while ($true) {
    Write-Host ""
    Write-Host "================ V3ModFramework 免 Python 一键安装器 ================" -ForegroundColor Cyan
    Show-FrameworkStatus -TargetGameDir $ResolvedGameDir
    Write-Host "  [1] 一键安装 / 更新框架（自动识别 V3Performance 内置宿主或链式共存）"
    Write-Host "  [2] 一键无痕卸载还原"
    Write-Host "  [0] 退出"
    $choice = Read-Host "请输入数字选项 [0-2]"
    switch ($choice.Trim()) {
        '1' { Install-V3MF -TargetGameDir $ResolvedGameDir }
        '2' { Uninstall-V3MF -TargetGameDir $ResolvedGameDir }
        '0' { exit 0 }
        default { Write-Host "无效选项，请重新输入。" -ForegroundColor Yellow }
    }
}
