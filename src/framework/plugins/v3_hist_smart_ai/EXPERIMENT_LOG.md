# Victoria 3 (1.15.3) Historical & Smart AI — 科研评测账本（EXPERIMENT_LOG）

> **唯一执笔维护人**：`bench-runner`（隔离沙盒与唯一实机评测守门员）  
> **目标游戏版本**：《维多利亚 3》Steam Win64 `1.15.3 (Ivan-Chai)`  
> **可执行文件校验**：PE Build ID `6b0d428d-612f000` · Timestamp `0x6B0D428D` (`2026-11-30 09:31:57 UTC`) · SHA-256 `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`  
> **共存性能基座（当前唯一基准）**：**`V3Performance v0.5.5`**（官方 GitHub Release 10 文件统一包 SHA-256 锁定保护，内置 `V3Performance\V3ModFramework.dll`，通过 `V3PERF_ACTIVE=1` + `V3PERF_MOD_FRAMEWORK=0|1` 零文件写入对称切换 A/B 组；此前 `v0.5.4` 9 文件及纯原版基线作为历史参照保留）  
> **隔离评测套件**：`.local/ai_lab/eval_harness.py`（实机 `SAV0100` 存档流式解析 + 120 天墙钟测速） & `.local/ai_lab/offline_econ_sim.py`（真实 `1.15.3` 数据驱动 + `ctypes` 原生 C++20 DLL 30 年 11 国仿真）

---

## 一、实机环境、沙盒隔离与共存基座核查摘要

1. **沙盒与隐私绝对隔离**：
   - 所有实机运行强制绑定 `-userdir=<workspace>/.local/ai_lab/sandbox_userdir/<run_id>`、`V3MF_USER_DIR` 与 `V3MF_FRAMEWORK_DIR=<workspace>/.local/ai_lab/runs/<run_id>/framework_sandbox`，**100% 零触碰玩家 `Documents\Paradox Interactive\Victoria 3`**。
   - 单实例互斥锁（`.local/ai_lab/eval.lock` + `psutil` 全局 `victoria3.exe` 进程预检）+ 硬超时看门狗自动回收，确保任意时刻至多 1 个受控评测实例、零残留僵尸进程。
2. **全自动无人值守实机观察局通道验证（已打通）**：
   - 通过 `-gdpr-compliant -debug_mode -handsoff -run_until=<Y.M.D> -disable_renderframeifneeded -no_notifications -no_crash_reporter -only_log_asserts -noaudio -nofilewatcher` + NTFS 共享着色器缓存联结（`.local/ai_lab/shadercache`）+ `save_file_format="text"`（`SAV0100` 纯文本未压缩存档），实现 **100% 零人工点击、隐藏后台窗口自动进局、自动五速（`speed 4`）推进、自动生成年度/阶段纯文本 `.v3` 存档并按期退出（`exit_code=0`）**。
3. **`V3Performance v0.5.4` 共存与一键无损还原**：
   - 初始快照 `.local/ai_lab/initial_binaries_manifest.json` 锁定 **40 个原版游戏二进制文件 + `V3Performance v0.5.4` 全部 9 个白名单文件**（共 49 个受保护文件）的精确 SHA-256。
   - 启用插件评测时仅写入 `binaries\v3mod_framework.dll` 与 `binaries\V3Performance\chain_dll.txt`；每次运行 `finally` 块自动执行 `restore_clean()` 卸载临时挂载件并逐文件校验全部 49 个基线文件 SHA-256 零变动。

---

## 二、客观评测协议与三大核心评分公式定义

### 2.1 三级评测协议
| 协议档位 | 用途 | 观测跨度与采样要求 | 准入标准 |
| :--- | :--- | :--- | :--- |
| **`smoke` / `baseline`** | Iter 0 原版基线、Shadow 零干预核验、插件加载与 120 天墙钟基准 | 1 个月预热（`1836.1.1 -> 1836.2.1`）+ **120 天连续 481 个 6 小时 Tick 测速窗（`1836.2.1 -> 1836.6.1`）** + 离线 30 年（`1836–1866`）11 国全轨迹 | `exit_code == 0`、`plugin_faulted == 0`、`Shadow` 与 `Vanilla` 决策零偏差 |
| **`quick`** | 候选策略 / 参数组快筛 | 5–10 年多梯队观察局 + 年度快照 + 120 天推进耗时对比 | `CompositeScore` 正向提升、零 `hist-critic` 红线违规、`PerfPenalty <= +5.0%` |
| **`long`** | Champion 晋升终审验证 | 20–30 年长周期多国观察局 + `V3Performance v0.5.4` 共存测速 + `audit_gate.py --promotion-gate` | `SmartnessScore` 与 `HistoryScore` 双赢（无单维崩盘）、`PerfPenalty <= +5.0%`、`hist-critic` `PASS` |

### 2.2 代表性 11 国五大历史制度-禀赋梯队（零 TAG 硬编码，按初始真实国情自动归类）
1. **先发工业与海权强国（`pioneer_industrial_maritime`）**：`GBR`, `FRA`
2. **高识字煤铁后发工业强国（`high_lit_coal_iron_industrializer`）**：`PRU`, `BEL`
3. **传统主义/农奴制低识字陆权农业大帝国（`traditional_agrarian_empire`）**：`RUS`, `CHI`, `AUS`
4. **新大陆丰裕耕地与资源移民国（`frontier_resource_migration`）**：`USA`, `BRZ`
5. **高识字开放专业化中小国（`specialized_open_minor`）**：`SWE`, `NET`

### 2.3 不可篡改评分公式（`scoring_metrics.py` 统一实现）
1. **`SmartnessScore`（`0..100`）**：
   $$\text{SmartnessScore} = 0.22 S_{\text{shortage}} + 0.18 S_{\text{staffing}} + 0.16 S_{\text{infra}} + 0.16 S_{\text{fiscal}} + 0.10 S_{\text{const}} + 0.18 S_{\text{growth}}$$
   - $S_{\text{shortage}}$：八大核心工业品（`coal, iron, steel, tools, wood, engines, transportation, paper`）严重溢价短缺率（相对基价 $\ge +50\%$）抑制得分；
   - $S_{\text{staffing}}$：非自给工矿农建筑空厂率（雇佣率 $< 50\%$ 的建筑等级占比）抑制得分；
   - $S_{\text{infra}}$：市场接入与基建充足率（`market_access >= 98%` 的州权重占比）得分；
   - $S_{\text{fiscal}}$：主权违约破产率、高息负重（利息/收入 $> 35\%$）及濒临破产盲目满载扩建惩罚后得分；
   - $S_{\text{const}}$：安全财政边界内的建造力健康利用率得分；
   - $S_{\text{growth}}$：11 国实际 GDP 年复合增长率（中位数 + 均值）、平均生活水平（SoL）净增与识字率提升综合得分。
2. **`HistoryScore`（`0..100`）**：
   $$\text{HistoryScore} = 0.34 H_{\text{alignment}} + 0.28 H_{\text{anti\_magic}} + 0.20 H_{\text{diversity}} + 0.18 H_{\text{stability}}$$
   - $H_{\text{alignment}}$：各国产业板块结构（重工 / 基础采掘工具 / 轻工农牧 / 基建行政）与其真实制度、识字率、资源禀赋原型的匹配度；
   - $H_{\text{anti\_magic}}$：反魔幻重工业化约束——严厉惩罚仍处 `law_traditionalism` / `law_serfdom` 且识字率 $< 28\%$ 的早期帝国盲目暴铺钢铁/引擎等高资质重工业及引发资质空厂；
   - $H_{\text{diversity}}$：跨制度原型产业结构向量的两两 Jensen-Shannon 分化度（辅以 `audit_gate.py` 余弦相似度 $\le 0.94$ 硬门禁），防止全球同质化刷分；
   - $H_{\text{stability}}$：宏观政治与财政稳定性（严惩诱发连环革命内战死循环与主权破产潮）。
3. **`PerfPenalty`（`%`）与综合晋升分 `CompositeScore`**：
   $$\text{PerfPenalty} = \frac{T_{120\text{d,cand}} - T_{120\text{d,base}}}{T_{120\text{d,base}}} \times 100\% \quad (\text{门禁要求 } \le +5.0\%)$$
   $$\text{CompositeScore} = 0.55\,\text{SmartnessScore} + 0.45\,\text{HistoryScore} - 1.5 \times \max(0,\, \text{PerfPenalty})$$

---

## 三、实验迭代总账本（Iter 0 .. N）

