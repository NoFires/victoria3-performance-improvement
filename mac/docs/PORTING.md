# 移植进度：与 Windows 版逐项对照

对照对象是上游 `v0.5.0` 的 27 个功能位和 5 项新增优化（清单见 [ARCHITECTURE.md](../../docs/ARCHITECTURE.md) 第 2 节）。**Mac 版没有复现全部功能。** 它保证的是模拟结果与未打补丁的游戏一致，不是功能与 Windows 版相同。

联机功能不在移植范围内，联机时补丁自动走原版。

## 对照表

状态含义：**已覆盖** = 同一处浪费已消除；**部分** = 目标相同，但只做了一部分；**待做** = 有数据支持；**待测** = 还没有在 Mac 上测过占比；**不做** = 理由见备注。

| 上游功能 | 状态 | Mac 版的做法或依据 |
|---|---|---|
| 造船队列 | 已覆盖 | `ship_queue`，另外按商品合并累加 |
| `migration_direct_lookup` | 已覆盖 | `migration_lookup` |
| `copy_slots` | 已覆盖 | `migration_lookup` 不再复制整表，无需复用复制缓冲 |
| `smart_pace` | 部分 | `pace`：无键鼠输入 1.5 秒后把插队渲染的间隔放宽到 50 ms。缺游戏速度与暂停判断、开局宽限期、事件唤醒 |
| `queue_eval_fast`、`invest_priority_fast` | 部分 | `invest`：缓存评分期间 4 个与候选建筑无关的查询。没有队列索引，也没有并行预计算 |
| `pop_set_fast` | 待做 | 上限约 2.3% |
| `migration_commit_fast` | 待做 | 串行提交约占 1.65% |
| `gui_update_skip`、`military_gui_cache` | 待测 | 界面类，需要看主线程 |
| `map_diorama_opt`、`marker_diff_fast` | 待测 | 地图类，需要看主线程 |
| `compact_save` | 待测 | 需要单独测自动存档耗时 |
| `adaptive_pace`、`wait`、`yield_fast_skip` | 待测 | 调度类 |
| `state_trades_fast`、`market_delta_fast`、`goods_price_fast` | 待测 | 经济类 |
| `cnpm_fast` | 待测 | 政治运动评估 |
| `fast_isqrt` | 待测 | 定点数开方 |
| `astar_fast`、`supply_astar_fast` | 暂缓 | 1897 年 2 月窗口约占 1%。战争期可能更高，测过战争存档再定 |
| `modifiers` | 暂缓 | 约 0.5% |
| `pop_qual_fast`、`employment_commit_fast` | 暂缓 | 约 0.12% |
| `diplomacy_fast` | 暂缓 | 低于 0.4% |
| `pricing_grain`、`market_grain`、`construction_grain` | 暂缓 | 试过把所有并行循环统一调细，没有收益。没有逐项试过 |
| `release_short_label` | 不做 | 省的是 MSVC 短字符串的堆分配。标签长 19 字节，libc++ 可以就地存放 |
| 进房重建、编队区域排序、`oos_checksum_fast`、`infra_sync_fix` | 不做 | 联机功能 |
| `V3Scheduler.dll`、`V3Memory.dll` | 不做 | 依赖 Windows CPU Sets、EcoQoS 和 mimalloc 选项 |

占比来自一份 1897 年存档的单个窗口，换时期或换存档会变。

**Mac 版独有**：`goods`（商品读取）、`profession_cap`（职业人数上限）、`unit_number`（部队编号）。它们是在 Mac 上采样发现的热点。

## 顺序

先测再做。每一步都要有前后数据，没有收益就不进默认配置，并把结论写回上表。

1. **扩大采样**：除 1897 年后期存档外，加入同一 Mod 组合的 1836 年开局存档；同时统计模拟线程、工作线程和主线程（界面与渲染）。
2. **`pop_set_fast`**，然后 **`migration_commit_fast`**。
3. **界面与地图**：四项一起采样，只移植占比明显的。
4. **自动存档**：测 `compact_save` 对应的耗时。
5. **经济与政治**：`state_trades_fast`、`market_delta_fast`、`cnpm_fast`。
6. **节流补全**：游戏速度与暂停判断、`adaptive_pace`、`wait`。

## 每项的完成标准

1. 反汇编确认同样的低效在 Mac 版里存在，并记录占比。
2. 纯逻辑部分有离线测试。
3. 游戏内影子校验零偏差，两份测试存档都要跑。
4. 最终存档与原版逐字节一致（只忽略保存时间和文件头校验值）。
5. 开关该功能交替测速，各至少 3 次，数据记入 [MEASUREMENTS.md](MEASUREMENTS.md)。
