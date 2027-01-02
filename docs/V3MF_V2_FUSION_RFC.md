# V3ModFramework v2 — 通用原生 MOD 框架与性能优化一体化（RFC）

[草稿 #33](https://github.com/NoFires/victoria3-performance-improvement/pull/33) 维护开发清单和合并进度。**第 1 至 5 节为本期目标，第 6 节为下一期更名计划**。已有功能以 [架构说明](ARCHITECTURE.md) 和 [插件开发指南](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md) 为准。

| 交付时间 | 安装根目录 | 本期与下一期的分工 |
|---|---|---|
| 本期 #33 | `binaries\V3Performance\` | 完成单一宿主、五个内置插件和历史目录清理，验证跨目录升级能力。 |
| [下一期](#6-下一期仅更改安装根目录名) | `binaries\V3ModFramework\` | 正式切换根目录及路径引用。沿用本期的内部布局、公共插件接口、配置格式、插件身份与分发方式。 |

开发基线为 `7f91d57`，已保留 il0-0li 在 [#32](https://github.com/NoFires/victoria3-performance-improvement/pull/32) 的八笔原始提交。[#34](https://github.com/NoFires/victoria3-performance-improvement/pull/34) 的授权、对象访问与插件开发工具 已纳入分支。原有行号和扫描计数基于 `main` 的 `1b66b9f`，查找实现时优先按函数名定位。

### 当前实现与验收缺口

| 范围 | 已有离线证据 | 仍需完成 |
|---|---|---|
| 启动和公共插件接口 | API v2 保留 v1 前 352 字节，宿主接受引导提供的 EXE 身份或自行缓存。早期插件可先申请内容包，在 `main_ready` 注册界面。管理器和实际子进程加载顺序已核对。`v3mf_manager.py` 的 `new-mod --profile heavy` 已支持 `gfx` 模板、`min_api_version=2`/`early_init`、资源脚本与 CTest。 | 实机验证资源枚举窗口、超时回退、早期耗时与完整多编译器矩阵（含 MSYS2 UCRT64 / CI `win64`）。 |
| 会话与服务 | [公开服务表](../src/framework/sdk/v3mf_services.h)及新增 `v3mf.{vfs,gui_vars,gfx,map_overlay,task,memory}.v1` 头文件与离线单测正在分波接入，故障服务对并发新查询立即不可见。 | 完成宿主总集成接线，并实机验证停用内置优化后的全链路可用性。 |
| 菜单与示例 | 第三方原生候选触发菜单，禁用、隔离和初始化失败仍可查看原因；五内置插件仅放行空权限或单一 `"config"`（无第三方时仍隐藏菜单）。[独立调度示例](../src/framework/examples/11_dispatch_cpp/README.md)已补齐重打包保护与 MSVC CMake/CTest 离线验证。 | 图形调试覆盖层示例全量集成，以及真实鼠标、缩放、UI MOD 共存与地图线路实机验收。 |
| 安装升级 | 新装内置版使用 `V3Performance`，旧数据根存在时保留原路径。已实现五阶段事务迁移引擎 [v3_migrate.py](../scripts/v3_migrate.py)、管理器按需延迟调用 `migrate` 子命令、更新器跨根预演与 Steam 启动项回滚，以及跨文件 20 项清单 / 14 项保留名一致性单测与 Py3.13 `check_docs.py` 兼容。 | Wave 3 `deploy.ps1`/`version_chain.hpp` 总集成，以及真实环境下的跨目录切换、中断恢复与 Steam 实机启动。 |
| 内置性能插件 | [五个插件](V3MF_OFFICIAL_PLUGINS.md)已接入公共插件接口，共享运行库执行高频代码和统一批处理。 | 两套 MinHook 统一回滚总集成、MSYS2 UCRT64 双构建与逐插件实机回退、性能和双端联机对照。 |

## 1. 交付边界

| 组件 | 职责 | 验收边界 |
|---|---|---|
| 引导与宿主 | `version.dll` 只承担必要的转发、启动屏障和引导。框架处理身份校验、插件发现、依赖、权限、主线程队列、服务、Hook 和故障回滚。 | 保留现有安装方式、Play 和 Steam 启动体验。引导层不执行具体优化。 |
| 内置性能插件 | V3Performance 与框架永久一体分发，默认启用现有正式优化。允许按子系统保留独立 DLL。 | **全部使用公共插件接口和标准插件入口**。内置插件与第三方插件遵循相同的版本、权限和回滚规则。禁止内置插件专用接口和绕过宿主的并行初始化路径。 |
| 第三方原生插件 | 支持全局安装及随播放集加载的原生组件，独立安装、升级、启停和卸载。 | 第三方插件全部停用时，内置优化仍可用。框架只管理 V3MF 原生组件，普通工坊 MOD 的内容和播放集由游戏官方机制管理。 |

开发分支由 `V3ModFramework.dll` 唯一负责插件发现和激活。移除 `V3Performance.dll` 独立入口后，`V3TaskQueue.dll` 保留游戏身份校验、共享执行、会话服务与采样循环。各插件通过公开服务提供策略和功能。V3Performance 保留为内置性能插件的统称，本期也沿用它作为安装目录名。两个版本都不设 `plugins/V3Performance/` 总目录。

保持原版玩法规则、AI 决策、随机数顺序、存档兼容性和画面质量。高频路径避免新增锁、堆分配和重复服务查询。公共接口缺失时先补齐公共插件接口、文档与测试，再迁移调用方。第 4 节的全部模块和第 5 节的联合验收完成后，#33 才可进入主线审查。

## 2. 宿主、API 与工具链

### 2.1 两阶段启动与线程归属

[引导入口](../src/bootstrap/version.cpp) 使用 `GetCommandLineW` IAT 和 `Local\V3PerfTasksReady_<pid>` 放行主线程，等待上限为 5000 ms。[内置引擎](../src/performance/engine.cpp) 校验 EXE 后发布启动参数，等待宿主完成早期插件加载，再按插件提交的策略调用 `V3StartTasks` 并放行。若超出等待上限，游戏可先行继续，不能保证资源枚举前已完成注册。直接从工作线程调用旧的 `v3mf_host_init_sync()` 会错误绑定主线程，不能用来实现早期加载。

1. **早期阶段**。在 `signal_tasks_ready_event()` 之前加载宿主、传递 EXE 身份、准备公共服务并调用 `v3mf_host_init_early_sync()`。此时 `g_main_thread_id = 0`，`is_early_init_phase() == 1`。完成静态发现、授权和依赖排序，只加载声明 `V3MF_FLAG_EARLY_INIT` 且必需前置已就绪的插件。官方早期优化与 Pre-VFS 注册遵循同一规则。单插件早期初始化以低于 50 ms 为目标，不创建 D3D11 设备或窗口，不派发 `plugins_loaded`。
2. **主线程阶段**。首次主线程 `hooked_peek_message_w` 原子绑定线程 ID，结束早期阶段，加载其余插件。GUI、配置和脚本注册完成后只派发一次 `plugins_loaded`。按 [启动事件](../src/framework/src/startup.c) 的窗口检查依次处理 `vfs_ready`、`content_ready` 和 `first_frame`，再分发主线程任务。错过窗口时跳过挂载并报告结果。首次轮询不代表 GUI 已就绪。

两阶段共享发现结果、必需依赖状态和入口登记表。缺少必需前置时不得映射，已失败的插件不得在第二阶段重试。覆盖超时、重入、重复加载、缺失早期导出和旧独立代理路径。所有退出路径都应释放启动等待。旧宿主沿用兼容入口，缺少早期屏障时不得承诺 Pre-VFS 可用。

状态切换与保存事件按 `operation_id` 配对、按 `sequence` 排序。验证新开、读档、同进程换档、手动与自动保存、取消、返回菜单和退出。保存函数返回仅表示调用结束。每次换档清理旧会话的缓存、引用和待处理通知。

### 2.2 `V3MF_API v2` 内核修复与加固

| 项目 | 位置（`1b66b9f`） | 需求与契约 |
|---|---|---|
| 修复 `capabilities` 数组解析 Bug | `src/framework/src/host_core.c:791-792` | `parse_plugin_json` 在旧基线仅在 `*p == '"'` 时解析 `"capabilities"`，会静默丢弃 `["hook", "gfx"]` 等 JSON 数组写法（对比 `"dependencies"` 已支持数组与字符串）。须同时支持数组与逗号分隔字符串，并解析 `"gfx"` → `V3MF_CAP_GFX`。 |
| API v2 向后兼容扩展 | [v3mf.h](../src/framework/include/v3mf.h)、`v3mf.hpp` | 已实现 `V3MF_API_VERSION = 2u`，兼容 `min_api_version: 1`。保留 v1 到 `unsubscribe_hook` 为止的全部字段及偏移，依次追加 `exe_sha256()`、`exe_size()`、`is_early_init_phase()`、`get_service_from()`，调用前用 `V3MF_HAS` 检查。新增 `V3MF_FLAG_EARLY_INIT (1u << 2)` 和 `V3MF_MODE_BUNDLED_HOST = 5u`。 |
| 图形权限 | [host_core.c](../src/framework/src/host_core.c) | 第 4–7 位已分配给 `CONTENT`、`GUI`、`DATA`、`CONFIG`。已为 `V3MF_CAP_GFX` 分配 `1u << 8`，仅显式声明时授权。空声明、`all`、`*` 和单独的 `content` 均不得授予图形权限。 |
| 软依赖排序 | `host_core.c`、`v3mf_manager.py` | 两端统一解析 `optional_dependencies`。优先满足必需依赖，软依赖仅影响排序。缺失、失败或形成软环时不得阻断可独立加载的插件。 |
| 安全钩子槽位与补丁日志扩容 | [safe_hook.c](../src/framework/src/safe_hook.c)、[hook_registry.c](../src/framework/src/hook_registry.c) | Safe 与 Raw 共用槽池，目标从 128 扩至 512，补丁日志从 256 扩至 512。共享表当前上限 1024，还需计入任务入口和撤销失败保留项。扩容时同步核对两端协议和满表回退，禁用时保留 trampoline。 |
| 故障回滚事件顺序修复 | `src/framework/src/host_core.c:990` | 插件故障隔离时，须先针对该插件注册的每个服务发出 `V3MF_EVENT_SERVICE_REMOVED`（以及 `V3MF_EVENT_PLUGIN_FAULTED`），**再**清空服务槽位，避免消费者持有悬垂指针。 |
| 日志缓冲与大小轮转 | `src/framework/src/host_core.c:324,2397` | 将无轮转的 `CREATE_ALWAYS` 无缓冲 `v3mf.log` 改为缓冲写入 + `4 MiB` 大小轮转（`v3mf.prev.log`）；warn/error/init/exit 路径立即刷盘。 |
| 宿主侧加载模式与 EXE 哈希兜底 | `src/framework/src/host_core.c:152,2359`、`pe_inspect.c` | 区分内置宿主模式 `V3MF_MODE_BUNDLED_HOST`（不再误报 `V3MF_MODE_REMOTE_INJECTED`）；若未收到 `v3mf_set_exe_identity`，按需复用 `pe_inspect.c` 纯标量 FIPS 180-4 实现流式计算并缓存 EXE SHA-256（零新增系统 DLL 依赖）。 |

清单解析、依赖排序和诊断在宿主、构建工具与管理器间保持一致。映射前检查游戏版本、API、插件版本、文件身份、授权与必需前置的实际结果。记录失败原因和直接阻塞者。撤销服务时先禁止新查询，锁外通知消费者，待在途使用结束后回收。隔离插件回调异常，避免异常传播到游戏。

**宿主引导接口草案**（仅供引导与宿主内部协作，插件统一通过公共插件接口调用）

```c
V3MF_EXPORT int v3mf_set_exe_identity(uint64_t file_size, const char *sha256_hex64);
V3MF_EXPORT int v3mf_register_host_service(const char *service_name, const void *service_table);
V3MF_EXPORT int v3mf_post_host_event_main(const char *event_name, const void *payload, size_t payload_size);
V3MF_EXPORT int v3mf_host_init_early_sync(void);
```

- 宿主可在主线程绑定前登记公共服务。内置插件与第三方插件都通过 `V3MF_API` 的 `register_service`、`get_service` 和 `unregister_service` 发布、查询和撤销服务。
- `v3mf_post_host_event_main` 将有界载荷复制到队列，禁止在析构、`noexcept` 或工作线程路径同步回调插件。验证队列满、重入、跨会话失效和退出处理。
- 内置事件名新增：`V3MF_EVENT_SESSION_RESET "v3mf.session_reset"` 与 `V3MF_EVENT_SERVICE_REMOVED "v3mf.service_removed"`。

### 2.3 公开服务 ABI 与会话重置

在 `sdk/v3mf_services.h` 声明版本化服务表，包含 `struct_size` 和 `abi_version = 1u`。使用 C11 POD，明确线程、数据所有权、失效条件和降级路径。禁止跨 DLL 传递 STL 对象、抛异常或释放另一模块分配的堆内存。服务查询在注册或状态变化时进行，失效时清理缓存指针。

- `v3perf.session.v1`：`session_gen`、`mp_role`（`[base + 0x5c9d578]`）、`mp_flag_alt`（读取 `[base + 0x5c9d6d0]` 的完整 32 位值，非零返回 1）、`is_singleplayer`（双校验 `0x5c9d578 == 0 && 0x5c9d6d0 == 0`，未绑定基址返回 `0` fail-closed）。
- `v3perf.gui.v1`：`src/performance/gui/gui_update_fast.{hpp,cpp}` 新增原子计数器 `g_external_gui_epoch` 纳入 `GuiUpdateCache::matches()` 比对，暴露 `mark_gui_dirty()` 与 `gui_dirty_epoch()`，不改动引擎内部 `dirty_150` 位，未调用时零静置开销。
- `v3perf.game.v1`：聚合上述会话/联机/GUI 脏标记接口，并暴露 `src/performance/memory/vfs_neg_cache.{hpp,cpp}` 的线程安全 `invalidate_vfs_neg_cache()`（供未来松散文件或 VFS 插件调用）。

[会话重置](../src/performance/scheduling/session_reset.cpp) 在本模块同步完成必要清理，以会话代号阻止旧数据继续生效。跨插件通知使用公开事件 `v3mf.session_reset` 和 `V3SessionResetEventV1` 副本，由宿主在主线程分发。不得要求插件链接私有桥接导出，或依靠下一帧回调保证当前 tick 的正确性。

### 2.4 公共插件接口、PE 检查与打包

- **双编译档位（Lite + Heavy）**：
  - **Lite 档位**：保留 `src/framework/tools/v3mf_build.py` + `--bootstrap-zig`（C11 / `-fno-exceptions -fno-rtti` C++20）用于轻量插件构建。
  - **Heavy 档位**：新增 `src/framework/cmake/V3mfSdkConfig.cmake`（header-only `INTERFACE` 目标 `V3MF::SDK`），配合 MSYS2 GCC/MSVC + `windres` + ImGui/D3D11 模板支撑复杂插件。
- **`v3mf_build.py` 能力门控 PE 校验**：
  - 分层白名单：`FORBIDDEN_RUNTIME_DLLS`（永远无条件封禁 `libgcc`/`libstdc++`/`libwinpthread`/`vcruntime140`/`msvcp140` 等 动态运行库）、`BASE_ALLOWED_SYSTEM_DLLS`（宿主始终仅限基础白名单）、`CAPABILITY_SYSTEM_DLLS`（新增 `"gfx": {"d3d11.dll", "dxgi.dll", "d3dcompiler_47.dll", "dwmapi.dll"}`，仅当 `plugin.json` 与静态 manifest 同时声明 `gfx` 时放行）。
  - 新增 `--check-plugin <dir>` 子命令：统一验证任意编译器产出的 PE32+ x64、导出入口、`plugin.json` schema、`dll_sha256` 一致性与能力门控导入匹配。
- **`v3mf_manager.py` 诊断、迁移与脚手架**：
  - `doctor D004` 复用能力门控导入校验、JSON 数组 `capabilities`、`min_api_version <= 2` 与 `V3MF_FLAG_EARLY_INIT`；校验通过的五个官方内置插件仅放行 `[]` 或 `["config"]`。
  - `doctor D002`/`D003` 覆盖 5 类老用户遗留代理与抢占风险（`binaries\v3mod_framework.dll` 抢占内置 `V3Performance\V3ModFramework.dll`、`V3Performance\chain_dll.txt` 自定义 `-ChainName`、`V3ModFramework\chain_dll.txt`、`version_orig.dll`、`.chain-install` / `plugins\V3PerformanceLoader.dll` 与 `V3ModFramework\plugins\` 旧重名残留），并额外提示双根并存及迁移后须重新审核 `trust\` 授权；检测到内置宿主时无论 `mode` 为何一律禁止写入第二宿主 `v3mod_framework.dll`，链式保留名全仓统一为 14 项（含 `v3mod_framework.dll` 与五个内置插件 DLL）。
  - `new-mod` 支持 `--profile lite|heavy`、`--template gfx`（D3D11/ImGui 宿主接口 + `native/plugin.rc`）、`--min-api-version 2`、`--early-init` 与 CTest 集成；`migrate` 子命令按需延迟定位仓库 `scripts/v3_migrate.py`（不在顶层导入，保证 `src/framework/` 稀疏检出零断链）。构建、安装、更新和卸载共用二十项发行清单，含五组插件、菜单 GUI 和中英文资源，不得整目录覆盖用户插件。
- **公共插件接口与示例**　开发者按[接入步骤](../src/framework/README.md#从仓库使用公共插件接口)克隆仓库，选择与目标运行包匹配的分支或标签。接口头文件、服务声明、CMake 配置、工程模板、示例和指南随 `src/framework/` 维护，不单独发布开发包或源码压缩包。发行附件仅提供运行包与校验单。用干净检出的源码在仓库外构建插件，检查示例不依赖宿主私有头文件或导出。
  - `build.ps1` 的 `$fwFiles` 已包含 `*.hpp`（`-Include *.c,*.h,*.hpp,*.inc,*.def`）并写入 `framework` stamp；单改 `v3mf.hpp` 触发 Ninja 重建的实编验证须在含 MSYS2 UCRT64 的环境或 CI `win64` 完成。
- 扩展 [公共插件接口兼容测试](../src/framework/tests/test_sdk_compat.c) 和 [管理器测试](../src/framework/tests/test_manager_py.py)，新增 `tests/test_services_abi.c`，覆盖两阶段主线程绑定、`capabilities` 数组与 `gfx` 授权、软排序、512 槽、服务撤销顺序、异步事件及 `doctor` 新检项。

## 3. 公共服务与第三方插件

### 3.1 按需加载

服务按插件声明或首次请求启用，未使用的扩展不得安装额外 Hook、分配渲染资源或持续轮询。扩展现有 `v3mf.content.v1` 和 `v3mf.gui.v1` 时保持目录挂载、动作、布尔值和文本接口兼容。早期与常规挂载共用去重规则。

框架提供基础能力，插件实现优化策略。例如主线程任务接口归框架，CPU 拓扑和线程调度策略归 `v3_scheduler`。GUI 刷新通知归框架，静置缓存归 `v3_rendering`。停用任一优化插件后，验证第三方插件仍可使用独立的公共服务。基础错误记录和故障隔离始终由宿主负责。

| 服务名 | 职责范围 | 关键设计约束 |
|---|---|---|
| `v3mf.vfs.v1` | Pre-VFS 内存虚拟文件挂载、资产覆盖与 `vfs_neg_cache` 联动失效 | 依赖第 2.1 节的启动屏障，只对显式声明 `V3MF_FLAG_EARLY_INIT` 的插件开放早期注册。 |
| `v3mf.gfx.v1` | 共享 DXGI `Present`/`Present1`/`ResizeBuffers`、设备丢失/重建恢复、热键路由与 C-ABI ImGui 调试诊断 UI 宿主 | 统一接管多插件 UI 共存，消除各插件独立抢占 SwapChain vtable 与设备恢复竞态；完整支持插件保留原版面板与 ImGui 调试 UI。 |
| `v3mf.gui_vars.v1` | 原生 GUI 变量桥接、脏标记（对接 `v3perf.gui.v1`）与面板数据绑定 | 静态节流期间零轮询开销；写操作触发 `mark_gui_dirty()` 即刻失效静置缓存。 |
| `v3mf.map_overlay.v1` | 共享 `8,192` `CArrow` 渲染槽池、路径与箭头批次绘制抽象 | 将高频箭头渲染与 `RetiredArrowSlots` 生命周期收口到单一渲染服务，避免多地图插件互踩槽位。 |
| 任务与内存 | 主线程任务、可复用的并行任务与内存统计 | 明确任务完成、取消和内存释放责任，保留原有提交和随机数顺序。 |
| 数据与脚本 | 玩家、日期、国家、市场、州、商品，原生 Trigger、Effect 及脚本调用 | 复用现有数据副本、回调隔离和单机限制。对权限、线程、阶段、签名不符分别验证回退。 |
| 配置与诊断 | 配置项、设置页、变更通知、运行统计、Hook 查询、故障报告 | 管理器和游戏共用配置，区分草稿、已保存值和生效值。日志与导出报告脱敏。 |

### 3.2 模组设置的显示条件

[配置服务](../src/framework/src/config.c) 在静态发现原生候选后决定是否注册菜单。内置宿主按发行清单排除五个内置插件，只有第三方原生候选触发入口。判断依据是**安装清单**，不能只统计加载成功的 DLL。不要为了显示菜单执行未经授权或已禁用的插件。

| 启动时的安装情况 | 主菜单与战局 Esc 菜单 | 验证要点 |
|---|---|---|
| 只有框架和内置性能插件，或另有普通工坊 MOD | 隐藏 | 不挂载 `v3mf.settings`，不注册菜单专用 GUI、轮询或额外图形 Hook。 |
| 已安装任一第三方原生插件 | 显示 | 无需手动修改 INI。提供内置性能设置、插件列表、依赖状态和插件注册的设置页。 |
| 第三方原生插件全部禁用 | 仍显示 | 可重新启用，重启后生效。禁用插件不得映射。 |
| 有已识别的第三方原生插件加载失败 | 仍显示 | 展示失败原因与阻塞者，不调用失败插件的设置回调。 |
| 最后一个第三方原生插件已卸载 | 下次启动隐藏 | 旧快照、配置和缓存不得误触发菜单。 |

仅识别普通 MOD 中按发现规则登记的 V3MF 原生组件，不接管官方 MOD 或播放集开关。菜单与管理器共用 `[plugins]`。验证自定义页面、即时和重启生效、保存、取消、重置、外部编辑冲突、多语言与不同缩放。允许因 GUI 冲突独立关闭菜单，保留配置 API 和其余插件。菜单本身不依赖 ImGui、DXGI 或地图箭头服务。

### 3.3 大型原生插件接入与示例验收

框架交付公共插件接口、开发文档和可独立运行的 Heavy 示例。使用合成数据与示例资源验证下表，第三方项目自行安排接入。两期均不要求特定 MOD 的源码、存档、经济规则或联测结果。

| 插件作者要完成的操作 | 框架提供的能力与验收方法 |
|---|---|
| 安装与启动 | 克隆仓库并在独立目录用公共插件接口构建示例，提供 `plugin.json`、依赖和能力声明。仅通过标准入口和版本化服务初始化，不链接框架私有头文件或内置优化 DLL。验证缺失服务、版本不符和禁用后重启。 |
| 挂载可编辑资源 | 通过 `plugin_dir_utf8()` 定位插件根目录，支持启动早期申请、去重、挂载结果查询和 VFS 缓存失效。用默认资源与用户覆盖测试重打包，保留用户修改。错过窗口时报告原因，不改写游戏文件。 |
| 显示原生面板与设置 | 沿用 [面板示例](../src/framework/examples/08_panels_c/) 和 [配置示例](../src/framework/examples/09_settings_c/)，展示动态文本、按钮、刷新通知和设置保存。明确回调线程与可用阶段，避免在 GUI 回调中直接读取游戏数据。 |
| 显示调试界面与地图线路 | 通过公共服务注册 ImGui 绘制和输入、提交模拟线路、更新并释放箭头。验证多个插件共存、设备重建、槽位耗尽、停用清理以及未订阅时无额外挂钩。 |
| 处理会话与故障 | 用示例数据演示主线程任务、只读快照和会话代号。换档或服务撤销后丢弃过期结果，释放图形资源与订阅。单个插件失败不得撤销其他插件的 Hook。 |

在仓库中提供最小接入步骤、服务版本、调用时序、错误返回与降级示例。分别在内置优化开启和关闭时验证公共能力。插件自身的玩法、数据格式、旧目录迁移和业务验收由插件项目负责。

## 4. 内置插件与安装迁移

### 4.1 全部性能模块使用公共插件接口

每个子系统在插件清单声明身份、能力、依赖和初始化阶段，通过标准入口 `v3mf_plugin_load` 初始化。逐项核对原有特性位、启用条件、失败回退、联机限制、统计和测试。迁移前后用相同输入对照，验证通过后移除重复执行的旧路径。原本关闭的实验功能保持关闭。

本期按以下五个插件组织。默认开启仅指现有正式配置，诊断与实验功能保持原有启用条件。

| 插件目录 | 默认状态 | 迁移范围与验收重点 |
|---|---|---|
| `v3_scheduler` | 开启 | CPU 拓扑、线程推荐、调度策略和早期生效时序。 |
| `v3_memory` | 开启 | 分配器、回收、低内存策略、文件与资源缓存、存档读写优化及回退。 |
| `v3_simulation` | 开启 | 任务队列、并行与同步、市场、价格、贸易、投资、建筑、人口、就业、迁移、AI、寻路、军事和海军。核对提交顺序、决策与随机数。 |
| `v3_rendering` | 开启 | 地图标记、场景、图形资源、静置缓存、军事界面和 GUI 恢复刷新。 |
| `v3_diagnostics` | 按需 | 详细计时、性能统计和开发诊断。关闭时仍能定位启动、插件加载和崩溃错误。 |

`v3_simulation` 内按任务、经济、人口、AI、军事和联机等子系统划分源码，共享高频状态并保留模块内直接调用。跨插件协作使用公开服务。各插件按自身影响执行会话重置、联机判定和回退。用源码依赖及迁移前后实测复核拆分边界。

**Hook 路径选择**

- 安装前校验入口或调用点的机器码签名。核心挂钩准备失败时回滚整批核心优化。可选插件或服务失败时仅撤销其持有的资源，不影响无关模块。撤销失败时保留入口归属，阻止下一次写入。
- `hook_safe` 每次调用涉及全局 `g_hook_lock` SRWLOCK、856 B 栈帧与 SEH 开销（且 `skip_original=1` 会跳过 `post` 回调），仅适用于低频/启动/UI 共享路径（如 `Present`/`ResizeBuffers`/`DestroyNativeWorld`/`MountData`/`PreEnumerateAssets`）。
- 多线程极高频热路径（如 `AccessScopeEnd`、经济更新批处理、逐箭头渲染）必须使用 `hook_raw`（16 B RX stub、零锁零栈帧），且 `out_orig` 必须直接指向静态持久化指针槽（禁止写局部栈变量后再拷贝）；detour 内自保异常不跨引擎边界抛出。

**迁移时需核对的现有调用点**

1. **双 MinHook 实例与全局批量使能**
   - `src/performance/scheduling/tasks.cpp:373` 独立调用 `MH_Initialize()`、`:705` 调用 `MH_EnableHook(MH_ALL_HOOKS)`，且同文件存在 **24 处** `MH_Uninitialize()`；全 `src/performance/` 共 **177 处 `MH_CreateHook(`（88 个文件）**。
   - #32 已通过 [链接包装](../src/performance/scheduling/task_hooks.cpp) 和 [共享登记表](../src/framework/src/hook_registry.c) 协调两套 MinHook。后续在此基础上统一回滚，保留按模块撤销的边界。用 [双 DLL 用例](../tests/hook_service.cpp) 验证两种加载顺序、并发争用、重叠范围、撤销与只读订阅。
2. **`V3StartTasks` 集中硬编码与入口冲突**
   - `src/performance/scheduling/tasks.cpp:337-728` 串行硬编码全部模块 `prepare()`，包括 `:715` 脱离 MinHook 回滚的 `gfx_driver_opt` IAT hook 与 `:719` `infra_sync_fix`。
   - 需演进为声明式模块注册与统一 `PrologueGuard` 冲突检查；同时明确治理 `V3_PROFILE` 构建下 `0x036AF950` 与外部插件的挂钩冲突（玩家模式不冲突）。
3. **联机判定地址大面积散落**
   - 硬编码双地址 `0x5c9d578` / `0x5c9d6d0` 在 `src/performance/` 中出现 **108 处（65 个文件）**。
   - 应收敛至单一 公开的 `v3perf.game.v1`，并在自动化验证脚本中纳入地址特征核对，减少跨版本升级漏改风险。
4. **环境变量配置分散与日志割裂**
   - `GetEnvironmentVariable*` 在 `src/performance/` 中出现 **80 处（52 个文件）**，缺乏集中式类型化 INI 配置注册与 `config_reload` 监听。
   - `src/performance/engine.cpp`（`:61,73,77,107,118,124,133,146`）与 `tasks.cpp` 共 **9 处（2 个文件）** 独立写入 `v3perf_error.log`，与 `host_core.c:2394` 的 `v3mf.log` 分离，需逐步统一到带轮转的宿主日志通道。
5. **会话与缓存失效**
   - `src/shared/build_id.hpp:22-103` 在 `engine.cpp:102` 独立用 `CryptHashCertificate2` 计算 EXE SHA-256；`engine.cpp:20-24` 仅从 `V3TaskQueue.dll` 导入 5 个导出（`tasks.cpp:337,730,747,776,1291`），无会话/GUI/VFS/联机桥接。
   - `src/performance/scheduling/session_reset.cpp:11-16,37-42` 硬编码直调 6 个内部命名空间（`pop_set_fast`、`supply_astar_fast`、`state_trades_fast`、`gui_cache`、`pace`、`mi_worker_collect`），`gui/gui_update_fast.cpp:113-120` 仅读引擎 `gui_ctx+0x448+0x150`，`memory/vfs_neg_cache.hpp:393-394` 仅暴露 `prepare()`/`summary()`。
   - 第 2.3 节的公开服务提供跨插件能力。核对服务缺失、版本不符、提供方故障以及同进程换档，不允许插件保留旧会话引用。

### 4.2 本期统一目录并清理旧安装

本期沿用 `binaries\V3Performance\`。内置插件与第三方原生插件在 `plugins/` 下平级放置。下图中的第三方插件仅表示可选安装位置。下一期只将图中的根目录 `V3Performance/` 改为 `V3ModFramework/`。

```text
binaries/
├── version.dll
└── V3Performance/
    ├── Play.exe
    ├── V3ModFramework.dll
    ├── V3TaskQueue.dll
    ├── framework.ini
    ├── update_config.txt
    ├── v3mf.log / v3perf_error.log / updater.log  # 本期核心运行日志留数据根目录保兼容
    ├── logs/                                       # 扩展与插件日志保留子目录
    ├── cache/                                      # 扩展与插件可重建缓存保留子目录
    ├── content_packs/
    └── plugins/
        ├── v3_scheduler/
        ├── v3_memory/
        ├── v3_simulation/
        ├── v3_rendering/
        ├── v3_diagnostics/
        └── <第三方插件>/
```

每个新插件目录至少包含 `plugin.json` 和清单指向的 DLL。插件配置、数据与资源按需放在自身目录，用 `plugin_dir_utf8()` 定位。框架公共资源归 `content_packs/`；为维持现有诊断工具、日志解析与自动化测试兼容，核心运行日志（`v3mf.log`、`v3perf_error.log`、`updater.log`）本期继续保留在数据根目录，`logs/` 与 `cache/` 保留为扩展与插件专用子目录（仅放扩展日志与可重新生成的缓存），迁移脚本同时无损迁移数据根目录日志及 `logs/`、`cache/` 子目录。公共插件接口和开发工具随仓库维护，玩家只需运行包。

发行清单记录内置插件 ID、相对路径和受更新器管理的文件及校验值。宿主和管理器据此识别内置插件，不能仅凭目录前缀或插件自行声明判断。更新与卸载只处理归属明确的发行文件，保留第三方插件和用户配置。验证第三方插件使用 `v3_` 前缀时仍触发设置菜单，也不会被更新器覆盖。

| 旧位置（相对 `binaries\`） | 本期处理 |
|---|---|
| `V3ModFramework\` | 迁移配置、插件、内容包、日志和用户文件，完整校验后删除旧目录。 |
| `plugins\` | 仅迁移确认属于本项目的文件。旧插件入口 `V3PerformanceLoader.dll` 需先验证替代启动路径。保留其他文件，目录为空才删除。 |
| 其他第三方目录、游戏原生目录 | 保持原样。独立 MOD 的目录、配置和用户数据不属于本期清理范围。 |

1. 游戏退出后识别旧代理、链式、独立及插件入口，记录文件归属、目标位置和可恢复的备份。新旧目录同名异内容时保留双方，未解决冲突前不清理旧目录。
2. 先复制，再逐项核对完整性、配置生效位置、启动入口和插件去重。迁移失败或发现未迁妥的用户文件时保留原件并回滚，禁止覆盖用户修改。
3. 校验通过后在本期完成表中清理。验证中断后恢复、重复升级、回滚及独立卸载。安装器、自动更新器、管理器和卸载器必须使用一致的路径与文件归属规则。

### 4.3 本期准备跨目录升级

[更新器](../src/launcher/updater.cpp) 当前按固定包名和文件白名单匹配旧目录，[Steam 启动脚本](../src/launcher/steam/setup_steam_launch.ps1) 也引用旧的 `Play.exe` 路径。本期先让更新器识别下一期发行包、目录布局与校验清单，保留文件归属检查。用隔离安装样例验证跨目录升级、启动路径切换及失败回滚。本期正式安装仍使用 `V3Performance\`。

两个时期都有可能出现名为 `V3ModFramework\` 的目录。必须结合安装记录、版本和发行清单识别旧独立宿主、迁移中间状态和下一期正式安装。**第 4.2 节的删除规则仅适用于已确认的历史安装**。归属不明或两边都有用户修改时保留双方，禁止仅凭目录名覆盖或删除。

## 5. 后续实施验证基线

### 5.1 离线验收

在 #33 下按批次验证。禁止在游戏运行时部署。每批记录对应提交、验证范围和未覆盖项。

1. 框架宿主与测试（Zig Clang `--werror` + PE 合规）：
   `python -B -X utf8 src/framework/tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror`
2. 宿主诊断版与正式版双构建 + 全部 Release C++ 单测：
   先 `./build.ps1 -TaskTiming`，再 `./build.ps1`。两次构建共用输出目录，每次结束立即运行 `python -B -m unittest tests.bootstrap`。
3. 引导/链路/部署与回归测试：
   正式版运行 `python -B -m unittest tests.chain`，另运行 `python -B -m unittest`、`./tests/test_deploy.ps1`、`python -B -m tests.regressions`。
4. 文档与链接校验：
   `python -B scripts/check_docs.py`

补测克隆仓库后的独立插件构建、API v1 截断表、新旧插件共存、双 DLL 加载顺序、故障撤销、目录冲突及第 3.2 节的各类安装组合。对照 [贡献指南](CONTRIBUTING.md) 更新玩家安装指南和开发者文档。

### 5.2 联合实机验收

记录固定的游戏版本、存档、种子、播放集、插件版本、实际加载模块、优化开关、线程和渲染配置。分组测量，避免把插件玩法差异计入优化回归。

| 组合 | 用途 |
|---|---|
| 原版游戏 | 建立性能、模拟和错误基线。 |
| 迁移前正式版 V3Performance | 固定迁移前的优化组合和性能基线。 |
| 新框架与内置性能插件 | 验证迁移后相同路径的正确性与整局耗时，复测 [跨模块 Hook 开销](BENCHMARKING.md#跨模块-hook-对照)。 |
| 上一组另装全部禁用的第三方原生插件 | 单独测量发现与菜单开销，确认禁用插件没有执行。 |
| 新框架与第 3.3 节示例，测试时关闭内置优化 | 验证公共插件接口与资源、界面、地图服务可单独使用。 |
| 新框架、内置性能插件与同一示例 | 核对入口归属、服务共存、菜单、换档和异常回退，分离示例与内置优化的开销。 |

- **默认配置**。固定输入，预热后执行标准 120 天五速对照，要求 `same_simulation=true` 且 `added_errors`、`removed_errors` 均为 `{}`。比较迁移前后整局耗时与 CPU 周期，排查显著回退。基准模式应能独立控制第三方插件，避免原有跳过宿主的分支连带关闭内置优化。
- **存档和界面**。同一游戏与 MOD 组合下启停优化双向读档并继续游戏。核对同场景画面、主菜单与 Esc 菜单、中英文、真实鼠标、不同缩放、其他 UI MOD、示例面板与图形覆盖层及切换存档后的刷新。
- **联机**。未经真实双端零 OOS 验证的模拟快路径须在联机时回退原版。核对进入、退出和重连后的状态，单机或离线结果不能代替双端验证。

五个内置插件、公共插件接口示例、菜单、历史目录迁移与清理、跨目录升级预演、兼容性验证和文档均完成后，方可将草稿转为主线审查。正式更名在下一期执行。

## 6. 下一期仅更改安装根目录名

将 `binaries\V3Performance\` 正式更名为 `binaries\V3ModFramework\`。保留第 4.2 节的全部相对路径、插件 ID、公共插件接口、配置格式、默认开关与分发方式。框架继续作为唯一宿主，五个内置插件与第三方插件继续使用同一套公共插件接口。

1. **识别安装**。区分全新安装、本期升级、跳过本期的旧版升级及中断重试。遇到旧独立框架同名目录时先按第 4.3 节判定归属。旧更新器无法直接读取新包时，提供经本期兼容版本升级的路径。
2. **迁移与切换**。备份配置、插件、资源、状态和启动设置。验证新目录后同步切换引导、Play、更新器、安装与卸载脚本、管理器、发行包及文档中的路径。Steam 启动项只替换本项目的启动路径，保留用户参数。路径尚未成功切换时保留旧入口。
3. **验证和清理**。分别从 Play 和已配置的 Steam 入口启动，确认只加载一个宿主、插件无重复、配置与用户资源完整。成功后清理原 `V3Performance\` 目录。失败时恢复原文件与启动设置，保留用户数据。

下一期验收覆盖上述四种安装场景、目标目录同名冲突、更新中断、重复升级、卸载与回滚。复查自动更新、内置优化、第三方插件、模组设置显示条件及第 5 节的性能、模拟、存档与联机兼容性。
