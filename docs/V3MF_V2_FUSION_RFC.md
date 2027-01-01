# V3ModFramework v2 融合演进与宿主架构改进规划（RFC）

> 本文档是 `feat/v3mf-v2-platform` 分支的**设计与 Draft PR 追踪基线**，仅记录框架侧功能需求与性能优化宿主自身的架构改进清单，不代表下文代码改动已合入当前分支。文中行号与静态扫描计数均基于 `main` 基线提交 `1b66b9f`。相关现状见 [ARCHITECTURE.md](ARCHITECTURE.md) 与 [ROADMAP_SPECS.md](ROADMAP_SPECS.md)。

## 1. 战略目标与边界

- **永久一体分发**：`V3Performance` 与 `V3ModFramework` 作为同一宿主体系绑定分发，避免独立代理链式抢占、双份 MinHook 和多套安装回滚逻辑长期割裂。
- **薄内核 + 按需惰性官方服务（V3MF v2）**：内核仅负责插件发现、依赖排序、权限校验、主线程队列、安全挂钩账本、日志与故障隔离；VFS、图形/UI、GUI 变量桥、地图叠加层等高成本能力一律做成**官方惰性标准服务**——无插件订阅时零挂钩、纯性能玩家零图形与热路径开销。
- **旗舰插件与完整 UI 保留**：物流 MOD（`plugins/v3_freight/`）作为首个验证该体系的复杂插件（Heavy 档位），**完整保留其原版物流面板与 ImGui 调试诊断 UI（绝不移除或阉割）**，并将可复用的 Pre-VFS、DXGI/ImGui、地图箭头池等能力沉淀回通用框架服务，供其他 Native DLL 插件复用。
- **开发阶段与红线**：
  - 不改变原版玩法规则、不破坏存档兼容性、不显著降低画面质量；
  - 物流第一版（V1）验收完成前保持第二版冻结：`freight.shadow_valuation.v1`（`#26` 估值只读桥）仅作 V1 验收后的纯只读遥测规划，不作为 V3MF v2 前置依赖，不切交易价、不改写原生评分/排序/RNG。

## 2. Phase 0：宿主内核、桥接服务与 SDK 工具链需求

### 2.1 两阶段安全启动（Pre-VFS 屏障）

**现状问题（基于 `1b66b9f`）**：

1. `src/bootstrap/version.cpp:48-54,427-495,625-635` 已通过 `GetCommandLineW` IAT 屏障与 `Local\V3PerfTasksReady_<pid>`（超时 `5000 ms`，`:445`）在主线程极早期暂停 `victoria3.exe`，早于 `MountData` / `PreEnumerateAssets` 资产枚举。
2. 但 `src/performance/engine.cpp:142-152` 先执行 `signal_tasks_ready_event()`（`:150` 放行主线程），随后才调用 `maybe_load_mod_framework()`（`:152`）。
3. `src/framework/src/host_core.c` 将插件发现与加载延后到首次主线程 `PeekMessageW`；且现行同步入口在 `:2331` 无条件把 `g_main_thread_id` 设为调用线程 ID。若直接从 `V3Run` 工作线程调用旧版 `v3mf_host_init_sync()`，会把工作线程锁死为“主线程”，导致真实主线程的 `on_frame`、`run_on_main`、`reload` 永久失活。

**目标改造**：

- `src/performance/engine.cpp:149-152`：将 `maybe_load_mod_framework()` 提前到 `signal_tasks_ready_event()` 之前，按顺序完成身份透传、宿主服务注册、`v3mf_host_init_early_sync()` 后立即放行主线程；若加载到旧版宿主缺少新导出，则静默降级至现有行为。
- `src/framework/src/host_core.c` 拆分为两阶段初始化：
  - **Phase 1（`v3mf_host_init_early_sync()`，工作线程可安全调用）**：完成目录/日志/MinHook/钩子子系统初始化与插件静态发现，设置 `g_load_mode = V3MF_MODE_BUNDLED_HOST` 与 `is_early_init_phase() == 1`，**严禁写入 `g_main_thread_id`（必须保持 `0`）**，仅加载 manifest 声明 `V3MF_FLAG_EARLY_INIT` 的插件，不派发 `V3MF_EVENT_PLUGINS_LOADED`。
  - **Phase 2（首次主线程 `hooked_peek_message_w`）**：原子绑定 `g_main_thread_id = GetCurrentThreadId()`，置 `is_early_init_phase() == 0`，加载其余常规插件（未经历 Phase 1 的独立宿主保持全量原路径兼容），随后在主线程派发 `V3MF_EVENT_PLUGINS_LOADED` 并开始排空主线程队列与帧回调。
