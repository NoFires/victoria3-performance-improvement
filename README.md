<div align="center">

# V3 Performance

**《维多利亚 3》`1.15.3` 原生运行时性能优化补丁（Windows x64）**  
*Native Windows x64 runtime scheduler, smart Speed-5 render pacing, and engine optimizer for Victoria 3 `1.15.3`*

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-performance-improvement?label=Release&color=blue)](https://github.com/NoFires/victoria3-performance-improvement/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-performance-improvement/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-performance-improvement/actions/workflows/release.yml)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#安装与使用)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

[实测成绩](#实测性能提升) · [安装与使用](#安装与使用) · [报错排查与日志反馈](#报错排查与日志反馈) · [优化一览](#核心优化一览) · [更新日志](CHANGELOG.md) · [开发者指南](#开发者指南) · [贡献指南](CONTRIBUTING.md)

</div>

---

面向 Steam 正版《维多利亚 3》`1.15.3`（Windows x64）的轻量原生性能优化模块。通过运行时内存优化（MinHook）在全部 5 个统一 120 天基准场景中提升五速推进速度 **40%–180%（1.40×–2.80×）**（超大型后期 Mod 实测全面突破 **1 天/秒**，每周建造队列单日峰值卡顿最高降低 **6.91×**）、降低 CPU 周期消耗 **21%–46%** —— **不删任何 3D 模型、不降画质、不改玩法规则、不破坏存档兼容性**。

## 实测性能提升

同机 DX11、默认开箱配置（`v0.4.1`，无需额外环境变量，完整保留全部 3D 模型、贴图预算与原版模拟结果）。**统一测试口径**：全部 5 个存档均跳过首个预热月，从次月 1 日起连续测量 **120 个游戏日**（`1894`/`1902`/`1920` 为半年自动存档，`VC 1878`/`CWP 2009` 为月度自动存档，原版与优化版完全一致）：

| 测试场景（Mod 环境、120 天窗口、周结算次数） | 总耗时（原版 → v0.4.1） | 加速比 | 均耗 / 推进速度 | 常规日均耗时 | 周结算日均耗时 | 周结算日峰值 | CPU 周期变化 | 模拟一致性 |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| **1894 常规档**（*Naval Treaty Expanded* + *Iron & Steam: Naval Overhaul*，`1894.02.01–06.01`，`Thu ×18`） | `26.78 → 17.75 s` | **1.51×** | `0.223 → 0.148 s/d`（`4.48 → 6.76 d/s`） | `0.177 → 0.110 s` | `0.483 → 0.362 s` | `0.568 → 0.438 s`（`1.30×`） | **-21.1%** | 100% 一致（存档完全一致） |
| **1902 多线大战档**（*Naval Treaty Expanded* + *Iron & Steam: Naval Overhaul*，`1902.02.01–06.01`，`Fri ×17`） | `34.26 → 22.85 s` | **1.50×** | `0.286 → 0.190 s/d`（`3.50 → 5.25 d/s`） | `0.234 → 0.149 s` | `0.598 → 0.441 s` | `0.653 → 0.494 s`（`1.32×`） | **-26.2%** | 100% 一致 |
| **1920 后期经济档**（*工业与财富 / Industry & Wealth v3.0 DEV*，`1920.08.01–11.29`，`Wed ×17`） | `50.99 → 36.45 s` | **1.40×** | `0.425 → 0.304 s/d`（`2.35 → 3.29 d/s`） | `0.318 → 0.218 s` | `1.070 → 0.825 s` | `1.405 → 0.995 s`（`1.41×`） | **-20.7%** | 100% 一致 |
| **1878 超大型多国档**（*Victorian Century*，`1878.11.01–1879.03.01`，`Sun ×17`） | `258.41 → 115.45 s` | **2.24×** | `2.153 → 0.962 s/d`（`0.46 → 1.04 d/s`） | `1.698 → 0.766 s` | `4.912 → 2.148 s`（`2.29×`） | `6.928 → 3.463 s`（`2.00×`） | **-45.6%** | 100% 一致 |
| **2009 现代大型档**（*Cold War Project v0.3.1*，`2009.12.01–2010.03.31`，`Thu ×17`） | `297.05 → 105.92 s` | **2.80×** | `2.475 → 0.883 s/d`（`0.40 → 1.13 d/s`） | `0.556 → 0.390 s` | `14.102 → 3.869 s`（`3.64×`） | **`109.96 → 15.91 s`（`6.91×`）** | **-33.1%** | 100% 一致（存档完全一致） |

> [!NOTE]
> *Cold War Project* 2009 读档后首个预热周四（`2009.11.19`）的爆发卡顿亦从 `20.40 s` 降至 **`3.74 s`（`5.45×`**；先前 31 天专项复测中为 `21.04 s → 3.69 s`，**`5.70×`**）。完整测试数据、单点隔离筛选记录与哈希校验口径见 [RESULTS.md](RESULTS.md)。

## 安全承诺

- **绝不删模型、绝不降画质**：完整保留陆军前线/战场 3D 兵模、海军舰队与 1.15 模块化舰船挂件、城市建筑、地形与原版纹理流预算。远景/迷雾休眠仅在镜头拉高超出可视高度或处于实时战争迷雾时延后不可见实体同步，拉近镜头当帧即时恢复。
- **零玩法改动、零原文件修改**：仅在游戏运行内存中生效，不修改磁盘上任何 `victoria3.exe`、`.gui`、`.txt`、`defines` 或存档文件；每个钩子启用前均严格校验 EXE 哈希与入口/调用点机器码签名，不符即自动回退原版。
- **按需启用、无痕卸载**：正常通过 Steam 启动时，`version.dll` 仅原样转发系统版本 API，不激活任何优化；仅通过 `Play.exe` 启动时才启用本补丁。

## 安装与使用

1. 确认游戏为 **Steam Windows x64 正版 `1.15.3`**。
2. 前往 [GitHub Releases](https://github.com/NoFires/victoria3-performance-improvement/releases) 下载最新版 `V3Performance-*-win64-v3-1.15.3.zip`。
3. 将压缩包内的 `version.dll` 与 `V3Performance/` **直接解压**到 `Victoria 3\binaries\`（与 `victoria3.exe` 同级）：

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll
└── V3Performance\
    ├── Play.exe               <-- 保持 Steam 运行，双击此文件打开原版启动器并启用优化
    ├── V3Performance.dll
    ├── V3Scheduler.dll
    ├── V3TaskQueue.dll
    ├── V3Memory.dll
    └── MinHook-LICENSE.txt
```

> [!IMPORTANT]
> 请勿多套一层压缩包文件夹（例如 `Victoria 3\binaries\V3Performance-v0.3.1-...\V3Performance\Play.exe`），否则 `Play.exe` 无法在上级目录定位 `victoria3.exe`。请勿与其他同样占用 `binaries\version.dll` 的注入插件同时安装。

**日常使用与卸载**
- **默认打开启动器（v0.4.1+）**：双击 `Play.exe` 默认打开原版 Steam / Paradox 启动器，可自由调整 Mod 播放集与存档，点击开始游戏后补丁自动生效。
- **启动前自检与一键直启回退（v0.4.2+）**：`Play.exe` 不再静态依赖 `V3Memory.dll`，启动前会自动预检 `version.dll` 与 `V3Performance\` 下全部核心 DLL 的完整性与系统拦截状态；若原版启动器异常退出或未能拉起，会自动弹窗说明原因并支持一键跳过启动器直接启动游戏（沿用当前已启用 Mod 与全部优化），不会再静默无反应。
- **命令行直启与参数透传**：预留 `Play.exe --direct`（或 `Play.exe --quick`）跳过启动器直接启动游戏并原样透传其余游戏参数（如 `-continuelastsave`、`-debug_mode`）；如需通过 Steam 协议拉起可使用 `Play.exe --steam`。
- **临时回退原版**：直接从 Steam 正常启动游戏即可，保持 100% 原版无注入。
- **彻底卸载**：关闭游戏后删除 `binaries\version.dll` 与 `binaries\V3Performance\` 即可（源码构建用户可执行 `./deploy.ps1 -Uninstall`）。

## 报错排查与日志反馈

> [!TIP]
> **Windows 11 弹窗提示「`V3Memory.dll` 没有被指定在 Windows 上运行，错误状态 `0xc0e90002`」？**  
> 这不是文件损坏，而是 Windows 11 **「智能应用控制（Smart App Control）」** 拦截了未签名 DLL。解决步骤：  
> 1. 右键刚下载的 `.zip` 压缩包 → **属性** → 勾选底部的 **「解除锁定」** → 确定，然后用 7-Zip / WinRAR 重新解压覆盖到 `Victoria 3\binaries\`；  
> 2. 若仍被拦截，打开 **Windows 安全中心 → 应用和浏览器控制 → 智能应用控制设置** 将其关闭（注意：Windows 11 关闭该功能后需重置系统才能重新开启）。

从 **`v0.4.2`** 起，诊断日志已全面升级（单份 **`v3perf_error.log`** 即可定位绝大多数启动、卡顿、GUI 与联机问题）：自动记录启动与激活链、全量 43 项优化计数、开局前 14 天逐日与最慢 8 天（Top-8 过周峰值）分项耗时拆解、GUI / 引擎去重错误环、联机不同步（OOS）差异类别与掉线事件，并在活跃游玩期间每 60 秒自动追加快照、遇到 `>= 1.5 s` 严重卡顿或联机异常时即时落盘（超过 2 MiB 自动轮转至 `v3perf_error.prev.log`，全程自动脱敏 Windows 用户名路径与 SteamID）。

- **默认日志路径**：`<Victoria 3>\binaries\V3Performance\v3perf_error.log`
- **备用日志路径**（当游戏目录无写权限时自动回退）：`%TEMP%\v3perf_error.log`

| 日志中的 `reason` / 现象 | 含义与自查方式 |
|---|---|
| `smart_app_control_blocked`（`0xc0e90002` / Win32 `4551`、`577`） | 被 Windows 11「智能应用控制（Smart App Control）」策略拦截。按上方提示对压缩包「解除锁定」后重新解压，或在 Windows 安全中心关闭智能应用控制。 |
| `dll_corrupt_or_blocked` | `version.dll` 或 `V3Performance\` 下 4 个核心 DLL 之一缺失、0 字节、解压残缺或被杀毒软件（Defender / 360 / 火绒等）隔离；日志已记录实际大小与 SHA-256，重新用 7-Zip/WinRAR 解压或将 `V3Performance\` 加入杀毒白名单即可。 |
| `exe_not_found` | 未在 `Play.exe` 上级目录找到 `victoria3.exe`，通常是解压多套了一层目录，请对照上方目录树调整。 |
| `version_dll_missing` | `binaries\` 下缺少 `version.dll`，请将压缩包内的 `version.dll` 一并解压到 `binaries\`。 |
| `armed_token_invalid_or_expired` | `Play.exe` 写入的限时启动授权令牌（有效期 15 分钟）已过期或损坏，重新双击 `Play.exe` 启动即可。 |
| `size_mismatch` / `sha256_mismatch` | 本机 `victoria3.exe` 与 Steam 正版 `1.15.3` 不一致（如其他小版本、测试分支、非 Steam 版或已改写 EXE）。 |
| `open_failed` / `hash_failed` | `victoria3.exe` 被杀毒软件/其他进程独占锁定或权限不足，尝试关闭占用程序或添加杀毒白名单。 |
| `prepare_*` / `mh_*` | 游戏启动后运行时签名校验或钩子挂载失败，可能与其他注入工具/覆盖层冲突。 |
| 启动器异常退出 / 未弹出窗口 | `v0.4.2` 起 `Play.exe` 会在检测异常后自动弹窗提供「一键跳过启动器直接启动游戏」选项（也可手动运行 `Play.exe --direct`），并将退出码写入 `v3perf_error.log`。 |

如果以上自查仍无法解决，请直接前往 [GitHub Issues](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md) 提交反馈，并将 **`v3perf_error.log`** 全文贴上（日志已自动脱敏用户目录名与 SteamID，不含任何账号隐私）。

## 常见问题（FAQ）

<details>
<summary><b>弹窗报「V3Memory.dll 没有被指定在 Windows 上运行（0xc0e90002）」或双击 Play.exe 没反应怎么办？</b></summary>

1. **报错 `0xc0e90002`**：由 Windows 11「智能应用控制（Smart App Control）」拦截未签名 DLL 引起，文件本身正常。请先右键 `.zip` 压缩包 → **属性** → 勾选 **「解除锁定」** 后用 7-Zip / WinRAR 重新解压；若仍拦截，需在 **Windows 安全中心 → 应用和浏览器控制 → 智能应用控制设置** 中关闭。
2. **报错缺失/损坏 DLL 或杀软拦截**：从 **`v0.4.2`** 起 `Play.exe` 已移除对 `V3Memory.dll` 的静态导入，启动前会逐一预检全部 5 个 DLL 并明确告知是哪个文件缺失、损坏还是被系统/杀软拦截。
3. **双击 `Play.exe` 后 Paradox 启动器未弹出**：从 **`v0.4.2`** 起 `Play.exe` 会自动等待并检测 `dowser.exe` 退出码与启动器进程，一旦检测到启动器失败会弹窗提供 **「一键直接启动游戏」** 选项；也可在命令行直接运行 `Play.exe --direct` 跳过启动器启动。

</details>

<details>
<summary><b>五速画面会不会卡？点击菜单或暂停会不会延迟？</b></summary>

默认在单机五速无操作期间（开局前 4 天启动宽限期结束后）自动启用自适应渲染节流（常规 50 ms / 重 tick 期间最高 150 ms）并按每日一次节拍刷新静态 UI 数据绑定，以把更多 CPU 与世界锁时间留给模拟计算；一旦检测到鼠标移动/点击/滚轮/键盘操作、打开面板、暂停或切换 1–4 速，会在 `< 1 ms` 内立即恢复原生帧率与全量 UI 刷新。如需自定义参数，可设置环境变量 `V3PERF_PACE_MS`（基础节流 `0..100` ms，默认 `50`）、`V3PERF_PACE_MAX_MS`（重 tick 上限 `50..250` ms，默认 `150`）与 `V3PERF_GUI_TICKS`（无操作 UI 刷新跨度 `1..8` tick，默认 `4` 即每日 1 次）。

</details>

<details>
<summary><b>兼容大型 Mod 与多人联机吗？</b></summary>

- **常规 Mod**：兼容不改写底层 EXE 的经济、历史、地图与玩法 Mod（已实测 *工业与财富 v3.0 DEV*、*Victorian Century* 与 *Cold War Project v0.3.1* 等大型 Mod）。
- **多人联机**：本补丁主要面向单机模式验证；进入联机状态后，核心调度、渲染节流与主要模拟快路径（含 `astar_fast`、`pop_qual_fast`、`migration_direct_lookup`、`diplomacy_fast`、`modifiers` 等）均会自动回退原版。

</details>

<details>
<summary><b>为什么内存占用变化不大？</b></summary>

DX11 下的高私有提交量主要来自 Windows WDDM 显卡驱动后备提交与引擎必需的地形/加载缓冲。本项目坚持不通过删模型或降贴图画质换取内存数字，实测内存降幅为 `-0.1%` 至 `-2.0%`。

</details>

## 核心优化一览

共包含 **27 项生产特性**（完整位掩码见 [native/scheduling/features.hpp](native/scheduling/features.hpp)）：

| 类别 | 特性标识 | 优化内容 |
|---|---|---|
| **渲染与调度** | `smart_pace`、`adaptive_pace` | 单机无操作五速自适应渲染节流（含重 tick 持续节流与开局 4 天确定性宽限期）、主/会话线程双向事件唤醒，操作/暂停 `< 1 ms` 即时恢复 |
| | `gui_update_skip` | 无操作五速期间按每日节拍跳过重复 UI 控件树重算（不删任何画面/3D 模型，操作、焦点切换或脏标记变化当帧即刷新） |
| | `yield_fast_skip`、`release_short_label` | 跳过 11 处无效自愿让锁构造，消除短标签堆分配 |
| | `wait` | 按本机 `PAUSE` 耗时自适应校准任务等待轮询间隔 |
| | `V3Scheduler.dll`、`V3Memory.dll` | 动态提示 Windows 将忙线程调度至可用物理核（不改硬亲和性）；启用 mimalloc 按需提交与平滑回收延迟 |
| **经济与贸易** | `queue_eval_fast` | 建造队列与投资池评估 O(1) 计数索引与热路径缓存，大幅消除大型后期档每周建造队列卡顿（实测周峰值卡顿最高降低 6.91×，单日节省 94 秒），100% 保持原版建造顺序与结果 |
| | `state_trades_fast` | 州贸易更新作用域内对只读市场贸易条约与商品成本查询启用线程本地缓存，退出作用域立即按代失效 |
| | `market_delta_fast` | 零堆分配内联市场商品增量评估，复用未变商品中间项并严格复现原版定点数溢出与裁剪语义 |
| **人口与政治** | `migration_commit_fast`、`migration_direct_lookup`、`copy_slots` | 经济迁移提交批处理与零拷贝直查，消除内循环双份哈希表分配、拷贝与逐州重复提交开销 |
| | `pop_set_fast` | 为利益集团与政治运动人口集合移除维护精确影子索引，将 `O(N)` 线性扫描优化为 `O(1)` 原位尾交换并保持完全一致顺序 |
| | `cnpm_fast` | 文化/政治运动生成评估的并行化与线程状态安全绑定，保持确定性归并顺序 |
| | `pop_qual_fast` | 人口职业资格转移快路径，避免逐职业重复查询与拆分乘法 |
| **AI 与寻路** | `astar_fast`、`supply_astar_fast` | 陆海补给与路径双套 A* 寻路世代标记数组、州通行缓存、`UpdateAI` 只读阶段补给路线缓存与精确堆比较 |
| | `diplomacy_fast`、`fast_isqrt` | 消除外交动作筛选中的临时表分配，提供 MXCSR 精确 SSE2 整数开方 |
| | `modifiers`、`pricing_grain`、`market_grain`、`construction_grain` | 细分修正节点、州价格、市场更新与建造队列并行粒度，不改变作业数与归并顺序 |
| | `compact_save` | 预估压缩存档总长以降低写入期间的多余缓冲区扩容峰值 |
| **地图与交互** | `map_diorama_opt` | 镜头远高于可视高度或处于实时战争迷雾时延后不可见实体同步，拉近即恢复 |
| | `marker_diff_fast` | 平坦标记数组等长无重叠且字节完全一致时直接短路 |
| | `military_gui_cache` | 对 4 处未缓存军事编队只读 GUI 查询启用零堆分配线程本地缓存，命令或选择变化时立即失效 |

<details>
<summary><b>查看发布包文件清单</b></summary>

| 文件 | 作用 |
|---|---|
| `version.dll` | 转发系统 17 个版本查询导出；仅在通过 `Play.exe` 启动 `victoria3.exe` 时加载优化模块 |
| `V3Performance/Play.exe` | 零外部 DLL 静态依赖；启动前预检全部 5 个 DLL（含 Smart App Control 识别）、校验游戏版本、配置 mimalloc 环境变量并默认打开原版启动器（异常自动弹窗一键直启，支持 `--direct` / `--quick` / `--steam`，失败自动生成 `v3perf_error.log`） |
| `V3Performance/V3Performance.dll` | 二次校验游戏版本、启用 27 项优化特性并协调采样调度 |
| `V3Performance/V3Scheduler.dll` | 动态匹配活跃线程与物理核心（Windows 首选处理器提示） |
| `V3Performance/V3TaskQueue.dll` | 运行时 MinHook 签名校验与 27 项核心引擎/渲染优化实现 |
| `V3Performance/V3Memory.dll` | 配置 mimalloc 按需提交及回收延迟 |
| `V3Performance/MinHook-LICENSE.txt` | MinHook 1.3.4（BSD-2-Clause）许可声明 |

</details>

## 开发者指南

### 文档导航

| 文档 | 内容说明 |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | 贡献指南、四项开发铁律、环境搭建、测试命令与新增优化的标准流程 |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 模块加载链、27 项生产特性位表、已淘汰实验复盘、诊断系统与离线测试矩阵 |
| [docs/ENGINE_RE_NOTES.md](docs/ENGINE_RE_NOTES.md) | Victoria 3 `1.15.3` 关键 RVA / 结构偏移 / ABI / 锁顺序、已排除陷阱与基准口径 |
| [docs/ROADMAP_SPECS.md](docs/ROADMAP_SPECS.md) | 已通过 Gate-1 PE 复核的后续优化与联机阶段实现蓝图（`W8-INV-SCORE` / `M2` / `M3A` / `M3B`） |
| [RESULTS.md](RESULTS.md) | 统一 5 × 120 天标准化实测表、100 年长程验证与历代隔离筛选记录 |

> **目录约定**：`docs/` 统一用于沉淀与更新脱敏后的项目公开知识；`.local/` 仅保存本地测试存档、压测原始日志与本机配置（已由 `.gitignore` 忽略，永不入库）。

<details>
<summary><b>展开源码构建、测试复现与 Victoria 3 1.15.3 RVA 清单</b></summary>

### 源码构建与部署

环境要求：Windows x64、MSYS2 UCRT64（`g++` 13+，C++20）与 PowerShell。`build.ps1` 会按 `-Toolchain`、`$env:V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 或 `C:\msys64\ucrt64\bin` 自动定位工具链。

```powershell
# 关闭游戏后卸载旧版、构建常规版并部署（非默认 Steam 路径可传 -GameDir）
./deploy.ps1 -Uninstall
./build.ps1
./deploy.ps1 -GameDir '<Victoria 3>\binaries'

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

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](LICENSE)（基于行为约束的源码可用协议，规定了「No Capture」使用条款，非 OSI 开源协议）。`third_party/minhook` 保留原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
