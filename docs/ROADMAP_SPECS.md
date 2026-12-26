# 后续开发路线与 Gate-1 工程蓝图（Roadmap & Implementation Specs）

**简体中文** | [English](en/ROADMAP_SPECS.md)

本文列出针对 `victoria3.exe` 1.15.3（`e7fe351a...`）的后续优化与联机方案。各方案的评审状态见对应章节，M3B 的增量同步协议仍待独立评审。所有方案均须遵守[贡献指南](../CONTRIBUTING.md)中的三项核心要求、工程技术规范和提交前检查要求。

---

## 1. 过周卡顿二期：`W8-INV-SCORE`（自治投资评分加速）

### 1.1 现状与未覆盖热点

- `queue_eval_fast`（bit 61）已将 `0x0918e00` 压缩 `13.3×`（`28.28 s → 2.12 s`），但 *Cold War Project* 2009 中 `0x5c73650`（`HandleAutonomousInvestment`）在 `0x0927dd0` 之外仍占 **`~8.27 s`**（*Victorian Century* 1878 中 `0x167fca0` 占 `~9.1 s` 墙钟、`0x164d390` 占 `~11.36 s` CPU）。
- **已查明覆盖缺口**：`0x167fca0` 的并行工作线程经 `0x167f6b0 -> 0x166afe0 -> 0x166b2d0 -> 0x164d390`（以及 `0x166cae5`）在 **`0x0918e00` 作用域之外**高频调用 `0x09649b0` 与 `0x08c60a0`：
  - `0x164d731`：`0x8c6540 -> 0x09649b0(owner, btype, state) -> 0x08c60a0 × 2`
  - `0x164d75a`：`0x16a8420` 遍历 `owner+0x300` 所有海外投资方并逐一调用 `0x09649b0`
- 由于当前 `queue_eval_fast` 仅在 `0x0918e00` 内激活 `tl_scope`，`0x167fca0` 并行工作线程内的上述调用全部回退到原版 `O(Q)` / `O(B)` 线性扫描，而 **`0x167fca0` 对所有建造队列严格只读**（无 `0x08f78f0` 翻转、无 push/pop/重分配，工作线程仅写互不重叠的候选槽）。

### 1.2 两步实施规格（Gate 1 通过）

1. **Step 1（`-DV3_PROFILE` 归因探针，零 Release 影响）**：
   - 在 `queue_eval_fast.cpp` 的 `#ifdef V3_PROFILE` 下为 `on_08c60a0`/`on_09649b0` 的未门控回退路径增加 QPC 计时（0 新增钩子），配合 `wall_profile` 的 `V3PERF_INNER_HOOKS=1`（`inner_08e3930`、`inner_167fca0`、`inner_166b2d0`、`inner_164d390`）量化 `(A)` 队列扫描 vs `(B)/(C)` `0x164d390`/`0x166b2d0` 纯数学开销。
   - *(注：v0.4.2 已在 Release 级 `QevDiagSnapshot` 中内置 `ungated_08c60a0_calls` / `ungated_09649b0_calls` / `ungated_0dda1c0_calls` 与 `inv_167fca0_ms` 遥测，可直接从玩家日志获取实机触发量！)*
2. **Step 2A（若 `(A)` 占优：工作线程 `score_epoch` 只读快路径）**：
   - 挂钩 `0x167fca0(void* pool_rcx, int32_t mode_edx)`（SP 门控 `[base+0x5c9d578] == 0`）：
     - **审核硬约束 #1**：入口处先 `g_score_epoch.fetch_add(1, acq_rel)` 再 `g_score_depth.fetch_add(1, acq_rel)`，出口处递减 `g_score_depth` 并再次递增 `g_score_epoch`。工作线程快路径**严格门控**为 `!tl_scope.active() && g_score_depth.load(acquire) == 1 && mp_flag == 0`（任何重入或并发 `depth > 1` 立即安全回退），绑定独立的 `score_epoch` 槽位；**绝不在 `0x0918e00` 之外启用 `0x0dda1c0`/`0x1867ba0`/`0x08f72b0`**。
     - **审核硬约束 #2（防钩子冲突）**：`native/profiling/wall_profile.cpp` 与 `native/diag/mp_gui_diag.cpp` 均可能挂钩 `0x167fca0`，必须通过共享回调或互斥守卫避免二次 `MH_CreateHook`。
