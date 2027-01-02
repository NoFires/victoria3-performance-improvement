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

V3 Performance 加快建造、投资、贸易和人口计算，缩短后期周结算等待，支持单机与联机。补丁只在运行时生效，保留原有玩法规则，不改写游戏原文件或已有存档。游戏版本和 Mod 配置相同时，启用和停用补丁都能继续读档。

**v0.6.0** 将五个内置插件和第三方原生插件交给同一个 [V3ModFramework](src/framework/README.md) 宿主加载。默认启用调度、内存、模拟和渲染优化，诊断按需开启。只想加快游戏速度，安装标准包即可。[本版变化](docs/CHANGELOG.md#v060---2027-01-02)

## 实测性能提升

**v0.6.0** 在同一份 1894 年海军 Mod 存档上，五速推进 120 天用时 17.66 秒，原版为 132.48 秒，框架合并前为 17.55 秒。两版补丁用时接近，模拟结果和错误记录与原版一致。该组另做了双向读档验证。[查看测试条件和原始数据](docs/RESULTS.md#v060-架构统一实机与双机联机验收)

### 五组 120 天实测

以下是 **v0.5.0** 的历史单机对照，使用同一台电脑、DX11 和默认设置。五速预热一个月后计时，前三组每半年自动存档，后两组每月自动存档。推进速度为原版的 **1.43～4.97 倍**。1878 年联机档在单机回放时玩家分配有变化，2009 年档的 Mod 内容也与基线不同。

<!-- benchmarks:start -->

| 存档与 Mod | 总耗时（秒） | 加速比 | 推进速度（天/秒） | 周结算日均耗时（秒） | 周结算日峰值（秒） | CPU 周期变化 |
|---|---:|---:|---:|---:|---:|---:|
| **1894 · 轻量档**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `26.78 → 17.22` | **1.55×** | `4.48 → 6.97` | `0.483 → 0.350` | `0.568 → 0.437` | **-23.6%** |
| **1902 · 多线战争档**<br>*[Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983)* + *[Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)* | `34.26 → 21.70` | **1.58×** | `3.50 → 5.53` | `0.598 → 0.418` | `0.653 → 0.467` | **-29.9%** |
| **1920 · 大型 Mod 后期档**<br>*[工业与财富 / Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)* | `50.99 → 35.60` | **1.43×** | `2.35 → 3.37` | `1.070 → 0.790` | `1.405 → 0.962` | **-22.9%** |
| **1878 · 多人联机档**<br>*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* | `258.41 → 100.43` | **2.57×** | `0.46 → 1.19` | `4.912 → 1.858` | `6.928 → 3.365` | **-49.6%** |
| **2009 · 现代剧本档**<br>*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* | `297.05 → 59.78` | **4.97×** | `0.40 → 2.01` | `14.102 → 1.762` | `109.960 → 2.602` | **-61.2%** |

<!-- benchmarks:end -->

表中为原版 → 补丁版。不同批次的原版基线不同，请在同组内比较。[完整数据](docs/RESULTS.md#五组-120-天实测) · [联机实测](docs/RESULTS.md#v050-联机与单机实测) · [百年测试](docs/RESULTS.md#百年稳定性测试与已知差异)

## 安装与使用

适用于 **Steam 版《维多利亚 3》1.15.3，Windows x64**。退出游戏和 Paradox 启动器。在 Steam 库右键游戏，选择「管理 → 浏览本地文件」，打开含有 `victoria3.exe` 的 `binaries` 文件夹。

> [!IMPORTANT]
> **先看目录，再解压。已有 `version.dll` 时不要覆盖。** 如果看到 `V3Performance`、`plugins\V3PerformanceLoader.dll` 或 `version_orig.dll`，先看[升级与卸载](#升级与卸载)。不清楚文件来自哪里时，保留原件，先查原安装包的说明。

### 选哪一种

发布页提供一份标准 ZIP。根据 `binaries` 里的文件选择一种入口。

| 现有安装 | 选择 |
|---|---|
| 没有 `version.dll` | [标准版](#标准版) |
| 第三方 `version.dll` 可信，允许改名和稍后加载 | [链式转发](#链式转发)，使用同一份标准包 |
| 已有可信宿主，能在游戏启动早期加载指定插件 | [普通插件版](#普通插件版)，保留原入口，从源码构建 |

若原组件必须保留原名且无法加载插件，请维持现状。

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

关闭游戏，在游戏目录外备份第三方 DLL 和配置。将原 `version.dll` 改名为 `version_orig.dll`，再按[标准版](#标准版)安装。即使临时停用优化，入口仍会转发给原组件。

如需自定义名称，将改名后的 DLL 留在 `binaries`，在 `V3Performance\chain_dll.txt` 用 UTF-8 写一行文件名，例如 `my_loader.dll`。不得包含路径、`..`，也不能使用项目 DLL 名或 `steam_api64.dll`。

### 普通插件版

确认宿主能在 `victoria3.exe` 启动早期加载 `plugins\V3PerformanceLoader.dll` 并保持到退出。按[插件版说明](docs/CONTRIBUTING.md#已有第三方-versiondll-时使用插件入口)构建、部署和更新。保留同次构建的 `dist` 和 `dist-plugin`，请勿用标准 ZIP 覆盖。

### 启动与验证

保持 Steam 运行，双击 **`binaries\V3Performance\Play.exe`**。若出现 Paradox 启动器，选择播放集并在 15 分钟内进入游戏。

- **从 Steam 启动**　先完全退出 Steam，再运行 `V3Performance\设置Steam一键启动.cmd`。脚本会备份并保留原启动参数，也可还原。手动设置可用 `"<游戏路径>\binaries\V3Performance\Play.exe" --steam-wrap -- %command%`。
- **其他启动方式**　`Play.exe` 默认通过 Steam 启动。`--launcher` 或 `--dowser` 打开 Paradox 启动器，`--direct` 或 `--quick` 沿用已有播放集直接启动。读档前核对 Mod 和 DLC。
- **确认生效**　在 `V3Performance\v3perf_error.log` 按时间找到本次启动，同一条记录应含 `stage=runtime` 和 `reason=session_active`。各插件加载情况见 `v3mf.log` 和 `plugins.last.tsv`。[核对插件入口和链式转发](docs/TROUBLESHOOTING.md#如何确认补丁已生效)

### 升级与卸载

**标准版默认自动更新。** `Play.exe` 在后台检查更新，游戏退出后校验、备份并安装，失败时回滚。要关闭更新，在 Steam 启动项的 `--` 前加 `--no-update`，或在 `V3Performance\update_config.txt` 写入 `auto_update=off`。[更新排错](docs/TROUBLESHOOTING.md#自动更新steam-一键启动与画面防撕裂)

- **v0.5.4～v0.5.7 标准版** 可自动升级。新版 `Play.exe` 在下次启动时尝试补齐插件和菜单资源。若断网或更新失败，请核对完整包和 `updater.log`。
- **更早版本或手动升级**　退出游戏和启动器，在游戏目录外备份旧包、配置、日志和用户数据。对照旧包与校验清单，仅移出确认属于旧包的文件，再按[标准版目录](#标准版)放入同版完整文件。保留用户配置、授权、第三方插件及备份。遇到未知冲突请停止。验证失败时移出新增文件并还原备份。
- **已有独立框架收据，或链式入口指向 `v3mod_framework.dll`**　停止手动覆盖，先按[旧安装迁移](docs/CONTRIBUTING.md#旧安装迁移)核验，避免同时加载两个宿主。
- **源码部署**　用匹配的旧构建[升级或卸载](docs/CONTRIBUTING.md#部署与卸载)。切换入口前先卸载原入口。

**手动卸载**　退出游戏和启动器。若配置过 Steam 启动项，先关闭 Steam，用脚本还原或撤销手动设置。只移走该版本原包内的文件，保留个人数据和第三方插件。链式安装还需备份并移出自建的 `chain_dll.txt`，再将原组件改回 `version.dll`。

## 报错排查与日志反馈

在本次 `v3perf_error.log` 中查找 `reason`，对照[排错指南](docs/TROUBLESHOOTING.md#启动与加载错误)。目录不可写时查看 `%TEMP%\v3perf_error.log`。

[反馈问题](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md)时请提供发生时间、复现步骤和脱敏日志片段。联机问题需双方日志，失步时另附 `oos` 相关记录，更新问题附 `updater.log`。未生成日志也请注明。

## 常见问题（FAQ）

**联机会失步吗？** 仍有可能。仅用内置插件的 v0.6.0 在[双机五速测试](docs/RESULTS.md#v060-架构统一实机与双机联机验收)中连续推进 581 个游戏日，未出现失步。该结果仅覆盖这次测试。请保持各端游戏、补丁、插件和 Mod 版本及加载顺序一致。

**为什么五速挂机时帧率下降？** 补丁减少重复绘制，给模拟留出更多 CPU 时间。操作或暂停时恢复正常刷新，提示框打开时完整更新界面。若画面撕裂，请开启垂直同步（VSync）。[刷新间隔设置](docs/TROUBLESHOOTING.md#五速空闲时的刷新间隔)

**如何管理插件？** 只加载可信插件，首次安装或升级后在[插件管理器](src/framework/README.md#授权与解除隔离)核对授权。`V3PERF_MOD_FRAMEWORK=0` 只停用第三方插件。内置插件可[逐个设置](docs/TROUBLESHOOTING.md#内置与第三方插件设置)。只有内置插件或普通工坊 Mod 时，模组设置菜单隐藏。

**如何临时停用优化？** 退出游戏和启动器，撤销 Steam 里调用 `Play.exe` 的启动项。等 15 分钟的启动凭证过期，再从 Steam 库启动并[核对日志](docs/TROUBLESHOOTING.md#游戏内问题)。

## 核心优化一览

| 领域 | 主要变化 |
|---|---|
| 建造与投资 | 索引建造队列，单机并行预计算投资优先级，按原顺序提交 |
| 贸易与人口 | 复用商品成本和条约查询，批量处理人口迁移与就业更新 |
| 战争与联机 | 减少寻路、补给和编队重复计算，加快同步校验和进房时的状态重建 |
| 调度与画面 | 分摊长任务，减少五速空闲时的重复刷新，保留地图、战场和界面关键信息 |
| 内存与存档 | 物理内存不超过 17 GiB 时自动启用低内存模式，通过纹理流送和分段释放减少峰值，不改写画质设置 |

[架构说明](docs/ARCHITECTURE.md#21-原有-27-个生产特性位)列出 **27 项生产特性** 及其适用条件。[内存排查](docs/TROUBLESHOOTING.md#16-gb-机器内存不足存档峰值或-cpu-占用偏高)

## 开发者指南

[贡献与构建](docs/CONTRIBUTING.md) · [基准测试](docs/BENCHMARKING.md) · [引擎地址与调用约定](docs/ENGINE_RE_NOTES.md) · [后续计划](docs/ROADMAP_SPECS.md)

### 原生 Mod 开发

第一次写插件，可以从[创建 C++ 插件](src/framework/README.md#创建-c-插件)开始。接口定义见 [C API](src/framework/include/v3mf.h) 和 [C++20 封装](src/framework/include/v3mf.hpp)。

| 想实现的功能 | 参考示例 |
| --- | --- |
| 每帧接收回调、注册控制台命令 | [Hello Tick（C）](src/framework/examples/01_hello_tick_c/hello_tick.c) |
| 让原生插件随 Paradox Mod 分发、向其他插件提供服务 | [Mod Companion（C++）](src/framework/examples/02_mod_with_dll_cpp/) |

[插件开发指南](src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md) · [克隆仓库并编译示例](src/framework/README.md#从仓库使用公共插件接口)

### 致谢与参考

- 调度等待与分配策略参考 [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris)（已按《维多利亚 3》`1.15.3` 独立复核实现）。
- 运行时钩子库：[MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4)。

## 许可协议

运行 `Play.exe --licenses` 可查看项目及第三方许可全文，无需启动游戏。

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](LICENSE)（基于行为约束的源码可用协议，规定了「No Capture」使用条款，非 OSI 开源协议）。V3ModFramework 采用 [MIT 许可](src/framework/LICENSE)。`third_party/minhook` 保留原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
