# 维多利亚 3 1.15.3 引擎逆向与工程笔记（Engine RE Notes）

**简体中文** | [English](en/ENGINE_RE_NOTES.md)

本文档汇总针对《维多利亚 3》Windows x64 `1.15.3` 可执行文件的静态/动态逆向核验结果，包括已验证的 RVA、结构体偏移、ABI、锁顺序、已排除死路及标准化基准口径。所有地址均基于默认基址 `0x140000000` 换算为相对虚拟地址（RVA）。

---

## 1. 目标二进制身份与安全校验门禁

| 属性 | 核验值 |
|---|---|
| 目标文件 | `victoria3.exe`（Steam Windows x64 `1.15.3`） |
| 文件大小 | `100,431,480` 字节 |
| SHA-256 | `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25` |
| 默认加载基址 | `0x140000000` |
| 调用约定 | Microsoft x64 ABI（前四整型参数 `RCX, RDX, R8, R9`，32B shadow space） |
| 挂钩门禁 | `V3Run()` 先核验整文件体积与 SHA-256；所有 MinHook 入口点及关键调用点均须在挂钩前校验精确字节签名（新模块统一要求 **24 字节** 入口签名），任一失配即安全拒挂。 |

---

## 2. 已验证全局状态、结构体偏移与子系统 RVA

### 2.1 全局指针与联机三态枚举

| RVA | 含义与已验证偏移 |
|---|---|
| `0x5c9d578` | **联机角色 3 态字节枚举**（核验于 `0x0f9ed4d..0x0f9ed77`）：`0` = 单机（SP），`1` = 联机客户端（Client），`2` = 联机主机（Host）。绝大多数计算优化与节流通过原子放松读 `== 0` 门控。 |
| `0x5c70d70` | 全局 `app` 指针：`[app+0x588] == 4` 表示处于对局中；`[app+0x568]` 客户端列表（长度 `+0x574`，**由 `[app+0x590]` 锁保护**）；`[app+0x608]` 为 `logic` 对象。 |
| `logic` (`[app+0x608]`) | `+0x08`：`int32_t` 当前游戏时刻（`CDate` 小时数，每 tick 递增 **`+6h`**，1 游戏日 = 4 tick）；`+0x70`：`int32_t` 游戏速度（`0..4`，`4` 为五速）；`+0x150`：`uint8_t` 首启待定标志（`first_start_pending`）；`+0x108` / `+0x114`：命令执行序号数组 `uint32_t* serial` 与长度（由 `0x1097ed6 -> 0x14795b0 -> 0x1465710` 执行 `lock inc dword ptr [rax+rbx*4]`）。 |
| `0x5c70d28` | 全局暂停对象 `pause_obj`：`[pause_obj+0x20] == 0` 表示未暂停。 |
| `0x5c9d6db` | 全局模拟运行字节标志（非 0 表示模拟运行中）。 |
| `0x5c9d6c0` | 命令队列指针（`+0x0c`、`+0x24`、`+0x6c` 计数用于判断队列是否清空）。 |
| `0x5c45ae8` | `CGameSynchronizationManager` 全局指针：`+0x80` `uint32_t sync_tick`；`+0xc8` `uint8_t already_dumped`；`+0xd0` 一次性 OOS 弹窗/转储闩（仅抑制重复写 dump，**不会停止模拟或断线**）。 |
| `0x5c44c68` | `int32_t MP_LAG_TICKS_BOUNDS`（主机允许客户端落后的最大 tick 阈值）。 |
| `0x544cf90` | 全局 `CJominiFileTransferManager`：`+0x5c` 为 `int32_t` 当前活跃文件传输数。 |
| `0x5c403cd` / `0x543a574` | 渲染线程世界锁请求标志 / 渲染需求标志（`0x147be00` 快速跳过判断依据）。 |
| `0x5436bb0` / `0x5beb4c0` | 内置 mimalloc 选项表（每项 32B，索引 `3/15/23` 对应 `eager_commit`/`decommit_delay`/`segment_decommit_delay`）与全局提交统计计数器。 |

### 2.2 调度器、节流、世界锁与 UI 子系统

