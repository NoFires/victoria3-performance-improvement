# macOS arm64 模拟优化候选评估

基准：Steam macOS arm64 `1.15.3`（默认链接基址 `0x100000000`，造船队列已启用），1897-02 实测采样 40 秒（每线程 `13,089` 样本；模拟主线程 `Network/Session thread`，8 个常规工作线程 `Task_P_N 1..2`、`Task_N 3..8`）。
注：并行 `CJominiTickTask` 在主线程领完分片后会退回外层 `ExecuteTickTask -> PdxParallelForImpl` 等待工作线程收尾（合计 `1,906` 样本 = `14.56%`，栈上无 `CTickTask_*` 帧），因此真实墙钟耗时须结合最慢工作线程核定。所有挂钩入口首 4 条指令均已核实无页内短跳与字面量加载，可由 `v3mac::relocate` 安全重定位。

> **后续更正**
> - 第 8 项的结论不成立。采样窗口里没有投资尖峰，`HandleAutonomousInvestment` 实际造成了 2 月 11 日、3 月 7–8 日、3 月 29 日和 4 月 22 日的多秒停顿，已由 `invest` 与 `goods` 处理。
> - 第 3 项中 `[building + 0x38]` 不是建筑等级，而是经常超过 4096 的整数（用途疑似员工数）。按 4096 项下标缓存会漏掉 43% 的调用，现改为散列缓存。
> - 第 1 项（阶段 A）、第 3 项、第 4 项的部队编号已实现。

## 收益/风险排序总表

| 排名 | 候选任务 / 模块 | 主线程直显 (串行/并行/锁等) | 工作线程总样本 (单线程峰值) | 墙钟收益上限 | 风险 | 结论（对应上游模块） |
|---:|---|---:|---:|---:|---|---|
| **1** | `CTickTask_ProcessEconomicMigration` | `2.40%` (`1.65%` / `0.75%` / `0%`) | `1,549` (`1,006` = `7.69%`) | **`3.30%–4.75%`** (零拷贝)<br>**`5.17%–7.45%`** (含分布缓存) | **极低** (零拷贝)<br>中 (分布缓存) | **最优先做**：先挂 `GetValueOr` 零拷贝借用（`migration_direct_lookup`），再评估 `migration_commit_fast` |
| **2** | 政治运动与利益集团人口集合 | `2.83%` (`2.83%` / `0%` / `0%`) | `0` (`0`) | **`2.31%`**（删元素自耗时，与第 1/3 项部分重叠） | **低–中** | **值得移植**（`pop_set_fast`，注意 arm64 结构体偏移已变） |
| **3** | `CTickTask_UpdateEmployment` | `4.63%` (`3.11%` / `1.52%` / `0%`) | `1,647` (`223` = `1.70%`) | **`0.58%–0.67%`** (`iLog2` 表)<br>`0.12%` (`pop_qual_fast`) | **极低** (`iLog2` 表) | **仅做 `CalculateMaxPopsPerProfession` 查表**；上游 `pop_qual_fast` / `employment_commit_fast` **不值得做** |
| **4** | `CTickTask_UpdateAI` | `5.55%` (`3.98%` / `1.06%` / `0.50%`) | `1,529` (`205` = `1.57%`) | **`1.04%`** (番号生成)<br>**`1.86%`** (战力重算)<br>`<0.40%` (上游 AI 项) | **低** (番号)<br>中–高 (战力) | **上游 `astar`/`supply_astar`/`diplomacy_fast` 在此不值得做**；新增串行 `GenerateUnitNumber` `O(N)` 改造**值得做** |
| **5** | `CTickTask_MoveFormations` | `2.52%` (`2.51%` / `0.02%` / `0%`) | `0` (`0`) | **`0.94%`** (局内 `1.24%`) | 中 (外层缓存)<br>高 (完整双 A*) | **暂缓（P3）**：完整 863 行 `supply_astar_fast` **不值得移植**；仅可在证实高命中后挂外层路线缓存 |
| **6** | `CTickTask_PrepareNavyAIData` | `2.59%` (`0.18%` / `2.41%` / `0%`) | `185` (`56` = `0.43%`) | **`0.91%`** (`astar_fast`，局内 `1.01%`) | **高** | **不值得做**：上游 `astar_fast` 需复刻大量图/外交偏移，收益低于 5% 交换噪声阈值 |
| **7** | `CTickTask_RecalculateModifierNodes` | `4.48%` (`0.30%` / `3.38%` / `0.80%`) | `2,986` (`410` = `3.13%`) | **`0.51%`** (全局 `0.63%`) | 低 | **不值得做**：上游 `modifiers` 仅缩减 `WaitImpl` 长尾等待（仅占 `0.51%`），不减少计算量 |
| **8** | `CTickTask_HandleAutonomousInvestment` | `3.23%` (`1.38%` / `1.29%` / `0.56%`) | `882` (`179` = `1.37%`) | **`0.06%–0.20%`** (`queue_eval`)<br>**`0.78%`** (`invest_priority`) | **极高** | **明确不做**：`FirstQueueValidationPass` 仅 8 样本；Wave 3 需伪造 Mach-O TLV 事务槽位，风险极高 |

