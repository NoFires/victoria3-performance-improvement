# V3 Performance 排错指南

**简体中文** | [English](en/TROUBLESHOOTING.md) · [首页](../README.md)

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。`v0.6.0` 标准包共 **20 个文件**（内置统一原生 Mod 框架宿主 `V3ModFramework.dll`、五个内置性能插件、设置菜单资源及中英文 Steam 一键启动脚本 `设置Steam一键启动.cmd`、`Setup_Steam_Launch.cmd`、`setup_steam_launch.ps1`）。`Play.exe` 启动游戏后默认在后台静默检查更新并在退出后替换；无参数双击 `Play.exe` 默认请求 Steam 启动游戏，用 `--launcher` 或 `--dowser` 可直接打开 Paradox 启动器。

## 如何确认补丁已生效

1. 保持 Steam 运行，双击 `Victoria 3\binaries\V3Performance\Play.exe`。若出现启动器，请在 15 分钟内启动游戏。
2. 打开 `Victoria 3\binaries\V3Performance\v3perf_error.log`。如果目录不可写，检查 `%TEMP%\v3perf_error.log`。
3. 按 `timestamp_utc`（世界协调时）找到本次启动记录。**同一条记录出现 `stage=runtime` 和 `reason=session_active`，表示补丁已进入运行状态。** 只有 `launch_attempt` 或 `launch_result` 时，还不能确认补丁生效。

正常启动也会写入日志。若本次没有运行记录，先检查是否直接从 Steam 库启动，再按下表查看同一时段的 `reason`。若没有生成日志，记下弹窗原文和启动方式即可。

使用[源码构建的插件入口](CONTRIBUTING.md)时，还应在同一条 `session_active` 记录中看到 `bootstrap=plugin_entry`。只有 `stage=plugin_entry` 的错误记录时，按 `reason` 排查凭证或核心模块。若只有启动器记录，请检查宿主是否在游戏进程启动早期加载并持续保留 `plugins\V3PerformanceLoader.dll`。不要用标准包覆盖现有第三方 `version.dll`。

