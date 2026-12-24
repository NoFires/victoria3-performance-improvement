<div align="center">

# V3 Performance

**《维多利亚 3》`1.15.3` 原生运行时性能优化补丁（Windows x64）**  
*Native Windows x64 runtime scheduler, smart Speed-5 render pacing, and engine optimizer for Victoria 3 `1.15.3`*

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#安装与使用)
[![License](https://img.shields.io/badge/License-MITNC--1.0-orange)](LICENSE)

[实测成绩](#实测性能提升) · [安装与使用](#安装与使用) · [报错排查与日志反馈](#报错排查与日志反馈) · [优化一览](#核心优化一览) · [更新日志](CHANGELOG.md) · [开发者指南](#开发者指南)

</div>

---

面向 Steam 正版《维多利亚 3》`1.15.3`（Windows x64）的轻量原生性能优化模块。通过运行时内存优化（MinHook）提升五速推进速度 **22%–51%**、降低 CPU 周期消耗 **14%–30%** —— **不删任何 3D 模型、不降画质、不改玩法规则、不破坏存档兼容性**。

## 实测性能提升

同机 DX11 四轮 ABBA 交替实测中位数（完整保留全部 3D 模型、贴图预算与原版模拟结果）：

| 测试场景 | 原版耗时 | 优化后耗时 | 推进速度（天/秒） | 加速比 | CPU 周期变化 | 模拟一致性 |
|---|---:|---:|---:|---:|---:|---|
| 中后期常规档（1894，120 天） | 27.17 s | **19.78 s** | 4.42 → **6.07** | **1.37× (+37.4%)** | -16.7% | 100% 一致 |
| 中后期多线大战档（1902，120 天） | 35.12 s | **24.82 s** | 3.42 → **4.84** | **1.42× (+41.5%)** | -23.1% | 100% 一致 |
| 大型经济 Mod 后期档（*工业与财富 v3.0 DEV*，1920，120 天） | 52.05 s | **42.48 s** | 2.31 → **2.83** | **1.23× (+22.5%)** | -14.0% | 100% 一致 |
| 超大型多国 Mod 极限压测档（*Victorian Century*，1878，60 天） | 145.43 s | **96.13 s** | 0.41 → **0.62** | **1.51× (+51.3%)** | -29.9% | 100% 一致 |

> [!NOTE]
> 完整逐轮 ABBA 原始指标、单点隔离筛选记录（含已淘汰方案）与哈希校验口径见 [RESULTS.md](RESULTS.md)。

## 安全承诺

- **绝不删模型、绝不降画质**：完整保留陆军前线/战场 3D 兵模、海军舰队与 1.15 模块化舰船挂件、城市建筑、地形与原版纹理流预算。远景/迷雾休眠仅在镜头拉高超出可视高度或处于实时战争迷雾时延后不可见实体同步，拉近镜头当帧即时恢复。
- **零玩法改动、零原文件修改**：仅在游戏运行内存中生效，不修改磁盘上任何 `victoria3.exe`、`.gui`、`.txt`、`defines` 或存档文件；每个钩子启用前均严格校验 EXE 哈希与入口/调用点机器码签名，不符即自动回退原版。
- **按需启用、无痕卸载**：正常通过 Steam 启动时，`version.dll` 仅原样转发系统版本 API，不激活任何优化；仅通过 `Play.exe` 启动时才启用本补丁。

## 安装与使用

1. 确认游戏为 **Steam Windows x64 正版 `1.15.3`**。
2. 前往 [GitHub Releases](https://github.com/NoFires/victoria3-performance-improvement/releases) 下载 `V3Performance-v0.3.1-win64-v3-1.15.3.zip`。
3. 将压缩包内的 `version.dll` 与 `V3Performance/` **直接解压**到 `Victoria 3\binaries\`（与 `victoria3.exe` 同级）：

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll
└── V3Performance\
    ├── Play.exe               <-- 保持 Steam 运行，双击此文件启动游戏
    ├── V3Performance.dll
    ├── V3Scheduler.dll
    ├── V3TaskQueue.dll
    ├── V3Memory.dll
    └── MinHook-LICENSE.txt
```

> [!IMPORTANT]
> 请勿多套一层压缩包文件夹（例如 `Victoria 3\binaries\V3Performance-v0.3.1-...\V3Performance\Play.exe`），否则 `Play.exe` 无法在上级目录定位 `victoria3.exe`。请勿与其他同样占用 `binaries\version.dll` 的注入插件同时安装。

**日常使用与卸载**
- **沿用原配置**：`Play.exe` 会直接沿用你原有的 Mod 播放集与存档。
- **临时回退原版**：直接从 Steam 正常启动游戏即可。
- **彻底卸载**：关闭游戏后删除 `binaries\version.dll` 与 `binaries\V3Performance\` 即可（源码构建用户可执行 `./deploy.ps1 -Uninstall`）。

## 报错排查与日志反馈

从 **`v0.3.1`** 起，任何启动校验失败、文件缺失、权限/占用问题或运行时挂钩异常都会自动写入诊断日志，并在报错弹窗中给出具体原因与日志路径：

- **默认日志路径**：`Victoria 3\binaries\V3Performance\v3perf_error.log`
- **备用日志路径**（当游戏目录无写权限时自动回退）：`%TEMP%\v3perf_error.log`

| 日志中的 `reason` | 含义与自查方式 |
|---|---|
| `exe_not_found` | 未在 `Play.exe` 上级目录找到 `victoria3.exe`，通常是解压多套了一层目录，请对照上方目录树调整。 |
| `version_dll_missing` | `binaries\` 下缺少 `version.dll`，请将压缩包内的 `version.dll` 一并解压到 `binaries\`。 |
| `size_mismatch` / `sha256_mismatch` | 本机 `victoria3.exe` 与 Steam 正版 `1.15.3` 不一致（如其他小版本、测试分支、非 Steam 版或已改写 EXE）。 |
| `open_failed` / `hash_failed` | `victoria3.exe` 被杀毒软件/其他进程独占锁定或权限不足，尝试关闭占用程序或添加杀毒白名单。 |
| `prepare_*` / `mh_*` | 游戏启动后运行时签名校验或钩子挂载失败，可能与其他注入工具/覆盖层冲突。 |

如果以上自查仍无法解决，请直接前往 [GitHub Issues](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md) 提交反馈，并将 **`v3perf_error.log`** 全文贴上（日志仅包含路径、版本、文件大小/SHA-256、PE 头信息与错误码，不含任何账号隐私）。

## 常见问题（FAQ）

<details>
<summary><b>五速画面会不会卡？点击菜单或暂停会不会延迟？</b></summary>

默认在单机五速无操作期间将渲染节流到 20 FPS（50 ms）以释放 CPU 给模拟计算；一旦检测到鼠标移动/点击/滚轮/键盘操作、打开面板、暂停或切换 1–4 速，会在 `< 1 ms` 内立即恢复原生帧率。如需自定义五速渲染间隔，可设置系统/启动环境变量 `V3PERF_PACE_MS`（范围 `0..100` ms，如 `33` 约 30 FPS、`100` 约 10 FPS）。

</details>

<details>
<summary><b>兼容大型 Mod 与多人联机吗？</b></summary>

- **常规 Mod**：兼容不改写底层 EXE 的经济、历史、地图与玩法 Mod（已实测 *工业与财富 v3.0 DEV* 与 *Victorian Century* 等大型 Mod）。
- **多人联机**：本补丁主要面向单机模式验证；进入联机状态后，核心调度、渲染节流与主要模拟快路径（含 `astar_fast`、`pop_qual_fast`、`migration_direct_lookup`、`diplomacy_fast`、`modifiers` 等）均会自动回退原版。

</details>

<details>
<summary><b>为什么内存占用变化不大？</b></summary>

DX11 下的高私有提交量主要来自 Windows WDDM 显卡驱动后备提交与引擎必需的地形/加载缓冲。本项目坚持不通过删模型或降贴图画质换取内存数字，实测内存降幅为 `-0.1%` 至 `-2.0%`。

</details>

## 核心优化一览

共包含 **18 项生产特性**（完整位掩码见 [native/scheduling/features.hpp](native/scheduling/features.hpp)）：

| 类别 | 特性标识 | 优化内容 |
|---|---|---|
| **渲染与调度** | `smart_pace` | 单机无操作五速渲染节流、主/会话线程双向事件唤醒，以及超 1 秒重 tick 持续节流（`tick_in_flight`） |
| | `yield_fast_skip`、`release_short_label` | 跳过 11 处无效自愿让锁构造，消除 `"RenderFrameIfNeeded"` 短标签堆分配 |
| | `wait` | 按本机 `PAUSE` 耗时自适应校准任务等待轮询间隔 |
| | `V3Scheduler.dll`、`V3Memory.dll` | 动态提示 Windows 将忙线程调度至可用物理核（不改硬亲和性）；启用 mimalloc 按需提交与平滑回收延迟 |
| **模拟热路径** | `migration_direct_lookup`、`copy_slots` | 消除经济迁移内循环中连续双份哈希表的分配、拷贝与释放 |
| | `astar_fast` | 线程本地世代标记数组、州通行缓存与精确等价的堆比较及 SSE2 整数开方 |
| | `pop_qual_fast` | 人口职业资格转移快路径，避免逐职业重复 TLS 查询与 128 位拆分乘法 |
| | `diplomacy_fast`、`fast_isqrt` | 消除外交动作筛选中的 784 字节临时表分配，提供 MXCSR 精确 SSE2 整数开方 |
| | `modifiers`、`pricing_grain`、`market_grain`、`construction_grain` | 细分修正节点、州价格、市场更新与建造队列并行粒度，不改变作业数与归并顺序 |
| | `compact_save` | 预估压缩存档总长以降低写入期间的多余缓冲区扩容峰值 |
| **地图与交互** | `map_diorama_opt` | 镜头远高于可视高度或处于实时战争迷雾时延后不可见实体同步，拉近即恢复 |
| | `marker_diff_fast` | 平坦 `u32`/`u64` 标记数组等长无重叠且字节完全一致时直接短路 |
| | `military_gui_cache` | 对 4 处未缓存军事编队只读 GUI 查询启用零堆分配线程本地缓存，命令或选择变化时立即失效 |

<details>
<summary><b>查看发布包文件清单</b></summary>

| 文件 | 作用 |
|---|---|
| `version.dll` | 转发系统 17 个版本查询导出；仅在通过 `Play.exe` 启动 `victoria3.exe` 时加载优化模块 |
| `V3Performance/Play.exe` | 校验游戏版本、配置 mimalloc 环境变量并按需启用优化的启动器（失败自动生成 `v3perf_error.log`） |
| `V3Performance/V3Performance.dll` | 二次校验游戏版本、启用 18 项优化特性并协调采样调度 |
| `V3Performance/V3Scheduler.dll` | 动态匹配活跃线程与物理核心（Windows 首选处理器提示） |
| `V3Performance/V3TaskQueue.dll` | 运行时 MinHook 签名校验与 18 项核心引擎/渲染优化实现 |
| `V3Performance/V3Memory.dll` | 配置 mimalloc 按需提交及回收延迟 |
| `V3Performance/MinHook-LICENSE.txt` | MinHook 1.3.4（BSD-2-Clause）许可声明 |

</details>

## 开发者指南

<details>
<summary><b>展开源码构建、测试复现与 Victoria 3 1.15.3 RVA 清单</b></summary>

### 源码构建与部署

环境要求：Windows x64、MSYS2 UCRT64（`g++` 13+，C++20）与 PowerShell。`build.ps1` 会按 `-Toolchain`、`$env:V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 或 `C:\msys64\ucrt64\bin` 自动定位工具链。

```powershell
# 关闭游戏后卸载旧版、构建常规版并部署（非默认 Steam 路径可传 -GameDir）
./deploy.ps1 -Uninstall
./build.ps1
./deploy.ps1 -GameDir 'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries'

# 编入剖析探针版本（仅用于诊断，会改变运行开销，不用于常规游玩）
./build.ps1 -TaskTiming
```

### 测试与基准复现

```powershell
python -B -m unittest test_v3 native.test_extract_pops
python -B benchmark.py base --year 1894
python -B benchmark.py tuned --year 1894
python -B compare.py .local/<base_run> .local/<tuned_run>
```

> 独立的离线人口批处理内核（`native/pop_batch.hpp`）目前仅用于算法验证，未接入游戏运行时。

### 引擎 RVA 证据（Victoria 3 `1.15.3`）

- **目标文件**：Steam Windows x64 `victoria3.exe`（`100,431,480` 字节）
- **SHA-256**：`e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`
- **静态基址**：`0x140000000`（所有地址均为 RVA，不可跨游戏版本直接沿用）

| RVA | 对应特性 / 说明 |
|---|---|
| `0x23DC8B0`、`0xF9ECF0`、`0x1097C70`、`0x6C2360` | `smart_pace`：五速渲染节流、主/会话事件唤醒与 `tick_in_flight` 重 tick 持续节流 |
| `0x147BB50`、`0x147BE00` | `release_short_label`、`yield_fast_skip`：短标签零分配与 11 处自愿让锁快跳 |
| `0x237D440` | `wait`：自适应 `PAUSE` 间隔的任务等待 |
| `0x1592910`、`0x996AD0` | `copy_slots`、`migration_direct_lookup`：经济迁移临时表复用与零拷贝直查 |
| `0xCBEE30` | `astar_fast`：A* 寻路世代标记数组、州通行缓存与精确堆比较 |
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

本项目源码采用 **MIT + NO CLAUDE License（MITNC-1.0 / MITNA，`LicenseRef-MITNC-1.0`）**，详见 [LICENSE](LICENSE)（因针对特定主体设限，属源码可用协议而非 OSI 开源协议）。`third_party/minhook` 保留原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