---

## 1. `CTickTask_ProcessEconomicMigration`（显示 2.4%，含长尾等待实占 `>= 9.3%`）

- **(a) 耗时分解**：主线程直显 `314` 样本（`2.40%`）：串行提交 `NMigration::DoMigration` `216`（`1.65%`，其中 `ModifyPop -> MergePopsImpl` 占 `196`，含第 2 项人口集合删除 `103` = `0.79%`）；主线程并行窃取 `98`（`0.75%`）。8 个工作线程共 `1,549` 样本（`11.83%` 单核），但**负载极端倾斜**：`Task_N 5 = 1,006`（`7.69%`）、`Task_P_N 1 = 436`（`3.33%`），其余 6 线程仅 `1..76`，导致主线程在外层 `ExecuteTickTask` 至少空等 `1006 - 98 = 908` 样本（`6.94%`）。工作线程内部：`GetValueOr -> CopyOther -> EmplaceOrUpdateWithHashImpl` 占 **`664` 样本（`42.9%` 并行工作量）**；`CalcMigrationDistribution` 占 `377` 工作线程 + `40` 主线程样本（含 `__stable_sort` `298`、`CalcMigrationPullVacancyMult` `231`）。
- **(b)(c) 反汇编与算法浪费**：
  1. **为读单键整表深拷贝并逐项重哈希**（`0x100c4ae64`、`0x100c4b028`）：全二进制仅 `0x100c44e94` 内 `0x100c45c50`、`0x100c46090` 两处调用 `CPdxHashMapBase<..., TPdxRef<CCountry>, CPdxUnorderedMap<TPdxRef<CCulture>, int>>::GetValueOr`（sret `x8 = sp + 0x210`）。命中后 `GetValueOr` 调 `CopyOther`（`0x100c4af68`/`0x100c4afac`），堆分配新桶（`0x100c4b0a0`）并循环逐项算 FNV-1a 调 `EmplaceOrUpdateWithHashImpl`（`0x100c4b0c4..0x100c4b118`）；返回后调用方内联查找单个文化（`0x100c45c54..0x100c45d14`、`0x100c46094..0x100c4614c`），读出 4 字节整数后**立即通过 `allocator->vtable[+0x18]` 释放整张表**（`0x100c45d38..0x100c45d48`、`0x100c46170..0x100c46180`）。
  2. **并行分块过粗**：`Prepare`（`0x100c4499c`）在 `0x100c449d8` 按迁移区领袖（市场）生成单层任务，英/俄等大市场独占单线程。
  3. **排序前未剪枝与重复查表**：`CalcMigrationDistribution`（`0x100c4e718`）在 `w19 >= 0x81` 时每次调 `operator new`（`0x100c4e864..0x100c4e884`），先对全部候选州 `__stable_sort`（`0x100c4e910`），排序后才在 `0x100c4e994..0x100c4e9a8` 丢弃吸引力 `<=` 来源州的州。
