# V3Performance 架构设计（Architecture）

**简体中文** | [English](en/ARCHITECTURE.md)

本文档面向外部贡献者与二次开发者，说明 **V3Performance（`v0.6.0+` 统一架构）** 的完整模块加载链、内置统一原生 Mod 框架宿主 `V3ModFramework.dll`、原有 27 个特性位和按角色启用的优化、`Play.exe` 自动更新与双语 Steam 一键启动、`v3perf_error.log` / `mp_gui_diag` 诊断体系，以及离线单测矩阵。

> 目标版本：《维多利亚 3》Steam Windows x64 `1.15.3`（映像校验与底层 RVA 细节见 [ENGINE_RE_NOTES.md](ENGINE_RE_NOTES.md)，后续开发蓝图见 [ROADMAP_SPECS.md](ROADMAP_SPECS.md)）。
>
> **仓库目录约定**：`docs/` 统一沉淀和维护严格脱敏的项目公开知识（架构、逆向笔记、已否决死路与路线图蓝图）；`.local/` 仅存放本地测试存档、实机压测原始日志、临时构建中间产物与本机工具链配置（已由 `.gitignore` 忽略，永不入库）。

---

## 1. 模块组成与启动加载链

`v0.6.0+` 标准包在 `<Victoria 3>\binaries\` 下增加 **20 个文件**，保留游戏原文件。从 Steam 库直接启动时，游戏未继承激活标记且没有有效启动凭证，代理才会默认停留在转发层。

```text
<Victoria 3>\binaries\
├── version.dll                       # 系统版本 API 转发与激活条件检查
└── V3Performance\
    ├── Play.exe                      # 防呆启动器、--steam-wrap 包装与退出后静默自动更新
    ├── V3TaskQueue.dll               # 共享执行运行库，含 V3Run、任务队列和公共底层实现
    ├── V3ModFramework.dll            # 宿主，发现插件并提供公共插件接口
    ├── plugins\
    │   ├── v3_scheduler\              # v3_scheduler.dll + plugin.json
    │   ├── v3_memory\                 # v3_memory.dll + plugin.json
    │   ├── v3_simulation\             # v3_simulation.dll + plugin.json
    │   ├── v3_rendering\              # v3_rendering.dll + plugin.json
    │   └── v3_diagnostics\            # v3_diagnostics.dll + plugin.json
    ├── content_packs\v3mf.settings\  # 设置菜单的 GUI 和两份本地化文件
    ├── 设置Steam一键启动.cmd         # 中文 Steam 启动项一键配置/卸载入口（-Lang zh）
    ├── Setup_Steam_Launch.cmd        # 英文 Steam 启动项一键配置/卸载入口（-Lang en）
    └── setup_steam_launch.ps1        # 双语 KeyValues VDF 精确修改脚本（-Lang auto|zh|en）
```

**升级到插件版布局**。玩家主发布包名为 `V3Performance-<版本>-win64-v3-1.15.3.zip`（去掉 `-runtime` 后缀，保留 `-v3-1.15.3` 提示适用游戏版本，本期无需额外跳板包）。线上 `v0.5.4–v0.5.7` 更新器会直接换入新版 `Play.exe`，下次启动由新版 `Play.exe` 在 5 秒启动前预算内自动补齐缺失的 20 文件布局（超时或离线转入后台继续，不阻塞进游戏）。手动覆盖 `v0.1.0–v0.5.3` 后，仅当全部必需文件已齐备时，`Play.exe` 才会离线清理 4 个退役文件（`V3Performance.dll`、`V3Scheduler.dll`、`V3Memory.dll`、`MinHook-LICENSE.txt`），避免离线或半装状态误删旧文件。后续切至 `V3ModFramework\` 目录时，更新器支持兼容转发、系统语言提示与基于 SHA-256 的第三方 `trust\` 授权自动续期（哈希变化或存在隔离标记仍须重审，原 `trust\` 保留备份）。

> **自动更新与联网隔离边界**：**游戏内全部 DLL 绝不联网**；仅 `Play.exe`（`src/launcher/updater.{hpp,cpp}`）在游戏进程成功拉起后于后台线程静默检查 `https://api.github.com/repos/NoFires/victoria3-performance-improvement/releases/latest`（动态加载 `winhttp.dll`/`bcrypt.dll`/`ws2_32.dll`，总探测预算 `<= 4 s`，离线零阻塞）。代理按「环境变量 → IE/系统代理 → 直连 → 本机 `127.0.0.1:{7890,7897,10808,10809}` `200 ms` TCP 探测」回退。强制 `WINHTTP_OPTION_REDIRECT_POLICY_NEVER`、严限官方 GitHub 域名/仓库路径、不将远端包锁死在单一 `1.15.3` 游戏版本（同时接受任意合法 `-v3-<ver>.zip`、无版本后缀 `-win64.zip` 及旧版 `-runtime.zip` 兜底；同根优先匹配当前游戏版本，其次取最高版本；跨根并存时严格优先 `V3ModFramework-*`）、版本检查放行 `remote > current` 或需自愈/跨根升级时的 `remote == current`、以及 `BCrypt` SHA-256 核对 `SHA256SUMS.txt`。布局残缺或游戏版本不符时复用同一后台任务等待最多 `5 s` 尝试启动前同步自愈（同版连续失败 2 次写入 `.repair_cooldown.txt` 冷却，成功清除）。内建纯标量 RFC 1951 Inflate（防 zip-slip/32-bit 溢出/ZIP64 伪造），待游戏退出与句柄释放后仅按发行白名单更新（`Play.exe -> Play.exe.old` 下次启动清理，失败全量回滚，绝不触碰 `version_orig.dll`/`chain_dll.txt`/`update_config.txt`）。可通过 `--no-update`（须在 `--` 前）、`V3PERF_NO_UPDATE=1` 或 `V3Performance\update_config.txt` 写入 `auto_update=off` 关闭；`V3PERF_TEST_TRACE` 基准环境自动跳过。
>
> **`--steam-wrap -- <target> [args...]`**：`src/launcher/steam/setup_steam_launch.ps1` 将 Steam `529340` 的 `LaunchOptions` 包装为 `"<Play.exe>" --steam-wrap -- %command%`（已有 `%command%` 包装则前置；修改前备份一次 `localconfig.vdf.v3perf.bak`）。`Play.exe` 先清理 `Play.exe.old`、读 `V3PERF_NO_UPDATE`（先于 `clear_experiment_env()`），校验游戏/DLL、设 `V3PERF_ACTIVE=1` 并写 `.launch_armed`，原样透传 `--` 后全部参数启动目标程序（裸 `PATH` 包装传 `lpApplicationName=nullptr`），退出时应用待装更新（启动器关闭未开游戏约 `10 s` 宽限退出）。

许可原文由 `src/launcher/licenses.rc` 直接读取仓库中的 `LICENSE`、`third_party/minhook/LICENSE.txt` 和 `src/framework/LICENSE`，作为资源嵌入 `Play.exe`。在仓库根目录构建，确保 `windres.exe` 能定位三份原文。运行 `Play.exe --licenses` 可在游戏校验前查看。打包时检查三份原文是否完整，旧版七文件基准仍可在 `scripts/compare.py` 中读取。

