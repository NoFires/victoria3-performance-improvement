# 基准测试与复现

**简体中文** | [English](en/BENCHMARKING.md)

[测试结果](RESULTS.md) · [构建与部署](CONTRIBUTING.md) · [返回首页](../README.md)

## 用自己的存档跑一组对照

自选存档无需历史场景的 `warm/` 目录。先按[贡献指南](CONTRIBUTING.md)构建并部署标准版，保留与安装文件匹配的 `dist/`。关闭游戏并保持 Steam 运行。使用与存档匹配的 Mod 播放集启动过一次游戏后，确认游戏用户目录中有 `pdx_settings.json` 和 `content_load.json`。在仓库根目录运行以下命令，替换尖括号内的占位符。

```powershell
$game = '<Victoria 3>'
$save = '<path-to-save.v3>'
python -B scripts/benchmark.py base  --game-dir "$game" --save "$save"
python -B scripts/benchmark.py tuned --game-dir "$game" --save "$save"
python -B scripts/compare.py ".local/<base_run>" ".local/<tuned_run>"
```

- 基准回放与 `tests.bootstrap`、`tests.chain` 分开运行。两项测试会短暂启动同名的 `victoria3.exe` 测试进程。出现 `overlap.txt` 时保留标记并废弃该轮，等测试退出后重新计时。
- `--game-dir` 接受游戏根目录、`binaries` 或 `victoria3.exe`。脚本默认读取 Windows 文档目录下的游戏设置。可在两组命令中指定同一 `--user-dir "<Victoria 3 user directory>"` 或加上 `--visible` 显示窗口。运行中不要操作游戏。自选存档不能与固定场景参数混用。
- 安装补丁后，两组都会对照 `dist/` 逐个校验文件的 SHA-256。新版将许可声明嵌入 `Play.exe`，共校验六个文件。旧版另有 `V3Performance/MinHook-LICENSE.txt`，安装目录与 `dist/` 中的这份文件也必须匹配。`scripts/compare.py` 可读取这两种历史记录。若原版组也安装了补丁，两轮的文件清单和哈希必须一致。
- `--save` 支持含有效日期的 `SAV0100` 文本存档和 `SAV0103` 二进制存档。脚本在独立目录内复制存档、设置和播放集，直接读取已安装的 Mod。工作区与输入目录应分开。两组按顺序运行，复用独立着色器缓存。准备输入及启动前会检查安装文件和 `.launch_armed`，发现待用凭证就中止并保留凭证。工作区锁不约束 `Play.exe`，测试期间请勿同时启动游戏。自选档两组都须保留 `run.json` 的 `error_log_sha256` 清单及对应日志。
- 从存档日期的下月 1 日起计时 120 个游戏日，每年 365 天。测量结束后继续运行至下一个半年自动存档日的次日，以便校验状态。比如 1843 年 1 月档从 2 月 1 日计到 6 月 1 日，比较 7 月 1 日的存档。
- 固定档和自选档都核对 DLC 清单与实际挂载。固定档还须逐项匹配实际加载的全部 Mod 名称和顺序，多载、漏载或乱序均拒绝比较。每轮调试日志中应有且仅有一段由 `DLC:` 开始、到 `Mod:` 结束的清单。两行紧邻表示明确的空清单。缺失、重复、截断或混入非法行都会使比较失败。`dlc` 列出清单中的描述文件，`mounted_dlc` 只记录游戏目录下由 `Mounted Data` 确认的 DLC 子目录。缺少游戏挂载证据、出现商店查询错误或两轮挂载不同，均不能据此报告提速。
- 排查清单与挂载不一致时，先看同一轮的 `debug*.log` 和归档的启动片段。1.15.3 的单机回放中，18 个描述文件可以只对应 2 个实际挂载。关闭所有 Mod 也不能替代这一步。更换启动环境后应重新核对各轮，不要修改存档或放宽模拟校验。
- 比较时使用两轮打印的目录，核对输入哈希、Mod、DLC、工作线程、渲染后端、窗口和引擎记录。自选档不会套用同年份历史档的海战令牌特例。个别优化可能没有触发，零命中不能证明其有效。原始存档、设置副本、绝对 Mod 路径和日志只留在本机 `.local/`，分享结果前请脱敏。

### 控制并核对工作线程

单机 `base` 和 `tuned` 均沿用游戏默认线程数。新单机归档的 `taskthreads_requested` 和 `taskthreads` 均为 `null`。联机脚本的 `--taskthreads` 仍可用。复查旧归档时，按当时记录的请求、实际命令和日志核对。

比较两轮 `run.json` 和对应报告中的 `cpus`、`worker_counts`。前者取 Windows `GetNativeSystemInfo` 的逻辑处理器数，后者取启动日志中普通和较低优先级线程池的两条 `Spawning` 记录。例如，Windows 报告 16 个逻辑处理器时，默认应为 12 和 6 个线程。即使 Python 的 CPU 计数被覆盖为 8，仍按 16 核验。日志缺项、冲突或偏离预期均使本轮无效。

采集器只归档已轮转的完整启动日志。若已观察到的日志在读完前被淘汰，本轮作废，避免漏掉末尾的 DLC 错误或线程冲突。归档中的 `debug-startup/` 保留已淘汰的启动片段，`run.json` 的 `startup_log_sha256` 按顺序记录摘要。离线复查将片段与现存 `debug.log` 和数字轮转日志（如 `debug.1.log`）一起核对线程、渲染后端、DLC 和 Mod。缺失、额外或被改写的片段均不接受。正常退出记录仍须出现在现存日志中。

游戏在创建线程池前先输出上述计数。v0.5.1 的 `multicore_boost` 可能随后调整两类线程的分配，保持 `normal + below_normal` 总数不变。另查同一进程的 `[multicore_boost]` 摘要中 `pool_hook`、`pool_late` 和 `pool_cfg`。例如 `pool_cfg=12,5->13,4` 表示计划将一个低优先级线程转入普通池，不能据此改写 `worker_counts` 或证明所有线程都已创建。

### 核对调度和渲染环境

在比较日期或任务前，先核对 `run.json` 和对应报告的以下字段。离线复查从该轮归档重新读取证据，不查询复查电脑的 CPU 或当前游戏设置。

| 字段 | 来源与判读 |
|---|---|
| `scheduler_requested`、`task_mode` | 基线关闭补丁调度器（`off`），优化组使用默认策略（`default`）。优化组以 `engine.csv` 第九列核对任务掩码。 |
| `scheduler_samples`、`scheduler_active_samples`、`max_ideal_cores` | 优化组整份引擎追踪的总采样数、第四列非零的采样数、单次收到理想处理器提示的线程数峰值。首次采样为零正常，全零则无法确认调度。提示覆盖进程内活跃线程，不能用来推算核心占用率或提速。 |
| `visible`、`vulkan_requested`、`renderer` | 前两项记录窗口显示请求和是否显式指定 Vulkan。实际后端来自调试日志中同一行的渲染模块与设备选择消息。缺少后端证据或同时出现两种后端时，不能用于比较。 |
| `display_mode`、`fps_cap`、`vsync` | 来自启动前的 `input_settings.json`，复查时核对摘要。未指定或不识别的值记为 `null`，与显式关闭的 `"off"`、`false` 区分。帧率上限仅表示设置值。 |

诊断报告只转录复核过的配置和统计，不包含显卡名称或完整设置。启动片段可能包含个人路径，应与原始日志一同保留在本机。

离线验证可运行 `python -B -m unittest tests.test_benchmark_save tests.test_benchmark_install tests.test_benchmark_custom tests.test_compare_custom tests.test_benchmark_threads tests.test_benchmark_config`。这些测试使用合成数据，不启动游戏。

## 场景与输入

首页的[五组 120 天实测](RESULTS.md#五组-120-天实测)对比未优化原版与 `v0.5.0`，均使用 DX11。[开发测试存档](save/README.md)通过 Git LFS 按需下载。仓库不提供游戏、Mod 副本或原始运行目录。只克隆仓库可以跑离线单测，无法直接重跑全部历史场景。

下表列出 [scripts/benchmark.py](../scripts/benchmark.py) 当前支持的参数。每个参数都要分别用于 `base` 和 `tuned`。指定年份不能代替匹配的输入文件。

| 首页场景 | 参数 | 当前测量窗口 | 额外输入或限制 |
|---|---|---|---|
| 1894 · 轻量档 | `--year 1894 --navy-copy` | 120 天 | `warm/save games/input.v3` 须匹配 `INPUT_HASH`，另需[海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) + [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) |
| 1902 · 多线战争档 | `--war 1` | 120 天 | 1 月战争存档、对应运行清单和两份 Mod 副本（[海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) + [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)）。7 月档是另一场景 |
| 1920 · 大型 Mod 后期档 | `--year 1920` | 120 天 | `iw1920` 下的存档、清单及匹配的[工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) |
| 1878 · 多人联机档 | `--year 1878` | **60 天** | 依赖 `vc1878` 存档、清单及 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)。该命令不能复现首页的 120 天窗口 |
| 2009 · 现代剧本档 | 暂无入口 | 不适用 | [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)，结果见实测表 |

路径相对于本地 `.local/`。所有场景均需 `warm/pdx_settings.json` 和预热后的 `warm/shadercache`。海军场景还需 `warm/content_load.json` 和 `navy/` 下的对应副本。具体输入检查见 `fixture_save()` 和 `replay()`。当前脚本设置半年自动保存，120 天实测中的 1878 和 2009 两组使用每月自动保存。

跨日复测时，两轮要保持相同的 Steam 登录状态，并核对玩家槽位、Mod 文件和加载顺序。工坊自动更新可能改变测试内容。沿用早期基线时，在结果页标明变化，并写清存档一致性实际核对到哪个日期。

## 运行一组对照

1. 使用 Windows x64、Steam 游戏 1.15.3、Python 3.11+ 和 `psutil`。若游戏不在 [scripts/v3.py](../scripts/v3.py) 的默认路径，两组均加上 `--game-dir "<Victoria 3>"`。
2. 准备匹配的输入，按贡献指南部署正式版并保留相同的 `dist`。关闭游戏，确保没有未消费的启动凭证。脚本会移动并复用着色器缓存，依次运行各组，不要并发测试。
3. 以 1894 档为例，在仓库根目录执行以下命令。记录每轮打印的运行目录，比较时将占位符换成对应路径。

```powershell
python -B scripts/benchmark.py base --year 1894 --navy-copy
python -B scripts/benchmark.py tuned --year 1894 --navy-copy
python -B scripts/compare.py ".local/<base_run>" ".local/<tuned_run>"
```