- **(d) 挂钩方案、读写状态与影子校验**：
  - **阶段 A（必做）**：挂钩 `GetValueOr`（`0x100c4ae64`）。仅当返回地址为 `0x100c45c54` 或 `0x100c46094` 时，只读外层表 `[x0]`（`buckets +0x00`、`mask +0x0c`、`max_dist +0x10`、步长 `0x30`，见 `0x100c4aeb4..0x100c4af20`）、国家键 `[x1]` 与兜底表 `[x2]`，将命中的内层表（`entry + 0x10`：`buckets +0x00`、`count +0x08`、`mask +0x0c`、`max_dist +0x10`、`load_factor +0x14`，步长 `0xc`，见 `0x100c4af4c..0x100c4af60` 与 `0x100c4b040..0x100c4b0ac`）浅拷贝至 sret `[x8]`，并将 `[x8 + 0x18]` 设为 `vtable[+0x18]` 为空 `ret` 的静态只读 `NoopAllocator`。**零堆分配、零拷贝、零全局/TLS 状态、逐位一致**。影子校验：额外调原生 `GetValueOr` 写入临时表，核对 `count/mask/max_dist` 及全部有效槽位的 `(culture_id, value)` 完全一致。
  - **阶段 B（可选）**：挂钩 `CalcMigrationDistribution`（`0x100c4e718`），复用 TLS 排序缓冲、将 `dst_pull <= src_pull` 过滤前移并在单次市场遍历内缓存 `(dst_state, culture)` 评分；写 `*total_out`（`[x5]`）与 `dst_shares`（`[x6]`，`16 B` 元素）。影子校验：保存快路径输出后清零 `*x5` 与 `[x6 + 0xc]`，调原生函数并 `memcmp` 全部输出项。
- **(e) 墙钟收益上限**：长尾线程直接阻塞主线程，削减长尾 `42.9%` 的整表拷贝开销最多可省 **`3.30%–4.75%`** 墙钟（按 `Task_N 5` 单核 `7.69%` 至双长尾 `11.08%` 折算）；叠加阶段 B（占并行 `24.3%`）合计上限 **`5.17%–7.45%`**（串行段的 `0.79%` 计入第 2 项，不重复计）。

## 2. `CPoliticalMovement::TryRemoveSupportingPop` 与利益集团人口集合

- **(a) 耗时分解**：**100% 位于主线程串行段**（工作线程 `0` 样本），4 个函数共 `371` 样本（`2.83%`），其中删除占 **`302` 样本（`2.31%`，全为自耗时）**：`CPoliticalMovement::TryRemoveSupportingPop` `202`（`1.54%`）、`CInterestGroup::TryRemoveMemberPop` `100`（`0.76%`）；添加 `TryAddSupportingPop` `48`（`0.37%`）、`TryAddMemberPop` `21`（`0.16%`）。删除耗时来自 `UpdateEmployment`（`0.83%`）、`ProcessEconomicMigration`（`0.79%`）、`MergeSmallPops`（`0.31%`）、`DissolveMicroPops`（`0.21%`）及其他（`0.17%`）。
- **(b)(c) 反汇编与算法浪费**：
  - `CPoliticalMovement::TryRemoveSupportingPop`（`0x100a17cc8`）与 `CInterestGroup::TryRemoveMemberPop`（`0x100d7e870`）先在 Robin-Hood 哈希集（`8 B` 桶 `{u8 dist, u32 pop_id}`）做 `O(1)` 存在性检查，命中后却对紧凑 `uint32_t` 数组做**无早退的全量 `O(N)` 线性扫描 + 尾交换**（运动：`0x100a17dac..0x100a17dd0`；利益集团：`0x100d7e964..0x100d7e988`），随后**第二次哈希探测同一张表**执行后移删除（`0x100a17df8..0x100a17eb8`、`0x100d7e9b0..0x100d7ea70`）。
  - **已核实 arm64 偏移（与 Win64 不同）**：`pop_id` 位于 `[pop + 0x08]`（`0x100a17cc8`）；政治运动哈希集 `buckets +0xf8`、`count +0x100`、`mask +0x104`、`max_dist +0x108`，数组 `data +0x158`、`cap +0x160`、`len +0x164`（`0x100a17d08..0x100a17eb8`，`0x100a17b14`）；利益集团自句柄 `+0x08`，哈希集 `buckets +0x30`、`count +0x38`、`mask +0x3c`、`max_dist +0x40`，数组 `data +0x1b0`、`cap +0x1b8`、`len +0x1bc`，脏计数位于 `Access(&self_ref)`（`0x100363074`）返回对象 `+0x2d8`（`0x100d7e8c0..0x100d7eaa0`）。
