# 五个内置性能插件迁移清单

按 [融合 RFC §4.1](V3MF_V2_FUSION_RFC.md) 划分迁移责任。五个插件都使用 `v3mf_plugin_manifest` 和 `v3mf_plugin_load`，通过[公开性能服务](../src/framework/sdk/v3mf_performance.h)提交策略。每个目录包含同名 DLL 和 `plugin.json`，启动时核对两者的 SHA-256、安装位置和导出身份。只对随包核验通过且最多仅申请单一 `config` 能力的文件使用内置授权。故障隔离、启停与回滚沿用宿主规则。

## 执行边界

`V3TaskQueue.dll` 内的 [V3Run](../src/performance/engine.cpp) 校验游戏，发布只读启动参数与会话服务，由宿主依照清单启动插件。运行库按提供者 ID 读取已加载插件的服务，不采用其他同名服务。仅在启动时合并选择掩码，不能扩大原请求。切换插件需重启。运行时采样每次重新查询，服务消失后停止调用。

| 插件 | 插件 DLL 内的工作 | 与共享运行库的关系 |
|---|---|---|
| [v3_scheduler](../src/performance/plugins/v3_scheduler.cpp) | 拓扑、线程发现、采样、退出恢复 | 引导只保留早期线程推荐，受同一开关控制 |
| [v3_memory](../src/performance/plugins/v3_memory.cpp) | 分配器默认值、内存快照、提交统计、内存特性选择 | Play 与引导在创建进程和早期启动时保留必要的环境准备。跨线程对象池与资源缓存仍在运行库执行 |
| [v3_simulation](../src/performance/plugins/v3_simulation.cpp) | 模拟特性选择、等待预算实测校准、玩家路径判定 | 队列、同步和各子系统的高频调用仍在运行库内部直接执行 |
| [v3_rendering](../src/performance/plugins/v3_rendering.cpp) | 渲染特性、帧间隔、单机上限与联机节流策略 | 共享执行层按策略准备地图、场景和 GUI 路径 |
| [v3_diagnostics](../src/performance/plugins/v3_diagnostics.cpp) | 诊断位选择、CSV 采样写入 | 计数器和内联观测点保留在生产代码旁，详细观测仍需要 TaskTiming 构建 |

不再分发 `V3Performance.dll`、`V3Memory.dll` 和 `V3Scheduler.dll`。下方源码清单表示功能归属。模拟、渲染、内存和诊断的全部实现并未物理拆到各自 DLL。共享执行层保留一次性批量准备、同步会话失效和失败回退，仍须进行实机对照。

在仓库根目录运行 `python -B -m unittest tests.test_official_plugins -v`。检查涵盖特性归属、构建限制、默认掩码、统计分段、源码单元和环境变量名。改动功能时同步维护下表。静态检查之外，两种构建后分别运行 `python -B -m unittest tests.bootstrap`。离线子进程加载实际发行 DLL，核对默认、按需、逐项禁用、第三方关闭和清单不匹配。以下实机验收仍须分别执行。

## 迁移与验证