一次 A/B 只能说明本轮差异。做 ABBA 时，再按 `tuned → base` 跑一对，两次比较均把原版目录放在前面。保留每轮结果、测试顺序和汇总方法。比较前固定硬件、渲染后端、Mod 内容及顺序、自动保存周期和工作线程数。预热首月，从次月 1 日起统计实际窗口。记录用时、天/秒、CPU 周期和周结算峰值，加速比为原版耗时除以优化版耗时。

**核对任务计时覆盖率**。在 `-TaskTiming` 构建中启用 `wall_profile`（bit 46）。核对窗口还需设置 `V3PERF_WALL_WIN`，否则只有全程明细。采样结束后，先看 `engine.csv.timings.wall_profile` 文件头的 `task_ovf`。零键会跳过明细且不计溢出。全程和窗口共用一张按任务注册对象分组的表，溢出值是全程未记入明细的调用次数。同一任务可多次漏记。逐段核对 `[window.tasks]` 的调用次数之和与 `[window.stages]` 中的 `task_sum_1480100`，两者的累计毫秒只应有逐行舍入差，不能相加。若有溢出或次数不符，不能把明细当作完整分布。

1.15.3 的一个 120 天单机样本有 267 个任务键。旧表只能记录 256 个，文件头报告 58 次溢出，统计窗口内漏记 38 次。扩至 512 后，原 256 项次数不变，新增 11 项，窗口明细和总计均为 30,853 次。换存档或版本后仍须检查。

**文化社群离线复核**使用已签入的 1894、1902 文本存档压缩包。完成构建后可执行下列命令。输入文件写到新建的临时目录，脚本校验存档摘要，按州提取非空人口组的不同文化 ID 和社群列表。存档首次出现顺序仅用作对照输入，不能推断游戏内的类型顺序。

```powershell
$run = New-Item -ItemType Directory -Path ".local/culture-$([guid]::NewGuid())"
python -B scripts/cultural_snapshot.py 1894 "$run/1894.data"
python -B scripts/cultural_snapshot.py 1902 "$run/1902.data"
& ./.local/cultural_communities_test.exe "$run/1894.data" "$run/1902.data"
```

## 定位每周慢 Tick 与自治投资开销

先用 `-TaskTiming` 构建并部署诊断版，再照常运行 `tuned`。脚本按构建自动选择输出。正式版生成 `results.json`，诊断版在场景原有的 60 或 120 天窗口内同时采集下表三项，生成 `weekly.json`。诊断版仅用于 `tuned`，无需额外参数或环境设置。

沿用上文自选档准备步骤，退出游戏，按[贡献指南](CONTRIBUTING.md)用匹配的旧构建卸载已有安装。以下示例使用标准入口。构建会覆盖 `dist/`，切回正式版前也要先用本次构建卸载。

```powershell
$gameDir = '<Victoria 3>\binaries'
$save = '<path-to-save.v3>'
./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap tests.test_benchmark_timing tests.test_weekly_tasks tests.test_investment_report
./deploy.ps1 -GameDir $gameDir
python -B scripts/benchmark.py tuned --game-dir "$gameDir" --save "$save"
```

在复制输入前，脚本核对 `V3Performance.dll` 和 `V3TaskQueue.dll` 的 `V3FlushDiagnostics` 接口是否配套，并检查任务模块的估价格式。需要分别选择采集项的旧诊断版即使接口同名，也会在启动前被拒绝，请整套重新构建和部署。

| 文件 | 用途 |
|---|---|
| `engine.csv.weekly` | 按 Tick 汇总任务，定位慢日和慢 Tick |
| `engine.csv.timings` | 列出外层任务逐次调用的起止计数，区分偶发长调用和频繁短调用 |
| `engine.csv.weekly.valuation` | 按 Tick 统计自治投资候选、评估和估价 |

任务汇总和逐次明细共用一对计时读数。封存时先检查整组追踪，若任务、估价或 Wave 3 记录已失效，直接停止写出。临时文件错误可从首个未发布的文件重试。最后发布的 `engine.csv.weekly` 标记整组写出完成，仅有明细不能用于验收。

如需按指定周期复查，将占位符替换为本轮目录。以下命令向标准输出写入 JSON，保留原报告。

```powershell
python -B scripts/weekly_tasks.py ".local/<run>" --offset 4 --details
```

- `days` 按游戏日期给出 00、06、12、18 时四段耗时。`hours` 按时段汇总任务，`--details` 还会展开 `days[i].hours[j].tasks`。同一个 Tick 的 `span_ms` 由外层任务 `task_ms`、未归属执行时间 `unattributed_exec_ms` 和两次执行之间的 `gap_ms` 组成。嵌套调用只计入外层。间隔可能包含等待、调度及其他工作，不能直接判为 CPU 空闲。
- 从计时首日算起，每七天一组，`--offset` 取 0 至 6。默认按**全天平均耗时**选出最慢的一组，再用该组的 **00 时**与其余六组的 00 时比较。`tasks[].extra_ms` 是两者的平均耗时差。跨轮核对时固定同一偏移，并检查其他时段，避免漏掉非午夜瓶颈。
- `task_timing.tasks` 按单次峰值 `max_ms` 排序。结合次数 `calls` 和均值 `mean_ms` 判断是否为偶发峰值。`max_tick` 从窗口首个 Tick 的 0 开始，`max_sequence` 从原始时间线的 1 开始。时间线包含前后共三个边界帧，报告仅统计对齐后的窗口。明细和汇总按任务逐帧核对次数和原始计数差，越界、重叠、溢出、缺行均使本轮无效。
- 自治投资的 `mode2_ms` 已包含在 `score_ms` 内。若 `score_calls` 与 `mode2_calls` 相同，原始累计计时也必须相同，写出和离线解析都会核对。`valuation.rows` 按相同的 Tick 顺序列出评分批次、候选、评估、估价和工作线程数。即使 `passes` 相同，`estimates` 也可能相差数倍。结合 `us_per_estimate` 区分工作量增加和单次变慢。`estimate_ms` 累计多个线程的耗时，可能超过推进线程的实际耗时，不能与之相加或相减。
- 扣除已归属的助手耗时后，直接估价累计耗时不得超过模式 2 耗时乘以直接线程数和直接估价次数中的较小值。全窗无估价时仍保留任务统计，`estimate_ms` 和 `us_per_estimate` 为 `null`，该窗口不能用于估价性能对照。
- 离线复查需要保留本机完整归档。脚本会复核运行记录和文件哈希，用原生计数器对齐日志中的 Tick 边界。对齐不唯一、时差或漂移超过 80 毫秒、记录截断或估价批次与任务次数不符时，停止分析。估价要求 `shift = -6`，即原生入口比日志日期早 6 个游戏小时。旧版实验格式不能混用，遇到问题应重新采集。
- 探针有额外开销，诊断构建下造船等路径也与正式版存在差异。诊断只输出带 `diagnostic_only` 的 `weekly.json`，`compare.py` 会拒绝该轮。要衡量提速，请恢复正式构建，按上文另跑成对基准。对外只分享脱敏汇总。

### 核对 Wave 3 并行预计算

诊断回放沿用默认并行预计算策略，清除继承的实验变量，保留 64 至 512 州的批次范围，关闭影子计算。v0.5.1 会跳过随机数阈值已排除的模式，仍按原序抽取随机数。估价函数内部另有商品循环优化。跨版本的评估数可能不同，耗时对照应固定构建和输入。

先看 `weekly.json` 的 `valuation.totals.wave3`，再回到 `valuation.rows[i].wave3` 查具体时段。汇总百分比由整窗计数计算，分母为零时返回 `null`。

| 要核对的内容 | 读法 |
|---|---|
| 是否真的分派给助手 | `enabled` 表示已安装入口。挂钩期间 `calls` 包含回退，`parallel_calls` 只计分派了助手的批次。两者之比为 `hit_pct`。历史归档中关闭入口时计数均为零。 |
| 工作落在哪个线程 | `caller_states + helper_states = states`，只统计分派批次中的首次处理。`helper_state_pct` 是助手份额，`helpers` 是实际领取州的助手人次，`retries` 为调用线程额外补算的州次。分派后助手可能没有领到工作。 |
| 慢在计算、等待还是提交 | `parallel_ms` 覆盖整批预计算和补算，已含调用线程领完工作后等待汇合的 `wait_ms`。`wait_pct` 为该等待占比。`commit_ms` 单独计串行提交循环，`commit_states` 计提交的州次。即使没有州进入提交，仍有遍历开销。统计模式分支的额外扫描在提交计时结束后进行。 |
| 哪些估价属于目标候选 | `helper_evals`、`helper_estimates` 等统计全部助手工作。只有提交任务时已进入目标候选的部分计入 `attributed_*`，也已计入原有候选总数。不能把这部分再加一次。`workers` 仍统计直接进入候选的线程数。 |

新版估价文件使用 v3 格式，核对实际启用状态、进程、逻辑时间窗、州数、归属和计时上下界。离线复查按旧归档实际采集的项目核对。历史 v3 可保留 `wave3=off` 的对照数据，缺少 `wave3` 元数据的历史 v2 归档无法还原助手分工。比较两个版本时，不能只凭估价次数变化推断工作量增减。

## 单项优化实验

### 跨模块 Hook 对照

- **先确认两边实际加载**。标准基准的 `scripts/v3.py` 会在设置测试参数时清除继承的 `V3PERF_*`。引擎发现 `V3PERF_TEST_TRACE` 后默认跳过内置框架，单在父终端设置变量无法覆盖。做专项验证时，在隔离启动器构造好的游戏子进程环境中同时指定 `V3PERF_ACTIVE=1`、`V3PERF_TEST_TRACE=<本轮输出文件>`、`V3PERF_MOD_FRAMEWORK=1`。将 `V3MF_FRAMEWORK_DIR` 和 `V3MF_USER_DIR` 指向本轮独立目录。核对 `v3perf_error.log` 的 PID、`framework_loaded`、`session_active` 与 `session_exit`，并检查本轮 `v3mf.log` 初始化记录。
- **区分管理成本与插件开销**。旧版和新版均启用 V3P 与框架，空插件目录交叉测量。两边分别记录构建文件哈希，确认整套切换成功。保持同档、渲染器、DLC、工作线程、预热和速度一致。另跑一次[只读示例](../src/framework/examples/03_hook_stats_c/hook_stats.c)，检查样本和退出查询。消息循环停止前可能有未送达的变化，最终值与 `[ship_queue_batch] hits` 对照，不能把样本数当作命中数。
- **校验口径**。不同构建的 DLL 哈希本应不同，常规 `compare.py` 会拒绝混用安装清单。对专项采集的运行目录使用 `python -B scripts/compare.py --multi-speed <旧版目录> <新版目录>`，另用 `benchmark.tick_times` 确认五速。120 天应对齐 481 个时间点，核对 `same_simulation`、`same_fast_paths` 和错误增减，另行比对图形配置、工作线程与实际载入的文件。该对照只评价两版差异，默认优化合入仍按原版与补丁标准流程验收。