- **(d) 挂钩方案、读写状态与影子校验**：挂钩 `0x100a17cc8`、`0x100a17a00`、`0x100d7e870`、`0x100d7e650`（上游 `pop_set_fast`）。用自旋/读写叶级锁维护 `obj -> (id_lo, data_ptr, len, FlatMap<pop_id, idx>)`：`TryAdd*` 调原生后增量登记尾下标；`TryRemove*` 仅探测一次哈希桶，校验 `(id_lo, data_ptr, len)` 与 `data[idx] == pop_id`（失配即按当前数组重建或回退原生），`O(1)` 执行 `data[idx] = data[--len]`、原位删除该哈希桶，并对利益集团按 `0x100d7ea74..0x100d7eaa0` 触发 `IncreaseCounter(+0x2d8, 0)`。因 `TryAdd*` 保证元素唯一，`O(1)` 尾交换与原生全扫后的数组顺序完全一致。影子校验：删除前备份数组与哈希桶，先跑快路径再还原跑原生，逐字节比对 `len`、数组内容、`count` 及全部哈希桶。
- **(e) 墙钟收益上限**：**`2.31%`**（`302 / 13,089` 纯主线程串行自耗时；与第 1、3 项串行提交重叠部分不重复累加）。

## 3. `CTickTask_UpdateEmployment`（主线程 4.63%，工作线程 1,647 样本）

- **(a) 耗时分解**：主线程 `606` 样本（`4.63%`）：串行 `Prepare`（`0x1008be770`）`12` + 串行提交 `CEmploymentHelper::Execute`（`0x1002392a4 -> CState::ModifyPop`）`395`（`3.02%`，其中 `130` = `0.99%` 已属第 2 项人口集合，`AddDeadObject` 占 `66`，而上游 `pop_qual_fast` 目标 `CPop::MergePopsUpdateQualifications` `0x100a3b208` **仅 `16` 样本 = `0.12%`**，全局亦仅 `0.37%`）；主线程并行窃取 `199`（`1.52%`）。8 个工作线程共 `1,647` 样本且极均衡（`176..223`，峰值 `1.70%`），全部在 `CollectState`（`0x100233d8c`）`-> CollectTransfers`（`0x100235518`）。其中 **`CBuilding::CalculateMaxPopsPerProfession() const`（`0x1005f6ea4`）占 `76` 主线程 + `654` 工作线程 = `730` 样本（并行段的 `39.5%`）**，几乎全耗在 `iLog2(fixed_int64)`（`0x1052c59b8`，`75 + 637 = 712` 自耗时）。
- **(b)(c) 反汇编与算法浪费**：
  1. **内层循环重复调用千项级数 `iLog2`**：`CollectTransfers` 在候选员工内层循环 `0x100235b78`（及 `0x100236850`）对同一建筑 `[x21 + 0x30]` 反复调用 `CalculateMaxPopsPerProfession`（`0x1005f6ea4`）。该函数仅读三个整数：建筑等级 `int64_t [x0 + 0x38]`（`0x1005f6ebc`）、全局底数 `int32_t [0x106dd71f8]`（`0x1005f6ed4..0x1005f6edc`）和下限 `int32_t [0x106dd71e0]`（`0x1005f6fd0..0x1005f6fd8`），却每次调用两遍 `logx -> iLog2`（含在 `0x1005f6eec` 对全局常量重复算对数），而 `iLog2` 内部执行逾 1,000 项的定点幂级数与 `sdiv` 循环（`0x1052c5b48..0x1052c5d08`）。
  2. `CPopManager::AddDeadObject`（`0x100a443c0`）在 `0x100a447ec`、`0x100a44914` 需保序 `memmove`（上游 `pop_remove_sse2` 已证实负收益淘汰）。
- **(d) 挂钩方案、读写状态与影子校验**：**放弃上游 `pop_qual_fast` 与 `employment_commit_fast`**；改为单点挂钩纯函数 `CBuilding::CalculateMaxPopsPerProfession() const`（`0x1005f6ea4`）。只读 `[x0 + 0x38]`、`[0x106dd71f8]`、`[0x106dd71e0]`，无任何游戏状态写入：对 `0 <= level < 4096` 用无锁原子定长表缓存首次调用原生函数所得 `int32_t`（两项全局 define 变化时清空，超界回退原生），天然逐位一致。影子校验：每次命中同时调原生 `0x1005f6ea4` 比对返回值 `w0`。
- **(e) 墙钟收益上限**：并行段 9 线程均衡分担，消除 `CalculateMaxPopsPerProfession` 可省 **`0.58%–0.67%`** 墙钟（主线程窃取 `76 / 13,089 = 0.58%` 至最慢工作线程同比例缩减 `223 × 39.5% / 13,089 = 0.67%`；串行段的 `0.99%` 已计入第 2 项）。

