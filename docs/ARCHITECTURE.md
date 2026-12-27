# V3Performance 架构设计（Architecture）

**简体中文** | [English](en/ARCHITECTURE.md)

本文档面向外部贡献者与二次开发者，说明 **V3Performance（v0.4.2）** 的完整模块加载链、27 项生产特性位清单（含已淘汰位与避坑归档）、`v3perf_error.log` / `mp_gui_diag` 诊断体系，以及离线单测矩阵。

> 目标版本：《维多利亚 3》Steam Windows x64 `1.15.3`（映像校验与底层 RVA 细节见 [ENGINE_RE_NOTES.md](ENGINE_RE_NOTES.md)，后续开发蓝图见 [ROADMAP_SPECS.md](ROADMAP_SPECS.md)）。
>
> **仓库目录约定**：`docs/` 统一沉淀和维护严格脱敏的项目公开知识（架构、逆向笔记、已否决死路与路线图蓝图）；`.local/` 仅存放本地测试存档、实机压测原始日志、临时构建中间产物与本机工具链配置（已由 `.gitignore` 忽略，永不入库）。

---

## 1. 模块组成与启动加载链

发布包共 6 个文件，全部位于游戏目录 `<Victoria 3>\binaries\` 下，**不修改游戏本体任何磁盘文件**，也不影响从 Steam 直接启动的原版纯净运行：

```text
<Victoria 3>\binaries\
├── version.dll                       # 系统版本 API 透明转发代理（普通启动零侵入）
└── V3Performance\
    ├── Play.exe                      # 防呆启动器（零 V3Memory.dll 静态依赖）
    ├── V3Performance.dll             # 主控引擎（版本校验、VEH/UEF、1s 监控与日志落盘）
    ├── V3TaskQueue.dll               # MinHook 挂钩核心（27 项优化 + Stage M1 12 处只读诊断）
    ├── V3Scheduler.dll               # Windows CPU-Set 软亲和提示（不改硬亲和）
    └── V3Memory.dll                  # mimalloc 环境/选项只读回读与实验对象池
```

许可原文由 `native/licenses.rc` 直接读取仓库中的 `LICENSE` 和 `third_party/minhook/LICENSE.txt`，作为资源嵌入 `Play.exe`。在仓库根目录构建，确保 `windres.exe` 能定位两份原文。运行 `Play.exe --licenses` 可在游戏校验前查看。打包时检查两份原文是否完整，旧版七文件基准仍可在 `compare.py` 中读取。

### 1.1 完整加载时序

```mermaid
flowchart TD
    A["Play.exe (无 V3Memory.dll / MinGW 运行时依赖)"] -->|"1. 5-DLL 预检 (PE/SHA-256/LoadLibraryExW + Smart App Control 识别)"| B["设置 MIMALLOC_* & V3PERF_ACTIVE=1<br/>写入 900s 一次性 .launch_armed"]
    B -->|"默认模式"| C["启动 <Victoria 3>\\launcher\\dowser.exe<br/>监视 5s 退出码 + 3s 进程存活"]
    B -->|"--direct / --quick"| D["直接启动 victoria3.exe"]
    B -->|"--steam"| E["ShellExecute steam://rungameid/529340"]
    C -->|"异常退出且无启动器/游戏存活"| F["双语弹窗提供一键直启回退"]
    C --> G["victoria3.exe 加载同目录 version.dll"]
    D --> G
    E --> G
    F --> D
    G -->|"DllMain (严格遵守 Loader Lock: 仅栈上检查 V3PERF_ACTIVE 或 .launch_armed 存在)"| H{"已激活?"}
    H -->|"否 (原版 Steam 启动)"| I["仅透明转发 17 个 Win32 version API"]
    H -->|"是"| J["CreateThread -> StartPerformance (Loader Lock 外)"]
    J -->|"消费并删除 .launch_armed<br/>设置 V3PERF_ACTIVATE_VIA=env|token<br/>Pin 自身并 LoadLibraryExW"| K["V3Performance.dll::V3Run()"]
    K -->|"1. 校验 victoria3.exe 体积与 SHA-256<br/>2. runtime::install (VEH/UEF/日志)<br/>3. V3StartTasks(mode, record)"| L["V3TaskQueue.dll (MinHook 批量装钩 + mp_gui_diag)"]
    K -->|"4. 1s 后台巡检循环"| M["V3ScheduleSample (V3Scheduler.dll)<br/>V3MemorySnapshot (V3Memory.dll)<br/>V3HasPendingDiagAlert / 60s 活跃快照"]