若整包数据提示性能回退，保持任务掩码、记录开关和 DLL 不变，分开检查三个问题。

1. **任务模块本身是否稳定变慢**。在两版各自的子进程环境里设 `V3PERF_MOD_FRAMEWORK=0`。确认会话记录里有 `MOD_FRAMEWORK=0`，且没有框架加载记录和宿主初始化日志。按旧、新、新、旧运行。再以相反顺序开启宿主、保持插件目录为空复测。每版始终用配套 DLL，避免旧协议触发拒绝登记。报告逐对差值和方向，不能把两批均值直接相减当作框架成本。
2. **采样检查实际耗时多少**。只在单独的诊断宿主内，用 `QueryPerformanceCounter` 包围 `deliver_hook_samples()`，另量整个 `drain_main_queue_and_frames()`。主线程累计调用次数和耗时，退出时集中输出一次。检查是否有活动订阅或帧回调。内层计时已经包含在外层，均含读钟成本。全程累计与 120 天计时区间不同，只用于判断量级。计时版和带示例插件的结果单列。
3. **两轮实际做了多少工作**。以相同游戏时间点截取进程累计 CPU 时间，结合五速墙钟耗时、等待次数、等待策略和调度器记录分析。CPU 秒除以墙钟秒得到平均占用的逻辑处理器数。引擎 CSV 第 4 列是理想处理器提示数，不能据此确定实际在哪些核心执行。未收集线程就绪时间、上下文切换或锁等待证据时，不能仅凭耗时差断定调度或锁竞争是根因。
4. **是否只在记录模式复现**。仍用原来两套 DLL 和同一个隔离启动器，保留 `V3PERF_ACTIVE=1`、`V3PERF_MOD_FRAMEWORK=1`，删除子进程的 `V3PERF_TEST_TRACE` 和 `V3PERF_TASK_TEST`。从会话日志核对默认掩码和框架加载，确认没有生成 `engine.csv`。用外部记录的五速时间点、存档与错误日志复核，缺失的调度器统计留空。`record` 还影响等待入口的原子计数、AI 和其他模块的诊断分支，不能把组间差值解释为单次写文件或加计数的代价。保留 `-debug_mode -handsoff` 的结果只代表自动推进场景。

**先核对实际线程数。** [启动入口](../src/bootstrap/version.cpp)的 `InitAutoTaskThreadsCmdLine` 在存在 `V3PERF_TEST_TRACE` 时跳过混合架构 CPU 的自动线程推荐。关闭追踪时要彻底删除变量，不能只写空字符串。记录 `debug.log` 中两条 `Spawning … worker threads`，分别确认普通优先级和低优先级工作线程数。仅看原始命令行或 `cmd_taskthreads=<unset>` 可能漏掉运行时推荐。在未显式指定 `-taskthreads` 的同一台机器上，关闭追踪后再单独设置 `V3PERF_AUTO_TASKTHREADS=0`，可跳过自动推荐。实测线程数与记录组一致后，才能在相同线程配置下对照。只在每对新旧版的线程数和追踪条件都一致时计算差值。

若怀疑链接布局，固定同一批目标文件、库、编译选项和 DLL 首选基址。先按原顺序重链并校验 SHA-256 完全一致，再只移动管理代码对应的目标文件。MinGW 的默认基址可能随输出路径变化。对照前核对其余文件的哈希，不能仅凭跨批次最快值决定改动。

### 模拟任务与调度

普通命令运行默认组合。`scripts/benchmark.py` 启动时清除外部 `V3PERF_*`。`Play.exe` 从继承的 `V3PERF_*` 中只保留玩家设置 `PACE_MS`、`PACE_MAX_MS`、`MP_PACE_MS`、`GUI_TICKS`、`AUTO_TASKTHREADS`、`LOW_MEM` 和 `MOD_FRAMEWORK`（均带 `V3PERF_` 前缀），直启游戏或创建 `dowser.exe` 前再设置 `V3PERF_ACTIVE=1`。已运行的 Steam 或启动器仍使用自己的环境。只在终端设置 `V3PERF_TASK_TEST` 无法完成单项实验。

当前公开命令行没有单独选择实验特性的参数。开发测试入口须在启动游戏进程时同时传入 `V3PERF_TEST_TRACE` 和 `V3PERF_TASK_TEST`，并从 `engine.csv` 核对实际模式与预期掩码。未确认模式时，不把默认组合的收益归给单项优化。

**单机组合调度。** 用同一份 `-TaskTiming` 构建，在游戏子进程同时传入 `V3PERF_TEST_TRACE`、`V3PERF_TASK_TEST=3816307413915568132` 和 `V3PERF_SCHEDULE`。用 `0` 做对照，用 `3` 一次启用全部候选，按同档 120 日比较吞吐、模拟结果和错误差异。`1`（仅线程池扩容）和 `2`（扩容及共享游标）只用于定位问题。缺省、非法值、未显式选择玩家掩码或关闭追踪时不启用。Release 不读取该选项，联机回退原路径。

核对 `engine.csv` 第 9 列及同一 PID 退出摘要。`[diag_cnpm_pool]` 的 `requested`、`assigned` 分别累计请求和可分配人数（含调用者），`skipped` 累计收尾时未入场的助手。`batches`、`rows` 仅统计进入池的批次和筛选后行数。`helper_blocks`、`small_helper_blocks` 和 `stolen` 分别记录助手完成的块、其中原串行小批次的块、跨范围领取的块。`wait_ms` 为调用者结束计算至汇合的累计墙钟，包含预热。

组合模式中，`[diag_cnpm_pool]` 的 `last_budget` 是最近一次查询得到的可用物理核心预算，0 表示尚未采样。它和理想核心提示数、累计参与人数分别统计。跨 CPU 对照时记录进程限核与 CPU Sets，测试收窄和恢复时各留足一秒刷新时间及一次符合条件的批次。`weighted` 统计按额外运动评估成本加权的批次，受线程上限约束时人数可以不变。`split` 统计细分为子块的父块数，`assisted` 统计其他线程在领完父块后接手的子块数，其中 `caller_assisted` 为调用线程接手的数量。协作计算发生在 `wait_ms` 开始前，判断收益要看整段耗时，不能只看等待时间。

组合模式另看 `[diag_schedule]`。`range_changes` 统计较默认配置进一步细分的批次，`empty_retries` 统计原生工作线程空取后执行两次 `PAUSE` 的次数，保留 CSV 原有价格和市场统计。迁移的 `sorted_skips` 记录至少两项且天然有序的列表，`order_reuses` 只记录借用同一市场内旧顺序完成重排的列表，两者互斥。`direct_prices` 记录单商品定价省去的单位倍率运算，每线程按 64 次批量上报，不含尾数。计数为零时不能据此确认命中。

**如何判断慢在哪里。** 两组都启用会话重置和 `[diag_task_path]`。按相同窗口取累计值之差，分别看州贸易 `5c762b0`、就业 `5c76310`、AI `5c880c0` 和自治投资 `5c73650`。先核对调用数 `n` 和丢样数 `lost`。墙钟含等待，`owner_ms` 是调用线程 CPU 时间，`process_ms` 包含同时运行的其他线程。CPU 计时粒度较粗，应按多次调用比较。`wait_ms` 只覆盖调用线程经过任务等待入口的区间，`after_wait_ms` 只累计有此类等待的任务从最后一次等待返回到任务结束的时间。两项无法证明最后一个工作线程何时完成，也不能单独算出提交成本。

模式 3 的人口线程池按行数和其他运动数分组。连续三次末两名参与者的完工差达到分派至归并耗时的 1/8，下一同类批次可在原核心预算内多拆一档。试探批次不用于训练。会话、分配的线程数或基础分片数改变时重新积累。`feedback_samples` 和 `feedback_rejected` 分别统计有效和无效批次，`batch_ms`、`tail_ms` 累计有效批次总耗时和完工差，`feedback_splits` 统计实际试探次数。

市场需求的 `sparse_zero`、`sparse_one`、`sparse_many` 统计非空批次中零、一、多行权重变化的次数，`equal_limits` 统计上下限相等的行。每线程按 64 次成功调用汇总，未满一批的尾数不计。第二处变化才开始写新权重数组的后缀，分母变化仍须重新归一化。州贸易按州和商品复查当轮缓存，跨轮即使地址相同也须原生重算。`supply_reuses` 只统计同一次补给搜索中相邻同键查询复用首槽并命中的次数。

**模式 3 的依赖与增量计数**

- `paired_groups` 是两组已发布、可提前领取的批次数，`sibling_claims` 是调用线程在首组未完成时成功接手的第二组任务数。`ready_groups` 和 `ready_handles` 覆盖通用汇合中已齐的组和句柄。直接进入原生清理时不会再经过逐句柄等待入口，因此要同时比较外层墙钟、CPU 和整窗吞吐。
- `early_batches` 和 `early_partials` 记录等待前已归并部分连续结果的批次和分片数。`join_skips` 记录全部助手已经完成、调用线程省去收尾锁的次数。`wait_ms` 从提前归并之后开始统计。
- `history_batches` 记录参与跨调用比较的非空批次。每线程仅保留上一次最多 16 行的值快照和计数，合计约 1.5 KiB。`weight_reuses` 和 `norm_reuses` 记录复用权重及归一化结果的行数。`renormalized` 记录新旧总和均为正、分母发生变化而重新归一化的批次，`oversized` 记录超过 16 行而回退到稀疏计算的批次。按 64 次成功调用汇总。读档换代、行数或除数变化后重新计算，不能把相同地址视为相同输入。

**`v0.4.3` 正式包核验**。普通 `Play.exe` 和 Release 基准在实际掩码等于 `3816307413915568132` 时，均使用原有 27 位和三项自动优化。核对本次 PID 的 `[diag_mp_unlock] mask=0x60 ship_hook=1`、`[diag_region_order] enabled=1`，再看 `[ship_queue_batch]`、`[diag_join_combat]` 和区域批次计数的增量。单机、房主和客户端均可命中造船与军事编队区域排序。只有房主在其他玩家加入时才会命中重建优化。区域 `batches` 记录通过检查的非空批次，`moved` 记录实际前移的项数。正式包的 `saved=0` 表示没有写出原始样本，不能据此判断排序是否执行。