3. **Step 2B（若 `(B)/(C)` 纯数学占优）**：深入拆解 `0x164d390` 内部高频标量查询（`0x1653190`、`0x148aa40`、`0x67f9d0`/`0x67c1e0`/`0x2c55170`）及 `0x167fca0` `mode==2` 增量重算冗余。

### 1.3 已核验 24B PE 签名（`W8-INV-SCORE`，13/13 全部通过）

| RVA | 角色 | 已核验 24B 入口签名 |
|---|---|---|
| `0x167fca0` | 投资候选并行评分入口 | `488bc4488958208950104889480855565741544155415641` |
| `0x167f6b0` | 并行工作项回调 | `48895c240848896c2410565741564883ec30498bf84c8bf2` |
| `0x16bc650` | `mode==2` 筛选并行分派 | `48895c240848896c2410488974241848897c242041564881` |
| `0x16bc800` | 全量并行分派 | `48895c240848896c2410488974241848897c242041564881` |
| `0x166afe0` | 候选评估外层 | `40535657415641574881ec900100004d8bf1498bd8488bf9` |
| `0x166cb90` | 候选评估辅分支 | `48895c2418488954241055565741544155415641574881ec` |
| `0x166b2d0` | 单国/投资方评分循环 | `488bc448895808488950105556574154415541564157488d` |
| `0x164d390` | 建筑盈利与队列占用核心 | `48895c24084c894c24204c89442418895424105556574154` |
| `0x16a8420` | 汇总海外投资方队列占用 | `48895c24104889742418574883ec20488b9900030000488b` |
| `0x08e3930` | 自治投资主流程 | `48895c2410555657415641574883ec60410fb64028498bf0` |
| `0x08e3df0` | 自治投资辅助步骤 | `40534883ec20448b8170020000488bd941ffc04489817002` |
| `0x09292a0` | 自治投资后置处理 | `48895c240848896c24184889742420574881ec7001000048` |
| `0x09bbbc0` | `HandleAutonomousInvestment` 主体 | `4c8bdc4d89431849894b085641544881ece80000004c8b02` |

---

## 2. 联机二期：`Stage M2`（`mp_resync_guard` — 跨会话零残留重置）

### 2.1 问题根因

在当前 `v0.4.2` 中，所有状态型优化模块均已受 `[base+0x5c9d578] == 0` 保护；但缺乏统一的**会话生命周期重置机制**。当玩家读档、退回主菜单、热加入（Hotjoin）、OOS 重同步（Resync）或在单机与联机之间切换时：
- 全局表（如 `pop_set_fast` 的 `SRWLOCK` 影子表）可能因新存档复用相同堆地址与低位 ID 产生 **ABA 隐患**；
- 各工作线程的 `thread_local` 缓存与 epoch 状态会跨局存活。

### 2.2 生命周期挂钩点（6/6 24B 签名已核验，与 M1/v0.4.2 零冲突）

| 符号 / 角色 | RVA | 已核验 24B 入口签名 | 触发时机与 ABI |
|---|---|---|---|
| `NGameState::SetAccessToDestroyed` | `0x36af7a0` | `40534883ec2065488b042558000000bb705b000048031880` | `void()` — 会话销毁及 `SaveMgr_Load`（`0x3689783`）内调用。 |
| `NGameState::SetAccessToInitialized` | `0x36af6f0` | `40534883ec2065488b042558000000bb705b000048031880` | `void()` — 新开/读档初始化（`0xafc7b9`、`0x368981a`）。 |
| `SaveMgr_Load` | `0x3689710` | `48895c24104c8944241856574154415641574881ecf00000` | `bool(mgr, path, cb)` — 读档外层（调用前、后均重置）。 |
| `CStartOOSResyncCommand::Execute` | `0x2ddf700` | `48895c24085556574154415541564157488d6c24d94881ec` | `void(cmd)` — **同时覆盖 Host（`mp==2`）与 Client（`mp==1`）** 的 OOS 重同步（优于仅 Host 触发的 `0x2de9c50`）。 |
| `OOSResyncReset` *(备选)* | `0x2de9c50` | `48895c2408574883ec2066c781d00000000001488bd980b9` | `void(sync_mgr)` — 仅 Host 路径（`0x2ddf805`）。 |
| `CHotJoinSyncCommand::Execute` | `0x2ddd900` | `4c8bdc49895b0849896b1849897320574881ec8000000048` | `void(cmd)` — 热加入同步指令（调用前、后均重置）。 |

