# Victoria 3 性能补丁 · Apple Silicon

《维多利亚 3》Steam macOS 版 `1.15.3`（build 27028128，arm64）的原生移植。**没有复现 Windows 版的全部功能**，保证的是模拟结果与未打补丁的游戏一致。

- [FEASIBILITY.md](docs/FEASIBILITY.md)：可行性分析与风险
- [PORTING.md](docs/PORTING.md)：与 Windows 版逐项对照、后续顺序
- [MEASUREMENTS.md](docs/MEASUREMENTS.md)：实测数据
- [SIM_CANDIDATES.md](docs/SIM_CANDIDATES.md)：模拟线程热点的反汇编分析

## 使用

```sh
xcode-select --install          # 只需一次，提供编译器
mac/build.sh                    # 编译到 dist-mac/，并运行离线测试
python3 mac/scripts/play.py --check   # 检查补丁与游戏版本
python3 mac/scripts/play.py     # 带补丁启动游戏（Steam 需已登录）
```

不修改游戏文件，也不改存档格式。直接从 Steam 启动就是原版。Mod 组合沿用官方启动器上次选择的那一套，要更换请先在官方启动器里选好。日志在 `.local/play.log`，出现 `active features=…` 表示已生效。游戏更新后版本不符，启动器会拒绝启动；补丁自身也会再核对一次并停用。

## 功能

| 名称 | 作用 | 是否影响模拟结果 |
|---|---|---|
| `ship_queue` | 造船队列判重由 O(n²) 改为 O(n)，同一次刷新内复用计划，并按商品合并累加 | 否，与原版逐项比对 |
| `invest` | 自治投资评分期间，与候选建筑无关的四个查询每轮只算一次 | 否，与原版逐项比对 |
| `goods` | 读取商品数量时直接看位图，不再每次查询商品数据库 | 否，与原版逐项比对 |
| `migration_lookup` | 移民计算查一个文化的数值时，不再复制整张表 | 否，与原版逐项比对 |
| `profession_cap` | 缓存职业人数上限的对数计算 | 否，与原版逐项比对 |
| `unit_number` | 新部队编号由排序查找改为线性查找 | 否，与原版逐项比对 |
| `pace` | 1.5 秒无键鼠输入时，把 tick 内让渲染插队的间隔由 1 ms 放宽到 50 ms；有输入立即恢复 | 否，只改变出帧时机 |
| `diag` | 按 tick 任务统计墙钟与等待时间，默认关闭 | 否 |

联机时以上功能自动走原版。联机优化不在移植范围内。

| 环境变量 | 含义 |
|---|---|
| `V3PERF_OFF=pace,ship_queue` 或 `all` | 关闭指定功能或全部 |
| `V3PERF_PACE_MS=0..100` | 无操作时的间隔，`0` 关闭，默认 50 |
| `V3PERF_PACE_ALWAYS=1` | 测速用：忽略键鼠输入 |
| `V3PERF_SHADOW=N` | 每 N 次调用让原版同时计算并比对，日志中 `mismatched` 必须为 0 |
| `V3PERF_DIAG=1` | 启用 `diag` |

## 测试

```sh
python3 mac/scripts/bench.py 名称 --save 存档.v3 --days 59 --dylib dist-mac/libv3perf.dylib --env V3PERF_PACE_ALWAYS=1
python3 mac/scripts/compare_runs.py 运行目录A 运行目录B
```

`bench.py` 在 `.local/runs/` 里建独立用户目录，不读写真实存档。`compare_runs.py` 比较两次运行的最终存档，只忽略保存时的真实时间和覆盖它的文件头校验值。

- 同一时间只能跑一个游戏实例。大型 Mod 存档的进程占用可达 14 GB。
- 测速时不要让前后两组的功能之外还有差别。影子校验、后台编译和别的重负载都会改变结果。
- 原版与补丁版交替运行，各跑至少两次。编辑器滚动大段输出也会占用一个核，测速时不要操作电脑。
- `V3PERF_DIAG` 和 `V3PERF_SHADOW` 会启用热路径计数，明显拖慢游戏，不能用于测速。
- 测速期间有人用键鼠会让 `pace` 退回原版，须加 `V3PERF_PACE_ALWAYS=1`。

## 开发要点

- **代码页**：原地改写后无法恢复可执行权限。复制整页、改副本，再用 `mach_vm_remap` 覆盖。
- **入口**：改写 16 字节，搬走 4 条指令。蹦床用 x17 返回，因此入口处若已写入 x16/x17、含字面量加载或 `bc.cond`，`relocate` 会拒绝，整批不安装。
- **符号**：按函数名解析，见 `disasm.py find/show/callers`。全局变量没有稳定名字时用链接地址 `at<T>()`，由 `LC_UUID` 保证版本一致。
- **不要覆盖正在被游戏映射的 dylib**。启动器和 `bench.py` 都先复制一份再注入。
- **找热点先用 `diag` 看单 tick 最坏值**，再对准那几天用 `bench.py --start … --sample` 采样。平均采样漏掉过占一半时间的投资尖峰。
- **评分类只读阶段用 `frozen_memo.hpp` 做共享记忆**：每个阶段一个代号，槽位每代只认领一次，阶段重叠时自动停用。
- **原版退出时会以 -11 结束**（`mutex lock failed`），与补丁无关。判断成败看目标日期和存档。
- **`-debug_mode` 的自动存档是明文** `SAV0100`，不是 ZIP。