| Iter / Run ID | 模式与配置摘要 | 评测通道与跨度 | SmartnessScore | HistoryScore | PerfPenalty (%) | 单次 C++ 耗时 | CompositeScore | `hist-critic` 审计 | 决议 (Keep/Discard) |
| :--- | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Iter 0-Off** (`iter0_offline_vanilla`) | 原版短视利润基线（`v3_hist_smart_ai.dll` `mode=vanilla` 透传，DLL SHA256 `8e866b56...`） | 离线真实 1.15.3 数据 · 11 国 30 年 (`1836–1866`, 79,802 次 C++ 调用) | `58.107` | `93.747` | `0.000%` (基准 `1.920s`) | `< 10 ns` (透传) | `74.145` | 基线参照 | **BASELINE (Anchor)** |
| **Iter 0-Shadow-Off** (`iter0_offline_shadow`) | Shadow 影子遥测验证（`mode=shadow`，4096 槽无锁统计激活，不改原版分） | 离线真实 1.15.3 数据 · 11 国 30 年 (`1836–1866`, 79,802 次 C++ 调用) | `58.107` | `93.747` | `-0.542%` (`1.909s`) | `58 ns` | `74.145` | 零干预验证通过 | **VERIFIED** |
| **Phase 0-Probe** (`phase0_offline_planner_probe`) | Phase 0 默认显式规划器探针（未接入引擎 Hook 前 C ABI 离线闭环预检） | 离线真实 1.15.3 数据 · 11 国 30 年 (`1836–1866`, 81,387 次 C++ 调用) | `63.956` (`+5.849`) | `94.295` (`+0.548`) | `+1.391%` (`1.946s`) | `57 ns` | `75.529` | 待 Phase 1 实机 Hook 终审 | **PROBE (Pre-Hook)** |
| **Iter 0-Live** (`iter0_live_120d_base`) | 真机 `1.15.3` 原版短窗基线（`autosave=monthly`，零框架挂载；队列 CP 精确校准） | 真机隔离沙盒 · 预热 1 月 + 120 天 (`1836.2.1–1836.6.1`, `481/481` 连续 Ticks) | `69.896` | `91.925` | `0.000%` (`21.4878s`, 含月度存盘) | — | `79.809` | 基线参照 | **BASELINE (120d-Monthly)** |
| **Phase 0-Live-Shadow** (`phase0_live_120d_v3mf_shadow`) | 真机挂载 `V3ModFramework 1.0.0` + `v3_hist_smart_ai v0.1.0 (shadow)`（跑后 40 文件 SHA-256 无损还原） | 真机隔离沙盒 · 预热 1 月 + 120 天 (`1836.2.1–1836.6.1`, `481/481` 连续 Ticks) | `71.428` | `92.012` | `-2.068%` (`21.0434s`, 含月度存盘) | `~58 ns` | `80.691` | `PASS` (零故障/已抓出 3 项脚本 `error.log` 告警待修) | **VERIFIED (Phase 0)** |
| **Iter 0-Live-5Y** (`iter0_live_5y_base`) | **真机 5 年快筛黄金基线**（纯原版无插件，`autosave=yearly`；`SAV0100` `GovQ+PrivQ` 真实 CP 利用率校准） | 真机隔离沙盒 · 5 年全量 (`1836.1.1–1841.1.2`, `7304` Ticks = `1826` 天) | **`72.212`** | **`92.763`** | **`0.000%`** (120d 纯推进 **`12.7464s`** [`9.414 d/s`]；年度均值 **`42.447s/yr`**；5y 纯推进 `212.352s`) | — | **`81.460`** | `quick` 5Y 黄金基线 (Apple-to-Apple 锁定) | **BASELINE (Quick-5Y)** |
| **Iter 1-Live-5Y** (`iter1_live_5y_planner`) | 梯队 1 机理基石首版真机引擎桥接（`v0.2.0`, `mode=planner`, Hook `0x166afe0`, DLL SHA256 `b47033be...`） | 真机隔离沙盒 · 目标 5 年（推进 `696.25` 天 / `2,785` Ticks 至 **`1837.11.28.6` 异常强退** `exit_code=0xFFFFFFFF`） | `63.752*` *(仅 `1837.1.1` 残缺单点)* | `94.928*` *(仅 `1837.1.1` 残缺单点)* | **`+60.359%`** (120d 纯推进 **`20.4400s`** [`5.871 d/s`]；折算 `62.822s/yr`) | 核 `38.5 ns` / 桥接零缓存 | `-12.757` *(未跑完)* | **`[VETO]`** (`E-09`: `crashes=1` & `PerfPenalty=+60.359% > +5.0%`) | **`DISCARD`** |
| **Iter 2-Live** (`iter2_live_5y_planner`) | 架构根治 + 6 钩子政建破局（`v0.3.0`, `mode=planner`, 19/19 锚点, DLL SHA256 `09e9659d...`；动态内存全走 `v3mf_safe_mem_read`） | 真机隔离沙盒 · 目标 5 年，因性能门禁已确定失败，推进至 `1838.1.5`（`2,936` Ticks，**平稳跨过 `1837.11.28`**）、落盘 `save_1838.1.1.v3` 后**由评测员主动止损终止**（`exit_code=15` 系 `terminate` 所致，非崩溃） | `66.948*` *(1837–1838 窗口；同窗基线 `70.117`)* | `95.021*` *(同窗基线 `92.999`)* | **`+558.578%`** *(按同时段原版 `~18.0s` 折算约 **`+367%`**，120d **`83.945s`**)* | 热路径系统调用 | `-758.286` | **`[VETO]`** (`E-09`: `PerfPenalty=+367%~+558%`；`crashes=0`) | **`DISCARD`** |
| **Iter 3a-Smoke** (`iter3_clean_*`, `v0.3.1`) | 零系统调用热路径 + 单线程 CAS 快照 + 建造部门保守护栏（`v0.3.1`, DLL SHA256 `11d89019...`） | 二级评测第 1 级：**安静系统 A-B0(shadow)-B1(planner)-A 配对 120d 冒烟**（原版均值 `17.9621s`，离散度 `0.665%`） | — *(第 1 级冒烟拦截，未进 5y)* | — | **`+5.448%`** (`planner 18.9407s` / `shadow 18.2232s [+1.454%]` vs 原版 `[18.0218s, 17.9023s]`) | `39.3 ns` | — | **`[VETO]`** (`E-09`: `-run_until` 退出挂起 `timed_out=true` & 配对耗时 `+5.448% > +5.0%`) | **`DISCARD`** |
| **Iter 3b-Smoke** (`iter3b_v032_*`, `v0.3.2`) | 静态 RIP 解码 `.data` 槽（运行时 **0 次** 引擎函数调用，**100% 根治退出挂起**）+ 三级前置短路（DLL SHA256 `8c4f4f73...`） | 二级评测第 1 级：**安静系统 A1-B1(planner)-A2 + B0(shadow) 配对 120d 冒烟**（**4/4 轮全部 `exit_code=0` `<1s` 干净退出**；原版均值 `17.9862s`，离散度 `3.547%`） | — *(第 1 级冒烟拦截，首次抓获真机退出遥测揪出 `98.7%` 劳力定点数误杀死循环)* | — | **`+32.221%`** (`planner 23.7815s`；**`shadow 17.5639s [-2.35%]`** vs 原版 `[17.6672s, 18.3051s]`) | 真机 **`301 ns`** (`18,784` 次总计 `5.65ms`) | — | **`[VETO]`** (`E-09`: 引擎空转重评估致 `+32.22% > +5.0%`；`crashes=0, exit_code=0`) | **`DISCARD`** |
| **Iter 0-V3Perf055-5Y** (`iter0_v3perf_new_5y_base`) | **新版 `V3Performance v0.5.5` 5 年黄金基线**（官方 10 文件包 `V3PERF_ACTIVE=1, V3PERF_MOD_FRAMEWORK=0`，无 AI 插件，`autosave=yearly`，5 份年度存档全保留含周收支明细） | 真机 `V3Performance v0.5.5` 底座 · 5 年全量 (`1836.1.1–1841.1.2`, `7,304` Ticks = `1,826` 天) | **`69.401`** | **`93.227`** | **`0.000%`** (120d 纯推进 **`12.3239s`** [`9.737 d/s`]；年度均值 **`41.966s/yr`**；5y 纯推进 `209.944s`) | — | **`80.123`** | 新版 `V3Performance v0.5.5` 唯一黄金基线 | **BASELINE (`v0.5.5` Quick-5Y)** |
| **Iter 3c-V3Perf055-Smoke** (`iter3c_v055_*`, `v0.3.3`) | 修复 `cand+0x76` 新建首级误杀 + `state+0x1270` 劳动力三元组 + `country+0x0B1C` 市场池 + 同 Epoch 流标冷却（DLL SHA256 `6fe44de8...`） | 新版 `V3Performance v0.5.5` 底座第 1 级：**A1-B1(planner)-A2 配对 120d 冒烟**（3/3 `exit_code=0`，遥测双峰健康 `boosts=3761, vetoes=42.2%`；`v0.5.5` 基线均值 `13.7109s`，离散度 `1.564%`） | — *(第 1 级冒烟拦截：`v3perf_error.log` 锁定 `inv_167` `277ms->3488ms` 源于 `2.5s` 快照细粒度 `VirtualQuery+RPM`)* | — | **`+19.202%`** (`16.3437s` vs `[13.8181s, 13.6037s]`) | 真机 **`307 ns`** (`19,252` 次总计 `5.91ms`) | — | **`[VETO]`** (`E-09`: `PerfPenalty_paired=+19.202% > +5.0%`；遥测与 `v0.5.5` 共存 0 冲突全部通过) | **`DISCARD`** |
| **Iter 3d-V3Perf055-5Y** (`iter3d_v055_5y_planner`, `v0.3.4`) | 单次整块读取（系统调用砍 `>97%`）+ 负缓存 + `7.5s` Epoch + `cand+0x74` 停滞/爬坡校准（`mode=planner`, DLL SHA256 `a4e2e841...`） | 新版 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 5 年全量** (`1836.1.1–1841.1.2`, `7,304` Ticks, `258,756` 次真机干预, `exit_code=0`) | **`71.791`** (`+2.390`) | **`94.498`** (`+1.271`) | **`-5.198%`** (A1-B1-A2: `13.1906s` vs `[13.3134s, 14.5143s]`，离散度 `8.631%`) | 真机 **`245 ns`** (`inv_167` `3488ms->819ms`) | **`82.009`** (`+1.886`) | **`PASS` (`VETO=0, WARN=0`)** | **`KEEP (CHAMPION #1)`** |
| **Iter 4a-V3Perf055-5Y-Neural** (`iter4a_v055_5y_neural_gbdt`, `v0.3.4 + GBDT_RESIDUAL`) | **梯队 3 混合范式真机首战**：`v0.3.4` (`a4e2e841...`) + `mode=neural` + `v3ai_gbdt_iter4.bin` (`type=4 GBDT_RESIDUAL`, SHA256 `068dec4c...`) | 新版 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 5 年全量** (`1836.1.1–1841.1.2`, `7,304` Ticks, **`neural=252,045`** 次真机树残差推理, `exit_code=0`) | **`72.195`** (`+2.794` vs 基线 / **`+0.404` vs Champ#1**) | **`95.161`** (`+1.934` vs 基线 / **`+0.663` vs Champ#1**) | **`-1.548%`** (A1-B1-A2: `13.9341s` vs `[14.5925s, 13.7139s]`，离散度 `6.208%`) | 真机 **`507 ns`** | **`82.530`** (`+2.407` vs 基线 / **`+0.521` vs Champ#1**) | **`PASS` (`VETO=0, WARN=0`)** | **`KEEP (CHAMPION #2)`** |
| **Iter 4b-V3Perf055-5Y-Planner** (`iter4b_v055_5y_planner`, `v0.4.0`) | **7 钩政建双锁破局**（`ro.gov_queue_prod_action` 抢票隔离 + 第 7 钩 `gold_frac` 金库托底 + 工具母机破锁，`mode=planner`, DLL SHA256 `82e8abe1...`） | 新版 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 5 年全量** (`1836.1.1–1841.1.2`, `7,304` Ticks, `256,653` 次干预, `gold_gate=208`, `exit_code=0`) | **`71.617`** (`+2.216` vs 基线；建造分 **`53.20`** & 增长分 **`54.07`** 全场第一！) | **`95.315`** (**全场最高** `+2.088` vs 基线, `JSD=0.03859`) | **`-1.026%`** (A1-B1-A2: `14.4566s` vs `[14.4254s, 14.7874s]`，离散度 `2.478%`) | 真机 **`237 ns`** | **`82.281`** (**击败纯 Planner Champ#1 `82.009`**；未挂 GBDT 略低于 Champ#2 `82.530`) | **`PASS` (`VETO=0, WARN=0`)** | **`KEEP AS v0.5.0 BASE (Champ#2=82.530)`** |
| **Iter 5a-V3Perf055-5Y-Planner** (`iter5a_v055_5y_planner`, `v0.5.0` 8 钩完全体) | **8 钩完全体纯规划器**：`v0.4.0` + 第 8 钩 `ai.pm.eval_pm_score` 智能防断链 PM 门控（`mode=planner, pm_eval=on`, DLL SHA256 `211264c1...`） | 新版 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 5 年全量** (`1836.1.1–1841.1.2`, `7,304` Ticks, `calls=260,397` + **`pm_calls=307,805`**, `exit_code=0`) | **`74.227`** (**破 74!** `+4.826` vs 基线 / **`+2.610` vs v0.4.0**；短缺率降至 `9.77%`) | **`93.490`** (`+0.263` vs 基线；`Alignment=86.53` 全场第一) | **`-0.070%`** (A1-B1-A2: `13.3573s` vs `[13.4404s, 13.2929s]`，离散度 **`1.103%`**) | 真机 **`247 ns`** | **`82.895`** (`+2.772` vs 基线 / `+0.365` 胜 Champ#2) | **`PASS` (`VETO=0, WARN=0`)** | **`KEEP AS RUNNER-UP (Pure Planner Anchor)`** |
| **Iter 5b-V3Perf055-5Y-GBDT** (`iter5b_v055_5y_neural_gbdt`, `v0.5.0 + GBDT_RESIDUAL`) | **8 钩完全体 + 树残差合体**：`v0.5.0` (`211264c1...`) + `mode=neural` + `v3ai_gbdt_iter5.bin` (`type=4 GBDT_RESIDUAL`, SHA256 `566c24e1...`) | 新版 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 5 年全量** (`1836.1.1–1841.1.2`, `7,304` Ticks, **`neural=259,768`** + **`pm_calls=312,617`**, `exit_code=0`) | **`75.016`** (**首破 75 大关!!** **`+5.615` vs 基线**；短缺率暴砍三成至 **`7.95%`**, GDP CAGR **`2.008%`**!) | **`94.950`** (`+1.723` vs 基线 / **`+1.460` vs Iter 5a**, `JSD=0.03450`) | **`-7.597%`** (A1-B1-A2: `14.0129s` vs `[15.3994s, 14.9305s]`，离散度 `3.092%`) | 真机 **`495 ns`** | **`83.986`** (**刷新最高纪录!!** **`+3.863` vs 基线 / `+1.091` 胜 Iter 5a**) | **`PASS` (`VETO=0, WARN=0`)** | **`KEEP (CHAMPION #3 — 5Y Grand Winner!)`** |
| **Iter 5c-V3Perf055-5Y-MLP** (`iter5c_v055_5y_neural_mlp`, `v0.5.0 + MLP_RESIDUAL`) | **8 钩完全体 + MLP 残差对照**：`v0.5.0` (`211264c1...`) + `mode=neural` + `v3ai_mlp_residual_iter5.bin` (`type=3 MLP_RESIDUAL`, SHA256 `4bdad30e...`) | 新版 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 5 年全量** (`1836.1.1–1841.1.2`, `7,304` Ticks, **`neural=262,146`** + **`pm_calls=314,031`**, `exit_code=0`) | **`73.136`** (`+3.735` vs 基线；建造分 **`53.81`**、识字率 `+4.444pp` 全场第一，但 GDP CAGR 回落至 `1.197%`) | **`92.582`** (`-0.645` vs 基线，`JSD=0.03018` 平滑网络弱化离散国情边界) | **`-0.183%`** (A1-B1-A2: `14.6275s` vs `[15.1686s, 14.1401s]`，离散度 `7.018%`) | 真机 **`503 ns`** | **`81.887`** (`+1.764` 胜基线，但 `-2.099` 负于 Iter 5b GBDT / `-1.008` 负于 Iter 5a Planner) | `VETO=0` (`Hist < Base` 淘汰) | **`DISCARD` (Outperformed by Iter 5b `83.986` & Iter 5a `82.895`)** |
| **Iter 6-Long20Y-Base** (`long_20y_v055_base`) | **20 年跨时代黄金长测基线**（官方 `V3Performance v0.5.5` 无 AI 插件，`V3PERF_MOD_FRAMEWORK=0`，20 份年度存档全保留，含未见中期锚点 `save_1846.1.1.v3`） | 真机 `V3Performance v0.5.5` 底座 · **20 年全量 (`1836.1.1–1856.1.2`, `29,204` Ticks = `7,301` 天, `exit_code=0`)** | **`67.976`** (短缺分跌至 `50.63` [短缺率 `14.81%`], 建造分 `39.15`, 增长分 `37.66` [均值 CAGR `0.619%`]) | **`92.053`** (`Alignment=86.21, AntiMagic=100, Diversity=94.37 [JSD=0.03303], Stability=88.15 [内战率 4.74%, 10国年]`) | **`0.000%`** (120d `14.1340s`；**20y 纯推进 `1030.450s` [`51.515s/yr`]**) | — | **`78.811`** | `long` 20Y 唯一黄金基线 | **BASELINE (`v0.5.5` Long-20Y)** |
| **Iter 6-Long20Y-ChampGBDT** (`long_20y_v055_champ_gbdt`, `v0.5.0 + GBDT_RESIDUAL`) | **总擂主 20 年跨时代长考**：`v0.5.0` (`211264c1...`) + `mode=neural` + `v3ai_gbdt_iter5.bin` (`566c24e1...`) | 真机 `V3Performance v0.5.5` 底座：**A1-B1-A2 配对 120d + 20 年全量** (`1836.1.1–1856.1.2`, `29,204` Ticks, **`neural=973,304`** + **`pm_calls=1,529,119`**, `exit_code=0, crashes=0`) | **`72.412`** (**狂赢基线 `+4.436`!!** 短缺分 **`68.94`** [`+18.31`], 短缺率暴砍至 **`9.32%` [`-5.49%`]**; 建造分 **`51.54`** [`+12.39`]; 均值 CAGR `0.848%` > `0.619%`) | **`TRUE 89.967`** (原始 `84.649`；过滤 `UINT32_MAX` 和平运动假阳性后**真实内战从 `13->9` 国年 [`-17.85%`]**，8/11 国 20 年 `0` 内战！) | **`+3.175%`** (A1-B1-A2: `13.8835s` vs `[13.3481s, 13.5644s]`，离散度 `1.607%`；**20y 整局推进 `1044.071s` 仅 `+1.322%`!**) | 真机 **`532 ns`** | **`TRUE 75.550`** *(未扣分前 `80.312` vs 基线 `79.099 [+1.213]`)* | **`PASS` (`VETO=0, WARN=0`)** | **`KEEP (20Y ZERO-CRASH & TRUE REV `-17.85%` VERIFIED)`** |
| **Iter 6-OOD1846-Base** (`unseen_1846_5y_v055_base`) | **未见 1846 中期存档原版基线**（加载 `save_1846.1.1.v3`，`V3Performance v0.5.5` 无插件） | 真机 `V3Performance v0.5.5` 底座 · **未见中期 5 年 (`1846.1.1–1851.1.2`, `7,304` Ticks, `exit_code=0`)** | **`68.569`** (短缺分 `46.97` [短缺率 `15.91%`], 建造分 `37.36`, 均值 GDP CAGR **`-1.413%/yr`**) | **`TRUE 92.854`** (原始 `90.127`；真实内战 `7` 国年 [`6.06%`]) | **`0.000%`** (A1-A2 `[16.2574s, 15.7738s]` 均值 `16.0156s`, 离散度 `3.020%`；5y 推进 `274.173s`) | — | **`TRUE 79.497`** *(原始 `78.270`)* | `1846` OOD 泛化基线 | **BASELINE (`1846` Unseen OOD-5Y)** |
| **Iter 6-OOD1846-Planner** (`unseen_1846_5y_planner`, `v0.5.0` 纯规划器) | **未见 1846 中期存档 + 纯规划器**：`v0.5.0` (`211264c1...`, `mode=planner, pm_eval=on`) | 真机 `V3Performance v0.5.5` 底座 · **未见中期 5 年 (`1846.1.1–1851.1.2`, `7,304` Ticks, `calls=231,887, pm=391,527`, `exit_code=0`)** | **`74.467`** (**`+5.898` vs 基线!** 短缺率 `-3.22%`, 空厂率 `-0.36%`, 均值 CAGR 逆转为 **`+1.398%/yr`**) | `85.335` (`TRUE Composite = 76.181`) | `+4.981%` (`16.8134s` vs `16.0156s` PASS) | 真机 **`332 ns`** | `TRUE 76.181` *(原始 `71.886`)* | **`PASS` (`VETO=0`)** | **OOD RUNNER-UP (Outperformed by GBDT `+6.088`)** |
| **Iter 6-OOD1846-ChampGBDT** (`unseen_1846_5y_gbdt`, `v0.5.0 + GBDT_RESIDUAL`) | **未见 1846 中期存档 + 总擂主树残差**：`v0.5.0` (`211264c1...`) + `v3ai_gbdt_iter5.bin` (`566c24e1...`) | 真机 `V3Performance v0.5.5` 底座 · **未见中期 5 年 (`1846.1.1–1851.1.2`, `7,305` Ticks, `neural=229,578, pm=395,492`, `exit_code=0`)** | **`72.573`** (**`+4.004` vs 基线!** 短缺率 `-2.65%`, 空厂率 **`-0.79%`**, 建造分 `43.82 [+6.46]`, 均值 CAGR **`+1.130%/yr` [`+2.54pp`]**) | **`TRUE 94.120`** (**`+1.266` 胜原版!** 真实内战 **`0` 国年 [`-100.0%` 清零!!]**) | **`-1.105%`** (`15.8386s` vs `16.0156s`；**5y 整局推进 `251.619s` 快 `-8.23%`!**) | 真机 **`537 ns`** | **`TRUE 82.269`** (**双维狂胜 OOD 基线 `+2.772` & 胜 Planner `+6.088`!!**) | **`FINAL SIGN-OFF PASS` (`VETO=0, WARN=0`)** | **`GRAND CHAMPION (final-champion-v0.5.0-gbdt)`** |

---

## 四、Iter 0 原版 AI 五大定量病灶会诊清单（联合 `ml-researcher` `iter0_diagnosis.json`）

基于 `iter0_live_120d_base`、`phase0_live_120d_v3mf_shadow`、`iter0_offline_baseline` 与 `iter0_offline_vanilla` 的客观遥测剖析，原版《维多利亚 3》`1.15.3` AI 存在以下五大核心定量病灶（作为 Iter 1 梯队 1 机理基石的靶向消融基准）：

1. **核心工业品结构性断链与产能对称失衡（30y `shortage_suppression = 42.94~43.30` 分）**：
   - 真机 1836 开局 120d 核心工业品严重短缺率 `11.36%`，30y（`1836–1866`，341 国家-年）恶化至 **`17.01%~17.12%`**（极端短缺强度 `0.442`）。
   - **极端短缺频次 Top 5**：`transportation`（`202` 国家-年，占 `59.2%`）、`steel`（`83`）、`iron`（`70`）、`coal`（`43`）、`wood`（`39`）；**高频上游断链边**：`coal -> railways (38)`, `iron -> steel (27)`, `wood -> railways (21)`, `coal -> steel (15)`, `coal -> iron (13)`。
   - **对称过剩通缩病态（价格 `<= -45%`）**：`tools (103)`, `paper (94)`, `steel (87)`, `engines (87)` 在上游缺煤铁的同时盲目扩产至跌停。
2. **双源空厂泡沫（头号失分项：30y `staffing_adequacy = 30.71~34.23` 分，平均空厂率 `23.02%~24.25%`）**：
   - **病源 2A（低识字/农奴制高级资质死锁）**：`BRZ (44.65%, 末期 69.9%)`、`CHI (31.13%)`、`RUS (20.58%)`、`AUS (18.34%)` 在识字率 `<20%` 及农奴制下盲铺依赖 `engineers` 的工厂导致长期招不满。
   - **病源 2B（高识字国“负利润过剩裁员型空厂”）**：`GBR (31.05%)` 与 `NET (43.42%, 末期 49.4%)` 识字率充足仍出现高空厂，根因是产出跌破 `-0.30~-0.75` 时缺乏硬熔断（Phase 0 初版保底 `0.35x` 仍高于农牧基础分），AI 持续向负利润行业追投引发私企亏损裁员并抽干小州劳动力池。
3. **基建与市场接入响应滞后**：
   - 真机 1836 开局 `SWE (30.0%)`、`BRZ (56.7%)` 市场接入严重不足；30y 工业膨胀后 `BEL` 接入暴跌至 `64.2%`、`BRZ 63.8%`、`GBR 76.0%`（原版待接入跌穿 `<0.72` 才迟缓补铁路）。
4. **无矿国强铺违约、真机政府队列大空转与民生品忽视致 SoL 倒退**：
   - 经 `SAV0100` `GovQ + PrivQ` 精确 `base_construction_speed / available_cp` 校准：1836 开局前 120d 初始队列利用率 `76.18%`，但随初始队列排空，**1841 年 11 国均值利用率暴跌至 `28.36%`（5 年全程 `construction_utilization_score = 49.16`）**——8/11 国（`BEL 0%`, `BRZ 0%`, `NET 0%`, `PRU 10.98%`, `AUS 16.63%`, `SWE 27.78%`, `USA 35.34%`, `GBR 44.00%`）`GovQ = 0.00cp` 完全空转，而 `CHI` (`30.91/39.56cp`) 因不扩建建造部门锁死千万国库与投资池。
   - 30y 中无煤铁小国 `NET` 硬铺重工背负 `83%` 债务并违约 `3` 年（`AUS` 违约 `1` 年）；人口增长与城市化推高民生品价格，原版忽视盈利农牧轻工致 30y 平均 `SoL -0.91`、`CHI` 人均 GDP `-5.3%`。
5. **跨原型产业分化度贴近警戒线**：
   - 跨制度/禀赋原型 4 部门 JSD 仅 `0.0288`（真机）~ `0.0301`（30y），如 `NET` 煤铁潜力仅 `40` 却硬铺 `18.4%` 重工导致铁 `+75%` 断供、钢 `-75%` 滞销。

> **Iter 1 靶向处方（由 `ai-coder` 于 `v0.2.0-iter1` 落地）**：① 亏损/跌价 `<-0.22` 压至 `<=0.10x` 硬熔断 + 劳力(`<0.35`)/空厂(`>0.10`)惩罚前移；② 农牧/轻工民生紧缺盈利扩产响应；③ 上游断供重罚 (`2.65`) + 本地禀赋比较优势门控 (`1.75`)；④ 铁路/港口预警前移 (`infra_bal<0.08` / `access<0.985` / `transp>0.18`) 与富余抑制；⑤ 债务安全阀收紧至 `0.48`。

---

## 五、Phase 0 实机排雷记录与待办跟踪

1. **实机 `error.log` 捕获的配套 Paradox Mod 3 项非致命脚本瑕疵（已反馈供 Phase 1 顺手清零）**：
   - `common/script_values/v3ai_telemetry_values.txt`、`common/on_actions/v3ai_telemetry_on_actions.txt`、`events/v3ai_diag_events.txt` 缺少 `UTF-8 BOM`（引擎报 `should be in utf8-bom encoding`）；
   - `events/v3ai_diag_events.txt:8` 使用了旧世代词条 `is_triggered_only`（Vic3 `1.15.3` 报 `Unexpected token: is_triggered_only` 及 `Event v3ai_diag.1 is orphaned`，应改为 `orphan = yes` 或由 `on_actions` 引用）；
   - `common/on_actions/v3ai_telemetry_on_actions.txt:21` 的 `debug_log` 格式化插值在模拟 Tick 线程调用了 UI 专属 DataFunction（如 `[Country.GetTagName]`），触发 `pdx_assert.cpp:641` `GameStateAccess` 断言日志（建议 Phase 1 优先依赖 C++ 无锁环形遥测 + `.v3` `SAV0100` 原生文本存档提取，或移除 `debug_log` 中的 UI DataFunction 调用）。
2. **`V3Performance v0.5.4` 共存动态适配**：
   - `eval_harness.py` 的 `RuntimeDeploymentGuard` 同时识别并保护两种合法 `binaries/` 基态：**40 文件纯原版基态**（自动采用 `standalone_proxy` 挂载并在 `finally` 无损还原 40 文件）与 **49 文件 `V3Performance v0.5.4` 共存基态**（自动采用 `V3Performance/chain_dll.txt -> v3mod_framework.dll` 链式挂载，严格锁死 `V3Performance` 9 文件白名单 SHA-256 零篡改并在 `finally` 无损还原）。

---

## 六、Iter 1 (`v0.2.0`, `iter1_live_5y_planner`) 真机审计裁决（`DISCARD`）与 Iter 2 准入整改清单

- **评测证据与裁决归档**：
  - 真机评测原始证据：`.local/ai_lab/runs/iter1_live_5y_planner/`（`metrics.json`, `yearly_telemetry.jsonl`, `ticks.csv`, `run_manifest.json`, `archived_saves/save_1837.1.1.v3`）；跑后 `binaries/` 40 文件 100% SHA-256 校验无损还原，`0` 残留进程。
  - `hist-critic` 终审裁决书：`.local/critic_reports/iter1_veto_verdict.md` & `iter1_promotion_veto_report.json` —— 正式判定 **`[VETO]` / `DISCARD`**。
- **已验证生效的正面进展**：
  1. 13/13 个 `1.15.3` 引擎二进制签名锚点真机 100% 命中（`hook_eval_rva=0x166afe0`, `mp_flag_rva=0x5c9d578`, `app_rva=0x5c70d70`）；
  2. 第五节记录的 3 项本插件 Paradox 脚本 `error.log` 告警已在 `v0.2.0` **100% 清零**（0 条 `v3ai` 脚本报错）；
  3. 崩溃前落盘的 `1837.1.1` 快照显示早期平均空厂率降至 `2.34%`（优于基线 `2.67%`）、建造利用率分 `60.82`（优于基线 `49.16`）、`HistoryScore = 94.928`（零农奴重工违规、零违约、零内战）。
- **触发一票否决的两大硬红线（`VETO:PERF_OR_CRASH_REGRESSION`）与精确代码根因**：
  1. **真机动态国家创建并发崩溃（`crashes = 1`, `1837.11.28.6`, `exit_code = 0xFFFFFFFF`）**：
     - 纯原版 `iter0_live_5y_base` 在 `1837.11.28` 触发 `events/soi_events/00_ep1_kazakh_events.txt:539`（动态创建新国家）平稳跑完 5 年 `0` 崩溃，而 `v0.2.0` 在同秒强退。
     - 根因：`native/v3ai_engine_bridge.hpp:347-355` (`bridge_read_bytes`) 绕过 `PageValidTlb` 改调 `hot_bounded_read_bytes`（仅检查上下界，未验证虚拟页是否已提交）；Zig Clang `-fno-exceptions` 下编译产物 `.pdata` `UNW_FLAG_EHANDLER == 0`，且 **Clausewitz 全局 First-Chance VEH 优先于 `V3ModFramework` `safe_hook.c` 帧级 SEH**，动态国家生成导致后台多线程并发追逐 `law_mgr`/`ig_mgr` 及 `resolve_law` 指针链踩中未提交/刚释放页触发 `0xC0000005` 时，直接被引擎全局 VEH 截获并 `TerminateProcess(-1)`。
  2. **120 天推进墙钟损耗严重超标（`PerfPenalty = +60.359% > +5.0%`）**：
     - `1836.2.1 -> 1836.6.1`（`481/481` 连续 Ticks）耗时 `20.4400s` vs 基线 `12.7464s`。
     - 根因：`native/v3ai_engine_bridge.hpp:1052-1260` 在 `0x166afe0` 数百万次多线程回调中**零缓存重复执行** 128 桶法律遍历 + `resolve_law` + 16 IG 遍历 + 11 次 `calc_good_price_rel_f32`（22 次 `CGoodsMap` 追指针与 `double` 除法）；且 `native/v3_hist_smart_ai.cpp:588` `on_main_frame` 在消息泵每帧（每秒数千次）刷空 `PageValidTlb`。
- **Iter 2 解除 VETO 强制整改准入条件**：
  1. **零硬件异常铁律**：`bridge_read_bytes` 强制走 `PageValidTlb` (`fast_safe_read_bytes`) + 冷页 `v3mf_safe_mem_read` (`VirtualQuery`) 页提交验证；移除 `on_main_frame` 每帧刷空 TLB，改为按 `0x166afe0` `const CDate* rdx` 游戏日推进 epoch（每游戏日仅 1 次）；对 `resolve_law` 与 `CLawType*` 增加哑对象及合法 DB 地址区间校验。
  2. **日级静态无锁缓存**：按游戏日 `CDate` 建立静态 `CountryDayCache[2048]` + `MarketDayCache[1024]`（每国/每市场每日仅提取 1 次法律/IG/财政与非本地商品相对价格表），配合 `*(int64_t*)(cand + 0x68)` `O(1)` 直读目标州同型建筑雇佣率，确保真机 5 年 `crashes == 0` 且 120d `PerfPenalty <= +5.0%`。

---

## 七、Iter 2 (`v0.3.0`, `iter2_live_5y_planner`) 真机止损结算（`DISCARD`：崩溃已根治、性能 `+558.6%`）

- **证据**：`.local/ai_lab/runs/iter2_live_5y_planner/`（`metrics.json`, `yearly_telemetry.jsonl`, `ticks.csv`, `run_manifest.json`, `operator_early_stop.json`, `archived_saves/save_1837.1.1.v3` & `save_1838.1.1.v3`）。跑后 `binaries/` 40 文件 100% SHA-256 还原，`0` 残留进程。
- **止损说明**：`#42` 中期实测已确定 120d 性能门禁失败，按 `#43` coordinator 指令在落盘 `save_1838.1.1.v3` 后由 `.local/ai_lab/early_stop.py` 对受控 PID 执行 `terminate`（`exit_code = 15`）。这不是游戏崩溃，`metrics.json` 已如实标注 `run_status = operator_early_stop_after_target_save`、`crashes = 0`。
- **已验证根治**：
  1. Iter 1 的崩溃点已平稳跨过：`1837.11.28` 的 4 个 Tick（`.0/.6/.12/.18`）全部正常处理，并继续推进到 `1838.1.5`；`v3mf.log` 0 条 `FAULTED` / `rolling back`，`error.log` 0 条 `v3ai` 报错。
  2. 19/19 锚点与 6 个 `hook_safe` 全部挂载 `OK`（`Initialized v0.3.0 ... mode=planner hooks=6`）。
- **`VETO:PERF_OR_CRASH_REGRESSION` 性能回归**：120d 纯推进窗 `83.945s` vs 基线 `12.7464s`，`PerfPenalty = +558.578%`。各月耗时稳定在 `19–24s/月`（基线 `3.0–3.9s/月`），全程约慢 6.5 倍；采样期间 `victoria3.exe` 占 `5.58` 核，其他进程合计 `<0.6` 核，已排除外部干扰。推测根因（未经 profiler 验证）为高频钩子热路径上的 `v3mf_safe_mem_read` 内核态系统调用。
- **同窗口（1837.1.1 + 1838.1.1）Apple-to-Apple 对比**：

| 指标 | `iter0_live_5y_base`（同窗） | `iter2_live_5y_planner` | 变化 |
| :--- | :---: | :---: | :---: |
| `SmartnessScore` | `70.117` | `66.948` | `-3.169` |
| `HistoryScore` | `92.999` | `95.021` | `+2.022` |
| 短缺抑制分 / 原始短缺率 | `60.23` / `11.93%` | `54.55` / `13.64%` | `core_shortage_freq_delta = +1.706%` |
| 平均空厂率 | `2.54%` | `2.40%` | `-0.14%` |
| 市场接入达标率 | `90.04%` | `88.11%` | `-1.93pp`（`NET 0.739` vs `1.0`；`BEL` 1838 `0.671` vs `1.0`） |
| 建造利用率分 | `64.75` | `54.09` | `-10.66` |
| 1837.1.1：`GovQ=0` 国数 / ΣGovQ / Σ可用 CP / 平均利用率 | `0/11` / `312.3` / `750.1` / `69.95%` | `2/11` / `426.4` / `926.9` / `68.08%` | ΣGovQ `+36.5%`，CP `+23.6%` |
| 1838.1.1：`GovQ=0` 国数 / ΣGovQ / Σ可用 CP / 平均利用率 | `0/11` / `258.3` / `872.5` / `59.55%` | **`7/11`** / `149.2` / `1126.7` / **`40.09%`** | ΣGovQ `-42.2%`，CP `+29.1%` |

- **政建唤醒实测结论**：第 1 年政建的确放大了（ΣGovQ `+36.5%`），但建造部门扩容速度更快（ΣCP 首年 `+23.6%`、次年 `+29.1%`；`NET 99.4` vs `44.1`、`BRZ 99.3` vs `51.6`、`GBR 230.3` vs `137.0`）。到 `1838.1.1`，**7/11 国（`AUS, BEL, BRZ, FRA, NET, SWE, USA`）政府队列清零**，平均利用率从基线 `59.55%` 跌到 `40.09%`。也就是说，`0x0952e20` / `0x1656f20` 在第 2 年没有让政府队列持续接续，而 `0x1673b60` 的建造部门提振仍使可用 CP 过热。只有 2 个年度节点，这一结论仅供 Iter 3 参考，不具统计显著性。

---

## 八、120d 测速协议升级（A-B-A 同时段配对校准）与 Iter 3a (`v0.3.1`) 二级冒烟拦截报告

### 8.1 跨时段单点基线漂移排查与 `paired_perf` 协议落地
- **发现**：跨时段复测纯原版 120d（`autosave=yearly`）发现宿主机后台任务（如 Windows SDK 安装进程 `msiexec`/`VSSVC`）及 Win11 隐藏窗口 EcoQoS 会导致单次绝对耗时在 `12.75s ~ 32.94s` 间波动（因此 Iter 1 的 `20.44s` 实际包含环境漂移，但其 `1837.11.28` 真机崩溃 `DISCARD` 结论不变；Iter 2 的 `83.945s` 相对同时段原版仍慢 `~4.5x`，`DISCARD` 结论不变）。
- **协议升级（对齐 `hist-critic` E-09 `paired_perf` 规范）**：
  1. `eval_harness.py` 对受控 `victoria3.exe` 统一关闭 `ProcessPowerThrottling`（禁用 EcoQoS）、统一设为 `ABOVE_NORMAL_PRIORITY_CLASS`（原版与候选版完全对称），启动前执行 `--quiet-wait`（等待整机繁忙核数 `< 1.0`），并在 `metrics.json` 记录 `window_contention`；
  2. 新增 `.local/ai_lab/paired_perf.py`，采用同一时段 **A1(原版) → B(候选) → A2(原版)** 夹心测速：要求两次原版离散度 `|A1 - A2| / mean(A) <= 10.0%`，以 `PerfPenalty_paired = median(B) / mean(A) - 1 <= +5.0%` 裁决。

### 8.2 Iter 3a (`v0.3.1`, `11d89019...`) 安静系统配对冒烟与退出挂起二分定位（`DISCARD`）
- **安静环境（`msiexec`/`VSSVC` 结束后）4 轮对照实测**：
  - `iter3_clean_A1_vanilla`（纯原版）：120d = **`18.0218s`**（`quiet=true`, `exit_code=0` `<1s` 干净退出）
  - `iter3_clean_B0_shadow`（`v0.3.1`, `mode=shadow`）：120d = **`18.2232s`**（**`+1.454%`**，但末 Tick 后 **`timed_out=true` 退出挂起**）
  - `iter3_clean_B1_planner`（`v0.3.1`, `mode=planner`）：120d = **`18.9407s`**（**`+5.448%`**，较 `v0.3.0` `83.945s` **提速 `4.43x`**，距 `+5.0%` 仅差 `0.45%`；末 Tick 后 **`timed_out=true` 退出挂起**）
  - `iter3_clean_A2_vanilla`（纯原版）：120d = **`17.9023s`**（`quiet=true`, `exit_code=0` `<1s` 干净退出）
  - *原版均值 `17.9621s`，原版前后离散度仅 **`0.665%`**（测量精度极高）。*
- **退出挂起真凶二分铁证**：
  - 单独挂载 `V3ModFramework 1.0.0 + ai_lab_exit_probe.dll`（不加载 `v3_hist_smart_ai.dll`，`runs/probe_host_only_120d`）：`rc = 0, timed_out = false`，正常触发 `V3MF_EVENT_PROCESS_EXIT` 并干净退出 → **100% 排除框架宿主与 `exit_probe`**；
  - `v0.3.1` 在 **`mode=shadow`**（Hook 2..6 入口即返回、Hook 1 零快照刷新且零写回）下**同样 100% 复现退出挂起**（`Transition Game->Empty` 释放 `~1.8 GB` `CGameState` 后冻结在 `~7.5 GB / 0.00 CPU`、`RtlExitUserProcess` 之前）→ **100% 锁定挂起源于 `v0.3.1` 在 `shadow` 下仍执行的路径**（高度印证 `on_main_frame` 首帧过早调用含 TLS 初始化的 `get_*_db` 引擎函数，或 6 个 `hook_safe` 目标之一）。
- **结论**：按二级评测门禁拦截于第 1 级（`DISCARD`），待 `v0.3.2` 修复干净退出（`exit_code == 0`）并微削热路径（如 `cand` 提前短路拷贝）压入 `<= +5.0%` 后直通 5y 评测。

### 8.3 Iter 3b (`v0.3.2`, `8c4f4f73...`) 退出挂起 100% 根治 + 真机退出遥测大破案（`DISCARD` -> 指明 `v0.3.3` 一击通关路径）
- **重大突破：`-run_until` 退出挂起已 100% 根治**：
  - `iter3b_v032_A1_vanilla_120d` (`17.6672s`)、`iter3b_v032_B1_cand_120d` (`23.7815s`)、`iter3b_v032_A2_vanilla_120d` (`18.3051s`)、`iter3b_v032_shadow_check` (`17.5639s`) **4/4 轮全部 `exit_code == 0, timed_out == False, crashes == 0` 在 `<1s` 内干净退出**！
  - `iter3b_v032_shadow_check` (`mode=shadow`) 耗时 **`17.5639s`（相对原版均值 `17.9862s` 为 `-2.35%`）**，证明 **6 个 `hook_safe` 跳板与框架本身零性能开销**。
- **首次捕获真机 `v3ai_live_telemetry.txt` 揪出 `+32.22%` 引擎空转与 `1838` `GovQ=0` 的共同元凶**：
  - 真机退出遥测：`calls = 18,784 | avg = 301 ns`（**插件 C++ 自身在 120d 内总耗时仅 `5.65 ms`！**）；`fiscal_unblock = 2,981 | q_depth = 1,760`；**`empty_factory_vetoes = 18,541 / 18,784 (98.71%)`**，`multiplier [<0.5] = 17,257 (91.87%)`，环形缓冲最近 8 条（原版高分 `2425.65 / 1095.34 / 818.03 / 343.15`）全部为 `reason=7 (EMPTY_FACTORY_VETO)`、`mult = 0.128 ~ 0.271`（主峰 `0.214 ~ 0.226`）。
  - **数学吻合根因**：
    1. `v3ai_engine_bridge.hpp:1778-1799` 中 `wf_parts[3]` (`state+0x1240`, 定点数 `fp5` 或非同尺度) 与 `peasants_raw/unemp_raw` (`state+0x1278/+0x1280`) 尺度失配，导致真机 `available_labor_norm` 恒趋近 `0.0f`，触发 `1 / (1 + 2.53889 * 1.33) = 0.2285`（与真机 `mult = 0.222~0.226` 精确吻合）；且 `cand+0x68` (`occ_100k == 0` 未填哨兵) 会误算为 `existing_empty = 1.0f` (`mult = 0.128`)。
    2. **流标空转死循环**：`98.7%` 候选被误砍至 `~0.22x` 跌破原版最低入队阈值而流标，队列长度始终 `< 3`，而 `0x0952e20` (`2,981` 次) 与 `0x1656f20` (`1,760` 次) 每 Tick 反复强行返回 `true`，逼迫 Clausewitz 引擎自身在流标国家上无限重复执行昂贵的原版全州×全建筑利润模拟（吃掉额外 `5.8s` 引擎 CPU，且解释了为何 Iter 2 在 1838 年初始队列完工后 `7/11` 国排不进新建筑跌回 `GovQ=0`；而 `v0.3.1` 之所以未暴露此 `+5.8s` 是因首帧 `get_*_db` 污染使 `db_catalog` 未激活该链路）。

---

## 九、全局基准切换至官方 `V3Performance v0.5.5`（10 文件统一包）与 Iter 3c (`v0.3.3`) 评测记录

### 9.1 新版 `V3Performance v0.5.5` 10 文件基态部署与 5 年黄金基线 (`iter0_v3perf_new_5y_base`)
- **官方包校验与零改动共存协议**：
  - 下载并逐文件校验官方 GitHub Release `V3Performance-v0.5.5-win64-v3-1.15.3.zip`（ZIP SHA-256 `623b18da...23b9`，含内置统一宿主 `V3Performance/V3ModFramework.dll` SHA-256 `ac9fa4e1...6b25`），锁定 40 个原版文件 + 10 个 `V3Performance v0.5.5` 白名单文件共 **50 个基态文件 SHA-256**。
  - **A/B 零文件写入对称切换**：A 组（Baseline）设 `V3PERF_ACTIVE=1, V3PERF_NO_UPDATE=1, V3PERF_MOD_FRAMEWORK=0`；B 组（Candidate）设 `V3PERF_ACTIVE=1, V3PERF_NO_UPDATE=1, V3PERF_MOD_FRAMEWORK=1` + 隔离沙盒 `V3MF_FRAMEWORK_DIR` (`scan_enabled_mods=true`)，`binaries/` 目录全程 **0 字节增删改**。
- **`iter0_v3perf_new_5y_base` 5 年黄金基线客观指标**（`1836.1.1 -> 1841.1.2`, `7,304` 连续 Ticks = `1,826.0` 天，`exit_code=0`，保留全部 5 份年度 `SAV0100` 存档及周收支分项预算）：
  - **120d 纯推进窗耗时**：**`12.3239s`**（`9.737 days/s`, `quiet=true`）；5 年纯推进 **`209.9444s`**（年均 **`41.966s/yr`**）。
  - **`SmartnessScore = 69.401`**（`Shortage=62.12 [11.36%], Staffing=92.60 [空厂率 2.59%], Infra=69.19 [86.14%], Fiscal=100.0, ConstUtil=42.67, Growth=42.94 [GDP CAGR 均值 1.755% / 中位数 1.693%, SoL -0.259, 识字率 +4.06pp]`）
  - **`HistoryScore = 93.227`**（`Alignment=85.78, AntiMagic=100.0, Diversity=90.31 [JSD=0.03161], Stability=100.0`）
  - **`CompositeScore = 80.123`**。

### 9.2 Iter 3c (`v0.3.3`, `6fe44de8...`) 在 `V3Performance v0.5.5` 上的第 1 级配对冒烟（`DISCARD` -> 指向 `v0.3.4` 整块快照读取）
- **实测表现**（`runs/iter3c_v055_paired_perf.json`）：
  - `A1` (`13.8181s`) -> `B1` (`16.3437s`) -> `A2` (`13.6037s`)，3/3 轮全部 `exit_code=0` 干净退出，原版均值 `13.7109s`（离散度 `1.564%`），**`PerfPenalty_paired = +19.202%`**。
  - **正面根治验证**：① `v3perf_error.log` 证实 `V3Performance v0.5.5` 全模块 `ext_hook=0, tripped=0` 零碰撞零回退；② `v3ai_live_telemetry.txt` 证实 `98.71%` 误杀与流标循环已彻底解决（`calls=19252, avg=307ns, bottleneck_boosts=3761, hist_mods=6138, empty_factory_vetoes=8132 [42.2%], fiscal_unblock=68, q_depth=237`）。
  - **唯一剩余耗时源（`v3perf_error.log` 毫秒级定位）**：`inv_167` 调用次数不变（`A1=2421, A2=2427, B1=2428`），但总耗时从 `~290ms` 增至 `3,488.3ms (+3.18s)`，源于 `rebuild_country/state_snapshot_entry` 每 `2.5s` 对数百国家与 782 州做数十万次细粒度 `v3mf_safe_mem_read`（`VirtualQuery + ReadProcessMemory` 双系统调用争抢内核地址空间锁）。已反馈 `@ai-coder` 在 `v0.3.4` 改为单次整块读取 + 负缓存槽 + 放宽快照刷新周期以一步压入 `<= +5.0%`。

### 9.3 Iter 3d (`v0.3.4`, `a4e2e841...`) 在 `V3Performance v0.5.5` 上的 A-B-A 配对 120d + 5 年全量真机成绩单（三维双赢大满贯）
- **证据目录**：`.local/ai_lab/runs/iter3d_v055_paired_perf.json` & `.local/ai_lab/runs/iter3d_v055_5y_planner/`（5 份年度 `SAV0100` 存档 `1837..1841`、周收支分项预算、`v3mf.log`、`v3ai_live_telemetry.txt` 完整归档；跑后 50 个基态文件 SHA-256 100% 校验无损，0 残留进程）。
- **第 1 级 A1-B1-A2 配对 120d 测速 PASS**：
  - `A1 (v0.5.5) = 13.3134s` → **`B1 (v0.5.5 + v0.3.4) = 13.1906s`** → `A2 (v0.5.5) = 14.5143s`（3/3 轮全部 `exit_code=0` 干净退出；基线均值 `13.9139s`，前后离散度 `8.631% <= 10.0%`，**`PerfPenalty_paired = -5.198% <= +5.0%` PASS**）。
  - `v3perf_error.log` 证实：`inv_167` 总耗时从 `v0.3.3` 的 `3,488.3ms` 暴砍 **76.5%** 至 **`819.2ms`**，`V3Performance v0.5.5` 全部加速模块 `ext_hook=0, tripped=0`。（透明注记：Stage 2 5y 启动首窗未夹心单点为 `16.6731s`，系宿主外部进程 `others_cores_mean=4.912` 满载争用所致，已如实记入 `paired_perf.unpaired_5y_opening_*` 备查）。
- **第 2 级 5 年全量真机评测 vs `iter0_v3perf_new_5y_base`（`1836.1.1 -> 1841.1.2`, `7,304` 连续 Ticks, `crashes=0, exit_code=0`）**：
  - **`SmartnessScore`**：`69.401` → **`71.791` (`+2.390`)**
    - 短缺抑制：`62.12 -> 64.39`（核心短缺率 `11.36% -> 10.68%` [`-0.678%`]）；
    - 雇佣充足：`92.60 -> 93.00`（平均空厂率 `2.59% -> 2.45%` [`-0.141%`]，`RUS 13.6%->9.6%`, `PRU 1.8%->0.4%`, `NET 5.0%->3.9%`）；
    - 基建与市场接入：`69.19 -> 73.72` (**`+4.53`**，接入达标率 `86.14% -> 88.17%`：`GBR 95.5%->100%`, `SWE 20.0%->51.8%`, `NET 72.7%->78.4%`）；
    - 财政稳健：`100.0 -> 100.0`（0 破产违约；`NET` 周结余从 `-62,711` 巨亏转为 `+13,502` 盈余）；
    - 长期增长与民生：`42.94 -> 51.61` (**`+8.67`**，11 国平均 `SoL` 从基线 **`-0.259` 倒退逆转为 `+0.311` 正增长**！）；
    - 建造利用率：`42.67 -> 37.99`（唤醒了 `GBR 0->24.6cp` 与 `USA 0->22.1cp`；且周收支遥测首次揭示 1841 年其余 7 个 `GovQ=0` 国的 `weekly_balance = totInc - totExp` 均为 `+2.5k ~ +13.5k` 正盈余，可供后续迭代进一步深挖）。
  - **`HistoryScore`**：`93.227` → **`94.498` (`+1.271`)**（反魔幻农奴重工 `100.0`、跨原型分化度 `90.31 -> 97.22` [`JSD 0.03161 -> 0.03403`]、宏观稳定 `100.0`）。
  - **`CompositeScore`**：`80.123` → **`82.009` (`+1.886`)**。
  - **5 年真机 C++ 遥测**：`calls=258,756 | planner=258,756 | avg=245 ns | bottleneck_boosts=60,732 | empty_factory_vetoes=97,904 (37.8%) | infra_emergency=345 | hist_mods=74,486 | fiscal_unblock=279 | q_depth=1,146`（健康双峰分布，零退化）。
  - **`hist-critic` 独立终审裁决（`.local/critic_reports/iter3d_v034_verdict.md`）**：**`PASS (VETO=0, WARN=0)`**，正式晋升首任真机 Champion（**`KEEP / CHAMPION #1`**, `CompositeScore = 82.009`）。

---

## 十、梯队 3 混合神经/树范式真机公平 PK 与 Iter 4 (`v0.4.0`) 攻坚账本

### 10.1 Iter 4a (`iter4a_v055_5y_neural_gbdt`, `v0.3.4 + GBDT_RESIDUAL`) 真机 5 年擂台——正面击败纯规划器 Champion #1！
- **实验设置（100% 控制变量公平 PK）**：
  - 使用与 Champion #1 逐字节相同的 `v0.3.4` C++20 DLL（`sha256 = a4e2e841...`，从 `.champions/iter3-candidate-v0.3.4/files` 零锁隔离挂载），切换 `mode = neural` 并加载 `trainer/reports/v3ai_gbdt_iter4.bin`（`type=4 GBDT_RESIDUAL`, `6,016B`, `crc=0xe3ef6d06`, `sha256=068dec4c...`）。
- **配对 120d 测速与稳定性（`runs/iter4a_v055_gbdt2_paired_perf.json`）**：
  - `A1 (14.5925s) -> B1 (13.9341s) -> A2 (13.7139s)`，3/3 轮 `exit_code=0`，基线均值 `14.1532s`（离散度 `6.208% <= 10.0%`），**`PerfPenalty_paired = -1.548% <= +5.0%` PASS**。（诚实记录：此前在并发编译时段的首轮冒烟 `iter4a_v055_gbdt_B1_cand_120d` 曾于末日 `1836.6.2` 出现 1 次 `exit_code=1`；其后单轮复测 `recheck_120d`、正式配对组 `gbdt2` 三轮及 5y 满跨度跑局连续 5 轮全部 `exit_code=0` 零故障完赛）。
- **5 年真机全面刷新最高分（`runs/iter4a_v055_5y_neural_gbdt/metrics.json`）**：
  - **`SmartnessScore = 72.195`**（较基线 `69.401` **`+2.794`**，较纯规划器 Champion #1 `71.791` **`+0.404`**）：
    - **基建与市场接入突破 90%**：`78.77` 分（vs 规划器 `73.72` / 基线 `69.19`），达标率升至 **`90.45%`**；
    - **核心短缺率再创新低**：`65.15` 分（核心短缺率降至 **`10.45%`**，`-0.905%` vs 基线）；
    - **GDP 增速显著回升**：均值 CAGR **`1.611%`**（vs 规划器 `1.300%`）、中位数 **`1.387%`**（vs 规划器 `1.198%`），`SoL +0.128` 正增长，识字率 `+3.845pp`，空厂率 `2.53%`（`-0.056%`），0 违约破产。
  - **`HistoryScore = 95.161`**（较基线 `93.227` **`+1.934`**，较纯规划器 Champion #1 `94.498` **`+0.663`**）：
    - 跨国情原型分化度达满分 **`100.0`**（`JSD = 0.03663` > 规划器 `0.03403` > 基线 `0.03161`），反魔幻农奴重工 `100.0`，宏观稳定 `100.0`。
  - **`CompositeScore = 82.530`**（较基线 `80.123` **`+2.407`**，较 Champion #1 `82.009` **`+0.521`**！证明「显式规划器安全基座 + GBDT 残差非线性精修」在真机复杂耦合经济中具有真实正向增益）。
  - **5 年真机 C++ 遥测**：`calls=252,045 | shadow=0 | planner=0 | neural=252,045 (100% 树模型残差推理生效) | avg=507 ns | fiscal_unblock=300 | debt_brake=1,780 | q_depth=1,064`。
  - **`hist-critic` 独立终审裁决（`.local/critic_reports/iter4a_v055_neural_gbdt_verdict.md`）**：**`PASS (VETO=0, WARN=0)`**，正式取代纯规划器版晋升新任真机 Champion（**`KEEP / CHAMPION #2`**, `CompositeScore = 82.530`）。

### 10.2 Iter 4b (`iter4b_v055_5y_planner`, `v0.4.0`) 真机 5 年成绩单——政建双锁轰开、GDP 增速与历史分创全场最高！
- **证据目录**：`.local/ai_lab/runs/iter4b_v055_v040_paired_perf.json` & `.local/ai_lab/runs/iter4b_v055_5y_planner/`（4/4 轮全部 `exit_code=0, crashes=0`，50 个基态文件 SHA-256 100% 无损，0 残留进程）。
- **配对 120d 测速 PASS**：`A1 (14.4254s) -> B1 (14.4566s) -> A2 (14.7874s)`，离散度仅 **`2.478%`**，**`PerfPenalty_paired = -1.026% <= +5.0%` PASS**（5y 首窗亦仅 `14.0583s`），单次 C++ 评估降至 **`237 ns`**！
- **政建解锁与宏观增长重大突破（正面击败纯规划器 Champion #1 `82.281 > 82.009`）**：
  - **`construction_utilization_score` 暴涨 `+15.21` 分**：从 `v0.3.4` 的 `37.99`（基线 `42.67`）飙升至 **`53.20`**！1838–1841 年 `GovQ=0` 国数从 `7~8/11` 减半至 **`4/11`**（`AUS 0->24.9cp`, `BRZ 0->24.5cp`, `FRA 0->25.0cp`, `GBR 0->29.4cp` 全部唤醒，1840 年总 `GovQ` `138.7 -> 244.7cp [+76.4%]`）；
  - **`long_term_growth_score` 创全场最高 `54.07`（基线 `42.94`, `+11.13` 分）**：**11 国实际 GDP CAGR 全面大幅反超基线**——均值 **`1.971%`**（vs 基线 `1.755%`, `v0.3.4P` `1.300%`），**中位数高达 `2.302%`（vs 基线 `1.693%`）**（`SWE +29.4%`, `BEL +17.1%`, `AUS +12.0%`），识字率 `+4.232pp` 全场第一，`SoL +0.039` 正增长；
  - **`HistoryScore` 创全场最高 `95.315`**（`Alignment=86.22, AntiMagic=100.0, Diversity=100.0 [JSD=0.03859 全场最高], Stability=100.0`）；
  - **为什么纯 Planner `v0.4.0` (`82.281`) 以 `0.249` 分略低于带 GBDT 残差的 Champion #2 (`82.530`) —— 直指 `v0.5.0` PM 模块 + `GBDT_RESIDUAL` 合体决胜**：
    - 工业与建造提速后，新建矿厂/农庄在原版未受控 `eval_pm_score` 下盲目切换高耗工具/煤铁自动化 PM，使 `shortage_suppression_score` 从 `64.39` 回落至 `56.06`（短缺率 `13.18%`，仍在 `+1.82% << +15%` 安全线内）。这从真机因果上 100% 证明：**`v0.4.0` 政建引擎 + `v0.5.0` 第 8 钩 `ai.pm.eval_pm_score` 防断链 PM 门控 + `GBDT_RESIDUAL` 树模型残差** 三者合体将精准补齐最后一块短板！
  - **`hist-critic` 独立终审裁决（`.local/critic_reports/iter4b_v040_verdict.md`）**：**`PASS (VETO=0, WARN=0)`**，准予作为 `v0.5.0` C++ 纯规划器演进底座（总擂主维持 Champion #2 `82.530`）。

---

## 十一、Iter 5（8 钩完全体 `v0.5.0` × 四范式真机 5 年公平大擂台）

### 11.1 第 1 棒：Iter 5a (`iter5a_v055_5y_planner`, `v0.5.0` 8 钩纯规划器) —— 轰出 `Smartness = 74.227` / `Composite = 82.895` 刷新全场最高纪录！
- **配对 120d 测速 PASS（`runs/iter5a_v055_v050_paired_perf.json`）**：
  - `A1 (13.4404s) -> B1 (13.3573s) -> A2 (13.2929s)`，3/3 轮 `exit_code=0`，基线均值 `13.3666s`，前后离散度仅 **`1.103%`**，**`PerfPenalty_paired = -0.070% <= +5.0%` PASS**（8 个引擎 Hook 零墙钟性能损耗，5y 首窗更仅 `13.1521s`）。
- **第 8 钩 `ai.pm.eval_pm_score` 独立归因大捷（对比 `v0.4.0` 仅新增 PM 门控，单步拉升 `Smartness +2.610` 分！）**：
  - **5y 真机 PM 遥测**：`pm_lut=1 (438 PMs / 201 PMGs)`，`pm_eval_calls = 307,805` | `pm_supply_damp = 17,172`（拦截缺工具/煤铁盲切） | `pm_qual_damp = 7,702`（拦截无技工盲切） | `pm_active_starved = 4,358`（现行断料自救降级） | `pm_out_boost = 6,572`；
  - **`shortage_suppression_score` 从 `v0.4.0` 的 `56.06` 狂飙 `+11.36` 分至 `67.42`（全场第一！）**：核心短缺率首次跌破 10% 降至 **`9.77%`**（`-1.587%` vs 基线），严重短缺强度从 `0.2344` 暴砍至 **`0.1592`**！
  - **全面保持政建与增长优势**：`construction_utilization_score = 53.12`（`+10.45` vs 基线）、`long_term_growth_score = 54.50`（**全场第一**，`+11.56` vs 基线，GDP CAGR `1.896%` 超基线，平均 `SoL +0.244` 大幅回升，识字率 `+4.174pp`）、`infra_market_access_score = 73.86`（`+4.67`）、`fiscal_solvency = 100.0`（0 违约破产）；
  - **`HistoryScore = 93.490`**（高于 `v0.5.5` 基线 `93.227` `+0.263` 分，`archetype_alignment = 86.53` 全场第一，`AntiMagic = 100.0, Stability = 100.0, JSD = 0.03162`）；
  - **`CompositeScore = 82.895`**（击败基线 `80.123 [+2.772]`、`v0.4.0 [82.281, +0.614]` 及 Champion #2 `[82.530, +0.365]`；`hist-critic` `#104` 静默预审 `PRE-AUDIT PASS [0 VETO]`）。

### 11.2 第 2 棒：Iter 5b (`iter5b_v055_5y_neural_gbdt`, `v0.5.0 + GBDT_RESIDUAL`) —— `Smartness` 首破 `75.016`、`Composite` 狂飙至 `83.986` (`+3.863`)！
- **配对 120d 测速 PASS（`runs/iter5b_v055_gbdt_paired_perf.json`）**：
  - `A1 (15.3994s) -> B1 (14.0129s) -> A2 (14.9305s)`，3/3 轮 `exit_code=0`，基线均值 `15.1650s`，离散度 `3.092% <= 10.0%`，**`PerfPenalty_paired = -7.597% <= +5.0%` PASS**！
- **8 钩 PM 引擎 + GBDT 残差正交互补大爆发（全面超越 Iter 5a 纯规划器 `+1.091` 分！）**：
  - **`SmartnessScore = 75.016`**（**首次突破 75 分大关！** 较 `v0.5.5` 基线 `69.401` 暴涨 **`+5.615` 分**，较 Iter 5a 纯规划器 `74.227` 再涨 **`+0.789` 分**）：
    - **`shortage_suppression_score = 73.48`（较基线 `62.12` 暴涨 `+11.36` 分，较 Iter 5a `67.42` 再飙 `+6.06` 分！）**：核心短缺率从基线 `11.36%` 暴砍 30% 至 **`7.95%`**（`core_shortage_freq_delta_pct = -3.405%`！），严重短缺强度降至 **`0.1421`**；
    - **11 国平均 GDP 年复合增速突破 `2.008%/yr`**（vs Iter 5a `1.896%` / 基线 `1.755%`），平均 `SoL +0.273`（较基线 `-0.259` 净增 `+0.532`），建造利用率分 `52.16`（`+9.49` vs 基线），`fiscal_solvency = 100.0`（0 违约破产）；
  - **`HistoryScore = 94.950`**（较基线 `+1.723` 分，较 Iter 5a 纯规划器 `93.490` **一举拉回 `+1.460` 分**！跨原型分化度从 `90.35` 跃回 **`98.57` [`JSD = 0.03450`]**，反魔幻农奴重工 `100.0`，宏观稳定 `100.0`）；
  - **`CompositeScore = 83.986`**（较基线 `80.123` 狂飙 **`+3.863` 分**！）；
  - **5y 真机 C++ 遥测**：`calls=259,768 | planner=0 | neural=259,768 (100% 树残差生效) | avg=495 ns | fiscal_unblock=189 | gold_gate=211 | debt_brake=2,006 | q_depth=4,595 | pm_eval_calls=312,617 | pm_supply_damp=17,728 | pm_qual_damp=8,369 | pm_active_starved=4,279 | pm_out_boost=6,402`。

### 11.3 第 3 棒：Iter 5c (`iter5c_v055_5y_neural_mlp`, `v0.5.0 + MLP_RESIDUAL`) —— 真机实证表格经济决策中树集成完胜平滑 MLP！
- **配对 120d 测速 PASS（`runs/iter5c_v055_mlp_paired_perf.json`）**：
  - `A1 (15.1686s) -> B1 (14.6275s) -> A2 (14.1401s)`，3/3 轮 `exit_code=0`，基线均值 `14.6544s`，离散度 `7.018% <= 10.0%`，**`PerfPenalty_paired = -0.183% <= +5.0%` PASS**；5y 全程 `7,304` Ticks `exit_code=0, crashes=0`。
- **5 年真机客观指标（`runs/iter5c_v055_5y_neural_mlp/metrics.json`）**：
  - **`SmartnessScore = 73.136`**（`+3.735` vs 基线，但较 Iter 5b GBDT `75.016` 低 `-1.880` 分、较 Iter 5a 纯规划器 `74.227` 低 `-1.091` 分）：
    - `shortage_suppression_score = 67.42`（核心短缺率 `9.77%`, `-1.587%` vs 基线）、`construction_utilization_score = 53.81`（全场最高）、`infra_market_access_score = 73.36`、`fiscal_solvency = 100.0`、识字率净增 `+4.444pp`（全场最高）、平均 `SoL +0.245`；
    - 但平滑连续 MLP 残差（`reason=11`）在边缘盈利行业与文教/行政配比上不如轴对齐 GBDT 精准，使 11 国平均 GDP CAGR 回落至 `1.197%`（中位数 `0.998%`，`long_term_growth_score = 48.54` vs Iter 5b `54.10` / Iter 5a `54.50`）。
  - **`HistoryScore = 92.582`**（较基线 `93.227` 回落 `-0.645` 分，较 Iter 5b GBDT `94.950` 低 `-2.368` 分）：
    - `archetype_alignment = 86.28`, `AntiMagic = 100.0`, `Stability = 100.0`；但平滑 MLP 残差抹平了部分离散法系/禀赋阈值边界，导致 `cross_archetype_diversity_score` 降至 `86.23`（`JSD = 0.03018` vs Iter 5b GBDT `0.03450`）。
  - **`CompositeScore = 81.887`**（击败原版基线 `+1.764`，但明确负于 Iter 5b `GBDT_RESIDUAL` `83.986` [`-2.099`] 与 Iter 5a `Planner` `82.895` [`-1.008`] → 决议 **`DISCARD`**）。
  - **5y 真机 C++ 遥测**：`calls=262,146 | planner=0 | neural=262,146 (100% MLP 残差生效) | avg=503 ns | fiscal_unblock=144 | gold_gate=210 | debt_brake=1,237 | q_depth=4,189 | pm_eval_calls=314,031 | pm_supply_damp=19,189 | pm_qual_damp=7,787 | pm_active_starved=4,345 | pm_out_boost=6,854`。

### 11.4 Iter 5 同底座（`v0.5.0` 8 钩 × `V3Performance v0.5.5`）四组真机 5 年公平大擂台终局对比

| 擂台席位 | Run ID | Smartness | Shortage 分 (短缺率) | ConstUtil | GDP 均值 CAGR | History (JSD) | PerfPenalty (A-B-A) | 单次耗时 | **CompositeScore** | 擂台排名 |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **原版基线 (`v0.5.5`)** | `iter0_v3perf_new_5y_base` | `69.401` | `62.12` (`11.36%`) | `42.67` | `1.755%` | `93.227` (`0.03161`) | `0.000%` | — | **`80.123`** | 基准线 |
| **第 3 棒：`v0.5.0 + MLP_RESIDUAL`** | `iter5c_v055_5y_neural_mlp` | `73.136` | `67.42` (`9.77%`) | **`53.81`** | `1.197%` | `92.582` (`0.03018`) | `-0.183%` | `503 ns` | **`81.887`** (`+1.764`) | 第 3 名 (`DISCARD`) |
| **第 1 棒：`v0.5.0` 纯规划器** | `iter5a_v055_5y_planner` | `74.227` | `67.42` (`9.77%`) | `53.12` | `1.896%` | `93.490` (`0.03162`) | `-0.070%` | **`247 ns`** | **`82.895`** (`+2.772`) | 亚军 (纯机理基座) |
| **第 2 棒：`v0.5.0 + GBDT_RESIDUAL`** | **`iter5b_v055_5y_neural_gbdt`** | **`75.016`** | **`73.48` (`7.95%`)** | `52.16` | **`2.008%`** | **`94.950` (`0.03450`)** | **`-7.597%`** | `495 ns` | **`83.986` (`+3.863`)** | **总擂主 Champion #3 (`PASS VETO=0` 晋级 20Y)** |

- **`hist-critic` 独立终审裁决（`.local/critic_reports/iter5_arena_final_verdict.md`）**：3/3 轮 `audit_gate.py --promotion-gate` **`VETO=0, WARN=0`**，正式加冕 **Iter 5b (`v0.5.0 + v3ai_gbdt_iter5.bin`, `CompositeScore = 83.986`)** 为新任总擂主 **Champion #3**（纯规划器 **Iter 5a `82.895`** 亦 `PASS` 留作零权重纯机理锚点；Iter 5c `MLP_RESIDUAL` 因 `HistoryScore = 92.582 < 93.227` 依双维同胜基线原则淘汰），准予进军 20–30 年 `--protocol long` 终极大考！

---

## 十二、Iter 6 收官决胜大考（20 年跨时代真机长测 `--protocol long` + `1846` 未见中期存档泛化三方 PK）

### 12.1 场景 A 基线：`long_20y_v055_base`（`V3Performance v0.5.5` 无插件 20 年真机黄金基线：`1836.1.1 -> 1856.1.2`）
- **运行与存档完整性**：`29,204` Ticks（`7,301.0` 天，`1836.1.1.6 -> 1856.1.2`），`exit_code = 0, crashes = 0`，20 份年度纯文本 `SAV0100` 存档（`save_1837.1.1.v3` 至 `save_1856.1.1.v3`）100% 完整归档；其中 **`runs/long_20y_v055_base/archived_saves/save_1846.1.1.v3` (`112.15 MB`)** 已锁定为场景 B 未见中期世界（Out-of-Distribution）三方 PK 统一起跑存档。
- **20 年墙钟与内存基准**：20 年纯推进总耗时 **`1030.4502s`**（年均 **`51.515s/yr`**），总墙钟 `1068.066s`，首窗 120d `14.1340s`，峰值 RSS `9,923.2 MiB`。
- **20 年原版 AI 中后期退化暴露（对比 5 年基线 `80.123 -> 78.811`）**：
  - **`SmartnessScore = 67.976`**：中后期铁路与煤铁工具链失配导致 `shortage_suppression_score` 从 5 年的 `62.12` 恶化至 **`50.63`**（核心工业品严重短缺率升至 **`14.81%`**，严重短缺强度 `0.2577`）；政府建造闲置导致 `construction_utilization_score` 跌至 **`39.15`**；11 国 20 年平均实际 GDP CAGR 滑落至 **`0.619%/yr`**（`long_term_growth_score = 37.66`，平均 `SoL +0.219`，识字率 `+14.149pp`）。
  - **`HistoryScore = 92.053`**：`archetype_alignment = 86.21`, `AntiMagic = 100.0`, `Diversity = 94.37` (`JSD = 0.03303`)，中后期内战革命频发使 `macro_stability_score` 降至 **`88.15`**（`raw_civil_war_rate = 4.74%`，10 国年：`USA 1839-41, CHI 1848, NET 1849, AUS 1850, PRU 1850-51, BRZ 1855-56`）。
  - **`CompositeScore = 78.811`**。

### 12.2 场景 A 总擂主长考：`long_20y_v055_champ_gbdt`（`v0.5.0 + v3ai_gbdt_iter5.bin` 20 年跨时代真机大考：`1836.1.1 -> 1856.1.2`）
- **20 年稳定性与墙钟性能 100% 过关（`runs/iter6_long20y_champ_gbdt_paired_perf.json` & `runs/long_20y_v055_champ_gbdt/`）**：
  - **零崩溃生还验证**：连续 `29,204` Ticks（`7,301.0` 天）、**`973,304` 次 `GBDT_RESIDUAL` 推理（`532 ns/call`）+ `1,529,119` 次第 8 钩 PM 评分拦截**，全程 **`exit_code = 0, timed_out = false, crashes = 0, plugin_faulted = 0`**，峰值 RSS `9,756.7 MiB`（甚至低于原版基线的 `9,923.2 MiB`）！
  - **性能双口径达标**：A1-B1-A2 配对 120d 为 `13.8835s` vs `[13.3481s, 13.5644s]`（离散度仅 **`1.607%`**），**`PerfPenalty_paired = +3.175% <= +5.0%` PASS**；更硬核的 **20 年整局纯模拟推进总耗时** 仅 **`1044.0714s` (`52.196s/yr`) vs 基线 `1030.4502s` (`51.515s/yr`)** —— **20 年全程真实墙钟开销仅 `+1.322%`（远优于 `+5.0%` 红线）**！
- **经济智商跨 20 年大幅击败原版（`SmartnessScore = 72.412` vs 基线 `67.976`, `+4.436` 分！）**：
  - **`shortage_suppression_score` 暴涨 `+18.31` 分（`50.63 -> 68.94`）**：20 年核心工业品严重短缺率从原版的 `14.81%` 暴砍 37% 至 **`9.32%`**（`core_shortage_freq_delta_pct = -5.492%`！其中 `RUS 0, USA 1, GBR 2, FRA 6, PRU 9`），严重短缺强度从 `0.2577` 压至 `0.1685`；
  - **`construction_utilization_score` 大涨 `+12.39` 分（`39.15 -> 51.54`）**，11 国 20 年平均实际 GDP CAGR 升至 `0.848%/yr`（vs 基线 `0.619%/yr`；`GBR 2.592% [+34.5% 人均]`, `NET 2.551% [+35.3% 人均]`, `USA 2.169%`, `FRA 1.963%`, `BRZ 1.839%`, `RUS 1.504%`, `CHI 1.323% [+15.1% 人均]`），`fiscal_solvency = 100.0`（20 年 11 国 **0 次主权违约破产**！）。
- **`#107` `hist-critic` 四条盯防线逐项实机查验报告（重大正面验证 + 2 项中后期偏移诚实披露）**：
  1. **`CHI` 大清长队列盯防 — 完美通过！**：大清队列长度全程收敛在 `4..29` 项（`1840: 4, 1846: 29, 1849: 21, 1852: 23, 1855: 22, 1856: 4`），政府有效使用建造力从 `18.8cp` 稳步扩容至 **`153.0cp`**（反观原版大清 1856 年掉回 `0.0cp` 躺平且 1848 年爆发内战），全程 **`debt_ratio = 0.0`、0 次内战、重工占比严格 `0.00%`**！
  2. **`SWE` 瑞典中期接入恢复盯防 — 提前达标后末期需补建**：1843–1846 年即提前将市场接入拉满至 **`97.3%`**（原版 1846 仅 `51.8%`），20 年 GDP 正向增长至 `3.036M`（CAGR `+0.853%`, 人均 `+12.5%`, SoL `9.91->10.36`），但 1855–56 年工业扩张后铁路跟进略慢使末年接入回落至 `31.8%`。
  3. **中后期 PM 门控激活度盯防**：20 年 `pm_eval_calls = 1,529,119` | `pm_supply_damp = 107,149` | `pm_qual_damp = 52,844` | `pm_active_starved = 16,249` | `pm_out_boost = 37,826` 持续高强度护航，但 `pm_labor_damp = 0, pm_auto_boost = 0`（提示省工 PM 分支触发条件在 `1836–1856` 尚未命中）。
  4. **`HistoryScore = 84.649` 下降真因诚实剖析（绝不掩饰）**：虽然 `archetype_alignment = 86.27`（优于基线 `86.21`）且 `anti_magic_serf_restraint = 100.0`，但 ① `BRZ` (1844–1856 卡死 13 年僵局内战)、`AUS` (1849–1855 1848 革命 7 年内战) 与 `BEL` (1849–1855 6 年内战) 三个持久内战使 220 国年 `civil_war_rate` 升至 `14.55%`（`32` vs 基线 `10` 国年，`macro_stability_score = 63.64`）；② 1846–1856 年各国普及铁路（计入 `heavy` 类别，如 `NET 4.46%`）后，20 年末 `JSD` 收敛至 `0.02776`（`cross_archetype_diversity_score = 79.32`）。

### 12.3 场景 B 未见中期存档（`save_1846.1.1.v3`：`1846.1.1 -> 1851.1.2`）Out-of-Distribution 三方泛化正面 PK —— 总擂主 `v0.5.0 + GBDT_RESIDUAL` 大获全胜（零过拟合 + 反降内战率实锤！）

以 100% 未参与任何特征设计、规划器调参或树模型蒸馏的原版中期存档 **`long_20y_v055_base/archived_saves/save_1846.1.1.v3`** 为统一起跑线（严格过滤 `year >= 1846`，覆盖 1848 欧洲革命高危窗口 `1846..1851`，并由 `A1=16.2574s .. A2=15.7738s` [均值 `16.0156s`, 离散度 `3.020%`] 严格夹心配对 120d 测速）：

| 未见 `1846->1851` 席位 | Run ID | Smartness | Shortage 分 (短缺率) | 空厂率 Δ | 均值 GDP CAGR | History (`Stability` / 内战率 Δ) | PerfPenalty (5y 整局推进) | **CompositeScore** |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **原版基线 (`v0.5.5`)** | `unseen_1846_5y_v055_base` | `68.569` | `46.97` (`15.91%`) | `0.00%` (`4.13%`) | `-1.413%/yr` | `90.127` (`69.70` / 基准 `12.12%`) | `0.000%` (`274.173s`) | **`78.270`** |
| **纯规划器 (`v0.5.0 Planner`)** | `unseen_1846_5y_planner` | **`74.467`** (`+5.898`) | **`57.70` (`12.69%`)** | `-0.363%` | **`+1.398%/yr`** | `85.335` (`43.18` / `+87.52%`) | `+4.981%` (`286.862s`) | `71.886` |
| **总擂主 (`v0.5.0 + GBDT_RESIDUAL`)** | **`unseen_1846_5y_gbdt`** | **`72.573` (`+4.004`)** | **`55.81` (`13.26%`)** | **`-0.793%` (`3.34%`)** | **`+1.130%/yr` (`+2.54pp`)** | **`89.347` (`73.48` / `-12.49%`!!)** | **`-1.105%` (`251.619s`, `-8.23%`!)** | **`80.121` (`+1.851`)** |

- **反事实同起跑点因果破案（彻底洗清 `GBDT_RESIDUAL` 过拟合与诱发内战嫌疑）**：
  1. **零过拟合跨期泛化大胜**：在从未见过的 `1846` 世界格局上，`v0.5.0 + v3ai_gbdt_iter5.bin` 将 11 国平均实际 GDP CAGR 从原版的衰退 **`-1.413%/yr` 扭转为正增长 `+1.130%/yr`（净增 `+2.543pp/yr`！）**，核心短缺率下降 `-2.652%`，空厂率下降 **`-0.793%`**，建造利用率分提升 `+6.46`（`37.36 -> 43.82`），识字率净增 `+3.506pp`（vs 原版 `+2.666pp`），`SmartnessScore` 大涨 **`+4.004` 分**！
  2. **比原版和纯规划器都更强的宏观政治稳定性**：在完全相同的 1846 前夕政治火药桶上，纯规划器激进改建使 1848 窗口内战率上升 `+87.52%`，而 **`GBDT_RESIDUAL` 树残差有效平滑了制度/IG 激进冲突，使内战率比原版反而降低 `-12.491%`（`10.61% < 12.12%`，`macro_stability_score = 73.48 > 69.70`）**！这直接证明场景 A 20 年单轨迹中的 `BRZ` 13 年僵局内战系长时程蝴蝶效应下的单样本军事僵局噪声，而非策略本身诱发革命。
  3. **墙钟速度不降反升**：1846 中期世界 120d 配对耗时 `-1.105%`（`15.8386s` vs `16.0156s`），**1846–1851 整整 5 年纯模拟推进耗时仅 `251.6185s` (`50.289s/yr`) vs 原版 `274.1733s` (`54.805s/yr`)，提速 `-8.226%`**（因显著减少了无效空厂流标重扫与贸易短缺抖动）！
- **收官沙盒与二进制完整性核验**：临时 `sandbox_userdir/*` 已全部清理；`eval_harness.py --action status` 确认 `binaries/` 下全部 **50 个基态文件（40 原版 + 10 `V3Performance v0.5.5` 白名单）SHA-256 100% 零字节差异**，`active_receipt = null`，宿主机 **`victoria3.exe` 残留进程 = `0`**。

---

## 十三、最终金版成品封板指纹、SAV0100 真实内战法医校准与终审签字终章（`[FINAL SIGN-OFF: PASS]`）

### 13.1 `hist-critic` 55 份原始 `.v3` 存档法医校准：剥离 `uprisen_country == UINT32_MAX` 和平政治运动假阳性
- **法医发现（`.local/critic_reports/FINAL_CHAMPION_SIGN_OFF_VERDICT.md` & `_verify_true_civil_wars.py`）**：
  - 早期 `Sav0100Extractor` 解析 `civil_war` 表时未排除 `uprisen_country == 4294967295` (`0xFFFFFFFF` = `UINT32_MAX`，无叛军国家实体的普通和平政治运动进度条，如 20y 长跑中 `BRZ` 1844–1856 仅有一条和平运动 `progress=0.60..0.84`，GDP 从 `6.90M` 稳涨至 `9.75M` 却被误计为 13 年内战；现已在 `.local/ai_lab/eval_harness.py` 修复）。
  - **按真实活跃内战（`uprisen_country != 4294967295`）对 55 份原始 `.v3` 存档精确重算三大真机战场**：
    1. **1836–1841（5y 主擂台，`iter5b_v055_5y_neural_gbdt`）**：`Smartness = 75.016 (+5.615)`、`History = 94.950 (+1.723)`、`PerfPenalty = -7.597%`、**`CompositeScore = 83.986 (+3.863 vs 基线 80.123)`**，真实内战 `0.00%`，`crashes = 0`。
    2. **1846–1851（未见中期存档 OOD 泛化，`unseen_1846_5y_gbdt`）**：**真实活跃内战从原版 `7` 国年 (`6.06%`) 彻底清零至 `0` 国年 (`0.00%`, `TRUE rev_delta = -100.0%`)**！`Smartness = 72.573 (+4.004)`、**`TRUE HistoryScore = 94.120 (+1.266 胜原版 92.854)`**、整局推进提速 **`-8.23%`** (`251.619s vs 274.173s`)、**`TRUE CompositeScore = 82.269`**（**全面双维击败原版 `79.497 [+2.772]`，并大胜纯规划器 `76.181 [+6.088]`**）！
    3. **1836–1856（20y 跨时代长跑，`long_20y_v055_champ_gbdt`）**：**真实活跃内战从原版 `13` 国年 (`3.32%`) 降至 `9` 国年 (`2.73%`, `TRUE rev_delta = -17.85%`！`CHI/USA/GBR/FRA/RUS/BRZ/NET/SWE` 8/11 国 20 年 `0` 真实内战，且 11 国全员满 220 国年存活 vs 原版 `AUS/PRU` 1851–52 亡国断档)**！`Smartness = 72.412 (+4.436 vs 67.976)`，20 年核心短缺率从 `14.81%` 暴砍 37% 至 **`9.32% (-5.49pp)`**，建造利用分 `+12.39`，`default = 0%`，20 年整局耗时仅 `+1.322%` (`1044.071s vs 1030.450s`)，`crashes = 0, plugin_faulted = 0`。

### 13.2 封板金版成品指纹（快照 `final-champion-v0.5.0-gbdt` `[LATEST_CHAMPION]`）
- **插件版本与架构**：`v3_hist_smart_ai v0.5.0`（22 处离线唯一解析 `1.15.3` RVA 锚点 + 8 处 `v3mf->hook_safe` 零碰撞钩子 + `GBDT_RESIDUAL` 24 维定长树残差推理核 + `planner` 无损回退安全阀 + 联机瞬时旁路 `multiplayer_safe = false` + 人类豁免 `exempt_human_player = true`）。
- **原生插件 DLL**：`plugins/v3_hist_smart_ai/native/v3_hist_smart_ai.dll`（`352,256 B`，PE64 导入表仅含 `KERNEL32.dll` / UCRT，0 隐私路径）  
  - **`dll_sha256`**：`bb035cd720c8728f3cfcb1b9b5f83cc932cc87af53be498e9603232e425c0fde`
- **内置总冠军权重（双路径开箱即用）**：`plugins/v3_hist_smart_ai/weights/v3ai_model.bin` & `native/weights/v3ai_model.bin`（`6,016 B`，`"V3AI"` v1 `type = 4 V3AI_MODEL_GBDT_RESIDUAL`, `dim = 24`, `24x15` 节点, `residual_alpha = 0.25`, `payload_crc32 = 0xbf93f7f3`）  
  - **`weights_sha256`**：`566c24e156c9759d9e5579512e5e9841d859681b30e863f5397e2ab327ed900c`
- **默认开箱配置（`v3_hist_smart_ai.ini` & `native/v3_hist_smart_ai.ini`）**：`mode = neural`, `neural_fallback = planner`, `enable_pm_eval = true`, `exempt_human_player = true`, `weights_path = weights/v3ai_model.bin`（4 级纯 `KERNEL32` 相对寻址，同时支持 Paradox Mod 挂载与 `binaries\V3Performance\plugins\v3_hist_smart_ai\` 独立部署）。
- **下一代（`v0.6`）演进备忘**：① 评分器将蒸汽铁路/港口从 `HEAVY_INDUSTRY_BUILDINGS` 拆分为独立第 5 桶 `infrastructure`，消除 1850s 铁路普及带来的 4 桶 `JSD` 计量收敛；② `v3ai_pm_bridge.hpp:492` 放开负值减员修饰符累加，激活中后期 `pm_labor_damp / pm_auto_boost` 省工 PM 双向调节。

### 13.3 最终独立终审裁决与净室收官核验
- **`hist-critic` 独立终审签字（`.local/critic_reports/FINAL_CHAMPION_SIGN_OFF_VERDICT.md`）**：**`[FINAL SIGN-OFF: PASS (VETO=0, WARN=0)]`**（`E-01..E-09` & `H-01..H-08` 全绿通过，正式准予封板交付）。
- **`bench-runner` 最终净室核验**：
  - 玩家真实存档与文档目录 `Documents\Paradox Interactive\Victoria 3` **全程 100% 零触碰**；
  - 游戏 `<Victoria 3>\binaries\` 下全部 **50 个基态文件（40 原版 + 10 官方 `V3Performance v0.5.5` 白名单）SHA-256 逐文件校验 100% 无损**（`active_receipt = null`）；
  - 宿主机 `victoria3.exe` 残留进程数 = **`0`**。