## 4. `CTickTask_UpdateAI`（主线程 5.55%，工作线程 1,529 样本）

- **(a) 耗时分解**：主线程 `726` 样本（`5.55%`）：`CRenderFrameIfNeeded` 渲染锁等待 `66`（`0.50%`）；并行目标窃取 `139`（`1.06%`，8 工作线程均衡分担 `1,529` 样本 = 各 `181..205`，峰值 `1.57%`，分散在 `CJominiTrigger`/`CJominiScriptValue` 脚本求值）；**串行命令提交 `521`（`3.98%`）**，核心热点是 **`CSpawnUnitTypeCommand::InternalExecute` `378`（`2.89%`）**：其中 `CMilitaryFormation::AddCachedUnit -> UpdateCachedPowerProjection` 占 `243`（`1.86%`），**`CCombatUnitManager::GenerateUnitNumber` 占 `136`（`1.04%`）**。而**上游 4 项 AI 优化目标在 `UpdateAI` 内合计不足 `0.40%`**（`FindPath` `26`、`SupplyRoute` `10`、`DiplomaticAction` `15`、`CalcLength` `1` 样本，工作线程 `0`）。
- **(b)(c) 反汇编与算法浪费**：
  1. **每次造兵全量拷贝并 `O(N log N)` 排序寻找最小缺号**：`CreateCombatUnit`（`0x1006553ec`）调 `GenerateUnitNumber`（`0x100655878`），读取所属国 `[x1 + 0x48]` 的全部单位列表 `[country + 0x3b0]`（长度 `+0x3bc`，`0x1006558b0..0x100655904`），每次堆分配数组（`0x1006558e0`）收集各单位在组件表 `[0x106c66498]`（页 `id[23:10]` `+0x18`，槽 `(id & 0x3ff) * 0x60`，`0x100655974..0x1006559dc`）中的 32 位番号，`>= 129` 项时再 `operator new` 排序缓冲（`0x100655a88`），调用 `std::__stable_sort<int*>`（`0x100655ae8`，占 `90` 样本 = `0.69%`）与去重后线性找首个 `unique[i] > i + 1`（`0x100655b90..0x100655ba8`），写入新单位番号槽（`0x100655c3c`）。连造 `K` 兵即 `O(K·N log N)`。
  2. **逐兵全编队重算战力与空提示字符串构造**：`AddCachedUnit`（`0x100bdacd0`）每次向 `[formation + 0x50/+0x5c]` 追加新兵后立即调 `UpdateCachedPowerProjection`（`0x100bc6550`），尽管新兵人力 `[unit + 0x18] == 0` 会被 `0x100bc6620..0x100bc6628` 直接跳过，仍对编队既有 `M` 个单位重跑 `CalcPowerProjection`（`0x10065c984`）`-> GetModifierValueImpl`（`0x1006591f4`）；后者在 `CString* x3 == nullptr`（`0x10065923c`）时仍每次构造/销毁 `CString`（`0x1006594e0..0x1006594f0`）并每单位重复算两遍后勤中心威望商品占比 `CalcTotalPrestigeGoodCostFraction`（`0x1006592ec`，占 `0.76%`）。
- **(d) 挂钩方案、读写状态与影子校验**：
  - **上游 `diplomacy_fast`/`astar_fast`/`supply_astar_fast`/`fast_isqrt` 对本任务不值得移植**。
  - **新增优先项**：挂钩 `CCombatUnitManager::GenerateUnitNumber`（`0x100655878`）。只读 `[unit + 0x08/+0x48]`、`[country + 0x3b0/+0x3bc]` 与组件表 `[0x106c66498]`，用 TLS 位图在 `O(N)` 零堆分配下标记 `[1, N + 2]` 已用正番号（若遇 `<= 0` 值则单独去重计数偏移下标以严格等价原生 `sort + unique` 比较 `val > idx + 1`），仅写新单位的 `int32_t` 番号槽。影子校验：算出番号后调原生 `0x100655878`，核对组件槽写回值完全相等。
  - **次选进阶项**：在 `UpdateCachedPowerProjection`（`0x100bc6550`）作用域内缓存同编队后勤中心的 `CalcTotalPrestigeGoodCostFraction` 或对连续 `manpower == 0` 追加跳过重复全扫（需校验修正与人力未变，风险高于番号生成；影子校验对比 `[formation + 0x18..0x38]` 4 个 `int64_t`）。
