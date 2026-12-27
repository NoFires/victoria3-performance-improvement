# 基准测试与复现

**简体中文** | [English](en/BENCHMARKING.md)

[测试结果](../RESULTS.md) · [构建与部署](../CONTRIBUTING.md) · [返回首页](../README.md)

首页展示的是 **v0.4.1 在 DX11 下的五组 120 天实测**。[开发测试存档](save/README.md)通过 Git LFS 按需下载。仓库不提供游戏、Mod 副本或原始运行目录。只克隆仓库可以跑离线单测，无法直接重跑全部历史场景。

## 场景与输入

下表列出 [benchmark.py](../benchmark.py) 当前支持的参数。每个参数都要分别用于 `base` 和 `tuned`。指定年份不能代替匹配的输入文件。

| 首页场景 | 参数 | 当前测量窗口 | 额外输入或限制 |
|---|---|---|---|
| 1894 · 轻量档 | `--year 1894 --navy-copy` | 120 天 | `warm/save games/input.v3` 须匹配 `INPUT_HASH`，另需两份固定海军 Mod |
| 1902 · 多线战争档 | `--war 1` | 120 天 | 1 月战争存档、对应运行清单和海军 Mod 副本。7 月档是另一场景 |
| 1920 · 大型 Mod 后期档 | `--year 1920` | 120 天 | `iw1920` 下的存档、清单及匹配的 Mod |
| 1878 · 多人联机档 | `--year 1878` | **60 天** | 依赖 `vc1878` 存档、清单及 Mod。该命令不能复现首页的 120 天窗口 |
| 2009 · 现代剧本档 | 暂无入口 | 不适用 | 仅有历史结果 |

路径相对于本地 `.local/`。所有场景均需 `warm/pdx_settings.json` 和预热后的 `warm/shadercache`。海军场景还需 `warm/content_load.json` 和 `navy/` 下的对应副本。具体输入检查见 `fixture_save()` 和 `replay()`。当前脚本设置半年自动保存，历史 1878 和 2009 两组使用每月自动保存。

## 运行一组对照

1. 使用 Windows x64、Steam 游戏 1.15.3、Python 3.11+ 和 `psutil`。确认 [v3.py](../v3.py) 中的 `EXE` 指向实际游戏文件，部署脚本的 `-GameDir` 不会修改这个路径。
2. 准备匹配的输入，按贡献指南部署正式版并保留相同的 `dist`。关闭游戏，确保没有未消费的启动凭证。脚本会移动并复用着色器缓存，依次运行各组，不要并发测试。
3. 以 1894 档为例，在仓库根目录执行以下命令。记录每轮打印的运行目录，比较时将占位符换成对应路径。

```powershell
python -B benchmark.py base --year 1894 --navy-copy
python -B benchmark.py tuned --year 1894 --navy-copy
python -B compare.py ".local/<base_run>" ".local/<tuned_run>"
```

一次 A/B 只能说明本轮差异。做 ABBA 时，再按 `tuned → base` 跑一对，两次比较均把原版目录放在前面。保留每轮结果、测试顺序和汇总方法。比较前固定硬件、渲染后端、Mod 内容及顺序、自动保存周期和工作线程数。预热首月，从次月 1 日起统计实际窗口。记录用时、天/秒、CPU 周期和周结算峰值，加速比为原版耗时除以优化版耗时。

## 单项优化实验

普通命令运行默认组合。`benchmark.py` 启动时清除外部 `V3PERF_*`，`Play.exe` 也会清除实验设置。只在终端设置 `V3PERF_TASK_TEST` 无法完成单项实验。

### 单机嵌套命令 `0x604D` 的去重索引

准备好上表中匹配的输入后，用同一份正式构建分别跑原版、默认组合和实验组合。下面用 1878 年存档定位载入后的卡顿。该场景的公开脚本只计时 60 天，不能单独用于默认启用的 120 天验收。

```powershell
python -B benchmark.py base --year 1878
python -B benchmark.py tuned --year 1878
python -B benchmark.py tuned --year 1878 --command-id-index
python -B compare.py "<原版目录>" "<默认目录>"
python -B compare.py "<原版目录>" "<实验目录>"
python -B compare.py "<默认目录>" "<实验目录>" --command-id-index
```

最后一条命令检查两次 `tuned` 的模块、分配器、输入和实际模式，单独衡量位 63 的影响。只有该参数允许这样比较。两版都保留实时 CPU 调度。默认组合仍为 75 列，实验组合的 `engine.csv` 第 9 列应为 `13039679450770343940`。末尾四列依次为索引调用数、目标调用点回退数、实际查过的 ID 数、其中的重复数。余额一开始就耗尽时，会进入索引分支但不会查询 ID。四列分别按累计值检查。

调用 `v3.launch()` 也必须显式给出实验参数。启动器会清除继承的跟踪、模式和审计变量。比较时两轮都须有明确的正常退出记录。长局还要确认日志轮转没有覆盖早期报错。

