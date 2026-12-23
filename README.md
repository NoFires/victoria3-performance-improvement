# V3 Performance · Windows x64 实验版

面向本机 Victoria 3 1.15.3 的单机线程调度、五速智能渲染节流与分配器优化实验。极限目标为五速推进吞吐量提高到原来的 10 倍、私有提交量和工作集降到 10%。**2026-12-23 ABBA 实测（15 项生产特性）：1894 档提速 `1.387×`（`27.826 s → 20.060 s`）、总 CPU 周期 `-18.33%`（`412.98 G`）、私有提交 `-0.30%`；1902 战时档提速 `1.425×`（`35.784 s → 25.111 s`）、总 CPU 周期 `-23.04%`（`512.96 G`）、私有提交 `-0.95%`、工作集 `-5.68%`；尚未达到 10 倍极限目标。** 见 [测试记录](RESULTS.md)。

## 启动和撤回

预编译安装：从 [GitHub Releases](https://github.com/NoFires/victoria3-performance-improvement/releases) 下载 `V3Performance-v0.2.0-win64-v3-1.15.3.zip`，将 `version.dll` 和 `V3Performance/` 直接解压到游戏目录 `Victoria 3\binaries\` 下，通过 `binaries\V3Performance\Play.exe` 启动即可（普通启动仍只转发系统 `version.dll`）。

文件安装到游戏的 `binaries` 目录。正常启动时 `version.dll` 只转发原有 17 个 Windows 版本查询导出，CPU 和内存策略保持游戏默认。通过 Play 启动时才从固定子目录启动性能模块。

要使用测试过的完整参数，在 Steam 已运行时双击游戏目录的 **`binaries\V3Performance\Play.exe`**。它从本机安装目录直接启动游戏，沿用现有游戏用户目录。不会改写系统环境变量、启动器播放集、脚本或存档格式。请勿与其他同名 `version.dll` 同时安装。

| 安装文件 | 职责 |
|---|---|
| `version.dll` | 系统版本查询转发，仅在 victoria3.exe 下启动固定的性能模块 |
| `V3Performance/V3Performance.dll` | 核对 EXE 大小及 SHA-256，启用 64 位特性掩码，按秒采样调度，基准测试时通过 `V3TaskStats` 与 `V3ExtraStats` 记录回读结果 |
| `V3Performance/V3Scheduler.dll` | 采样忙线程，动态匹配可用物理核，更新 Windows 首选处理器提示。线程不再繁忙时恢复原提示 |
| `V3Performance/V3TaskQueue.dll` | 校验内部调用和指令签名，接入五速无输入智能渲染节流与主/会话双向事件唤醒（`smart_pace`，默认 50 ms / 20 Hz，可用 `V3PERF_PACE_MS` 在 `0..100` ms 调整；前台鼠标/键盘输入 `<0.1 ms` 立即恢复原生帧率）、任务等待、短标签零分配（`release_short_label`）、11 处自愿让锁无操作快跳（`yield_fast_skip`）、零视觉损失的远景/迷雾海战与地图实体休眠及同 tick 去重（`map_diorama_opt`）、59 处平坦列表标记差集快路径（`marker_diff_fast`）、4 处未缓存军事 GUI 查询按版本缓存（`military_gui_cache`）、人口迁移临时表复用（`copy_slots`）、修正节点/价格/市场/建造队列细分粒度（`modifiers`、`pricing_grain`、`market_grain`、`construction_grain`）、压缩存档预留优化（`compact_save`）、外交条件零分配快路径（`diplomacy_fast`）及 MXCSR 精确 SSE2 整数开方（`fast_isqrt`） |
| `V3Performance/V3Memory.dll` | 由 Play 在游戏启动前设置 mimalloc 按需提交和回收延迟。提供小作业对象池实验及基准回读接口 |
| `V3Performance/Play.exe` | 为新进程启用实验功能。转交游戏参数，清除继承的探针和跟踪路径，保留原生线程池及画质 |
| `V3Performance/MinHook-LICENSE.txt` | [MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4) 的许可声明 |

从工作区运行 PowerShell，游戏关闭后可用 `./deploy.ps1 -Uninstall` 撤回本版。脚本逐个校验当前 dist 的哈希，把本版文件移到工作区 `.local/removed-*`。升级前先卸载旧版，再运行 `./build.ps1` 和 `./deploy.ps1`。遇到其他引导或模块目录会停止，避免覆盖。Freight 已单独卸载，不是本版依赖。

## 跨 CPU 调度

游戏自行决定每个线程池的规模。启动器不传线程数参数，不创建额外的模拟线程池。调度器每秒读取 Windows CPU Sets、核心停驻和分配状态，用线程周期增量给活跃线程排序。程序启动后每 15 秒查找新线程。实际提示数量由当前活跃线程和可用的物理核共同决定，运行中可以缩小或恢复。

按处理器组和物理核索引合并 SMT 同胞，优先把繁忙线程放在高性能级别的核上，同级尽量保留原位置。遵守进程默认 CPU Sets、线程当前组和亲和性，跳过已有独立 CPU Sets 的线程。只写首选处理器提示，不改硬亲和性或跨组搬迁线程。多组机器上，其他组仍由游戏和操作系统调度。读不到可用拓扑时撤销本模块的提示。参见 [Windows 处理器组语义](https://learn.microsoft.com/en-us/windows/win32/api/processtopologyapi/nf-processtopologyapi-getthreadgroupaffinity) 和 [首选处理器 API](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-setthreadidealprocessorex)。

## 引擎证据和兼容边界

使用本机 Ghidra headless 和 x64 汇编复核。模块 `victoria3.exe`，SHA-256 为 `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`，静态基址 `0x140000000`。以下都是相对虚拟地址，不能沿用到不同版本。实机基址见各轮 `modules.txt` 和 `engine.csv`。

| RVA | 本轮证据 |
|---|---|
| `0x3E1F7D0` | 原生线程池初始化。在本机 16 个逻辑处理器上默认以 15 为输入，普通池向上取整 0.8 倍，低优先级池向下取整 0.4 倍，之后各自限幅。实测游戏创建 12 个普通工作线程和 6 个低优先级工作线程。其他硬件由游戏自行计算 |
| `0x147F100` | 游戏已有按范围大小及历史成本分布决定是否并行的分支。静态调用链无法证明某个写入任务可以跨屏障重排 |
| `0x695711`、`0xF9E259` | 自动观察模式及速度命令。日志中速度索引 4 与 `game/gui/timemanip.gui` 第 70 行的第五档对应 |
| `0x4400C70`、`0x4401230`、`0x5436BB0` | mimalloc 环境读取、选项查询、32 字节表项。索引 3、15、23 的默认值为 1、25、500，实验值为 0、10、100 |
| `0x237D440` | 等待单项作业完成。根据本机 PAUSE 耗时控制轮询间隔，保留完成状态 2、3 及总自旋预算 |
| `0x1592910` | 经济迁移中两条按键查询路径。第一份临时表用游戏自身的空构造与析构，第二份保留独立所有权，其他用途转回原版 |
| `0x23DC8B0`、`0xF9ECF0`、`0x1097C70`、`0x6C2360` | 智能五速节流与主/会话双向事件唤醒。仅在单机、局内、未暂停、五速、1 s 内有 tick 派发且前台无近期输入（250 ms 宽限）时节流 Gfx 更新，经 `MsgWaitForMultipleObjects` 等待完成事件或输入消息（不持世界锁） |
| `0x147BB50` | `release_short_label`：在 `0xE6C7D2`、`0x147BE4A`、`0x165C77D` 三处临时让锁点对静态 `"RenderFrameIfNeeded"` 标签使用局部零长度副本，消除每次 32 字节堆分配/释放 |
| `0x15B96B0`、`0x14B0CA0`、`0x14B0F00`、`0x99B360`、`0x99C180`–`0x99CD60` | 分别对应修正节点、州价格、市场刷新、国家计数与 6 轮建造队列缓存并行分发粒度调整，不改变作业总数、回调顺序或归并逻辑 |
| `0x17B3E40` | `diplomacy_fast`：来自 `0x15EBC00` 且无解释文本、初始结果全零、位掩码 `<=31` 时消除 784 字节临时哈希表分配，谓词 1–4 仍按原序委托原生辅助函数 |
| `0x3E5F330` | `fast_isqrt`：在 `_MM_MASK_INEXACT` 屏蔽时用 SSE2 `sqrtsd` + 1 位校正替代整数除法迭代，保留完整 MXCSR 语义与未屏蔽回退 |
| `0x147BE00`、`0x147BB50` | `yield_fast_skip`：在 `0x5C403CD==0` 或 `0x543A574==0` 时跳过 `RenderFrameIfNeeded`；并在全部 11 处自愿让锁点 `enabled==0 && limited==1` 时直接初始化 `0x147BCD0` 所需的 5 个字段（`p[0]`、`p[0x48]`、`p[0x50]`、SSO `size`/`cap`），避免无效构造与字符串拷贝 |
| `0x282A600`、`0x28A3EC0`、`0x28B81A0` | `map_diorama_opt`：零模型损失的远景/实时迷雾休眠与同 tick 去重（`0x28A3EC0` 仅在单机 `update==1` 且高于 `0x5C412E4` 舰队视距或处于实时 FoW 迷雾时跳过且不更新去重槽位；`0x28B81A0` 在 `cam_h >= 0x5C4184C` 时延后重建，拉近镜头当帧即刻同步恢复全部 3D 模型与挂件） |
| `0x25404A0` 等 59 处 | `marker_diff_fast`：仅限经完整 16 字节入口与 5 字节调用字节校验的平坦 `u32`/`u64` 标记差集扫描（排除槽位 15、44、52、53、54），等长无重叠且 `memcmp==0` 时短路 |
| `0x1A86640`/`720`/`810`/`AA0`、`0x2314460`、`0x231B270` | `military_gui_cache`：对 4 处原生未缓存的编队部署/驻扎/调港只读查询使用零堆分配 `thread_local` 2048 槽缓存，并在 `0x1097C70`、选择清空与刷新时即时失效 |

参考 TrueMultiThreadingStellaris 的[任务等待和分配](https://github.com/tom63001/TrueMultiThreadingStellaris/blob/main/mt/src/opt_scheduler.cpp)与[内存分配策略](https://github.com/tom63001/TrueMultiThreadingStellaris/blob/main/mt/src/opt_allocator.cpp)。本机重新核对 V3 的线程池、等待状态、对象所有权和清理顺序。群星的地址和对象布局只适用于其对应版本。CArrow 的 `native/src/game.cpp`、`native_snapshot.h`、`latest_worker.h`、`offsets.h` 和 `overlay.cpp` 用于核查 API 边界和本机版本转发接口。

启用时，MinHook 只在当前进程内重定向已核对的内部函数入口，退出后失效。磁盘上的 `victoria3.exe` 不变。保留原有脚本和数据绑定接口，无新增 Mod 命令。调用不匹配会回退或取消安装相关钩子。该保障无法排除其他原生 DLL 同时拦截相同位置的冲突。只用于已验证的 1.15.3 单机版，未验证联机、所有 GUI 交互或其他构建。

### 调度与内存实验的边界

| 机制 | 在 V3 中的处理 |
|---|---|
| 并行调度与负载均衡 | 保留引擎的普通及低优先级工作池、每批的绝对索引和原生等待点。运行中根据线程周期和物理核心变化重算首选核 |
| 任务领取与工作窃取 | [核查原生领取路径](.local/steal-study/README.md)。等待方能先尝试领取自己提交的未完成任务，工作线程也会查同级共享队列。跨任意私有队列窃取没有接入游戏。独立人口内核有分块窃取测试 |
| 粒度和锁 | [人口增长](.local/hotspots/analysis.md)与[修正节点](.local/hotspots/modifier.md)只调整符合条件的区间大小。原版仍按索引执行回调和提交结果。保留读写锁、脏标记和队列引用计数 |
| 局部性与减少重复工作 | [迁移查询](.local/hotspots/source_sized.md)只在连续两次建表后只读查值的两个位置复用已有桶布局。不同线程不会共享临时表所有权 |
| 内存与对象池 | 保留引擎分配器。实验性小作业池将 64、128 字节对象分开，按批提交并跨线程归还。校验归属失败走原路径。独立统计累计少申请的字节、实际提交和工作集 |
| 增量与确定性 | 工作区人口内核按变化分块重算，分块结果分离缓存行并固定归并顺序。游戏内部缺少能覆盖所有写入的变更版本号，跨 tick 缓存不会代替原版模拟 |

具体玩家配置由 [features.hpp](native/scheduling/features.hpp) 中的 `player` 选择。用 `./build.ps1` 构建常规版（按 `-Toolchain`、`$env:V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 或 `C:\msys64\ucrt64\bin` 定位 MSYS2 UCRT64 `g++.exe`）。`./build.ps1 -TaskTiming` 额外编入诊断代码，会改变测量开销。两种构建共用 `dist`，先用与已装版本一致的构建撤回旧版，再重新构建和部署。

## 复测

本机使用 MSYS2 UCRT64 的 g++ 13.1，Python 3.12 和 psutil。测试输入副本、输出、日志和备份均存放在工作区。以下命令使用本工作区已准备的 `.local/warm` 和 `.local/navy`。运行前保持游戏关闭，安装本版后即可分组对照。

```powershell
$python = 'python'
& $python -B -m unittest test_v3 native.test_extract_pops
& $python -B benchmark.py base --navy-copy
& $python -B benchmark.py tuned --navy-copy
& $python -B compare.py .local/base_20261220_195508 .local/tuned_20261220_195634
& $python -B '.local/run_suite.py' --phase abba1894
& $python -B '.local/run_suite.py' --phase abba1902
& $python -B '.local/run_suite.py' --phase isolation
```

最后一行演示复核本次结果。复测时换成前两次运行打印的目录。两边都去掉 `--navy-copy` 即使用已安装的两个海军 Mod。测试以独立 `-userdir` 运行，`benchmark.py` 直接创建进程并传递与 Play 相同的参数，保留 PID、计时和内存样本。遇到重叠游戏进程、错误速度、缺失日期、内存采样断档或 DLL 回读失败会拒绝有效成绩。

## 单独验证的人口内核

`native/pop_batch.hpp` 使用连续数组，每块最多 4096 条，变化块达到 8 个时唤醒常驻线程。每线程先处理本地范围，空闲时通过原子索引领取其他范围未执行的块。独占分块输出，64 字节对齐，计算阶段不持有全局互斥量。稠密槽位、局部结果、任务对象和各线程内存池跨批次复用。比较块快照识别未变化数据，小范围更新只移除和合入变化块，州归属变化时重建索引。输出按块顺序归并、按州 ID 排序。传入空批次或销毁句柄后释放内部批次资源。

离线 DLL 的 `v3_population_create(0)` 根据可用 CPU 和总分块数自动调整并发，每个参与线程至少分到两个块，低于并行阈值的批次走串行。参与线程数变化时重建池和块缓存。下面命令中的 4 仅用于复现离线四线程对照。

这段代码仅对文本存档人口进行独立计算，未接入 V3 运行时。独立测试 DLL 留在 `.local`。启用真实模拟任务替换前，还需逐项确认任务的读写集、锁、回收点、世界切换、随机数顺序和归并屏障。

```powershell
& $python -B native/extract_pops.py '.local/warm/save games/input.v3' .local/pops.bin
./.local/population_test.exe
./.local/pop_test.exe
./.local/pop_test.exe .local/pops.bin 4 501
```

## 许可协议

本项目源码采用 **MIT + NO CLAUDE License（MITNC-1.0 / MITNA，`LicenseRef-MITNC-1.0`）**，见 [LICENSE](LICENSE)（因针对特定主体设限，属源码可用协议而非 OSI 开源协议）。`third_party/minhook` 保留其原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