```

### 1.2 各模块关键职责与安全边界

| 模块 | 核心源文件 | 职责与硬性约束 |
|---|---|---|
| `Play.exe` | `native/play.cpp`, `native/play_launch.hpp` | **零 `V3Memory.dll` 静态导入**（仅依赖 `CRYPT32.dll`、`KERNEL32.dll`、`USER32.dll` 与 UCRT），内联设置 `MIMALLOC_EAGER_COMMIT=0`、`MIMALLOC_DECOMMIT_DELAY=10`、`MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`；启动前校验 `version.dll` 与 4 个核心 DLL（文件打开、非空 `<= 64 MiB`、x64 PE 头、`CryptHashCertificate2` SHA-256、`LoadLibraryExW(..., DONT_RESOLVE_DLL_REFERENCES)`），识别 Windows 11 Smart App Control 拦截（Win32 `4551` / `0xC0E90002` 与 `577`）并给出双语指引；写入 900 秒一次性 `.launch_armed` 令牌；默认拉起 `dowser.exe` 并在异常退出时提供一键直启回退。 |
| `version.dll` | `native/bootstrap/version.cpp` | 转发全部 17 个系统 `version.dll` 导出至 `%SystemRoot%\System32\version.dll`。`DllMain` **严禁堆分配、CRT 锁、打开文件或 `LoadLibrary`**，仅用栈缓冲调用 `GetEnvironmentVariableW` / `GetFileAttributesW`。工作线程 `StartPerformance` 在 Loader Lock 外读取并立即删除 `.launch_armed`（失效时记录 `reason=armed_token_invalid_or_expired`）、设置 `V3PERF_ACTIVATE_VIA`、`GET_MODULE_HANDLE_EX_FLAG_PIN` 锁定自身并加载 `V3Performance.dll`。 |
| `V3Performance.dll` | `native/engine.cpp`, `native/build_id*.hpp`, `native/runtime_diag.hpp`, `native/diag_log.hpp` | 核验宿主 `victoria3.exe` 大小与 SHA-256；注册 VEH/UEF 崩溃捕获；调用 `V3StartTasks`；每秒轮询 CPU 拓扑与内存快照；玩家会话中（`!record && mode != memory_only`）每秒检查 `V3HasPendingDiagAlert()`（命中即落盘 `diag_alert`），每 60 秒比对**纯模拟活动计数指纹**（跳过空闲帧与 UI 帧计数），仅在游戏真实推进时追加 `periodic_snapshot`；退出时在 `DLL_PROCESS_DETACH` 写入 `session_exit`。 |
| `V3TaskQueue.dll` | `native/scheduling/tasks.cpp` 及各子系统 `.cpp` | 校验 `v3::feature::valid(mode)`；各子模块在 `MH_CreateHook` 前逐一核验 24 字节 PE 签名，任一核心模块失败即整批 `MH_Uninitialize()` 回退；`mp_gui_diag::prepare` 采用按钩子优雅降级（永不阻塞 `V3StartTasks`）；统一执行 `MH_EnableHook(MH_ALL_HOOKS)`。导出 `V3StartTasks`、`V3TaskStats(19)`、`V3ExtraStats(43)`、`V3FormatDiagSummary`、`V3HasPendingDiagAlert`。 |
| `V3Scheduler.dll` | `native/scheduling/worker.cpp`, `topology.hpp` | 读取 `GetProcessDefaultCpuSets` / `GetSystemCpuSetInformation`，按最近 CPU 周期增量对活跃工作线程设置 `SetThreadIdealProcessorEx` 软提示；**永不修改硬亲和掩码或线程显式 CPU Set**。 |
| `V3Memory.dll` | `native/memory/options.cpp`, `task_objects.cpp` | 提供 `V3PrepareMemory`、`V3MemorySnapshot`（通过 `VirtualQuery` + `ReadProcessMemory` 只读验证内置 mimalloc 选项表 `base+0x5436bb0`）、`V3CommitSnapshot`（只读 `base+0x5beb4c0`）以及未默认启用的实验任务对象池（`feature::pool`）。 |

---

## 2. 特性位完整清单（`native/scheduling/features.hpp`）

默认玩家组合 `v3::feature::player = 3816307413915568132ULL`（**27 项生产特性**），全部经过单点隔离筛选与 5 存档确定性核验。

### 2.1 27 项默认启用的生产特性

| 子系统 | Bit | 常量名 | 对应实现 | SP 门控 (`0x5c9d578==0`) | 核心机制 |
|---|---:|---|---|:-:|---|
| **调度与等待** | 2 | `wait` | `native/scheduling/tasks.cpp`, `native/wait/` | 否 | 校准后短自旋等待（`0x237d440`），降低任务唤醒抖动。 |
| **调度与等待** | 33 | `release_short_label` | `native/scheduling/pace.cpp` | 否 | 省略高频自愿让锁点的 19 字节固定标签构造（`0x147bb50`）。 |
| **调度与等待** | 38 | `yield_fast_skip` | `native/scheduling/pace.cpp` | 否 | 快速跳过 `enabled=0, limited=1` 空让锁构造及无渲染请求时的 `0x147be00`。 |
| **节流与 UI** | 32 | `smart_pace` | `native/scheduling/pace.cpp` | **是** | 仅单机五速无输入时将渲染节流至 50 ms（20 Hz），配合会话唤醒事件与开局 96h 宽限期，输入/暂停 `<1 ms` 恢复。 |
| **节流与 UI** | 52 | `adaptive_pace` | `native/scheduling/pace.cpp` | **是** | 依赖 bit 32；在重 tick 在途时自适应将帧间隔平滑延展至 150 ms（`V3PERF_PACE_MAX_MS`）。 |
| **节流与 UI** | 53 | `gui_update_skip` | `native/gui/gui_update_fast.cpp` | **是** | 依赖 bit 32；单机五速无操作、无焦点变化、无脏标记时每 4 tick（1 游戏日）执行一次 `0x38d6550` 控件树遍历并维护 `0x4bc` 邮戳。 |
| **节流与 UI** | 42 | `military_gui_cache` | `native/gui/military_cache.cpp` | **是** | 为 4 处无原生缓存的军事面板绑定函数（`0x1a86640/720/810/aa0`）建立 2048 槽 TLS 缓存，在命令与选择变更时即时失效。 |
| **内存与存档** | 21 | `compact_save` | `native/memory/save_capacity.cpp` | **是** | 优化本地保存时的缓冲预留与扩容行为，减少大档保存时的重复搬移。 |
| **人口与迁移** | 11 | `copy_slots` | `native/population/migration.cpp` | **是** | 复用迁移查找表缓冲，避免重复分配。 |
| **人口与迁移** | 45 | `migration_direct_lookup` | `native/population/migration.cpp` | **是** | 依赖 bit 11；在只读迁移查询期间直接寻址原表，100% 消除表拷贝。 |
| **人口与迁移** | 50 | `migration_commit_fast` | `native/population/migration_commit.cpp` | **是** | 经济迁移提交快路径（`0x15997f0`/`0x14ecae0`/`0x14ef070`），TLS 缓存国家/文化/歧视与目标评分。 |
| **人口与迁移** | 44 | `pop_qual_fast` | `native/population/pop_fast.cpp` | **是** | 人口资质计算快路径（`0xE7A330`/`0xE83730`）。 |
| **人口与迁移** | 54 | `cnpm_fast` | `native/population/cnpm_fast.cpp` | **是** | 文化/政治运动生成评估（`0xe5edd0`）并行化与确定性归并（含 TLS 槽位 0 校验）。 |
| **人口与迁移** | 60 | `pop_set_fast` | `native/population/pop_set_fast.cpp` | **是** | 为利益集团与政治运动的人口集合（`0x0fb4c60/e10`、`0x0e65b10/cd0`）维护 `SRWLOCK` 影子索引，实现 `O(1)` 原位尾交换删改。 |
| **经济与市场** | 15 | `modifiers` | `native/population/parallel.cpp` | **是** | 修正器并行任务粒度优化。 |
| **经济与市场** | 28 | `pricing_grain` | `native/population/parallel.cpp` | **是** | 价格更新并行块粒度调优。 |
| **经济与市场** | 31 | `market_grain` | `native/population/parallel.cpp` | **是** | 市场更新并行块粒度调优。 |
| **经济与市场** | 34 | `construction_grain` | `native/population/parallel.cpp` | **是** | 建造更新并行块粒度调优。 |
| **经济与市场** | 49 | `state_trades_fast` | `native/economy/state_trades_fast.cpp` | **是** | `UpdateStateTrades`（`0xde08e0`）作用域内对 `0x941960` 与 `0xdd6260` 建立按代失效的定长 TLS 缓存。 |
| **经济与市场** | 55 | `market_delta_fast` | `native/economy/market_delta_fast.cpp` | **是** | 市场商品增量评估（`0x10434d0`/`0xc89450`）零堆分配内联快路径，逐位复现定点溢出与裁剪。 |
| **经济与市场** | 61 | `queue_eval_fast` | `native/economy/queue_eval_fast.cpp` | **是** | `0x0918e00` 作用域内用 7 钩子 TLS `O(1)` 索引替代多国队列计数、单队列扫描（`0x08c60a0`）、跨国投资分桶（`0x09649b0`）与无提示校验（`0x08f72b0`/`0x0dda1c0`/`0x1867ba0`），由 `0x08f78f0` 精确维护翻转增量。 |
| **AI 与寻路** | 35 | `diplomacy_fast` | `native/ai/fast_paths.cpp` | **是** | AI 外交评分与常用关系查表快路径。 |
| **AI 与寻路** | 36 | `fast_isqrt` | `native/ai/fast_paths.cpp` | 否 | 逐位精确的定点整数平方根快路径（纯无状态数学）。 |
| **AI 与寻路** | 43 | `astar_fast` | `native/ai/astar_fast.cpp` | **是** | 陆海战略 A* 寻路（挂钩 `0xCBEE30`，内调通行性辅助 `0x1528450`）零分配 TLS 开放集与通行性缓存。 |
| **AI 与寻路** | 58 | `supply_astar_fast` | `native/ai/supply_astar_fast.cpp` | **是** | 补给网络双生 A* 加速及 `UpdateAI`（`0x165c4c0`/`0x16e1e40`）作用域持续通行/路线缓存。 |
| **地图渲染** | 40 | `map_diorama_opt` | `native/map/diorama_opt.cpp` | **是** | 跳过无海战时的海战侧同步与高空远景下的 `0x28b81a0` 重建，拉近视角 0 帧恢复原生重建。 |
| **地图渲染** | 41 | `marker_diff_fast` | `native/map/marker_diff.cpp` | **是** | 地图标记差量对比，跳过未变化标记的重复刷新。 |

### 2.2 诊断/实验专用位与 `valid()` 互斥规则

- **仅在 `-DV3_PROFILE` 构建中合法的诊断位**（Release 构建中 `v3::feature::valid()` 一律拒绝）：
  - `timing`（bit 7）及其子位（`render_budget`, `short_label`, `wake`, `observe_calls`, `trivial_action`, `observe_save`, `pulse_filter`, `fast_rate`, `country_grain`, `audit_lookup`, `direct_lookup`, `audit_distance`, `fast_distance`, `widget_counts`）。
  - `search` 族（`observe_search`, `pause_search`, `adaptive_search`，彼此互斥且与 `pricing_grain`/`market_grain` 互斥）。
  - `opt_probe`（bit 37，与 `timing`、`wall_profile`、`map_diorama_opt`、`military_gui_cache` 互斥）。
  - `wall_profile`（bit 46，与 `timing`、`opt_probe` 互斥；启用时跳过与已启用优化位冲突的内层探针）。
- **未进默认组合的保留开关**：`batch`（bits 0–1）、`pool`（bit 3）、`growth`（bit 4）、`init_rows`（bit 5）、`memory_only`（bit 6，独占模式）、`migration`（bit 8）、`quick_wait`（bit 14，与 `wait` 互斥）、`smart_lock_gate`（bit 39，依赖 `smart_pace`，见下节淘汰说明）。
- **单机基准实验**。位 63 `command_id_index` 依赖 `smart_pace` 的命令作用域。仅允许在记录基准的 `player | command_id_index` 组合上启用，正式构建也可显式测试。默认不安装该挂钩，也不分配索引表。启用时只在准备阶段分配一次约 512 KiB 的工作区。列表长度超出 128 至 32,768、输出非空、联机、重入或工作区忙时走原版。仅 `player | command_id_index` 这个显式组合保留玩家版的实时 CPU 调度，其他显式掩码仍隔离调度。复测步骤见[单项优化实验](BENCHMARKING.md#单项优化实验)。

### 2.3 已淘汰/清理的实验位与历史死路（请勿重复踩坑）

| 已淘汰位/方案 | 原目标 | 淘汰实测依据 |
|---|---|---|
| **bit 47** (`migration_fast`) | 旧版迁移热路径实验 | 已被 `migration_direct_lookup`（45）与 `migration_commit_fast`（50）全面替代，代码已移除。 |
| **bit 48** (`investment_fast`) | `0x1868f70` 无锁化 + `0x929a10` 1 槽缓存 | 实测收益低于噪音阈值，已被移除以收紧维护面。 |
| **bit 51** (`state_trades_inplace`) | `UpdateStateTrades` 原地改写实验 | 存在状态交互复杂度且无净收益，已移除。 |
| **bit 56** (`investment_parallel_fast`) | 投资池并行分支优化 | 实机基准中并行分支实际触发 **0 次**，零收益，已移除。 |
| **bit 57** (`map_marker_idle_skip`) | 空闲跳过地图标记更新 | 存在潜在视觉延迟风险且已被 `gui_update_skip` + `marker_diff_fast` 覆盖，已移除。 |
| **bit 59** (`tariff_cache_fast`) | 关税计算缓存 | 单点隔离未体现稳定净收益，已移除。 |
| **原 bit 61** (`enqueue_eval_fast`) | 早期入队评估缓存实验 | 单点隔离实测**回退 `+1.598 s`**，已彻底移除并将 bit 61 重新分配给验证有效的 `queue_eval_fast`。 |
| **bit 39** (`smart_lock_gate`) | 抑制 `0x1480316` 无条件让锁 | 1894 与 1902 双档隔离均稳定回退（`+0.647 s` / `+0.913 s`），未进入 `player`。 |
| `pop_religion_dedup` / `pop_remove_sse2` | 人口去重与 SSE2 删元素 | 1902 隔离均回退（`+0.154 s` / `+0.496 s`），已移除。 |
| `vc_task_grain` / `invest_dedup` | 调整国家块粒度 / 投资去重 | VC 1878 隔离证明长尾在单国/单市场内部且去重仅命中 103 次，无净收益，已移除。 |

---

## 3. 诊断日志架构（`v3perf_error.log` v0.4.2 + Stage M1 `mp_gui_diag`）

v0.4.2 将单份 `V3Performance\v3perf_error.log` 升级为涵盖“启动激活 → 运行期卡顿/报错/联机异常 → 崩溃/退出收尾”的全链路零配置诊断文件。

### 3.1 落盘通道与防膨胀机制

- **日志文件与轮转**（`native/diag_log.hpp`）：默认写入 `<Victoria 3>\binaries\V3Performance\v3perf_error.log`（无写权限时自动回退至 `%TEMP%\v3perf_error.log`）；文件超过 **`2 MiB`（`2,097,152 B`）** 时原子轮转为 `.prev`。
- **触发时机**（`native/engine.cpp`、`native/runtime_diag.hpp`、`native/play.cpp`、`native/bootstrap/version.cpp`）：
  1. **启动与激活**：`Play.exe` 记录 `launch_started` / `launch_attempt` / `launch_result` / `dll_corrupt_or_blocked` / `smart_app_control_blocked`；`version.dll` 记录失效令牌或设置 `activate_via=env|token`；`V3Run()` 记录 `session_active`。
  2. **玩家实时快照（基准模式零开销）**：仅当 `!record && mode != memory_only` 时启用（自动化测试 `V3PERF_TEST_TRACE` 期间**零额外磁盘写入**）：
     - 每 **1 秒** 轮询 `V3HasPendingDiagAlert()`：出现首例 OOS、`"Out of sync! Invalid command"`、Nakama/Steam 断线或 `>= 1500 ms` 卡顿（带 15 秒冷却）时立即写入 `diag_alert`。
     - 每 **60 秒** 计算纯模拟活动计数指纹（`task[0..18]` + `extra[0]` + `extra[2..21]` + `extra[24..42]`，刻意跳过空闲也会增长的 `frames_rendered` 与 `gui_upd_skips/runs`），仅当指纹变化时写入 `periodic_snapshot`，暂停或主菜单停留时 **0 刷屏**。
  3. **崩溃与正常退出**：VEH/UEF 捕获致命异常（使用 `g_crash_logged` 原子一次闩与 `static char buf[8192]` 避免 `STACK_OVERFLOW` 下爆栈），进程退出时 `log_session_exit()` 补记终态摘要。
- **运行计数**（`format_runtime_counters`）：读取 `V3TaskStats[19]` 和 `V3ExtraStats[43]` 共 62 个槽位，摘要输出 49 个字段，其中 6 个来自 task，43 个来自 extra（含全部 v0.4.x 新增计数 `trade_*`、`mc_*`、`gui_upd_*`、`cnpm_*`、`mkt_*`、`sup_*`、`pop_*`、`qev_*`）。

### 3.2 `native/diag/mp_gui_diag` 只读遥测引擎

- **12 处只读 MinHook 挂钩**（11 处核心 + 第 12 处 `0x167fca0` 仅在未启用 `timing`/`wall_profile` 时启用，且与 `wall_profile.cpp` 双向互斥）。每个钩子独立校验 24B PE 签名并记录位掩码 `hooks_mask`，单个失败仅优雅降级，**永不影响 `V3StartTasks` 成功启动**。
- **3 个共享原子观察者槽位**：`0x366bae0`（`xfer_start`）、`0x3695090`（`hotjoin_ser`）、`0x3b6cb60`（`steam_send`）对外暴露 `set_*_observer()`，供未来 Stage M3 复用而不产生二次挂钩冲突。
- **VEH / 崩溃零死锁保障**：全部 4 把内部锁均为不可嵌套的叶级 `std::atomic_flag`，通过有界退避 `SpinGuard(flag, 2000)` 获取；即便业务线程在持锁瞬间崩溃，VEH 调用 `V3FormatDiagSummary` 也会在极短自旋后跳过该段，绝不死锁。
- **零堆分配静态环形缓冲与隐私脱敏**：
  - `first_14_days[14]`（首个在局运行起前 14 天逐日记录）+ `top_8_slowest_days[8]` + 7 档日耗时直方图（`<250ms` 至 `>=15s`），每条归因 `dur_ms` / `qev_0918_ms` / `inv_167fca0_ms` / `gfx_ms` / `sess_cmd_ms`，**严格排除暂停与主菜单时间**。
  - 汇总 `queue_eval_fast::diag_snapshot()`（Release 级 QPC 统计 `on_0918e00` 调用/总耗时/峰值，以及批处理 `mp_bypass`、`tooltip_bypass`、`ungated_08c60a0/09649b0/0dda1c0`）。
  - `LogEntry[64]`：`CPdxLog::Log` 按 `(file_basename_hash, line, cat, level)` 做 FNV-1a 去重计数，强制截断 `<= 65536` / 拷贝 `<= 191 B`，自动清洗 `\r\n` 并将 Windows 用户目录脱敏为 `\Users\<user>\`。
  - `FreezeEntry[32]`（`>250 ms` 的 `gfx`/`sess_cmd`/`hotjoin_ser`/`day_tick` 卡顿）、`OosReport`（最多 16 项发散校验分类）、`DisconnectEntry[8]`（SteamID 经 `fnv1a_32_u64` 单向哈希，永不落盘明文 SteamID）、`ClickDropEntry[16]`（联机静默丢点击统计）。
  - `V3FormatDiagSummary` 输出 8 个固定分段：`[diag_runtime]`、`[diag_days_first14]`、`[diag_days_top8]`、`[diag_qev_inv]`、`[diag_gui_pace]`、`[diag_mp]`、`[diag_freezes]`、`[diag_pdx_logs]`。

---

## 4. 离线单元测试矩阵

每次 `./build.ps1` 构建自动编译并运行全部 C++ 单元测试（Release **28 项**，`-TaskTiming` **29 项**）；Python 侧另有 **16 项** 离线单测（无需启动游戏或访问游戏目录）。

| 类别 | 测试目标（`build.ps1` / `unittest`） | 数量 | 覆盖重点 |
|---|---|---:|---|
| 启动器与诊断 | `build_id_test`, `mp_gui_diag_test`, `play_test` | 3 | PE 解析、运行计数格式化、`v0.4.2` 日志快照、14 天/Top-8 排除暂停时间、FNV 日志去重与 `\Users\<user>\` 脱敏、8 线程并发、`.launch_armed` 令牌/时钟偏移、`dowser` 回退决策、Smart App Control 错误码 |
| 调度、等待与节流 | `scheduler_test`, `queue_test`, `pace_test`, `wait_test` | 4 | CPU-Set 排序、`feature::valid()` 互斥与 `player` 位掩码、96h 开局宽限期与自适应节流、校准等待策略 |
| 地图与 GUI | `diorama_opt_test`, `marker_diff_test`, `military_cache_test`, `gui_update_fast_test` | 4 | 近景 0 帧恢复、标记差量、2048 槽 TLS 军事缓存失效、UI 控件树跳帧与 `0x4bc` 邮戳保护 |
| AI 与寻路 | `ai_fast_test`, `astar_fast_test`, `supply_astar_fast_test`, `first_seen_test` | 4 | 命令去重有序差分、冲突、代数回绕及重入回退，定点 `isqrt` 逐位边界、A* 开放集与回退、补给双生 A* 与 `UpdateAI` 作用域缓存 |
| 人口与迁移 | `pop_fast_test`, `pop_set_fast_test`, `cnpm_fast_test`, `growth_test`, `migration_test`, `migration_commit_test`, `population_test`, `pop_test` | 8 | 人口资质、IG/运动 `O(1)` 尾交换影子表、CNPM 归并确定性、迁移查找与提交缓存、离线人口模型核验 |
| 经济与市场 | `state_trades_fast_test`, `market_delta_fast_test`, `queue_eval_fast_test` | 3 | 贸易按代失效 TLS 缓存、市场定点数溢出与裁剪、`0x08c60a0`/`0x09649b0` Robin-Hood 多投资方键隔离、`0x08f72b0` 全分支与 `QevDiagSnapshot` 契约 |
| 内存与存档 | `task_pool_test`, `save_capacity_test` | 2 | 任务对象池并发安全、存档缓冲预留策略 |
| 探针（仅 `-TaskTiming`） | `predictions_test` | +1 | `-DV3_PROFILE` 预测统计模型一致性 |
| Python 离线单测 | `test_v3.py` (14) + `native/test_extract_pops.py` (2) | 16 | 版本校验、CSV 32–92 列向后兼容、轮转日志解析、命令有序输出审计、海战令牌归一化比较、Mod 摘要校验、人口提取校验 |
