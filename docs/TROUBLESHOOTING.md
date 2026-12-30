# V3 Performance 排错指南

**简体中文** | [English](en/TROUBLESHOOTING.md) · [首页](../README.md)

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。`v0.4.3` 双击 `Play.exe` 默认请求 Steam 启动游戏。用 `--launcher` 或 `--dowser` 可直接打开 Paradox 启动器。

## 如何确认补丁已生效

1. 保持 Steam 运行，双击 `Victoria 3\binaries\V3Performance\Play.exe`。若出现启动器，请在 15 分钟内启动游戏。
2. 打开 `Victoria 3\binaries\V3Performance\v3perf_error.log`。如果目录不可写，检查 `%TEMP%\v3perf_error.log`。
3. 按 `timestamp_utc`（世界协调时）找到本次启动记录。**同一条记录出现 `stage=runtime` 和 `reason=session_active`，表示补丁已进入运行状态。** 只有 `launch_attempt` 或 `launch_result` 时，还不能确认补丁生效。

正常启动也会写入日志。若本次没有运行记录，先检查是否直接从 Steam 库启动，再按下表查看同一时段的 `reason`。若没有生成日志，记下弹窗原文和启动方式即可。

使用[源码构建的插件入口](CONTRIBUTING.md)时，还应在同一条 `session_active` 记录中看到 `bootstrap=plugin_entry`。只有 `stage=plugin_entry` 的错误记录时，按 `reason` 排查凭证或核心模块。若只有启动器记录，请检查宿主是否在游戏进程启动早期加载并持续保留 `plugins\V3PerformanceLoader.dll`。不要用标准包覆盖现有第三方 `version.dll`。

