# Victoria 3 Historical & Smart AI

这是面向 Windows x64 版《维多利亚 3》1.15.3 的单机 AI 插件。它会调整 AI 的建筑投资、建设预算、税收和生产方式决策。默认使用经济规划器和随包提供的树模型，并豁免玩家控制的国家。启用后，同一存档的后续发展可能与原版不同。

**[安装说明](INSTALL.md)** · [发布说明](RELEASE_NOTES.md) · [历史实验记录](EXPERIMENT_LOG.md) · [模型格式](../../trainer/weights_format.md)

已有 V3Performance v0.5.5 或独立框架时选 `plugin` 包。全新安装可选 `standalone` 包，自带 V3ModFramework。两个包共用同一份 AI 插件。性能补丁的标准包不包含它。

## 单机适用范围

- 只接受 `release/1.15.3`。加载时核对引擎入口，失败由宿主撤销本次注册。联机时保留原版评分。未做双端验收，请在联机前移出插件并重启游戏。
- 订单读取失败、无法确认当前国家或生产方式增量时，保留原版结果。建设队列的重试次数按游戏周计算。队列增长可以提前恢复重试。切换国家时重新读取控制权，检测到世界、逻辑对象变化或游戏时间回退后重新读取经济快照。
- `shadow` 会读取经济数据并记录评分，保留游戏原分。退出时可在 `binaries/V3ModFramework/v3mf.log` 中查看 `session:` 行，区分实际调用和仅完成挂载。`neural`、`planner` 会介入决策。
- 历史实验中的分数、长期稳定性和耗时仅适用于对应的实验构建。复测时需固定版本、存档、播放集、DLC、模型与配置，并分别记录原版、观察模式和实际干预模式。

### 实机验证

测试 DLL 时直接用现有 Steam 安装，不另建游戏副本。关闭游戏后记录原文件和哈希，已有兼容框架时只临时放入插件。需要替换的文件先备份。用临时用户目录保护玩家存档。游戏退出后只移除本次部署且内容未变的文件，恢复备份并复核哈希。

v0.5.0 单机验收使用 Steam 1.15.3、18 项 DLC 和《工业与财富》1920 年存档。各组从同一输入推进至 1921 年 1 月 2 日，共 688 个模拟刻。按 `logs/dedicated_server.log` 核对进度，按 `v3mf.log` 退出时的 `building_writes` 和 `pm_writes` 核对实际评分修改。调用次数不代表干预次数。

| 安装方式与模式 | 建造改分 | 生产方式改分 | 相对原版新增 / 减少的日志条目 |
| --- | ---: | ---: | ---: |
| 独立框架，`shadow` | 0 | 0 | 0 / 0 |
| 独立框架，`neural` | 16,227 | 4,481 | 7 / 4 |
| 完整 V3Performance v0.5.5，`neural`，连续两轮各自结果 | 16,227 | 4,481 | 7 / 4 |

观察模式记录了 16,047 次建造评分和 80,878 次生产方式评估，1921 年 1 月 1 日的规范化存档摘要与原版一致。干预模式改变经济和战争进程，原版战争数据块的固定长度不再适用，需比较同配置多轮回放以及停用后的读档结果。三轮干预的错误日志计数一致，逐行比较存档仅发现文件头、本机时间和 126 处海战提示标识不同。这一结果仅适用于本次单机回放。

相对原版，干预模式多出的条目涉及脚本随机范围、利益集团重复加入游说团、已解散编队重新定位和总部港口连通性。三轮都正常退出。

关闭 AI 和性能补丁后，分别读入原版、独立包和共载版的自动存档。三组均从 1921 年 1 月 1 日推进至 2 月 2 日，共 128 个模拟刻，正常退出。原版存档续跑也出现了已解散编队的断言。两份 AI 存档续跑的错误日志计数一致，相对原版另有一条 `NBattles::CanSwitchStatus` 断言。存档各行位置随游戏进度改变，比较读档日志时应区分报错内容与行号差异。这些记录不足以确认断言原因。

此前两个线程同时首次查询经济快照，后来的线程可能因刷新锁被占用直接放弃评分。现在可刷新查询等待后复查完整键和游戏周，已有快照的读取不获取刷新锁。工厂评分也不再取决于港口候选是否先被处理。`tests/test_engine_bridge.cpp` 覆盖了并发冷读只重建一次、两个读者得到同一结果以及禁止刷新时立即回退。