建议各端使用同一份正式包。旧版 VC 1878 双机在第 264 次校验（1878 年 12 月 6 日 06 时）出现人口等 7 类差异，当时军事编队记录仍相同。不可将军编一致当作整局同步。正式包不启用 M3A 的 ZIP 压缩和网络传输实验，不含原始编队样本和实验计时探针。下列分项对照使用同一份 `-TaskTiming` 产物显式选择，不能直接与同数值掩码的正式包配对归因。

### 会话实验与交互回归

Release 和 `-TaskTiming` 均可显式使用 `8427993432342956036`（原有掩码加 bit 62）验证会话重置。该掩码不触发 Release 的三项自动优化。Release 不含换代历史和 `[diag_sync]`，双机校验须使用 `-TaskTiming`。单测进房时可选 `13835058055282163712`（仅 bit 62、63），对照为 `4611686018427387904`（仅 bit 62）。两者都没有 `smart_pace`，不能用于依赖命令钩子的过周统计。

用同一份 `-TaskTiming` 产物，对照组显式指定 `3816307413915568132`，实验组指定 `17651365469197731844`（增加 bit 62、63）。单机读档时，实验组 `[diag_join]` 应有 `gen` 增长且传输计数为零。两组都有插件，不能套用要求原版作对照的命令。对齐日期、输入、Mod、线程和轮转范围后比较模拟哈希与错误多重集。单机回放只能检查单机回归。

**双机局域网验证**固定台式机为房主、笔记本为客户端。

运行[联机脚本](../scripts/mp_run.py)需要 `psutil` 和 `pywin32`。前两条命令分别在房主和客户端执行，默认只预览。确认版本和掩码后，先给房主命令追加 `--start`，等房主日志出现 `Hosting Game` 和 `Paused: true`，再给客户端命令追加 `--start`。房主在独立隐藏桌面运行。启动器等待自然退出，不代为断开对端。两端结束后用第三条命令复核归档。

```powershell
python -B scripts/mp_run.py host --mode 4611686022722355200 --taskthreads 15 --room V31836Test --new-game
python -B scripts/mp_run.py client --mode 4611686022722355200 --taskthreads 15 --room V31836Test
python -B scripts/mp_compare.py <房主本轮目录> <客户端本轮目录>
```

客户端 `--room` 须与公开房名逐字一致。脚本只传一个 `-join_server=<公开房名>`，不传房号或密码。房名只用 ASCII 字母、数字、下划线、点和连字符，至少含一个字母，不能有空格或以点、连字符开头。列表为空时可直接按已知房名尝试，不能把数字 ID 填作房名。需要手动加入时，将客户端的 `--room V31836Test` 替换为 `--manual-client`，两者互斥。

自动加入后仍需等待客户端加载并完成选国。以房主日志中的玩家加入记录、`Starting auto run` 和首次 `Processing Tick` 核对顺序。若加入前已推进，排除该轮。分别记录进房、选国等待和双方共同推进的时间。

**联机基础设施并行实验**使用同一份 `-TaskTiming` 构建、同一存档及相同掩码（如 `8427993432342956036`）。对照组沿用默认联机串行，实验组给房主和客户端的 `mp_run.py` 命令都加 `--infra-parallel`。不要关闭 `infra_sync_fix` 或同时挂接占用分派器的 `observe_calls`。旧 DLL 或仅单端启用无法通过验收。

- 退出后用 `mp_compare.py` 检查两端对应 PID 的末条摘要。每端 `[diag_infra_parallel]` 需满足 `ready=1`、`0 < overlapped <= batches`、`states >= batches + overlapped`、`queued=committed <= states`、`fallback=bad=0`。`overlapped` 统计至少两个非空分块执行时间重叠的批次。`shared_updates=false` 表示没有测到道路写入。进程累计量不能证明同一时刻命中，不能把周期快照相加。
- 复现时按会话和逻辑小时配对，在 [1878 存档的首差窗口](RESULTS.md#v050-联机与单机实测) 核对 `60268560` 的区域列表与 `60268566` 的 `travel_connection`、随机数及同步类别。确认有有效比较、无漏样，继续检查 `60277776` 之后的独立分叉。交替运行对照组和实验组，比较共同推进区间的天数每秒和周结算耗时。实验摘要的 `work_us` 包含暂存分配、原生计算及等待，`commit_us` 统计汇合后的有序写回，均为累计微秒。

- **共享着色器缓存与显示模式**：`scripts/mp_run.py` 提供 `--shadercache <dir>` / `--no-shared-shadercache`，默认通过 Windows NTFS 目录联结复用共享 `shadercache`，在保持独立 `-userdir` 隔离的同时免去每次约 3 分钟的冷启着色器编译（如 VC 1878 房主冷启加读档建房缩至约 51 秒）。`--display-mode` 支持 `borderless_fullscreen`、`windowed`、`fullscreen`（默认 `borderless_fullscreen`），避免 1080p 窗口化标题栏裁切底部 `Start` 按钮。
  在 Windows 上，联机和本地自定义测试用 `v3.attach_shadercache(run)` 将新建的独立运行目录下的 `shadercache` 联结到 `.local/shadercache`，不要复制历史运行目录的缓存。首次运行或清理后需要预热。检查联机元数据 `shared_shadercache=true`，并确认两次运行的缓存联结指向同一目录。联结失败时使用独立缓存。冷启动测量用 `--no-shared-shadercache`。标准单机基准仍独占借用并归还夹具缓存，DX11 和 Vulkan 分开。
- **优雅退出踩坑**：若游戏仍未暂停就直接向联机客机窗口发送 `WM_CLOSE`，原生日志会记录 `Quit: Quit event from OS`，并在随后数秒触发尾段 `[3:Misc]` 假性分歧。验收零失步时应先在发送关闭前抓取实时 `[diag_sync]` 快照（或先暂停对局再退出）。

示例为 bit 32、62。改跑存档时，以 `--save <存档.v3>` 替换房主的 `--new-game`，两端仅按相同顺序添加所需的 `--mod <目录>`。启动前同样检查核心和任务模块的诊断接口是否配套。指定非零掩码还须安装带联机快照的 `-TaskTiming` 版本，仅有 `mp_snapshot` 标记无法通过新旧混装检查。选择 `--mode 0` 时仍要求安装完整的本项目代理和四个性能模块，清除子进程实验变量并设 `V3PERF_ACTIVE=0`，每 10 秒只核对这些 DLL 的进程占用，结合激活日志和引擎追踪判断是否停用。

**造船判重离线复核。** `./build.ps1` 自动覆盖哈希冲突、16 位代次回绕和预算计算后队列换址。队列若在预算计算后增长至 4,097 项，须在同一事务内线性判重，重启会重复执行已有副作用。构建后可另跑 `./.local/ship_queue_batch_fast_test.exe --stress`，以固定种子 `0x604d` 生成 50,000 组队列，逐项与独立线性参考比较。检查完整 32 位编号、首次计算顺序、剩余预算、每项输出的两个值和停止位置。重复项应追加一对零值且不扣预算。失败时按报告的用例号和行号复现。该测试只覆盖判重算法和模拟回调顺序，实机状态、报错和双端同步仍需单独验证。

**造船实验配对。** 两组均使用同一份 `-TaskTiming`、同一存档与内容、相同线程及调度参数。可用 `--mode 16140901068790824960`（32、61、62、63）。对照组省略解锁参数，实验组双端追加 `--mp-unlock 32`。命令行会清理继承的实验变量。先核对双方 `engine.csv` 第九列，再核对退出摘要 `[diag_mp_unlock]`。对照应为 `mask=0x0 ship_hook=0`，实验应为 `mask=0x20 ship_hook=1`。缺少任一端终态证据不得计为验证通过。

在双方共同推进时段内，分别对同一 PID 的 `[ship_queue_batch]` 快照取增量。`hits` 记录标量复用命中，`queue_passes` 记录快速路径完成的队列次数，`prefix_items` 累计实际写出的队列前缀项数，含重复项写出的零值。预算耗尽时一次处理可以没有输出。确认队列优化实际处理了条目，须见 `queue_passes` 和 `prefix_items` 均增长。只有挂钩标记、标量命中或旧版缺字段时，队列路径的实际工作量仍未验证。提速另看配对墙钟。

VC 1878 的 10 月 8 日 12 至 18 时落在单机预热月，应从原始时点另算。分别报告双方该时段、同一段完整周结算和对齐窗口的墙钟。若首次同步差异早于目标时段，后续计时只供排查。保留原始存档，检查规范化状态、战争提示令牌外的差异及错误多重集，不忽略版本计数。显式 AI 提交探针会按目标拆分，不能与造船优化混测。

原件保存在各端 `.local/mp/`。[比较器](../scripts/mp_compare.py)按游戏每年 365 天、2 月固定 28 天的规则对齐两端连续六小时时点，使用各端单调时钟计算经过时间。旧采集表的小时偏移可能按公历计算，跨闰年时要对整段核对同一种偏移规则。`raw_common` 与 `raw_intervals` 保留双方原生日志截至离开或失步报告时的共同窗口。若已失步，`common` 与 `intervals` 只取客户端首次比较分歧的逻辑小时之前的时点。即使只见转储完成标记，仍在该行截断原始区间。若缺 `first_diff_hour` 或累计快照的首差时点冲突，保留原始区间，停止计算有效速度和计数增量。`client.first_diff.categories` 只采用与首差刻对齐的完整 `oos_diff`。诊断版最多列 96 类，`mis` 记录实际差异数。名单截断、编号重复或快照互相矛盾时不输出分类。`before_window` 是共同窗口与角色快照覆盖区交集内的首个计数，包含读档和此前活动。`mp_delta` 只计算该交集内的实际增量。`status=observed` 只代表有可比观测，`incomplete` 代表证据不完整，`oos` 代表至少一端观察到失步。`oos=null`、`activation=unknown`、缺日期或缺客户端校验均不能作为零失步验收依据。可用 `python -B -m unittest tests.test_mp` 离线复核解析与启动参数。

**双方推进速度。** 发生失步且双端已记录区域排序与编队时，比较器按各端唯一的会话代核对逐刻计数。若计数先分叉，`client.first_diff.earlier_counters` 记录逻辑小时、原生刻和客机减房主的差额，测速窗口提前到该小时之前。原始 `first_diff.hour` 仍是客机回调时间。缺少可用计数时标记 `unverified_tick_counts`。若另有更早的人口校验差异，给 `scripts/mp_compare.py` 追加 `--before-hour 60259056`（替换为实测首差小时），只收窄共同区间，保留原始区间和失步状态。分别看两端 `pace.days_per_second`、每周 `week_00_06_s` 和跨月 `month_18_06_s`。周段按游戏小时对 168 取余为 48 起算，跨月从月末 18 时到次月 06 时。二者可能重叠。`coalesced` 统计同次采集的零间隔，不能解释为零计算耗时。两机分别使用本机时钟，时长差包含追帧和等待，不能当作网络延迟。

**两端任务归因。** `week_totals`、`tasks` 是进程累计值，不随上述时间窗裁剪。只选覆盖同一批周段且处于首差之前的快照。归因前还需核实原始行完整、`sample_lost=0` 和所需计时字段存在，缺项不按零补齐。用 `process_ms / wall_ms` 估计周命令期间整个进程的平均 CPU 核数，用 `owner_ms` 看命令线程本身的 CPU 时间。进程 CPU 时间包含命令线程。没有采集等待事件时，不把墙钟减去 CPU 时间直接算成锁等待。

**就业候选筛选。** 用 `employment_candidates_test.exe` 比较全扫描与[按工作地点分桶](../src/performance/economy/employment_candidates.hpp)的有序匹配对和逐人结果。仅在 513–8192 个人口行、6–512 个岗位且至少 6 个岗位需要调整时尝试。每个工作线程独占约 72 KiB 暂存。工作地点、岗位和指针数组在本次调用中必须稳定。仍逐项检查完整编号和职业替代，保留重复项与原顺序。分桶前失败可以回退全扫描，首次提交后不得重试。只有离线模型使用此算法，接入前需另核对原生岗位的实际顺序、活动比例与末完成线程耗时。

**按任务核对 CPU。** 诊断版在双端周相位 42 分别输出 `task_cpu=5c762b0`（州贸易）和 `task_cpu=5c76310`（就业）。每个目标只在外层任务开始和结束时读取线程及进程 CPU。与同端 `phase=42` 核对命令数，两个任务各有一行、各自 `n` 等于命令数且没有丢样时，比较器才给出 `task_cpu`。外层耗时含并行等待，进程计时还含同期其他线程。慢命令的 `tasks_slow` 新增 `owner_ms` 和 `process_ms`，按局次和入口小时配对。仅为捕捉慢命令而观察的相位，未到 2000 毫秒就省去末次 CPU 读取。

**每三日校验。** 在启用 `--formation-trace` 时，按 `[diag_check_time]` 的角色及本端代次分别核对人口 6、编队 54。`check*_ms` 是原生调用连同内部观察的耗时，`write*_ms` 是相应诊断文件创建、写入和关闭的耗时，均按各自的 `n6` 或 `n54` 求均值。换角色或换代会重新累计。检查次数包含已超出保存上限的调用，可用帧数另查各文件计数。嵌套或并发调用会剔除相交的计时，`overlap` 和 `lost` 是进程累计，不能相加。任一非零、角色不符或末次报告缺行均不作归因。旧日志没有这些字段时保留缺测。

**核对调度提示。** `max_cores` 是全程最大提示数，可能只在读档时非零。`scheduler_window` 仅统计计数交集内的 `engine.csv` 第四列，核对非零次数、采样数、最大值和最长采样间隔。要求开启但窗内全零时报告 `scheduler_window_inactive`。单独改变客机设置仍保留 `unverified_test_scheduler`。提示数量不能表示实际忙碌核心数，应另取同机首末进程 CPU 秒除以采样覆盖秒数。

**双端构建核对。** 主客机从同一份构建分发五个运行时 DLL。比较器逐项核对两端 `pid.json` 中的 `modules`，清单须恰好包含 `version.dll`、`V3Performance.dll`、`V3Memory.dll`、`V3Scheduler.dll` 和 `V3TaskQueue.dll` 的 SHA-256。版本号相同的不同工具链产物仍可能字节不同。出现 `unverified_modules` 或 `missing_module_hashes` 时，不据此验收联机一致性。

**提前失步时的记录。** 若三块人口见证仅写完首段 39 行就失步，`incomplete_pop_witness` 仍须保留。测速窗口只依赖两端能按会话代、逻辑小时和原生刻对齐的逐刻计数。人口采集缺段不会丢掉已记录的随机数首差，计数相等也不能替代人口见证。

**零性能补丁对照**。两端各用新进程和新用户目录，在游戏子进程中清除继承的 `V3PERF_*` 与 `MIMALLOC_*`，仅设 `V3PERF_ACTIVE=0`。记录 EXE、代理和本项目四个性能 DLL 的实际加载状态。代理可在，四个性能 DLL 必须均未加载。核对无新追踪文件、无本次激活记录。用原生日志检查双方共同到达的日期、OOS 分类、转储、非预期断连和错误。中途断线的样本只保留已完成的测项。禁用时缺少校验统计，不能用空日志证明每次比较均相等。VC 组保留 VC，另开无内容 Mod 的 1836 新局单独验证。

1. 两端使用已获授权的正式安装，各设独立 `-userdir`，无需复制游戏。保持游戏版本和 DLC 一致，不改日常账号或播放集。无内容 Mod 时，测试目录 `content_load.json` 的 `enabledMods` 与 `enabledUGC` 均为空数组。VC 1878 只启用存档必需的同版 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)。
2. 用脚本直接启动游戏，仅给游戏子进程传入 `V3PERF_ACTIVE=1`、`V3PERF_TASK_TEST=<本组掩码>`、`V3PERF_TEST_TRACE=<本机本轮新建的 engine.csv 路径>` 和 [scripts/v3.py](../scripts/v3.py) 的三项设置 `MIMALLOC_EAGER_COMMIT=0`、`MIMALLOC_DECOMMIT_DELAY=10`、`MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`。按 PID 逐行核对 CSV 第 9 列十进制无符号 64 位掩码。显式测试模式下，第 4 列默认全为 0。
   - 仅在 Release 或 `-TaskTiming` 已开启追踪且显式掩码含 bit 62 时，可给本次游戏子进程额外传入 `V3PERF_TEST_SCHEDULER=1`，复用生产调度器的理想处理器提示。仅接受单字符 `1`。第 4 列记录每次采样成功分配提示的线程数，首行建立基线时为 0 属正常。核对目标窗口内后续采样至少一次大于 0，全零则调度效果未验证。非零只能证明分配过提示，提速仍需同掩码配对测量。恢复默认测试时移除此变量，重新启动游戏并核对第 4 列全为 0。
