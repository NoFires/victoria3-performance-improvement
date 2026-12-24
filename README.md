# V3 Performance —《维多利亚 3》1.15.3 原生性能优化补丁（Windows x64）

面向 Steam 正版《维多利亚 3》`1.15.3`（Windows x64）的轻量原生性能优化模块。通过运行时内存优化（MinHook）提升五速推进速度 **22%–51%**、降低 CPU 周期消耗 **14%–30%**——**不删任何 3D 模型、不降画质、不改玩法规则、不破坏存档兼容性**。

## 实测性能提升

以下数据为同机 DX11 四轮 ABBA 交替实测中位数，完整保留全部 3D 模型、贴图预算与原版模拟结果：

| 测试场景 | 原版耗时 | 优化后耗时 | 推进速度（天/秒） | 加速比 | CPU 周期变化 | 模拟一致性 |
|---|---:|---:|---:|---:|---:|---|
| 中后期常规档（1894，120 天） | 27.17 s | **19.78 s** | 4.42 → **6.07** | **1.37× (+37.4%)** | -16.7% | 100% 一致 |
| 中后期多线大战档（1902，120 天） | 35.12 s | **24.82 s** | 3.42 → **4.84** | **1.42× (+41.5%)** | -23.1% | 100% 一致 |
| 大型经济 Mod 后期档（*工业与财富 v3.0 DEV*，1920，120 天） | 52.05 s | **42.48 s** | 2.31 → **2.83** | **1.23× (+22.5%)** | -14.0% | 100% 一致 |
| 超大型多国 Mod 极限压测档（*Victorian Century*，1878，60 天） | 145.43 s | **96.13 s** | 0.41 → **0.62** | **1.51× (+51.3%)** | -29.9% | 100% 一致 |

> 完整逐轮数据、隔离筛选记录（含已淘汰方案）与校验说明见 [RESULTS.md](RESULTS.md)。

## 为什么安全（三大保证）

1. **绝不删模型、绝不降画质**：完整保留陆军前线/战场 3D 兵模、海军舰队与 1.15 模块化舰船挂件、城市建筑、地形与原版纹理流预算。远景/迷雾休眠仅在镜头拉高超出可视高度或处于实时战争迷雾时延后不可见实体的同步；拉近镜头当帧即时恢复完整 3D 表现。
2. **零玩法改动、零原文件修改**：仅在游戏运行内存生效，不修改磁盘上任何 `victoria3.exe`、`.gui`、`.txt`、`defines` 或存档文件；每个钩子启用前均严格校验入口与调用点机器码签名，版本不符自动回退原版。
3. **按需启用、随时卸载**：正常从 Steam 启动游戏时，`version.dll` 仅原样转发系统接口，不激活任何优化；只有通过 `Play.exe` 启动时才会启用本补丁。

## 安装与使用（3 步上手）