- **插件侧早期约束**：声明 `V3MF_FLAG_EARLY_INIT` 的插件在 `v3mf_plugin_load` 中仅允许执行极轻量 Pre-VFS 挂钩注册（目标 `< 50 ms`），严禁在 `5000 ms` 屏障内创建 D3D11 设备或窗口；重型初始化推迟至 `V3MF_EVENT_PLUGINS_LOADED` 或首个主线程 `on_frame`。
- **独立宿主边界**：standalone `version.dll` 代理模式（`proxy_version.c`）目前无 `GetCommandLineW` pre-`main` 屏障；如需在无 `V3Performance` 场景下保障 Pre-VFS 挂载，须单独补齐同款屏障或在文档中明确依赖关系。

### 2.2 `V3MF_API v2` 内核修复与加固

| 项目 | 位置（`1b66b9f`） | 需求与契约 |
|---|---|---|
| 修复 `capabilities` 数组解析 Bug | `src/framework/src/host_core.c:791-792` | `parse_plugin_json` 目前仅在 `*p == '"'` 时解析 `"capabilities"`，会静默丢弃 `["hook", "gfx"]` 等 JSON 数组写法（对比 `"dependencies"` 已支持数组与字符串）。须同时支持数组与逗号分隔字符串，并解析 `"gfx"` → `V3MF_CAP_GFX`。 |
| API v2 向后兼容扩展 | `src/framework/include/v3mf.h`、`v3mf.hpp` | 升 `V3MF_API_VERSION = 2u`（兼容 `min_api_version: 1`）；新增 `V3MF_FLAG_EARLY_INIT (1u << 2)`、`V3MF_CAP_GFX (1u << 4)`（**严禁**纳入空串默认 `V3MF_CAP_ALL`，遵循最小权限）、`V3MF_MODE_BUNDLED_HOST = 5u`；`V3MF_API` 尾部追加 `exe_sha256()`、`exe_size()`、`is_early_init_phase()`。 |
| 软依赖排序 | `src/framework/src/host_core.c` | 解析 `"optional_dependencies"` JSON 数组，作为 Kahn DAG 软排序边（目标存在时排在其后，缺失不跳过插件）。 |
| 安全钩子槽位与补丁日志扩容 | `src/framework/src/safe_hook.c:18-20` | 将 `V3MF_SAFE_MAX_SLOTS` 与 `V3MF_RAW_MAX_SLOTS` 由 `128` 扩至 `512`，`V3MF_PATCH_MAX_LOGS` 由 `256` 扩至 `512`。维持禁用阶段绝不调用 `MH_RemoveHook`（仅在 `:300` 创建未启用即失败时允许回滚），确保在途线程安全。 |
| 故障回滚事件顺序修复 | `src/framework/src/host_core.c:990` | 插件故障隔离时，须先针对该插件注册的每个服务发出 `V3MF_EVENT_SERVICE_REMOVED`（以及 `V3MF_EVENT_PLUGIN_FAULTED`），**再**清空服务槽位，避免消费者持有悬垂指针。 |
| 日志缓冲与大小轮转 | `src/framework/src/host_core.c:324,2397` | 将无轮转的 `CREATE_ALWAYS` 无缓冲 `v3mf.log` 改为缓冲写入 + `4 MiB` 大小轮转（`v3mf.prev.log`）；warn/error/init/exit 路径立即刷盘。 |
| 宿主侧加载模式与 EXE 哈希兜底 | `src/framework/src/host_core.c:152,2359`、`pe_inspect.c` | 区分内置宿主模式 `V3MF_MODE_BUNDLED_HOST`（不再误报 `V3MF_MODE_REMOTE_INJECTED`）；若未收到 `v3mf_set_exe_identity`，按需复用 `pe_inspect.c` 纯标量 FIPS 180-4 实现流式计算并缓存 EXE SHA-256（零新增系统 DLL 依赖）。 |

**新增 4 个宿主导出签名（均须支持在 Phase 2 `PeekMessageW` 前安全调用）**：

```c
V3MF_EXPORT int v3mf_set_exe_identity(uint64_t file_size, const char *sha256_hex64);
V3MF_EXPORT int v3mf_register_host_service(const char *service_name, const void *service_table);
V3MF_EXPORT int v3mf_post_host_event_main(const char *event_name, const void *payload, size_t payload_size);
V3MF_EXPORT int v3mf_host_init_early_sync(void);
```