使用[内置链式转发](../README.md#链式转发)时，按本次时间和相同 `pid` 找到另一条含 `stage=version_chain` 的记录（正常为 `reason=chain_ready` 或零导出组件的 `reason=chain_loaded_no_overrides`）。只有 `session_active` 时请检查 `version_orig.dll` 或 `V3Performance\chain_dll.txt`；只有 `version_chain` 时请检查是否通过 `Play.exe` 启动。仅停用优化仍会加载原组件。

## 核对下载与安装

先按[目录情况](../README.md#选哪一种)确认安装方式。以下 ZIP 校验示例仅适用于标准发布包。用过其他版本时，先按[原方式卸载](../README.md#升级与卸载)，勿用标准包覆盖。

> [!WARNING]
> Chrome 提示[“检测到病毒”或“病毒扫描失败”](https://support.google.com/chrome/answer/2898334?hl=zh-Hans)时，先暂停安装，保留安全防护。按下载时间查看 Windows 安全中心的“保护历史记录”或第三方杀毒软件的日志。反馈时附上补丁版本、Chrome 提示原文、安全软件名称及记录中的威胁名称和文件名，隐去个人路径。
>
> “病毒扫描失败”本身不能证明检出了病毒。SHA-256 一致也只能确认文件与发布清单相符，不能排除安全风险。

- 关闭游戏。在[发布页](https://github.com/NoFires/victoria3-performance-improvement/releases)下载同一版本的 Windows ZIP 和 `SHA256SUMS.txt`。在下载目录打开 PowerShell，将下面的文件名替换为实际名称。

  ```powershell
  Get-FileHash -Algorithm SHA256 -LiteralPath '.\V3Performance-v0.4.3-win64-v3-1.15.3.zip'
  ```

- 将输出的 `Hash` 与校验文件中 **ZIP 文件名对应的一行** 比较，忽略大小写。若不一致，停止安装并重新下载。校验文件也列出了各个 DLL 的哈希值，切勿用 ZIP 的哈希值核对 DLL。
- 标准包共 6 个文件。`binaries\` 下应并列放置 `victoria3.exe`、`version.dll` 和 `V3Performance\`。如果其他插件已占用 `version.dll`，请勿覆盖。目录结构见[安装与使用](../README.md#安装与使用)。

## 启动与加载错误

| 现象或日志字段 | 处理方法 |
|---|---|
| Steam 请求后未看到游戏或启动器 | `ok_steam_uri` 只说明 Windows 接受了请求。检查游戏是否已在启动，避免重复运行。若尚未启动，可用 `.\Play.exe --direct` 直接进入游戏。也可用 `.\Play.exe --launcher` 直接调用 Paradox 启动器。 |
| 需要传入游戏参数 | 用 `.\Play.exe --direct -debug_mode` 等命令直启。未指定模式时将参数传给 `dowser.exe`。若 `--steam` 带额外参数或带参数时缺少 `dowser.exe`，可选择保留参数直启或取消。 |
| `exe_not_found` 或 `create_process_failed` | 确认已完整解压，并检查 `Play.exe` 上一级目录中的 `victoria3.exe` 能否从 Steam 正常启动。 |
| `size_mismatch` 或 `sha256_mismatch` | 游戏 EXE 与补丁支持的版本不符。核对 Steam 分支、游戏版本及修改 EXE 的插件。 |
| `open_failed` 或 `hash_failed` | 检查游戏文件的读取权限及占用情况。关闭游戏和占用文件的程序后重试。 |
| `smart_app_control_blocked` 或 `0xc0e90002` | 查看 Windows 安全中心的保护历史记录，核对来源和文件哈希。仍被拦截时保留系统防护，记录文件名和错误码并反馈。 |
| `dll_corrupt_or_blocked`、`load_v3performance_failed` 或 `missing_v3run_export` | 查看 `dll_name`、`dll_subreason` 和 `dll_win32_error`（如有），检查缺失、隔离或混用不同版本的文件。标准版请在游戏目录外核对原包；插件版用匹配构建修复。 |
| `chain_config_invalid`、`partner_missing` 或 `partner_load_failed` | 检查 `V3Performance\chain_dll.txt` 是否为 UTF-8 单行安全 `.dll` 文件名（无路径、`..` 或保留名），以及对应 DLL 是否存在且兼容 x64。转发失败不会阻断 `V3Performance` 加载。 |
| `receipt_invalid`（旧版链式安装） | 若目录中残留旧版 `V3Performance\.chain-install`，请先用旧版链式包卸载恢复原件，再改用新版标准包。 |
| `armed_token_invalid_or_expired` | 关闭启动器，重新运行 `Play.exe` 并在 15 分钟内进入游戏。 |
| `write_armed_token_failed` 或 `steam_uri_launch_failed` | 检查补丁目录是否可写、Steam 是否正在运行。若弹窗提供直启选项，可选择直接进入游戏。 |
| `armed_token_cleanup_failed` | 启动失败后可能仍有有效凭证。退出启动器，从凭证生成时起等待超过 15 分钟后再测试停用。 |
| `infra_sync_fix_skipped` | 本次启动仅跳过联机基础设施同步修复。其他优化继续生效。联机各端请核对新版 `V3TaskQueue.dll` 的 SHA-256 和同次启动的日志。若有一端跳过，此类 `4:Counters` 失步仍可能出现。 |
| `prepare_*`、`mh_*` 或 `v3start_tasks_failed` | 查看同次启动中最早的失败记录，核对游戏版本和其他 DLL 插件。反馈时附上失败模块及其前后的日志。 |

## 游戏内问题

先保留原存档，使用副本测试。对照时保持游戏版本、Mod 播放集及加载顺序相同。要停用补丁，请退出游戏和启动器，确认 Steam 启动项未调用 `Play.exe`、游戏未继承 `V3PERF_ACTIVE=1`，且没有未过期的凭证。从 Steam 库启动后，检查本次是否新增 `session_active`。

| 现象 | 如何定位 |
|---|---|
| 读档失败或进度异常 | 记录该档保存时及读取时是否启用补丁。若能读入旧档，启用补丁另存为新档，再停用补丁读取新档。不要覆盖唯一存档。 |
| 五速画面不流畅或界面不刷新 | 单机五速无操作时会降低刷新频率。移动鼠标、暂停或切回 1～4 速，确认刷新是否恢复。若仍异常，记录游戏速度、镜头距离、界面和自定义 `V3PERF_*` 设置。 |
| 周结算卡顿或闪退 | 记录游戏内日期、实际发生时间与时区、是否自动存档，查找附近的 `reason=diag_alert` 或 `stage=runtime_crash`。说明停用补丁后能否复现。 |
| 联机不同步（OOS）、进房慢或断线 | 说明房主与客户端各自的补丁状态、Mod 配置和发生阶段。核对双方游戏版本，尽可能对照双方均停用补丁的情况。联机时部分优化会自动停用。 |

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

用 `-TaskTiming` 诊断摘要核对实际效果。`[low_mem_gfx]` 的 `active=1` 只表示进入低内存模式，`tex_applied=1` 才表示补丁覆盖过参数，`tex_stream_late=1` 表示渲染后端已创建，错过了挂钩时机，`tex_share_hits`/`tex_share_bytes`/`tex_share_full` 反映纹理去重状况。另可核对 `[shader_reflect_mini]`（`replaced`/`unexpected`）、`[font_map_ro]`（`mapped`/`fallbacks`/`sharing_denied`）、`[load_crash_guard]`（`hook`/`guarded`）、`[building_eval_fast]`（`calls`/`shadow_mismatches`）、`[stream_save]`（`saves_streamed`）以及 `[multicore_boost]` 的默认值 `park_hook=0 spin_us=0`。Release 不输出上述摘要。

## 提交反馈

在[问题模板](https://github.com/NoFires/victoria3-performance-improvement/issues/new?template=bug_report.md)填写复现步骤、预期和实际结果。只附相关时间段的日志。若当前文件缺少事发记录，也可查看同目录下的 `v3perf_error.prev.log`。

提交前检查日志和截图，遮盖用户名、个人路径、SteamID、聊天内容和其他玩家信息。保留版本、时间、错误码及模块名。无需公开完整存档或整份日志。