3. 记录进房、首个同步点、共同推进到的游戏日期和计划退出时间。两端正常退出后分别核对退出码 0 和各自 PID 的 `session_exit`，确认 `active_mode` 匹配、`hooks_mask=0xfff`、房主 `max_mp=2`、客户端 `max_mp=1`。`[diag_mp]` 的 `sync` 仅记录校验差异发生时的 tick，锁竞争还可能使 OOS 详情缺失。须对照双端游戏日志核查 OOS、无效命令和断线时间，区分计划退出与中途掉线，不能仅凭 `oos=0` 判定通过。
4. bit 62 实验要求两端 `[diag_mp]` 均有 `oos=0`、`snapshot_ok=1`、`mis=0` 和 `inv_cmd_oos=0`。核对客户端 `[diag_sync]` 时，至少确认校验钩子已安装（`(hooks_mask & 0x4) != 0`）且采样时角色为 1。要求 `checks=equal>0`、`skipped=lost=0`。有效比较出现差异即失败。缺钩、缺段、未命中、跳过、丢样或 `unavailable=1` 均记为未验证。房主不要求命中此钩子。
5. **跨局和重加入**。客户端 `[diag_sync]` 的 `checks` 按进程累计有效比较次数，取同一 PID 相邻快照的增量。`first_tick/first_hour/first_s`、`last_tick/last_hour/last_s` 分别记录首末有效比较的同步刻、回调时的逻辑小时和进程相对秒数。`first_diff_*` 只定位进程首次观测到的差异。小时无法稳定读取时记 `unknown`，不得用图形帧时间代替，也不能按同步刻反推日期。出现跳过或丢样时，首个观测差异可能晚于实际分叉。无法区分重入前后样本或确认覆盖的时段记为未验证。可保留房主对局，用全新客户端进程单独热加入，推进并正常退出后复核。

**逐时点计数**。双方诊断构建同时启用 `--formation-trace --region-order`，在区域更新任务汇合后采样，空批次也采。核对 `[diag_tick_counts]` 的 `recorded=saved`、`dropped=failed=0`，上限 4,096 条。将双方同轮的 `formation` 目录交给 `python -B scripts/formation_compare.py <host> <client>`。`tick_counts` 按双方选定的会话代、同一逻辑小时和原生 tick 对齐，报告首个计数差及客机减房主的差额。核对首末覆盖范围，分片缺失或内部跳点不能算连续样本。此时推进命令尚未返回，不要与终态存档直接相减。

**失步后的只读检查。** 仅房主可在含 bit 62 的双机诊断命令上加 `--check-resync`。本次进程设置 `V3PERF_CHECK_RESYNC=1`。旧的 `--auto-resync` 已停用，不自动发起原生全量传输。查看 `[diag_auto_resync]`，`ready` 表示已安装，`unavailable` 表示未安装，`blocked` 表示检查条件不成立，`blocked_state_links` 表示存在无法核验的州引用，`blocked_no_delta` 表示没有可验证的对象差量。检查只做一次，保持原生暂停，均不能视为恢复。

**从本轮失步事件核对差量。** 诊断构建两端启用 bit 62、`--formation-trace --region-order`，房主另加 `--check-resync`。每轮只生成一次 `python -B -c "import uuid;print(uuid.uuid4().hex)"`，为两端游戏和检查脚本设置相同的 `VC_POP_SYNC_RUN`（32 位小写十六进制，不能全零）。标签仅用于区分实验。两端各运行 `python -B scripts/pop_sync.py --watch <本机运行目录> --role host --wait 3600`，客机用 `--role client`。目录内只能有 `formation`、`formation-trace` 之一。首个失步回调各写一份 64 字节的 `pop-sync-*.bin`，写入失败记录 `blocked_event`。将客机的 `sync_tick`、`observed_hour`、`mismatches` 与原生首差核对。房主记录的是检查暂停窗口时的逻辑小时，可能晚于客机。单端候选显示 `missing_peer`，多类差异显示 `multiple_categories`。