- **(e) 墙钟收益上限**：`GenerateUnitNumber` 上限 **`1.04%`**（`136 / 13,089`）；`UpdateCachedPowerProjection` 上限 **`1.86%`**（`243 / 13,089`；串行造兵合计上限 `2.83%`）。上游 AI 诸项在 `UpdateAI` 内上限 **`< 0.40%`**。

## 5. `CTickTask_MoveFormations`（主线程 2.52%，工作线程 0 — 暂缓 P3）

- **(a) 耗时分解**：主线程全串行 `330` 样本（`2.52%`），工作线程 `0`：(1) `FindSupplyRoutePath`（`0x1007a94cc`）`-> FindPathLandAndNaval`（`0x1007a6eb0`）占 `123`（`0.94%`，全对局主线程共 `162` = `1.24%`）；(2) 舰队汇合 `NShipTransfer::TransferShips`（`0x100909178`）占 `92`（`0.70%`），其中 `CBuilding::RemoveAllAssignmentsForShip`（`0x1005f8784`）自耗时 `45`（`0.34%`）、`CBuilding::UpdateShipAssignmentsSize`（`0x1005f13e8`）自耗时 `43`（`0.33%`）；(3) `OnFleetDockedStatusChanged` `54`（`0.41%`，**已由 `ship_queue` 挂钩优化**）。
- **(b)(c) 反汇编与算法浪费**：
  1. **逐次堆分配与重复寻路**：`FindSupplyRoutePath`（`0x1007a94cc`）每次在栈上新建通行哈希表 `[x29 - 0x70]` 与 `CFormationPathfinder`（`0x1007a9500..0x1007a9554`），跑完双生 A* 后立即在 `0x1007a96bc..0x1007a9764` 释放 4 个寻路堆数组（`[sp + 0x38/+0x50/+0x68/+0x80]`）与哈希表，且同轮相同起止点重复重算。
  2. **逐舰双遍线性扫槽**：`TransferShips` 逐舰循环（`0x1009094c4..0x100909520`）每转一艘船都对建筑槽位 `[building + 0xb0/+0xbc]` 扫两遍 `O(slots)`（`0x1005f879c..0x1005f87c4` 清槽并递减 `+0xc8`；`0x1005f14c8..0x1005f14e8` 又全扫重数非 `-1` 槽位写回 `+0xc8`）。
- **(d) 挂钩方案、读写状态与影子校验**：完整移植 863 行上游 `supply_astar_fast`（`0x1007a6eb0`）需复刻图节点与战争通行细节，风险偏高。低风险替代是仅在无状态变更的移动查询段挂外层 `FindSupplyRoutePath`（`0x1007a94cc`）：只读 `CCountry`（`x0`）、起止 `STravelPosition`（`x1`/`x2`），未命中调原生并缓存返回的 `bool` 与 `SPath`（`x3`：首尾节点 `+0x00..+0x3f`、`80 B` 路径段数组 `data +0x40` / `len +0x4c`，见 `0x1007a7464..0x1007a7714`）；一旦触发 `OnFormationTravelFinished` 等写操作即失效。影子校验：命中时另以空白临时 `SPath` 调原生 `0x1007a94cc`，比对返回值、`+0x00..+0x3f` 及全部 `80 B` 路径段。
- **(e) 墙钟收益上限**：补给寻路在 `MoveFormations` 内上限 **`0.94%`**（全对局主线程上限 **`1.24%`**）；舰船槽扫描上限 **`0.67%`**。当前占比偏低，**完整 `supply_astar_fast` 不值得移植，外层缓存列为 P3 暂缓**。

## 6. `CTickTask_PrepareNavyAIData`（主线程 2.59%，工作线程 185 样本 — 不值得做）