- [ ] **调度**。核对 `v3_scheduler.dll` 的拓扑和工作线程策略。保留 [引导层](../src/bootstrap/version.cpp) 的早期线程推荐和运行中每秒一次的 `V3ScheduleSample`，首个样本建立基线。对照 `scheduler_test`、`topology_test` 和活动核心数，模拟拓扑不可用、线程退出与停止，验证 `V3ScheduleStop` 恢复线程提示。显式测试掩码默认停用采样，掩码包含 `mp_resync_guard` 且 `V3PERF_TEST_SCHEDULER=1` 时例外。
- [ ] **内存**。先对齐 [Play](../src/launcher/play.cpp) 创建进程前的环境准备与内存插件的 `V3ApplyMemoryDefaults`，按 `V3MemorySnapshot` 核对三个选项，再核对编入 `V3TaskQueue.dll` 的缓存和存档路径。保留线程退出回调所需的模块寿命。用 `task_pool_test`、`mi_worker_collect_test`、`stream_save_test` 和 `vfs_neg_cache_test` 核对分配失败、工作线程休眠、换档、存档回读与缓存失效。联机禁用单机保存快路径，核对存档与进房压缩的共享入口。
- [ ] **模拟**。按任务同步、经济、人口、AI、军事、联机分批迁移，保留模块内直接调用。用 `queue_test`、`invest_priority_fast_test`、`migration_commit_test`、`ship_queue_batch_fast_test`、`join_transfer_test` 对照工作量与提交次序。分别验证单机、主机、客户端、热加入和重同步，检查决策、随机数消耗和首次失步。`queue_eval_fast` 下的投资优先级并行仍限单机，迁移提交写回后不得重放。联机的 `migration_direct_lookup` 回落至 `copy_slots`。
- [ ] **渲染**。先迁移地图差量与场景优化，再一起接入节流、命令纪元和界面缓存。用 `marker_diff_test`、`diorama_opt_test`、`pace_test`、`military_cache_test`、`gui_update_fast_test` 验证拉近视角、输入、提示框、选择、命令和换档后立即恢复刷新。联机空闲节流与单机自适应策略分开验证。核对低内存纹理上传与节流协作。
- [ ] **诊断**。详细计时与跟踪按需加载，保持 `V3_PROFILE` 限制。核对 `schedule_trace_test`、`weekly_trace_test`、`seed_trace_test` 和下述统计布局。与投资评分、编队和校验和路径共用的观察点只能有一个入口持有者。禁用诊断后，启动、插件加载和崩溃仍须留下可定位的日志。

### 跨插件验收

- [ ] 对照 [构建清单](../build.ps1)、[V3StartTasks](../src/performance/scheduling/tasks.cpp) 和插件清单，核对准备顺序、签名校验及失败范围。模拟核心准备失败、可选服务缺失、版本不符和重复加载，用 [双 DLL 用例](../tests/hook_service.cpp) 检查入口冲突和撤销。单独检查批量启用之后执行的 `gfx_driver_opt` 和 `infra_sync_fix`。
- [ ] 从公开游戏服务取联机状态，保留各路径对两个标志的判定。分别测单机、主客机及标志不一致的过渡期，禁止扩大原有适用范围。对照 [session_reset](../src/performance/scheduling/session_reset.cpp) 及 `session_reset_test`，确认人口集合、补给寻路、州贸易、军事界面、节流与内存回收都在旧引用复用前处理重置。排队通知不能替代同步失效。
- [ ] 使用相同版本、存档、线程数和开关做迁移前后对照。先验证完整正式版，再覆盖单插件禁用、独占内存模式和诊断构建。`player_paths` 仅在非 `V3_PROFILE` 且掩码恰好等于 `player` 时成立，清掉一位还会影响 `eval_goods`、造舰队列、进房重建、区域排序等隐式路径。单插件禁用时须另查这些路径是否保持原状。

### 统计兼容

沿用[诊断插件](../src/performance/plugins/v3_diagnostics.cpp)输出与 [compare.py](../scripts/compare.py) 的 `engine_proof`。运行 `python -B -m unittest tests.test_v3.MeasureTest.test_engine_proof` 检查解析器对历史格式的兼容性。新输出有任务掩码时共 75 列，前 8 列含进程、时间、基址、活动核心和内存快照，第 9 列为掩码。其余 66 个计数以 0 为起点。

| 导出 | 起点 | 长度 | 核对内容（导出内相对下标） |
|---|---|---|---|
| `V3TaskStats` | 0 | 19 | 0–2 批处理或保存，3–4 等待，5 池字节，6–9 增长，10–13 迁移，14–15 修正器，16–18 价格或诊断搜索 |
| `V3CommitSnapshot` | 19 | 4 | [分配器快照](../src/performance/memory/options.cpp) 的两个当前值、第二个计数的峰值、选项 12 的读回值 |
| `V3ExtraStats` | 23 | 43 | 0–3 节流，4 建造，5 AI，6 快速让出，7–9 地图，10–11 军事界面，12–13 寻路，14 资质，15 直接查找，16–17 州贸易，18–21 迁移提交，22–23 GUI，24–25 文化运动，26–29 市场，30–33 补给，34–37 人口集合，38–42 队列评估 |