比较计时边界附近的计数差。实际查询数只在首月增长，说明这个窗口只覆盖预热后的回归测试。重复数为零时，每个新 ID 在原版仍需遍历此前的 ID。若要报告短时卡顿，另列相同游戏日期区间的耗时和命中数，不并入 120 天结果。若存档或报错不同，用相同默认组合再跑一轮检查可重复性，保留原比较结果。

### 单独核对命令输出

若存档或报错有差异，可用同一构建对照原生函数和索引分支的实际输出。两边都加 `--command-id-audit`，保持前述场景、设置与 Mod 不变。

```powershell
python -B benchmark.py tuned --year 1878 --command-id-audit
python -B benchmark.py tuned --year 1878 --command-id-index --command-id-audit
python -B compare.py "<默认审计目录>" "<索引审计目录>" --command-id-index
```

默认审计组挂接同一调用点，只调用原函数。候选审计组按原条件选择索引或回退。两边都在返回后读一次实际写入的数对，不重复执行游戏计算。每秒采样在原记录后追加 6 列，依次为调用数、输入数、输出数、调用边界摘要、有序输出摘要、拒绝数，合计 81 或 85 列。重复项的零对和数对的第二个值也参与比较。

- 仅在两组记录都完整、最后两次采样稳定、无拒绝且索引组确有查表时，才报告 `same_command_id_audit`。单边审计、重入造成的漏样、无命中或未正常退出均不能作为证据。
- 摘要相同只说明截至末次采样，这些命令的输入长度及输出序列没有检测到差异，不能排除碰撞、采样后的变化或其他模拟差异。摘要不同会使比较失败。审计会多读输出，工具不报告加速比。
- 逐项核查与整局验收分开。即使摘要相同，仍保留 `same_simulation`、存档状态和两组错误差异。不要为消除差异删除报错、扩大存档归一化范围或接受异常退出。

### 如何排查实验没有生效

遇到候选组合和默认组合耗时相近时，先判断实验参数有没有到达引擎，再讨论优化是否有效。按下面的顺序检查，适用于使用当前启动链的实验。

1. 在 [benchmark.py](../benchmark.py) 检查命令行解析后的环境清理，再看 [v3.py](../v3.py) 给子进程传入了什么。通过 [Play.exe](../native/play.cpp) 进入游戏时还会清理测试变量。
2. 在 [engine.cpp](../native/engine.cpp) 搜索 `V3PERF_TEST_TRACE`。仅开启记录时引擎才读取 `V3PERF_TASK_TEST`，否则使用 `feature::player`。
3. 对照 [features.hpp](../native/scheduling/features.hpp) 检查 `engine.csv` 第 9 列（[compare.py](../compare.py) 中的 `r[8]`），确认有效组合只改变了目标位及其必要依赖。没有记录或模式不符的轮次不参与归因。

## 结果判读

- **模拟结果**。查看 [compare.py](../compare.py) 的 `same_simulation`，并确认 `added_errors` 和 `removed_errors` 均为 `{}`。错误增减为空表示两组没有差异，原有报错仍可能存在。
- **存档状态**。`same_save_state` 比较归一化后的状态，忽略可变文件头与本地时间等元数据。模拟结果比较还会按场景处理已验证的提示令牌。两者都不能证明文件逐字节相同。
- **存档兼容性与画面**。按[提交前检查](../CONTRIBUTING.md#五提交前检查与许可协议)另做双向读档和同场景画面对比。
- **长期稳定性**。单独记录崩溃、分叉和缺少对照的场景。[百年测试](../RESULTS.md#百年稳定性测试与已知差异)与 120 天基准的结论不能互相替代。

## 只读测量五速

[tick_timer.py](../tick_timer.py) 可以给正在进行的单局计时，也能回查已保存的日志。它不会启动、暂停或关闭游戏。以下命令任选一条。

```powershell
python -B tick_timer.py --live
python -B tick_timer.py --history "<logs>\dedicated_server.1.log" "<logs>\dedicated_server.log" --start 1894-02-01 --days 120
```

- 实时模式要求只有一个运行中的游戏进程，并且 `dedicated_server.log` 持续记录 Tick。默认查找 Windows 文档目录下的游戏日志，可用 `--log` 指定文件。若没有五速记录，先切到四速再切回五速。计时从新观察到的首个五速 Tick 的下个月 1 日开始，120 个游戏日共有 481 个时间点。暂停、变速或中断会重置窗口，10 分钟超时仅停止计时器。
- 历史模式按从旧到新的顺序读取同一局的一份或多份日志，时间精度为整秒。省略 `--start` 时也从下个月 1 日起算。`--days` 默认为 120。两种模式都按每年 365 天计算。
- 查看 `days_per_second` 获取每秒推进的游戏天数。实时模式按日志到达时间计时，可能受写入缓冲影响。它将筛选出的时间点、进程资源样本和 `results.json` 写入本地 `.local/ticks_*/`。历史模式只输出结果。这些记录无法验证补丁是否激活或两组模拟结果是否一致。