**可选插件入口**。源码构建的 `dist-plugin/` 也有 20 个文件。它用 `plugins\V3PerformanceLoader.dll` 替代本项目的 `version.dll`，共用 `V3Performance\` 中的 19 个文件。仅当已有可信的第三方 `version.dll` 和兼容宿主，能在游戏启动早期加载插件并保留至进程退出时，才按[贡献指南](CONTRIBUTING.md)部署插件。不要同时安装两个入口。插件不转发系统 API，沿用相同的激活条件。在本次 `session_active` 记录中核对 `bootstrap=plugin_entry`。

**内置链式转发（标准 `version.dll`）**。标准包与单 ZIP 内置反向委托，无需第二个发布包或 DPAPI 安装器。普通插件版需要第三方主动发起加载，两种方向需独立验证，且一次只装一种入口。

- [入口](../src/bootstrap/version.cpp)与[分发表](../src/bootstrap/version_chain.hpp)通过 `INIT_ONCE` 在工作线程中调用 `GetSystemDirectoryW` + `\version.dll` 预解析系统原生全部 17 个导出至 `system_procs[17]`（先于加载第三方 DLL 执行，免硬编码 `.idata`、兼容 Wine/Proton 并避免在 Loader Lock 内触发 `LoadLibraryW`）。线程内重入和未提供的接口直接回退系统实现，第三方主动返回的失败和 `GetLastError()` 原样保留。
- 目标文件名解析：优先读取 `V3Performance\chain_dll.txt`（普通文件、`<= 4096 B`、UTF-8、可选 BOM、跳过空行与 `#` 注释，校验首条单层安全 `.dll` 文件名，禁止路径分隔符、`..`、控制字符、本项目 DLL 及 `steam_api64.dll`）；缺省或全为空/注释时默认 `version_orig.dll`。配置非法记 `chain_config_invalid`，显式指定的目标缺失记 `partner_missing`，默认 `version_orig.dll` 不存在时静默返回且零日志；均不阻断 `StartPerformance`。
- `DllMain` 仅在宿主 basename 为 `victoria3.exe`（忽略大小写）时检查激活标记/凭证与链式候选（`version_orig.dll` 或 `chain_dll.txt`）。两者皆无时直接 `return TRUE`（零工作线程、零日志）。存在链式候选时，即使原版直启、`V3PERF_ACTIVE=0` 或游戏更新导致哈希变化，代理仍会加载并转发第三方 DLL；`V3TaskQueue.dll` 内部仍严格校验 `1.15.3` 大小与 SHA-256。
- 第三方 `DllMain` 仍由 Windows 在加载时执行，须遵守[加载器限制](https://learn.microsoft.com/en-us/windows/win32/dlls/dllmain)。同一 PID 中确认 `stage=version_chain`（`reason=chain_ready` 或零导出组件的 `reason=chain_loaded_no_overrides`）及 `stage=runtime`/`reason=session_active` 即可验证两层均已启动。

### 1.1 标准包加载时序

```mermaid
flowchart TD
    A["Play.exe 解析参数，核对游戏、入口、运行库、宿主和已启用的内置插件"] --> B{"启动方式"}
    B -->|"无参数或仅 --steam"| T["写入有效期 900 秒的 .launch_armed"]
    B -->|"--steam 另带参数"| F["保留参数直启或取消"]
    T -->|"写入成功"| E["ShellExecuteW 请求 steam://rungameid/529340"]
    T -->|"写入失败"| F
    E -->|"请求失败，尝试清理凭证"| F
    B -->|"--direct / --quick"| D["设置激活和分配器环境，带参数启动 victoria3.exe"]
    B -->|"--launcher / --dowser 或带参数但未指定模式"| C{"存在 dowser.exe？"}
    C -->|"是"| LCH["准备子进程环境，尝试写凭证，传参启动 dowser.exe"]
    C -->|"否，无参数"| T
    C -->|"否，有参数"| F
    LCH -->|"创建失败或早退检查失败"| F
    F -->|"用户确认"| D
    LCH -->|"启动器启动游戏后"| G["victoria3.exe 加载同目录 version.dll"]
    D --> G
    E -->|"Steam 侧启动游戏后"| G
    S["从 Steam 库启动"] --> G
    G --> H{"V3PERF_ACTIVE=1，或变量缺省且存在凭证？"}
    H -->|"否"| I["仅透明转发 17 个 Win32 version API"]
    H -->|"是"| J["CreateThread -> StartPerformance (Loader Lock 外)"]
    J -->|"凭证无效且无环境激活标记"| I
    J -->|"确认激活并加载共享运行库"| K["V3TaskQueue.dll::V3Run()"]
    K -->|"校验游戏版本和请求掩码，发布启动参数"| L["V3ModFramework.dll"]
    L -->|"早期初始化"| P["五个内置性能插件按开关注册服务"]
    P -->|"汇总可用策略并检查最终掩码"| Q["V3TaskQueue.dll 准备共享任务与挂钩"]
    Q -->|"通知启动等待方"| M["按需采样、检查告警、记录统计"]
```

`v0.4.3` 双击 `Play.exe` 默认请求 Steam。`v0.4.2` 默认直接调用 `dowser.exe`。模式标志不区分大小写，只有未加引号的标志才生效，以最后一个为准。`--help` 等其他参数按原顺序传递。

`Play.exe` 在创建游戏或 `dowser.exe` 子进程前设置 `V3PERF_ACTIVE=1`，启用 `v3_memory` 时补齐缺失的四项 `MIMALLOC_*` 默认值。只有创建 `dowser.exe` 时才临时补齐缺失的 `SteamAppId`、`SteamGameId`。最多等 5 秒检查其退出码，非零即提供直启，零则再用最多 3 秒确认启动器或游戏存活。若写凭证失败，仍可创建 `dowser.exe`，已运行的启动器可能无法继承这些变量。回退弹窗出现前，`Play.exe` 会尝试清理本次写入的凭证。

Steam 链接走异步请求，`ok_steam_uri` 仅表示系统接受了请求。这条路径依赖一次性凭证，不保证启动器出现或 Steam 服务可用。

标准入口 `version.dll` 在激活时创建手动复位事件 `Local\V3PerfTasksReady_<pid>`。首次截获游戏的 `GetCommandLineW` 时，激活检查通过后最多等 5 秒，让 `V3StartTasks` 赶在渲染后端和原生线程池创建前安装挂钩。初始化失败也会通知等待方。诊断版应核对 `tex_applied`、`tex_stream_late`、`pool_cfg` 和 `pool_late`，不能仅凭收到信号认定挂钩生效。

### 1.2 各模块关键职责与安全边界

| 模块 | 核心源文件 | 职责与硬性约束 |
|---|---|---|
| `Play.exe` | `src/launcher/play.cpp`, `src/shared/play_launch.hpp` | 校验游戏版本，检查 `version.dll`、共享运行库、宿主、已启用的内置插件 DLL 和存在时的 `plugins\V3PerformanceLoader.dll` 的非空大小（`<= 64 MiB`）及 x64 PE 头，逐项检查内置插件清单非空，用 `CryptHashCertificate2` 计算 SHA-256，并以 `LoadLibraryExW(..., DONT_RESOLVE_DLL_REFERENCES)` 检查加载策略。遇到 Win32 `4551` / `0xC0E90002` 或 `577` 时给出双语提示。 |
| `version.dll` | `src/bootstrap/version.cpp` | 转发 17 个系统导出到 `%SystemRoot%\System32\version.dll`（内置链式转发）。`DllMain` 只用栈缓冲检查激活标记、凭证及链式候选，无激活且无链式候选时直接返回。激活且非 `V3_PLUGIN_ENTRY` 时，在 `DllMain` 仅以原子指针替换 `GetCommandLineW` IAT（`0x456f7b8`），主线程于 Loader Lock 外先检查 `V3PERF_TEST_TRACE`、`V3PERF_AUTO_TASKTHREADS=0` 与原命令行是否已含 `-taskthreads`，未指定时再按混合核拓扑零竞态追加 `-taskthreads=<rec>`（只读校验凭证，不抢先删除；同构 CPU 不介入）。`StartPerformance` 在加载器锁之外消费 `.launch_armed` 并加载 `V3TaskQueue.dll`。 |
| `V3TaskQueue.dll` | `src/performance/engine.cpp`、`scheduling/tasks.cpp`、`memory/task_objects.cpp` | `V3Run` 核验游戏大小与 SHA-256，协调宿主早期初始化、基本诊断、任务就绪事件和按秒巡检。合并后的运行库保留任务对象池、共用状态和高频执行代码。线程退出回调仍可能使用对象池，禁止提前卸载其所在模块。 |
| `V3ModFramework.dll` | `src/framework/src/host_core.c`、`src/framework/include/v3mf.h` | 宿主在引导线程执行早期初始化，首次 `PeekMessageW` 绑定主线程后派发 `main_ready` 并加载其余插件。官方身份由内置清单核对安装路径、插件 ID、DLL 和清单摘要，保留 ID 的校验失败记为 `bundle_mismatch`。普通插件仍按依赖和授权加载，详见[发现与加载结果](../src/framework/README.md#检查插件加载结果)。 |
| 共享任务执行 | `src/performance/scheduling/tasks.cpp` 及各子系统 `.cpp` | 校验 `v3::feature::valid(mode)` 和各挂钩入口签名。核心模块准备失败或 M3A 缺少必需观察槽时，整批执行 `MH_Uninitialize()`。其余 M1 诊断挂钩可逐项跳过。`v0.4.4` 起统一放开 15 项确定性与本地渲染优化至 `role <= 2`（仅 `migration_direct_lookup` 限单机），并在 `market_delta_fast` / `pop_qual_fast` 下挂载 `goods_price_fast`（`0x148b030`/`148b170`/`148a380`/`148a570`）与 `employment_commit_fast`（`0xa39bd0`/`e79b80`/`e709e0`/`95b640` 便携 SSE2），以及在 `smart_pace` 下挂载帧限器 `0x0682060` 高频自旋让核。`v0.5.0` 新增 `oos_checksum_fast`（`0x3e4b180`/`0x3de69f0`）、Wave 3 `invest_priority_fast`（`0x166b2d0`，随 `queue_eval_fast` 挂载、`wall_profile` 下跳过）、`state_trades_fast` P1（`0xda4650` 原地零拷贝栈快照）、安全的联机空闲渲染墙钟节流（`pace`）与同 tick 静止帧 `gui_update_fast` 复用，以及 `infra_sync_fix`（联机将 `0xdde080` 强制切回确定性串行位 `2`）。保留 `V3StartTasks`、`V3TaskStats(19)`、`V3ExtraStats(43)`、`V3FormatDiagSummary`、`V3HasPendingDiagAlert`。 |
| `v3_scheduler` | `src/performance/scheduling/worker.cpp`, `topology.hpp` | 按秒采样并在退出时恢复线程提示。动态关闭 Win11 EcoQoS（`PowerThrottling`），读取 `GetProcessDefaultCpuSets` / `GetSystemCpuSetInformation`（不再排除闲置停放核 `Parked`，仅排除他进程独占核），按最近 CPU 周期增量对活跃工作线程设置 `SetThreadIdealProcessorEx` 软提示；**永不修改硬亲和掩码或线程显式 CPU Set**。 |
| `v3_memory` | `src/performance/memory/options.cpp` | 补齐环境默认值并调用 `V3ApplyMemoryDefaults`，保留显式配置。提供三个分配器选项和四个内存计数的快照，选择 `compact_save`、`pool` 与独占的 `memory_only`。 |
| `v3_simulation` | `src/performance/plugins/v3_simulation.cpp` | 选择任务、经济、人口、AI、军事和联机策略及玩家专用路径，实际执行仍复用任务队列。 |
| `v3_rendering` | `src/performance/plugins/v3_rendering.cpp` | 选择节流、GUI、地图与场景缓存策略。输入、选中项、命令或会话变化时须重新检查缓存有效性。 |
| `v3_diagnostics` | `src/performance/plugins/v3_diagnostics.cpp` | 按构建选择诊断位，负责输出 `engine.csv`。计数、底层探针与 `V3FlushDiagnostics` 留在共享运行库。关闭此插件仍保留启动、崩溃和插件加载日志。 |

### 内置插件的激活与失效边界

1. 五个插件均通过公开的 `v3mf_plugin_load` 在早期阶段读取 [`v3perf.boot.v1`](../src/framework/sdk/v3mf_performance.h)，注册各自的只读服务表。宿主和运行库按服务版本与结构长度检查可用性。请求掩码给出上限，插件只选择自己负责的部分。实际模式由可用服务共同决定。完整默认组合的 27 位见第 2.1 节。 运行库将各服务的掩码取并集，再与原始请求取交集。结果为零或 `memory_only` 时跳过 `V3StartTasks`。

   新装从 `V3Performance\framework.ini` 读取开关。保留旧数据根时，先检查 `V3ModFramework\framework.ini`。隔离测试的 `V3MF_FRAMEWORK_DIR` 优先级最高。

2. 在生效配置的 `[plugins]` 下设置 `v3_rendering=0` 等单项开关或 `disabled=id1,id2`，重启生效。调度、内存、模拟、渲染默认开启。`v3_diagnostics` 默认仅在设置 `V3PERF_TEST_TRACE` 后启用，显式禁用优先。`V3PERF_TASK_TEST` 仅在记录模式读取，诊断专用位仍要求 `V3_PROFILE`。显式测试模式默认不运行调度采样，包含 `mp_resync_guard` 且设置 `V3PERF_TEST_SCHEDULER=1` 才例外。
3. 标准包中 `V3PERF_MOD_FRAMEWORK=0` 或 `[general] enabled=0` 关闭第三方插件加载，内置插件仍需宿主。记录模式默认跳过第三方，允许第三方时可用 `V3PERF_MOD_FRAMEWORK=1` 显式开启。仅 `[discovery] scan_enabled_mods=1` 时扫描播放集 MOD 的 `native\`。仅有内置插件或普通工坊内容时，默认隐藏模组设置。
4. 启动时先核对游戏版本、插件身份和服务。宿主早期初始化失败时记录 `early_init_unavailable`，通知等待方后结束本次启动流程。插件服务缺失或版本不符时不得调用缺失接口，核心挂钩准备失败须撤销整批。切换战局、热加入与重同步时，先同步失效人口、补给、贸易、军事界面、节流及内存回收状态，再通知插件。消费者核对会话代号，丢弃旧引用，服务撤销后重新查询。

[`v3perf.game.v1`](../src/framework/sdk/v3mf_services.h) 提供会话、界面和资源失效接口。`session_gen()` 用于识别换档，`is_singleplayer()` 同时检查两个联机标记，不能据此推断战局已就绪。内容更新后调用 `invalidate_vfs_neg_cache()` 清除原先“文件不存在”的查询结果。界面数据变化后调用 `mark_gui_dirty()` 推进刷新代号，无需直接修改控件。

---

### Hook 入口归属与只读订阅

[V3TaskQueue 的链接包装](../src/performance/scheduling/task_hooks.cpp)和 [V3MF 的 Hook 管理](../src/framework/src/safe_hook.c)共用[进程内登记表](../src/framework/src/hook_registry.c)。两边各自保留 MinHook，批量启停和回滚只影响自己的入口。每个入口由一个管理方写入。V3MF 内部的 `hook_safe` 仍允许最多 8 个订阅者共用一次跳转。任务模块的调用继续直达原有优化函数。

- **加载顺序**。宿主先独立登记时沿用宿主表，任务模块先登记或双方同时初始化时可用任务模块的表。双方只查询已加载的模块，无需额外 DLL。一起使用时请成套更新，保留原文件名。检测到已加载的对端缺少对应版本的接口或布局大小不符时，新模块拒绝登记。旧版和自行改写代码的第三方 DLL 不受此协议约束。
- **写入范围**。创建前预留入口，按半开区间 `[target - 5, target + 5)` 保守覆盖 x64 MinHook 的两种跳转位置。`patch_bytes` 登记实际字节区间，跨边界也判冲突。相邻函数可能因此被保守拒绝。登记范围不覆盖整个函数或全部被复制的指令，不能据此推断其余位置可安全改写。跨模块写锁串行化 MinHook 操作和页面权限切换，不参与日常模拟。
- **释放时机**。创建失败撤销预留。任务批量禁用后仍保留入口，成功移除或反初始化后才释放。框架最后一个订阅撤销并成功停钩后释放入口，复用保留的跳板前重新登记。停钩或补丁还原失败保留冲突保护。
- **扩展方式**。新增 V3P 观察点时用 `v3_hook_counter` 绑定已有原子统计，不在游戏函数里调用插件。主线程按需采样，插件使用[只读接口](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#读取-v3p-统计)。新增写入口请沿用现有五个 MinHook 链接包装所覆盖的调用，新增 API 或编译路径需另测登记与撤销。

### 插件授权与故障隔离

[加载策略](../src/framework/src/plugin_policy.c)在按 ID 选择副本后、依赖排序前检查授权，并在每次 `LoadLibraryW` 前复核。PE 预检持有的只读文件句柄保留到映射完成。失败时不降级到低优先级副本。授权由[离线管理器](../src/framework/tools/v3mf_manager.py)原子替换写入，宿主按规范化绝对路径摘要、来源、ID、DLL 摘要、游戏 PE 构建和申请权限掩码逐项匹配。权限只能收窄。启停开关与授权独立，游戏内菜单只显示授权和隔离状态。

`trust\` 下的 `.allow` 按路径保存，`.pending` 和 `.fault` 的文件名再绑定 DLL 摘要。加载前独占创建 `.pending`，结束后删除。若进程中断，下一次启动会跳过该文件。捕获插件异常后生成 `.fault`，记录阶段与异常码。宿主在插件表锁内一次性标记根故障和所有已加载的必需依赖方，释放锁后逆序回滚，派发旧快照前复查所属插件是否仍可执行。处理完成后刷新 `plugins.last.tsv`。主程序、插件和第三方库同进程运行，这套机制只覆盖框架控制的入口和资源。验证过程见[权限声明和故障处理](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#权限声明和故障处理)。

### 游戏启动与内容包

[启动模块](../src/framework/src/startup.c)复用宿主主线程消息轮询、服务查询和事件总线，无需新增引擎挂钩。脚本关键词发布和 `plugins_loaded` 完成后，宿主检查 VFS 搜索路径，在 `vfs_ready` 回调结束后封闭申请队列，再次检查路径并按序挂载。`content_ready` 提供本轮结果，`first_frame` 在首轮主线程任务和逐帧回调前发出。错过窗口时跳过 `vfs_ready`，其他两个事件仍可报告失败。详见[接口约定](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#启动事件与内容包)和[挂载窗口验证](ENGINE_RE_NOTES.md#212-启动阶段与内容包挂载)。

### 可选的通用面板

[v3mf-overlay](../src/framework/plugins/v3mf-overlay/panels.c) 通过宿主的 `gfx` 服务绘制独立窗口。插件在[面板接口](../src/framework/sdk/v3mf_panel.h)中提交文本副本，在自己的主线程回调中轮询事件。图形回调只处理面板快照与输入，不能在绘制线程调用插件的游戏对象接口。服务表通过 `get_service_from` 绑定提供者，保留 `V3MF_API` 的 v1 前缀及 v2 布局。

[宿主](../src/framework/src/host_core.c)保留面板服务名，只有获 `gfx` 授权的 `v3mf-overlay` 能发布。调用方身份来自宿主回调上下文，在主线程校验 `gui` 和插件加载状态。窗口句柄携带槽位和代号，提供者在主线程检查所属插件是否仍有效，回收初始化失败、异常或前置失效后遗留的窗口。所有窗口显式隐藏或销毁后撤销本插件的图形订阅。快捷键临时隐藏时保留重新唤起的能力。详见[开发与验证](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#通用面板服务)。

### 原生 GUI 绑定与菜单生成

可选的 [GUI 服务](../src/framework/sdk/v3mf_gui.h)在主线程绑定后核对构建、注册窗口及 13 处基础签名和 6 处文本签名。主线程在插件加载后、`plugins_loaded` 前将无参动作、布尔查询和 UTF-8 文本查询交给游戏。每个函数对应一个固定的宿主回调，静态槽保存所属 DLL 和用户数据。回调期间恢复插件身份，异常触发宿主回滚。引擎可能继续持有函数地址，已禁用槽永久保留，后续动作忽略，查询返回假或空串。服务不增加 Hook 或 `V3MF_API` 表项。

普通 Mod 的 GUI 可直接引用已注册函数。需要由宿主装入主菜单、市场或州面板时，再启用内容包。`vfs_ready` 阶段，宿主核对 `gui` 和 `content` 权限，按插件目录申请内容包和控件。仅成功挂载的包参与[合成界面](../src/framework/src/gui_menu.h)。每个目标分别检查完整文件冲突、原版摘要和插入位置，按目标生成独立缓存，在同一批次末尾挂载并统一刷新。`content_ready` 后分别查询目录和目标结果。语言文件由游戏按当前语言读取。详见[主菜单验证](ENGINE_RE_NOTES.md#213-原生-gui-绑定与本地化)。

[数据服务](../src/framework/sdk/v3mf_data.h)由 `[data]` 独立启用。插件在主线程任务中读取玩家和日期，按需重新获取州或市场商品行。上下文、模型和分配器均留在宿主，插件只拿到文本副本或行数。两个面板跳转还要求 `gui` 权限和 GUI 服务。禁止在 GUI 和游戏脚本回调内取数。示例按需缓存，按钮只记录意图。详见[引擎边界与验证](ENGINE_RE_NOTES.md#214-游戏数据绑定与战局面板)。

[对象服务](../src/framework/sdk/v3mf_objects.h)在数据服务可用并核对七类数据库与取值缓存后发布。`host_core.c` 按当前插件及主线程回调分配引用有效期，嵌套回调返回后恢复外层身份。`objects.c` 每次访问时检查完整 ID、槽位代数及对象自身 ID。取值在数据服务的 `Interface` 保护范围内完成，只向插件交付引用值和文本。显式脚本调用另需 `script` 权限，释放 `Interface` 后才把选定的类型和 ID 交给脚本解析器与执行器。旧入口仍以玩家国家为根。详见[用法和限制](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#游戏对象和显式脚本作用域)。

### 原生插件配置与模组设置

[配置服务](../src/framework/src/config.c)按 DLL 所属插件隔离注册、读取和写入，插件清单声明 `config`。它使用发现阶段已确认的插件 ID、依赖和版本信息。未加载的插件也能修改下次启动开关。配置写入仅影响 `framework.ini` 的目标键，`[plugins]` 与外部管理器共用。`[cfg.<id>]` 保存插件自己的选项。即时改动合并通知所属插件，重启项保持旧运行值，详情见[开发指南](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#插件配置与自定义页面)。

[菜单](../src/framework/src/config_menu.h)以独立宿主槽提供翻页、草稿、选择、重置和状态显示，不占用插件的 64 个 GUI 槽。识别到第三方原生候选即默认开启，即使全部禁用或未通过授权也保留入口。普通工坊内容不触发菜单。`[config] menu=0` 可单独隐藏。显示还依赖 GUI、内容服务与[菜单资源](../src/framework/content_packs/v3mf.settings/)。同一套控件附加到主菜单和战局暂停菜单，各自核对原版文件和冲突。选项使用引擎按当前语言解析的静态键。每页文本通过主线程任务缓存，内部语言键解析不向插件开放玩家数据接口。

### 游戏生命周期事件

在 `[general] enabled=1` 且 `[lifecycle] enabled=1` 时，[宿主](../src/framework/src/host_core.c)在加载插件前启动[只读观察器](../src/framework/src/lifecycle.c)。两个入口共用上述登记机制。构建或签名不符就跳过，第二处安装失败时撤销第一处。插件通过 `v3mf.lifecycle.v1` 判断能力，沿用 v1 事件总线订阅。没有新增 `V3MF_API` 表项。

引擎线程只提交定长记录。每次操作占一个槽位，主线程分发结束后才释放。`PeekMessageW` 在主线程按发布顺序处理可用记录，再处理 `run_on_main` 和 `on_frame`。序号尚未发布完整时留到下次轮询，避免等待工作线程。正常退出先尝试分发生命周期记录，再发送 `process_exit`。详见[事件约定与积压处理](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#游戏生命周期事件)。

### 1.3 理想处理器提示与线程池预算

线程发现优先用 `NtGetNextThread` 枚举当前进程，接口不可用或返回异常时回到系统线程快照。新增线程仍检查实际所属进程，持有原句柄以便恢复。发现间隔、周期采样和线程排名保持不变。

[调度器](../src/performance/scheduling/worker.cpp)和[人口评估线程池](../src/performance/population/cnpm_fast.cpp)共用 [Windows CPU Sets 拓扑](../src/performance/scheduling/topology.hpp)，各自决定如何使用。两者都限定在目标线程所在的处理器组内，排除被其他进程独占的逻辑处理器（保留 Win11 闲置停放核 `Parked`，游戏负载升高时 OS 会自动唤醒），将同一物理核心的 SMT 线程合并计数。

- **理想处理器提示**影响已有线程的调度偏好。普通启动默认启用，跳过显式选择 CPU Sets 的线程。Wave 1 按进程默认 CPU Sets 筛选，单处理器组再取进程亲和掩码交集。按 `EfficiencyClass` 降序优先分配性能核，线程按优先级分层（普通及以上优先），同层按负载降序分配。联机诊断脚本的 `--scheduler` 只开启这项提示。停止调度时按原线程句柄恢复初始提示。
- **线程池预算**限制单机组合模式 3 每批可参与的人数，含调用者。按调用线程的组亲和掩码、进程默认集合和线程显式集合取交集，每个调用线程至多每秒刷新一次。查询失败、交集为空或只剩一核时串行。预算收窄只减少当批参与人数，已创建的助手保留。关闭理想处理器提示后仍可计算预算。

[限核测试](../src/performance/scheduling/integration.cpp)只调整测试进程的亲和掩码。先用一名工作线程选出未停驻的处理器，再让两名工作线程从同一提示起步。在 16 个逻辑处理器、8 个物理核心的离线样本中，收窄到一个逻辑处理器再恢复，提示数为 2 → 1 → 2，预算为 8 → 1 → 8，停止后初始提示恢复。若 3 秒内仍无法分配两个核心，应检查停驻状态和线程掩码。跨处理器组与混合核心只做了合成拓扑测试。提示数和预算都不能代替实际参与人数或游戏吞吐。

## 2. 特性位完整清单（`src/performance/scheduling/features.hpp`）

`v3::feature::player = 3816307413915568132ULL` 仍选择原有 **27 项生产特性**。下表列出默认组合中不占新位的路径。`v3_simulation` 按非诊断构建和原始请求 `requested == feature::player` 选择玩家策略，单独关闭渲染或内存插件不会改变这项判定。`v0.5.0` 起，18 个确定性和本地渲染位开放至 `role <= 2`；`smart_pace` 在联机改用墙钟控制空闲节流，`gui_update_skip` 在单机与联机统一限定为 `tt_cnt == 0` 且同一静止模拟瞬间全跳或全不跳。普通 `Play.exe` 启动和使用相同掩码的 Release 基准都适用。历史五档成绩只覆盖当时的组合。

| 优化 | 单机 | 房主 | 客户端 | 范围 |
|---|---|---|---|---|
| 造船队列 | 是 | 是 | 是 | 单次遍历按完整编号判重，单次刷新内复用舰船统计。保留原生建筑刷新和版本更新。 |
| 进房状态重建 | 否 | 是 | 否 | 仅在热加入的房主重建阶段复用战斗单位修正计算中的查表工作。 |
| 军事编队区域排序 | 是 | 是 | 是 | 原生并行任务汇合后，按模板序号整理待更新区域，保留原有成员。 |
| 无锁 OOS 校验（`oos_checksum_fast`） | 是 | 是 | 是 | `0x3e4b180` 无锁读取不可变 `max_token` 并内联 2 字节 Fletcher-16；`0x3de69f0` 展开短缓冲并按 `4096 B` 分块免除除法折叠（保留 `0xffff` 语义）。两处均为零栈帧叶函数，可与 `formation_trace` 共存；开关 `V3PERF_OOS_CHECKSUM_FAST=0`、`V3PERF_OOS_FLETCHER=0`。 |
| 基础设施任务联机串行（`infra_sync_fix`） | 否（直通） | 是 | 是 | 挂钩 `CTickTask_UpdateStateInfrastructure`（`0xdde080`）；在 `mp_role == 1 \|\| 2` 时将并行位 `0` 替换为确定性串行位 `2`，根除 `[edge+4]` / `[world+0x4958]` 无锁并发写引发的 `4:Counters` 失步；开关 `V3PERF_INFRA_SERIAL=0`。 |
| 投资商品表构造（[`eval_goods`](../src/performance/economy/eval_goods.cpp)） | 是 | 否 | 否 | 单机无明细估价且有传入订单时，减少构造商品表所需的复制。未提供订单时由原版判断是否需要生成订单。`-TaskTiming` 将入口留给诊断探针。入口校验或挂钩准备失败只跳过本模块。 |

**基础设施并行实验。** 仅 `-TaskTiming` 可用 `V3PERF_INFRA_PARALLEL=1` 试验。保持默认联机保护开启。通过签名和分派条件检查后，原生工作线程各算一段州，将交通网络写入暂存在本段，汇合后按原序提交。每 32 州的区间占用标记放在 16 字节记录的空隙内。空指针、越界和重叠分块在进入回调前拒绝，已修改计数的批次禁止重放。分派前的分配失败或忙碌走串行。核对 `[diag_infra_parallel]` 时要求实际发生并发、提交数与入队数相等且 `bad=0`。任一异常都应废弃该轮。尚未完成双端联机零失步验证，正式包保持串行保护。

正式包通过 `[diag_mp_unlock] mask=0x60 ship_hook=1` 和 `[diag_region_order] enabled=1` 标明已安装。`[ship_queue_batch]` 和 `[diag_join_combat]` 记录实际调用。正式包不启用 M3A 的 ZIP 压缩与网络传输实验，不输出原始编队样本或实验计时。建议联机双方使用同一份正式包。旧版 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 双机第 264 次校验报告人口等 7 类差异，当时军事编队记录相同。区域排序不能保证全局同步。

### 当前源码的 Wave 1 / Wave 2

两轮投资优化沿用 `queue_eval_fast`（bit 61），在 `wall_profile` 下跳过，联机时走原版。`v0.5.0` 的 Wave 3 是 `invest_priority_fast` 原有的开关名。

- **Wave 1** 在 `invest_priority_fast` 的并行预计算中，只有阈值能排除一种模式时才剪掉该分支。提交线程仍按原州序复查候选条件，并保留原有随机数抽取顺序。
- **Wave 2**（沿用 `queue_eval_fast`、`wall_profile` 下跳过）：
  - `invest_eval_fast`（`0x0c87400`，0 新增 MinHook）：合并商品估价循环，复用已校验的商品数量与索引并外提 `state`/`market` 有效性、`market` 解析、`state[0x58]`/`state[0x60]`、`0xc8ced0` 混合权重与三项经济常数（`0x5c40408`/`0x5c40410`/`0x5c40418`），完整内联 `query_min`（`0xdbbba0`/`0xdb8350`/`0xdb8090`，复用同一商品的基准供需且保持 `r9`=买/`[rsp+0x28]`=卖）、`market_extra_val`（`0x10498e0` 复用 `m30` 分母）、`state_extra_val`（`0xdac620`）与 `finalize_price`（`0xc8cfa0`/`0xc8da50`/`0xc8df00`/`0xc8e020`，保持 `c_minus1` 除数并在 `buy>0 && sell>0` 与 `buy==0` 均走短缺乘数；`sell<0`/`buy<0`/`c_minus1==0`/`res==0` 回退原生）。存在提示框、商品库锁定或输入无效时回退；21 槽 `PrologueGuard` 覆盖入口及唯一函数体字节（防 `3–4×` 重名序言误判）并核验 11 处 `E8 rel32`；Release 与诊断构建均保留 `V3PERF_INVEST_EVAL_SHADOW=1` 逐位影对比，保留参考结果并在发现差异后停用快路径。
  - `invest_stage2_fast`（`0x167fca0`，仅单机拦截 `mode == 2`，经 `mp_gui_diag::set_inv_score_167_delegate(&dispatch)` 共享 `mp_gui_diag` 单钩；在 `timing`/`wall_profile` 及 `V3_PROFILE` 的 `v3::weekly::active()` 下避让，以保 `stages.cpp` 返回点 `0x167ff4c` 与 `valuation::candidate` 返回点 `0x16bc7cd`/`0x170c47e` 不变）：对 `pool_mgr+0x1b0` 执行只读 FNV-1a-32 Robin Hood 查表（绝不提前清空 `+0x1b0`），复用 `FlsAlloc` 暂存指针缓冲（64 槽内联，超长 `2×` 扩容）消除 `1.5×` 重分配抖动，并以异常安全 `ScratchGuard` 保护 `in_use` 标志；`1 <= matched <= K`（`V3PERF_INVEST_STAGE2_INLINE_MAX`，默认 `4`，`0` 关闭内联）按原升序直调 5 参数 `0x167f6b0(pool, app->[0x608]+8, cand, 1, 2)`，大于 `K` 复用暂存缓冲直调 `0x16bc650`；所有分支（含 `matched == 0`）均在释放 `in_use` 后调用 `0x1681e50(pool)` 收尾，遇 `0x54658c8 == 0`、联机角色或表头异常回退传入的 `orig_fn`。
- **州贸易、VFS、动画池、工作线程回收、调试网格、Token 与日志/驱动子系统**：
  - `multicore_boost`（复用既有 `0xe12690` 与 `0x3e1f490` 钩子，0 新增钩子）：在 `kRetTradeBatch2 (0xde15f3)` 下当 `end - begin <= K`（`V3PERF_STATE_TRADES_INLINE_MAX`，默认 `4`）且 `role == 0` 时置 `copy.mode = 3` 走原生确定性内联循环 `0xe12800..0xe1281e`（仅单机）；仅在 3 个贸易批钩子全部安装成功时才发布作用域回调（防外部调用点 `0x19bc042 -> 0xdd7460` 泄漏）；`hook_park` 暴露零锁回调槽供 `mi_worker_collect::on_worker_park` 复用。
  - `state_trades_soa`（随 `state_trades_fast` 启用，`allow_da5a40_hook` 避让 `wall_profile`）：仅单机使用 Phase 3 `DirtyEvalPool`（`V3PERF_STATE_TRADES_DIRTY_CACHE=0` 单独关闭，`V3PERF_STATE_TRADES_SOA_SHADOW=1` 全 6 qword 影对比）缓存 `0xda4370` 全部 **6 个输出 qword**（含 `+0x18`）并以 `cand+0x2c` 为键；使用 `state_ver[state_idx]`（覆盖同州 `PopNeed` 跨商品替换依赖）+ `mkt_good_ver` + `world_good_ver` 追踪脏状态，严格限定 4 处 `UpdateStateTrades` 返回点与 `f40 > 0`（保留 `0xda443d` 懒初始化）。`0xdd6a30` 保留原生以避免绕开 `state_trades_fast::on_941960` 的 `ret == 0xdd6ba3` 门控。
  - `vfs_neg_cache`（`0x3e2ab80` `DIR_stat` 与 `0x3e2a810` `DIR_openRead_impl` `mode=='r'`，非 11B thunk `0x3e2a940`）：仅索引不可变根（游戏核心目录、`game/dlc/<dir>`，排除 Workshop、文档、本地 Mod 与重解析点）与安全规范化 ASCII 路径，使用排序去重 `uint64_t` FNV-1a-64 `| 1` 表与 `strcmp` `opaque` 复用保护；预测缺失时用 `0xb`（`PHYSFS_ERR_NOT_FOUND`）覆盖 PhysFS TLS `+0x5928` 的旧错误，无法写入时走原生查询；默认 `V3PERF_VFS_NEG_CACHE_MODE=on` 并每 64 次命中金丝雀抽检真实 OS，单次假阴性永久熔断（可设 `measure`/`off` 或 `V3PERF_VFS_NEG_CACHE=0`）。
  - `gui_anim_pool`（`0x3956990` `Pool::Insert`、`0x3904e90` `~AnimMgr()` -> `0x38fcbc0` `~Pool()`）：PE 实证 `pool->data` 100% 经 `pool->alloc->vtbl[+0x10]` 释放（零 `mi_free` 旁路），故在递归锁 `pool+0x18`（`0x38f8265` 初始化 `0x102`）内仅于空池首插绑定 `1 GiB` `MEM_RESERVE` + `1 MiB` 按需 `MEM_COMMIT` 固定基址池，原生容量只计已提交的完整槽，确保无锁读端 `0x2dc0920` 槽位永不搬迁；超限/失败回退原堆并通过转发分配器 `VirtualFree(MEM_RELEASE)`；`summary()` 与 `top_live()` 使用 `TryAcquireSRWLockShared` 防退出死锁；`#ifdef V3_PROFILE` 另含 widget vtable 水位归因（开关 `V3PERF_GUI_ANIM_ARENA=0|1`）。
  - `mi_worker_collect`（复用 `multicore_boost` `0x3e1f490` 回调槽，0 新增钩子）：仅在持续内存压力（连续 2 次 `5 s` 采样，`avail_commit<=3 GiB` / `avail_phys<=1.5 GiB` / `growth>=+512 MiB`，`1 GiB` 滞回，冷却 `120 s`）下以单令牌 `350 ms` 错峰调用 `mi_collect(false)`（`0x440b430`，严禁 `true`）；选项表校验拒绝 `(10, 0)`；内置 `>25 ms` 与缺页风暴双熔断器，`on_session_reset()` 经原子 `reset_pending_` 清除压力状态，换档后禁止领取旧波次（开关 `V3PERF_MI_WORKER_COLLECT=0|off|false`）。`#ifdef V3_PROFILE` 提供只读分段头扫描 `run_segment_walk`（不自动运行）。
  - `debug_mesh_skip`（`CMeshType::Load 0x3b03490` + `CMeshObject::ctor 0x3afe560`）：跳过 `gfx/models/debug/*.mesh` 加载（显式保留 `test_object_mesh` 与全部贴图），在 `CMeshObject::ctor` 中经无锁 `Deferred -> Loading -> Done` 状态机按需懒回退加载；默认关闭。仅显式设置 `V3PERF_SKIP_DEBUG_MESH=1` 研究重入和超时回退。
  - `token_lookup_fast`（仅挂 `TokenGetString 0x3e44d90` 与 `WriteIndent 0x3e4ae80`，绝不重复挂钩 `oos_checksum_fast` 的 `0x3e4b180`）：`0x3e44d90` 经纯 SSE2 `movdqu` `.seh_proc` thunk 完整保护 523 调用点中的 live `r8..r11`/`xmm0..5`（`avx=0`），后端为 2 级 `512×256` 无锁只读侧表（受 `0 <= id < size` 与 `shutdown()` 门控）；`WriteIndent` 在调用 token 查询前即短路 `binary_flag != 0` / `indent <= 0`（开关 `V3PERF_TOKEN_LOOKUP_FAST=0|off|false`）。
  - `log_filter`（`spdlog::logger::sink_it_ 0x43fde70`，零冲突于 `0x3e560f0`）：对高频重复非关键日志（含 `err(4)`，实测占前 500 调用点 `69.6%`）保留前 `V3PERF_LOG_FILTER_KEEP` 条（默认 `5`）并按 `V3PERF_LOG_FILTER_SUMMARY`（默认 `500`）汇总，`60 s` 空闲重置；超过去重长度上限的消息原样放行。锁外强制豁免 `level >= 5`、`synchronizationmanager.cpp`、`jominiapplication.cpp`、`Out of sync`、词边界 `OOS`、`Processing Tick:`、`critical`、`fatal` 与 `sync`/`oos` logger；基准 `record` 运行默认关闭除非显式 `V3PERF_LOG_FILTER=1` 以保 `compare.py` `same_errors` 严格一致。
  - `gfx_driver_opt`（`.rdata` IAT `0x4570388` `D3D11CreateDevice`）：严格 **opt-in**（`V3PERF_DX11_NO_DRIVER_MT` 默认 `Off`，完全不改 IAT）；`1|on` 强制加 `D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS (0x8)`，`auto` 仅对共享显存核显生效，失败自动去标记重试 1 次；采用 `release` 发布原指针后再 `InterlockedCompareExchangePointer` CAS 替换。
- **AI 寻路估时、命令后刷新与人口重写/辅助模块**（仅单机，逐次检查角色）
  - `ai_a39_fast`（`src/performance/ai/ai_a39_fast.{hpp,cpp}`，依赖 `supply_astar_fast::ensure_updateai_scope()`）：使用 `FlsAlloc` 2-way 缓存按 `current_updateai_epoch()` 失效（无 `thread_local`/`emutls`，不改 `0x0cbe060`）。`0x1535440`（`EstimateTravelTime`）严格仅写 `[0..5]` 6 B 并保留 `speed <= 0 && invalid_dst -> {0,0,1}`（仅单机 `role == 0`）；`0x1533ae0`（`FORMATION_SPEED`）以第三参数 `R8` 传入的 64 位基础速度值为键，并校验 `[base+0x5c70d70]->[+0x670]` 的 `bt 0xb` 调试瞬移门控（仅单机 `role == 0`）；`0x15422b0` 商品点积支持单联机（`role <= 2`），陆军分支直调 `mob_ai_fast::eval_army_goods_values_only` 走零堆栈评估（并复刻 `max/min` 交换 split-mul 溢出路径与 RAII `GoodsMapGuard` 回退），同时在 `0x158e1f0` TLS 汇总未激活时分别提供 `UpdateAI` 纪元 `AiDotCache`（`role <= 2`）与 UI 读态 `UiDotCache`（`access == 1 && role <= 2`，复用 `military_cache::current_sel_epoch()`）。`V3_PROFILE` 下 `0x1535440`/`0x15422b0` 避让 `wall_profile`。
  - `mob_ai_fast`（`src/performance/ai/mob_ai_fast.{hpp,cpp}`，单联机 `role <= 2`）：① 挂钩 `0x15f5be0`（Action 19 市场商品点积），绕过 `0x149e2b0` 展开改按 128-bit 位图升序直算并在 `UpdateAI` 纪元内用 FLS 512 组 2-way `MarketPriceCache` 缓存 `(market, good_idx)` 价格；② 挂钩 `0x1541030`（`BuildMobGoods`），严格限定 4 处仅读值调用点（`0x15f5fae`/`0x15f707b`/`0x15f713e`/`0x15f7eda`，排除需要 `bd[]` 的 `0x15425fb`）且 `0x158e1f0 == 0`，导出 `eval_army_goods_values_only()` 复刻 `0x1541310`/`0xa9c990`/`0x148c5c0`：免 `bd[]` 构造与每单位 1 KB 栈清零（`add_goods_val` 按位图判断初值），跨单位外提选项值、`OverrideScaleCache`（`*(opt+0x370)` 覆盖系数懒缓存）与 8 槽州修正栈缓存，空表短路并在 `u18 == u30_58` 时免 64 位除法（`w0 == 0xffff` 跳过、`w1 == 0xffff` 保留 `base`、`u28 != 100000` 同时跳过单位与编队修正）。
  - `mob_opt_cache`（`src/performance/gui/mob_opt_cache.{hpp,cpp}`，复用 `military_cache::current_sel_epoch()` 与 `session_reset`）：挂钩 `CMobilizationOption` 的 `CanActivate`（`0x18a92e0`）、`CanDeactivate`（`0x18a94d0`）与 `CheckPossible`（`0x18a90b0`）。单联机通用空触发器短路（验证 `0xbe179d`：`[trigger+0x3c] == 0` 恒返 `1`；`CanDeactivate` 任意 `err`、`CanActivate` `err == nullptr` 时委派 `CheckPossible`）；仅在主线程 UI 只读快照（`0x54658c8 == 1 && role <= 2 && err == nullptr && !ActivityScope::busy(ce)`）下按 `(kind, opt, form, active_opts FNV-1a-64 哈希)` 使用 FLS 2048 槽缓存，并在命令、选择、逻辑版本或会话代变更时失效。
  - `post_cmd_refresh_fast`（`src/performance/economy/post_cmd_refresh_fast.{hpp,cpp}` + `pace.{hpp,cpp}` `#ifdef V3_PROFILE` 观察者槽）：`0xde04c0` 仅在 `dl == 0` 预扫（`0` 跳过、`1..8` 内联 `0xdd8c50`、`>8` 回退）；`0x99cfc0`（`0x1465468` payload `+0x40`）经间接查表 `0x735ba0(&obj->[0x18])` 预扫并内联 `0x933780`；`0xe11860`（`0xde0611`）将预算并行 `mode=2, grain=1` 放宽为 `mode=1`；`0xb1a5f0`/`0x9a5150` 在 `0x94dc80` 小批量（`0 < end - begin <= 4`）置 `mode=3`；`#ifdef V3_PROFILE` 下挂钩 `0x1464db0` 并经 `pace::set_render_if_needed_observer()` 统计 28 段回调（Release 对 `pace.{hpp,cpp}` 零字节改动）。`0x1464db0` 避让 `timing`/`wall_profile`，`0x94dc80` 避让 `wall_profile`；异常路径由栈 RAII `DepthGuard`/`ShadowFreeGuard` 收尾。
  - `pop_rewrite_fast`（`src/performance/population/pop_rewrite_fast.{hpp,cpp}`，随 `feature::pop_qual_fast` 启用）：仅挂钩 `0x0e869c0`（守卫本体 `0x0e86c58`），保留 `0xea1d20` 前早退、截断 `mul_div_trunc_100k` 与两段式四舍五入（远离零）`mul_div_round_100k`、外提 `0xea1d20`（含 `0xe78e60` 在 `old != new && old <= 0 && new <= 0` 调用 `0xfb4e10` 的原生分支）、`FlsAlloc` 复用缓冲按无符号 `uint32_t` 升序排序（匹配 `0xebc8b0`）及 6 参数 `0xec4820` 调用；与 `pop_set_fast` 协作时绝不直接改写 `def+0xf8`/`def+0x160`，仅在只读探测 `def+0xf8` 命中时跳过 `0xe65b10`，清零/删除始终走 `0xe65cd0`。`V3_PROFILE` 下避让 `timing`（`stages.cpp:738`）与 `wall_profile`（`wall_profile.cpp:1563`）。
  - `pop_aux_fast`（`src/performance/population/pop_aux_fast.{hpp,cpp}`，随 `feature::pop_qual_fast` 启用）：`0xdbd4b0` 将 `0xe91370` 由 `3×` 外提为 `1×`，通过静态 `kNoopAlloc::noop_free` 防止 `0xdbcf90` 释放 `FlsAlloc` 缓冲，每次 `repeat` 迭代重拷 `weights_copy`，始终调用 `0xae84e0(filter)`，严格复刻负小数 floor 权重并在 `SHADOW=1` 时于 `0xdbcf90` 之前对比（绝不双调 RNG）；`0xe8e400` 每元素仅调 `1× 0xe7a330`、稳定降序排序并复刻 3 步回退状态机（含 Step 3 覆写）。`V3_PROFILE` 下避让 `wall_profile`。
- **Wave 2 调度** 由 `multicore_boost` 在 `UpdateStateTrades` 的三批动态任务内细分领取粒度（约为原值的 1/4，最小 4，**`v0.5.4` 起仅单机 `role==0` 启用**），仅对 `UpdateAI` 白名单中的高耗时分片按历史开销降序派发（LPT，同值按原索引，**`v0.5.4` 起仅单机 `role==0` 启用**）。不跨 `CTickTask` 重排。启动期线程池重配（`pool_rebalance`）因经 `0x147fa50` 分片改动提前诱发 `tick=3288` OOS，**`v0.5.4` 起改为默认关闭**（仅显式设置 `V3PERF_POOL_REBALANCE=1`，或显式设置 `V3PERF_TASK_N`/`V3PERF_TASK_BN` 且未设 `V3PERF_POOL_REBALANCE=0` 时启用）。`V3PERF_SPIN_PARK_US` 默认 `0`。
- **Stage B 与公网联机传输（`v0.5.4`）**：
  - `pace`：保留 50/150 ms 无人值守默认与 33 ms 交互目标，引入 `alpha=1/4` EWMA 平滑斜坡及单机 `MsgWaitForMultipleObjects(..., QS_ALLINPUT)` 零丢点击唤醒；`should_frame_pacer_yield` 维持 `256`。
  - `tex_upload_pace`：低内存模式下挂钩 `0x3c89120`（`24 MiB / 6` 次每 `16 ms` 令牌桶，有界等待 `<= 25 ms`，停顿/暂停即刻中止；`V3_PROFILE` 下通过 `set_observer()` 与 `frame_telemetry` 避免双挂钩）。
  - `diorama_opt` / `marker_diff`：`diorama_opt` 迟滞区移至隐藏侧 `[cutoff, 1.1*cutoff]` 并修复 `logic+0x08` (`CDate`) 读取；`marker_diff` 对 `< 8` 项（含空数组）安全短路。
  - `formation_astar_fast` / `navy_ai_prep_fast`：陆海编制寻路与海军 AI 准备加速（无静态 TLS 膨胀，异常与边界守卫齐全）。
  - `join_transfer`（原版 `NetTick` 已为 `ABOVE_NORMAL`，已移除冗余 `V3PERF_NET_BOOST`）：公网进房传输路径优化并在 Release 通过 `net_summary()` 输出 `[diag_net_opt]`。
  - **两层 `mimalloc` 修复**：`version.cpp`（`DllMain` 与 `StartPerformance`）同步调用 `prepare_environment()`；`options.cpp` / `engine.cpp` 在 `0x5436bb0` 校验 `(idx, name_rva)` 后，当环境变量未设或等于默认值文本时写入 `(0, 10, 100)`，保留用户自定义覆写。
  - **正式版联机 Debug 日志**：`runtime_diag.hpp` `log_session_active` 增加脱敏 `ram_total_mb`/`ram_avail_mb`/`low_mem_mode`/`cpu_logical`/`cmd_taskthreads`/`env_overrides`；Release `mp_gui_diag` 将 `oos_diff` 扩容至 `32` 项（含 `(+N_more)` 与 `cnt_mismatch`）、`discon` 扩容至 `8` 条、`[diag_runtime]` 追加 `last_h`/`gen`、新增轻量 `[diag_sync]`（房主亦保留 `first_diff_h`，OOS 路径使用 4000-spin 防丢锁）并在 `hook_xfer_start` 使用 RAII `XferStartScope`；`tasks.cpp` Release 摘要输出真实 `[diag_mp_modules]`（直接调用 `multicore_boost::format_summary()` + `rel_non_mem_mode` 门控）与 `[diag_net_opt]`。
- **Wave 2 内存** 默认启用 `MIMALLOC_ABANDONED_PAGE_DECOMMIT=1`，常规与低内存模式统一默认页延迟 `10 ms`、整段归还延迟 `100 ms`（`(10, 100)`，保留用户已指定的分配器选项；`options.hpp` 的 `expected_segment_delay()` 精确解析 `[INT_MIN, INT_MAX]` 十进制覆写值）。此前低内存默认 `(10, 0)` 在释放约 `245 MiB` 后易落入 32 MiB 段边界触发持续软缺页震荡（实测 `4.14×`），现已弃用。释放整段的提交不会释放其保留地址。

### 16 GB 机器的内存峰值控制

- **纹理流送与 DX11 回收**。`low_mem_gfx` 的 `V3PERF_LOW_MEM=auto` 在检测到物理内存总量大于零且不超过 17 GiB 时生效。`0x3c5da70` 仅在原配置未开启流送时临时设置 `texture_streaming=true` 和 2048 MiB 缓存，返回时还原，不写 `pdx_settings.json`。渲染线程核对 Clausewitz DX11 后端 `[base + 0x5c71208]`，进入最小化、连续暂停满 30 秒或读档换代时请求一次 `IDXGIDevice3::Trim()`，随即释放接口。低内存模式还每秒最多检查一次进程可用提交量 `ullAvailPageFile`。当余量 ≤2 GiB 时请求一次回收，恢复到 ≥3 GiB 后才允许再次触发。同帧触发只调用一次。 同时查询 Windows 物理内存不足通知。持续告警只请求一次，连续 30 次正常采样后重新允许。后端切换或查询接口失败时，下次采样仍可重试。既不改变纹理预算，也不强制清空工作集。
- **首轮加载的模型缓冲**。仅在低内存模式、渲染回调和设备退出挂钩均就绪时启用。对同一设备上的不可变顶点或索引缓冲，首次记录标签，再次遇到同一标签时暂存原生上传字节并持有一个 COM 引用。后续要求类型、长度及每个字节都一致才共享底层资源，各包装器独立持有和释放引用。比对数据按需提交，预算最多 24 MiB。连续 1.5 秒未增加副本后的下一次有效渲染回调、设备退出或更替时释放。内存不足、锁忙、数据不符或属于其他用途时走原生创建路径。`mesh_share` 使用单向锁序 `close_lock → lock` 串行等待在途 COM `Release()` 与 `VirtualFree` 完成。
- **不可变 DX11 纹理去重（`tex_share`）**。低内存 DX11 模式下随 `low_mem_gfx` 启用（开关 `V3PERF_TEX_SHARE=0`），挂钩唯一 `CreateTexture2D` 包装 `0x3c94d80`（`ret == 0x3c911a4`），仅接受同设备、`IMMUTABLE`、独占 `SRV`、非 MSAA、`owns_resource == 1`、完整不重复子资源（`[4 KiB, 8 MiB]`）。使用纯 C++20 标量 FIPS 180-4 SHA-256（域前缀 `"V3TXSHA1"` 绑定完整 `Key`、维度、规范序子资源元数据与全像素字节）及 96 B `head/mid/tail` 边缘样本写入 `8,192` 槽紧凑表（`< 2 MiB`，无需 64 MiB 载入拷池），覆盖 `count==2` 成对重复并沿用 `close_lock → lock` 与 1.5 s 闲置释放。
- **着色器反射精简（`shader_reflect_mini`）**。单机与联机默认开启（`V3PERF_SHADER_REFLECT_MINI=0`），挂钩 `0x3c9c5f0`（全 `.text` 唯一 `D3DReflect` 调用点位于 `0x3c9ca99`），保留 `[shader+0x30]` VS DXBC 不动，仅将 `[shader+0x28]` 替换为单块 `std::malloc` 分配的轻量原子引用计数 COM `MiniReflection`（实现描述、输入参数、按名二分且保持原序的绑定查表，上限 `256` 输入 / `1024` 绑定），随即 `real->Release()` 释放全部死 cbuffer / 变量。非预期槽位记 `unexpected` 计数并返回 `E_NOTIMPL`/`nullptr`/`E_NOINTERFACE`。
- **字体只读文件映射（`font_map_ro`）**。低内存模式且未传 `-debug_mode` 时启用（`V3PERF_FONT_MAP_RO=0|1`），挂钩 `0x3ab0cd8`（裸 stub 完整保护 `eflags` 与 `edi=0xffffffff` 等全部 14 个 GPR），直接从 `[orig_rsp+0x40]` 读取已解析的 UTF-8 OS 路径（不调用 `0x3e43270`、不碰 `VFS_mtx`），经 `CreateFileW(..., FILE_SHARE_READ)` 内核级拒写与 `PAGE_READONLY` / `FILE_MAP_READ` 映射字体并交自定义 `unmap` 分配器（`256` 槽纯叶锁 `SRWLOCK` 表，锁外 `UnmapViewOfFile` + `CloseHandle`，未知指针透传原生 `0x5439dc0`）。共享冲突、归档、大小不符或表满均干净回退原生堆拷贝。
- **读档期空指针守卫（`load_crash_guard`）与建筑估价去冗余原子锁（`building_eval_fast`）**。均在单机与联机默认开启：`load_crash_guard`（`V3PERF_LOAD_CRASH_GUARD=0`）拦截 `0x1925d40`，仅在 `app`/`logic`/`[logic+0x120]` 任一为空且 `[0x5ca72f8]` 非空时返回引擎自有无效哨兵；`building_eval_fast`（`V3PERF_BUILDING_EVAL_FAST=0`）拦截 `0x1868f70`，将同指针冗余 `shared_ptr` 原子增减由 `4` 减半为 `2`（Release 实测仅 2 条 `lock` 指令），完整保留归零释放 `0x798ad0` 与定点算术。
- **逐州邻接表预留**。低内存单机路径在地图构造器进入下一州时，只将临时候选边数组的长度归零。保留内存复用和原生排序去重，预留量按当前州计算。后续实际写边、扩容、释放和寻路继续走原路径。实现见 `src/performance/map/state_adjacency.hpp`。
- **地图边界临时表**。低内存单机模式保留每个工作槽的两个原生空表，输入表沿用原生按需分配。输出表清空后，只在容量不足时按过滤后的实际行数预留。几何生成、合并与析构顺序不变。
- **城市地图的整段回收**。仅在低内存单机 DX11 路径、页与段延迟为 10、0 ms 且有内存余量时，允许反复释放的城市表使用一个原生 mimalloc 空闲槽。该槽最多暂留 7 MiB，80 ms 后可由原生扫描回收。不会改写选项表或接管内存。条件和专项验证见[引擎笔记](ENGINE_RE_NOTES.md)。
- **修正项对象池**。低内存模式下，在已校验的渲染后端创建入口尝试一次空池调整（与 `V3PERF_FORCE_TEX_STREAM=0` 解耦，仅在 `0x5c9d578 == 0` 单机门控内生效）。1.15.3 的每批修正项占七个 512 KiB 单元。按 800 字节的原生步长，可将每批 4,096 项增加至 4,587 项。仅修改首次分配前的批量，保留原有分配、访问与销毁路径。
- **粒子分派表**。低内存模式下，仅对 `CGetUserData` 和 `CEmitter` 的工厂和克隆结果共享相同的分派表。每个节点的可写头部都落在自己的写时复制页内。按 128 字节对齐放置，每组 64 个对象，最后一个对象销毁后解除映射。读档和切换联机会话都不直接清空仍有对象的视图。实现和边界见[引擎笔记](ENGINE_RE_NOTES.md)。
- **未压缩存档**。低内存模式下，单机格式 0/1 可复用输出缓冲。仅在全部 78 段已写完、所有权和原生扩容请求通过校验后，按剩余长度推算最终容量。若总长度加 4 MiB 并按 4 KiB 向上对齐后仍小于原计划，直接预留该容量。后续存档能放下就复用，超出时重新计算。
- **流式存档**。`stream_save` 默认跟随 `compact_save`，独立于内存容量。单机格式 2/3 在进入 `0x3686130` 时先申请 32 KiB 回读环缓，在 `0x1473594` 校验成功后才接管分段。原生 ZIP 函数 `0x3ba8dd0` 从只读虚拟 `IFile` 消费数据，按段调用 `0x14a4c40` 释放。接管前失败可走原版，接管后若 ZIP 输入校验失败则清理并报错。从 `0x14735b0` 起的 25 字节保留给 `save_capacity`。 接管前借用回读区排序索引，拒绝重复所有者或容量范围相交的分段。接管后只从每次读取的新输出更新最后 32 KiB 历史，已释放的源段不再访问。超过 128 段的描述符另行分配，归还前先解除流的引用。
- **压缩存档的数据库分段**。低内存模式下仅对单机格式 3 生效。国家首块恰好占满目标时多留 64 KiB。州和利益集团首块写满后仍要追加结束标记，可预先合并一次翻倍。人口分段在已完成六分之一至四分之一、或三分之一至一半（均不含上界）时，根据已写均值和当前块估算余量，限制最大请求并跳过已按页对齐的容量。只调整目标容量，不等待、读取或提前释放后续任务。预留不足仍由原生代码追加，签名或上下文不符时保留原请求。 七类并行写入任务按分块预留 256 KiB、512 KiB 或 1 MiB。国家、州和利益集团的第一块可各消费一次同会话上次保存的大小提示，最多 32 MiB。只跨次记录容量和会话代次。
- **寻路缓存**。补给路线保留 4096 个索引桶和 2048 条记录上限，按需分配，每个线程最多缓存 65,536 段。写入失败时保留原生计算结果。同一线程的两条 A* 路径共用一份搜索数组和通行表，嵌套搜索走原版。每 256 个路线段构成一页，按本线程最近两轮用量保留。会话换代后在本线程下次进入时清理，未再次进入的线程可能保留到线程退出。分配失败时整组释放并回退原版，搜索中途失败还要还原访问计数，避免重试时沿用半初始化状态。
- **ZIP 挂钩归属**。Release 由 `stream_save` 挂钩。`-DV3_PROFILE` 下保留 `stream_hook_zip = (mode & feature::mp_join_fast) == 0`，仅启用 `mp_join_fast` 时才由 `join_deflate` 挂钩并把本地保存调用转发至 `stream_save::dispatch_zip`。普通单机 `-TaskTiming` 仍须挂钩 ZIP。
- **寻路结果写入**。普通、补给和编队寻路在写入首段或更改查询头之前，按本次图的节点数检查前驱链、节点分区和搜索代次。补给路线还要核对两端的港口连接。断链、成环或邻接表长度异常时还原访问计数，保留原输出并回退原版。正常无港口仍返回不可达。预检只读取已有搜索数组，成功路线多一次线性回溯，要求搜索和写出期间图对象保持有效。离线用例见 `src/performance/ai/*astar_fast_test.cpp`。
- **海战模型刷新**。每帧核对战争迷雾对象，换代时清除海战模型的同步记录。帧内若对象被替换、可见性行无效或省份超出行范围，则交给原版刷新。原生回调后再次核对对象，避免把旧结果写回缓存。`src/performance/map/diorama_opt_test.cpp` 分别覆盖可见、隐藏、数据无效和跨帧切换。
- **TLS 与 `.rdata`**。A*、补给寻路、州贸易与队列评估的大缓存改为每线程首次使用时分配，避免把大块 TLS 初始化模板嵌入 `V3TaskQueue.dll`。队列评估的热钩子只访问可平凡析构的线程局部状态，析构注册留在独立的分配函数中。补给寻路的跨查询通行缓存分配失败时，`tls_epoch_pass_cache()` 返回空指针，跳过换代清表，改用本次搜索的缓存。若后者也分配失败，直接调用原生通行性查询。

### 2.1 原有 27 个生产特性位

| 子系统 | Bit | 常量名 | 对应实现 | 门控（`0x5c9d578`） | 核心机制 |
|---|---:|---|---|:-:|---|
| **调度与等待** | 2 | `wait` | `src/performance/scheduling/tasks.cpp`, `src/performance/wait/` | 否 | 校准后短自旋等待（`0x237d440`），降低任务唤醒抖动。 |
| **调度与等待** | 33 | `release_short_label` | `src/performance/scheduling/pace.cpp` | 否 | 省略高频自愿让锁点的 19 字节固定标签构造（`0x147bb50`）。 |
| **调度与等待** | 38 | `yield_fast_skip` | `src/performance/scheduling/pace.cpp` | 否 | 快速跳过 `enabled=0, limited=1` 空让锁构造及无渲染请求时的 `0x147be00`。 |
| **节流与 UI** | 32 | `smart_pace` | `src/performance/scheduling/pace.cpp` | `<= 2`（分级） | 单机五速无输入时将渲染节流至 50 ms（20 Hz），配合会话唤醒事件与开局 96h 宽限期，输入/暂停 `<1 ms` 恢复。`v0.5.0` 起联机（`mp_role == 1 \|\| 2`）改用纯墙钟空闲节流（默认 `50 ms`，`V3PERF_MP_PACE_MS=0` 或 `[25, 100]`，绝不改写 `on_poll`/`on_sleep`），配合 `MsgWaitForMultipleObjects(..., QS_ALLINPUT)` 与 `150 ms` 前台输入唤醒（`<1 ms` 恢复）。 |
| **节流与 UI** | 52 | `adaptive_pace` | `src/performance/scheduling/pace.cpp` | **仅单机 (`==0`)** | 依赖 bit 32；在重 tick 在途时自适应将帧间隔平滑延展至 150 ms（`V3PERF_PACE_MAX_MS`）。 |
| **节流与 UI** | 53 | `gui_update_skip` | `src/performance/gui/gui_update_fast.cpp` | `<= 2`（分级） | 依赖 bit 32（`pace.cpp` 同步将其纳入 `0x1097c70` 命令纪元挂钩）。仅在 `tt_cnt == 0`、焦点与两棵树稳定且处于同一静止模拟瞬间（`tick_date` 与 `cmd_epoch` 不变、`!ActivityScope::busy(cmd_epoch)`，SP/MP 同规则）时跳过；绝不在有提示框、跨 tick 或命令/tick 在途时跳过（防 `DataWrapper` 悬垂引用如 `0x216BC0A`，跨 tick 降频交由 `smart_pace`/`adaptive_pace` 整帧节流）。严格全跳或全不跳（Walk 1 决定，双树皆跳过才恢复 `ctx+0x4bc` 邮戳），非 `0x239e88d` 调用与异线程透传安全；已移除 `0x1d60ea0`/`0x36af660`/`BindingSnapshot` 与 `thread_local`（`emutls=0`）。`V3PERF_GUI_TICKS=0`（或 `off`/`false`）彻底关闭跳过。 |
| **节流与 UI** | 42 | `military_gui_cache` | `src/performance/gui/military_cache.cpp` | `<= 2` | 为 4 处无原生缓存的军事面板绑定函数（`0x1a86640/720/810/aa0`）建立 2048 槽 TLS 缓存，在命令与选择变更时即时失效。 |
| **内存与存档** | 21 | `compact_save` | `src/performance/memory/save_capacity.cpp` | **仅单机 (`==0`)** | 优化本地保存时的缓冲预留与扩容行为，减少大档保存时的重复搬移。 |
| **人口与迁移** | 11 | `copy_slots` | `src/performance/population/migration.cpp` | `<= 2` | 复用迁移查找表缓冲，避免重复分配。 |
| **人口与迁移** | 45 | `migration_direct_lookup` | `src/performance/population/migration.cpp` | **仅单机 (`==0`)** | 依赖 bit 11；仅在单机只读迁移查询期间直接寻址原表，联机与 `-TaskTiming FULL` 一致走 `copy_slots` + `copy_or_forward`。 |
| **人口与迁移** | 50 | `migration_commit_fast` | `src/performance/population/migration_commit.cpp` | `<= 2` | 经济迁移提交快路径（`0x15997f0`/`0x14ecae0`/`0x14ef070`）。文化范围表兼作候选集合，按需分配。单机按文化跳过本批已耗尽或确定不能迁移的连续前缀，部分迁出和阈值中断保留当前行。接纳度表地址或表头变化时，清除国家子表和歧视判断缓存。候选收集或份额计算发生分配异常时，本轮停用缓存。写回前失败，按已登记的迁移量恢复两端预算和入口随机数计数，再交给原版。写回后不重放。 |
| **人口与迁移** | 44 | `pop_qual_fast` | `src/performance/population/pop_fast.cpp` | `<= 2` | 人口资质计算快路径（`0xE7A330`/`0xE83730`）。单机校验全部行和三张表的范围后原地写回，联机沿用整表暂存。`v0.4.4` 同位挂载 `employment_commit_fast`（`0xa39bd0`/`0xe79b80`/`0xe709e0`/`0x95b640`）。 |
| **人口与迁移** | 54 | `cnpm_fast` | `src/performance/population/cnpm_fast.cpp` | `<= 2` | 文化/政治运动生成评估（`0xe5edd0`）并行化与确定性归并（含 TLS 槽位 0 校验）。单机连续命中时借用原数组切片至所有助手汇合，离散命中及联机按原序复制。 |
| **人口与迁移** | 60 | `pop_set_fast` | `src/performance/population/pop_set_fast.cpp` | `<= 2` | 为利益集团与政治运动的人口集合（`0x0fb4c60/e10`、`0x0e65b10/cd0`）维护 `SRWLOCK` 影子索引，实现 `O(1)` 原位尾交换删改。单机仅缓存行号，联机保留完整键值。见[人口分配与回收](ENGINE_RE_NOTES.md#28-相对偏移快照的适用范围)。 |
| **经济与市场** | 15 | `modifiers` | `src/performance/population/parallel.cpp` | `<= 2` | 修正器并行任务粒度优化。 |
| **经济与市场** | 28 | `pricing_grain` | `src/performance/population/parallel.cpp` | `<= 2` | 价格更新并行块粒度调优。 |
| **经济与市场** | 31 | `market_grain` | `src/performance/population/parallel.cpp` | `<= 2` | 市场更新并行块粒度调优。 |
| **经济与市场** | 34 | `construction_grain` | `src/performance/population/parallel.cpp` | `<= 2` | 建造更新并行块粒度调优。 |
| **经济与市场** | 49 | `state_trades_fast` | `src/performance/economy/state_trades_fast.cpp` | `<= 2` | `UpdateStateTrades`（`0xde08e0`）作用域内对 `0x941960` 与 `0xdd6260` 建立按代失效的定长 TLS 缓存（跨角色切换毒化）。`v0.5.0` 新增可选 P1（`0xda4650`），改用 32 字节栈快照 + RAII 原地回滚替代拷贝 8 份堆上 `GoodsMap`（`V3PERF_STATE_TRADES_P1=0` 关闭）。 |
| **经济与市场** | 55 | `market_delta_fast` | `src/performance/economy/market_delta_fast.cpp` | `<= 2` | 市场商品增量评估（`0x10434d0`/`0xc89450`）零堆分配内联快路径，`v0.4.4` 同位挂载 `goods_price_fast`（`0x148b030`/`0x148b170`/`0x148a380`/`0x148a570`）。 |
| **经济与市场** | 61 | `queue_eval_fast` | `src/performance/economy/queue_eval_fast.cpp` | `<= 2` | `0x0918e00` 作用域内用 7 钩子 TLS `O(1)` 索引替代多国队列计数、单队列扫描（`0x08c60a0`）、跨国投资分桶（`0x09649b0`）与无提示校验（`0x08f72b0`/`0x0dda1c0`/`0x1867ba0`），由 `0x08f78f0` 精确维护翻转增量。`v0.5.0` 同位挂载 Wave 3 `invest_priority_fast`（`0x166b2d0`，当前源码仅在单机执行，`wall_profile` 下跳过）：持久化工作池克隆 `cand` 并行预计算 `64–512` 州国家（非阻塞 `g_wave3_busy` 门控），并在调用线程串行提交内联 `0x166d010` PRNG（开关 `V3PERF_WAVE3=0`、`V3PERF_WAVE3_MIN_STATES`、`V3PERF_WAVE3_SHADOW=1`）。 |
| **AI 与寻路** | 35 | `diplomacy_fast` | `src/performance/ai/fast_paths.cpp` | `<= 2` | AI 外交评分与常用关系查表快路径。 |
| **AI 与寻路** | 36 | `fast_isqrt` | `src/performance/ai/fast_paths.cpp` | 否 | 逐位精确的定点整数平方根快路径（纯无状态数学）。 |
| **AI 与寻路** | 43 | `astar_fast` | `src/performance/ai/astar_fast.cpp` | `<= 2` | 陆海战略 A* 寻路（挂钩 `0xCBEE30`，内调通行性辅助 `0x1528450`）复用线程内开放集与通行性缓存。 |
| **AI 与寻路** | 58 | `supply_astar_fast` | `src/performance/ai/supply_astar_fast.cpp` | `<= 2` | 补给网络双生 A* 加速及 `UpdateAI`（`0x165c4c0`/`0x16e1e40`）作用域持续通行/路线缓存。 |
| **地图渲染** | 40 | `map_diorama_opt` | `src/performance/map/diorama_opt.cpp` | `<= 2` | 跳过无海战时的海战侧同步与高空远景下的 `0x28b81a0` 重建，拉近视角 0 帧恢复原生重建。 |
| **地图渲染** | 41 | `marker_diff_fast` | `src/performance/map/marker_diff.cpp` | `<= 2` | 地图标记差量对比，跳过未变化标记的重复刷新。 |

### 2.2 诊断/实验专用位与 `valid()` 互斥规则

- **仅在 `-DV3_PROFILE` 构建中合法的诊断位**（Release 构建中 `v3::feature::valid()` 一律拒绝）：
  - `timing`（bit 7）及其子位（`render_budget`, `short_label`, `wake`, `observe_calls`, `trivial_action`, `observe_save`, `pulse_filter`, `fast_rate`, `country_grain`, `audit_lookup`, `direct_lookup`, `audit_distance`, `fast_distance`, `widget_counts`）。
  - `search` 族（`observe_search`, `pause_search`, `adaptive_search`，彼此互斥且与 `pricing_grain`/`market_grain` 互斥）。
  - `opt_probe`（bit 37，与 `timing`、`wall_profile`、`map_diorama_opt`、`military_gui_cache` 互斥）。`VirtualAlloc` 和 `VirtualFree` 缺少已核验的 24 字节入口签名，两项均停用。`[direction4_virtual_alloc]` 保留列头，`va_hooks=0 not_sampled` 表示未采样，不输出零计数。mimalloc 大块分配探针（`0x4404a20`）独立校验，查看 `mi_hook` 判定是否启用。
  - `wall_profile`（bit 46，与 `timing`、`opt_probe` 互斥；启用时跳过与已启用优化位冲突的内层探针）。
  - [热加入实验](ROADMAP_SPECS.md) `mp_join_fast`（bit 63）要求 `mp_resync_guard`（bit 62），与 `timing` 互斥。
- **M2 会话重置**。Release 与 `-TaskTiming` 均可显式启用 bit 62。给游戏进程同时传入 `V3PERF_TEST_TRACE` 与 `V3PERF_TASK_TEST=8427993432342956036`（原有掩码加 bit 62），核对 `engine.csv` 第 9 列。正式包的玩家掩码也安装会话复位，但只在显式增加 bit 62 时切换为迁移表完整复制。Release 拒绝 bit 63，不含换代历史、`[diag_sync]` 和 `[diag_join]`。`v0.4.4` 起 18 个确定性/本地渲染位对 `role <= 2` 生效。`adaptive_pace`、`compact_save` 和 `migration_direct_lookup` 仍限单机。联机节流与 GUI 跳过条件见第 2.1 节。保留 19/43 列统计接口。
- **造船队列与 AI 提交**。在 `-TaskTiming` 下单独启用造船优化须显式选择 bit 61、62、追踪文件及 `V3PERF_MP_UNLOCK=32`。普通队列求值仍按 bit 61 的单机条件执行。AI 目标耗时探针另需 `V3PERF_AI_PROBE=1`、追踪文件、显式 bit 62 且不启用联机计算实验。正式包不含该探针。
- **M3A 热加入**。仅 `-TaskTiming` 接受 `13835058055282163712`（bit 62、63），可与 `4611686018427387904`（仅 bit 62）配对测进房。bit 63 仍需 bit 62，可省略 bit 32。bit 32 和 bit 63 各自与另占休眠入口的 `timing` 互斥。未开 bit 32 时，会话命令入口记录角色，仍缺图形帧和周段任务样本。
- **房主重建**。`-TaskTiming` 单独测试时需 bit 62、63、追踪文件及 `V3PERF_MP_UNLOCK=64`。唯一允许的联合实验是掩码恰好为 `16140901068790824960`（32、61、62、63）时显式设置 `V3PERF_MP_UNLOCK=96`，同时验证造船。仅在热加入房主同代、同一命令线程、最外层 `h_rebuild` 内，优化已核验调用点的无提示文本战斗单位修正计算。每个键只计算一次散列，再按原顺序查询各表，保留重复键、原生引用计数和定点乘法。跨次调用不保留查表结果。客户端与平时的模拟仍走原函数。
- **军事编队区域顺序**。`-TaskTiming` 仅在联机时生效，须显式开启 M2 和 `V3PERF_REGION_ORDER=1`。在原生任务汇合后、逻辑线程仍持有世界锁时，按模板序号整理整批待更新区域。保留原生追加、去重和成员集合。先在临时副本校验，重复键、空项、换代、重入、热加入期间或超过容量和 256 项上限均不回写。双端需要同包同开关，不能由单端相等推定整个对局同步。
- **人口见证归约**。在上述诊断模式、编队追踪和 `V3PERF_POP_WITNESS` 已生效时，双端增加 `V3PERF_POP_RUNTIME=1`。锁持有者整页读取 1024 槽，失败退回 64 槽分片，仍逐槽核验 ID、代次、地址和职业值。同一时点按块号递增发布一组，读取失败仅拒绝本块，持锁线程、角色或会话变化则整组拒绝。已有诊断线程或退出摘要只处理州、职业、文化的数值副本。同窗口、同代、同角色、同块的相邻帧按原序逐字节比较，完全相同复用属性摘要，最多 16 行变化时增量维护排序副本，其余全排。槽位摘要每帧重算。核对 `[diag_pop_runtime]` 的 `queued`、`reduced`、`pages+fallback` 与 `[diag_pop_witness]` 的 `recorded`、`saved`，单块均为 26，三块均为 78，错误全零。`off_thread` 统计跨线程归约行，`reused` 和 `patched` 分别统计复用和增量行。此项只减少诊断工作，不改变人口模拟或同步协议。

  生产端对同一块最多保存 16 行变更，超限或失去前帧时按需保存完整有效行。消费后释放整块，写盘重试只用已有摘要。分配失败时当场归约，并使下一帧重新建立基线。三块共 78 帧的固定存储净减约 834 KiB。若所有帧均有 1,024 行且全量积压，最坏比旧版多占约 102 KiB，不计分配器开销。
- **同局三块追踪**。第 204 次失步实验使用 `V3PERF_POP_WITNESS=60258984,60259344,16,81,109` 和 `V3PERF_POP_OBJECT_TRACE=60259056,16,81,109`。三个原生写入任务各有独立缓冲和活动位，某块先完成不会关闭其他块的字段追踪。汇合后按块号依次核对同一人口父帧的块末值，分别保存 VPO1，要求 `[diag_pop_objects] saved=3 failed=0`。原单块格式和文件名保留。若对象键或槽序不同，仅据此缩小范围，不跨身份推断字段首差。
- **未进默认组合的保留开关**：`batch`（bits 0–1）、`pool`（bit 3）、`growth`（bit 4）、`init_rows`（bit 5）、`memory_only`（bit 6，独占模式）、`migration`（bit 8）、`quick_wait`（bit 14，与 `wait` 互斥）、`smart_lock_gate`（bit 39，依赖 `smart_pace`，见下节淘汰说明）。

#### 2.2.1 单机组合调度与增量计算

正式包的政治运动评估（CNPM）在首次并行时确定池容量，含调用者最多 8 人。扩容、跨块协作和下表的增量计算仅供 `-TaskTiming` 实验。须显式选择玩家掩码并开启追踪，`V3PERF_SCHEDULE=3` 才启用整组。模式 0 保留对照计时，1、2 用于分开检查扩容和共享游标。联机回到各入口原有路径，双端的调度提示与任务 CPU 采样均不能证明这些单机候选执行过。

| 作用域 | 可以并行或复用的工作 | 必须保留的顺序与失效条件 |
|---|---|---|
| [CNPM 单批评估](../src/performance/population/cnpm_fast.cpp) | 按筛选后行数、其他运动和可用核心分配助手。调用者和助手可接手未开始的子块。慢分片反馈只调整后续同类批次的分块。 | 少于 32 行、池忙或没有可用助手时串行。单行内原生回调顺序不变。只能提前归并已发布的连续前缀，遇缺口须等待。仅可取消未入场名额，已入场助手全部完成后才能释放引用。换代、参与人数或基础分片数变化后重新积累反馈。 |
| [原生任务组汇合](../src/performance/scheduling/dependency_join.cpp) | 只在核验过的双组调用点，两组均已发布且第一组仍忙时，调用线程可通过原生领取函数接手第二组。 | 重入、换代或角色变化时停止接手。两组仍按原顺序汇合。通用汇合只有在句柄类型匹配、任务均为空或已到终态时才可省去逐项等待，仍由原生函数释放引用。不能据此重排州贸易、就业或 AI 阶段。 |
| [市场需求](../src/performance/economy/market_delta_fast.hpp) | 每线程只保存上一批最多 16 行的数值。逐行核对商品编号、基价及原值、州值、变化量，只重算变化的权重。 | 会话代、行数或除数变化时重新计算。复用归一化结果还须两组总权重和本行的上下限、倍率均未变。超过 16 行走本批稀疏计算。中断或失败不发布部分结果。 |
| [迁移排序](../src/performance/population/migration_commit.hpp) | 同一市场与文化内，候选总数相同且入选项为旧集合子集时，可按旧顺序筛出本次对象。 | 逐位置核对州编号和评分。新增入选项、键值变化或超过 64 项时放弃旧顺序。保留本次筛选、写回和随机数消耗顺序。 |
| [州贸易](../src/performance/economy/state_trades_fast.cpp)与[补给寻路](../src/performance/ai/supply_astar_fast.hpp) | 州贸易在同轮按州和商品复查缓存。补给搜索内相邻同键查询只复用首个探测槽号。 | 州贸易跨轮重算。补给仍核对轮次、国家对、州和海陆标志，槽冲突时按原规则查找。相同地址不能证明输入未变。 |

14 项组合离线测试覆盖了线程协作、依赖汇合与增量结果核对。确认实机收益仍需按[单项优化实验](BENCHMARKING.md#单项优化实验)核对命中、完整窗口耗时、模拟状态与错误差异。提前归并会把一部分工作移到等待计时之前，仅凭等待缩短无法判断整段耗时。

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
| `vc_task_grain` / `invest_dedup` | 调整国家块粒度 / 投资去重 | [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 隔离证明长尾在单国/单市场内部且去重仅命中 103 次，无净收益，已移除。 |

### 2.4 核心实现踩坑与工程约束（v0.5.0 沉淀）

- **MinGW UCRT64 `thread_local` 会生成 `__emutls_get_address`**：在数百万次调用的热路径（`goods_price_fast`、`oos_checksum_fast`、`state_trades_p1`）上禁用 `thread_local` 计数器与未批处理的原子 `fetch_add`；须通过 `-S` 汇编核验 `emutls=0` 与 `lock=0`（叶函数另需核验无 `push`/`sub rsp`/`call`）。
- **原版 `1.15.3` 基础设施任务的并发竞态。** `CTickTask_UpdateStateInfrastructure`（`0xdde080`）按 `workers + 1` 分块会在异构双机上改变邻州更新顺序，叠加非幂等的 `travel_connection`（`idx=18`）增量与 `[world+0x4958]` 无锁写，诱发 `4:Counters` 失步。联机须在任务入口切换至串行标志值 `2`（`infra_sync_fix`），仅在汇合后排序为时已晚。核心挂钩启用成功后，再校验并单独启用此项。入口签名不匹配或创建失败时跳过，缺少原函数指针或启用失败时仅移除刚创建的挂钩。日志出现 `infra_sync_fix_skipped` 表示该端仍走原版基础设施更新，其他优化继续运行。
- **基础设施并行实验**仅在两端的 `-TaskTiming` 构建显式启用 [`--infra-parallel`](BENCHMARKING.md) 时测试。保留原生分块，在各分块内暂存道路调用的四个参数，原生汇合后由分派线程按州向量顺序调用原函数。每批暂存区占每州 16 字节，只保留到本批写回结束。额外挂钩不可用、分块模式不符、批次占用或分配失败时，在计算开始前走单次串行范围。执行中发现越界或统计不符时标记 `bad`，停止后续批次实验，不能重跑已改动的州。此路径尚待双端验证，正式版保持原策略。
- **共享入口与防重复挂钩规则**：全项目以下 RVAs 由单一模块持有，其他模块严禁二次 `MH_CreateHook`——`0xe12690`（`multicore_boost.cpp`，承载 `mode=3` 与贸易作用域回调）、`0x3e1f490`（`multicore_boost.cpp` / `search.cpp`，经 `set_park_idle_hook` 共享给 `mi_worker_collect`）、`0x147be00`（`pace.cpp`，`#ifdef V3_PROFILE` 下经 `set_render_if_needed_observer` 共享给 `post_cmd_refresh_fast`）、`0xda5a40`（`state_trades_soa.cpp` 经 `allow_da5a40_hook` 避让 `wall_profile`）、`0x3e4b180`（`oos_checksum_fast.hpp` / `formation_trace.hpp`，`token_lookup_fast` 仅挂 `0x3e44d90`/`0x3e4ae80`）、`0x167fca0`（`mp_gui_diag.cpp` 持有单钩，经 `set_inv_score_167_delegate` 委托给 `invest_stage2_fast::dispatch`，`timing`/`wall_profile` 及 `V3_PROFILE` `weekly::active()` 下避让）、`0x1464db0`（`post_cmd_refresh_fast.cpp` 仅在 `V3_PROFILE` 且未启用 `timing`/`wall_profile` 时挂钩）、`0x0e869c0`（`pop_rewrite_fast.cpp` 避让 `timing` 与 `wall_profile`）、`0x1535440`/`0x15422b0`/`0x094dc80` 子并行点与 `0xdbd4b0`/`0xe8e400`（分别避让 `wall_profile`），以及 `0x18a92e0`/`0x18a94d0`/`0x18a90b0`（`mob_opt_cache.cpp`）与 `0x15f5be0`/`0x1541030`（`mob_ai_fast.cpp`）。此外，**`PrologueGuard` 须严格排除自身与同级已挂钩入口**：`pop_rewrite_fast` 的 `PrologueGuard` 仅校验 18 个未挂钩 RVA（含本体 `0x0e86c58`），显式排除 `0xe869c0`、`0xfb4c60`、`0xfb4e10`、`0xe65b10`、`0xe65cd0`、`0xe79b80`、`0xe83730`（避免 Release 首调即因 `0xE9` 跳转自熔断）；`pop_aux_fast` 的 `PrologueGuard` 排除 `0xe91370`（`profiling/calls.cpp:149`）。
- **析构/退出与异常安全**：`DLL_PROCESS_DETACH` 期间运行的摘要函数（如 `gui_anim_pool::summary()`、`VtableHist::top_live()`）须使用 `TryAcquireSRWLockShared` 防退出死锁；调用引擎虚函数或可能抛 MSVC 异常的 detour 禁止标记 `noexcept` 并须用 RAII 解锁；替换 `.rdata` IAT 必须先 `release` 发布原指针再执行 `InterlockedCompareExchangePointer` CAS。
- **诊断构建摘要**：`-DV3_PROFILE` 构建额外输出 `[diag_oos_fast]`、`[diag_infra_fix]`、`[state_trades_p1]`、`[state_trades_soa]`、`[diag_wave3]`、`[diag_invest_eval]`、`[diag_invest_stage2]`、`[multicore_boost]`、`[multicore_boost_b2]`、`[vfs_neg_cache]`、`[gui_anim_pool]`、`[mi_worker_collect]`、`[debug_mesh_skip]`、`[token_lookup_fast]`、`[log_filter]`、`[gfx_driver_opt]`、`[low_mem_gfx]` 与 `[stream_save]`，以及 `[ai_a39_fast]`、`[mob_ai_fast]`、`[mob_opt_cache]`、`[post_cmd_refresh_fast]`/`[post_cmd_segs]`、`[pop_rewrite_fast]`、`[pop_aux_fast]`（其中前沿模块在 Release 同步输出紧凑版 `summary`/`summary_compact`）。Release 默认剥离其余热路径遥测。

---

## 3. 诊断日志架构（`v3perf_error.log` v0.4.3 + Stage M1 `mp_gui_diag`）

v0.4.2 将单份 `V3Performance\v3perf_error.log` 升级为涵盖“启动激活 → 运行期卡顿/报错/联机异常 → 崩溃/退出收尾”的全链路零配置诊断文件。

### 3.1 落盘通道与防膨胀机制

- **日志文件与轮转**（`src/shared/diag_log.hpp`）：默认写入 `<Victoria 3>\binaries\V3Performance\v3perf_error.log`（无写权限时自动回退至 `%TEMP%\v3perf_error.log`）；文件超过 **`2 MiB`（`2,097,152 B`）** 时原子轮转为 `.prev`。
- **触发时机**（`src/performance/engine.cpp`、`src/performance/diag/runtime_diag.hpp`、`src/launcher/play.cpp`、`src/bootstrap/version.cpp`）：
  1. **启动与激活**：`Play.exe` 记录 `launch_started` / `launch_attempt` / `launch_result` / `dll_corrupt_or_blocked` / `smart_app_control_blocked`；`version.dll` 记录失效令牌或设置 `activate_via=env|token`；`V3Run()` 记录 `session_active`。模块加载失败或版本不符时，`exe_name`、`dll_name` 只写文件名，旧版 `exe_path`、`dll_path` 可能含个人路径，分享前需检查。
  2. **玩家实时快照**仅在 `!record && mode != memory_only` 时启用。设置有效的 `V3PERF_TEST_TRACE` 后仍采集 M1 计数，但不写即时告警和周期快照。可在正常退出时从 `session_exit` 核对 `hooks_mask` 和 `active_mode`。
     - 每 **1 秒** 轮询 `V3HasPendingDiagAlert()`：出现首例 OOS、`"Out of sync! Invalid command"`、Nakama/Steam 断线或 `>= 1500 ms` 卡顿（带 15 秒冷却）时立即写入 `diag_alert`。
     - 每 **60 秒** 比对活动计数指纹（`task[0..18]` + `extra[0]` + `extra[2..21]` + `extra[24..42]`），仅在指纹变化时写入 `periodic_snapshot`。指纹排除了 `frames_rendered` 与 `gui_upd_skips/runs`，仍包含地图、标记和军事面板计数。暂停时这些计数也可能变化，不能据快照判断模拟已推进。
  3. **崩溃与正常退出**。VEH/UEF 使用 `g_crash_logged` 和静态 16 KiB 缓冲区记录首次致命异常。发生 `STACK_OVERFLOW` 时保留异常头，跳过计数与完整诊断摘要，减少故障线程的栈占用。正常退出时 `log_session_exit()` 补记终态摘要。完整的逐日统计、卡顿记录和 16 行长引擎日志合计可能超过旧版 8 KiB 缓冲区，导致尾部截断。复测新版时，确认第 16 行日志和报告结束分隔线均完整。
- **运行计数**（`format_runtime_counters`）：读取 `V3TaskStats[19]` 和 `V3ExtraStats[43]` 共 62 个槽位，摘要输出 49 个字段，其中 6 个来自 task，43 个来自 extra（含全部 v0.4.x 新增计数 `trade_*`、`mc_*`、`gui_upd_*`、`cnpm_*`、`mkt_*`、`sup_*`、`pop_*`、`qev_*`）。

**启动白屏的判读**。先按 PID 和 UTC 时间拆开各次会话。常规模式的 `session_active` 在任务模块初始化成功后写入，不能证明 DX11 已显示首帧。`launcher_platform=steam` 来自安装目录的启动器配置，不能区分 Steam 库、启动器或直接运行。首个 `ideal_cores=0` 也不能单独证明调度异常。若只有启动段，需对照同次游戏的 `logs/system.log`、`debug.log`、`error.log` 和正常退出或崩溃记录，确认卡在设备初始化、着色器编译还是更晚阶段。

旧日志要同时检查默认掩码和 DLL 版本。`v0.4.1` 标签的 `kPatchVersion` 沿用了 `v0.4.0`，但默认掩码已从 `1510464404701874180` 变为 `3816307413915568132`。仅看日志头不能认定混装。复验时保持同一播放集和图形设置，在启动凭证失效后从 Steam 库启动一次，再用 `Play.exe` 启动一次，分别核对时间和补丁是否激活。

**启动边界**。仅加载转发层 `version.dll` 或存在 `SteamAppId`、`SteamGameId` 均不足以激活核心。两个版本的隔离加载测试均确认，`V3PERF_ACTIVE=1` 和有效的 `.launch_armed` 各自足以触发核心加载。显式 `0` 会提前返回，未消费的凭证仍可能触发下一次启动。无环境标记时，凭证按生成时间计算，有效范围为 0 至 900 秒，未来、过期和格式错误的凭证均被拒绝。要排除转发层本身的影响，需另用没有本补丁 `version.dll` 的干净副本对照。

### 3.2 `src/performance/diag/mp_gui_diag` 只读遥测引擎

- **12 处只读 MinHook 挂钩**（11 处核心 + 第 12 处 `0x167fca0` 仅在未启用 `timing`/`wall_profile` 时启用，且与 `wall_profile.cpp` 双向互斥）。每个钩子独立校验 24B PE 签名并记录位掩码 `hooks_mask`，单个失败仅优雅降级，**永不影响 `V3StartTasks` 成功启动**。
- **3 个共享原子观察者槽位 + 1 个共享委托槽位**：`0x366bae0`（`xfer_start`）、`0x3695090`（`hotjoin_ser`）、`0x3b6cb60`（`steam_send`）通过 `set_*_observer()` 供 M3A 实验复用；`0x167fca0`（`inv_score_167`）通过 `set_inv_score_167_delegate()` 在保留外层 QPC 计时（`inv_167fca0_ms`）与 `hooks_mask=0xfff` 的前提下委托给 `invest_stage2_fast::dispatch`（`prepare()` 入口自动清空委托，且 `V3_PROFILE` `weekly::active()` 下不注册）。显式请求 M3A 时三处观察者必须全部成功，否则在启用前撤销整批。默认组合仍逐项降级。
- **VEH / 崩溃零死锁保障**：全部 4 把内部锁均为不可嵌套的叶级 `std::atomic_flag`，通过有界退避 `SpinGuard(flag, 2000)` 获取；即便业务线程在持锁瞬间崩溃，VEH 调用 `V3FormatDiagSummary` 也会在极短自旋后跳过该段，绝不死锁。
- **零堆分配静态环形缓冲与隐私脱敏**：
  - `first_14_days[14]`（首个在局运行起前 14 天逐日记录）+ `top_8_slowest_days[8]` + 7 档日耗时直方图（`<250ms` 至 `>=15s`），每条归因 `dur_ms` / `qev_0918_ms` / `inv_167fca0_ms` / `gfx_ms` / `sess_cmd_ms`。暂停时保留当日进度并排除暂停时间，回到菜单时丢弃未完成日，避免跨局误计卡顿。
  - 汇总 `queue_eval_fast::diag_snapshot()`（Release 级 QPC 统计 `on_0918e00` 调用/总耗时/峰值，以及批处理 `mp_bypass`、`tooltip_bypass`、`ungated_08c60a0/09649b0/0dda1c0`）。
  - `LogEntry[64]` 按 `(file_basename_hash, line, cat, level)` 做 FNV-1a 去重计数。每条 `CPdxLog::Log` 最多保留 191 B，清洗 `\r\n`，将 Windows 用户目录（含空格、标点或连续路径分隔符）脱敏为 `\Users\<user>\`，连续至少 17 位的十进制数字（含 SteamID64）替换为 `<id>`。长消息中的无效命令 OOS 标记可在摘要截断后继续识别，扫描不超过消息声明长度和 65536 B 两者中的较小值。
  - `FreezeEntry[32]`（`>250 ms` 的 `gfx`/`sess_cmd`/`hotjoin_ser`/`day_tick` 卡顿）、`OosReport`（最多 16 项发散校验分类）、`DisconnectEntry[8]`（SteamID 经 `fnv1a_32_u64` 单向哈希，永不落盘明文 SteamID）、`ClickDropEntry[16]`（联机顶层命令执行前后 `serial[0]` 不变的待核线索）。四种[系统命令](ENGINE_RE_NOTES.md#22-调度器节流世界锁与-ui-子系统)的计数未变事件单列为 `system_no_serial`，其余计入 `click_drops`。仅凭该计数无法判断玩家输入是否丢失。
  - `V3FormatDiagSummary` 的基础分段包括 `[diag_runtime]`、`[diag_days_first14]`、`[diag_days_top8]`、`[diag_qev_inv]`、`[diag_gui_pace]`、`[diag_mp]`、`[diag_freezes]`、`[diag_pdx_logs]`。日记录有样本时才输出。`-TaskTiming` 的 bit 62 增加客户端校验统计 `[diag_sync]`，bit 63 增加热加入统计 `[diag_join]`。联机复核按[双机验证步骤](BENCHMARKING.md)执行。
  - `[diag_mp]` 的 `astar_mp_bypass` 单列联机时主动走原版的 A* 调用。单机快路径回退仍记入 `V3ExtraStats[13]` 并触发原告警。旧版两者合计，联机回退数本身不能证明寻路异常。
  - 读取联机记录遇到锁竞争且无法确认 OOS 时，摘要标记 `oos=unknown`、`snapshot_ok=0`。若已检测到 OOS 或校验值明确不符，但写入详情时未取得锁，后续摘要持续标记 `oos=1`、`snapshot_ok=0`，即使锁已释放也不能采信详情中的零值。只有 `oos=0` 且 `snapshot_ok=1` 的记录可用于零 OOS 复核，仍须核对双端挂钩与观测区间。

### 3.3 任务随机数追踪（`-DV3_PROFILE`）

`seed_trace` 默认关闭。设置 `V3PERF_SEED_TRACE=1` 开启，可用 `V3PERF_SEED_TRACE_WIN=<起始小时>,<结束小时>` 限定逻辑小时闭区间。已有任务计时挂钩时复用其入口，否则单独挂钩 `0x1480100`。4096 槽环缓按会话代、逻辑小时、角色和任务 RVA 记录执行前后的 `RANDOM_COUNT` 与命令计数，重入时跳过。`[diag_seed_trace]` 汇总写入和丢弃情况，`[seed_trace]` 最多列出最近 32 条随机数增量非零的记录。双端比对须先对齐会话和逻辑小时，Release 不采样。

---

## 4. 离线单元测试矩阵

每次 `./build.ps1` 构建自动编译并运行全部 C++ 单元测试（Release **78 项**，含 77 项通用与 1 项 Release 专属 `join_rebuild_test`；`-TaskTiming` **87 项**，含 77 项通用与 10 项诊断专属；均含 `ai_a39_fast_test`、`mob_ai_fast_test`、`mob_opt_cache_test`、`post_cmd_refresh_fast_test`、`pop_rewrite_fast_test`、`pop_aux_fast_test`、`auto_resync_test`、`infra_sync_fix_test`、`oos_checksum_fast_test`、`invest_priority_fast_test`、`eval_goods_test`、`invest_stage2_fast_test`、`load_crash_guard_test`、`tex_share_test`、`shader_reflect_mini_test`、`font_map_ro_test`、`building_eval_fast_test` 和用诊断选项编译的 `cnpm_pool_test`）。Python 离线测试通过 `python -B -m unittest discover -s tests -t . -p "test_*.py"` 独立运行（无需启动游戏）。保留 `-t .`，让测试发现过程通过 `tests/__init__.py` 把 `scripts/` 加入模块搜索路径。

| 类别 | 测试目标（`build.ps1` / `unittest`） | 数量 | 覆盖重点 |
|---|---|---:|---|
| 启动器与诊断 | `build_id_test`, `mp_gui_diag_test`, `infra_sync_fix_test`, `load_crash_guard_test`, `seed_trace_test`, `auto_resync_test`, `play_test`, `frame_telemetry_test`, `updater_test`, `log_filter_test` | 10 | 读档期空指针守卫、随机数窗口与环缓、自动重同步、自动更新校验、帧遥测与日志过滤、PE 解析、运行计数格式化、运行时日志快照、`0xdde080` 标志位/角色/开关门控、OOS 读写锁竞争及释放后复核、14 天/Top-8 排除暂停时间、FNV 日志去重与 `\Users\<user>\` 脱敏、8 线程并发、`.launch_armed` 令牌/时钟偏移、默认 Steam 与 `--direct`/`--launcher` 参数解析、`dowser` 回退决策、Smart App Control 错误码 |
| 调度、等待与节流 | `scheduler_test`, `topology_test`, `multicore_boost_test`, `queue_test`, `pace_test`, `wait_test`, `join_transfer_test` | 7 | 线程池配额与 LPT、CPU-Set 排序、`feature::valid()` 互斥与 `player` 位掩码、96h 开局宽限期、联机墙钟空闲节流、公网进房传输与校准等待策略 |
| 地图与 GUI | `diorama_opt_test`, `marker_diff_test`, `military_cache_test`, `mob_opt_cache_test`, `gui_update_fast_test` | 5 | 近景 0 帧恢复、标记差量、2048 槽 TLS 军事缓存失效、动员选项空触发器短路与 2048 槽 FLS UI 缓存（含 `active_opts` 哈希与 `sel_epoch` 失效）、同 tick 静止帧 UI 控件树全跳/全不跳、`tt_cnt==0` 与命令在途保护、跨 tick 禁止跳过、`V3PERF_GUI_TICKS=0` 关闭、异线程透传、非 `0x239e88d` 重入隔离与 `0x4bc` 邮戳恢复 |
| AI 与寻路 | `ai_fast_test`, `action_batch_test`, `astar_fast_test`, `supply_astar_fast_test`, `ship_queue_batch_fast_test`, `ai_a39_fast_test`, `mob_ai_fast_test`, `formation_astar_fast_test`, `navy_ai_prep_fast_test` | 9 | 造船刷新作用域、跨代失效、重复编号和预算边界、定点 `isqrt` 逐位边界、州邻接临时数组复用、A* 开放集与回退、补给双生 A* 与 `UpdateAI` 作用域缓存、陆海编制寻路与海军 AI 准备、`0x1535440` 6 B 写回/`0x1533ae0` 解引用键/`0x15422b0` 点积与 `UiDotCache`/`AiDotCache`、动员市场估值与零堆 `BuildMobGoods`（`w0/w1==0xffff`、覆盖懒缓存与 `u28` 分支） |
| 人口与迁移 | `pop_fast_test`, `employment_commit_fast_test`, `pop_set_fast_test`, `pop_rewrite_fast_test`, `pop_aux_fast_test`, `cnpm_fast_test`, `cnpm_pool_test`, `growth_test`, `migration_test`, `migration_commit_test`, `population_test`, `pop_test`, `cultural_communities_test` | 13 | 人口资质与 SSE2 就业提交、IG/运动 `O(1)` 尾交换影子表、人口重写定点舍入/诡异 IG 分支/无符号排序/`PrologueGuard` 排除表、人口辅助负小数 floor/稳定降序/3 步回退与 `kNoopAlloc`、文化社区辅助、CNPM 按需扩容、批内窃取、迟到助手与确定性归并、迁移查找与提交缓存、离线人口模型核验 |
| 经济与市场 | `state_trades_fast_test`, `state_trades_soa_test`, `employment_candidates_test`, `employment_soa_fast_test`, `market_delta_fast_test`, `goods_price_fast_test`, `queue_eval_fast_test`, `invest_priority_fast_test`, `invest_eval_fast_test`, `eval_goods_test`, `invest_stage2_fast_test`, `building_eval_fast_test`, `post_cmd_refresh_fast_test`, `auto_place_test` | 14 | 投资商品表准入、容量、所有权和无订单回退、建筑估价原子引用计数合并与归零释放、投资剪枝/商品估价/二阶段脏集合、自动放置、命令后刷新（`0xde04c0` `dl==0` / `0x99cfc0` 间接查表 / `mode=1`/`mode=3`）、贸易按代失效 TLS 缓存/`0xda4650` P1 原地快照恢复与 6-qword SoA 脏追踪、就业候选分桶与 SoA、市场定点数溢出与裁剪、`goods_price_fast` 映射操作、Robin-Hood 多投资方键隔离与 `QevDiagSnapshot` 契约、Wave 3 `0x166b2d0` 准入/重入/PRNG 分离与影子并行核对 |
| 内存与存档 | `task_pool_test`, `save_capacity_test`, `oos_checksum_fast_test`, `low_mem_gfx_test`, `tex_share_test`, `tex_upload_pace_test`, `shader_reflect_mini_test`, `font_map_ro_test`, `vfs_neg_cache_test`, `gui_anim_pool_test`, `mi_worker_collect_test`, `debug_mesh_skip_test`, `token_lookup_fast_test`, `gfx_driver_opt_test`, `particle_pages_test`, `stream_save_test` | 16 | 粒子只读页、跨线程销毁、纹理配置还原、上传限流与 Trim 触发条件、SHA-256 纹理去重、反射精简 COM 查表与计数、字体内核拒写映射与冲突回退、VFS 否定缓存、GUI 动画固定基址池、工作线程滞留回收、调试网格跳过、Token 无锁侧表与 DX11 驱动选项、存档流回读、任务对象池并发安全、存档缓冲预留策略、Fletcher-16 `0xffff` 分块折叠与无锁 token 读取 |
| 会话重置 | `session_reset_test` | 1 | 入口签名拒绝、部分失败回滚、跨线程换代和异常展开 |
| 进房与编队 | `combat_join_test`, `region_order_test` | 2 | 战斗单位修正的定点计算、区域成员与排序 |
| 房主重建（仅 Release） | `join_rebuild_test` | +1 | 房主重建的签名校验、部分失败回滚与异常清理 |
| 探针与热加入（仅 `-TaskTiming`） | `predictions_test`, `schedule_trace_test`, `dependency_join_test`, `join_deflate_test`, `mp_unlock_test`, `updateai_commit_probe_test`, `formation_trace_test`, `weekly_trace_test`, `valuation_test`, `wave3_test` | +10 | 解锁条件、调度追踪、双组任务汇合、提交边界与失效样本、预测统计、压缩作用域、传输配置和军编采样。评分去重由 `queue_eval_fast_test` 覆盖 |
| Python 离线单测 | `tests/test_v3.py` (28) + `tests/test_extract_pops.py` (2) | 30 | 版本校验、CSV 32–92 列向后兼容、轮转日志归档与摘要校验、退出码、海战令牌归一化比较、Mod 摘要校验、人口提取校验 |
| 联机脚本 | `tests/test_mp.py`, `tests/test_formation_compare.py` | 77 | 实验配置与双端证据一致性、编队缓存与并行数据库采样覆盖、区域成员和次序、启动参数、激活证据、共同窗口、慢命令去重、365 日制和旧采样时钟校验 |
| 基准脚本 | `tests/test_benchmark_*.py`, `tests/test_compare_custom.py`, `tests/test_pop_delta.py`, `tests/test_tick_timer.py` | 77 | 基准环境准备、存档处理、结果比较、人口差异与计时 |
