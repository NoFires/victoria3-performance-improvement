# Victoria 3 Historical & Smart AI (`v3_hist_smart_ai` `v0.5.0`)

面向《维多利亚 3》Steam Win64 `1.15.3` 的 **V3ModFramework 可选独立 C++20 原生 AI 经济规划、生产方式（PM）冲击防断链与定长树残差（GBDT）内联推理插件**，与 `V3Performance v0.5.5`（10 文件标准包）100% 零冲突共存。

> **独立可选声明**：本插件源码仅位于 `src/framework/plugins/v3_hist_smart_ai/`，**不打入 `V3Performance` 默认 10 文件发布包**。默认安装 `V3Performance` 不会加载或启用本插件，完全保持原版游戏模拟规则与确定性。本插件仅限单机游戏使用（进入多人联机时自动 100% 旁路）。

## 一、核心架构特性

1. **22 锚点动态解析与 8 `hook_safe` 零冲突共存（Fail-Closed）**：
   - 全程通过 `sdk/v3mf_anchor.h` 特征码动态解析 22 个 `1.15.3` 引擎锚点，挂载 8 个零 RNG 消耗的 `hook_safe` 回调（统一建造候选评分、政府建造预算健康度与金库储备门双锁破局、自适应并发队列深度、建造部门防过热护栏、防过早降税、暂停阈值缓冲、以及第 8 钩 `ai.pm.eval_pm_score` 四门冲击防断链 PM 评估），零裸 RVA 硬编码，与 `V3Performance v0.5.5` 全部 584 项优化钩点零重叠；
   - 4 个稀疏实体池与 4 个 Jomini DB 单例控制块在加载期静态 RIP 解码为只读 `.data` 槽，运行时 0 次调用引擎函数；进程退出收到 `V3MF_EVENT_PROCESS_EXIT` 瞬时静默旁路全部钩点；
   - 热路径入口实时检查联机标志（`mp_role != 0` 时 100% 零副作用旁路），静态清单严格不声明 `V3MF_FLAG_MULTIPLAYER_SAFE`，并默认豁免人类玩家控制国家（`exempt_human_player = true`）。
2. **显式机理规划器 + 24 棵定长残差 GBDT 内联推理（零外部 DLL 依赖）**：
   - 内置经真机 5 年擂台（`CompositeScore = 83.986` vs 基线 `80.123`）、`1846` 未见中期存档泛化（`82.269` vs 基线 `79.497`）与 20 年跨时代长跑（`29,204` Ticks 零崩溃，核心工业品严重短缺率 `-37.1%`）验证的总冠军残差树权重 `weights/v3ai_model.bin`（`6,016 B`，`V3AI_MODEL_GBDT_RESIDUAL`，IEEE 802.3 CRC-32 校验失败自动无损回退 `planner`）；
   - 纯 C++20 + SSE2 静态缓冲区实现，热路径零堆分配，PE 导入表严格仅依赖 `KERNEL32.dll` 与系统 UCRT。
   - 完整评测账本见 [EXPERIMENT_LOG.md](EXPERIMENT_LOG.md)，二进制权重格式规范见 [../../trainer/weights_format.md](../../trainer/weights_format.md)。

## 二、编译与离线验证

在仓库根目录下执行（需要 Zig 或 Clang `x86_64-windows-gnu` 工具链，可通过 `--bootstrap-zig` 自动准备）：

```powershell
# 1. 编译插件 DLL（输出至 src/framework/plugins/v3_hist_smart_ai/native/v3_hist_smart_ai.dll）
python -B -X utf8 src/framework/tools/v3mf_build.py --plugin src/framework/plugins/v3_hist_smart_ai/native --no-update-manifest --werror

# 2. 运行离线门禁（Paradox 脚本静态校验 + PE 导入/隐私门禁 + C ABI / GBDT / CRC32 / PM 四门单测）
# 若设置环境变量 $env:V3MF_VIC3_EXE = "<Victoria 3>\binaries\victoria3.exe"，将额外执行只读 PE 映射 22 锚点实测；未设置时自动跳过真机映射段。
python -B -X utf8 src/framework/plugins/v3_hist_smart_ai/tools/run_offline_tests.py --werror

# 3. 运行配套离线诊断、超参优化与蒸馏工具链端到端单测（需 numpy）
python -B -X utf8 src/framework/trainer/test_trainer_pipeline.py
```