1. 确认游戏为 Steam **Windows x64 正版 `1.15.3`**。
2. 从 [GitHub Releases](https://github.com/NoFires/victoria3-performance-improvement/releases) 下载 `V3Performance-v0.3.1-win64-v3-1.15.3.zip`，解压后将 `version.dll` 与 `V3Performance/` 文件夹直接放到游戏目录 `Victoria 3\binaries\` 下（与 `victoria3.exe` 同级，**不要多套一层压缩包文件夹**）。
3. 保持 Steam 运行，双击 `Victoria 3\binaries\V3Performance\Play.exe` 启动游戏（自动沿用你原有的 Mod 播放集与存档）。

- **临时回退原版**：直接从 Steam 正常启动游戏即可。
- **彻底卸载**：关闭游戏后，删除 `Victoria 3\binaries\version.dll` 与 `Victoria 3\binaries\V3Performance\` 文件夹即可（源码构建用户也可执行 `./deploy.ps1 -Uninstall`）。

## 常见问题（FAQ）

**启动时报错或无法启用怎么办？如何反馈？**
从 `v0.3.1` 起，任何启动校验、缺失文件或运行时挂钩失败都会自动生成诊断日志 **`Victoria 3\binaries\V3Performance\v3perf_error.log`**（若游戏目录无写入权限则自动写入 `%TEMP%\v3perf_error.log`），并在报错弹窗中给出具体原因与日志文件完整路径。
- 常见原因 1：解压多套了一层目录，导致 `Play.exe` 上级目录找不到 `victoria3.exe`；请确保目录结构为 `Victoria 3\binaries\version.dll` 与 `Victoria 3\binaries\V3Performance\Play.exe`。
- 常见原因 2：游戏不是 Steam 正版 `1.15.3`（日志中会记录你本机 `victoria3.exe` 的文件大小、SHA-256、PE 时间戳与 `launcher-settings.json` 版本号）。
- 反馈方式：直接在 [GitHub Issues](https://github.com/NoFires/victoria3-performance-improvement/issues) 提交或把 **`v3perf_error.log`** 发给作者即可定位。

**五速画面会不会卡？点击菜单或暂停会不会延迟？**
默认在五速无输入期间将渲染节流到 20 FPS（50 ms）以释放 CPU 给模拟计算；一旦检测到鼠标移动/点击/滚轮/键盘操作、打开面板、暂停或切换 1–4 速，会在 `< 1 ms` 内立即恢复原生帧率。如需自定义五速帧率，可设置环境变量 `V3PERF_PACE_MS`（范围 `0..100` ms，例如 `33` 约 30 FPS、`100` 约 10 FPS）。

**兼容大型 Mod、联机或其他注入工具吗？**
- 兼容不改写底层 EXE 的常规经济、历史、地图与玩法 Mod（已实测 *工业与财富* 与 *Victorian Century* 等重型 Mod）。
- 本补丁目前仅在 `1.15.3` 单机模式完成完整验证；检测到联机状态时自动回退绝大多数内部快路径。
- 请勿与其他同样使用 `binaries\version.dll` 名称的注入插件同时安装。

**为什么内存占用变化不大？**
DX11 下的高私有提交量主要来自 Windows WDDM 显卡驱动后备提交与引擎必需的地形/加载缓冲。本项目坚持不通过删除模型或降低贴图质量换取内存数字，实测内存降幅为 `-0.1%` 至 `-2.0%`。

## 核心优化一览（18 项生产特性）

- **五速渲染与调度响应**
  - **智能五速节流与事件唤醒（`smart_pace`）**：单机无操作五速期间降低冗余渲染，并在 v0.3.0 修复超过 1 秒的重 tick 结算期间误解除节流的问题；主线程与会话线程双向事件唤醒，输入即时恢复满帧。
  - **自愿让锁快跳与短标签零分配（`yield_fast_skip`、`release_short_label`）**：消除大量无效让锁检查与静态 `"RenderFrameIfNeeded"` 标签的堆分配开销。
  - **物理核首选调度与按需内存提交（`V3Scheduler.dll`、`V3Memory.dll`）**：每秒采样忙线程，动态提示 Windows 调度到可用物理核（不改硬亲和性）；启用 mimalloc 按需提交与平滑回收延迟。
  - **精准任务等待（`wait`）**：按本机 `PAUSE` 指令耗时自适应轮询间隔，减少等待空转。
- **模拟热路径零误差加速**
  - **经济迁移零拷贝查找（`migration_direct_lookup`、`copy_slots`）**：消除经济迁移内循环中全部连续双份哈希表的分配、拷贝与释放。
  - **寻路热路径加速（`astar_fast`）**：使用线程本地世代标记数组、州通行缓存与精确等价的 SSE2 整数开方及堆比较逻辑，零回退替代原版临时分配与清零。
  - **人口职业资格转换快路径（`pop_qual_fast`）**：在安全边界内避免逐职业重复 TLS 数据库查询与拆分 128 位乘法。
  - **外交条件快路径与精确整数开方（`diplomacy_fast`、`fast_isqrt`）**：消除外交动作筛选中的 784 字节临时表分配，保留原版谓词顺序与完整 MXCSR 语义。
  - **细分并行粒度（`modifiers`、`pricing_grain`、`market_grain`、`construction_grain`）**：更均衡地切分修正节点、州价格、市场更新与建造队列计算任务，不改变作业数与归并顺序。
  - **压缩存档预留优化（`compact_save`）**：降低压缩存档写入期间的多余缓冲区扩容峰值。
- **地图与交互优化（零视觉损失）**
  - **远景/迷雾实体休眠（`map_diorama_opt`）**：镜头远高于可视高度或目标处于实时战争迷雾时延后不可见实体同步，拉近即恢复。
  - **平坦标记差集快路径（`marker_diff_fast`）**：等长无重叠且字节完全一致时直接短路。
  - **军事面板查询缓存（`military_gui_cache`）**：对 4 处未缓存的编队部署/驻扎/调港只读查询启用零堆分配线程本地缓存，任何命令或选择变化时立即失效。

## 安装文件清单

| 文件 | 作用 |
|---|---|
| `version.dll` | 转发系统 17 个版本查询导出；仅在通过 `Play.exe` 启动 `victoria3.exe` 时加载优化模块 |
| `V3Performance/V3Performance.dll` | 校验游戏版本 SHA-256、启用 18 项优化特性并协调采样调度 |
| `V3Performance/V3Scheduler.dll` | 动态匹配活跃线程与物理核心（Windows 首选处理器提示） |
| `V3Performance/V3TaskQueue.dll` | 运行时 MinHook 签名校验与 18 项核心引擎/渲染优化实现 |
| `V3Performance/V3Memory.dll` | 配置 mimalloc 按需提交及回收延迟 |
| `V3Performance/Play.exe` | 按需启用优化的游戏启动器 |
| `V3Performance/MinHook-LICENSE.txt` | MinHook 1.3.4（BSD-2-Clause）许可声明 |

---

<details>
<summary>开发者指南：源码构建、引擎 RVA 证据与测试复现</summary>

### 构建与部署

需要 MSYS2 UCRT64（`g++` 13+，C++20）与 PowerShell。`build.ps1` 会按 `-Toolchain`、`$env:V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 或 `C:\msys64\ucrt64\bin` 自动定位编译器。

```powershell
# 关闭游戏后卸载旧版、构建常规版并部署（非 C 盘 Steam 目录可传 -GameDir）
./deploy.ps1 -Uninstall
./build.ps1
./deploy.ps1 -GameDir 'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries'

# 仅编入剖析探针（会改变运行开销，不用于常规游玩）
./build.ps1 -TaskTiming
```

### 测试与复现

```powershell
$python = 'python'
& $python -B -m unittest test_v3 native.test_extract_pops
& $python -B benchmark.py base --year 1894
& $python -B benchmark.py tuned --year 1894
& $python -B compare.py .local/<base_run> .local/<tuned_run>
```

独立的离线人口批处理内核（`native/pop_batch.hpp`）目前仅用于算法验证，尚未接入游戏运行时。

### 引擎 RVA 证据（Victoria 3 `1.15.3`）

- 文件 SHA-256：`e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`
- 静态基址：`0x140000000`（所有地址均为 RVA，不可跨版本沿用）

| RVA | 对应特性 / 说明 |
|---|---|
| `0x23DC8B0`、`0xF9ECF0`、`0x1097C70`、`0x6C2360` | `smart_pace`：五速渲染节流、主/会话事件唤醒与 `tick_in_flight` 重 tick 持续节流修复 |
| `0x147BB50`、`0x147BE00` | `release_short_label`、`yield_fast_skip`：短标签零分配与 11 处自愿让锁快跳 |
| `0x237D440` | `wait`：自适应 `PAUSE` 间隔的任务等待 |
| `0x1592910`、`0x996AD0` | `copy_slots`、`migration_direct_lookup`：经济迁移临时表复用与零拷贝直查 |
| `0xCBEE30` | `astar_fast`：A* 寻路世代标记数组、州通行缓存与精确堆比较 |
| `0xE83730` | `pop_qual_fast`：人口职业资格转移快路径 |
| `0x17B3E40`、`0x3E5F330` | `diplomacy_fast`、`fast_isqrt`：外交条件零分配快路径与 MXCSR 精确 SSE2 开方 |
| `0x15B96B0`、`0x14B0CA0`、`0x14B0F00`、`0x99B360`、`0x99C180`–`0x99CD60` | `modifiers`、`pricing_grain`、`market_grain`、`construction_grain`：细分并行粒度 |
| `0x84BEF0` | `compact_save`：压缩存档缓冲区预留优化 |
| `0x282A600`、`0x28A3EC0`、`0x28B81A0` | `map_diorama_opt`：零模型损失远景/迷雾实体休眠 |
| `0x25404A0` 等 59 处 | `marker_diff_fast`：平坦 `u32`/`u64` 标记差集短路 |
| `0x1A86640`/`720`/`810`/`AA0`、`0x2314460`、`0x231B270` | `military_gui_cache`：4 处军事 GUI 只读查询线程本地缓存 |

完整特性位掩码见 [native/scheduling/features.hpp](native/scheduling/features.hpp)。

### 致谢与参考

- 调度等待与分配策略参考 [TrueMultiThreadingStellaris](https://github.com/tom63001/TrueMultiThreadingStellaris)（已按《维多利亚 3》`1.15.3` 独立复核实现）。
- 运行时钩子库：[MinHook 1.3.4](https://github.com/TsudaKageyu/minhook/tree/v1.3.4)。

</details>

## 许可协议

本项目源码采用 **MIT + NO CLAUDE License（MITNC-1.0 / MITNA，`LicenseRef-MITNC-1.0`）**，见 [LICENSE](LICENSE)（因针对特定主体设限，属源码可用协议而非 OSI 开源协议）。`third_party/minhook` 保留其原有 BSD-2-Clause 许可，见 [MinHook LICENSE](third_party/minhook/LICENSE.txt)。