| 子系统 | RVA | 作用与关键细节 |
|---|---|---|
| 任务队列 | `0x3e1f510` / `0x3e1f700` / `0x237d440` | 批量通知 `notify_batch`、槽位唤醒 `signal_slot`、任务等待 `wait_task`；任务分配器虚表位于 `0x4b30798`（`0x3e22c40` / `0x3e22d80`）。 |
| 自愿让锁 | `0x147bb50` / `0x147bc0b` / `0x147bcd0` / `0x147be00` | 让锁 RAII 构造、`MinLockTime` 门控、析构、`render_if_needed`。11 处自愿让锁调用点在 120 天内绝大部分为 `enabled=0, limited=1`。 |
| 世界锁 | `0x36af840` | 引擎核心世界读写锁；由 `ExecuteGameCommand`（`0x1097d23`）、热加入序列化（`0x36950c9`）、读档（`0x3689710`）与 `on_graphics`（`0x23dc8b0`）获取。 |
| 命令执行 | `0x1097c70` | `ExecuteGameCommand(cmd, id, nested)`。在 `0x1097cfc` 先调 `cmd->vt[+0x18](cmd)` 校验有效性，返回 0 则**静默跳过世界锁与执行**；仅执行成功时在 `0x1097ed6` 递增 `serial[0]`。因此 `pace.cpp` 通过对比前后 `serial[0]` 检测联机静默丢点击，绝不二次调用 `vt[+0x18]`。 |
| 会话主循环 | `0x3677430` | 网络与会话泵：`0x3677467` 以 `[0x4b32080] = 0.083333 s`（12 Hz）轮询 `[rdi+0x3e8]->vt[+0x18]()`；`0x36777b4` 调 `0x3672b50` 执行命令队列；`0x36777e4` 调 `0x3660f70` 唤醒网络 CV；`0x3677832` 调 `0x6c2360` 休眠 `1 ms`（距上次活跃 `< [0x4b32088] = 0.1 s`）或 `5 ms`。 |
| 节流与渲染 | `0x0f9ecf0` / `0x23dc8b0` | `on_poll`（返回点 `0x0f9d874`，读 `p+0xd8` 推进计数与 `p+0x10a` pending）；`on_graphics`（返回点 `0x36ace86`）。 |
| GUI 控件树 | `0x38cfe00` / `0x38d6550` | `gui_update_fast` 主入口（返回点 `0x239e88d`）及两次控件树遍历（返回点 `0x38cfe8b`/`0x38cfeae`）。偏移：`gui_ctx+0x1c4` tooltip 计数、`+0x110/+0x698` 焦点指针、`+0x448->+0x150->+0x58/+0x60` 脏标记 `dirty_150`、`+0x4bc` 16 位访问邮戳（跳过两次遍历时必须恢复原邮戳）。 |

### 2.3 经济、建造队列、人口、AI 与地图关键 RVA