两侧运行目录已在本地时，运行 `python -B scripts/pop_sync.py --paired <房主运行目录> <客机运行目录> --wait 600`。若客机已报告多类差异，立即拒绝，无需等待房主暂停。`client_hour` 和 `host_hour` 分列两个事件，未收到的一侧为空。即使仅差 6 小时，`blockers` 也会列出 `different_event_hour`。各端按自己的会话代核对逐刻记录，要求覆盖范围、每行 tick、命令和随机数计数完全相同。双方事件、末次计数与原生转储须同小时，相应文件均在 10 分钟内。仅限客机单一人口差异、房主州引用检查通过。人口库外的字节也须相同，否则拒绝。通过后按下述选择性传输回放，在内存中核验完整结果。即使 `changed>0`，仍返回 `blocked_no_commit` 和 `applied=false`。游戏内关联缓存、局部提交和失败回滚尚无可验证接口。脚本不传档、不写回、不解暂停。

**人口分块。** 诊断版沿用双方的 `--formation-trace`。在同一局的两个独立目录上运行 `python -B scripts/formation_compare.py <host> <client>`。核对 `[diag_pop_blocks]` 的 seen、saved、skipped、failed 和首差所在的逻辑小时。每端上限 128 帧。普通检查通常间隔 72 个游戏小时，硬检查需单独核实。同一代的人口帧必须覆盖双方军编帧对应的逻辑小时。两类采样同时中断时，已对齐的前缀不足以证明整段一致。以实际生成时刻为准，客户端报告可晚一个时点。分块编号从 0 起，每块最多 1024 个物理槽。分块变化只能缩小范围，槽位与完整人口 ID 不等价。缺帧、布局变化、代次不明或只有分类校验差异时，不生成可应用的对象补丁。

**缩小两帧之间的范围。** 仅在诊断版双端同时使用 `--formation-trace --region-order --pop-witness 60258984,60259344,159`。前两项是两个起始逻辑小时，后接一个物理块号或三个严格递增的块号，例如 `--pop-witness 60258984,60259344,16,81,109`。每段含首末时点，每 6 小时每块一行，共 13 个时点，同小时按块号升序记录。起点须是 6 的正倍数，第二段须晚于第一段末尾，结束小时不超过 2147483647，块号从 0 起且小于 4096。默认关闭。该参数沿用现有区域排序实验，基准和候选都要固定这项设置。

先用 `scripts/mp_compare.py` 核对双方配置及末次 `[diag_pop_witness]` 的 `recorded=saved`，单块为 26，三块为 78，其余计数为零。再把各自的 `formation` 目录传给 `scripts/formation_compare.py`，核实 `tick_counts.pop_witness` 存在，块号和两段起止时间与配置一致。两端同时丢失全部文件时，旧格式与缺测无法仅靠目录区分。三块结果在 `blocks` 中逐块列出。每段的 `first_observed` 分列计数、槽位身份、按槽序的存活人口属性、忽略顺序并保留重复次数的属性。段首已有差异时 `previous_equal_hour` 为空，不能跨两段之间的空白推断首差。两端摘要相同也不能排除未采字段、摘要碰撞和采样间隔内的变化。

若任一端在第二段前失步，可用 `python -B scripts/formation_compare.py <host> <client> --first-window`。三块模式两端须各有 39 或 78 行。只对齐首段 39 行和截至段末的人口、军编帧，`first_window_only=true`，不能计为两段通过。命令及随机数计数仍比较双方全部重叠时点。`pops.before_counter_difference` 与 `tick_counts.pop_witness.before_counter_difference` 分别说明人口帧、三块观测是否早于首次观测到的计数差异。时点缺失或不在共同计数区间时不能推断先后。首差按逻辑小时对齐，不能用客户端报告序号代替帧号或行号。

**定位块内首差。** 双端在 `--formation-trace` 上追加 `--pop-object-trace 60259056,159` 或 `--pop-object-trace 60259056,16,81,109`。按采集小时选一次，不能直接用报告小时。两端各应有一份或三份 `objects-*.bin`，且 `[diag_pop_objects]` 显示相应的 `saved`、`failed=0`。比较器核对所属人口帧、块末值、编号摘要和槽序。三块结果在 `pops.objects` 中逐块列出，身份不一致的块标为 `blocked=identity`，该块不比较字段。若可选字段出现差异，`shape_mismatch` 记录首个布局分界，只有此前共同前缀内的首差才可归到具体字段。布局分开后不再比较后续累计校验值。

**离线人口批处理。** [PopBatch](../src/performance/population/pop_batch.hpp) 每 4096 行一个块，输入完全相同则复用统计。同长度块最多 16 行修改时，先验证全部变化，再更新对应州的块内和全局汇总。一个块至多允许一次移州，且新旧州在块内仍有成员。超过限制回到整块计算，州集合改变时重建索引。至少四个待重算块才并行，含调用者在内按每人至少两块分配名额。参与者从同一游标领块，所有已进入本批次的助手退出后按原块序提交，州输出按编号升序排列。

用 `pop_test.exe` 和 `population_test.exe` 检查 16/17 行、换州、缩扩容、分配失败恢复和工作线程增减。用相同输入分别测试完全不变、稀疏变化、全改和负载集中，记录完整重算块数及局部更新行数。人口模型独立于游戏的任务队列，不能用它推算游戏推进速度。

**人口对象的离线差量回放。** 先独立确认两份原生 LF 文本转储来自同一局、同一时点。相同存档重开时，种子和开局摘要也可能相同。调用 `scripts.pop_delta.delta(客机字节, 房主字节)` 计算差量，再用 `apply(客机字节, 差量)` 在内存中验证。仅允许已有存活记录的 `workforce` 正整数变化，其余字段及顺序必须相同。日期、种子、死亡队列、完整 ID 序列或摘要不符时拒绝回放。生成与应用阶段均排除待删除对象，保留客机人口数据库之外的字节。这个检查不涵盖关联缓存和其他分类，不能用输出覆盖玩家存档、写入运行中的游戏或确认已恢复联机。

**选择性传输回放。** 对已确认同一局同一时点的 LF 转储，运行 `python -B scripts/pop_sync.py <客机转储> <房主转储>`。这会在本机创建一对私有套接字，两端各自只读取本侧输入，按同一传输标识比对格式、日期、种子、死亡队列和记录数。人口库摘要相等即停，否则将不同的区间最多八等分，只继续比较不等的子区间。待比较的区间和已定位记录合计超过 4096 项即拒绝。比对区间基于本次文本的记录次序，与游戏的物理块号无关。

只有两端选中行的完整 ID、排列和人数以外的字段逐项一致且都存活，房主才发送每条 4 字节的小端劳动力人数。客机用自身记录重建，在内存里核对完整人口库摘要后确认。相同输入和修复成功两条路径都要求双方半关闭发送后读到流结尾，末帧重复也会拒绝。程序只输出变更数 `changed`、人数值字节 `value_bytes` 和双向应用层总字节 `wire_bytes`，后者含帧头和摘要。用 `python -B -m unittest tests.test_pop_delta` 复测错序、短帧、重复、超界和错误人数。失败时保留原输入，不发全档。传输标识只区分本次回放，不能证明原始转储同局。此工具不接入游戏网络，不处理其他分类或关联缓存，不能据此恢复七类同时失步的对局。

**重同步判定**。原生暂停、转储完成和重新同步是三个不同阶段。用两端首次差异的游戏时间定位，另记转储完成日期。校验开始跳过后，即使日期仍在推进，也不算恢复。房主的 `dump=0` 是客户端差异记录计数，房主转储以原生完成日志和实际文件为准。确认两端仍在同一局，由房主使用原生重新同步操作。仅收到回复或会话换代不能判定成功。应核实传输、客机重新加载、同一时点的新比较相等、无新增跳过与丢样，历史首差保留。

**长测期间读取快照**。旧构建在 `record=true` 时通常要等到退出才能看到完整摘要。新候选仅在 `-TaskTiming` 构建、追踪已开启且实际掩码含 bit 62 时，每 60 次引擎采样追加一份 `reason=mp_snapshot`。采样循环约每秒一次，暂停时也采集，与游戏 tick 无关。长测中可直接按 PID 回读 `[diag_sync]`、`[diag_net]`、`[diag_error]`，另开 bit 63 才有 `[diag_join]` 和 `[diag_join_time]`。快照不清空累计统计，追踪模式仍不另发即时告警，`engine.csv` 维持 75 列。日志超过 2 MiB 后，下一次初始化运行日志时才尝试轮转到 `v3perf_error.prev.log`。分段观察仍须结合最终退出记录验收。

**双端留证**。原始日志、`engine.csv`、时间样本和转储只留在各端 `.local`。对仍在追加的日志，按实际读取的起始偏移和字节数保存原字节快照，记录采集时间，在清单中列出各快照的大小和 SHA-256。`watch.json` 会原子替换，每次单独保存完整版本。旧 JSONL 的 `market_counts` 可能混入人口和队列计数，按原始 CSV 从 1 起算的第 59–62、63–66、67–70、71–75 列分别核对市场、补给寻路、人口集合和队列评估。即使 `[diag_mp] dump=0`，仍须核查原生日志和转储文件。

**房主过周对照**。两端从读档起使用同一份 `-TaskTiming` 产物、相同调度设置。以 `13835058059577131008`（bit 32、62、63）为三位对照，保留节奏控制入口、会话重置和热加入实验，不能充当纯原版对照。

- `dump_scope=client_diff` 表示该计数来自客户端差异回调。房主 `dump=0` 时本机仍可能已完成原生转储，须结合 `native_dump=unknown` 和原件判断。除最近 10 条卡顿外，`[diag_freeze_peak]` 单列进程内最长的一次至少 1500 ms 卡顿。锁竞争导致峰值详情缺失时记 `unavailable=1`。

- 对比 `17651365469197731844`（默认 27 位加 62、63）时，27 位中联机可用的是 `wait`、`release_short_label`、`fast_isqrt`、`yield_fast_skip`。双方确认联机角色、开始共同推进时，各自记下累计值。用窗口末值减去起值，扣除读档和进房期间的命中。`wait_one` 只计任务等待调用，不能据此认定启用了并行分片或单机缓存。
- 单独检查 bit 60 时对比 `14987979564183977984`（四位组）。四位组联机仍调用原版移除，三位组不装人口集合钩子，不能将差值单独归因于联机移除。这两组均关闭 bit 61 和任务等待钩子，`qev_ms`、`wait_one` 为零不代表游戏没有对应工作。