## 三、两种挂载启用方式

先按上方步骤编译出 `native/v3_hist_smart_ai.dll`，并在已安装 `V3Performance v0.5.5+`（或独立 `V3ModFramework`）的前提下任选一种方式启用（同一插件 ID 全局目录优先，切换方式前请先移走另一处的副本）：

### 方式 A：全局插件目录挂载（独立于播放集，推荐快速启用）

将 `native/` 目录下的以下文件一并复制到 `<Victoria 3>\binaries\V3Performance\plugins\v3_hist_smart_ai\`：

```text
<Victoria 3>\binaries\V3Performance\plugins\v3_hist_smart_ai\
├── v3_hist_smart_ai.dll
├── plugin.json
├── v3_hist_smart_ai.ini
└── weights\
    └── v3ai_model.bin
```

正常通过 `Play.exe` 或已配置的 Steam 启动项进入游戏，在 `<Victoria 3>\binaries\V3ModFramework\v3mf.log` 中确认存在 `v3_hist_smart_ai` 的初始化记录。

### 方式 B：随 Paradox Mod 播放集启停挂载

1. 将整个 `v3_hist_smart_ai/` 目录（含已编译的 `native/v3_hist_smart_ai.dll`、`.metadata/`、`common/`、`events/`、`localization/`、`v3_hist_smart_ai.ini` 与 `weights/v3ai_model.bin`）复制到本地 Mod 目录 `<Documents>\Paradox Interactive\Victoria 3\mod\v3_hist_smart_ai\`，并在启动器播放集中启用 **Victoria 3 Historical & Smart AI**；
2. 在 `<Victoria 3>\binaries\V3ModFramework\framework.ini` 中启用播放集 Mod 扫描（详见 [框架文档](../../README.md#安装插件)）：

```ini
[discovery]
scan_enabled_mods=1
```

## 四、`.ini` 配置与控制台命令

`v3_hist_smart_ai.ini` 支持游戏内零重启热重载，核心 `[general]` 项如下：

| 配置键 | 默认值 | 说明 |
| --- | --- | --- |
| `mode` | `neural` | 决策模式：`neural`（规划器基座 + GBDT/MLP 残差）、`planner`（纯显式机理规划器）、`shadow`（只观测记录不改原版分）、`vanilla`（完全旁路） |
| `neural_fallback` | `planner` | 当 `mode = neural` 且权重缺失或 CRC32 校验未通过时的安全回退模式（`planner` 或 `vanilla`） |
| `exempt_human_player` | `true` | 是否豁免人类玩家控制的国家（保持玩家手操国家的自治投资原版评分） |
| `enable_pm_eval` | `true` | 是否启用第 8 钩 `ai.pm.eval_pm_score` 生产方式四门防断链评分门控 |
| `weights_path` | `weights/v3ai_model.bin` | 相对于插件目录或 Mod 根目录的二进制模型权重路径 |

在 `-debug_mode` 游戏控制台中可使用以下 4 条诊断与热调命令：

- `v3ai.status`：查看当前生效模式、8 钩解析 RVA、PM 目录状态、权重 CRC32 与平均单次纳秒耗时；
- `v3ai.mode <vanilla|shadow|planner|neural>`：零重启实时切换 AI 决策内核；
- `v3ai.reload`：零重启从磁盘热重载 `v3_hist_smart_ai.ini` 与 `weights/v3ai_model.bin`（8 槽无锁世代环切换）；
- `v3ai.dump`：输出无锁环形遥测摘要及产业链瓶颈、空厂否决、财政解锁与 PM 四门干预分布。