| 模块 | 关键 RVA | 核心 ABI / 结构说明 |
|---|---|---|
| `queue_eval_fast` | `0x0918e00`, `0x08f78f0`, `0x0dda1c0`, `0x1867ba0`, `0x08c60a0`, `0x09649b0`, `0x08f72b0` | `0x0dda1c0` 写 16B `DdaOut16 {i32 f00, i32 f04, i64 f08}`，**`flags_r9` 仅低 40 位有效，高 24 位为栈残留垃圾，必须掩码 `& 0xFFFFFFFFFFULL`**。`0x08f78f0` 翻转 `entry+0x40` 有效字节（返回点 `0x096e8ba` / `0x096ea8d`）。`0x08c60a0` 扫描 `[queue+0x60]`（长 `i32[+0x6c]`，步长 `0x48`）。`0x09649b0` 本国分支汇总 `inv+0xba0`+`inv+0xb28`，跨国分支以 4B 小端 FNV-1a 查找 `inv+0x290` Robin-Hood 表（`mask=i32[+0x29c]`, `max_probe=u8[+0x2a0]`, 步长 `0x28`）。`0x08f72b0` 跳转表位于 `0x08f76e0`（`f04` 0..6，超界回退原版）。 |
| `state_trades_fast` | `0xde08e0`, `0x941960`, `0xdd6260` | `UpdateStateTrades` 作用域，`0xdd6260(state, out, good)` 写 `*out` 且 `RAX` 返回 `out`。 |
| `market_delta_fast` | `0x10434d0`, `0xc89450` | 市场商品增量计算（调用点 `0x1043329` / `0x1043dfd`），需严格匹配有符号 64 位定点溢出与裁剪分支。 |
| `migration_commit` | `0x15997f0`, `0x14ecae0`, `0x14ef070` | 市场遍历、州级迁移提交与份额计算。 |
| `cnpm_fast` | `0xe5edd0` | 文化/政治运动评估（返回点 `0xe5c324`），读取宿主 TLS 块前校验主程序 TLS 索引为 0。 |
| `pop_set_fast` | `0x0fb4c60/e10`, `0x0e65b10/cd0` | 利益集团与政治运动人口集合增删，原版为线性查找删除，影子映射改为 `O(1)` 尾交换。 |
| `astar_fast` / `supply_astar_fast` | `0xCBEE30`（通行辅助 `0x1528450`）; `0x165c4c0`, `0x16e1e40`, `0x0cbe060/4a0/e30`, `0x0cc14c0` | 陆海战略 A* 与补给双生 A*（`UpdateAI` 作用域缓存通行性与路线）。 |
| `map_diorama_opt` / `military_cache` | `0x282a600`, `0x28a3ec0`, `0x28b81a0`; `0x1a86640/720/810/aa0`, `0x2314460`, `0x231b270` | 地图主更新与海战/远景对象重建；军事面板 4 处无原生缓存绑定及失效点。 |

### 2.4 Stage M1 `mp_gui_diag` 12 处已核验诊断钩子

| 钩子名 | RVA | 已核验 24B 入口签名（`1.15.3`） | 关键 ABI / 结构说明 |
|---|---|---|---|
| `pdx_log` | `0x3e560f0` | `48895c240848896c24104889742418574881ec8000000049` | `void(file, line, cat, level, PdxStringView*)`；`PdxStringView`: `{+0x00 ptr, +0x08 u32 len, +0x0c u8 not_null_term}`。 |
| `oos_detected` | `0x2ddfc10` | `48895c2408488974241848897c242055488bec4883ec6048` | `void(ctx)`；读取 `[0x5c45ae8]+0xd0` 闩。 |
| `oos_dump` | `0x2de95a0` | `48895c24104c894424185556574154415541564157488d6c` | `CheckAndDumpOOS(mgr, remote, meta)`：`mgr+0x08/+0x14` 本地数组、`remote+0x00/+0x0c` 远端数组、`mgr+0x50/+0x5c` 分类名（32B MSVC SSO `std::string`，`cap>15` 走堆指针）、`mgr+0x80` tick、`mgr+0xc8` 已转储标志。 |
| `nakama_fin` | `0x3b6f790` | `48895c240848897424185557415441564157488d6c24c948` | `CNakamaNetContext::FinishDisconnect(net_ctx)`。 |
| `nakama_handle` | `0x3b7a3f0` | `48895c2408488974241855574156488d6c24b94881ec9000` | `HandleDisconnection(evt)`；`int32_t state = *(evt+0x08)`（注意第 11–14 字节为 `55 57 41 56`）。 |
| `steam_p2p_fail` | `0x3b6d780` | `48895c2410488974241848897c2420554154415541564157` | `void(ctx, err)`：`*(u64*)(err+0x00)` SteamID（仅哈希记录），`*(u8*)(err+0x08)` 错误码。 |
| `mp_host_gate` | `0x0f9eb50` | `48895c241048896c241856574154415641574883ec504c8b` | `uint8_t(sync_mgr)`；`0x0f9ec6e: setge bl` 返回 1 表示阻塞推进。**严禁无锁遍历 `[app+0x568]`**。 |
| `sess_cmd_exec` | `0x3672b50` | `488bc488501048894808555356574154415541564157488d` | `uint8_t(session, flag)`；执行联机命令队列（`0x3673496` 输出无效命令 OOS 日志）。 |
| `hotjoin_ser` | `0x3695090` | `48895c2408488974241048897c24185541564157488d6c24` | `uint8_t(self, out_buf)`；热加入/共享存档序列化，内部持世界锁 `0x36af840`（`0x36950c9`）。 |
| `xfer_start` | `0x366bae0` | `48895c2408488974241848897c2420554154415541564157` | `void*(mgr, info)`；文件传输创建入口。 |
| `steam_send` | `0x3b6cb60` | `48894c24085541544155415641574881ecf0000000488d6c` | `uint8_t(ctx, peer, data, u32 size, u8 reliable)`；缓冲区满时于 `0x3b6ce86`/`0x3b6d142` 自旋 `Sleep(1)`。 |
| `inv_score_167` | `0x167fca0` | `488bc4488958208950104889480855565741544155415641` | `uintptr_t(pool, i32 mode)`；仅在未启用 `timing`/`wall_profile` 时挂钩，统计自治投资评分耗时。 |