使用[内置链式转发](../README.md#链式转发)时，按本次时间和相同 `pid` 找到另一条含 `stage=version_chain` 的记录（正常为 `reason=chain_ready` 或零导出组件的 `reason=chain_loaded_no_overrides`）。只有 `session_active` 时请检查 `version_orig.dll` 或 `V3Performance\chain_dll.txt`；只有 `version_chain` 时请检查是否通过 `Play.exe` 启动。仅停用优化仍会加载原组件。

## 核对下载与安装

先按[目录情况](../README.md#选哪一种)确认安装方式。以下 ZIP 校验示例适用于 `v0.6.0` 标准发布包。已有安装时，先按[升级与卸载](../README.md#升级与卸载)核对旧文件的来源。

> [!WARNING]
> Chrome 提示[“检测到病毒”或“病毒扫描失败”](https://support.google.com/chrome/answer/2898334?hl=zh-Hans)时，先暂停安装，保留安全防护。按下载时间查看 Windows 安全中心的“保护历史记录”或第三方杀毒软件的日志。反馈时附上补丁版本、Chrome 提示原文、安全软件名称及记录中的威胁名称和文件名，隐去个人路径。
>
> “病毒扫描失败”本身不能证明检出了病毒。SHA-256 一致也只能确认文件与发布清单相符，不能排除安全风险。

- 关闭游戏。在[发布页](https://github.com/NoFires/victoria3-performance-improvement/releases)下载同一版本的 Windows ZIP 和 `SHA256SUMS.txt`。在下载目录打开 PowerShell，将下面的文件名替换为实际名称。

  ```powershell
  Get-FileHash -Algorithm SHA256 -LiteralPath '.\V3Performance-v0.6.0-win64-v3-1.15.3.zip'
  ```

- 将输出的 `Hash` 与校验文件中 **ZIP 文件名对应的一行** 比较，忽略大小写。若不一致，停止安装并重新下载。校验文件也列出了各个 DLL 的哈希值，切勿用 ZIP 的哈希值核对 DLL。
- **`v0.6.0` 标准包（20 个文件）**　主发布包文件名统一为 `V3Performance-<版本>-win64-v3-1.15.3.zip`（去掉 `-runtime` 后缀，保留 `-v3-1.15.3` 提示适用游戏版本，无需额外跳板包）。`victoria3.exe`、`version.dll` 和 `V3Performance\` 应在同一目录，勿覆盖第三方 `version.dll`，详见[标准版](../README.md#标准版)。线上 `v0.5.4–v0.5.7` 可直接自动升级并在下次启动自动补齐缺失文件；手动覆盖 `v0.1.0–v0.5.3` 且文件齐备后，会自动离线清理旧版 3 个 DLL 与 `MinHook-LICENSE.txt`。自动更新器不锁死单一游戏版本，游戏后续更新并发布新版后仍可自动升级。保留旧配置、授权、第三方插件、用户数据及备份，不要混用不同构建的 DLL 和清单。

## 内置与第三方插件设置

`version.dll` 或可选入口 `plugins\V3PerformanceLoader.dll` 加载共享运行时 `V3TaskQueue.dll`。运行时完成校验并启动宿主 `V3ModFramework.dll`，宿主再通过公共插件接口加载插件。`session_active` 只确认运行时已启动，每个插件的结果请查 `v3mf.log` 和 `plugins.last.tsv`。

新装默认在 `binaries\V3Performance\` 读取 `framework.ini`，已有 `binaries\V3ModFramework\` 时继续使用旧目录。退出游戏后合并以下设置，重启生效。`1` 启用，`0` 禁用，下面是普通启动的默认值。

```ini
[plugins]
v3_scheduler=1
v3_memory=1
v3_simulation=1
v3_rendering=1
v3_diagnostics=0
```

- **停用第三方插件**　设置 `V3PERF_MOD_FRAMEWORK=0` 或在 `[general]` 下写 `enabled=0`。宿主和内置插件继续运行。要单独停用调度、内存、模拟、渲染或诊断，请修改上方对应 ID。若已设为 `1` 仍未加载，检查 `[plugins]` 的 `disabled` 列表和日志中的跳过原因。诊断按需开启。
- **缺少插件或清单**　出现 `plugin_manifest_missing` 或 `bundle_mismatch` 时，核对 `V3Performance\plugins\<ID>\` 下的 `<ID>.dll` 和 `plugin.json` 是否来自同一次构建。用同版完整包修复，保留各目录内的配置和用户文件。
- **没有模组设置**　启动时识别到第三方原生插件才显示。逐个停用或加载失败的插件仍可触发入口。仅装内置插件或普通工坊 Mod 时隐藏。检查第三方插件总开关、`[config] menu=0` 和[菜单日志](../src/framework/README.md#启用模组设置)。菜单界面及中英文文本位于 `V3Performance\content_packs\v3mf.settings\`。显式设置 `V3MF_FRAMEWORK_DIR` 会同时改变配置和菜单资源的根目录。

## 自动更新、Steam 一键启动与画面防撕裂

- **静默自动更新（默认开启）**：仅 `Play.exe` 在后台检查更新，游戏 DLL 绝不联网。日志写入 `V3Performance\updater.log`（无代理密码或个人路径）。若更新失败，会自动回滚且不影响游玩。若检测到缺失文件或游戏版本不符，`Play.exe` 最多等待 5 秒尝试启动前同步自愈（超时或断网则无缝转后台继续，不阻塞启动）；同版连续自愈失败 2 次会写入 `.repair_cooldown.txt` 冷却防循环，成功后自动清除。
  - **关闭方法**：Steam 启动项中在 `--` **之前**加入 `--no-update`（或 `-no-update`），或设置环境变量 `V3PERF_NO_UPDATE=1`，或在 `V3Performance\update_config.txt` 中写入 `auto_update=off`。
  - **联机提醒**：自动更新会在游戏退出后生效，**多人联机请确认房主与全部客机处于同一版本**。
- **双语 Steam 一键启动脚本**：先**完全关闭 Steam**，再双击 `V3Performance\设置Steam一键启动.cmd`（中文）或 `Setup_Steam_Launch.cmd`（英文），按提示安装或卸载。脚本会首次备份 `localconfig.vdf.v3perf.bak` 并保留你原有的启动参数。若 Steam 提示仍未关闭（退出码 `2`），请彻底退出系统托盘 Steam 后重试。
- **画面撕裂提醒**：若在无边框或全屏模式感到横向撕裂，请在游戏图形设置开启**垂直同步（VSync）**或在显卡驱动面板开启 G-Sync / FreeSync / 垂直同步。

## 正式版联机 Debug 日志速读（`v3perf_error.log`）

`v0.5.4` 起正式版（Release）即可输出以下脱敏字段，无需切换诊断构建：

| 字段或段落 | 含义与排查方向 |
|---|---|
| `ram_total_mb` / `ram_avail_mb` / `low_mem_mode` / `cpu_logical` / `cmd_taskthreads` / `env_overrides` | 会话启动时的硬件内存、低内存模式判定、`-taskthreads` 数值与显式 `V3PERF_*` 覆写开关。 |
| `[diag_runtime]` 末尾 `last_h` / `gen` | 最后观测到的游戏内逻辑小时与热加入/读档会话代次。 |
| `[diag_pdx_logs]` 中的 `xN` | 按源文件名、行号、类别和级别合并计数，只显示该组首条消息。不能据此判断最后一条错误或某个对象的报错次数。 |
| `[diag_sync]` | `checks`/`equal`/`first_tick`/`last_tick`/`first_diff_tick`/`first_diff_h`/`oos_role`/`oos_gen`（房主仅触发 `oos_detected` 时也会保留 `first_diff_h`）。 |
| `oos_diff:` | 最多完整输出 **32 项**失配类别 `[idx:cat local!=remote]`（超限追加 `(+N_more)`；数组长度不等输出 `cnt_mismatch=L:R`）。 |
| `[diag_mp_modules]` | `form_astar_cfg`、`navy_prep_cfg`、`bldg_eval_cfg` 只反映配置，不能证明挂钩已安装或本次调用命中。另列 `infra_fix`、`oos_fast`、`load_guard`、`low_mem`、`shader_mini`、`font_ro`。多核挂钩见 `[multicore_boost]` 的 `pool_hook`、`trade_hook`、`lpt_hook`。 |
| `astar_hits` / `sup_astar_hits` | 普通和补给寻路由补丁处理的次数，包括返回不可达的查询。总部找不到港口位置时，需结合同一存档中的省份控制权和海路连接排查。 |
| `naval_skips` | 因镜头距离、战争迷雾或重复刷新而跳过的海战地图模型更新次数。该计数不反映战力计算是否成功。 |
| `[diag_net_opt]` | `net_opt`/`cfg`/`polls`/`xfer_standalone`（公网传输优化状态与轮询计数）。 |
| `discon`（最多 **8 条**） | 连续断线/重连序列（含原因码、游戏小时、时间及匿名 `peer` 哈希）。 |

> 提交联机问题时，请同时附上**房主与客机双方**的 `V3Performance\v3perf_error.log`；遇失步请附游戏 `Documents\Paradox Interactive\Victoria 3\oos\` 文件夹；遇自动更新问题请附 `V3Performance\updater.log`。

## 启动与加载错误

| 现象或日志字段 | 处理方法 |
|---|---|
| Steam 请求后未看到游戏或启动器 | `ok_steam_uri` 只说明 Windows 接受了请求。检查游戏是否已在启动，避免重复运行。若尚未启动，可用 `.\Play.exe --direct` 直接进入游戏。也可用 `.\Play.exe --launcher` 直接调用 Paradox 启动器。 |
| 需要传入游戏参数 | 用 `.\Play.exe --direct -debug_mode` 等命令直启。未指定模式时将参数传给 `dowser.exe`。若 `--steam` 带额外参数或带参数时缺少 `dowser.exe`，可选择保留参数直启或取消。 |
| `exe_not_found` 或 `create_process_failed` | 确认已完整解压，并检查 `Play.exe` 上一级目录中的 `victoria3.exe` 能否从 Steam 正常启动。 |
| `size_mismatch` 或 `sha256_mismatch` | 游戏 EXE 与补丁支持的版本不符。核对 Steam 分支、游戏版本及修改 EXE 的插件。 |
| `open_failed` 或 `hash_failed` | 检查游戏文件的读取权限及占用情况。关闭游戏和占用文件的程序后重试。 |
| `smart_app_control_blocked` 或 `0xc0e90002` | 查看 Windows 安全中心的保护历史记录，核对来源和文件哈希。仍被拦截时保留系统防护，记录文件名和错误码并反馈。 |
| `dll_corrupt_or_blocked`、`load_v3taskqueue_failed`、`plugin_manifest_missing` 或 `missing_v3run_export` | 查看 `dll_name`、`dll_subreason` 和 `dll_win32_error`（如有），检查缺失、隔离或混用不同版本的文件。标准版请在游戏目录外核对原包；插件版用匹配构建修复。 |
| `chain_config_invalid`、`partner_missing` 或 `partner_load_failed` | 检查 `V3Performance\chain_dll.txt` 是否为 UTF-8 单行安全 `.dll` 文件名（无路径、`..` 或保留名），以及对应 DLL 是否存在且兼容 x64。转发失败不会阻断 `V3Performance` 加载。 |
| `receipt_invalid`（旧版链式安装） | 若目录中残留旧版 `V3Performance\.chain-install`，请先用旧版链式包卸载恢复原件，再改用新版标准包。 |
| `armed_token_invalid_or_expired` | 关闭启动器，重新运行 `Play.exe` 并在 15 分钟内进入游戏。 |
| `write_armed_token_failed` 或 `steam_uri_launch_failed` | 检查补丁目录是否可写、Steam 是否正在运行。若弹窗提供直启选项，可选择直接进入游戏。 |
| `armed_token_cleanup_failed` | 启动失败后可能仍有有效凭证。退出启动器，从凭证生成时起等待超过 15 分钟后再测试停用。 |
| `infra_sync_fix_skipped` | 本次启动仅跳过联机基础设施同步修复。其他优化继续生效。联机各端请核对新版 `V3TaskQueue.dll` 的 SHA-256 和同次启动的日志。若有一端跳过，此类 `4:Counters` 失步仍可能出现。 |
| `prepare_*`、`mh_*` 或 `v3start_tasks_failed` | 查看同次启动中最早的失败记录，核对游戏版本和其他 DLL 插件。反馈时附上失败模块及其前后的日志。 |

## 游戏内问题

先保留原存档，使用副本测试。对照时保持游戏版本、Mod 播放集及加载顺序相同。要停用补丁，请退出游戏和启动器，确认 Steam 启动项未调用 `Play.exe`、游戏未继承 `V3PERF_ACTIVE=1`，且没有未过期的凭证。距上次运行 `Play.exe` 超过 15 分钟后从 Steam 库启动，确认本次没有新增 `session_active` 记录。

| 现象 | 如何定位 |
|---|---|
| 读档失败或进度异常 | 记录该档保存时及读取时是否启用补丁。若能读入旧档，启用补丁另存为新档，再停用补丁读取新档。不要覆盖唯一存档。 |
| 五速画面不流畅或界面不刷新 | 单机五速无操作时会降低刷新频率。移动鼠标、暂停或切回 1～4 速，确认刷新是否恢复。若仍异常，记录游戏速度、镜头距离、界面和自定义 `V3PERF_*` 设置。 |
| 周结算卡顿或闪退 | 记录游戏内日期、实际发生时间与时区、是否自动存档，查找附近的 `reason=diag_alert` 或 `stage=runtime_crash`。说明停用补丁后能否复现。 |
| 联机不同步（OOS）、进房慢或断线 | 说明房主与客户端各自的补丁状态、Mod 配置和发生阶段。核对双方游戏版本，尽可能对照双方均停用补丁的情况。联机时部分优化会自动停用。 |

### 五速空闲时的刷新间隔

环境变量优先于插件设置，修改后重启游戏。以下间隔只在五速空闲时生效，操作或暂停后应恢复正常刷新。

| 环境变量 | 默认值 | 有效范围与用途 |
|---|---|---|
| `V3PERF_PACE_MS` | 50 ms | 单机基础间隔，0～100 ms |
| `V3PERF_PACE_MAX_MS` | 150 ms | 单机高负载间隔上限，16～250 ms，实际值不低于基础间隔 |
| `V3PERF_MP_PACE_MS` | 50 ms | 联机间隔，0 关闭，非零值限制在 25～100 ms，不改变网络轮询 |
| `V3PERF_GUI_TICKS` | 4 | 0、`off` 或 `false` 关闭重复遍历跳过。1～8 仅允许跳过同一静止模拟刻的重复遍历，不能跨刻或跳过提示框 |

单机和联机都要求 `tt_cnt == 0`、`tick_date` 与 `cmd_epoch` 不变且无命令或模拟刻在途。检查诊断摘要或 `session_exit` 中的 `tt_skip=0/N`，确保打开提示框时不复用可能已失效的数据。

### 16 GB 机器内存不足、存档峰值或 CPU 占用偏高

如果闪退集中在自动存档时，先看任务管理器「性能 → 内存」里的「已提交」用量和上限，记录存档前后还剩多少余量。建议保留 Windows 系统管理的分页文件，并给所在磁盘留出空间。游戏的工作集只反映驻留在物理内存中的部分。仅凭工作集大小或 `0xC0000005` 访问冲突无法认定内存耗尽。

正常游玩无需设置环境变量，也无需修改 `pdx_settings.json`。当前源码的 `Play.exe` 会清除下表相关继承变量，已运行的 Steam 或启动器沿用自己的环境。开发排查按[单项优化实验](BENCHMARKING.md#单项优化实验)直接给游戏子进程传值，每次只改一项，移除变量后重启恢复默认。

| 环境变量 | 默认值与排查方法 |
|---|---|
| `V3PERF_LOW_MEM` | 默认 `auto`。检测到物理内存总量大于零且不超过 17 GiB 时启用，检测失败时关闭。`1` 强制启用，`0` 关闭。控制粒子只读页共享、单机存档缓冲预留、字体只读映射、不可变纹理去重、提交余量检查，以及纹理流送和 DXGI 回收的默认值。关闭后压缩存档仍可流式保存。**注意**：常规与低内存默认均保持 `MIMALLOC_DECOMMIT_DELAY=10`、`MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`；手动设为 `(10, 0)` 可能在 32 MiB 段边界触发持续软缺页震荡（实测 `4.14×`）。 |
| `V3PERF_FORCE_TEX_STREAM` | 默认跟随低内存模式。`1` 请求在创建渲染后端时临时开启纹理流送，返回即还原参数。`0` 禁止补丁干预。游戏本已开启流送时保留原设置和缓存大小。 |
| `V3PERF_TEX_STREAM_MB` | 仅在补丁临时开启流送时生效。缓存大小接受 128～4096 MiB 的十进制整数，未设置或无效时用 2048 MiB。 |
| `V3PERF_DXGI_TRIM` | 默认跟随低内存模式。`0` 关闭，`1` 请求启用。支持 `IDXGIDevice3` 的 DX11 后端在窗口最小化、连续暂停满 30 秒或读档换代时，由渲染线程各尝试一次 `Trim()`。低内存模式下，进程可用提交量降至 2 GiB 或以下也会尝试一次，余量恢复至 3 GiB 后才允许再次触发。实际释放量取决于驱动。 |
| `V3PERF_SHADER_REFLECT_MINI` | 默认在单机与联机均开启。`0` 关闭着色器反射精简，恢复保留完整 `D3DReflect` 对象。 |
| `V3PERF_FONT_MAP_RO` | 默认随低内存模式且仅在非 `-debug_mode` 下开启。`0` 关闭，回退为原生堆拷贝；`1` 可强制启用。若出现 `ERROR_SHARING_VIOLATION` 等冲突，会自动回退原生加载。 |
| `V3PERF_TEX_SHARE` | 默认随低内存 DX11 模式开启。`0` 关闭不可变纹理 SHA-256 去重。 |
| `V3PERF_LOAD_CRASH_GUARD` | 默认在单机与联机均开启。`0` 关闭 `0x1925d40` 读档期空指针守卫。 |
| `V3PERF_BUILDING_EVAL_FAST` | 默认在单机与联机均开启。`0` 关闭 `0x1868f70` 原子引用计数合并。 |
| `V3PERF_STREAM_SAVE` | 默认跟随 `compact_save`，玩家配置开启。仅对符合条件的单机压缩存档边压缩边释放分段。`0` 单独关闭流式保存，保留原有缓冲预留优化。`1` 请求启用，联机仍走原路径。 |
| `V3PERF_SPIN_PARK_US` | 普通工作池线程休眠前的自旋上限，接受 0～200 微秒的整数。默认和无效值均为 `0`，不安装自旋钩子。非零值会额外消耗 CPU 周期，建议保持 `0`。 |
| `V3PERF_POOL_REBALANCE` | 启动期工作池配比调整（`pool_rebalance`）。`v0.5.4` 起默认关闭（`0`）以避免改变 `0x147fa50` 分片诱发联机 `tick=3288` 失步；仅单机高级用户可显式设 `1`（或设 `V3PERF_TASK_N`/`V3PERF_TASK_BN`）启用。 |
| `V3PERF_NO_UPDATE` | 设 `1` 时禁用 `Play.exe` 后台自动更新（等价于在 `--` 前加 `--no-update` 或 `update_config.txt` 写 `auto_update=off`）。 |

### 自治投资、州贸易、VFS、动画池、日志与驱动开关

以下开关供隔离排查使用。常规启动器和公开基准会清理实验变量，按[单项优化实验](BENCHMARKING.md#单项优化实验)检查同一进程的启动与退出摘要。新增的模拟路径仅在单机使用。

| 环境变量 | 默认值与行为 |
|---|---|
| `V3PERF_INVEST_EVAL_FAST` / `V3PERF_INVEST_EVAL_SHADOW` | 快路径默认开启（`0` 关闭）。设 `SHADOW=1` 时在 Release 或诊断构建均会逐位对照真实原生函数，一旦失配自动熔断并记录 `diff_mask`。 |
| `V3PERF_INVEST_STAGE2_FAST` / `V3PERF_INVEST_STAGE2_INLINE_MAX` | 默认开启（`0` 关闭），内联上限默认 `4`（钳制 `0..64`，`0` 禁用小批内联但仍复用暂存缓冲）。默认玩家配置由 `mp_gui_diag` 占用 `0x167fca0`，看到 `enabled=0 hooked=0` 表示本次未运行。 |
| `V3PERF_STATE_TRADES_INLINE_MAX` | `UpdateStateTrades` batch2 原生 `mode=3` 内联阈值，默认 `4`（`0` 关闭，`0..64`，仅单机）。 |
| `V3PERF_STATE_TRADES_DIRTY_CACHE` / `V3PERF_STATE_TRADES_SOA_SHADOW` | `0xda4370` 6-qword 脏追踪缓存默认开启（设 `0` 仅关闭 Phase 3；设 `V3PERF_STATE_TRADES_SOA=0` 关闭全部三阶段；设 `SHADOW=1` 逐项影对比失配熔断）。 |
| `V3PERF_VFS_NEG_CACHE` / `V3PERF_VFS_NEG_CACHE_MODE` | 默认开启且 `MODE=on`（每 64 次命中抽检真实 OS，假阴性永久熔断）；`MODE=measure` 仅统计不拦截，`MODE=off` 或 `V3PERF_VFS_NEG_CACHE=0` 关闭。仅索引游戏核心与直属 DLC，工坊、文档与本地 Mod 始终直查 OS。 |
| `V3PERF_GUI_ANIM_ARENA` | GUI 动画状态池固定基址零搬迁池默认开启（`1`），设 `0` 回退原生 `1.5×` 堆扩容。超 `1 GiB` 或保留/提交失败自动平滑回退原生堆。 |
| `V3PERF_MI_WORKER_COLLECT` | 工作线程滞留回收（`mi_collect(false)`）默认开启，仅在持续内存压力（连续 2 次 `5 s` 采样低余量/高增长）下错峰触发；可用内存充足时私有提交增长也可能触发。设 `0`/`off`/`false` 关闭。 |
| `V3PERF_SKIP_DEBUG_MESH` | 跳过 `gfx/models/debug/*.mesh`（保留 `test_object_mesh` 与贴图，按需懒回退）。默认关闭，实验时显式设 `1`/`on`/`true`。设 `0`/`off`/`false` 关闭。 |
| `V3PERF_TOKEN_LOOKUP_FAST` | `TokenGetString` 无锁侧表与 `WriteIndent` 切片默认开启；设 `0`/`off`/`false` 关闭。 |
| `V3PERF_LOG_FILTER` / `V3PERF_LOG_FILTER_KEEP` / `V3PERF_LOG_FILTER_SUMMARY` | 高频重复非关键日志（含重复 `err(4)`）默认在常规游玩开启（`KEEP` 默认 `5`，`1..64`；`SUMMARY` 默认 `500`，`0` 关汇总）；基准 `record` 模式默认关闭以保 `same_errors` 严格比对，除非显式设 `V3PERF_LOG_FILTER=1`。`level>=5` 与同步/OOS/Tick/崩溃关键词强制豁免。 |
| `V3PERF_DX11_NO_DRIVER_MT` | **默认关闭（opt-in，`Off`）**，防止独显负优化。设 `1`/`on` 强制添加 `D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS`；设 `auto` 仅对共享显存核显生效。失败自动去标记重试 1 次。 |
| `V3PERF_AI_A39_FAST` / `V3PERF_AI_A39_SHADOW` | AI 寻路估时与行军速度缓存（`0x1535440`/`0x1533ae0`）默认开启（`0` 关闭）。设 `SHADOW=1` 时与原生函数逐位对比，失配即熔断回退。`V3_PROFILE` 下 `0x1535440` 避让 `wall_profile`。 |
| `V3PERF_AI_A39_DOT_FAST` / `V3PERF_AI_A39_DOT_SHADOW` | 军队/舰队商品点积快路径（`0x15422b0`，单联机 `role <= 2`，含 `AiDotCache`、UI 读态 `UiDotCache` 及零堆陆军评估）默认开启（`0` 关闭）。设 `SHADOW=1` 失配自动熔断；`V3_PROFILE` 下避让 `wall_profile`。 |
| `V3PERF_MOB_AI_FAST` / `V3PERF_MOB_AI_SHADOW` | 动员 AI 市场估值（`0x15f5be0`）与 Action 19 零堆陆军动员商品计算（`0x1541030`，单联机 `role <= 2`）默认开启（`0` 关闭）。设 `SHADOW=1` 逐项影对比，失配自动熔断回退。 |
| `V3PERF_MOB_OPT_CACHE` / `V3PERF_MOB_OPT_SHADOW` | 动员选项触发器空条件短路（单联机通用）与军事面板 UI 只读缓存（`0x18a92e0`/`0x18a94d0`/`0x18a90b0`）默认开启（`0` 关闭）。设 `SHADOW=1` 逐项影对比，失配自动熔断回退。 |
| `V3PERF_POST_CMD_REFRESH_FAST` / `V3PERF_POST_CMD_REFRESH_SHADOW` | 命令后刷新快路径（GDP `0xde04c0`、政体立场 `0x99cfc0`、预算 `0xe11860`、`0x94dc80` 子并行）默认开启（`0` 关闭）。设 `SHADOW=1` 校验预测未变项，失配即熔断。`V3_PROFILE` 下 28 段探针避让 `timing`/`wall_profile`。 |
| `V3PERF_POP_REWRITE_FAST` / `V3PERF_POP_REWRITE_SHADOW` | 人口重写快路径（`0x0e869c0`，随 `pop_qual_fast` 启用）默认开启（`0` 关闭）。设 `SHADOW=1` 时只读预演预期状态并在单次 `orig_e869c0` 后逐位核对 `diff_mask`（`0x1` IG、`0x2` dst map、`0x4` src map），失配自动熔断。`V3_PROFILE` 下避让 `timing` 与 `wall_profile`。 |
| `V3PERF_POP_AUX_FAST` / `V3PERF_POP_AUX_SHADOW` | 人口辅助快路径（`0xdbd4b0`/`0xe8e400`，随 `pop_qual_fast` 启用）默认开启（`0` 关闭）。设 `SHADOW=1` 在进 `0xdbcf90` 前独立对比（不双调 RNG），失配即熔断并保留原生结果。`V3_PROFILE` 下避让 `wall_profile`。 |

> 排查上述 `SHADOW=1` 熔断问题时，在退出日志或诊断摘要中检查对应模块的 `tripped` 非零、`shadow_mismatches` 或 `diff`/`diff_mask`（如 `ai_a39_fast` 输出 `tripped=%u%u diff=0x%x`）；先单独关闭对应 `V3PERF_*_FAST=0` 复测确认恢复，再反馈脱敏日志。

## 原生 Mod 框架发现与 `doctor` 诊断（`D001..D014`）

内置宿主 `V3Performance\V3ModFramework.dll` 按以下优先级扫描插件，最大目录深度为 `1`，插件 ID 不区分大小写。基准 `record` 模式默认跳过第三方插件。

1. `binaries\V3Performance\plugins\`（**最高优先级**，同名覆盖旧目录）
2. `V3MF_FRAMEWORK_DIR\plugins\`（显式设置框架目录时）
3. `binaries\V3ModFramework\plugins\`（兼容旧手动安装目录）
4. `<userdir>\content_load.json` 中已启用 Mod 的 `<mod>\native\*.dll`（仅在框架配置目录下的 `framework.ini` 中为 `[discovery]` 显式配置 `scan_enabled_mods=1` 时启用；同级后加载覆盖先加载，低于全局 `plugins/`）

使用离线只读巡检工具核查布局、清单哈希、依赖 DAG 与日志状态（不启动游戏、不改文件）：

```powershell
python -B src\framework\tools\v3mf_manager.py doctor --game-dir "<Victoria 3 目录>"
```

| 诊断码 | 检查项 | 常见问题与处理 |
|---|---|---|
| `D001` | `game_install` | 检查 `--game-dir` 下 `binaries\victoria3.exe` 与版本/Build ID。 |
| `D002` | `entry_and_layout` | 核对 `version.dll` 与 `bundled`/`chained`/`standalone` 布局；`chain_dll.txt` 须为安全单层 `.dll` 文件名。 |
| `D003` | `foreign_proxies` | 提示同目录存在其他常见代理 DLL（发生挂钩冲突或闪退时重点排查）。 |
| `D004` | `plugin_manifests` | 检出缺失 `v3mf_plugin_load`/`V3NL_PluginInit` 入口、SHA-256 失配、`min_api_version` 超限、Build ID 不符或旧式 `struct_size < 72` 清单（`PROBLEM` 时仍同时保留告警）。 |
| `D005` | `plugin_inventory` | 明确标注 **`disk_only`**（统计启用/禁用/被覆盖与 `v3nl_compat` 数量；实际加载结果须看 `v3perf_error.log` 或控制台）。 |
| `D006` | `plugin_dependencies` | 检出缺失依赖或循环依赖（修复后重跑）。 |
| `D007` | `ini_syntax` | 检查 `framework.ini` 语法问题及对应 DLL 已移除的残留 `[plugins]` 条目。 |
| `D008` | `crash_guard` | 旧版 `.crash_guard` 由宿主按 ID 跳过一次，管理器只读。 |
| `D009` | `v3perf_logs` | 汇总 `V3Performance\v3perf_error.log` 状态（自动脱敏）。 |
| `D010` | `oos_dumps` | 检查 `<userdir>\oos\` 是否存在联机失步转储。 |
| `D011` | `host_resources` | 检查游戏所在盘剩余空间（空间过低会影响自动存档与更新）。 |
| `D012` | `disk_vs_runtime` | 提示游戏是否正在运行，并重申上述插件状态仅为磁盘静态结果。 |
| `D013` | `plugin_trust` | `untrusted` 表示未授权。`trust_changed` 或 `trust_invalid` 时复核文件来源、版本、权限和当前游戏构建。`unknown_build` 时检查游戏目录和可执行文件。 |
| `D014` | `plugin_quarantine` | 从依赖链右端查找故障插件。对照 `plugins.last.tsv` 和 `v3mf.log` 中的阶段和异常码。`startup` 也可能来自加载期间强制结束进程。 |

退出游戏后，在[权限与信任](../src/framework/README.md#授权与解除隔离)中处理授权或解除隔离。先处理根故障，再检查 `D006`。重新启用插件不会清除隔离。若 `last_reason` 为 `guard_unavailable`，检查框架目录的 `trust\` 是否可写、路径是否过长以及有无其他实例正在加载插件。`FAILED / init` 代表入口主动返回错误，检查所需服务和实际授权即可，无需解除隔离。

用 `-TaskTiming` 诊断摘要核对实际效果。`[low_mem_gfx]` 的 `active=1` 只表示进入低内存模式，`tex_applied=1` 才表示补丁覆盖过参数，`tex_stream_late=1` 表示渲染后端已创建，错过了挂钩时机，`tex_share_hits`/`tex_share_bytes`/`tex_share_full` 反映纹理去重状况。另可核对 `[shader_reflect_mini]`（`replaced`/`unexpected`）、`[font_map_ro]`（`mapped`/`fallbacks`/`sharing_denied`）、`[load_crash_guard]`（`hook`/`guarded`）、`[building_eval_fast]`（`calls`/`shadow_mismatches`）、`[stream_save]`（`saves_streamed`）以及 `[multicore_boost]` 的默认值 `park_hook=0 spin_us=0`。Release 不输出上述摘要。

## 提交反馈

在[问题模板](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md)填写复现步骤、预期和实际结果。只附相关时间段的日志。若当前文件缺少事发记录，也可查看同目录下的 `v3perf_error.prev.log`。

闪退时，`reason=diag_alert` 只表示触发了诊断快照。若没有 `stage=runtime_crash`，请按出错时间查找 `文档\Paradox Interactive\Victoria 3\crashes\` 下对应的文件夹，附上 `exception.txt` 中的异常码和调用栈，以及 `logs\error.log` 末段。注明当时打开的面板、执行的操作和 Mod 加载顺序。

提交前检查日志和截图，遮盖用户名、个人路径、SteamID、聊天内容和其他玩家信息。保留版本、时间、错误码及模块名。无需公开完整存档或整份日志。