另用 `build_id_test` 核对 [运行摘要](../src/shared/build_id_parse.hpp) 中 6 个 task 字段和全部 43 个 extra 字段。活动指纹仍排除 `extra[1]`、`extra[22]`、`extra[23]`，防止暂停时界面刷新被误算为模拟进展。

## 特性位

位号与逐项联机限制见 [架构 §2.1](ARCHITECTURE.md)。组合合法性沿用 [features.hpp](../src/performance/scheduling/features.hpp) 的 `valid`。`batch` 占低两位，`memory_only` 独占且跳过 `V3StartTasks`。`mp_join_fast` 还依赖 `mp_resync_guard`。`V3Run` 仅在 `V3PERF_TEST_TRACE` 有效时读取 `V3PERF_TASK_TEST`。调度器没有独立特性位。

| 目标插件 | 玩家默认 | 正式版允许，默认关 | 仅 V3_PROFILE |
|---|---|---|---|
| `v3_scheduler` | — | — | — |
| `v3_memory` | compact_save | pool memory_only | — |
| `v3_rendering` | smart_pace release_short_label yield_fast_skip map_diorama_opt marker_diff_fast military_gui_cache adaptive_pace gui_update_skip | smart_lock_gate | — |
| `v3_simulation` | wait copy_slots modifiers pricing_grain market_grain construction_grain diplomacy_fast fast_isqrt astar_fast pop_qual_fast migration_direct_lookup state_trades_fast migration_commit_fast cnpm_fast market_delta_fast supply_astar_fast pop_set_fast queue_eval_fast | batch growth init_rows migration quick_wait mp_resync_guard | mp_join_fast |
| `v3_diagnostics` | — | — | timing render_budget short_label wake pulse_filter observe_calls trivial_action observe_save fast_rate country_grain audit_lookup direct_lookup audit_distance fast_distance widget_counts observe_search pause_search adaptive_search opt_probe wall_profile |

## 源码和环境变量

目录相对 `src/performance/`，同目录同名头文件与实现合记一次。排除单元测试、调度集成测试及人口测试 DLL 的 API 与入口。每个单元及 `V3PERF_` 字符串键只列一次，按主要迁移责任分组。环境列省略前缀，包含启动器传入和仅由日志记录的键，不代表均可由玩家开启。`host` 表示需拆分的公共启动、日志和服务接线，不增加第六个插件。