### 2.3 `g_session_gen` 与两层清理架构（Gate 1 锁顺序铁律）

**绝不可只清空当前调用线程的 TLS**（其他工作线程会残留旧缓存）。新增 `session_reset.hpp` 维护 `alignas(64) std::atomic<uint64_t> g_session_gen{1}`，在以上 5 处主钩子触发 `reset_all_caches()`：

1. **原子代递增**：`g_session_gen.fetch_add(1, acq_rel)`。
2. **同步全局清理（绝不获取任何游戏锁，仅允许获取自有叶级锁或做原子写）**：
   - `pop_set_fast`（60）：获取自有叶级 `g_ig_table->lock` / `g_mov_table->lock` 清空 `.map`。
   - `supply_astar_fast`（58）：递增 `g_updateai_epoch`。
   - `state_trades_fast`（49）：递增 `g_scope.trade_epoch`。
   - `military_gui_cache`（42）：递增 `sel_epoch`。
   - `pace`（32/52/53）：递增 `cmd_epoch`，通过原子标志重置 `WarmupTracker`、`last_dispatch_qpc`、`dispatch_seq/completed_seq` 与 `pacing_armed`。
3. **跨 9 个有状态 TLS 模块的按线程懒清理**（每线程入口判定 `if (tl_seen_gen != cur_gen) { tl_seen_gen = cur_gen; reset_tls(); }`）：
   - `astar_fast`（43）、`supply_astar_fast`（58）、`migration_commit_fast`（50）、`queue_eval_fast`（61，递增全部 5 个 `tl_scope` 代并清索引/备忘）、`state_trades_fast`（49）、`migration`（11/45）、`military_gui_cache`（42）、`map_diorama_opt`（40）、`gui_update_fast`（53）。
4. **联机 27 位分级策略（`4 + 19 + 4 = 27`）**：
   - **4 项无条件启用（无 `0x5c9d578` 门控）**：`wait`（2）、`release_short_label`（33）、`yield_fast_skip`（38）、`fast_isqrt`（36）。
   - **19 项 Tier-1 单机门控计算/缓存/地图/面板缓存位**（`copy_slots`、`modifiers`、`pricing_grain`、`market_grain`、`construction_grain`、`diplomacy_fast`、`map_diorama_opt`、`marker_diff_fast`、`military_gui_cache`、`astar_fast`、`pop_qual_fast`、`migration_direct_lookup`、`state_trades_fast`、`migration_commit_fast`、`cnpm_fast`、`market_delta_fast`、`supply_astar_fast`、`pop_set_fast`、`queue_eval_fast`）：M2 落地后具备跨局零污染条件，但**必须通过双机实测 0-OOS 门禁后**才允许解除 `0x5c9d578 == 0` 限制。
   - **4 项 Tier-2 长期保持 SP-only 位**：`smart_pace`（32）、`adaptive_pace`（52）、`gui_update_skip`（53，存在离散 UI tick 偏斜风险）、`compact_save`（21，涉及网络热加入内存流）。

---

## 3. 联机三期：`Stage M3A`（`mp_join_fast`）与 `Stage M3B`（跨文件名本地存档复用 / 增量同步）

### 3.1 `Stage M3A`：100% 兼容原版客户端的进房/热加入提速（Gate 1 通过）