- **(a) 耗时分解**：主线程 `339` 样本（`2.59%`：串行 `Prepare` `24` + 并行体 `315`），12 个工作线程合计仅 `185` 样本（单线程峰值 `56`）。内部 `CNavyAI::UpdateFleetMissions`（主线程 `278`、工作线程 `164`）分为：`CPathfinder::FindPathImpl`（`0x1007a635c`）主线程 `116`（`0.89%`，全对局 `1.01%`）、`NShipStats::CalcValue` `123`（`0.94%`）、`NMilitaryReachUtils::CollectFriendlyPortCountries`（`0x100be28b8`）`48`（`0.37%`，全对局 `0.71%`）。
- **(b)(c) 反汇编与算法浪费**：`Prepare`（`0x1012bfdec`）筛选当刻命中目标 `0x16`/`0x26` 的国家（`0x1012c0028..0x1012c0064`），在 `0x1012c0264` **按国（`CNavyAI*`）并行分派**（`0x1012c0c10`）；海军大国的单次 `UpdateFleetMissions`（`0x1012c0d80`）独占主线程 `315` 样本而其余核心空转。内部 `FindPathImpl` 每次重做二叉堆与定点距离（`0x1007a64c0..0x1007a6560`）；`CollectFriendlyPortCountries` 对同国反复查军事通行与集团成员并做 `O(K²)` 线性判重（`0x100be29f0..0x100be2a00`、`0x100be2bd4..0x100be2be4`）。
- **(d) 挂钩方案、读写状态与影子校验**：外部无法将 `CNavyAI` 改拆为按舰队并行（涉及内部成员写与随机数序列）。上游 `astar_fast` 挂钩 `FindPathImpl`（`0x1007a635c`），读图节点/通行虚函数、写寻路器内部开放集 `[x20 + 0x38/+0x50/+0x68/+0x80]`（影子校验需备份寻路状态或在外层 `FindPath` 对比生成的 `SPath` 段序列）；或挂 `CollectFriendlyPortCountries`（`0x100be28b8`）在只读 `PrepareNavyAIData` 内按 `[country + 0x18]` TLS 缓存输出的 `TPdxRef<CCountry>` 数组 `[x1 + 0x00/+0x0c]`（影子校验对比输出长度与全部 4B 句柄）。
- **(e) 墙钟收益上限**：`astar_fast` 在本任务上限 **`0.91%`**（全对局 **`1.01%`**）；友好港口缓存本任务上限 **`0.37%`**（全对局 `0.71%`）。收益低于本机 5% 交换噪声而 `astar_fast` 偏移耦合面大，**不值得做**。

## 7. `CTickTask_RecalculateModifierNodes`（主线程 4.48%，工作线程 2,986 样本 — 不值得做）

- **(a) 耗时分解**：主线程 `587` 样本（`4.48%`）：并行窃取执行 `CModifierNodeBase::Update` `371`（`2.83%`）、`CRenderFrameIfNeeded` 渲染锁等待 `105`（`0.80%`）、串行整理 `39`（`0.30%`）、**`CStealTask::WaitImpl` 等待工作线程收尾仅 `67` 样本（`0.51%`：自旋 `51` + 让核 `16`；全进程 `UpdateModifiers` 亦仅 `0.63%`）**。8 个工作线程共 `2,986` 样本且已相当均衡（`256..410`），主要在 `CObjectModifier::Clear`（`0x100545e74`，`151 + 1,218`）与 `CModifierData::AddAllEntriesWithMask`（`0x103298e54`，`118 + 951`）。
- **(b)(c) 反汇编与算法浪费**：`Execute`（`0x1011934f0`）`-> UpdateNodesByCategory`（`0x100c99bc0`）`-> PdxParallelForOverArraySafeRandom`（`0x100c9ab08`）调 `CPdxParallelForDescriptor`（`0x10531d964`），将 `32 B` 描述符 `+0x18` 的 `grain` 设为 `((end - begin) / workers) / 3`（`0x10531d9f4..0x10531da34`）后交 `PdxParallelForImpl`（`0x100c9ad84`）；`CObjectModifier::Clear` 按 `0x18 B` 步长扫 `[x0 + 0x10]` 并每次写回 `[x19 + 0x18]`（`0x100545ea0..0x100545ecc`），属 9 核并行下的线性访存，无算法级膨胀。
- **(d) 挂钩方案、读写状态与影子校验**：上游 `modifiers` 挂钩 `PdxParallelForImpl`（`0x100c9ad84`），只读 `Desc` `[x0]`（`+0x0c` begin、`+0x10` end、`+0x14` workers、`+0x18` grain、`+0x1c` mode），在栈副本上将 `grain` 减半后转发原生函数，不直接改写游戏对象（原版按原始下标派生随机种子，影子校验通过对比整批目标节点更新后的修正表或 120 日模拟哈希验证）。
- **(e) 墙钟收益上限**：调小 `grain` 不减少总 CPU 计算量（`3,357` 样本），最多只能消除 `WaitImpl` 长尾等待——硬上限仅 **`0.51%`（全局 `0.63%`）**（`0.80%` 渲染锁等待须由渲染节流解决），**不值得做**。