这一轮使用观察者回放。玩家换国、联机旁路及热重载的保护逻辑通过离线回归，未做双端联机验收。若原生换档完全复用逻辑对象和世界地址、游戏时间在同一周内向前且未观察到卸载，时钟不能区分两次世界状态。跨档对照时请重新启动游戏。

## 独立构建与打包

在仓库根目录使用 PowerShell 和 Python 3.12。主机和插件使用同一套 Windows x64 编译工具链。若已安装 Zig 或兼容 Clang，可以省去 `ziglang`。

```powershell
python -m pip install ziglang numpy
python -B -X utf8 src/framework/tools/v3mf_build.py --host --no-update-manifest --werror
python -B -X utf8 src/framework/plugins/v3_hist_smart_ai/tools/run_offline_tests.py --werror
python -B -X utf8 src/framework/trainer/test_trainer_pipeline.py
python -B -X utf8 src/framework/plugins/v3_hist_smart_ai/tests/test_package_ai.py
python -B -X utf8 src/framework/plugins/v3_hist_smart_ai/tools/package_ai.py
```

每步通过后再执行下一步。`run_offline_tests.py` 会重编插件，运行配置、并发、经济快照、生产方式、C 接口和模型回归。设置 `V3MF_VIC3_EXE` 指向本地 1.15.3 的 `victoria3.exe` 可附加只读映射检查。未设置时，离线构建不能证明游戏内挂载成功。

两个 ZIP 和 `SHA256SUMS.txt` 位于 `src/framework/release_out/v3_hist_smart_ai/`。打包工具核对 DLL 内嵌清单、游戏版本和模型，按实际构建的 DLL 计算哈希，仅写入 ZIP 内的 `plugin.json`。手工部署源码中的 `native/` 前，请在运行离线测试时加 `--update-manifest`。若保留了旧哈希，框架会拒绝加载。

AI 分支使用[独立工作流](../../../../.github/workflows/ai.yml)。分支推送和 `ai-v<插件版本>` 标签都会生成可下载的构建产物。标签版本须匹配 `native/plugin.json`，更新时同步 DLL 清单与 Mod 元数据。该工作流不会创建公开 Release。公开发布时，用同一批验收过的两个 ZIP 和校验文件，避免混用本地与 CI 产物。保留性能补丁的 `v*` 标签和仓库 Latest 位置。

## 开发用播放集

开发时也可将插件项目作为本地 Mod，保留 `.metadata/`、脚本和编译好的 `native/`。先移走同名全局插件，再按[框架安装说明](../../README.md#安装插件)开启 `scan_enabled_mods`，仅在可信播放集中启用。全局安装读取 DLL 同目录的配置和权重。播放集安装优先读取 Mod 根目录配置，权重相对于所选配置所在目录。公开的两个 ZIP 均按全局插件打包，不含脚本与训练工具。

## `.ini` 配置与控制台命令

`v3_hist_smart_ai.ini` 可在游戏运行时重载。旧配置的 `[pm] enable_pm_eval` 仅在 `[general]` 没有指定该键时生效。核心 `[general]` 项见下表。

| 配置键 | 默认值 | 说明 |
| --- | --- | --- |
| `mode` | `neural` | 决策模式：`neural`（规划器基座 + GBDT/MLP 残差）、`planner`（纯显式机理规划器）、`shadow`（只观测记录不改原版分）、`vanilla`（完全旁路） |
| `neural_fallback` | `planner` | 当 `mode = neural` 且权重缺失或 CRC32 校验未通过时的安全回退模式（`planner` 或 `vanilla`） |
| `exempt_human_player` | `true` | 是否豁免人类玩家控制的国家（保持玩家手操国家的自治投资原版评分） |
| `enable_pm_eval` | `true` | 是否启用第 8 钩 `ai.pm.eval_pm_score` 生产方式四门防断链评分门控 |
| `weights_path` | `weights/v3ai_model.bin` | 相对于插件目录或 Mod 根目录的二进制模型权重路径 |

在 `binaries/V3ModFramework/framework.ini` 的 `[general]` 段设置 `console=1`，重启后在框架控制台使用以下命令。

- `v3ai.status` 查看生效模式、挂载状态、模型校验值和评分耗时。
- `v3ai.mode <vanilla|shadow|planner|neural>` 临时切换模式。
- `v3ai.reload` 从本次启动时选定的目录重新读取配置和模型，成功后清除临时模式。配置缺失、为空、超限、缺少有效的 `[general] mode` 或没有可用模型槽时，继续使用原配置。模型无效时按 `neural_fallback` 回退。
- `v3ai.dump` 查看评分分布、财政和生产方式干预计数。