- `[diag_week]` 统计非嵌套 `0x308a` 命令。房主为 `role=2`，客机在任务计时启用时为 `role=1`。旧版无角色标记时只接受房主汇总。按入口游戏小时 `h % 168` 分组。VC 实测入口比原生日志早 6 小时。1878.10.6 周日 00→06 对应 `42`，前日、次日同段为 `18/66`，`48/54` 是后续两段。旧版 `24/72` 不能代替同段对照。按 `n` 求每次均值，用最慢命令的 `peak_h`、`peak_ms` 对齐本机日志，实际推进另查相邻 tick。缺行、`unavailable=1` 或 `lost` 非零时标明缺测。首条周命令就丢失时可能只有表头，此时也按缺测处理。
- 新版 `tasks_phase` 仅在 bit 32、62 同开且未开 7、37、46 时，统计上述 `42/18/66` 的命令线程外层任务。`n/ms` 分别是任务调用次数和累计墙钟。`top_rva_n_ms` 按累计耗时列前四项，每项为十六进制任务注册对象 RVA、次数、毫秒。比较每周贡献时除以该相位的命令数。任务计时包含并行等待，不能与命令墙钟相加。任务行缺失、`n=0` 或 `lost` 非零时不判定覆盖率。
- 同一任务计时入口还捕获所有相位中达到 2000 ms 的外层 `0x308a` 推进命令。房主和客户端分别按 `role=2/1` 核对 `tasks_slow`、开始逻辑小时 `h`、相对时间段 `span_ms` 和任务前四名。每个进程保留最长一条及最近三条，跨快照按进程与序号去重，对照 `[diag_slow] count/lost` 检查覆盖。与 `tasks_phase` 重叠时只计一次。没有对应慢命令时仍须排查命令外的等待。
- `wall_ms` 是累计墙钟，`owner_ms`、`process_ms` 是命令线程与全进程 CPU 时间。后者包含其他线程。`qev_ms`、`inv_ms` 是进程累计计时的窗口增量，可能并行或嵌套，不能相加或从墙钟直接扣除。
- `ig_fb/mov_fb` 统计利益集团和政治运动移除回退次数。`ig_sample/mov_sample` 按线程约 1/256 抽样，分别列次数和原函数累计毫秒。`owner_sample` 是其中命令线程子集，`count_ms` 单列样本计数器更新耗时。计时开销、并行和 `sample_lost` 会影响估算，不能乘 256 当作可节省的墙钟。

**热加入耗时与错误验收**。每轮用新进程测一次加入。校准双端时钟，从客户端发起加入计到双方首次同步推进，单列人为等待。传输耗时另查实际收发起止，缺关键时间点则该项记为未验证。

- bit 62 的 `[diag_error]` 按调用累计错误日志 `pdx_errors`。`ser_zero`、`xfer_null`、`send_zero` 分别统计原生序列化返回零、创建传输返回空指针和发送返回零，不能据此判定丢包或断线。会话命令数为零是合法结果。
- `client_checks` 优先判定快照不可用、跳过、丢样或 `oos_detail_lost=1` 为 `incomplete`。其余情况下，`checks=0` 且进程历史最高角色 `max_mp!=1` 才记 `na`。剩余的零次比对或缺校验钩子记 `missing`。`observed` 只表明采到比对，仍按第 4、5 步验收。已检测到 OOS 一律判失败。
- `[diag_net]` 的 `*_peak_ms` 是序列化、会话命令、创建传输和发送各自最慢一次调用相对本机诊断起点的毫秒区间。`send_total_ms` 只累计本机发送调用时间。`missing_hooks`、`bad_time`、`*_lost` 非零或峰值为 `na` 时，对应证据不完整。
- bit 63 的 `[diag_join_time]` 分列保存、打包、ZIP 和摘要计算。`*_n` 是记录次数，含失败样本。`*_max_ms` 是最长耗时，`*_peak_ms` 是其本机区间。各段峰值可能来自不同调用或互相嵌套，不可相加。`zip_fail/sha_fail` 分别统计压缩和摘要失败。`[diag_join]` 的 `fast_ms/fallback_ms` 只累计两条路径的 ZIP 调用。
- `h_in/h_out` 是热加入命令前后重置，`h_cmd` 是原生命令主体。新版在主体内只跟踪房主同代唯一热加入命令线程。正常时先测 `h_rebuild`（取得世界锁后重建本地状态缓存），再按条件测 `h_local`（写入内存快照，含自身取锁和放锁）。`h_unwind` 和分段 `*_unwind` 统计异常展开。跨代或采样冲突查 `*_lost`，缺字段或 `*_n=0` 不能按零耗时处理。
- `--mp-unlock 64` 单独测试房主状态重建，基线保持相同掩码并去掉该参数。核对 `[diag_join_combat] main` 的实际命中，`other` 是其余已核调用点，`cold` 计入 `fallback`。客户端这几项应为零。分开报告房主 `h_rebuild`、`h_cmd` 与客户端请求至可选国的时间，另验初态、同步比较与两端报错。
- 联合验证仅用同一诊断构建的 `--mode 16140901068790824960 --mp-unlock 96`（造船 32 加进房 64）。两端必须实际读到 `mask=0x60 ship_hook=1`，另核房主重建命中。旧包拒绝 96，不能凭设置判断启用。同构建用 64 和 96 对照造船增量，省略解锁参数和 64 对照进房增量。首次失步之后的耗时不能作为同步性能结论。
- 定位军事编队分歧时，两端使用 `-TaskTiming` 和 bit 62，分别把 `V3PERF_FORMATION_TRACE` 指向已建的本地 `.local` 下新目录。每进程最多 128 次，查 `[diag_formation]` 的 `enabled/saved/skipped/failed`。用 `python -B scripts/formation_compare.py <房主快照目录> <客户端快照目录>` 按逻辑小时配对。普通校验下 10 月 7 日 06 时发现分歧应优先对比 00 时生成的样本。首个不同的累计值只能缩小排查范围，需再核对字段出入、顺序和写入源。快照仅保留在本地，不替换原生校验或转储。
- 在 `scripts/mp_run.py` 两端使用 `--formation-trace --region-order` 测区域顺序，另查 `[diag_region_order]`。`enabled=1` 仅表示已挂接。`ticks` 计进入收尾检查的次数，`batches` 计通过检查的非空批次。`added` 是各批次长度之和，`moved` 是插入时前移的项数，同一项可能跨批重复计数。逐端核对 `blocked/busy/rejected/unowned/failed`、`saved` 与文件是否齐全。两端原始顺序可以不同。配对保留 `formation-*.bin`、`regions-*.bin`、`region-order-*.bin`。并行数据库写出时只能核对数据库整体与缓存明细，不能宣称核过每条数据库对象。缺区域快照时不能推断区域相等。
- bit 63 出现 `bad_gen` 时，从 `[diag_join_gen]` 核对首次回退的 `save/pack/zip` 会话代次。`bad_gen_args` 是其中同时不满足参数条件的累计次数。`resets` 按代次列出销毁/初始化（`D/I`）、重同步（`R`）、读档开始/成功/失败（`L/l/F`）、热加入命令进入/返回（`H/h`）和异常展开（`U`）。`same_thread` 逐位标记是否与 ZIP 同线程（`1/0`）。历史仅保留 8 次，`?` 表示未知，`unavailable=1` 表示首例详情不可用。旧版遇到代次变化一律保留原压缩参数。
- 新候选的 `fresh` 只统计满足[本次序列化输出与热加入时序检查](ENGINE_RE_NOTES.md#26-热加入压缩与轮询)后选择等级 1 的调用。它同时计入 `fast` 和 `bypass`，不计入 `bad_gen`。`bypass` 表示未完成重复键观察。压缩失败仍可能计入 `fast`，须另查 `zip_fail`、传输和双端同步。旧日志缺少 `fresh` 时不能推断其值。
- `fresh_reason` 只解释首个仍因代次变化回退的样本。`no_output` 表示未取得可用的单次序列化结果，`no_h` 表示序列化前后未满足热加入边界，`layout` 表示当前流与输出描述符的身份或布局检查失败，`other` 还需结合 `args_ok`、代次与角色判断。仅见 `resets=H` 或 `same_thread=0` 不足以证明快压条件成立。

**VC 1878 公开房间**。两端只启用同版 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)，使用独立 `-userdir`。正式游戏用 `-host_server=<公开房名> -loadsave=VC1878` 读档时，`dedicated_server.log` 实测默认要求人数和延时均为 0，房主会自动推进。两次开房在客户端加入前分别预跑了 12 和 10 个 tick，均须排除。需要人工控制起点时，由房主暂停并确认日志最后一次切换为 `Paused: true`、游戏时钟停止。双方选国就绪且暂停时刻一致后再解除暂停，从共同推进的首个 tick 计时。

1.15.3 双机实测追加 `-auto_run_num_players=2 -auto_run_start_delay_sec=120`，在独立隐藏桌面保留原生渲染，不加 `-nographics` 或 `-handsoff`。先核对 `Number of required players: 2` 和 `Start delay (s): 120`。从 `Init auto run` 起算满 120 秒且有效玩家达到门槛后才允许推进。本轮初始化约 132 秒、客户端加入约 64 秒后才见 `Starting auto run`、速度索引 `4`（五速）和 `Paused: false`。这组参数不能保证等到双方选国就绪，房主是否计入人数仍待单独核实。持续联机不加 `-run_until`。两端本地日期可相差数周，较快房主到期会退出，客机仍在追赶。验收窗口按较慢端的真实同步检查裁切。

开局前核对房主时钟停在 1878.10.1 00 时，客户端加入后才出现首条 `Processing Tick`（06 时），本轮预跑为 0。双端计时取双方时钟均能确认的共同推进区间。限期测试加 `-run_until=1878.12.1`，实测末条为 `1878.12.1.6`，首末 245 个采样点覆盖 244 个六小时间隔（61 天）。以实际末条、`session_exit` 和退出码 0 确认结束，不能假定目标日零时即退出。持续联机省略 `-run_until`，遇 OOS 保留原生暂停和转储，停止统计后续推进。

交互测试改用独立可见窗口、单独的 `-userdir`、非观察者存档，不设置测试追踪变量。前台分段采集 `WM_NULL` 响应，记录操作与暂停状态，按 PID 关联退出快照。窗口消息响应不能替代实际面板刷新与命令执行证据。启动副本须保留原安装所需配置文件，缺失时可能在引擎初始化前报解析错误。

### 如何排查实验没有生效

遇到候选组合和默认组合耗时相近时，先判断实验参数有没有到达引擎，再讨论优化是否有效。按下面的顺序检查，适用于使用当前启动链的实验。