- `v3mf_post_host_event_main` **严禁同步触发插件回调**：仅将有界载荷拷入主线程队列，由 `PeekMessageW` 排空时派发，保证在 `noexcept` 与析构路径调用零死锁。
- 内置事件名新增：`V3MF_EVENT_SESSION_RESET "v3mf.session_reset"` 与 `V3MF_EVENT_SERVICE_REMOVED "v3mf.service_removed"`。

### 2.3 宿主只读无锁桥接服务（`sdk/v3mf_services.h`）

> 路径说明：`gui_update_fast.{hpp,cpp}` 实际位于 `src/performance/gui/`，不在 `src/performance/economy/`。

- **`V3TaskQueue.dll` 解耦约束**：不让 `V3TaskQueue.dll` 直接 `#include "v3mf.h"`；由 `src/performance/scheduling/tasks.cpp` 导出纯 POD 查询函数 `V3QueryGameBridge(V3PerfGameBridgeV1 *out)`，再由 `src/performance/engine.cpp` 组装静态持久 C11 服务表经 `v3mf_register_host_service` 注册。
- **三个 Phase 0 服务表（全部带 `struct_size` + `abi_version = 1u`，纯 C11 POD、零 STL、零异常、零跨 DLL 堆释放）**：
  - `v3perf.session.v1`：`session_gen`、`mp_role`（`[base + 0x5c9d578]`）、`mp_flag_alt`（`[base + 0x5c9d6d0]`）、`is_singleplayer`（双校验 `0x5c9d578 == 0 && 0x5c9d6d0 == 0`，未绑定基址返回 `0` fail-closed）。
  - `v3perf.gui.v1`：`src/performance/gui/gui_update_fast.{hpp,cpp}` 新增原子计数器 `g_external_gui_epoch` 纳入 `GuiUpdateCache::matches()` 比对，暴露 `mark_gui_dirty()` 与 `gui_dirty_epoch()`，不改动引擎内部 `dirty_150` 位，未调用时零静置开销。
  - `v3perf.game.v1`：聚合上述会话/联机/GUI 脏标记接口，并暴露 `src/performance/memory/vfs_neg_cache.{hpp,cpp}` 的线程安全 `invalidate_vfs_neg_cache()`（供未来松散文件或 VFS 插件调用）。
- **异步会话重置事件**：`src/performance/scheduling/session_reset.{hpp,cpp}` 暴露无锁原子 `set_listener(void (*fn)(uint64_t gen, uint8_t reason) noexcept)`（保留既有 6 处内部直调）。`reset_all_caches` 运行于 `noexcept` 及析构路径，**严禁同步调 `emit_event`**；监听器仅将 `V3SessionResetEventV1` 交给 `v3mf_post_host_event_main("v3mf.session_reset", ...)` 异步派发。

### 2.4 双档位 SDK、PE 门禁与工具链升级

- **双编译档位（Lite + Heavy）**：
  - **Lite 档位**：保留 `src/framework/tools/v3mf_build.py` + `--bootstrap-zig`（C11 / `-fno-exceptions -fno-rtti` C++20）供轻插件零成本秒编。
  - **Heavy 档位**：不强塞进单命令无异常管线；新增 `src/framework/cmake/V3mfSdkConfig.cmake`（header-only `INTERFACE` 目标 `V3MF::SDK`），配合 MSYS2 GCC/MSVC + `windres` + ImGui/D3D11 模板支撑复杂插件。
- **`v3mf_build.py` 能力门控 PE 校验**：
  - 分层白名单：`FORBIDDEN_RUNTIME_DLLS`（永远无条件封禁 `libgcc`/`libstdc++`/`libwinpthread`/`vcruntime140`/`msvcp140` 等 动态运行库）、`BASE_ALLOWED_SYSTEM_DLLS`（宿主始终仅限基础白名单）、`CAPABILITY_SYSTEM_DLLS`（新增 `"gfx": {"d3d11.dll", "dxgi.dll", "d3dcompiler_47.dll", "dwmapi.dll"}`，仅当 `plugin.json` 与静态 manifest 同时声明 `gfx` 时放行）。
  - 新增 `--check-plugin <dir>` 子命令：统一验证任意编译器产出的 PE32+ x64、导出入口、`plugin.json` schema、`dll_sha256` 一致性与能力门控导入匹配。