| 目标 | 目录 | 源码单元 | 环境键 |
|---|---|---|---|
| `host` | . | engine | ACTIVATE_VIA MOD_FRAMEWORK NO_UPDATE TASK_TEST TEST_TRACE |
| `host` | scheduling | features mp_state session_reset task_hooks task_selection | — |
| `v3_scheduler` | plugins | v3_scheduler | — |
| `v3_memory` | plugins | v3_memory | — |
| `v3_simulation` | plugins | v3_simulation | — |
| `v3_rendering` | plugins | v3_rendering | — |
| `v3_diagnostics` | plugins | v3_diagnostics | — |
| `host` | diag | runtime_diag | FAULT_NOTE |
| `v3_scheduler` | scheduling | worker topology | AUTO_TASKTHREADS TEST_SCHEDULER |
| `v3_memory` | memory | options task_objects task_pool segment_reuse modifier_pool mi_worker_collect save_capacity stream_save low_mem_gfx tex_share tex_upload_pace mesh_share font_map_ro gui_anim_pool particle_pages token_lookup_fast vfs_neg_cache | DXGI_TRIM FONT_MAP_RO FORCE_TEX_STREAM GUI_ANIM_ARENA LOW_MEM MI_WORKER_COLLECT STREAM_SAVE TEX_SHARE TEX_STREAM_MB TEX_UPLOAD_BUDGET_MB TOKEN_LOOKUP_FAST VFS_NEG_CACHE VFS_NEG_CACHE_MODE |
| `v3_rendering` | memory | debug_mesh_skip gfx_driver_opt shader_reflect_mini | DX11_NO_DRIVER_MT SHADER_REFLECT_MINI SKIP_DEBUG_MESH |
| `v3_rendering` | gui | gui_update_fast live_logic military_cache mob_opt_cache | GUI_TICKS MOB_OPT_CACHE MOB_OPT_SHADOW |
| `v3_rendering` | map | border_scratch diorama_opt marker_diff state_adjacency | — |
| `v3_rendering` | scheduling | pace | MP_PACE_MS PACE_MAX_MS PACE_MS |
| `v3_simulation` | scheduling | dependency_join join_transfer multicore_boost queue tasks | AI_LPT MP_NET_OPT MULTICORE_BOOST POOL_REBALANCE SPIN_PARK_US STATE_TRADES_INLINE_MAX TASK_BN TASK_N TRADE_GRAIN |
| `v3_simulation` | wait | policy | — |
| `v3_simulation` | memory | combat_join combat_leaf combat_signatures join_deflate oos_checksum_fast | OOS_CHECKSUM_FAST OOS_FLETCHER |
| `v3_simulation` | diag | auto_resync infra_parallel infra_sync_fix load_crash_guard log_filter mp_gui_diag region_order | CHECK_RESYNC INFRA_PARALLEL INFRA_SERIAL LOAD_CRASH_GUARD LOG_FILTER LOG_FILTER_KEEP LOG_FILTER_SUMMARY REGION_ORDER |
| `v3_simulation` | economy | auto_place building_eval_fast employment_candidates employment_runtime employment_soa_fast eval_goods goods_price_fast invest_eval_fast invest_priority_fast invest_stage2_fast market_delta_fast market_rows post_cmd_refresh_fast queue_eval_fast state_trades_fast state_trades_soa | BUILDING_EVAL_FAST BUILDING_EVAL_SHADOW EMPLOYMENT EMPLOYMENT_BBE860 EMPLOYMENT_SOA EMPLOYMENT_SOA_SHADOW INVEST_EVAL_FAST INVEST_EVAL_SHADOW INVEST_STAGE2_FAST INVEST_STAGE2_INLINE_MAX POST_CMD_REFRESH_FAST POST_CMD_REFRESH_SHADOW STATE_TRADES_DIRTY_CACHE STATE_TRADES_P1 STATE_TRADES_PACK STATE_TRADES_SOA STATE_TRADES_SOA_SHADOW TRADE_REVIEW WAVE3 WAVE3_MIN_STATES WAVE3_SHADOW |
| `v3_simulation` | population | cnpm_fast cultural_communities employment_commit_fast growth lookup migration migration_commit offset_snapshot parallel pop_aux_fast pop_batch pop_fast pop_rewrite_fast pop_set_fast | POP_AUX_FAST POP_AUX_SHADOW POP_REWRITE_FAST POP_REWRITE_SHADOW SCHEDULE |
| `v3_simulation` | ai | action_batch action_runtime_fast ai_a39_fast astar_fast fast_paths formation_astar_fast mob_ai_fast mp_unlock navy_ai_prep_fast region_batch ship_queue_batch_fast ship_queue_pass ship_queue_seen supply_astar_fast updateai_phases | AI_A39_DOT_FAST AI_A39_DOT_SHADOW AI_A39_FAST AI_A39_SHADOW AI_ACTION_BATCH FORMATION_ASTAR_FAST FORMATION_ASTAR_SHADOW MOB_AI_FAST MOB_AI_SHADOW MP_UNLOCK NAVY_AI_PREP_FAST NAVY_AI_PREP_SHADOW |
| `v3_diagnostics` | ai | updateai_commit_probe | AI_PROBE |
| `v3_diagnostics` | diag | formation_trace frame_telemetry pop_runtime pop_witness seed_trace | FORMATION_TRACE FRAME_TRACE POP_OBJECT_TRACE POP_RUNTIME POP_WITNESS SEED_TRACE SEED_TRACE_ONLY_NONZERO SEED_TRACE_OUT SEED_TRACE_WIN |
| `v3_diagnostics` | profiling | ai calls dispatch formations handoffs opt_probe predictions schedule_trace search stages task_trace tasks timing_hooks valuation wall_profile wave3 weekly weekly_cost weekly_trace | INNER_HOOKS SKIP_ACCESS_HOOKS WALL_WIN WEEK_WINDOW |