1. 在 [scripts/benchmark.py](../scripts/benchmark.py) 检查命令行解析后的环境清理，再看 [scripts/v3.py](../scripts/v3.py) 给子进程传入了什么。通过 [Play.exe](../src/launcher/play.cpp) 进入游戏时还会清理测试变量。
2. 在 [engine.cpp](../src/performance/engine.cpp) 搜索 `V3PERF_TEST_TRACE`。仅开启记录时引擎才读取 `V3PERF_TASK_TEST`，否则使用 `feature::player`。
3. 对照 [features.hpp](../src/performance/scheduling/features.hpp) 检查 `engine.csv` 第 9 列（[scripts/compare.py](../scripts/compare.py) 中的 `r[8]`），确认有效组合只改变了目标位及其必要依赖。没有记录或模式不符的轮次不参与归因。

## 保留完整错误日志

游戏只保留 `error.log` 和最近的 `error.1.log` 至 `error.5.log`。长局只比较退出时剩下的文件，可能漏掉早期报错。两组轮转次数不同时，还可能把同一条报错误判为新增或减少。

- 运行期间，[scripts/benchmark.py](../scripts/benchmark.py) 按轮转顺序把已关闭的分段复制到本轮的 `error-history/`。退出后，`run.json` 中的 `error_log_sha256` 依次记录每一段和最终 `error.log` 的摘要。移动本地结果时保留整个目录，勿提交原始日志。
- [scripts/compare.py](../scripts/compare.py) 要求明确的整数退出码 0。它核对分段和摘要，同一段在归档和游戏日志中各有一份时只统计一次。不同段即使内容完全相同也分别计数。非零退出码的日志仅供诊断，即使已有自动存档也不能纳入对照。
- 如果在两次采样间轮转过快、归档有缺口或文件与摘要不符，重跑该组。没有摘要清单的旧结果必须保留 `error.log`，且没有归档目录、备份编号连续并少于五份。不要删除归档或清单来绕过检查。

错误差异覆盖整个运行过程，包括预热和计时结束后等待自动存档的阶段。定位报错时，可结合 `ticks.csv` 核对出现的游戏日期。即使差异出现在计时窗口外，也要保留完整的比较结果。

## 结果判读

- **内存口径**。`private_mib` 和 `working_set_mib` 是计时窗口的中位数。`peak_private_mib` 和 `peak_working_set_mib` 取进程全程采集到的 Windows 私有提交与工作集峰值，包含加载和窗口结束后的存档。`peak_private_observed_s` 是采集开始后第一次读到最终私有提交峰值的秒数，可与 `ticks.csv` 对齐。约 0.2 秒一次的采样只能定位时间段。旧记录缺少峰值计数时不输出这三项。 新回放的 data.csv 第 9 列为进程累计缺页次数，第 10 列为私有工作集字节数。窗口内首尾样本之差记为 `page_faults`，包括软缺页和硬缺页。不能据此估算读盘量。`private_working_set_mib` 仅在各样本均能读到有效值时报告中位数。虚拟地址占用需另行统计保留区和提交区，Windows 下不能用 psutil 的 `vms` 代替。
- **缺页率和驻留归属**。本项目的进程缺页率为窗口两端累计缺页差除以两次采样的秒差，单位为次/秒。首次接触新页、写时复制、重新映射仍在物理内存的页都可能产生软缺页。硬缺页要从存储读取，来源也可能是文件映射。只看总数无法判断磁盘瓶颈。估计驻留归属时，用 `QueryWorkingSet` 的驻留页和共享标志对应 `VirtualQueryEx` 的区域，按分配基址归组，另核对进程私有工作集。分开看月中、月初存档前后和全程峰值。两项查询并非原子操作。读取对象内容本身会触发缺页，扫描对象的诊断进程不能充当正式测量组。
- **区分硬缺页与触页位置**。在单独观察进程里用 `NtQuerySystemInformation` 的 [SYSTEM_PROCESS_INFORMATION](https://ntdoc.m417z.com/system_process_information) 记录实际游戏 PID 的累计 `HardFaultCount` 与 `PageFaultCount`，核对进程仍在运行、普通缺页计数和采样时间。两个端点必须落在同一模拟窗口内。按这两个端点的差值报告，采样缺失或计数回绕应拒绝该段。系统级 `Pages Input/sec` 包含无关进程。诊断时另用 [GetWsChangesEx](https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getwschangesex) 定位加入工作集的页面和指令地址，统计丢失记录。它只用于定位，不把各指令样本比例外推成全部缺页比例。
- **检查重复提交**。在独立诊断进程记录分配器提交与取消提交的成功区间、时间和调用栈。按同一地址区间匹配下一次提交，统计间隔、提交范围并集及调用方。相邻操作可能覆盖同一页，毛提交量不能当作新增私有提交。分开报告集中出现整段回收的运行和普通运行，保留离群轮。模拟短间隔申请的专项用例需给出访问步长、间隔、次数和统计范围。最终对照移除诊断代码，用相同输入交错运行，同时报告分配器周转、进程缺页、硬缺页、私有提交、驻留和耗时。
- **线程发现开销**。每轮先预热工具链静态初始化，再对同一组线程检查首次、重复枚举和停止时的句柄差。保持调用者、工作线程数、CPU 拓扑和轮询周期一致。以当前进程线程 ID 集合为准，另外覆盖系统接口缺失、首次失败、中途失败、线程退出及再创建。调度器优先通过 [NtGetNextThread](https://ntdoc.m417z.com/ntgetnextthread) 迭代当前进程。原系统快照作为回退保留，重复项不应重新打开或覆盖原先用于恢复的句柄。
- **低内存模式对照**。标准脚本固定分配器选项，用于模拟与错误校验。验证实际低内存策略时，另在隔离回放中保持相同原生渲染后端、画质、流送设置、线程配置、Mod 和普通 ZIP 月存。两组子进程都走已有低内存路径，仅比较整段回收时分别核对页与段延迟 `(10,100)`、`(10,0)`。测其他改动时两组延迟必须一致。按逻辑刻对齐，分别记录私有提交、私有工作集、总工作集、缺页和全程峰值。同步读取 1.15.3 整段缓存时，仅计入前后空闲位图相同的样本。映射共享页后，用地址遍历复核保留区和映射区，不能把每个视图当作一次物理分配。停用补丁再读取新存档。入口测试也可能运行同名测试进程，应与正式测量错开。
- **模拟结果**。查看 [scripts/compare.py](../scripts/compare.py) 的 `same_simulation`，并确认 `added_errors` 和 `removed_errors` 均为 `{}`。错误增减为空表示两组没有差异，原有报错仍可能存在。
- **按存档验证模拟。** 全 DLC 对照先核对 `mounted_dlc` 中的 18 个实际挂载项。1902 年 7 月检查点的海战区块为 1,550,681 字节，含 106 个当前提示令牌。工业与财富 1921 年 1 月检查点为 1,578,322 字节，含 128 个当前令牌，另有 6 个继承的 `cEuDF6YDAAA=` 必须原位保留。这两套样本允许当前令牌以 `cD` 或 `cE` 开头。另一套历史战争档的海战区块为 1,511,392 字节，含 110 个 `cN` 前缀令牌。
- 每轮只允许一个当前令牌值，保留其行、位置、舰船数量和其余字节。先按日期与区块长度选择样本，再校验提示模式、数量和完整模拟摘要。未匹配时保留失败，先用完全停用补丁的同输入复现。禁止从候选输出生成参考摘要。自选档不使用此例外。
- **存档状态**。`same_save_state` 比较归一化后的状态。主机日期 `real_date` 从两位月、日变为一位时，存档头记录的元数据长度也会变化。比较脚本会核对原始边界，仅在计算摘要时同步调整日期和长度。模拟结果比较还会按场景处理已验证的提示令牌。两者都不能证明文件逐字节相同。
- **存档兼容性与画面**。按[提交前检查](CONTRIBUTING.md#五提交前检查与许可协议)另做双向读档和同场景画面对比。
- **长期稳定性**。单独记录崩溃、分叉和缺少对照的场景。[百年测试](RESULTS.md#百年稳定性测试与已知差异)与 120 天基准的结论不能互相替代。

## 只读测量五速

[scripts/tick_timer.py](../scripts/tick_timer.py) 可以给正在进行的单局计时，也能回查已保存的日志。它不会启动、暂停或关闭游戏。以下命令任选一条。

```powershell
python -B scripts/tick_timer.py --live
python -B scripts/tick_timer.py --history "<logs>\dedicated_server.1.log" "<logs>\dedicated_server.log" --start 1894-02-01 --days 120
```

- 实时模式要求只有一个运行中的游戏进程，并且 `dedicated_server.log` 持续记录 Tick。在 Windows 上默认查找文档目录下的游戏日志，可用 `--log` 指定文件。若没有五速记录，先切到四速再切回五速。计时从新观察到的首个五速 Tick 的下个月 1 日开始，120 个游戏日共有 481 个时间点。暂停、变速或中断会重置窗口，10 分钟超时仅停止计时器。
- macOS 上安装 Python 3.11+ 和 `psutil` 后也可运行 `python3 -B scripts/tick_timer.py --live`。实时模式识别原生 `victoria3` 进程，默认读取 `~/Documents/Paradox Interactive/Victoria 3/logs/dedicated_server.log`。如使用独立用户目录，请用 `--log` 指向该局日志。内存只报告驻留集的中位数 `rss_mib`，`data.csv` 保持原有列顺序，Windows 专有内存列留空。计时器不会加载 Win64 补丁。
- 历史模式按从旧到新的顺序读取同一局的一份或多份日志，时间精度为整秒。省略 `--start` 时也从下个月 1 日起算。`--days` 默认为 120。两种模式都按每年 365 天计算。
- 查看 `days_per_second` 获取每秒推进的游戏天数。实时模式按日志到达时间计时，可能受写入缓冲影响。它将筛选出的时间点、进程资源样本和 `results.json` 写入本地 `.local/ticks_*/`。历史模式只输出结果。这些记录无法验证补丁是否激活或两组模拟结果是否一致。
- **跨倍速正确性对照**：原 `tick_times()` 与五速基准仍只接受速度索引 `4`。排查跨倍速（1–5 速、途中切速、反复暂停）或第三方链式 DLL（如 Freight）联用一致性时，改用 `python -B scripts/compare.py --multi-speed <run_a> <run_b>`（底层调用 `tick_times_any_speed()`），按相同游戏日期与 6 小时 tick 对齐核对存档、错误日志，并从 `v3perf_error.log` 提取 `session_active`、`stage=version_chain`、`[diag_mp_modules]`、`[diag_invest_eval]` 以区分原版、链式 DLL 与补丁影响。
