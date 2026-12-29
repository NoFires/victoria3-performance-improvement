<div align="center">

# V3 Performance

**简体中文** | [English](README.en.md)

**《维多利亚 3》`1.15.3` 原生运行时性能优化补丁（Windows x64）**  
*Native Windows x64 runtime scheduler, smart Speed-5 render pacing, and engine optimizer for Victoria 3 `1.15.3`*

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#安装与使用)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

[实测成绩](#实测性能提升) · [安装与使用](#安装与使用) · [报错排查与日志反馈](#报错排查与日志反馈) · [优化一览](#核心优化一览) · [更新日志](docs/CHANGELOG.md) · [开发者指南](#开发者指南) · [贡献指南](docs/CONTRIBUTING.md)

</div>

---

面向 Steam 正版《维多利亚 3》`1.15.3`（Windows x64）的轻量原生性能优化模块，**同时支持单机与多人联机**。通过 MinHook 在游戏运行时优化线程调度、五速渲染、联机校验与模拟计算，减少后期大型 Mod 存档的周结算卡顿。

单机五组存档五速提速 **`1.43×–2.80×`**（CPU 周期 **`-23%–46%`**，*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* 周峰值 **`109.96 → 15.91 s` / `6.91×`**），`v0.5.0` *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* 1878 单机 60 天达 **`3.06×`**（`156.53 → 51.17 s`）；异构双机联机 20 分钟实测中，笔记本客机达 **`2.85×`**（较 `v0.4.4` **`1.54×`**，`check6` **`4.32×`**），台式机房主达 **`1.96×`**（较 `v0.4.4` **`1.40×`**，`check6` **`3.30×`**），并修复原版 `0xdde080` 联机多核竞态，客机连续零失步提升 **`3.2×`** 至 **`3,323/3,323` 刻（19.4 分钟）**。

## 实测性能提升

### v0.5.0 单机与多人联机实测

| 场景与端 | 基线 → `v0.5.0` | 加速比 | 关键校验 / 同步说明 |
|---|---:|---:|---|
| **1878 · 单机 60 天**（*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*，含 Wave 3） | `156.53 → 51.17 s`（`1.173 d/s`） | **3.06×**（较 `v0.4.2` `55.26 s` 再快 `7.4%`） | `11,158/11,158` 影子零误差，265 MB 存档逐字节一致 |
| **1878 · 联机客机**（14C/20T 笔记本，20 分钟，`951.75 d`） | `0.253 → 0.7205 d/s` | **2.85×**（较 `v0.4.4` `0.469 d/s` **`+53.6% / 1.54×`**） | `check6` `589.4 → 136.4 ms`（**`4.32×`**）；连续零失步 `1,038 → 3,323/3,323` 刻（**`3.2×`** / `19.4 min`） |
| **1878 · 联机房主**（8C/16T 台式机，20 分钟，`1,452.50 d`） | `0.579 → 1.1328 d/s` | **1.96×**（较 `v0.4.4` `0.808 d/s` **`+40.2% / 1.40×`**） | `check6` `223.6 → 67.8 ms`（**`3.30×`**）；主跑至 `1500.5 s` 零失步（随客机 `tick=3324` 后记 `oos=1/1534.8s`） |

`infra_sync_fix` 彻底根除原版 `1.15.3` `0xdde080` 联机多核竞态触发的 `4:Counters` (`travel_connection`) OOS；第 `21.6` 分钟（`tick=3324` / `1881.1.10`）出现一次后期 `[0:RANDOM_COUNT]` 分叉，如实记录待后续排查。[完整数据](docs/RESULTS.md#v050-联机与单机实测)

### v0.4.3 五速实测

| 存档与 Mod | 总耗时（秒） | 加速比 | 推进速度（天/秒） | 周结算日均耗时（秒） | 周结算日峰值（秒） | CPU 周期变化 |
|---|---:|---:|---:|---:|---:|---:|
| **1836 · 纯净原版**<br>无 Mod，8 年 | `458.64 → 314.30` | **1.46×** | `6.37 → 9.29` | `0.286 → 0.227` | `0.818 → 0.718` | — |
| **1878 · 多人联机档**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*，单机回放 270 天 | `418.52 → 261.36` | **1.60×** | `0.65 → 1.03` | `3.594 → 2.277` | `5.217 → 3.722` | — |

### 五组 120 天实测

在同一台电脑上使用 DX11，对比未优化原版基线与默认配置。每个存档跳过首月预热，从次月 1 日起连续测试 **120 个游戏日**（前三组半年自动存档，后两组每月自动存档）。**前三组（`1894`、`1902`、`1920`）为正式 Release `v0.5.0` 实测；后两组（`1878`、`2009`）因跨日环境漂移暂保留原 `v0.4.1` 同基线配对**，待后续同分支/同版本补测。

下表按 **原版 → 优化版** 列出数据。1894 年的轻量档来自大不列颠战役。1878 年的多人联机档来自 *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* 联机战役，本次测的是单机回放速度。

<!-- benchmarks:start -->

| 存档与 Mod | 总耗时（秒） | 加速比 | 推进速度（天/秒） | 周结算日均耗时（秒） | 周结算日峰值（秒） | CPU 周期变化 |
|---|---:|---:|---:|---:|---:|---:|
| **1894 · 轻量档**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `26.78 → 17.22` | **1.55×** | `4.48 → 6.97` | `0.483 → 0.350` | `0.568 → 0.437` | **-23.6%** |
| **1902 · 多线战争档**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `34.26 → 21.70` | **1.58×** | `3.50 → 5.53` | `0.598 → 0.418` | `0.653 → 0.467` | **-29.9%** |
| **1920 · 大型 Mod 后期档**<br>*[工业与财富 / Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)* | `50.99 → 35.60` | **1.43×** | `2.35 → 3.37` | `1.070 → 0.790` | `1.405 → 0.962` | **-22.9%** |
| **1878 · 多人联机档**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* | `258.41 → 115.45` | **2.24×** | `0.46 → 1.04` | `4.912 → 2.148` | `6.928 → 3.463` | **-45.6%** |
| **2009 · 现代剧本档**<br>*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* | `297.05 → 105.92` | **2.80×** | `0.40 → 1.13` | `14.102 → 3.869` | `109.960 → 15.911` | **-33.1%** |

<!-- benchmarks:end -->

五组模拟结果均一致，1894 和 2009 两组的存档状态在归一化后也一致。[完整数据与长期测试](docs/RESULTS.md) · [测试方法与复现条件](docs/BENCHMARKING.md)

## 优化原则

- **不改玩法规则**。保持原有的 AI 决策、经济计算和随机事件规则。
- **不破坏存档兼容性**。游戏版本和 Mod 配置相同时，启用补丁可读取原有存档，停用后也能继续游玩启用期间保存的进度。
- **不显著降低画面质量**。允许轻微视觉差异，地图、战场和界面上的关键信息应保持清晰。单机五速无操作时会降低刷新频率，操作或暂停时恢复。

补丁通过 `Play.exe` 启用，仅在运行时生效，不改写游戏原文件或已有存档。游戏版本校验失败时，`Play.exe` 会提示原因并退出。运行时核心挂钩校验失败时，补丁会撤销该批优化。

## 安装与使用

适用于 **Steam 版《维多利亚 3》1.15.3，Windows x64**。退出游戏和 Paradox 启动器。在 Steam 库右键游戏，选择「管理 → 浏览本地文件」，打开含有 `victoria3.exe` 的 `binaries` 文件夹。

> [!IMPORTANT]
> **先看目录，再解压。已有 `version.dll` 时不要覆盖。** 如果看到 `V3Performance`、`plugins\V3PerformanceLoader.dll` 或 `version_orig.dll`，先看[升级与卸载](#升级与卸载)。不清楚文件来自哪里时，保留原件，先查原安装包的说明。

### 选哪一种

**发布页只提供一份标准 ZIP，已内置链式转发。** 普通插件版需从源码构建。每次只装一种，表中路径均从 `binaries` 开始。

| 你的情况 | 选择 | `version.dll` 怎么处理 |
|---|---|---|
| 首次安装，目录里没有 `version.dll` | [标准版](#标准版) · 发布页下载 | 放入本项目的 `version.dll` |
| 已有可信的 `version.dll`，没有可用的插件加载工具，且原组件允许改名和稍后加载 | [标准版（内置链式转发）](#链式转发) · 同一份发布包 | 将原件改名为 `version_orig.dll`（或在 `V3Performance\chain_dll.txt` 写自定义单行 `.dll` 文件名），再放入本项目文件 |
| 已有可信的 `version.dll`，并且现有工具支持在游戏启动时加载指定插件 | [普通插件版](#普通插件版) · 从源码构建 | 原名和位置不变 |

仅凭文件名无法判断组件支持哪种方式。若它必须保留原名且无法加载普通插件，请维持现状。

### 标准版

1. 从 [GitHub Releases](https://github.com/NoFires/victoria3-performance-improvement/releases) 下载标准 ZIP（例如 `V3Performance-v0.5.0-win64-v3-1.15.3.zip`）和同一版本的 `SHA256SUMS.txt`。按[校验说明](docs/TROUBLESHOOTING.md#核对下载与安装)核对 ZIP。
2. 先解压到游戏目录外。把包里的 `version.dll` 和整个 `V3Performance` 文件夹复制到 `binaries`。如果提示替换或合并，取消操作并检查已有文件。
3. 对照下面的目录。标准包共 6 个文件，`victoria3.exe` 是游戏原有文件。确认无误后直接看[启动与验证](#启动与验证)。

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll
└── V3Performance\
    ├── Play.exe
    ├── V3Performance.dll
    ├── V3Scheduler.dll
    ├── V3TaskQueue.dll
    └── V3Memory.dll
```

### 链式转发

若 `binaries\` 中已有可信且允许改名和延迟初始化的第三方 `version.dll`，**无需下载第二个包或额外安装器**。先关闭游戏并在游戏目录外备份原件与配置：

1. **最简方法（推荐）**：把游戏 `binaries\` 里原有的第三方 `version.dll` 改名为 **`version_orig.dll`**，然后直接解压本单 ZIP（放入本包的 `version.dll` 和 `V3Performance\`），无需安装器或任何额外配置即可共存（源码部署也可用 `./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll`）。
2. **自定义文件名**：如果不想叫 `version_orig.dll`（或该名已被占），在 `binaries\V3Performance\chain_dll.txt` 里写一行你改后的 `.dll` 文件名（例如 `my_loader.dll`，UTF-8，自动忽略空行与 `#` 注释；不得含路径分隔符、`..`，也不得与本项目文件或 `steam_api64.dll` 同名），即可按自定义名加载。
3. **直启/更新与插件说明**：即使不走 `Play.exe` 直接从 Steam 启动原版，或未来游戏更新版本，我们的 `version.dll` 仍会继续代为转发改名后的第三方 DLL（`V3Performance.dll` 仍严格校验 `1.15.3`，不会强行加载不兼容的优化模块）；若第三方加载器原生支持 `plugins\` 目录，也仍可通过源码构建 `-Plugin`（`plugins\V3PerformanceLoader.dll`）。

### 普通插件版

确认已有工具能在 `victoria3.exe` 启动早期加载 `plugins\V3PerformanceLoader.dll`，并保持加载到游戏退出。按[插件版说明](docs/CONTRIBUTING.md#已有第三方-versiondll-时使用插件入口)从源码构建，使用 `-Plugin` 部署，再按该工具的说明启用插件。保留同次构建的 `dist` 和 `dist-plugin` 供卸载。标准 ZIP 不含此插件。

### 启动与验证

保持 Steam 运行，双击 **`binaries\V3Performance\Play.exe`**。若出现 Paradox 启动器，选择播放集并在 15 分钟内进入游戏。

打开 `V3Performance\v3perf_error.log`，按 `timestamp_utc` 找到这次启动。所有方式都应在同一条记录中看到 **`stage=runtime` 和 `reason=session_active`**。普通插件版还要在该记录中看到 `bootstrap=plugin_entry`。启用链式转发时，另查相同 `pid` 的 `stage=version_chain` 记录（正常为 `reason=chain_ready` 或零导出组件的 `reason=chain_loaded_no_overrides`），并在游戏内确认原组件的功能。

- **启动参数**　v0.4.3 默认通过 Steam 启动，等同 `Play.exe --steam`。`--launcher` 或 `--dowser` 打开 Paradox 启动器，未指定模式的参数也传给它。Steam 链接不接受参数，`--steam` 后还有参数时可选择保留参数直启或取消。
- **跳过启动器**　`Play.exe --direct` 或 `--quick` 沿用已有 Mod 配置，例如 `Play.exe --direct -continuelastsave`。读档前请核对播放集和 DLC。
- **临时停用优化**　退出游戏和启动器，确认 Steam 启动项未调用 `Play.exe`，游戏没有继承 `V3PERF_ACTIVE=1`。距上次运行 `Play.exe` 超过 15 分钟后从 Steam 库启动。检查本次日志没有新增 `session_active`，单看 `launcher_platform=steam` 无法判断。若存在 `version_orig.dll` 或 `V3Performance\chain_dll.txt`，代理仍会加载并转发原组件。

### 升级与卸载

先退出游戏和启动器，备份日志。升级或切换时，**先用原来的方式卸载，再安装新包**。源码版请在重新构建前用旧构建卸载。

| 目前安装的版本 | 如何移除 |
|---|---|
| 标准版 | 对照原包，只移走上图中本项目的 6 个文件。若使用链式转发，同时移走自己创建的 `chain_dll.txt`（如有），再把 `version_orig.dll`（或自定义文件名）改回 `version.dll`。用源码脚本部署的，按[贡献指南](docs/CONTRIBUTING.md#常用命令)用匹配构建卸载（脚本会自动还原原组件）。 |
| 普通插件版 | 在原构建目录按[插件版说明](docs/CONTRIBUTING.md#已有第三方-versiondll-时使用插件入口)用 `-Plugin -Uninstall` 卸载。保留第三方 `version.dll` 和其他插件。 |

卸载后若 `V3Performance` 里只剩日志，请将日志移到别处保存，再移走空目录，再部署标准版或普通插件版。还有不认识的文件时，请先查明来源。

## 报错排查与日志反馈

打开 `<Victoria 3>\binaries\V3Performance\v3perf_error.log`，搜索 `reason` 并对照下表。如果游戏目录不可写，请查看 `%TEMP%\v3perf_error.log`。

| 日志中的 `reason` / 现象 | 含义与自查方式 |
|---|---|
| `smart_app_control_blocked`（`0xc0e90002` / Win32 `4551`、`577`） | Windows 11 智能应用控制拦截了 DLL。请核对下载来源和 Windows 安全中心的保护历史记录。 |
| `dll_corrupt_or_blocked` | 检查 `version.dll` 和 `V3Performance\` 下的 4 个核心 DLL 是否缺失、为空或被隔离。核对日志中的文件名、大小和 SHA-256。按原安装方式修复，勿混用不同入口的文件。 |
| `exe_not_found` | 检查解压时是否多套了一层目录。`Play.exe` 的上级目录应包含 `victoria3.exe`。 |
| `version_dll_missing`（旧版） | 先确认安装方式。仅标准版从匹配的标准包补回缺失的 `version.dll`。其他版本请查原安装包和备份。 |
| `chain_config_invalid` 或 `partner_*`（链式转发） | 检查 `V3Performance\chain_dll.txt` 格式（单行安全 `.dll` 文件名、UTF-8、无路径或保留名）及对应文件是否存在、可加载；转发失败不会阻断 `V3Performance` 启动。 |
| `armed_token_invalid_or_expired` | `Play.exe` 写入的限时启动授权令牌（有效期 15 分钟）已过期或损坏，重新双击 `Play.exe` 启动即可。 |
| `size_mismatch` / `sha256_mismatch` | 本机 `victoria3.exe` 与 Steam 正版 `1.15.3` 不一致（如其他小版本、测试分支、非 Steam 版或已改写 EXE）。 |
| `open_failed` / `hash_failed` | 检查 `victoria3.exe` 的读取权限和文件占用情况，关闭占用程序后重试。 |
| `prepare_*` / `mh_*` | 游戏启动后运行时签名校验或钩子挂载失败，可能与其他注入工具/覆盖层冲突。 |
| Steam 请求后没有出现游戏或启动器 | `ok_steam_uri` 只表示系统接收了请求。先确认没有游戏在启动，再试 `Play.exe --direct`。也可用 `Play.exe --launcher` 直接调用 Paradox 启动器。 |

参阅[详细排错指南](docs/TROUBLESHOOTING.md)。如果仍无法解决，请在 [GitHub Issues](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md) 描述复现步骤，附上发生时间和脱敏后的相关日志片段。未生成日志时请注明。

<details>
<summary>日志记录内容与轮转方式</summary>

从 `v0.4.2` 起，`v3perf_error.log` 会记录启动过程、优化计数、前 14 天及最慢 8 天的耗时、界面与引擎报错、联机不同步和掉线事件。游玩时每 60 秒记录一次，卡顿达到 1.5 秒或发生联机异常时立即写入。日志自动隐藏 Windows 用户名和 SteamID，超过 2 MiB 后轮转为 `v3perf_error.prev.log`。

</details>

## 常见问题（FAQ）

<details>
<summary><b>弹窗报「V3Memory.dll 没有被指定在 Windows 上运行（0xc0e90002）」或双击 Play.exe 没反应怎么办？</b></summary>

先检查解压目录和 DLL 是否完整，再查看[日志中的错误原因](#报错排查与日志反馈)。`0xc0e90002` 通常与 Windows 11 智能应用控制有关。若启动失败且弹窗提供直启选项，可选择直接启动，或运行 `Play.exe --direct`。

</details>

<details>
<summary><b>五速画面会不会卡？点击菜单或暂停会不会延迟？</b></summary>

单机五速下，开局前 4 天过后，若没有操作，渲染间隔通常为 50 ms，模拟负载较高时可增至 150 ms，静态界面数据每个游戏日刷新一次。移动鼠标、点击、滚动、按键、打开面板、暂停或切回 1～4 速时，恢复原生帧率和完整界面刷新。`v0.5.0` 在多人联机五速空闲下另启用纯墙钟 `50 ms`（20 Hz）渲染与界面跳遍历（`V3PERF_MP_PACE_MS`，设 `0` 关闭或在 `[25, 100]` ms 调节，不碰网络轮询，操作/命令变更 `<1 ms` 恢复）。

| 环境变量 | 用途 | 范围 | 默认值 |
|---|---|---|---|
| `V3PERF_PACE_MS` | 基础渲染间隔 | 0～100 ms | 50 ms |
| `V3PERF_PACE_MAX_MS` | 高负载时的间隔上限 | 50～250 ms | 150 ms |
| `V3PERF_GUI_TICKS` | 静态界面刷新间隔 | 1～8 tick | 4 tick |

</details>

<details>
<summary><b>兼容大型 Mod 与多人联机吗？</b></summary>

- **常规 Mod**：已测试 *[工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)*、*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*、*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)*、*[海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* 和 *[铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)*。改写游戏 EXE 的 Mod 可能无法通过版本校验。
- **多人联机**。同时支持单机与多人联机加速；建议房主和所有客户端安装同一份 `v0.5.0` 正式包，并保持游戏版本与 Mod 顺序一致。15 项确定性与本地渲染优化已统一开放 `role <= 2`（单机、客机、房主均生效），`migration_direct_lookup` 仍限单机。`v0.5.0` 异构双机 *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* 1878 20 分钟实测中，客机达 **`0.7205 d/s`**（较初始基线 `0.253 d/s` **`2.85×`**，较 `v0.4.4` `0.469 d/s` **`+53.6% / 1.54×`**，`check6` **`589.4 → 136.4 ms` / `4.32×`**），房主达 **`1.1328 d/s`**（较初始基线 `0.579 d/s` **`1.96×`**，较 `v0.4.4` `0.808 d/s` **`+40.2% / 1.40×`**，`check6` **`223.6 → 67.8 ms` / `3.30×`**；主跑至 `1500.5 s` 零失步、随客机 `tick=3324` 后记 `oos=1/1534.8s`）；`infra_sync_fix` 根除原版 `4:Counters` (`travel_connection`) OOS，连续零失步提升 **`3.2×`** 至 **`3,323/3,323` 刻（`831` 天 / `19.4` 分钟）**，第 `21.6` 分钟（`tick=3324` / `1881.1.10`）出现一次后期 `[0:RANDOM_COUNT]` 分叉待排查。详见 [实测结果](docs/RESULTS.md)。

</details>

<details>
<summary><b>为什么内存占用变化不大？</b></summary>

DX11 下，显卡驱动、地形和加载缓冲占用了大量内存。当前版本保留原有模型和贴图预算，实测内存占用下降约 0.1%～2.0%。

</details>

## 核心优化一览

`v0.5.0` 只发布一份正式包（已内置链式转发）。照常运行 `Play.exe` 即可。除[原有掩码](native/scheduling/features.hpp)中的 **27 项生产特性** 外，还会按当前角色自动启用下列优化，无需设置环境变量：

- **OOS 校验无锁加速（`oos_checksum_fast`）**：`0x3e4b180` 跳过全局读写锁并内联 2B Fletcher-16，`0x3de69f0` 小包展开加 `4096 B` 分块折叠（保留 `0xffff`），双钩均为零栈帧叶函数，客机 `check6_ms` 由 `589.4 ms` 降至 **`136.4 ms`**（`4.32×`），房主 `223.6 → 67.8 ms`（`3.30×`），顺带加速二进制存档序列化。
- **Wave 3 自治投资并行（`invest_priority_fast`）**：拦截 `0x166b2d0`（随 `queue_eval_fast` 启用，避让 `wall_profile`），`64–512` 州大国并行预计算、按原序严格串行消费 PRNG 并提交；单机 VC 1878 60 天由 `55.26 s` 降至 **`51.17 s`**（较原版 **`3.06×`**）。
- **联机安全空闲 GUI/渲染墙钟节流**：仅对 `mp_role == 1 || 2` 五速空闲启用 `50 ms`（20 Hz）渲染与界面跳遍历，输入/焦点/命令变更 `<1 ms` 即时唤醒（不影响网络收包与锁步）。
- **`UpdateStateTrades` (`0xda4650`) 原地零拷贝**：`simulate_flag==1` 路径改用 32B 栈快照与 RAII 还原（84% 命中），消除堆上 `GoodsMap` 深拷贝释放，并清理热路径无效 `emutls` 与诊断锁开销。
- **原版 `0xdde080` 联机竞态修复（`infra_sync_fix`）**：仅在联机将 `CTickTask_UpdateStateInfrastructure` 切为确定性串行位 `2`（零速度损耗、单机完全透传），根除异构核数下必现的 `4:Counters` (`travel_connection`) OOS。
- **混合核与笔记本调度**：自动禁用 Win11 EcoQoS 节流、兼容闲置核心停放，并在混合 P+E 核 CPU 上免配置自动追加推荐 `-taskthreads`（纯原版直启零介入；同构 CPU 不修改）；帧限器 `0x0682060` 高频自旋时定期让核。
- **经济与就业无状态热路径**（随 `market_delta_fast` / `pop_qual_fast` 启用，100% 逐位等价、单机联机均生效）：`goods_price_fast`（`0x148b030`/`148b170`/`148a380`/`148a570`）与 `employment_commit_fast`（`jobs` `0xa39bd0`、`support` `0xe79b80`、`dependents` `0xe709e0`、便携 SSE2 `erase_id` `0x95b640`）。
- **造船队列**。单机、房主和客户端均在每次遍历中去重，复用本次刷新的舰船统计。
- **军事编队**。单机、房主和客户端均在并行任务结束后统一排序待更新区域。
- **进房重建**。仅房主在其他玩家加入时复用战斗单位修正计算中的查表工作，减少本地状态重建开销。

正式包保留运行摘要，不启用 M3A 的 ZIP 压缩与网络传输实验，不采集原始编队样本或实验计时数据。[架构说明](docs/ARCHITECTURE.md)列出原有特性位与五项自动优化的适用条件。

| 类别 | 特性标识 | 优化内容 |
|---|---|---|
| **建造队列与周结算** | `queue_eval_fast` | 直击中后期及大型 Mod 每周建造队列与投资池校验的 `O(K × Q²)` 重复扫描；用 O(1) 队列计数索引、跨国投资分桶索引与无提示快路径缓存重复合法性查询，大幅压低过周峰值卡顿（如 *[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* 周峰值 `109.96 s → 15.91 s`），同时 100% 保持原版建造顺序与模拟结果 |
| | `construction_grain` | 细分建造队列并行粒度，避免超长建造队列集中在少数工作线程形成长尾，不改变作业数与归并顺序 |
| **渲染与调度** | `smart_pace`、`adaptive_pace` | 单机无操作五速自适应渲染节流（含重 tick 持续节流与开局 4 天确定性宽限期）、主/会话线程双向事件唤醒，操作/暂停 `< 1 ms` 即时恢复 |
| | `gui_update_skip` | 无操作五速期间按每日节拍跳过重复 UI 控件树重算（不删任何画面/3D 模型，操作、焦点切换或脏标记变化当帧即刷新） |
| | `yield_fast_skip`、`release_short_label` | 跳过 11 处无效自愿让锁构造，消除短标签堆分配 |
| | `wait` | 按本机 `PAUSE` 耗时自适应校准任务等待轮询间隔 |
| | `V3Scheduler.dll`、`V3Memory.dll` | 动态提示 Windows 将忙线程调度至可用物理核（不改硬亲和性）；启用 mimalloc 按需提交与平滑回收延迟 |
| **经济与贸易** | `state_trades_fast` | 州贸易更新作用域内对只读市场贸易条约与商品成本查询启用线程本地缓存，退出作用域立即按代失效 |
| | `market_delta_fast` | 零堆分配内联市场商品增量评估，复用未变商品中间项并严格复现原版定点数溢出与裁剪语义 |
| | `pricing_grain`、`market_grain` | 细分州价格与市场更新并行粒度，不改变作业数与归并顺序 |
| **人口与政治** | `migration_commit_fast`、`migration_direct_lookup`、`copy_slots` | 经济迁移提交批处理与零拷贝直查，消除内循环双份哈希表分配、拷贝与逐州重复提交开销 |
| | `pop_set_fast` | 为利益集团与政治运动人口集合移除维护精确影子索引，将 `O(N)` 线性扫描优化为 `O(1)` 原位尾交换并保持完全一致顺序 |
| | `cnpm_fast` | 文化/政治运动生成评估的并行化与线程状态安全绑定，保持确定性归并顺序 |
| | `pop_qual_fast` | 人口职业资格转移快路径，避免逐职业重复查询与拆分乘法 |
| **AI 与寻路** | `astar_fast`、`supply_astar_fast` | 陆海补给与路径双套 A* 寻路世代标记数组、州通行缓存、`UpdateAI` 只读阶段补给路线缓存与精确堆比较 |
| | `diplomacy_fast`、`fast_isqrt` | 消除外交动作筛选中的临时表分配，提供 MXCSR 精确 SSE2 整数开方 |
| | `modifiers` | 细分修正节点并行粒度，不改变作业数与归并顺序 |
| **地图、交互与存档** | `map_diorama_opt` | 镜头远高于可视高度或处于实时战争迷雾时延后不可见实体同步，拉近即恢复 |
| | `marker_diff_fast` | 平坦标记数组等长无重叠且字节完全一致时直接短路 |
| | `military_gui_cache` | 对 4 处未缓存军事编队只读 GUI 查询启用零堆分配线程本地缓存，命令或选择变化时立即失效 |
| | `compact_save` | 预估压缩存档总长以降低写入期间的多余缓冲区扩容峰值 |

- **启动自检与只读诊断（`v0.4.2`）**：`Play.exe` 启动前预检全部 5 个 DLL（含 Smart App Control 识别）并在启动异常时提供一键直启回退；内置 `mp_gui_diag` 只读遥测自动记录过周耗时拆解、卡顿峰值及 GUI/联机错误到 `v3perf_error.log`，零玩法改动、不计入上述 27 项特性位。

<details>
<summary><b>查看发布包文件清单</b></summary>

| 文件 | 作用 |
|---|---|
| `version.dll` | 转发 17 个系统版本查询导出。按游戏继承的激活标记或有效的一次性凭证加载优化模块 |
| `V3Performance/Play.exe` | 校验游戏版本、标准包的 5 个 DLL 及存在时的插件入口，按启动模式请求 Steam、调用 Paradox 启动器或直启游戏 |
| `V3Performance/V3Performance.dll` | 二次校验游戏版本、加载玩家配置并协调采样调度 |
| `V3Performance/V3Scheduler.dll` | 动态匹配活跃线程与物理核心（Windows 首选处理器提示） |
| `V3Performance/V3TaskQueue.dll` | 运行时 MinHook 签名校验、原有特性位与按角色启用的五项优化 |
| `V3Performance/V3Memory.dll` | 配置 mimalloc 按需提交及回收延迟 |

</details>

## 开发者指南

### 文档导航

| 文档 | 内容说明 |
|---|---|
| [排错指南](docs/TROUBLESHOOTING.md) | 启动、激活、卡顿、闪退和联机问题 |
| [基准测试指南](docs/BENCHMARKING.md) | 各场景的输入要求、可复现范围与校验方法 |
| [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) | 贡献指南、三项核心要求、环境搭建、测试命令与新增优化的标准流程 |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 模块加载链、27 项生产特性位表、已淘汰实验复盘、诊断系统与离线测试矩阵 |
| [docs/ENGINE_RE_NOTES.md](docs/ENGINE_RE_NOTES.md) | Victoria 3 `1.15.3` 关键 RVA / 结构偏移 / ABI / 锁顺序、已排除陷阱与基准口径 |
| [docs/ROADMAP_SPECS.md](docs/ROADMAP_SPECS.md) | 后续优化与联机方案（`W8-INV-SCORE`、`M2`、`M3A`、`M3B`）及各自的评审状态 |
| [docs/RESULTS.md](docs/RESULTS.md) | 五组 120 天实测、[百年稳定性与已知差异](docs/RESULTS.md#百年稳定性测试与已知差异)、历史记录 |

### 项目目录

- [native/](native/) 存放引擎优化源码和 C++ 单测。构建与部署使用根目录的 [build.ps1](build.ps1) 和 [deploy.ps1](deploy.ps1)。
- [scripts/](scripts/) 存放基准、对比和诊断工具，[tests/](tests/) 存放 Python 单测和 PowerShell 部署测试。
- [docs/](docs/) 存放中文指南与实验记录，[docs/en/](docs/en/) 提供英文版。私人存档、原始日志和本机配置只放在 Git 忽略的 `.local/`。

<details>
<summary><b>展开源码构建、测试复现与 Victoria 3 1.15.3 RVA 清单</b></summary>

### 源码构建与部署

Windows x64、MSYS2 UCRT64（`g++` 13+，C++20）、PowerShell、Python 3.11+。以下为**初装**示例。升级前请先按[贡献指南](docs/CONTRIBUTING.md#常用命令)使用匹配旧版的 `dist` 卸载，再重新构建。

```powershell
# 仅开发诊断时先运行 ./build.ps1 -TaskTiming，正式版必须最后构建
./build.ps1
python -B -m unittest tests.bootstrap
# 关闭游戏后部署，替换为实际目录
./deploy.ps1 -GameDir '<Victoria 3>\binaries'
```

### 测试与基准复现

```powershell
python -m pip install psutil
python -B -m unittest
```

离线单测无需游戏存档。实机基准需要[指定存档](docs/save/README.md)和配套 Mod。公开脚本的 1878 档测量窗口为 60 天，尚无 2009 档入口。见[复现条件与 1894 档命令](docs/BENCHMARKING.md)。

> 独立的离线人口批处理内核（`native/pop_batch.hpp`）目前仅用于算法验证，未接入游戏运行时。

### 引擎 RVA 证据（Victoria 3 `1.15.3`）

- **目标文件**：Steam Windows x64 `victoria3.exe`（`100,431,480` 字节）
- **SHA-256**：`e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`
- **静态基址**：`0x140000000`（所有地址均为 RVA，不可跨游戏版本直接沿用）

| RVA | 对应特性 / 说明 |
|---|---|
| `0x23DC8B0`、`0xF9ECF0`、`0x1097C70`、`0x6C2360` | `smart_pace`、`adaptive_pace`：五速自适应渲染节流、主/会话事件唤醒与开局 96 小时（4 天）确定性宽限期 |
| `0x38CFE00`、`0x38D6550` | `gui_update_skip`：无操作五速按 `V3PERF_GUI_TICKS`（默认 4 tick = 24 游戏小时）跳过冗余控件树遍历 |
| `0x147BB50`、`0x147BE00` | `release_short_label`、`yield_fast_skip`：短标签零分配与 11 处自愿让锁快跳 |
| `0x237D440` | `wait`：自适应 `PAUSE` 间隔的任务等待 |
| `0x1592910`、`0x996AD0`、`0x15997F0`、`0x15D40F0` | `copy_slots`、`migration_direct_lookup`、`migration_commit_fast`：经济迁移临时表零拷贝直查与提交快路径 |
| `0xCBEE30`、`0xCBE060`、`0xCC14C0`、`0x165C4C0`、`0x16E1E40` | `astar_fast`、`supply_astar_fast`：双套 A* 世代标记数组、`UpdateAI` 作用域持续通行缓存与补给路线缓存 |
| `0xDE08E0`、`0x941960`、`0xDD6260`、`0x10434D0`、`0xC89450` | `state_trades_fast`、`market_delta_fast`：州贸易作用域查询缓存与零堆分配市场增量快路径 |
| `0x918E00`、`0x8F78F0`、`0xDDA1C0`、`0x1867BA0`、`0x8C60A0`、`0x9649B0`、`0x8F72B0` | `queue_eval_fast`：建造队列与投资池评估 O(1) 计数索引、跨国投资分桶索引与无提示快路径 |
| `0xE5C1F0`、`0xE5D210`、`0xFB4C60`、`0xFB4E10`、`0xE65B10`、`0xE65CD0` | `cnpm_fast`、`pop_set_fast`：政治运动生成并行评估与利益集团/运动人口集合 `O(1)` 移除索引 |
| `0xE83730` | `pop_qual_fast`：人口职业资格转移快路径 |
| `0x17B3E40`、`0x3E5F330` | `diplomacy_fast`、`fast_isqrt`：外交条件零分配快路径与 MXCSR 精确 SSE2 开方 |
| `0x15B96B0`、`0x14B0CA0`、`0x14B0F00`、`0x99B360`、`0x99C180`–`0x99CD60` | `modifiers`、`pricing_grain`、`market_grain`、`construction_grain`：细分并行粒度 |
| `0x84BEF0` | `compact_save`：压缩存档缓冲区预留优化 |
| `0x282A600`、`0x28A3EC0`、`0x28B81A0` | `map_diorama_opt`：零模型损失远景/迷雾实体休眠 |
| `0x25404A0` 等 59 处 | `marker_diff_fast`：平坦 `u32`/`u64` 标记差集短路 |
| `0x1A86640`/`720`/`810`/`AA0`、`0x2314460`、`0x231B270` | `military_gui_cache`：4 处军事 GUI 只读查询线程本地缓存 |

### 致谢与参考

- 调度等待与分配策略参考 [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris)（已按《维多利亚 3》`1.15.3` 独立复核实现）。
- 运行时钩子库：[MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4)。

</details>

## 许可协议

运行 `Play.exe --licenses` 可查看项目及第三方许可全文，无需启动游戏。

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](LICENSE)（基于行为约束的源码可用协议，规定了「No Capture」使用条款，非 OSI 开源协议）。`third_party/minhook` 保留原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