### 2.5 锁顺序与“长卡顿引发联机掉线”链路

- `CNakamaNetContext` 与 `CSteamNetContext` 本身**不调用 `0x36af840` 世界锁**；但会话主循环 `0x3677430` 调用 `0x3672b50 -> 0x1097c70` 时会在 `0x1097d23` 获取世界锁 `0x36af840`。
- 因此任何长时间持有 `0x36af840` 的行为（超长过周结算、主线程长时间 `0x38cfe00` UI 遍历、或主机热加入序列化 `0x3695090`）都会阻塞 `0x3677430`，使其无法到达 `0x3677480`（网络轮询）、`0x367d460/840`（心跳/收包）与 `0x3660f70`（网络 CV 唤醒），最终触发 Nakama 心跳超时（`0x3b70510`）、Steam P2P 失败（`0x3b6d780`）或主机 `MP_LAG_TICKS_BOUNDS` 阻滞。
- **工程铁律**：任何诊断钩子、生命周期重置回调或自定义缓存锁都**严禁在内部获取游戏自身锁**，只允许使用无嵌套的叶级 `std::atomic_flag` 或自有叶级 `SRWLOCK`。

---

## 3. 已核实陷阱与排除路线（Pitfalls & Ruled-Out Routes）

1. **mimalloc 超大块双重取整（`0x4404A20` / `0x4408FA0`）**：
   - `> 16 MiB` 请求在 `0x4404AD6` 先按 `0x4408FA0` 向上取整（`< 32 MiB` 按 `1 MiB`，`>= 32 MiB` 按 `4 MiB`），随后在 `0x4401D98` 叠加 `64 KiB` 元数据头 `H`，普通 OS 路径在 `0x44085C5` 再次调用 `R(B+H)`，导致 `113 MiB` 载荷被放大为 `116.0625 MiB -> 120 MiB`。
   - **为何不改**：全局收紧首轮取整会改变 `usable_size` 与原地 `realloc`（`0x43FFF27`）行为，且单改申请侧会破坏释放记账（`0x4408D1D`）与 `B=32 MiB` 整段缓存边界（`0x440AB27` / `0x4402959`）；静态核验最多仅涉及两张地形工作图（理论极限 `8 MiB`），不值得动全局分配器。
2. **DX11 `~9.5 GiB` 私有提交 vs 无渲染分析**：
   - DX11 相比无渲染模式多出的 `~7.8–8.0 GiB` 私有提交并不来源于 `KERNEL32!VirtualAlloc` 或模块化舰船/Diorama 内存泄漏，而是 WDDM/D3DKMT 驱动后备提交；`> 16 MiB` mimalloc 分配全部为必需的地形工作图、河流解析与对象网格（`0x84BF1B`、`0x3C1EA8A`、`0xC9F70E`、`0x2F08A2B`、`0x2EFCB02`），不存在单点 `>= 200 MiB` 的无损可回收对象。
3. **叶函数 `0xC988C0` 易失寄存器 `R11D` 陷阱**：
   - 地图重建代码 `0x28B8496..0x28B84DA` 将循环下标保存在易失寄存器 `R11D` 中并跨 `call 0xC988C0` 继续读取！用任何常规 C++ 函数包装 `0xC988C0` 都会破坏 `R11D` 导致地图崩溃或数据损坏，**严禁直接挂钩**。