## 8. `CTickTask_HandleAutonomousInvestment`（主线程 3.23%，工作线程 882 样本 — 明确不做）

- **(a) 耗时分解**：主线程 `423` 样本（`3.23%`）：`SetPotentialPrivateInvestmentPriorities`（`0x10125ee74`）并行窃取 `181`（`1.38%`）、`WaitImpl` 等待 `40`（`0.31%`：自旋 `12` + 让核 `28`）、单任务串行分支 `63`（`0.48%`）、`CRenderFrameIfNeeded` 渲染锁等待 `73`（`0.56%`）、入队与 `CCountry::UpdateQueues`（`0x10047b1f8`）等串行收尾 `66`（`0.50%`，其中 **`FirstQueueValidationPass` `0x10047b510` 仅 `8` 样本 = `0.06%`**）。8 个工作线程共 `882` 样本（`57..179`），分散在 `PredictBuildingProductionBalanceChange`（`0x1009c171c`，`260`）、`CanAppendToQueue`（`0x100423a5c`，`140`，其中 **`CountValidLevels` 全对局仅 `15` 主线程 + `41` 工作线程样本**）、`CGoodsPool::Get`（`110`）、触发器与耕地计算。
- **(b)(c) 反汇编与算法浪费**：
  1. 上游 `queue_eval_fast` 针对的 `CConstructionQueue::CountValidLevels`（`0x10041ece8`）在 arm64 中优先查按州哈希表 `[x20 + 0x28/+0x34]`（`0x10041ed94..0x10041ee28`），仅未命中才按 `0x48 B` 步长扫 `[x20 + 0x50/+0x5c]`（`0x10041eea4..0x10041eef0`）；1897 常规档队列短，线性退化未触发瓶颈。
  2. 上游 Wave 3 `invest_priority_fast` 针对的 `UpdatePriorityAndState::$_0::operator()`（`0x101249fc8`）逐州循环（`[country + 0xd10/+0xd1c]`，`0x101249ff8..0x10124a080`）外层已由 `SetPotentialPrivateInvestmentPriorities`（`0x10125ef7c`）按 `0x90 B` 候选对象（`0x10125efe4`）并发跑在 8 个工作线程上，仅 `CalcNumTasks() == 1`（`0x10125efa0`）时串行。
- **(d) 挂钩方案、读写状态与影子校验**：`queue_eval_fast` 需同时挂 `0x10047b510`、`0x10041ece8`、`0x10041f7b4`、`0x100423a5c` 等 7 处入口跟踪 `[element + 0x40]` 有效字节翻转（`0x10047b754`），影子校验对比返回值与校验结构；Wave 3 需挂 `0x101249fc8`，克隆 `0x90 B` 候选对象、剥离串行 PRNG，并在自建助手线程上复制 macOS Mach-O `_tlv_get_addr` 事务 TLS 上下文后写回最佳州 `[cand + 0x08/+0x38..+0x81]`（`0x10124a034..0x10124a060`），影子校验以克隆副本串行跑原生比对逐州评分与最终候选槽。
- **(e) 墙钟收益上限**：`queue_eval_fast` 在 `FirstQueueValidationPass` 内上限仅 **`0.06%`**（含全局 `CountValidLevels` 亦 **`<= 0.20%`**）；Wave 3 可压缩的主线程墙钟（`WaitImpl` `0.31%` + 单项串行 `0.47%`）上限仅 **`<= 0.78%`**。两者维护与失步/TLS 风险远大于收益，**明确不做**。
