<div align="center">

# V3 Performance

**简体中文** | [English](README.en.md)

**《维多利亚 3》性能优化补丁与统一原生 Mod 框架**

Steam 版 `1.15.3` · Windows x64

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#安装与使用)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

**[在 Steam 创意工坊订阅《引擎性能优化》](https://steamcommunity.com/sharedfiles/filedetails/?id=3865560872&l=schinese)**，帮助更多遇到后期卡顿的玩家找到这款 Mod。<br>
订阅不会自动安装补丁。请[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)并按[安装指南](#安装与使用)手动安装。

[原生 Mod 开发](#原生-mod-开发) · [实测成绩](#实测性能提升) · [报错排查与日志反馈](#报错排查与日志反馈) · [优化一览](#核心优化一览) · [更新日志](docs/CHANGELOG.md) · [开发者指南](#开发者指南) · [贡献指南](docs/CONTRIBUTING.md)

</div>

---

从 `v0.5.5` 起，安装一次 **V3 Performance** 即可使用引擎优化和原生 Mod 框架。只想加快游戏速度的玩家无需安装任何插件。

- **性能优化**　加快建造、投资、贸易、人口和战争动员计算，缩短后期每周结算的等待时间，降低 16 GB 电脑的内存峰值。支持单机与多人联机。
- **原生 Mod 框架**　内置的 [V3ModFramework](src/framework/README.md) 让多个兼容的 DLL 插件共用同一个加载入口。框架按依赖顺序加载插件，Mod 作者可以用 C 或 C++ 注册命令、安排主线程任务，并在插件之间共享服务。

> [!IMPORTANT]
> **v0.6.0 安装与升级提示**
> - **升级方式**　`v0.5.4–v0.5.7` 标准版可自动升级：旧更新器直接换入新版 `Play.exe` 后，下次启动会自动补齐全部 20 个文件并清理旧版退役 DLL；断网时安全跳过，不影响游玩。手动覆盖 `v0.1.0–v0.5.3` 时，文件齐备后会自动离线清理旧版文件。
> - **第三方原生插件**　首次使用或升级后，请先在[插件管理器](src/framework/README.md#授权与解除隔离)审核授权。框架默认扫描 `binaries\V3Performance\plugins\` 和旧目录 `binaries\V3ModFramework\plugins\`。若需扫描已启用 Mod 的 `native\` 目录，在 `framework.ini` 的 `[discovery]` 节设置 `scan_enabled_mods=1`。只加载可信插件。
> - **自动更新**　标准版的 `Play.exe` 默认在后台检查更新，游戏退出后安装。普通插件版跳过标准包自动更新。**联机时请保持所有玩家的补丁和插件版本一致。**
> - **画面防撕裂**：建议在游戏图形设置中开启 **垂直同步（VSync）**，避免五速与操作切换高帧率时出现画面撕裂。
> - **双语 Steam 一键启动**：包内附带 `设置Steam一键启动.cmd` 与 `Setup_Steam_Launch.cmd`，可自动备份并配置或还原 Steam 启动项。

从 `v0.6.0` 起，五个内置性能插件随包提供（共 **20 个文件**），与第三方插件共用同一套公共插件接口。`V3PERF_MOD_FRAMEWORK=0` 或 `framework.ini` 的 `[general] enabled=0` 仅禁用第三方原生插件；内置插件可在 `[plugins]` 中[逐个启停](docs/TROUBLESHOOTING.md#内置与第三方插件设置)，诊断默认关闭、按需开启。仅有内置插件或普通工坊 Mod 时完全保持原版界面与校验码（`c055`），隐藏[模组设置](src/framework/README.md#启用模组设置)。下方历史基准来自标注的对应版本。

**首次安装请先看[安装指南](#安装与使用)**。如果 `binaries` 里已有 `version.dll`，请保留原件。安装后用 `V3Performance\Play.exe`（或运行一键启动脚本配置 Steam 直接启动）进入游戏。

## 实测性能提升

### v0.5.0 单机与多人联机实测

**单机五速**下，五组存档各跑 120 天，推进速度达到原版的 **1.43×–4.97×**，CPU 周期减少 **22.9%–61.2%**。其中 1878 年档的玩家分配、2009 年档的 Mod 版本与基线不同。2009 年存档的周结算日平均耗时从 **14.10 秒降到 1.76 秒**。[查看五组对照](#五组-120-天实测)

下表使用同一份 1878 年的 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 存档。联机按各端平均推进速度比较，原版取早期 50.25 个游戏日，`v0.5.0` 取各端约 20 分钟的完整窗口，含失步后数据。首次计数分歧前的共同 830.5 天内，客机为 **0.7139 天/秒**，房主为 **1.0421 天/秒**。`check6` 只计每三个游戏日执行一次的同步校验，耗时与 `v0.4.4` 对比。

| 场景与测量窗口 | 原版 → `v0.5.0` | 相对原版 | 与早期补丁对比 | 存档校验与联机同步 |
|---|---:|---:|---|---|
| **单机五速** · 60 天<br>启用 Wave 3 | 156.53 → 51.17 秒<br>0.383 → 1.173 天/秒 | **3.06×** | `v0.4.2` 用时 55.26 秒<br>耗时再降 **7.4%** | 11,158/11,158 次影子校验一致。排除 66 处海战提示标记后，265 MB 存档逐字节一致 |
| **笔记本客机**（14 核 20 线程）<br>951.75 天，用时 1,321.00 秒 | 0.253 → 0.7205 天/秒 | **2.85×** | `v0.4.4` 为 0.469 天/秒<br>**1.54×**（+53.6%） | `check6` 由 589.4 降至 136.4 毫秒（**4.32×**）。连续同步从 1,038 刻延长到 3,323 刻（**3.2×**，19.4 分钟） |
| **台式机房主**（8 核 16 线程）<br>1,452.50 天，用时 1,282.26 秒 | 0.579 → 1.1328 天/秒 | **1.96×** | `v0.4.4` 为 0.808 天/秒<br>**1.40×**（+40.2%） | `check6` 由 223.6 降至 67.8 毫秒（**3.30×**）。运行至 1,500.5 秒时未记录失步，1,534.8 秒时记录首次失步 |

本轮未再出现 `4:Counters` 失步。双方前 3,323 刻保持同步（约 831 个游戏日），第 3,324 刻出现 `RANDOM_COUNT` 失步。[查看逐项耗时、存档校验和同步记录](docs/RESULTS.md#v050-联机与单机实测)

### 五组 120 天实测

同一台电脑、DX11、默认配置。每组跳过首月预热，连续测量 120 个游戏日。前三组每半年自动存档，后两组每月自动存档。表中按 **原版 → `v0.5.0`** 列出数据。

1894 年是大不列颠战役。1878 年使用联机存档做单机回放。

<!-- benchmarks:start -->

| 存档与 Mod | 总耗时（秒） | 加速比 | 推进速度（天/秒） | 周结算日均耗时（秒） | 周结算日峰值（秒） | CPU 周期变化 |
|---|---:|---:|---:|---:|---:|---:|
| **1894 · 轻量档**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `26.78 → 17.22` | **1.55×** | `4.48 → 6.97` | `0.483 → 0.350` | `0.568 → 0.437` | **-23.6%** |
| **1902 · 多线战争档**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `34.26 → 21.70` | **1.58×** | `3.50 → 5.53` | `0.598 → 0.418` | `0.653 → 0.467` | **-29.9%** |
| **1920 · 大型 Mod 后期档**<br>*[工业与财富 / Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)* | `50.99 → 35.60` | **1.43×** | `2.35 → 3.37` | `1.070 → 0.790` | `1.405 → 0.962` | **-22.9%** |
| **1878 · 多人联机档**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* | `258.41 → 100.43` | **2.57×** | `0.46 → 1.19` | `4.912 → 1.858` | `6.928 → 3.365` | **-49.6%** |
| **2009 · 现代剧本档**<br>*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* | `297.05 → 59.78` | **4.97×** | `0.40 → 2.01` | `14.102 → 1.762` | `109.960 → 2.602` | **-61.2%** |

<!-- benchmarks:end -->

五组均沿用原版基线。1878 年的玩家分配和 2009 年的 Mod 内容有变化。[完整数据与校验范围](docs/RESULTS.md#五组-120-天实测) · [复现方法](docs/BENCHMARKING.md) · [百年测试](docs/RESULTS.md#百年稳定性测试与已知差异)

### v0.4.3 五速实测

| 存档与 Mod | 总耗时（秒） | 加速比 | 推进速度（天/秒） | 周结算日均耗时（秒） | 周结算日峰值（秒） | CPU 周期变化 |
|---|---:|---:|---:|---:|---:|---:|
| **1836 · 纯净原版**<br>无 Mod，8 年 | `458.64 → 314.30` | **1.46×** | `6.37 → 9.29` | `0.286 → 0.227` | `0.818 → 0.718` | — |
| **1878 · 多人联机档**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*，单机回放 270 天 | `418.52 → 261.36` | **1.60×** | `0.65 → 1.03` | `3.594 → 2.277` | `5.217 → 3.722` | — |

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

1. 打开[最新发布页](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)，在 **Assets** 下下载以 `V3Performance-` 开头的 ZIP 和同一版本的 `SHA256SUMS.txt`。跳过两个 `Source code` 源码包，按[校验说明](docs/TROUBLESHOOTING.md#核对下载与安装)核对 ZIP。
2. 先解压到游戏目录外。把包里的 `version.dll` 和整个 `V3Performance` 文件夹复制到 `binaries`。如果提示替换或合并，取消操作并检查已有文件。
3. **`v0.6.0` 标准包（20 个文件）** 的目录如下。`victoria3.exe` 是游戏原有文件。五个内置性能插件各含一个 DLL 和一份 `plugin.json`。按原包核对后直接看[启动与验证](#启动与验证)。

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll
└── V3Performance\
    ├── Play.exe
    ├── V3TaskQueue.dll
    ├── V3ModFramework.dll
    ├── plugins\
    │   ├── v3_scheduler\     v3_scheduler.dll + plugin.json
    │   ├── v3_memory\        v3_memory.dll + plugin.json
    │   ├── v3_simulation\    v3_simulation.dll + plugin.json
    │   ├── v3_rendering\     v3_rendering.dll + plugin.json
    │   └── v3_diagnostics\   v3_diagnostics.dll + plugin.json
    ├── content_packs\v3mf.settings\
    │   ├── gui\V3MFSettings.gui
    │   ├── localization\english\v3mf_settings_l_english.yml
    │   └── localization\simp_chinese\v3mf_settings_l_simp_chinese.yml
    ├── 设置Steam一键启动.cmd
    ├── Setup_Steam_Launch.cmd
    └── setup_steam_launch.ps1
```

### 链式转发

若 `binaries\` 中已有可信且允许改名和延迟初始化的第三方 `version.dll`，**无需下载第二个包或额外安装器**。先关闭游戏并在游戏目录外备份原件与配置：

1. **最简方法（推荐）**：把游戏 `binaries\` 里原有的第三方 `version.dll` 改名为 **`version_orig.dll`**，然后直接解压本单 ZIP（放入本包的 `version.dll` 和 `V3Performance\`），无需安装器或任何额外配置即可共存（源码部署也可用 `./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll`）。
2. **自定义文件名**　把改名后的加载器留在 `binaries\`，在 `binaries\V3Performance\chain_dll.txt` 中用 UTF-8 写一行文件名，例如 `my_loader.dll`。只指定一个可信 DLL。不要填路径，也不要将旧加载器放入 `plugins\`。改名后需同步更新这行配置。文件名不能含 `..`，也不能与本项目 DLL 或 `steam_api64.dll` 同名。
3. **直接启动与转发**　从 Steam 直接启动原版时，`version.dll` 仍会转发给改名后的第三方 DLL。优化模块只在游戏版本校验通过后启用。支持插件入口的加载器也可使用下方普通插件版。

### 普通插件版

确认已有工具能在 `victoria3.exe` 启动早期加载 `plugins\V3PerformanceLoader.dll`，并保持加载到游戏退出。按[插件版说明](docs/CONTRIBUTING.md#已有第三方-versiondll-时使用插件入口)从源码构建，使用 `-Plugin` 部署，再按该工具的说明启用插件。保留同次构建的 `dist` 和 `dist-plugin` 供卸载。标准 ZIP 不含此插件。 请从源码更新普通插件版，避免覆盖第三方入口。

### 启动与验证

保持 Steam 运行，双击 **`binaries\V3Performance\Play.exe`**。若出现 Paradox 启动器，选择播放集并在 15 分钟内进入游戏。

- **Steam 一键启动脚本（推荐）**　**先完全关闭 Steam**（脚本在检测到 `steam.exe` 运行时会拒绝写入），再双击 `V3Performance\设置Steam一键启动.cmd`（英文版为 `Setup_Steam_Launch.cmd`）。脚本会自动备份 `localconfig.vdf.v3perf.bak`、保留已有启动参数，并支持菜单一键安装、查看状态或卸载还原。也可手工在 Steam 启动项填入 `"<游戏路径>\binaries\V3Performance\Play.exe" --steam-wrap -- %command%`。
- **标准版自动更新（默认开启）**　`Play.exe` 从官方 GitHub 发布页检查更新，按 `SHA256SUMS.txt` 校验压缩包与文件。游戏退出后，更新器先备份到 `.update_backup\`，只替换该版本标准包中的白名单文件，保留链式转发设置、更新配置和用户插件。失败时回滚，记录见 `V3Performance\updater.log`。
  - **关闭自动更新**：在 Steam 启动项 `--` 前加 `--no-update`（如 `"...Play.exe" --no-update --steam-wrap -- %command%`，也识别 `-no-update`），或设 `V3PERF_NO_UPDATE=1`，或在 `V3Performance\update_config.txt` 中写入 `auto_update=off`。**多人联机请务必保持房主与全部客机版本一致。**
- **画面防撕裂**　建议在游戏图形设置中开启 **垂直同步（VSync）**，减少五速推进与鼠标操作切回高帧率时的画面撕裂。

打开 `V3Performance\v3perf_error.log`，按 `timestamp_utc` 找到这次启动。所有方式都应在同一条记录中看到 **`stage=runtime` 和 `reason=session_active`**。普通插件版还要在该记录中看到 `bootstrap=plugin_entry`。启用链式转发时，另查相同 `pid` 的 `stage=version_chain` 记录（正常为 `reason=chain_ready` 或零导出组件的 `reason=chain_loaded_no_overrides`），并在游戏内确认原组件的功能。

- **启动参数**　v0.4.3 默认通过 Steam 启动，等同 `Play.exe --steam`。`--launcher` 或 `--dowser` 打开 Paradox 启动器，未指定模式的参数也传给它。Steam 链接不接受参数，`--steam` 后还有参数时可选择保留参数直启或取消。
- **跳过启动器**　`Play.exe --direct` 或 `--quick` 沿用已有 Mod 配置，例如 `Play.exe --direct -continuelastsave`。读档前请核对播放集和 DLC。
- **临时停用优化**　退出游戏和启动器，确认 Steam 启动项未调用 `Play.exe`，游戏没有继承 `V3PERF_ACTIVE=1`。距上次运行 `Play.exe` 超过 15 分钟后从 Steam 库启动。检查本次日志没有新增 `session_active`，单看 `launcher_platform=steam` 无法判断。若存在 `version_orig.dll` 或 `V3Performance\chain_dll.txt`，代理仍会加载并转发原组件。

### 升级与卸载

退出游戏和启动器，在游戏目录外备份旧包、日志、配置和用户数据。切换入口前按下表卸载原入口。若从源码升级同一种入口，先保留旧构建，再按[贡献指南](docs/CONTRIBUTING.md#常用命令)使用 `-UpgradeFrom`。

**从旧版升级到 `v0.6.0`**　玩家主发布包名为 `V3Performance-<版本>-win64-v3-1.15.3.zip`（去掉 `-runtime` 后缀，保留 `-v3-1.15.3` 用于提示适用游戏版本，无需额外跳板包）。自动更新器不锁死单一游戏版本，游戏后续更新并有对应新版发布时仍可自动升级。

- **`v0.5.4–v0.5.7` 自动升级**：旧更新器会直接换入新版 `Play.exe`。下次启动时，`Play.exe` 最多等待 5 秒尝试自动下载并补齐缺失的内置插件与菜单资源（断网或超时则转入后台继续，不阻塞进游戏，退出后落盘）。
- **手动覆盖 `v0.1.0–v0.5.3`**：全部必需文件就绪后，`Play.exe` 会自动离线清理已退役的 `V3Performance.dll`、`V3Memory.dll`、`V3Scheduler.dll` 与 `MinHook-LICENSE.txt`（文件尚未齐备时不会误删旧文件）。
- **目录切换与插件授权**：后续版本切换至 `V3ModFramework\` 目录时，自动更新器会自动兼容转发并按系统语言提示；已迁移的第三方插件只要实际 DLL 的 SHA-256 一致且无隔离标记，原有 `trust\` 授权会自动续期（哈希变化或被隔离的插件仍需在管理器重新审核，原 `trust\` 会保留备份）。

需要手动核对或处理旧独立框架收据时，按以下步骤操作：

1. 对照旧包和校验清单，仅移出归属明确的旧文件。保留 `V3Performance\` 和 `V3ModFramework\` 里的用户配置、授权、第三方插件和备份；核心运行日志（`v3perf_error.log`、`v3mf.log`、`updater.log`）保留在数据根目录，`logs\` 与 `cache\` 作为扩展/插件保留子目录一并留存。若仍有旧独立框架收据或链式入口指向 `v3mod_framework.dll`，请先停止手工覆盖，使用完整仓库中的 `scripts/v3_migrate.py`（或 `v3mf_manager.py migrate`）完成校验迁移，避免重复加载第二宿主。
2. 按[标准版目录](#标准版)复制同一版本的全部 20 个文件。遇到未确认的同名文件就停止。验证启动和用户配置前保留原件，失败时移出本次新增文件并还原备份。

| 目前安装的版本 | 如何移除 |
|---|---|
| 标准版 | 对照原包，只移走该版本随包提供的文件，保留原有配置、插件和用户数据（若曾通过一键启动脚本修改 Steam 启动项，先关闭 Steam 并运行卸载选项还原，或手工清掉 `--steam-wrap -- %command%`）。若使用链式转发，同时备份并移出自己创建的 `chain_dll.txt`（如有），再把 `version_orig.dll`（或自定义文件名）改回 `version.dll`。用源码脚本部署的，按[贡献指南](docs/CONTRIBUTING.md#常用命令)用匹配构建卸载（脚本会自动还原原组件）。 |
| 普通插件版 | 在原构建目录按[插件版说明](docs/CONTRIBUTING.md#已有第三方-versiondll-时使用插件入口)用 `-Plugin -Uninstall` 卸载。保留第三方 `version.dll` 和其他插件。 |

卸载后若 `V3Performance` 里只剩日志，请将日志移到别处保存，再移走空目录，再部署标准版或普通插件版。还有不认识的文件时，请先查明来源。

## 报错排查与日志反馈

打开 `<Victoria 3>\binaries\V3Performance\v3perf_error.log`，搜索 `reason` 并对照下表。如果游戏目录不可写，请查看 `%TEMP%\v3perf_error.log`。

| 日志中的 `reason` / 现象 | 含义与自查方式 |
|---|---|
| `smart_app_control_blocked`（`0xc0e90002` / Win32 `4551`、`577`） | Windows 11 智能应用控制拦截了 DLL。请核对下载来源和 Windows 安全中心的保护历史记录。 |
| `dll_corrupt_or_blocked` | 检查 `version.dll` 和 `V3Performance\` 下的核心 DLL（`v0.6.0` 起为 `V3TaskQueue.dll`、`V3ModFramework.dll` 及 `plugins\` 下已启用的内置插件 DLL；`v0.5.7` 及更早旧版为 5 个核心 DLL）是否缺失、为空或被隔离。核对日志中的文件名、大小和 SHA-256。按原安装方式修复，勿混用不同入口的文件。 |
| `exe_not_found` | 检查解压时是否多套了一层目录。`Play.exe` 的上级目录应包含 `victoria3.exe`。 |
| `version_dll_missing`（旧版） | 先确认安装方式。仅标准版从匹配的标准包补回缺失的 `version.dll`。其他版本请查原安装包和备份。 |
| `chain_config_invalid` 或 `partner_*`（链式转发） | 检查 `V3Performance\chain_dll.txt` 格式（单行安全 `.dll` 文件名、UTF-8、无路径或保留名）及对应文件是否存在、可加载；转发失败不会阻断 `V3Performance` 启动。 |
| `armed_token_invalid_or_expired` | `Play.exe` 写入的限时启动授权令牌（有效期 15 分钟）已过期或损坏，重新双击 `Play.exe` 启动即可。 |
| `size_mismatch` / `sha256_mismatch` | 本机 `victoria3.exe` 与 Steam 正版 `1.15.3` 不一致（如其他小版本、测试分支、非 Steam 版或已改写 EXE）。 |
| `open_failed` / `hash_failed` | 检查 `victoria3.exe` 的读取权限和文件占用情况，关闭占用程序后重试。 |
| `prepare_*` / `mh_*` | 游戏启动后运行时签名校验或钩子挂载失败，可能与其他注入工具/覆盖层冲突。 |
| Steam 请求后没有出现游戏或启动器 | `ok_steam_uri` 只表示系统接收了请求。先确认没有游戏在启动，再试 `Play.exe --direct`。也可用 `Play.exe --launcher` 直接调用 Paradox 启动器。 |

参阅[详细排错指南](docs/TROUBLESHOOTING.md)。如果仍无法解决，请在 [GitHub Issues](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md) 描述复现步骤，附上发生时间和脱敏后的相关日志片段（**联机问题请同时附上房主与客机双方的 `V3Performance\v3perf_error.log`；OOS 请附 `Documents\Paradox Interactive\Victoria 3\oos\`；自动更新问题请附 `V3Performance\updater.log`**）。正式版日志现已记录 `ram_total_mb`、`ram_avail_mb`、`low_mem_mode`、`cpu_logical`、`cmd_taskthreads`、`env_overrides`（26 项覆写键）、`[diag_sync]`、32 项 `oos_diff`、`[diag_mp_modules]`、`[diag_net_opt]` 及最近 8 条 `discon` 断开事件。未生成日志时请注明。

<details>
<summary>日志记录内容与轮转方式</summary>

从 `v0.4.2` 起，`v3perf_error.log` 会记录启动过程、优化计数、前 14 天及最慢 8 天的耗时、界面与引擎报错、联机不同步和掉线事件。游玩时每 60 秒记录一次，卡顿达到 1.5 秒或发生联机异常时立即写入。日志自动隐藏 Windows 用户名和 SteamID，超过 2 MiB 后轮转为 `v3perf_error.prev.log`。

</details>

## 常见问题（FAQ）

<details>
<summary><b>DLL 弹窗提示「没有被指定在 Windows 上运行（0xc0e90002）」或双击 Play.exe 没反应怎么办？</b></summary>

先检查解压目录和 DLL 是否完整，再查看[日志中的错误原因](#报错排查与日志反馈)。`0xc0e90002` 通常与 Windows 11 智能应用控制有关。若启动失败且弹窗提供直启选项，可选择直接启动，或运行 `Play.exe --direct`。

</details>

<details>
<summary><b>五速画面会不会卡？点击菜单或暂停会不会延迟？</b></summary>

单机五速下，开局前 4 天过后，若没有操作，渲染间隔通常为 50 ms，模拟负载较高时可增至 150 ms。移动鼠标、点击、滚动、按键、打开面板、暂停或切回 1～4 速时，恢复原生帧率和完整界面刷新。`v0.5.0` 在多人联机五速空闲下另启用纯墙钟 `50 ms`（20 Hz）渲染与界面跳遍历（`V3PERF_MP_PACE_MS`，设 `0` 关闭或在 `[25, 100]` ms 调节，不碰网络轮询，操作/命令变更 `<1 ms` 恢复）。`v0.5.7` 起，提示框打开时一律完整刷新，无提示框时也仅在同一静止模拟刻内跳过重复控件遍历，跨刻节流交由整帧渲染节流完成；设 `V3PERF_GUI_TICKS=0` 可彻底关闭跳遍历。

| 环境变量 | 用途 | 范围 | 默认值 |
|---|---|---|---|
| `V3PERF_PACE_MS` | 基础渲染间隔 | 0～100 ms | 50 ms |
| `V3PERF_PACE_MAX_MS` | 高负载时的间隔上限 | 50～250 ms | 150 ms |
| `V3PERF_GUI_TICKS` | 空闲同刻跳遍历开关（`0` 关闭） | 0～8 | 4 |

</details>

<details>
<summary><b>兼容大型 Mod 与多人联机吗？</b></summary>

- **已测试的 Mod** 包括 *[工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)*、*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)*、*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)*、*[海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* 和 *[铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)*。改写游戏 EXE 的 Mod 可能无法通过版本校验。
- **多人联机时**，请让房主和客机使用相同版本的游戏、补丁、原生插件、Mod 及加载顺序。`v0.6.0` 已在纯内置配置下通过真实双机 5 速 581 游戏日（83 周结）零 OOS 冒烟实测（详见[实测记录](docs/RESULTS.md#v060-架构统一实机与双机联机验收)）。`migration_direct_lookup`、`trade_grain` 和 `ai_lpt` 仍限单机，`pool_rebalance` 默认关闭。[早期重型 Mod 双机结果](docs/RESULTS.md#v054-实测与双机验证)来自 `v0.5.4`。

</details>

<details>
<summary><b>为什么内存占用变化不大？</b></summary>

DX11 下，显卡驱动、地形和加载缓冲占用了大量内存。原有贴图预算下，实测内存占用下降约 0.1%～2.0%。低内存模式在 16 GB 笔记本上默认启用纹理流送，`v0.5.2` 前实测 60 天稳态专用字节（Private Bytes）减少 2.70 GiB，磁盘上的画质设置不变。`v0.5.3` 另增着色器反射精简、字体只读映射和 SHA-256 纹理去重，并统一回收延迟为 `(10, 100)`，详见[更新日志](docs/CHANGELOG.md#v053---2026-12-30)与[台式机复测](docs/RESULTS.md#v053-内存与稳定性补强tier-1)。

</details>

## 核心优化一览

**`v0.6.0` 的主要变化**（[更新日志](docs/CHANGELOG.md#v060---2027-01-02) · [实测与验收](docs/RESULTS.md#v060-架构统一实机与双机联机验收)）

- **统一原生 Mod 框架与 5 个内置性能插件（20 文件）**：`V3ModFramework.dll` 成为唯一宿主，移除独立 `V3Performance.dll`/`V3Memory.dll`/`V3Scheduler.dll`，全部优化拆分为与第三方插件共用同一公共插件接口的 5 个内置插件；同时纳入 `invest_stage2_fast` 自治投资二阶段小批内联优化（`0x167fca0` 耗时 `-14.5%`）。
- **公共插件接口与按需「模组设置」**：开放 9 类公共服务、权限授权与帧级故障隔离；无第三方原生插件时保持原版界面与校验码（`c055`），安装第三方插件后自动在主菜单与局内 Esc 菜单提供中英双语「模组设置」。
- **无感跨代升级与实机双端验收**：`v0.5.4–v0.5.7` 支持自动升级 + 5 秒启动前残缺自愈并自动清理退役旧 DLL，更新器不再锁死游戏版本，修复外层双引号 `"-userdir=..."` 解析；1894 120 天实机对照 `7.50×`（与迁移前持平、无回退）、双向读档位一致，双机纯内置 5 速 581 游戏日（83 周结）零 OOS。

**`v0.5.7` 的主要变化**（[更新日志](docs/CHANGELOG.md#v057---2027-01-01) · [实测与校验](docs/RESULTS.md#挂载查询与模拟一致性回归)）

- **彻底修复限时修正到期闪退**：重构界面跳遍历与命令监听，提示框打开、跨游戏刻或有命令在途时一律完整刷新，避免限时修正到期后继续引用旧对象；`V3PERF_GUI_TICKS=0` 现可彻底关闭跳遍历。
- **启动/读档大幅提速与内存峰值优化**：新增安全的文件缺失查询缓存（1902/1920 档首个 Tick 缩短约 23 秒，VC 1878 端到端总耗时缩短 16.1%）、界面动画池固定地址按需提交、内存高压下的工作线程平滑回收、启动期跳过调试用 3D 模型与重度 Mod 重复日志去重。
- **后期模拟、存档与插件管理**：优化州贸易、自治投资、AI 行军评估、命令后刷新、人口转移合并与存档词条查找，并统一插件管理器的目录扫描规则与离线自检。VC 1878 实机 173 万次运行时校验 0 失配，存档与原版逐行一致。

**`v0.5.6` 的主要变化**（[更新日志](docs/CHANGELOG.md#v056---2027-01-01)）

- 单机和联机在提示框打开时完整刷新控件并清除跳过遍历的缓存，降低限时修正到期后继续引用旧数据的风险。[#30 的闪退](https://github.com/NoFires/victoria3-performance-improvement/issues/30)仍需用报告者的原存档复测。
- 单机投资估价在已有订单且无需明细时减少商品表复制。联机沿用原有流程。

**`v0.5.5` 的主要变化**（[更新日志](docs/CHANGELOG.md#v055---2027-01-01) · [合入前单机对照](docs/RESULTS.md#v055-合入前单机对照)）

- 寻路写入前检查路线和补给港口连接，海战地图模型遇到异常可见性数据时由原版刷新。[#27 的 RA 战时闪退](https://github.com/NoFires/victoria3-performance-improvement/issues/27)原因仍待确认。
- 州贸易复用串行和并行计算的临时缓冲，就业按建筑和职业缩小匹配范围，AI 分批筛选到期行动。针对 [#26 的 Freight 联用反馈](https://github.com/NoFires/victoria3-performance-improvement/issues/26)，相关价格函数入口被其他插件改写后，投资估价回退到原版。
- PR #28 作者合入前用 VC 1878 存档对每组各跑一轮 60 个游戏日。相对 `71e116f`，耗时从 55.470 秒降至 54.409 秒，缺页从 140,451 次增至 163,532 次。单轮数据仅供参考。

**`v0.5.4` 的主要变化**（[更新日志](docs/CHANGELOG.md#v054---2026-12-30) · [实测与适用条件](docs/RESULTS.md)）

- **自动更新与双语 Steam 一键启动（标准包扩为 9 文件）**：`Play.exe` 默认后台静默检查更新（原生 WinHTTP、域名白名单、`BCrypt` SHA-256、退出后原子替换 9 文件并支持回滚，游戏 DLL 零联网，可用 `--no-update` / `V3PERF_NO_UPDATE=1` / `update_config.txt` 关闭）；新增 `设置Steam一键启动.cmd`、`Setup_Steam_Launch.cmd` 与 `setup_steam_launch.ps1`。
- **Stage B 流畅度、放大流送与战争动员响应**：`0x3c89120` 纹理上传令牌桶（默认 `24 MiB/16 ms`）将放大突发耗时压降 **`-51.6%`（`326.54 → 158.07 ms`）/ 上传次数 `-65.9%`**；`marker_diff` 命中暴涨 **`722×`**（`119 → 85,937`）；`military_cache` 扩至 7 处 `0x2315890` 绑定；新增 `formation_astar_fast`、`navy_ai_prep_fast`（影子校验 0 失配）与 `supply_astar_fast` 漏钩补齐；平滑 EWMA 帧率斜坡 + 单机 `QS_ALLINPUT` 即时唤醒。
- **16 GB 物理笔记本验证与直启 `mimalloc` 修复**：VC 1878 60 天纯 `auto` 默认稳态 `Private Bytes` **`14,377.7 MiB`**（较 `v0.5.1` `-1.20 GiB`、较 `v0.5.0` `-3.90 GiB`），自动存档峰值 **`15,305.4 MiB`**（较 `v0.5.1` `-1.92 GiB`，压入 16 GB 物理内存线内），`pf_60d` **`359,704`**（直启修复后 `-22.8%`）。
- **联机同步收紧、公网传输与正式版 Debug 日志**：纯原版 `1.15.3` 实测第 7 游戏日（`25 s`）即爆 `MilitaryFormations` OOS；`pool_rebalance` 改为默认关闭（`V3PERF_POOL_REBALANCE=1` 显式单机启用）并将 `trade_grain`/`ai_lpt` 限于单机，恢复 **`3,323` 刻（`830.75` 天）** 连续同步；公网 `join_transfer` 正式版启用 16 ms 早轮询与 `5 → 1 ms` 休眠（`V3PERF_MP_NET_OPT=0` 关闭）；正式版 `v3perf_error.log` 大幅补强环境、同步、32 项 `oos_diff`、`[diag_mp_modules]`、`[diag_net_opt]` 与 8 条 `discon`。

**`v0.5.3` 的主要变化**（[实测与适用条件](docs/RESULTS.md#v053-内存与稳定性补强tier-1)）

- 新增着色器反射精简（SP+MP）、低内存非 `-debug_mode` 字体只读文件映射、SHA-256 不可变 DX11 纹理去重、读档期空指针守卫与建筑估价去冗余原子锁，零画质/规则损失。
- 常规与低内存模式统一 `MIMALLOC_DECOMMIT_DELAY=10`、`MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`（根治 `(10, 0)` 段边界软缺页震荡），并包含 6 项健壮性修复。

**`v0.5.2` 的主要变化**（[实测与适用条件](docs/RESULTS.md#mimalloc-段复用地图边界与并行存档)）

- 低内存模式下，单机压缩存档按任务预留缓冲，地图边界按需分配临时表。内存余量充足时，城市地图可短暂复用一个空闲内存段。物理内存不超过 17 GiB 时自动启用。详见[内存排查](docs/TROUBLESHOOTING.md#16-gb-机器内存不足存档峰值或-cpu-占用偏高)。
- 减少寻路、建造估价、人口计算和迁移排序的临时内存。联机继续使用 v0.5.1 的基础设施同步修复。

`v0.6.0` 只发布一份正式包（已内置统一原生 Mod 框架、五个内置性能插件、设置菜单资源与链式转发，共 20 个文件）。照常运行 `Play.exe` 即可。除[原有掩码](src/performance/scheduling/features.hpp)中的 **27 项生产特性** 外，还会按当前角色自动启用下列优化，无需设置环境变量：

- **OOS 校验无锁加速（`oos_checksum_fast`）**：`0x3e4b180` 跳过全局读写锁并内联 2B Fletcher-16，`0x3de69f0` 小包展开加 `4096 B` 分块折叠（保留 `0xffff`），双钩均为零栈帧叶函数，与 `v0.4.4` 相比，客机 `check6_ms` 由 `589.4 ms` 降至 **`136.4 ms`**（`4.32×`），房主 `223.6 → 67.8 ms`（`3.30×`），顺带加速二进制存档序列化。
- **Wave 3 自治投资并行（`invest_priority_fast`）**：拦截 `0x166b2d0`（随 `queue_eval_fast` 挂载，避让 `wall_profile`，当前源码仅单机执行），`64–512` 州大国并行预计算、按原序严格串行消费 PRNG 并提交；单机 VC 1878 60 天由 `v0.4.2` 的 `55.26 s` 降至 **`51.17 s`**（较原版 **`3.06×`**）。
- **联机安全空闲 GUI/渲染墙钟节流**：仅对 `mp_role == 1 || 2` 五速空闲启用 `50 ms`（20 Hz）渲染与界面跳遍历，输入/焦点/命令变更 `<1 ms` 即时唤醒（不影响网络收包与锁步）。
- **`UpdateStateTrades` (`0xda4650`) 原地零拷贝**：`simulate_flag==1` 路径改用 32B 栈快照与 RAII 还原（84% 命中），消除堆上 `GoodsMap` 深拷贝释放，并清理热路径无效 `emutls` 与诊断锁开销。
- **联机基础设施更新（`infra_sync_fix`）**。联机时将 `CTickTask_UpdateStateInfrastructure`（`0xdde080`）切到串行模式（标志位 `2`），避免多个线程同时写入旅行路线。单机保留原路径。本轮双机实测未再出现 `4:Counters`（`travel_connection`）失步。
- **混合核与笔记本调度**：自动禁用 Win11 EcoQoS 节流、兼容闲置核心停放，并在混合 P+E 核 CPU 上免配置自动追加推荐 `-taskthreads`（纯原版直启零介入；同构 CPU 不修改）；帧限器 `0x0682060` 高频自旋时定期让核。
- **经济与就业无状态热路径**（随 `market_delta_fast` / `pop_qual_fast` 启用，100% 逐位等价、单机联机均生效）：`goods_price_fast`（`0x148b030`/`148b170`/`148a380`/`148a570`）与 `employment_commit_fast`（`jobs` `0xa39bd0`、`support` `0xe79b80`、`dependents` `0xe709e0`、便携 SSE2 `erase_id` `0x95b640`）。
- **造船队列**。单机、房主和客户端均在每次遍历中去重，复用本次刷新的舰船统计。
- **军事编队**。单机、房主和客户端均在并行任务结束后统一排序待更新区域。
- **进房重建**。仅房主在其他玩家加入时复用战斗单位修正计算中的查表工作，减少本地状态重建开销。

正式包保留运行摘要，不启用 M3A 的 ZIP 压缩与网络传输实验，不采集原始编队样本或实验计时数据。[架构说明](docs/ARCHITECTURE.md)列出原有特性位与自动优化的适用条件。

单机默认启用投资商品表优化（`eval_goods`）。仅在估价已有传入订单且无需明细时减少复制，生成订单和联机计算仍由原版处理。

| 类别 | 特性标识 | 优化内容 |
|---|---|---|
| **建造队列与周结算** | `queue_eval_fast` | 用计数索引和跨国投资分桶减少队列扫描，复用无提示的合法性检查结果，按原有顺序处理建造项目。启用整套补丁后，*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* 存档的周结算日峰值从 `109.96 s` 降到 `2.60 s` |
| | `construction_grain` | 细分建造队列并行粒度，避免超长建造队列集中在少数工作线程形成长尾，不改变作业数与归并顺序 |
| **渲染与调度** | `smart_pace`、`adaptive_pace` | 单机无操作五速自适应渲染节流（含重 tick 持续节流与开局 4 天确定性宽限期）、主/会话线程双向事件唤醒，操作/暂停 `< 1 ms` 即时恢复 |
| | `gui_update_skip` | 五速空闲、无提示框且游戏状态静止时跳过同一刻内的重复控件遍历；提示框打开、操作界面、切换焦点、跨刻或有命令在途时完整刷新 |
| | `yield_fast_skip`、`release_short_label` | 跳过 11 处无效自愿让锁构造，消除短标签堆分配 |
| | `wait` | 按本机 `PAUSE` 耗时自适应校准任务等待轮询间隔 |
| | `v3_scheduler`、`v3_memory` | 动态提示 Windows 将忙线程调度至可用物理核（不改硬亲和性）；启用 mimalloc 按需提交与平滑回收延迟 |
| **经济与贸易** | `state_trades_fast` | 州贸易更新作用域内对只读市场贸易条约与商品成本查询启用线程本地缓存，退出作用域立即按代失效 |
| | `market_delta_fast` | 零堆分配内联市场商品增量评估，复用未变商品中间项并严格复现原版定点数溢出与裁剪语义 |
| | `pricing_grain`、`market_grain` | 细分州价格与市场更新并行粒度，不改变作业数与归并顺序 |
| **人口与政治** | `migration_commit_fast`、`migration_direct_lookup`、`copy_slots` | 经济迁移提交批处理与零拷贝直查，消除内循环双份哈希表分配、拷贝与逐州重复提交开销 |
| | `pop_set_fast` | 按索引定位利益集团和政治运动的人口集合成员，减少移除时的重复扫描 |
| | `cnpm_fast` | 文化/政治运动生成评估的并行化与线程状态安全绑定，保持确定性归并顺序 |
| | `pop_qual_fast` | 人口职业资格转移快路径，避免逐职业重复查询与拆分乘法 |
| **AI 与寻路** | `astar_fast`、`supply_astar_fast` | 陆海补给与路径双套 A* 寻路世代标记数组、州通行缓存、`UpdateAI` 只读阶段补给路线缓存与精确堆比较 |
| | `diplomacy_fast`、`fast_isqrt` | 消除外交动作筛选中的临时表分配，提供 MXCSR 精确 SSE2 整数开方 |
| | `modifiers` | 细分修正节点并行粒度，不改变作业数与归并顺序 |
| **地图、交互与存档** | `map_diorama_opt` | 镜头远高于可视高度或处于实时战争迷雾时延后不可见实体同步，拉近即恢复 |
| | `marker_diff_fast` | 平坦标记数组等长无重叠且字节完全一致时直接短路 |
| | `military_gui_cache` | 对 7 处（`v0.5.4` 由 4 处扩至 7 处）未缓存军事编队只读 GUI 查询启用零堆分配线程本地缓存，命令或选择变化时立即失效 |
| | `compact_save` | 预估压缩存档总长以降低写入期间的多余缓冲区扩容峰值 |

- **启动自检与只读诊断（`v0.4.2` 起）**：`Play.exe` 启动前预检入口、核心运行库及已启用模块 DLL（`v0.4.2`–`v0.5.7` 为原有核心 DLL，`v0.6.0` 起同步校验 `V3TaskQueue.dll`、`V3ModFramework.dll` 及已启用内置插件清单，含 Smart App Control 识别）并在启动异常时提供一键直启回退；内置 `mp_gui_diag` 只读遥测自动记录过周耗时拆解、卡顿峰值及 GUI/联机错误到 `v3perf_error.log`，零玩法改动、不计入上述 27 项特性位。

<details>
<summary><b>查看 v0.6.0 标准包文件清单（20 个文件）</b></summary>

`version.dll` 或可选的 `plugins/V3PerformanceLoader.dll` 启动共享运行时 `V3TaskQueue.dll`，由它完成校验并启动宿主 `V3ModFramework.dll`，再由宿主加载已启用的插件。

| 文件 | 作用 |
|---|---|
| `version.dll` | 转发 17 个系统版本查询导出。按游戏继承的激活标记或有效的一次性凭证加载优化模块 |
| `V3Performance/Play.exe` | 核对游戏版本、入口、运行时、宿主及已启用内置插件的 DLL 和清单，按所选方式启动游戏 |
| `V3Performance/V3TaskQueue.dll` | 共享运行时，负责游戏版本复核、任务队列和运行时校验 |
| `V3Performance/V3ModFramework.dll` | 统一宿主，加载内置插件和已获授权的第三方原生插件 |
| `V3Performance/plugins/<ID>/` | 五组 DLL 和清单，共 10 个文件，分别负责调度、内存、模拟、渲染和按需诊断 |
| `V3Performance/content_packs/v3mf.settings/` | 模组设置界面、英文及简体中文文本，共 3 个文件 |
| `V3Performance/设置Steam一键启动.cmd` | 中文入口：一键配置、查询或还原 Steam 启动项（需先关闭 Steam） |
| `V3Performance/Setup_Steam_Launch.cmd` | 英文入口：一键配置、查询或还原 Steam 启动项（需先关闭 Steam） |
| `V3Performance/setup_steam_launch.ps1` | Steam `localconfig.vdf` 安全解析、自动备份与原子写入脚本 |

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

### 原生 Mod 开发

第一次写插件，可以从[创建 C++ 插件](src/framework/README.md#创建-c-插件)开始。接口定义见 [C API](src/framework/include/v3mf.h) 和 [C++20 封装](src/framework/include/v3mf.hpp)。

| 想实现的功能 | 参考示例 |
| --- | --- |
| 每帧接收回调、注册控制台命令 | [Hello Tick（C）](src/framework/examples/01_hello_tick_c/hello_tick.c) |
| 让原生插件随 Paradox Mod 分发、向其他插件提供服务 | [Mod Companion（C++）](src/framework/examples/02_mod_with_dll_cpp/) |

[插件开发指南](src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md)介绍插件清单、依赖顺序和加载方式。排查插件发现或初始化问题时，从[框架宿主](src/framework/src/host_core.c)开始。

### 项目目录

| 想修改的部分 | 源码入口 |
| --- | --- |
| 游戏引擎优化 | [src/performance/](src/performance/) 按模拟、内存、调度等功能划分。先看 [engine.cpp](src/performance/engine.cpp) 和[任务初始化](src/performance/scheduling/tasks.cpp) |
| 原生 Mod 框架、公共插件接口和示例 | [src/framework/](src/framework/README.md) |
| `version.dll` 入口和第三方加载器转发 | [src/bootstrap/](src/bootstrap/) |
| `Play.exe`、自动更新和 Steam 启动脚本 | [src/launcher/](src/launcher/) |
| 多个组件共用的版本信息、日志和启动约定 | [src/shared/](src/shared/) |

**开发插件**　[克隆仓库并编译示例](src/framework/README.md#从仓库使用公共插件接口)。头文件、模板和开发指南随源码维护，不单独发布开发包。

根目录的 [build.ps1](build.ps1) 和 [deploy.ps1](deploy.ps1) 负责构建与部署。[scripts/](scripts/) 提供基准、对比和诊断工具，[tests/](tests/) 存放集成测试和脚本测试。原生模块的单测与源码放在一起。更多目录约定见[贡献指南](docs/CONTRIBUTING.md#目录职责)。

[docs/](docs/) 存放中文指南与实验记录，[docs/en/](docs/en/) 提供英文版。私人存档、原始日志和本机配置只放在 Git 忽略的 `.local/`。

<details>
<summary><b>展开源码构建、测试复现与 Victoria 3 1.15.3 RVA 清单</b></summary>

### 源码构建与部署

Windows x64、MSYS2 UCRT64（`g++` 13+，C++20）、PowerShell、Python 3.11+。以下为**初装**示例。重新构建前，按[贡献指南](docs/CONTRIBUTING.md#常用命令)另存匹配当前安装的 `dist` 或 `dist-plugin`，供升级或卸载时核验。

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

> 独立的离线人口批处理内核（`src/performance/population/pop_batch.hpp`）目前仅用于算法验证，未接入游戏运行时。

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
| `0x918E00`、`0x8F78F0`、`0xDDA1C0`、`0x1867BA0`、`0x8C60A0`、`0x9649B0`、`0x8F72B0` | `queue_eval_fast`：建造队列与投资池评估 计数索引、跨国投资分桶索引与无提示快路径 |
| `0xE5C1F0`、`0xE5D210`、`0xFB4C60`、`0xFB4E10`、`0xE65B10`、`0xE65CD0` | `cnpm_fast`、`pop_set_fast`：政治运动生成并行评估与利益集团/运动人口集合移除索引 |
| `0xE83730` | `pop_qual_fast`：人口职业资格转移快路径 |
| `0x17B3E40`、`0x3E5F330` | `diplomacy_fast`、`fast_isqrt`：外交条件零分配快路径与 MXCSR 精确 SSE2 开方 |
| `0x15B96B0`、`0x14B0CA0`、`0x14B0F00`、`0x99B360`、`0x99C180`–`0x99CD60` | `modifiers`、`pricing_grain`、`market_grain`、`construction_grain`：细分并行粒度 |
| `0x84BEF0` | `compact_save`：压缩存档缓冲区预留优化 |
| `0x282A600`、`0x28A3EC0`、`0x28B81A0` | `map_diorama_opt`：零模型损失远景/迷雾实体休眠 |
| `0x25404A0` 等 59 处 | `marker_diff_fast`：平坦 `u32`/`u64` 标记差集短路 |
| `0x1A86640`/`720`/`810`/`AA0`/`B90`、`0x1A87350`/`440`、`0x2314460`/`5890`、`0x231B270`/`410` | `military_gui_cache`：7 处军事 GUI 只读查询线程本地缓存 |

### 致谢与参考

- 调度等待与分配策略参考 [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris)（已按《维多利亚 3》`1.15.3` 独立复核实现）。
- 运行时钩子库：[MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4)。

</details>

## 许可协议

运行 `Play.exe --licenses` 可查看项目及第三方许可全文，无需启动游戏。

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](LICENSE)（基于行为约束的源码可用协议，规定了「No Capture」使用条款，非 OSI 开源协议）。V3ModFramework 采用 [MIT 许可](src/framework/LICENSE)。`third_party/minhook` 保留原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