无需客户端安装补丁即可生效，聚焦主机压缩、重复热加入复用与安全传输解限：

1. **主机 RFC-1951 快速压缩**：
   - 挂钩真实 zlib 入口 `deflateInit2_`（`0x424db70`，注意引擎内部封装 `0x3ba7780` 强制 `method=8, windowBits=-15, memLevel=9, strategy=0`）。
   - **仅在** `HostHotJoin_Save`（`0x2de35e0`）与 `HostHotJoin_PackSend`（`0x2de3870`）的 TLS 作用域内将压缩等级钳位至 `level = 1`（`Z_BEST_SPEED`，或后续替换为兼容 RFC-1951 裸 deflate 流的 `libdeflate`），输出 100% 标准 deflate 字节流，原版客户端通过 `0x424b420`（`inflateInit2_`）无感解压。
2. **L1 主机同刻压缩存档缓存**：
   - 在 `HostHotJoin_Save` / `HostHotJoin_PackSend` 之间按 `(save_date, checksum, uncompressed_len, sha256)` 缓存已压缩的 `join_save_{}` ZIP 字节流；大厅多人同时加入或同刻重连时直接复用，跳过重复序列化与单线程压缩。
3. **安全分片解限与传输期轮询提频（审核硬约束）**：
   - `GetTransferConfig`（`0x3668d60`）：**严禁**跳过 `0x3668e75` 强行使用 `1,024,000 B`（超出 `0x3b6cc68` `0x80000 = 524,288 B` 硬上限）。须将 `filechunksize` 严格限制在 **`<= 491,520 B`（`0x78000`）** 并适当提高 `simultaneouschunks`。
   - 对 `CJominiFastFileTransfer`（`0x4aabd88`）：对原版对端保持 `0x400`（`1 KiB`）标准片长不变，优先通过干净的函数钩子（而非裸 `.text` 字节补丁）提升每 tick 突发上限（原 `0x3667ea0` 硬限 256 片/tick）。
   - 仅当活跃传输数非零（`*(int32_t*)(base + 0x544cf90 + 0x5c) > 0`，或由 `FTMgr_Create`/`FTMgr_Remove` 原子维护）时，在 `0x3677430` 将 `83.33 ms` 轮询缩短至 `4–8 ms` 并在 `pace.cpp::on_sleep`（`0x3677837`）将 `5 ms` 休眠钳至 `1 ms`；无传输时 0 额外 CPU 占用。
4. **共享钩子防冲突**：`0x366bae0`、`0x3695090`、`0x3b6cb60` 已由 Stage M1 `mp_gui_diag` 挂钩，M3A **必须**通过 `set_xfer_start_observer` / `set_hotjoin_ser_observer` / `set_steam_send_observer` 挂载，严禁二次 `MH_CreateHook`。

#### 已核验 24B PE 签名（`Stage M3A` 核心入口）

| 符号 / 角色 | RVA | 已核验 24B 签名 |
|---|---|---|
| `deflateInit2_` | `0x424db70` | `4053574154415641574883ec20488b84248000000041bf01` |
| `EngineDeflateWrap` | `0x3ba7780` | `4056574881ecb800000033ffc744243858000000b8020000` |
| `HostHotJoin_Save` | `0x2de35e0` | `48895c2408488974241855574156488d6c24b94881ec0001` |
| `HostHotJoin_PackSend` | `0x2de3870` | `48895c2410488974241848897c2420554154415541564157` |
| `SaveMgr_Save` | `0x3689550` | `48895c241848897424204889542410574154415541564157` |
| `ClientJoin_Tick` | `0x2de4c20` | `48895c2418555657488d6c24b94881ec90000000488bd933` |
| `ClientFT_Callback` | `0x2de6ae0` | `488bc44889580848897018488978205541564157488da838` |
| `ClientHotJoin_Apply` | `0x2de5760` | `488bc448895808488970104c89401855574156488d68d848` |
| `GetTransferConfig` | `0x3668d60` | `48895c240848896c2418565741564881ec800000008be945` |
| `InitTransferCfg` | `0x3668990` | `48895c2410488974241855574156488d6c24b94881ecd000` |
| `FTMgr_Remove` | `0x366c030` | `48895c24084889742418574881ec80000000488bf2488bf9` |
| `NetTick_3677430` | `0x3677430` | `48895c24185556574154415541564157488bec4881ec8000` |
| `SteamMaxPktCheck` | `0x3b6cc68` | `4181f9000008000f86c30000004c897d20488d4550488945` |