4. **外交共用查询 `0x9431B0` / `0x943280` -> `0xC097C0` 与 `0x942D10`**：
   - `0x9431B0` 与 `0x943280` 前 16 字节完全相同（区分须校验 `>= 27` 字节）；外层返回假**不能**推出内层 `0xC097C0` 为假；`0x942D10` 两次 `0xC2A690` 调用之间存在 `0x942D81` 虚函数调用，地图两轮查询间亦有哈希写入与对象重置，不满足无副作用消除条件。
5. **Steam `0x3b6cc68` `0x80000`（512 KiB）单包硬上限与 `CJominiFastFileTransfer` 限速**：
   - `CSteamNetContext::NetSendPacket` 在 `0x3b6cc68` 硬检查 `cmp r9d, 0x80000`（`524,288 B`），超限直接拒绝发送；`GetTransferConfig`（`0x3668d60`）的 `ULTRA` 档为 `1,024,000 × 3`，因此在 `0x3668e75`（`cmp ebp, 4`）被强制降级——**绝不可盲目跳过 `0x3668e75` 强开 `1,024,000 B`**！
   - 更关键的是，当 `config->fast_flag != 0` 时引擎创建 `CJominiFastFileTransfer`（`0x4aabd88`），它完全忽略 `filechunksize`/`simultaneouschunks`，硬编码 `0x400`（`1 KiB`）分片（`0x366bcc2`）与每 tick 上限 `256` 片（`0x3667ea0: cmp r8d, 0x100`），叠加 `83.33 ms` 轮询导致硬顶 `~3.07 MB/s`。
6. **Goldberg LAN 模拟器同样走 `CSteamNetContext`（`iface_type == 2`）**：
   - 本地局域网通过 Goldberg 联机时，引擎接口类型仍为 Steam（`2` 而非 `4`），会触发完全相同的 `0x3668e75` 降级与 `0x3b6cc68` `0x80000` 单包限制，设计联机传输优化时须按 Steam 上限约束。
7. **`0x0f9eb50`（`mp_host_gate`）客户端数组锁 `[app+0x590]`**：
   - `0x0f9ebab` 在遍历 `[app+0x568]` 客户端数组前先获取 `[app+0x590]` 锁；任何外部挂钩**绝不可无锁遍历 `[app+0x568]`**，否则存在客户端断线/重连时的 UAF 与竞态崩溃风险。
8. **`0x2de95a0`（`CheckAndDumpOOS`）每同步刻均被调用**：
   - `0x2de95a0` 并非仅在 OOS 时触发，而是每次同步检查都会进入并在 `memcmp == 0` 时于 `0x2de962a` 早退；诊断钩子**必须同时校验 `*(uint8_t*)(mgr + 0xc8) == 0` 且存在实际校验和差异**，否则会误报假 OOS。
9. **开局首日（96 游戏小时）UI 确定性窗口**：
   - 在开局第 1 天即启用 `smart_pace` 或 `gui_update_skip` 会导致异步初始化 UI 命令（如 `CGenerateDnaCommand`）落入不同的 tick 边界从而产生模拟漂移；`pace` 与 `gui_update_fast` 统一强制保留 16 tick（96 游戏小时 = 4 天）满帧宽限期。
10. **前导 AVX VEX 指令入口（如 `0x28A4E40`）**：
    - MinHook 的 HDE64 解码器对部分前导 VEX `vmovss` 重定位存在风险，禁止在未验证蹦床重定位前挂钩此类入口。

---

## 4. 标准化基准与长程验证

### 4.1 五组 120 天基准

[原始汇总表](../RESULTS.md#v041-五组实测)记录 DX11 下的耗时、推进速度、周结算峰值、CPU 周期和模拟校验。[复现指南](BENCHMARKING.md)列出输入、测试窗口与公开脚本的限制。

### 4.2 百年完整战役

[百年稳定性测试与已知差异](../RESULTS.md#百年稳定性测试与已知差异)记录了纯原版 `1.15.3`（`1.557×`，`-24.2%` CPU 周期）与 *Victorian Century*（`1.764×`，节省 `145.7 min`，`-32.6%` CPU 周期）的完整 1836–1936 百年双组对照（全部 `exit=0` 零崩溃）及两组末期分叉情况（百年终点均 `same_sim=FALSE`）。短期 120 天哈希校验一致不能等同于百年长期模拟完全一致。
