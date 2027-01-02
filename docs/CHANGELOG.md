# Changelog

**简体中文** | [English](en/CHANGELOG.md)

本页按版本记录变更。英文页提供历次发布摘要。

## [Unreleased]

## [v0.6.0] - 2027-01-02

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。标准发布包扩充为 **20 个文件**（`V3Performance-v0.6.0-win64-v3-1.15.3.zip`，去掉 `-runtime` 后缀、保留 `-v3-1.15.3` 提示适用游戏版本）。**`v0.5.4–v0.5.7` 标准版可自动升级**：旧更新器换入新版 `Play.exe` 后，下次启动会在最多 5 秒内自动补齐全部 20 个文件并清理旧版退役 DLL（超时或断网时安全降级、零阻塞进入游戏）；手动覆盖 `v0.1.0–v0.5.3` 后也会自动离线清理退役旧文件。

- **统一原生 Mod 框架与五个内置性能插件**　完成 [PR #33](https://github.com/NoFires/victoria3-performance-improvement/pull/33) 架构融合：`V3ModFramework.dll` 成为唯一宿主，移除独立 `V3Performance.dll`、`V3Memory.dll` 与 `V3Scheduler.dll`，将全部性能优化整合为 5 个通过公共插件接口运行的内置插件（`v3_scheduler`、`v3_memory`、`v3_simulation`、`v3_rendering`、`v3_diagnostics`，其中诊断默认关闭、按需开启）。同时正式包含 `invest_stage2_fast` 自治投资二阶段小批内联优化（实测 `0x167fca0` 累计耗时 `-14.5%`）。
- **完整公共插件接口、按需「模组设置」与重型示例**　向插件作者提供 9 类公共服务（任务、内存、游戏数据、文件系统、原生 GUI、DXGI 图形、地图覆盖层、会话、配置）、权限授权与帧级故障隔离，并在源码仓库提供多编译器 SDK 矩阵与独立 Heavy 示例（`11_dispatch_cpp`、`12_gfx_overlay_cpp`）。仅装内置性能插件或普通工坊 Mod 时完全保持原版主菜单与原版多人校验码（`c055`），不启用菜单和图形挂钩；安装任意第三方原生插件后自动在主菜单与局内 Esc 菜单显示中英双语「模组设置」。
- **跨代无感升级、残缺自愈与边缘修复**　新增 5 秒启动前残缺自愈（复用同一后台下载任务、2 次失败冷却与离线 0 插件降级）、自动离线清理 4 个退役旧文件、已验真旧链式 `v3mod_framework.dll` 自动接管、基于 SHA-256 的 `trust/*.allow` 自动续期与隔离标记保活；自动更新器不再锁死单一游戏版本号，并提前就绪下一期 `V3ModFramework\` 目录切换与 Steam 运行中薄转发提示。修复框架解析外层双引号 `"-userdir=..."` 参数含空格时被截断的问题并补充单测。
- **1.15.3 实机单机、可见界面与双机联机验收**　1894 存档 120 天五速对照（原版 `132.478 s` / 迁移前 `main` `17.548 s` `7.55×` / `v0.6.0` 纯性能 `17.664 s` `7.50×`，物理工作集 `-4.03%`，无性能回退，`same_simulation=true`、错误日志零增减），1894 双向读档 `state_sha256` 位一致；Heavy 示例 11/12 在内置优化全开、全关与 `overlay_enabled=0` 下均通过，主菜单与局内 Esc 菜单中英双语、非默认缩放（`1.1`/`1.3`）及真鼠键交互通过；台式主机 + 笔记本客机双端 `v0.6.0` 纯内置实机 5 速联机连续推进 **`1836.1.1 -> 1837.8.4.6`（581 游戏日 / 83 周结）**，双端末 tick 逐位一致、`oos/` 缺失、零报错。详见 [实测记录](RESULTS.md#v060-架构统一实机与双机联机验收)。

## [v0.5.7] - 2027-01-01

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。`v0.5.5` 与 `v0.5.6` 标准版可正常自动更新；仍在使用 `v0.5.4` 的玩家请[手动安装完整包](../README.md#升级与卸载)，以免漏装 `V3ModFramework.dll`。

- **彻底修复限时修正到期闪退**　针对 [#30](https://github.com/NoFires/victoria3-performance-improvement/issues/30) 报告的闪退完成根因定位与重构：单机和联机在提示框打开时一律完整刷新界面，不再复用旧控件树；无提示框时也绝不跨游戏刻或在命令执行期间跳过控件遍历（跨刻降频仍由五速渲染节流负责），避免限时修正到期后继续引用已释放对象。设置 `V3PERF_GUI_TICKS=0` 现在会彻底关闭界面跳遍历。原报告存档仍欢迎复测确认。
- **启动与读档提速、内存峰值继续下降**　新增安全的文件缺失查询缓存，避免加载 DLC 和大型 Mod 时反复检查不存在的文件（实测 1902 战争档与 1920 工业与财富档首个 Tick 分别缩短约 23 秒，VC 1878 端到端总耗时缩短 23.95 秒 / `-16.1%`）；界面动画状态池改为按需提交的固定地址池，消除长局扩容时的双份内存峰值与卡顿；新增低内存压力下的工作线程平滑回收、启动期跳过调试用 3D 模型，以及重度 Mod 重复错误日志去重（不屏蔽联机同步与严重错误）。
- **后期模拟与存档序列化优化**　优化州贸易长尾小批计算与重复估价、自治投资核心定价循环、AI 军事行军估算与评估、命令执行后的冗余界面/状态刷新、人口转移与合并热路径，以及存档序列化期间的动态词条查找；均保持原版模拟规则、计算精度和存档格式不变。
- **插件管理器与实测校验**　统一插件管理器与内置框架的目录扫描规则（支持新版 `V3Performance\plugins\` 与旧版 `V3ModFramework\plugins\`），新增一键离线自检 `doctor` 与旧版插件接口兼容测试。VC 1878 单机实测 7 项运行时校验与抽检合计 173 万次 0 失配，60 天存档与原版逐行一致、错误日志零新增；双端联机长测待后续补充。

## [v0.5.6] - 2027-01-01

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。`v0.5.5` 标准版可正常自动更新。仍在使用 `v0.5.4` 的玩家请[手动安装完整包](../README.md#升级与卸载)，以免漏装框架。

- **提示框稳定性**　针对 [#30](https://github.com/NoFires/victoria3-performance-improvement/issues/30) 报告的闪退，单机和联机在提示框打开时都会完整遍历界面控件，并清除用于跳过遍历的缓存，降低限时修正到期后仍引用旧数据的风险。没有提示框时，原有的空闲刷新节奏不变。尚未取得报告者的原存档，仍需在同一存档上复测。
- **单机投资估价**　合入 [PR #20](https://github.com/NoFires/victoria3-performance-improvement/pull/20)。已有有效订单且无需显示明细时，预先整理估价所需的商品数据，减少重复复制。生成新订单、查看明细和联机估价沿用原有流程。

## [v0.5.5] - 2027-01-01

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。

**升级提醒**　标准包新增 `V3Performance/V3ModFramework.dll`，共 10 个文件。从 `v0.5.4` 自动升级后游戏仍能启动，但旧更新器会漏掉框架。请按[升级指南](../README.md#升级与卸载)手动完整安装一次。源码构建的普通插件版跳过标准包自动更新。

- **战时闪退**　普通、编队和补给寻路在写入前检查路线，补给路线还核对港口连接。海战地图模型在战争迷雾对象更换时清除缓存，数据无效时交给原版刷新。[#27 报告的 RA 战时闪退](https://github.com/NoFires/victoria3-performance-improvement/issues/27)原因仍待确认。如仍会闪退，请按[排错指南](TROUBLESHOOTING.md)提供当时的操作、异常码和调用栈。
- **插件兼容**　内置框架默认加载手动安装到 `plugins` 的兼容插件。只有在 `binaries\V3ModFramework\framework.ini` 的 `[discovery]` 节设置 `scan_enabled_mods=1` 后，才会扫描已启用 Mod 的 `native` 目录。设置 `V3PERF_MOD_FRAMEWORK=0` 可关闭框架。
- **投资估价**　针对 [#26 的 Freight 联用反馈](https://github.com/NoFires/victoria3-performance-improvement/issues/26)，投资估价检测到相关价格函数入口在初始化后被改写时会回退到原版。[测试工具](BENCHMARKING.md)新增跨倍速对照。
- **模拟计算**　州贸易在串行和并行阶段复用商品表缓冲。就业调整按建筑和职业缩小匹配范围。商品表按处理器能力选择 AVX2 或 SSE2，AI 分批筛选到期行动，投资优先级计算按需唤醒工作线程。
- **联机与实测**　新增州贸易、就业及 AI 优化默认覆盖单机、房主和客机，本版尚未完成双机验证。[1902 年战争档 120 天对照](RESULTS.md#v055-战争档回归)的模拟校验一致，报错无增减。RA 10.9 新局正常推进至 1836 年 7 月，尚未验证报告中的闪退存档。[PR #28 合入前的单机数据](RESULTS.md#v055-合入前单机对照)仅供参考。

## [v0.5.4] - 2026-12-30

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。标准发布包由 6 个文件扩充为 **9 个文件**（内置链式转发与双语 Steam 一键启动脚本）。

> **重要提醒与维护节奏说明**
> - **更新节奏放缓**：随着 `v0.5.4` 完成，作者近期的优化灵感已基本掏空，**接下来更新不会再这么频繁**，后续将以维护、游戏大版本适配和社区反馈 Bug 修复为主。
> - **自动更新默认开启**：`Play.exe` 启动游戏后默认在后台静默检查 GitHub 官方 `1.15.3` 发布（游戏 DLL 绝不联网，总探测超时 ≤ 4 秒，离线零阻塞），并在游戏完全退出后原子替换 9 个白名单文件。关闭方式：在 Steam 启动项 `--` 前加 `--no-update`（或 `-no-update`）、设环境变量 `V3PERF_NO_UPDATE=1`，或在 `V3Performance/update_config.txt` 写 `auto_update=off`。**多人联机请务必保持房主与全部客机版本一致。**
> - **Steam 一键启动**：新增 `V3Performance/设置Steam一键启动.cmd` 与 `V3Performance/Setup_Steam_Launch.cmd`；使用前先关闭 Steam，脚本自动备份 `localconfig.vdf.v3perf.bak` 并保留原有启动参数，支持一键还原。
> - **画面防撕裂**：建议在游戏图形设置中开启 **垂直同步（VSync）**，减少五速与交互切帧时的画面撕裂。

### 自动更新与双语 Steam 一键脚本

- **`Play.exe` 后台静默自动更新（默认开启）**：仅在 `Play.exe` 内运行（全部游戏 DLL 零联网）。使用动态加载 `System32` 的原生 WinHTTP（禁用重定向），按 `HTTPS_PROXY`/`HTTP_PROXY`/`ALL_PROXY` → Windows 系统代理 → 直连 → 本机常见代理端口 `127.0.0.1:{7890,7897,10808,10809}`（200 ms 探测）自适应连接；仅放行官方 GitHub 域名白名单，严格校对语义化版本与 `1.15.3` 匹配，使用 `BCrypt` 流式核验 `SHA256SUMS.txt`（压缩包与成员双重校验，拒绝 zip-slip / ZIP64）；等待 `victoria3.exe` 完全退出后备份至 `.update_backup/` 并仅原子替换 9 个白名单文件（绝不触碰 `version_orig.dll`、`chain_dll.txt`、`update_config.txt`），失败全量回滚，脱敏结果写入 `V3Performance/updater.log`。
- **双语 Steam 一键启动（9 文件）**：新增 `V3Performance/设置Steam一键启动.cmd`、`V3Performance/Setup_Steam_Launch.cmd` 与 `V3Performance/setup_steam_launch.ps1`（`-Lang auto|zh|en`、`-Action menu|install|uninstall|status`）。完整 VDF 解析器检测运行中的 `steam.exe` 拒绝并发写入、剥离旧 BOM 并以无 BOM UTF-8 原子替换写入、识别并保留 `--no-update`/`-no-update`/`--steam-wrap`/`-steam-wrap` 及原有 `%command%` 包装器；亦支持手工配置 `"<游戏路径>\binaries\V3Performance\Play.exe" --steam-wrap -- %command%`。

### 流畅度、放大流送与战争动员响应（Stage B）

- **纹理上传令牌桶（`tex_upload_pace`）**：拦截 `0x3c89120` 对低内存模式上传流量限速（默认 `24 MiB / 16 ms` 或 `6` 次/`16 ms`，淘汰释放零延迟，`V3PERF_TEX_UPLOAD_BUDGET_MB=0` 关闭），放大突发 `pk_tex_up` 耗时压降 **`-51.6%`（`326.54 → 158.07 ms`）/ 上传次数 `-65.9%`（`246 → 84`）**。
- **帧率平滑与零丢点击唤醒（`pace`）**：改用平滑 EWMA 帧率斜坡（`clamp_pace_max_ms >= 16 ms`）、单机 `MsgWaitForMultipleObjects(..., QS_ALLINPUT)` 立即响应点击并保持 `yield=256`；保留五速挂机默认 `50/150 ms`（防止 45 W 笔记本高帧数额外功耗，`frames_rendered` 由 `2,819` 回落至 `1,638`，`-41.9%`）。
- **远景休眠滞回与只读缓存扩展**：`diorama_opt` 增加隐藏侧 10% 滞回区间 `[cutoff, 1.1*cutoff]`（拉近当帧即恢复）并修复 `logic+0x114 → logic+0x08`（`CDate`）失效读取；`marker_diff` 阈值由 `8 → 0`（VC 1878 60 天命中 `119 → 85,937`，**`722×`**）；`military_cache` 由 4 处扩至 7 处 `0x2315890` 绑定（`0x1a86b90`、`0x1a87350`、`0x1a87440`，隔离 Mode 5/6）并同步修复 `logic+0x08`。
- **战争动员与舰队出发加速（SP+MP）**：新增 `formation_astar_fast`（`0xcbff00`，`891/891` 影子校验 `0` 失配、`0` 回退）与 `navy_ai_prep_fast`（`0x167e0f0`，`15,782/15,782` 影子校验 `0` 失配、`0` 回退），并补齐 `supply_astar_fast`（`0xcbe060`）缺失调用点 `0xcc145d`/`0x1558183` 与 `self+0x28=0` 清零。

### 16 GB 物理笔记本验证与直启 `mimalloc` 修复

- **直启 `mimalloc` 环境变量修复**：在 `version.cpp` `DllMain`（`kActivateByEnv`）调用 `v3::memory::prepare_environment()` 并在 `options.cpp`/`engine.cpp` 接通 `V3ApplyMemoryDefaults()`，根治直启时 `mimalloc_opts_mismatch`（恢复 `mem_ready=1`、`0,10,100`、`aband=1`）。
- **16 GB 笔记本实测（14C/20T、16 GB RAM、VC 1878 60 天 + `SAV0103` 纯 `auto` 默认，磁盘画质文件未改）**：稳态 `Private Bytes` **`14,377.7 MiB`**（较 `v0.5.1` `15,609.1 MiB` 降 **`-1.20 GiB`**，较 `v0.5.0` 累计 **`-3.90 GiB`**）、自动存档峰值 **`15,305.4 MiB`**（较 `v0.5.1` `17,276.0 MiB` 降 **`-1.92 GiB`**，压入 16 GB 物理内存线内）、`WS 3,309.8 / 3,612.0 MiB`、`pf_60d` **`359,704`**（较修复前 `466,003` 降 **`-22.8%`**，较 `v0.5.1` 降 `-9.1%`）。详见 [RESULTS.md](RESULTS.md)。

### 多人联机同步、公网传输与正式版 Debug 日志

- **纯原版 vs `v0.5.4` 对照定性**：纯原版 `1.15.3`（`V3PERF_ACTIVE=0`）实测启动后仅 **`25 s`（第 7 游戏日 `1878.10.8.12`）**即爆 `55:MilitaryFormations` 原生 OOS；4 向 `seed_trace`（`593/593`）与 PE `0x147fa50` 分析证实 `pool_rebalance`（`12,6 → 14,4`）会改变 `[pool+0x648]+1` 分片边界（`15` vs `13` vs `11`）并在 `tick=3288 (1881.1.1.6)` 确定性触发 7 类失步（两轮独立校验和逐位一致）。`v0.5.4` 将 `pool_rebalance` 改为**默认关闭**（`V3PERF_POOL_REBALANCE=1` 显式单机启用）并将 `multicore_boost` 的 `trade_grain`/`ai_lpt` 收紧至纯单机，恢复 **`3,323` 刻（`830.75` 游戏日 / `22.6` 分钟，约原版游戏日数的 `>118×`）** 连续零失步，随后复现既有 `tick=3324` 失步。
- **公网入房传输优化（`join_transfer`）**：正式版默认启用 `due()=16 ms` 早轮询、`0x3677837` `5 → 1 ms` 休眠与 `chunk <= 491,520 B` / `sim 2 → 3`（`V3PERF_MP_NET_OPT=0` 可关闭；原版 `0x3670689` 已将 `NetTick` 设为 `THREAD_PRIORITY_ABOVE_NORMAL`，本版未额外声称线程提权收益）。复用 `mp_gui_diag::kHookXferStart` 避免 `0x366bae0` 重复挂钩。
- **正式版联机 Debug 日志补强**：`v3perf_error.log` 新增脱敏 `ram_total_mb`、`ram_avail_mb`、`low_mem_mode`、`cpu_logical`、`cmd_taskthreads`、`env_overrides`（26 个 `V3PERF_*` 键），`oos_diff` 展示上限 `16 → 32`（超额追加 `(+N_more)` 与 `cnt_mismatch`），新增正式版 `[diag_sync]`（含房主 `first_diff_h`）、`[diag_runtime]` `last_h`/`gen`、`[diag_mp_modules]`、`[diag_net_opt]`，并将 `discon` 展示上限由 `4 → 8`。Issue 模板同步提醒提交双端 `v3perf_error.log`、`oos/` 与 `updater.log`。

## [v0.5.3] - 2026-12-30

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。本版在 `v0.5.2` 基础上新增五项零画质/规则损失的内存与稳定性优化，并统一内存回收延迟为 `(10, 100)`（`v0.5.2` 历史章节保持不变）。详见[实测记录](RESULTS.md#v053-内存与稳定性补强tier-1)与[架构说明](ARCHITECTURE.md#16-gb-机器的内存峰值控制)。

### 主要变化

- **着色器反射精简（`shader_reflect_mini`，SP+MP 默认开启，`V3PERF_SHADER_REFLECT_MINI=0`）**：拦截 `0x3c9c5f0`，将 `[shader+0x28]` 替换为单块分配的轻量 COM `MiniReflection` 并释放原 `D3DReflect` 对象，保留 `[shader+0x30]` VS DXBC 与描述/输入参数/绑定查表（按名二分，保持原索引顺序）。
- **字体只读文件映射（`font_map_ro`，低内存且非 `-debug_mode` 开启，`V3PERF_FONT_MAP_RO=0|1`）**：拦截 `0x3ab0cd8`，以 `FILE_SHARE_READ` 内核级拒写打开 `[rsp+0x40]` 已解析的字体路径并映射为 `PAGE_READONLY` / `FILE_MAP_READ` 可丢弃页，配自定义 `unmap` 分配器；共享冲突、归档、大小不符或表满（256 槽）均干净回退原生堆拷贝。
- **不可变 DX11 纹理去重（`tex_share`，低内存，`V3PERF_TEX_SHARE=0`）**：移除 64 MiB 载入期拷池，改为纯标量 FIPS 180-4 SHA-256 与 `8,192` 槽紧凑表（`< 2 MiB`）去重同设备 `IMMUTABLE` + 独占 `SRV` 纹理（完整覆盖 `count==2` 成对重复，上限 8 MiB），沿用 `close_lock → lock` 设备退出同步与 1.5 s 闲置释放。
- **读档期空指针守卫（`load_crash_guard`，SP+MP，`V3PERF_LOAD_CRASH_GUARD=0`）**：拦截 `0x1925d40`，仅在 `app`/`logic`/`[logic+0x120]` 任一为空时返回引擎自有无效哨兵 `[0x5ca72f8]`。
- **建筑估价去冗余原子锁（`building_eval_fast`，SP+MP，`V3PERF_BUILDING_EVAL_FAST=0`）**：拦截 `0x1868f70`，将同对象双份 `shared_ptr` `lock inc`/`lock xadd -1` 减半为 2 次并保留归零释放与定点算术。
- **健壮性修复**：`mesh_share` 增加 `close_lock → lock` 等待在途 `Release()`；`low_mem_gfx` 解耦 `modifier_pool` 与 `V3PERF_FORCE_TEX_STREAM=0`；`options.hpp` `expected_segment_delay()` 精确解析 `[INT_MIN, INT_MAX]` 自定义延迟；`invest_priority_fast` 与 `pop_set_fast` 改用 `new (std::nothrow)` 判空回退；`infra_parallel` 改用 `SRWLOCK` 消除 `-DV3_PROFILE` `atexit`；`font_map_ro.hpp` 补齐 `WIN32_LEAN_AND_MEAN`/`NOMINMAX` 宏守卫。
- **回收延迟定稿 `(10, 100)`**：常规与低内存模式统一 `MIMALLOC_DECOMMIT_DELAY=10`、`MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`（保留显式环境变量覆写），根治低内存 `(10, 0)` 在内存释放后落入 32 MiB 段边界导致的 `4.14×` 软缺页震荡。

### 实测与限制

- 32 GiB 台式机 `V3PERF_LOW_MEM=1`（无 `-debug_mode`，VC 1878 60 天 + `SAV0103` 压缩存档）相对 `v0.5.2 (10, 0)`：`Private Bytes -468.4 MiB`、`allPrivPk -521.7 MiB`、`peak_pf -484.2 MiB`、`WS -542.4 MiB`、`miCommit -213.9 / -246.2 MiB`、`GPU Commit -46.7 MiB`、`pf60 -4.7%`（47.891 s）；`SAV0103` 通过 `testzip` 校验且模拟等价，磁盘 `pdx_settings.json` 保持未改。
- 常规 32 GiB 模式（标准 VC 1878 60 天）：`48.231 s`（相对 `v0.5.2` `48.206 s` 持平），`Private -124.8 MiB`、`WS -316.2 MiB`、`sim=231cc0ab641f`。
- `-TaskTiming` 遥测：`shader_reflect_mini` 替换 5,039 着色器（剔除 19,553 cbuffer / 436,324 变量，仅占 `6.31 MiB`，`unexpected=0`），`font_map_ro` 映射 52/52 字体（`180.0 MiB`，`fallbacks=0`），`tex_share` 命中 80 次 / `32.92 MiB`（`full=0`），`building_eval_fast` 988,696 次影子校验 `0` 失配。
- 尚未在 16 GB 物理笔记本上复测本版变更；`v0.5.2` 既有数据独立保留，不与本版台式机差额相加。

## [v0.5.2] - 2026-12-30

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。本版重点降低自动存档和地图更新时的内存峰值。16 GB 电脑默认启用低内存模式，无需调整画质或启动参数。

### 主要变化

- 单机压缩存档按任务预留写入缓冲，逐段释放已消费的数据。写入量超出预估时仍由游戏扩容。
- 地图边界临时表按实际行数预留，减少空闲工作线程的内存开销。低内存模式下，单机城市地图反复申请同一段内存时，可在余量充足时短暂复用一个 mimalloc 缓存槽。
- 减少寻路、建造估价、人口计算和迁移排序的重复分配。低内存模式可共享相同的不可变 DX11 模型缓冲。
- 联机仍沿用 v0.5.1 的基础设施同步修复。建议所有玩家更新到同一版本并核对校验文件。

### 实测与限制

[分项实测](RESULTS.md#mimalloc-段复用地图边界与并行存档)使用 32 GiB 主机强制开启低内存模式，对照为已包含前几轮优化的开发版。最后一组改动使 1894 海军档和 1878 Victorian Century 大档的私有提交峰值分别下降 **258 MiB** 和 **623 MiB**。私有工作集基本持平。两档缺页率分别下降 17.0% 和上升 1.9%，未确认模拟提速。

标准 120 天单机对照的模拟、存档状态和错误记录一致。大档另测仍有海战提示标识与少量日志差异。旧版曾在读档时访问尚未初始化的游戏状态，本版未确认修复。尚未验证 16 GB 实机长期闪退率和本版双端联机表现。

## [v0.5.1] - 2026-12-29

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。**16 GB 电脑默认启用低内存模式**，无需修改画质设置。

### Changed

- **内存与存档**。物理内存不超过 17 GiB 时，若游戏未开启纹理流送，补丁会临时启用 2048 MiB 缓存。进程可用提交量降至 2 GiB 时请求 DX11 回收闲置资源。低内存模式按实际数据量为单机未压缩存档预留空间。单机压缩存档在所有机型上边压缩边释放已读取的分段。
- **投资与调度**。单机自治投资跳过不可能选中的分支，合并商品估价计算，保留随机数抽取顺序。调度器优先使用性能核，细分州贸易任务，并优先派发预计耗时较长的 AI 更新任务。

### Fixed

- 缩小每个工作线程的补给路线缓存。寻路临时数组分配失败时清理整组数组并回退到原版，避免下次搜索访问不完整的数据。
- **v0.5.1 同版更新**。联机时，房主和客机都按顺序更新各州基础设施，避免多个线程同时写入交通网络引发 `4:Counters` 失步。单机仍并行更新。若这项修复无法安装，仅跳过此项并记录 `infra_sync_fix_skipped`，内存、调度等其他优化继续运行。已下载旧包的玩家请重新下载，并让联机各方核对同一份 `SHA256SUMS.txt`。

### Verified

- 在 32 GB 主机上强制开启低内存模式，用 1894 年存档回放 120 天。与停用补丁相比，进程提交峰值降低 **2.85 GiB**，模拟与存档状态一致，错误无增减。与已包含低内存模式的开发版 `72e7a42` 相比，未压缩和压缩存档两组的峰值分别降低 **239 MiB** 和 **38 MiB**。每组各测一次。停用补丁后，两种存档均可读回并继续推进 16 个游戏时刻。
- [此前的双机测试](RESULTS.md#vc-1878-单机与双机)未再出现 `4:Counters` 差异，其他类型的联机失步仍有可能发生。本版尚未在 16 GB 实机上测量长期闪退率。若自动存档时仍闪退，请参考[内存排查](TROUBLESHOOTING.md#16-gb-机器内存不足存档峰值或-cpu-占用偏高)。

## [v0.5.0] - 2026-12-29

适用于 Steam 版《维多利亚 3》1.15.3（Windows x64），**支持单机与多人联机**。标准包内置链式转发。若已有第三方 `version.dll`，请先查看[安装指南](../README.md#安装与使用)，确认原组件允许改名和稍后加载。无链式候选且未激活时，不创建线程或写入日志。

### Added
- **3 日联机 OOS 校验无锁加速（`oos_checksum_fast`）**：`0x3e4b180` 跳过全局读写锁直读启动期不可变 `max_token` 并内联 2B Fletcher-16，`0x3de69f0` 针对小包（`<= 8 B`）展开并配 `4096 B` 无除法分块折叠（精确保留 `0xffff`）；双钩均为零栈帧叶函数（`push=0/sub rsp=0/call=0/emutls=0/lock=0`），与 `formation_trace` 无冲突组合，可用 `V3PERF_OOS_CHECKSUM_FAST=0` 或 `V3PERF_OOS_FLETCHER=0` 独立开关；同时惠及二进制存档序列化。
- **Wave 3 自治投资优先级并行预计算（`invest_priority_fast`）**：以纯 MinHook 拦截 `0x166b2d0`（随 `queue_eval_fast` 启用，自动避让 `wall_profile`），对 `64–512` 州大国使用常驻轻量工作池克隆 `cand` 并行预计算、以非阻塞 `g_wave3_busy` 防重入，并将 `0x166d010` 内联 PRNG 拆回调用线程按原序严格串行提交；可用 `V3PERF_WAVE3=0`、`V3PERF_WAVE3_MIN_STATES` 与 `V3PERF_WAVE3_SHADOW=1` 控制。
- **联机安全空闲 GUI / 渲染墙钟节流（`pace` / `gui_update_fast`）**：仅对 `mp_role == 1 || 2` 五速空闲启用纯墙钟 `50 ms`（20 Hz）渲染与 `0x38cfe00` 跳遍历（不触碰 `on_poll`/`on_sleep`，不使用单机 `4 tick` 逻辑），叠加 `MsgWaitForMultipleObjects(..., QS_ALLINPUT)`、`150 ms` 前台输入窗及 `tt_cnt`/`cmd_epoch`/`dirty_150`/`focus_same` 实现 `<1 ms` 即时唤醒；可用 `V3PERF_MP_PACE_MS=0` 关闭或在 `[25, 100]` ms 调节。
- **`UpdateStateTrades` (`0xda4650`) 原地零拷贝快照**：`simulate_flag==1` 路径跳过每次 8 张堆上 `GoodsMap` 深拷贝释放，改为 32B 栈快照与 RAII 原地修改还原（84% 命中，删零及空表安全回退）；可用 `V3PERF_STATE_TRADES_P1=0` 关闭。

### Fixed
- **修复《维多利亚 3》1.15.3 原版引擎 `CTickTask_UpdateStateInfrastructure` (`0xdde080`) 联机多核竞态 OOS（`infra_sync_fix`）**：原版并行分块跨过 `PAVED_ROAD_MIN_INFRASTRUCTURE` 时无锁并发写共享旅行边 `[edge+4]` 与 `[world+0x4958]`，导致不同核数（如 8C/16T 房主 vs 14C/20T 客机）在同刻触发 `4:Counters` (`travel_connection`) 假 OOS；仅在联机（`mp_role == 1 || 2`）将 `0xdde080` 标志位切为确定性单遍串行位 `2`。单机保持原路径，联机可用 `V3PERF_INFRA_SERIAL=0` 关闭。
- **清除热路径 MinGW `emutls` 与诊断锁开销**：移除 `goods_price_fast` Release 无效 `thread_local` 统计计数器，以及 `oos_checksum_fast` / `state_trades_p1` 热路径逐次 TLS 与原子计数。

### Verified

五组单机存档均在五速下计时 120 天，沿用原版基线。[完整数据与测试条件](RESULTS.md#五组-120-天实测)

| 存档与 Mod | 原版 → `v0.5.0`（秒） | 加速比 | 推进速度（天/秒） | 常规日均（秒） | 周结算日均（秒） | 周结算日峰值（秒） | CPU 周期变化 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1894 · 大不列颠<br>[海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) 和 [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) | 26.782 → 17.224 | **1.55×** | 4.48 → 6.97 | 0.177 → 0.107 | 0.483 → 0.350 | 0.568 → 0.437 | -23.6% |
| 1902 · 多线战争<br>[海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) 和 [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) | 34.263 → 21.702 | **1.58×** | 3.50 → 5.53 | 0.234 → 0.142 | 0.598 → 0.418 | 0.653 → 0.467 | -29.9% |
| 1920 · [工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) | 50.985 → 35.600 | **1.43×** | 2.35 → 3.37 | 0.318 → 0.215 | 1.070 → 0.790 | 1.405 → 0.962 | -22.9% |
| 1878 · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) | 258.408 → 100.428 | **2.57×** | 0.46 → 1.19 | 1.698 → 0.668 | 4.912 → 1.858 | 6.928 → 3.365 | -49.6% |
| 2009 · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) | 297.052 → 59.777 | **4.97×** | 0.40 → 2.01 | 0.556 → 0.290 | 14.102 → 1.762 | 109.960 → 2.602 | -61.2% |

2009 年存档的周结算日均耗时从 14.102 秒降到 1.762 秒，峰值从 109.960 秒降到 2.602 秒。

- **1878 单机短测**。60 天耗时从 156.525 秒降至 51.173 秒（**3.06×**）。Wave 3 的 11,158 次影子校验全部一致。排除 66 处海战提示标记后，存档逐字节一致。
- **1878 双人联机**。客机从 0.253 提高到 0.7205 天/秒（**2.85×**），房主从 0.579 提高到 1.1328 天/秒（**1.96×**）。原版平均速度取自早期 50.25 个游戏日，补丁版取自约 20 分钟的测试。
- **同步情况**。本轮未复现 `4:Counters` 失步。前 3,323 刻保持同步，第 3,324 刻出现 `RANDOM_COUNT` 失步。[双机计时与同步记录](RESULTS.md#v050-联机与单机实测)

## [v0.4.4] - 2026-12-29

适用于 Steam Windows x64 的《维多利亚 3》1.15.3。**单份标准发布包已内置链式转发**，不再提供独立链式双包与 DPAPI 安装器。

### 如何兼容其他第三方 `version.dll`
1. **最简方法（推荐）**：把游戏 `binaries\` 里原有的第三方 `version.dll` 改名为 **`version_orig.dll`**，然后直接解压本单 ZIP（放入本包的 `version.dll` 和 `V3Performance\`），无需安装器或任何额外配置即可共存。
2. **自定义文件名**：如果不想叫 `version_orig.dll`（或该名已被占），在 `binaries\V3Performance\chain_dll.txt` 里写一行你改后的 `.dll` 文件名（例如 `my_loader.dll`，自动忽略空行与 `#` 注释），即可按自定义名加载。
3. **直启/更新与插件说明**：即使不走 `Play.exe` 直接从 Steam 启动原版，或未来游戏更新版本，本包的 `version.dll` 仍会继续代为转发改名后的第三方 DLL（`V3Performance.dll` 仍严格校验 `1.15.3`）；若第三方加载器原生支持 `plugins\` 目录，也仍可通过源码构建 `-Plugin`（`plugins\V3PerformanceLoader.dll`）。

### Added
- **统一单 ZIP 链式转发**：`version.dll` 预解析系统原生全部 17 个导出至内存表（免 `.idata` 硬编码、避免 Loader Lock 死锁、兼容 Wine/Proton），默认查找 `version_orig.dll`，支持 `V3Performance/chain_dll.txt`（UTF-8、可选 BOM、空行与 `#` 注释、安全文件名校验）自定义目标；无链式候选且未激活时零线程零日志返回；原版直启与游戏更新日仍可转发原组件（`V3Performance.dll` 仍严格校验 `1.15.3`）。
- **混合大小核与笔记本专项优化**（思路参考 MIT 许可的社区性能优化实践，已对照 `1.15.3` 独立复核实现）：
  - `V3Scheduler.dll` 动态关闭 Win11 EcoQoS（`PowerThrottling`）节流，并兼容 Win11 闲置核心停放（Core Parking），仅排除他进程独占核。
  - `version.dll` 在激活启动且未显式指定 `-taskthreads` 时，经 `GetCommandLineW` IAT 安全路径零竞态自动追加混合核推荐 `-taskthreads`（纯原版直启零介入；同构 CPU 不修改）。
  - 帧限器 `0x0682060` 在 `0x37c0bec` 高频自旋等待时每 256 次调用让核（`SwitchToThread()`），降低前台渲染抢核。
- **经济与就业热路径加速**（零跨调用缓存、零堆分配、100% 逐位等价、单机与联机均适用）：
  - `goods_price_fast`（随 `market_delta_fast` 启用）：`0x148b030` / `0x148b170` 原地加减（零和无副作用回退原函数）；`0x148a380` / `0x148a570` 消除 `int16 * 100000 / 100000` 往返乘法并用单调游标加速有序 breakdown 查询（含溢出与无序回退）。
  - `employment_commit_fast`（随 `pop_qual_fast` 启用）：`jobs` `0xa39bd0` 内联人口查表并融合首遍求和、`support` `0xe79b80` 空表快退与单遍 Robin Hood 探测、`dependents` `0xe709e0` 消除往返定点数乘法（含符号与溢出守卫）、`erase_id` `0x95b640` 便携 SSE2 扫描与保序 `memmove`。
- **联机评测工具增强**：`scripts/mp_run.py` 新增共享 `shadercache`（NTFS 目录联结免冷启重编，可用 `--no-shared-shadercache` 关闭）、默认 `borderless_fullscreen` 的 `--display-mode`、`--taskthreads auto` 以及 `--fps-cap` / `--vsync` / `--no-vsync`；`FULL` 模式支持搭配 `--mp-unlock 96`，`scripts/mp_compare.py` 同步支持解析。

### Changed
- **统一单机与联机确定性加速（`role <= 2`）**：15 项确定性与本地渲染优化（`cnpm_fast`、`migration_commit`、`migration` 复制路径、`pop_fast`、`pop_set_fast`、`parallel`、`military_cache`、`diorama_opt`、`marker_diff`、`state_trades_fast`、`queue_eval_fast`、`market_delta_fast`、`astar_fast`、`fast_paths`、`supply_astar_fast`）全部对单机/客机/房主生效，仅拒绝 `role > 2`；`migration_direct_lookup` 维持仅单机启用以对齐联机与换代安全不变量。
- **[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 8.5 分钟合并长跑验证**：异构双机（8C/16T 房主 + 14C/20T 笔记本客机，`taskthreads=12` + `fps_cap=60` + EcoQoS 关闭 + Wave 2）下，客机 `50.25d` 由 `198.67 s` 降至 **`114.94 s`**（**`1.73×`**），`151.75d` 由 `471.84 s` 降至 **`315.91 s`**（**`1.49×`**），`260d` 稳在 `0.469 d/s`；州贸易 `5c762b0` **`2.20×`**（CPU **`-60.7%`**），就业 `5c76310` **`1.66×`**；房主 `50.25d` 降至 **`66.58 s`**；退出前净快照 **`checks=1,038/1,038`**（`WM_CLOSE` 前 `1,295/1,295`）、逐刻 **`1,616/1,616`**、三块人口见证 **`78/78`** 全零差异。详见 [实测结果](RESULTS.md)。

### Fixed
- **修复热加入、重同步与并行重试 4 处边界问题**：完善 `session_reset` 重同步待决状态清理、`join_deflate` 首局放行与 `travel_view` 独立容量维护、`cnpm_fast` 每批 `job_.retry` 清零，并收敛 `updateai_phases::selected()` 仅在无冲突的 4 位 `paired` 模式下启用（消除 `-TaskTiming FULL` 下 `0x165c4c0`/`0x16e1e40`/`0x237d440` 重复挂钩）。
- **修复 Win11 核心停放（Core Parking）误判**：`scripts/mp_run.py` 与 `V3Scheduler.dll` 不再排除闲置停放核（`Parked=1`），12700H 真机 `--taskthreads auto` 正确解析为 `12`。
- **`state_trades_fast` / `queue_eval_fast` 会话安全加固**：`ScopeState` 绑定角色并在跨角色切换时毒化缓存；`queue_eval_fast` 入口新增 `session_reset::changed` 换代递增全部 5 个 epoch。

## [v0.4.3] - 2026-12-27

适用于 Steam Windows x64 的《维多利亚 3》1.15.3。本次更新沿用 v0.4.3 版本号。之前下载过 v0.4.3 的玩家请重新下载，退出游戏后再替换文件。如果已有其他工具提供的 `version.dll`，请勿直接覆盖，参阅[安装指南](../README.md#安装与使用)。

- 双击 `Play.exe` 默认通过 Steam 启动。请在 15 分钟内完成启动器操作。`--launcher` 可直接打开 Paradox 启动器，`--direct` 可直启游戏。
- 修正并行人口计算在线程创建失败时的任务分配。五速等待、渲染和界面回调返回时重新检查对局状态，减少换局和退出时使用旧状态的风险。
- 联机命令计数保留完整的 32 位返回值。玩家版日志保留最长卡顿记录，标明差异转储计数的客户端来源。同步校验对应的游戏时点和进房分段耗时仅在诊断构建中提供。
- **造船队列批处理**。单机和联机都在同一次刷新内复用舰船统计，保留每条命令的原生建筑刷新和版本更新。
- **进房重建加速**。有玩家加入时，房主自动减少重建战斗单位状态时的重复计算。
- **军事编队区域排序**。单机、房主和客户端都在并行任务完成后按相同顺序整理待更新区域，保留原有成员。
- 三项优化已并入同一正式包，原有 27 项继续生效。房主和客户端建议使用同一份新包，正常运行 `Play.exe` 即可，无需设置环境变量。
- **已知问题**。此前的双机长测在第 264 次校验出现人口等类别的不同步。三项合并后的正式包尚未完成双机长测，偶发退出崩溃仍在排查。
- 发布包仅含 `Play.exe` 和 5 个 DLL。项目及第三方许可随启动器内嵌，可通过 `Play.exe --licenses` 查看。
- 首页和技术指南增加英文入口，补充基准复现范围、排错步骤和百年测试的已知差异。
- 启动错误提示改为核对下载来源、文件校验值和系统保护记录。发布说明按标签从本文件提取。

## [v0.4.2] - 2026-12-26

### Added
- **升级版 `v3perf_error.log` 与 Stage M1 `mp_gui_diag` 只读运行期诊断**：
  - 全链路启动与运行记录：`Play.exe` 记录 `launch_attempt`/`launch_result`，`version.dll` 标记 `V3PERF_ACTIVATE_VIA=env|token` 并在 `.launch_armed` 失效/过期时写入详细原因；`v3perf_error.log` 日志轮转阈值提升至 `2 MiB`。
  - 运行摘要输出 **49 个字段**（6 个任务计数和 43 个扩展计数）（含 `queue_eval_fast` `qev_*` 与 `gui_update_skip` `gui_upd_*` 等全部 v0.4.x 计数），在崩溃、每 60 秒活跃快照与进程退出时自动输出（基准测试 `V3PERF_TEST_TRACE` 模式下零额外盘写）。
  - **Stage M1 `mp_gui_diag` 只读遥测（12 项只读观测点，零模拟/联机/画质改动）**：记录首 14 天逐日与 Top-8 最慢过周日耗时拆解（`qev_0918`、`inv_167fca0`、`gfx`、`sess`）、`CPdxLog::Log` 去重错误环（自动脱敏用户目录路径）、`>= 1.5 s` 卡顿与 OOS / 断线即时告警落盘、OOS 分类差异、Nakama/Steam 断线记录（SteamID 自动哈希脱敏）、静默联机点击丢失与房主进房统计。
- **`Play.exe` 启动加固与防呆预检**：
  - 彻底解除 `Play.exe` 对 `V3Memory.dll` 的静态导入依赖（PE 导入表仅含 Windows 系统 DLL 与 UCRT）。
  - 新增 **5-DLL 启动前预检**（`binaries\version.dll` 与 `V3Performance\{V3Memory,V3Scheduler,V3TaskQueue,V3Performance}.dll` 存在性、非零体积、x64 PE32+ 头、SHA-256 及 `LoadLibraryExW(..., DONT_RESOLVE_DLL_REFERENCES)` 镜像校验），针对 **Windows 11「智能应用控制（Smart App Control）」拦截（`0xc0e90002` / Win32 `4551`/`577`）**提供专属中英文弹窗指引。
  - 修复 `dowser.exe` 启动后静默退出的问题：等待退出码并在退出码为 `0` 时探测 `bootstrapper-v2.exe` / `Paradox Launcher.exe` / `victoria3.exe` 存活；若启动器异常退出或未拉起，自动弹出中英文对话框提供「一键跳过启动器直接启动游戏（保留当前已启用 Mod 与全部性能优化）」回退选项。
- **外部贡献者文档中心**：新增 [docs/CONTRIBUTING.md](CONTRIBUTING.md) 以及 `docs/` 下的架构说明（[docs/ARCHITECTURE.md](ARCHITECTURE.md)）、引擎逆向参考（[docs/ENGINE_RE_NOTES.md](ENGINE_RE_NOTES.md)）与后续路线图蓝图（[docs/ROADMAP_SPECS.md](ROADMAP_SPECS.md)）。

### Changed
- **许可证升级至 `MITNC-1.1`（`MIT + No Capture License`）**：将项目主许可由 `MITNC-1.0` 升级至最新的行为约束型 `MITNC-1.1`（`LicenseRef-MITNC-1.1`）；`third_party/minhook` 维持原有 BSD-2-Clause 许可。

## [v0.4.1] - 2026-12-26

### Added
- **后期每周建造队列卡顿优化（`queue_eval_fast`，默认启用共 27 项优化）**：为建筑建造队列与投资池评估引入 O(1) 队列计数索引、跨国投资分桶缓存与无提示评估快路径，显著消除中后期及大型 Mod 档每周建造队列刷新导致的卡顿（*[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)* 2009 实测 31 天总耗时从 `62.62 s` 降至 `25.66 s` / **2.44×**，周峰值卡顿从 `21.04 s` 降至 `3.69 s` / **5.70×**；*[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* 1878 实测进一步提升至 `55.64 s` / **1.08 天/秒**），100% 保持原版模拟与存档完全一致。

### Changed
- **`Play.exe` 默认打开原版 Steam / Paradox 启动器**：双击 `Play.exe` 现在默认拉起原版启动器，方便玩家直接调整 Mod 播放集与存档，启动游戏后自动启用补丁。未进入游戏时，启动凭证可能保留 15 分钟，详见[停用说明](../README.md#安装与使用)。
- **新增命令行启动选项**：支持 `Play.exe --direct` / `--quick`（跳过启动器直接启动游戏并透传后续参数）与 `Play.exe --steam`（通过 Steam 协议拉起）。

## [v0.4.0] - 2026-12-26

### Added
- 新增 8 项默认优化，涵盖地区贸易、经济迁移、五速节奏、界面刷新、政治运动评估、市场商品计算、补给寻路和人口集合操作。默认启用的优化共 26 项。详见 [实测结果](RESULTS.md)。
- **游戏运行期崩溃与状态诊断日志**（[src/performance/diag/runtime_diag.hpp](../src/performance/diag/runtime_diag.hpp)、[src/performance/engine.cpp](../src/performance/engine.cpp)）：
  - 全栈缓冲、零堆分配崩溃落盘：通过仅观察己方 5 个模块/调用栈的致命硬件异常 VEH + 链式 `SetUnhandledExceptionFilter`（绝不吞掉原版崩溃流程），发生闪退时自动在 `v3perf_error.log` 记录异常码、读写/执行违规地址、`module+RVA`、关键寄存器、16 帧调用栈以及崩溃瞬间的优化计数快照。
  - 启动生效快照与去重异常告警：挂钩成功后记录一次 `session_active`（`mode`、物理核数、`mimalloc_opts`、`launcher-settings.json` 版本），运行期首次检测到 `mimalloc` 选项异常、物理核调度持续归零或 `astar_fast` 回退时单次记录告警，热路径零 I/O。
  - 退出汇总与日志轮转：进程退出时记录核心优化命中汇总（`frames_paced`/`direct_lookups`/`astar_hits`/`qual_hits`/`gui_hits` 等）；`v3perf_error.log` 超过 256 KiB 时启动自动轮转至 `v3perf_error.prev.log`。

## [v0.3.1] - 2026-12-24

### Added
- **启动与运行期诊断日志（`v3perf_error.log`）**：`Play.exe`、`version.dll`、`V3Performance.dll` 与 `V3TaskQueue.dll` 统一写入结构化错误日志（优先 `Victoria 3\binaries\V3Performance\v3perf_error.log`，无写权限自动回退 `%TEMP%\v3perf_error.log`），记录具体失败原因、路径、实测文件大小/SHA-256、PE 头信息、`launcher-settings.json` 版本号、Win32 错误码与失败的挂钩模块名，并在弹窗中直接给出日志路径。
- **`Play.exe` 缺失 `version.dll` 启动前检测**：防止只解压 `V3Performance/` 漏放 `version.dll` 时静默未生效。
- **GitHub Actions Windows 自动构建与发版工作流**（`.github/workflows/release.yml`）与 `src/shared/build_id_test.cpp` 单元测试。
- **`deploy.ps1` 支持 `-GameDir` 参数与 `V3_GAME_DIR` 环境变量**，适配非默认 Steam 安装路径。

### Fixed
- **修复 `build_id.hpp` 中 `CreateFileW` 缺少 `FILE_SHARE_WRITE` 导致的校验误报**：避免杀毒软件或 Steam 持有写共享句柄时触发 `Victoria 3 1.15.3 build or allocator setup mismatch.`。
- **修复 `version.cpp` 中 `GetFileVersionInfoByHandle` 的 x64 签名错误**：将第 3 参数从 32 位 `DWORD` 修正为 64 位 `LPVOID*`，消除指针高 32 位截断崩溃风险。
- **加固模拟热路径与联机安全边界**：
  - `astar_fast` 新增节点索引越界检查、重入守卫、`start == goal` 回写安全回退与联机标志（`0x5c9d578`）自动回退。
  - `migration_direct_lookup` 补齐联机回退并彻底清理陈旧线程本地 `lookup` 状态。
  - `pop_qual_fast` 与 `modifiers` 补齐联机自动回退。
  - `features.hpp` 禁止 `V3_PROFILE` 下 `search` 与 `pricing_grain|market_grain` 统计槽冲突；清理 `military_cache.cpp` 闲置槽位。
- **文档整理**：清理 `RESULTS.md` 中 100 处指向未提交 `.local/` 目录的失效链接，优化 `README.md` 排障与安装指引。

## [v0.3.0] - 2026-12-24

### Added
- 新增 3 项零误差原生优化：`astar_fast`、`pop_qual_fast`、`migration_direct_lookup`（共 **18 项生产特性**）。
- 新增 `smart_pace` 的 `tick_in_flight` 逻辑，修复超大型 Mod 单 tick 超过 1 秒时误解除节流的问题。
- 四场景四轮 ABBA 实测验证（1894 常规、1902 战时、1920 [工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)、1878 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)），加速比 `1.23×`–`1.51×`，100% 模拟一致。

### Changed
- 移除 `build.ps1` 与 `README.md` 中的本机硬编码工具链路径；面向玩家重写 `README.md`。

## [v0.2.0] - 2026-12-23

### Added
- 新增 4 项零画质损失优化：`yield_fast_skip`、`map_diorama_opt`、`marker_diff_fast`、`military_gui_cache`（共 **15 项生产特性**）。

## [v0.1.0] - 2026-12-20

### Added
- 初始发布，面向 Victoria 3 `1.15.3`（Windows x64）提供 `version.dll` 转发引导、`Play.exe` 启动器、物理核首选调度、mimalloc 按需提交配置、`smart_pace` 等 11 项核心优化。
- 许可证切换为 `MITNC-1.0`（MIT + NO CLAUDE License）。

[v0.4.2]: https://github.com/NoFires/victoria3-performance-improvement/compare/v0.4.1...v0.4.2
[v0.4.1]: https://github.com/NoFires/victoria3-performance-improvement/compare/v0.4.0...v0.4.1
[v0.4.0]: https://github.com/NoFires/victoria3-performance-improvement/compare/v0.3.1...v0.4.0
[v0.3.1]: https://github.com/NoFires/victoria3-performance-improvement/compare/v0.3.0...v0.3.1
[v0.3.0]: https://github.com/NoFires/victoria3-performance-improvement/compare/v0.2.0...v0.3.0
[v0.2.0]: https://github.com/NoFires/victoria3-performance-improvement/compare/v0.1.0...v0.2.0
[v0.1.0]: https://github.com/NoFires/victoria3-performance-improvement/releases/tag/v0.1.0