### 3.2 `Stage M3B`：跨文件名本地存档复用 / 增量同步（待独立协议 Gate 1）

在 M1 → M2 → M3A 全部稳定落地后，面向双端均安装 V3Performance 的重型联机存档（50–250 MB）：

- **文件名无关的内容哈希索引**：扫描 `<User Documents>\Paradox Interactive\Victoria 3\save games\` 下**全部 `.v3` 文件**并按内容 SHA-256 建立索引（不依赖文件名或 autosave 槽位名），只要客户端本地已有相同存档或临近历史基线即可命中。
- **无侵入能力协商**：对端无响应（`300 ms` 超时）或未安装补丁时，100% 透明回退至原生 `join_save_{}` 全量 ZIP 传输，绝不干扰原版联机对端。
- **零字节引用与增量重建**：
  - 若目标 `target_sha256` 在客户端本地已完全一致，仅发送极小引用载荷；
  - 若仅有临近历史基线 `base_sha256`，仅传输压缩差量包（魔数头 `V3P_DLT1`）；
  - 客户端在 `ClientFT_Callback`（`0x2de6ae0`）完成重组后**强制校验 `target_sha256`**，通过后将逐字节一致的原版 ZIP 交予 `0x3ba91a0`（`inflate`），任何校验失败自动回退请求全量传输。

---

## 4. 交互式 GUI 实机验证框架（Interactive GUI Verification Harness）

当前自动化基准以观察者模式运行，未覆盖玩家高频打开左侧面板、悬停复杂提示框、缩放镜头与多国点击等真实交互路径（因此 `military_gui_cache`、`gui_update_skip` 提示框失效、`tooltip_bypass` 与联机静默丢点击亟需独立回归框架）。

### 4.1 非无头交互压测设计

1. **启动环境**：可见 DX11 窗口（非观察者、选中大国如大英或战时主要交战国，不设 `V3PERF_TEST_TRACE` 以同步验证真实玩家 `v3perf_error.log` 落盘链路）。
2. **脚本化交互序列**：
   - **面板开关与切换压测**：周期性打开/切换军事编队（触发 `0x1a86640/720/810/aa0`）、建造队列、市场、政治/利益集团与外交面板。
   - **悬停与 Tooltip 压测**：在州建筑列表、战线与海域节点（SeaNode）上连续移动鼠标，主动触发 `gui_ctx+0x1c4 > 0` 与 `tooltip_bypass`，验证提示框刷新无残影、无卡死。
   - **镜头远近景切换压测**：从全球远景拉近至高密度城市/海峡近景并拉回，核验 `map430_skips` 在拉近后立即定格（0 帧延迟恢复 3D 重建）且截图无白模/缺模。
   - **速度与暂停切换**：在五速推进与暂停之间高频切换，结合 `WM_NULL` 探针测量主线程消息响应延迟（验收门槛 `< 50 ms`）。
3. **自动验收断言（解析 `v3perf_error.log` 退出快照）**：
   - 进程退出码 `0`，零 `runtime_crash`，零 `astar_fallback_detected` / `mimalloc_opts_mismatch`；
   - `[diag_freezes]` 中 `gfx` 卡顿为 0（或无 `>= 1500 ms` 告警）；
   - `gui_hits > 0`、`gui_upd_runs > 0`、`gui_upd_skips > 0` 且 `[diag_gui_pace]` 中的 `tt_max > 0`；
   - 联机/LAN 压测场景下 `ClickDropEntry` 异常丢点击为 0、OOS 计数为 0；
   - 日志中经正则扫描确认 0 个人用户路径或明文 SteamID 泄露。