- **`v3mf_manager.py` 诊断与脚手架**：
  - `doctor D004` 复用能力门控导入校验、JSON 数组 `capabilities`、`min_api_version <= 2` 与 `V3MF_FLAG_EARLY_INIT`。
  - `doctor D002`/`D003` 覆盖 5 类老用户遗留代理与抢占风险：`binaries\v3mod_framework.dll` 抢占内置 `V3Performance\V3ModFramework.dll`、`V3Performance\chain_dll.txt` 自定义 `-ChainName`、`V3ModFramework\chain_dll.txt`、`version_orig.dll`、`.chain-install` / `plugins\V3PerformanceLoader.dll` 与 `V3ModFramework\plugins\` 旧重名残留。
  - `new-mod` 扩展 `--profile lite|heavy`；后续可增补 `install-plugin` / `uninstall-plugin` / `update-plugin` / `migrate-legacy`（`Play.exe` 与 `updater.cpp` 维持 10 文件严格白名单，绝不覆盖/删除 `V3Performance\plugins\`）。
- **打包与构建时间戳缺口**：
  - `src/framework/tools/make_release.py` 将 `sdk/v3mf_services.h`、`sdk/v3mf_shadow_valuation_v1.h`、`cmake/V3mfSdkConfig.cmake` 纳入 `source-sdk.zip`。
  - `build.ps1:73` 的 `$fwFiles` 当前仅匹配 `*.c,*.h,*.def`，**漏掉 `*.hpp`（及需明确纳入 `sdk/*.h`）**，需补齐以免修改 `v3mf.hpp` 时 Ninja 跳过框架重建。
- **单测补齐建议**：在既有 4 个 C 单测与 `test_manager_py.py` 上新增 `tests/test_services_abi.c`，覆盖两阶段启动不锁死 `g_main_thread_id`、`capabilities` 数组与 `gfx` 授权/越权拒绝、`optional_dependencies` 软排序、512 槽、`service_removed` 顺序、异步事件队列及 `doctor` 新检项。

## 3. Phase 2：官方惰性标准服务规划

以下服务在**零订阅时保持零挂钩与零帧开销**，按插件声明或首次请求惰性激活：

| 服务名 | 职责范围 | 关键设计约束 |
|---|---|---|
| `v3mf.vfs.v1` | Pre-VFS 内存虚拟文件挂载、资产覆盖与 `vfs_neg_cache` 联动失效 | 依赖 Phase 0 两阶段启动；只对显式声明 `V3MF_FLAG_EARLY_INIT` 的插件开放早期注册。 |
| `v3mf.gfx.v1` | 共享 DXGI `Present`/`Present1`/`ResizeBuffers`、设备丢失/重建恢复、热键路由与 C-ABI ImGui 调试诊断 UI 宿主 | 统一接管多插件 UI 共存，消除各插件独立抢占 SwapChain vtable 与设备恢复竞态；完整支持插件保留原版面板与 ImGui 调试 UI。 |
| `v3mf.gui_vars.v1` | 原生 GUI 变量桥接、脏标记（对接 `v3perf.gui.v1`）与面板数据绑定 | 静态节流期间零轮询开销；写操作触发 `mark_gui_dirty()` 即刻失效静置缓存。 |
| `v3mf.map_overlay.v1` | 共享 `8,192` `CArrow` 渲染槽池、路径与箭头批次绘制抽象 | 将高频箭头渲染与 `RetiredArrowSlots` 生命周期收口到单一渲染服务，避免多地图插件互踩槽位。 |
| `freight.shadow_valuation.v1`（**V1 验收后**） | `#26` 投资估值只读无锁 C-ABI 桥接（`sdk/v3mf_shadow_valuation_v1.h`） | **无锁固定槽池契约**：仅暴露 `acquire_latest(expected_session_gen)` 与 `release(handle)`（删除跨 DLL `lookup` 函数指针，改用纯 `static inline` 二分查找 `v3_shadow_val_lookup_inline`）；槽位永不 `delete`、`noexcept`/零锁/零堆分配/不调 owner-attributed API；携带 `session_gen`、`native_world_ptr`、`game_hour`、`V3_SHADOW_FLAG_READ_ONLY` 恒置 `1`；收到 `plugin_faulted` 立即清零消费者指针；联机禁读；并补特征校验脚本对 `0x5c9d578` 的校验。 |

**Hook 分流硬约束（供迁移与新插件遵守）**：

- `hook_safe` 每次调用涉及全局 `g_hook_lock` SRWLOCK、856 B 栈帧与 SEH 开销（且 `skip_original=1` 会跳过 `post` 回调），仅适用于低频/启动/UI 共享路径（如 `Present`/`ResizeBuffers`/`DestroyNativeWorld`/`MountData`/`PreEnumerateAssets`）。
- 多线程极高频热路径（如 `AccessScopeEnd`、经济更新批处理、逐箭头渲染）必须使用 `hook_raw`（16 B RX stub、零锁零栈帧），且 `out_orig` 必须直接指向静态持久化指针槽（禁止写局部栈变量后再拷贝）；detour 内自保异常不跨引擎边界抛出。

## 4. 性能优化模块自身面向未来迁入 Mod 框架的架构改进清单

以下耦合点均在 `src/performance/` 中经 `1b66b9f` 源码核实，建议按模块渐进解耦并最终纳入统一宿主框架治理：

1. **双 MinHook 实例与全局批量使能（最高优先级）**
   - `src/performance/scheduling/tasks.cpp:373` 独立调用 `MH_Initialize()`、`:705` 调用 `MH_EnableHook(MH_ALL_HOOKS)`，且同文件存在 **24 处** `MH_Uninitialize()`；全 `src/performance/` 共 **177 处 `MH_CreateHook(`（88 个文件）**。
   - 无法与 `V3ModFramework.dll`（`host_core.c:2406`）共享钩子账本与冲突检测；需逐步收编为统一安全钩子服务与单实例回滚表。
2. **`V3StartTasks` 集中硬编码与撞址治理**
   - `src/performance/scheduling/tasks.cpp:337-728` 串行硬编码全部模块 `prepare()`，包括 `:715` 脱离 MinHook 回滚的 `gfx_driver_opt` IAT hook 与 `:719` `infra_sync_fix`。
   - 需演进为声明式模块注册与统一 `PrologueGuard` 撞址表；同时明确治理 `V3_PROFILE` 构建下 `0x036AF950` 与外部插件的挂钩冲突（玩家模式不冲突）。
3. **联机判定地址大面积散落**
   - 硬编码双地址 `0x5c9d578` / `0x5c9d6d0` 在 `src/performance/` 中出现 **108 处（65 个文件）**。
   - 应收敛至单一 `v3perf.game.v1` / 内部联机查询助手，并在自动化验证脚本中纳入地址特征核对，减少跨版本升级漏改风险。
4. **环境变量配置分散与日志割裂**
   - `GetEnvironmentVariable*` 在 `src/performance/` 中出现 **80 处（52 个文件）**，缺乏集中式类型化 INI 配置注册与 `config_reload` 监听。
   - `src/performance/engine.cpp`（`:61,73,77,107,118,124,133,146`）与 `tasks.cpp` 共 **9 处（2 个文件）** 独立写入 `v3perf_error.log`，与 `host_core.c:2394` 的 `v3mf.log` 分离，需逐步统一到带轮转的宿主日志通道。
5. **内部服务边界过窄与 `#26` 估值服务化**
   - `src/shared/build_id.hpp:22-103` 在 `engine.cpp:102` 独立用 `CryptHashCertificate2` 计算 EXE SHA-256；`engine.cpp:20-24` 仅从 `V3TaskQueue.dll` 导入 5 个导出（`tasks.cpp:337,730,747,776,1291`），无会话/GUI/VFS/联机桥接。
   - `src/performance/scheduling/session_reset.cpp:11-16,37-42` 硬编码直调 6 个内部命名空间（`pop_set_fast`、`supply_astar_fast`、`state_trades_fast`、`gui_cache`、`pace`、`mi_worker_collect`），`gui/gui_update_fast.cpp:113-120` 仅读引擎 `gui_ctx+0x448+0x150`，`memory/vfs_neg_cache.hpp:393-394` 仅暴露 `prepare()`/`summary()`。
   - `eval_goods`、`invest_eval_fast` 与估值诊断仍封装在 `V3TaskQueue.dll` 内部，待物流第一版验收后再以只读 C-ABI 契约对外协同。

## 5. 后续实施验证基线

未来分 PR 落地上述需求时，每批改动须通过以下仓内验证门禁（禁止在游戏运行时部署）：

1. 框架宿主与测试（Zig Clang `--werror` + PE 合规）：
   `python -B -X utf8 src/framework/tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror`
2. 宿主诊断版与正式版双构建 + 全部 Release C++ 单测：
   `./build.ps1 -TaskTiming` 与 `./build.ps1`
3. 引导/链路/部署与回归测试：
   `python -B -m unittest tests.bootstrap`、`python -B -m unittest`、`./tests/test_deploy.ps1`、`python -B -m tests.regressions`
4. 文档与链接校验：
   `python -B scripts/check_docs.py`
