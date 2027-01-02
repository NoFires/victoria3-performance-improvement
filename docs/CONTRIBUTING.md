# 贡献指南（Contributing to V3 Performance）

**简体中文** | [English](en/CONTRIBUTING.md)

欢迎提交代码、测试结果、引擎分析或文档改进。以下三项要求适用于所有优化方案。

## 一、核心要求

1. **不改玩法规则**。保持原有的 AI 决策规则、经济计算结果和随机数序列。
2. **不破坏存档兼容性**。在相同游戏版本和 Mod 配置下，启用补丁后游戏应能读取原有存档，停用后也应能读取启用期间保存的进度。
3. **不显著降低画面质量**。允许轻微视觉差异，地图、战场和界面上的关键信息应保持清晰可辨。

### 工程技术规范

- 优化仅在运行时生效，不改写游戏原文件或玩家存档。
- 合入默认配置前，按标准流程完成 120 个游戏日的对比测试。[scripts/compare.py](../scripts/compare.py) 输出的 `same_simulation` 必须为 `true`，`added_errors` 和 `removed_errors` 均须为空对象（`{}`）。
- 未经真实双端联机零 OOS 验证的模拟快路径，必须检查多人联机标志 `[base + 0x5c9d578] == 0`，进入联机时自动无损回退原版。
- 启用 MinHook 挂钩前必须校验入口或调用点的机器码签名（推荐 24 字节），禁止猜测偏移。核心挂钩准备失败时回滚整批优化。可选的 `mp_gui_diag` 诊断挂钩逐项校验，失败时跳过对应项。
- **保护隐私与本机环境信息**：源码、测试、注释、文档与日志模板中一律不得出现个人用户名、个人绝对盘符路径、本机工具安装目录、原始 SteamID 或可识别个人的本地归档路径；示例路径统一使用 `<Victoria 3>\binaries\`、`<path-to-python>`、`%TEMP%` 等通用占位符。

---

## 二、开发环境与构建测试

### 环境要求

- **操作系统**：Windows x64（Windows 10 / 11）
- **C++ 工具链**：MSYS2 UCRT64（`g++` 13+，支持 C++20）
- **脚本环境**：PowerShell 7+（或 Windows PowerShell 5.1）与 Python 3.11+，CI 使用 3.12（运行 Python 单元测试与基准工具需安装 `psutil`）

`build.ps1` 会按 `-Toolchain` 参数、`$env:V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 与默认 `C:\msys64\ucrt64\bin` 依次自动定位 UCRT64 工具链，请勿在提交文件中硬编码工具链路径。

### 并行与增量构建

构建命令不变。脚本优先使用 `PATH` 中的 Ninja，找不到时用 pip 安装到仓库的 `.local/ninja/`。离线环境请预装 Ninja 和 Zig。并发数受逻辑处理器数和可用物理内存限制。两种构建共用输出目录，请按顺序运行。

Ninja 在 `.local/native/` 下按源码路径和编译选项复用对象文件，GCC 记录头文件和直接包含的 `.cpp` 依赖。切换诊断版时会重新链接受影响的目标。连续执行两次相同命令，第二次应显示 `ninja: no work to do.`，原生测试仍会完整运行。

原地升级 Zig 或需要全量重建时，先等构建结束再移走 `.local/native/`。框架宿主的依赖记录无法识别同一路径下的所有工具链变化。若还要排除编译器缓存，先在当前终端设置 `$env:CCACHE_DISABLE = '1'`。

本地可选用 `ccache`。CI 在主线和开发分支原生构建通过后保存各自的编译缓存，PR 只读。分支与 PR 还会复用固定版本的 Zig 和标准库缓存。发布标签和手动构建从头编译。比较两次构建产物时请使用同一路径，保留原有库顺序和输出路径的斜杠写法，避免 MinGW 的链接布局或 DLL 基址发生变化。

### 常用命令

在仓库根目录运行以下命令。`python -B -m unittest` 自动发现 `tests/test_*.py`，单独复测联机脚本可用 `python -B -m unittest tests.test_mp`。部署测试使用临时文件。入口测试 `tests/bootstrap.py` 依赖构建产物，每次构建后单独运行。

在 Windows 下，`build.ps1` 会把当前 PowerShell 会话的 `TEMP` 和 `TMP` 指向 `.local`。构建后重跑全量 Python 测试时请使用新终端或恢复原来的临时目录。否则 `test_public_room` 可能在临时用户目录里建立共享 `shadercache` 联接，随后作为文件读取时报 `PermissionError`。无需删除缓存。

改动 Hook 管理时，`build.ps1` 会用[双 DLL 用例](../tests/hook_service.cpp)验证两种加载顺序、并发争用、字节区间、撤销和主线程采样。另在 `src/framework/` 运行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror`，核对旧 API 边界和插件异常回滚。向 `V3MF_API` 末尾追加可选字段时，同步更新[兼容性测试](../src/framework/tests/test_sdk_compat.c)的完整模拟表，保留旧表截断和最后一个指针不完整的检查。构造[管理器测试 DLL](../src/framework/tests/test_manager_py.py)时，即使没有清单，也要把普通入口的 RVA 留在导出目录之外。落在目录内的入口会被宿主识别为转发导出并拒绝加载。实机验证需确认框架在游戏进程内加载，参见[跨模块 Hook 对照](BENCHMARKING.md#跨模块-hook-对照)。

**插件开发工具**　修改 [公共插件接口](../src/framework/sdk/v3mf_sdk.h)、测试夹具、工程模板或打包脚本时，先在 `src/framework/` 完成框架全量测试。Windows 下启动管理器测试子进程时也要传 `-X utf8`，父进程的命令行选项不会自动继承，重定向中文编译日志时可能触发 `UnicodeEncodeError`。再按[接入步骤](../src/framework/README.md#从仓库使用公共插件接口)克隆仓库，在独立目录运行[建项目、编译、静态检查、离线测试](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#工程模板与调试)。使用带空格和中文的目录，覆盖 C11、C++20、同名冲突、缺失服务和清单不匹配。分别用 `--profile lite` 和 `--profile heavy` 生成工程，检查仓库中的 `V3MF::SDK` 只暴露公开头文件。`new-mod --profile heavy` 支持 `--template gfx`（含 `v3mf_gfx.h`、可选 ImGui/D3D11 接入点与 `native/plugin.rc` 资源脚本）、`--min-api-version 2`、`--early-init` 以及内建 CTest 集成。两种构建均用 `--check-plugin` 核对成品，另在管理器 D004 确认单方声明 `gfx` 和动态运行库导入会被报告；校验通过的五个官方内置插件仅放行空权限或单一 `"config"`（无第三方插件时模组设置菜单仍保持隐藏）。调试符号可携带本机路径，不能进入发布包。测试真实插件时通过 `debug-plugin --dll` 确认选中副本的 SHA-256 和上次加载记录，避免误测旧文件。

**升级前**先关闭游戏，将与当前安装匹配的 `dist` 或 `dist-plugin` 保存到构建目录外的 `$oldDist`。`$gameDir` 指向实际的 `binaries` 目录。`v0.6.0+` 主发布包名为 `V3Performance-<版本>-win64-v3-1.15.3.zip`（去掉 `-runtime` 后缀，保留 `-v3-1.15.3` 提示适用游戏版本，无需额外跳板包）。线上 `v0.5.4–v0.5.7` 可直接自动升级并补齐全部 20 个文件；自动更新器不锁死单一游戏版本，后续跨根切至 `V3ModFramework-*` 时优先匹配新包。构建并验证新版后，保持原入口类型，使用 `./deploy.ps1 -GameDir $gameDir -UpgradeFrom $oldDist`。插件入口另加 `-Plugin`，链式入口沿用原配置，无需再传 `-ChainName`。

部署脚本识别 9、10、13 和 20 项布局，按旧包逐项核对已安装文件的 SHA-256。混合布局、被修改的旧 DLL 或未登记的同名插件文件会阻止升级。旧文件移到仓库的 `.local/removed-*`，新文件逐一校验后才启用入口。安装报错时尝试恢复旧文件。进程被强制终止时应先核对备份与安装目录，避免直接覆盖。卸载时保留匹配的构建产物，运行 `./deploy.ps1 -GameDir $gameDir -Uninstall`。用户配置、第三方插件和改过的菜单资源会留在原处。

**跨目录升级演练与事务迁移**　只读沙箱演练使用[演练脚本](../scripts/rehearse_upgrade.py)。把可信的新版 `SHA256SUMS.txt` 放到解压包根目录，与 `version.dll` 并列。旧标准包提供对应版本的原始校验清单，执行 `python -B scripts/rehearse_upgrade.py "$gameDir" "<新版解压目录>" --previous-sums "<旧版清单路径>"`。全新安装或只装了旧独立框架时省略 `--previous-sums`。旧独立及链式框架另需匹配的 `install_receipt.json` 和入口 DLL。旧插件入口、归属不明或同路径内容冲突时停止。

正式旧安装迁移使用五阶段事务引擎 [scripts/v3_migrate.py](../scripts/v3_migrate.py)（也可通过完整仓库中的 `python -B -X utf8 src/framework/tools/v3mf_manager.py migrate <plan|apply|resume|rollback|status>` 按需延迟调用；仅稀疏检出 `src/framework/` 时省略 `migrate` 不影响管理器其他命令）。引擎支持断点恢复、幂等重跑与失败自动回滚，除已验真 `install_receipt.json` 外亦兼容 `v0.5.5–v0.5.7` 内置创建的纯数据 `binaries\V3ModFramework\` 目录（须无收据/入口/冲突文件且符合已知数据项与正特征，发现 `Play.exe` 或 `V3TaskQueue.dll` 即拒删）；退役文件清单含 `V3Performance.dll`、`V3Memory.dll`、`V3Scheduler.dll` 与 `MinHook-LICENSE.txt`；同名异内容文件保留双方并中止清理旧目录；旧 `plugins\V3PerformanceLoader.dll` 仅在核验旧发行哈希与替代标准入口后移入备份，且仅删空 `plugins\`、绝对保留其他插件与 `binaries\freight\`。迁移第三方插件后，仅对实际迁移 DLL 的 SHA-256 一致且无 `.fault`/`.pending` 隔离标记的原有效 `trust\*.allow` 自动按新路径键与 `host_source="primary"` 续期（不提权，外置 `"mod"` 授权无隔离保活）；未续期或变更的插件记入 `reapproval_required`，原 `trust\` 完整保留备份。核心运行日志（`v3perf_error.log`、`v3mf.log`、`updater.log`）本期继续留在数据根目录以保持现有工具与测试兼容，`logs\` 与 `cache\` 作为扩展和插件保留子目录在迁移时一并无损搬迁。

演练只在临时目录生成并校验副本，退出后清理副本。`python -B -m unittest tests.test_framework_upgrade tests.test_steam_launch tests.test_release_archive` 分别核对迁移状态机、模拟 Steam 启动路径切换回滚以及跨文件 20 项发行清单与 14 项链式保留名（含 `v3mod_framework.dll` 与五个内置插件 DLL）一致性。离线测试不能替代真实 Steam 启动、实机多插件加载或双端联机验证。

**初装或升级后重装**时按以下顺序执行。两次构建共用 `dist`，先验证[统一诊断版](BENCHMARKING.md#定位每周慢-tick-与自治投资开销)，最后生成正式版。任一步失败时先排查原因，不要部署。

```powershell
$gameDir = '<Victoria 3>\binaries'  # 替换为实际路径
python -m pip install psutil
python -B -m unittest
./tests/test_deploy.ps1
./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap
./build.ps1
python -B -m unittest tests.bootstrap
# 仅需离线验证时到此为止
./deploy.ps1 -GameDir $gameDir
```

> [!WARNING]
> **切勿在 `victoria3.exe` 进程运行时执行 `./deploy.ps1` 或覆盖 `<Victoria 3>\binaries\` 下的任何 DLL。** 日常开发与单元测试应完全离线完成，待确认无游戏进程后再部署实机测试。

### 历史问题与组合回归测试集

在仓库根目录运行 [离线测试集](../tests/regressions.py)。需要 Python、`psutil` 和 UCRT64 工具链。每次从当前源码临时编译选定的原生用例，结束后清理。不启动游戏，也不读取玩家存档。

```powershell
python -B -m tests.regressions
python -B -m tests.regressions 30
python -B -m tests.regressions 26 27 mp save
```

| 编号或组名 | 自动检查 | 实机验证边界 |
|---|---|---|
| 20 | 商品表容量、完整数值、原版回退和释放次数 | 投资选择及长局速度另测 |
| 26 | Freight 四种加载组合的合成日志、跨速和暂停时间对齐、估价上下文和随机数游标 | 真实运费和投资结算需同档联测 |
| 27 | 4,096 种四节点图与独立最短距离对照，断链时禁止发布半条路径，补给和海战模型缓存失效 | 需原 Mod 与战时存档确认闪退 |
| 28 | 启动、九文件升级、末项锁定后回滚重试、第三方文件保护、发布包十件及校验清单 | 实际加载和转发另跑 `tests.bootstrap`、`tests.chain` |
| 30 | 以两份转储的游戏时刻驱动真实 GUI 回调，模拟原生遍历和时钟，覆盖五档速度、暂停、焦点及多层提示框，检查稳定帧命中、同数量替换、游戏计数变化、数据包装清理、重入、换档和访问邮戳 | 仍需实际悬停限时修正跨过到期日 |
| mp | 基础设施乱序完成、`4:Counters`、重同步、读档和异常退出后的状态 | 双端零失步需实机验证 |
| save | 分段释放、回读与连续字节流对照，存档头及全 DLC 海战提示令牌校验 | 另做存档双向加载 |
| memory | 低内存图形预算、任务池分配与回收 | 峰值、缺页和画面需在游戏中测量 |

失败时按输出的组名重跑，记录图编号、随机种子与步骤或界面状态。新增问题时先保留最小失败输入，再用独立参考结果或不变量检查相邻边界和操作顺序。将用例放入现有 `*_test.cpp` 或 `tests/test_*.py`，新原生目标同时接入 `build.ps1` 的编译和执行步骤，并在 `GROUPS` 登记。正式版与诊断版 CI 运行原生测试，Python 作业自动发现脚本测试。

### 已有第三方 version.dll 时使用插件入口

源码构建还会生成独立的 `dist-plugin/`。仅当你已有可信的插件宿主，能在 `victoria3.exe` 启动早期加载 `binaries\plugins\V3PerformanceLoader.dll` 并保持加载至进程退出时，才选用此入口。仅凭存在 `version.dll` 无法判断宿主能力。项目不安装或配置宿主，标准发布包仍使用 `dist/`。

自动更新仅接收白名单内的三份设置菜单资源。替换不同内容前，更新器把原件保存为 `V3Performance\<原文件名>.<原件 SHA256>.bak`。备份同名但内容不符时停止更新，保留双方。运行 `updater_test` 验证备份冲突、锁定后回滚和原包重试。旧版更新器不会补齐这三份资源。

开发分支的 `dist` 和 `dist-plugin` 各有 20 个文件。标准入口为 `version.dll`，可选入口为 `plugins\V3PerformanceLoader.dll`。`V3Performance\` 内的 19 个文件相同，包含 `Play.exe`、三个 Steam 脚本、`V3TaskQueue.dll`、`V3ModFramework.dll`、五组内置插件 DLL 与 `plugin.json`，以及 `content_packs\v3mf.settings\` 下的三个菜单资源。构建不再生成 `V3Performance.dll`、`V3Memory.dll` 或 `V3Scheduler.dll`。升级时仅将归属已确认的旧模块移入备份。

两种入口都先加载共享运行时 `V3TaskQueue.dll` 完成校验，再通过 `V3ModFramework.dll` 按配置加载已启用的插件。按[内置与第三方插件设置](TROUBLESHOOTING.md#内置与第三方插件设置)逐项核对启停，常规启动默认关闭诊断。`V3PERF_MOD_FRAMEWORK=0` 和 `[general] enabled=0` 只停用第三方原生插件。运行 `python -B -m unittest tests.test_release_archive tests.test_framework_upgrade` 和 `./tests/test_deploy.ps1` 检查打包、旧版迁移与回滚。离线结果不覆盖游戏内验证。

用 `V3Performance\Play.exe --licenses` 查看内嵌的项目、MinHook 和 V3ModFramework 许可。增量构建会清理两个输出目录中的旧版 `MinHook-LICENSE.txt`（`Play.exe` 在必需文件齐备后也会自动离线清理安装目录中的该退役文件）。卸载旧版时，若旧构建与安装目录中都有该文件，脚本会在移动任何文件前一并校验它。若只有安装目录中有该文件，脚本会保留它。

按上方步骤完成离线检查，跳过默认部署命令。保留同一次构建的两个输出目录，在游戏关闭时执行插件部署。

```powershell
./deploy.ps1 -GameDir $gameDir -Plugin
```

仍使用 `V3Performance\Play.exe` 启动。按[排错指南](TROUBLESHOOTING.md)核对本次运行记录。标准版（含内置链式转发）和普通插件版只选一种。切换入口前，关闭游戏，用匹配的旧构建执行 `./deploy.ps1 -GameDir $gameDir -Plugin -Uninstall`。脚本逐一校验后只移走项目文件，保留第三方 `version.dll`、其他插件及日志。若仅剩日志，请将其备份到别处并移走空的 `V3Performance` 目录再部署。

---

### 内置链式转发与离线测试

标准 `dist/version.dll` 已内置链式转发（无需单独打包第二个 ZIP）。部署到已有可信第三方 `version.dll` 的目录时，直接将第三方文件改名为 `version_orig.dll`（或在 `V3Performance\chain_dll.txt` 中写入单行 `.dll` 文件名）后照常安装，或直接通过 `deploy.ps1` 指定 `-ChainName`：

```powershell
# 自动将现有第三方 version.dll 原子重命名并在卸载时还原
./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll
./deploy.ps1 -GameDir $gameDir -Uninstall

# 自定义目标名（同时写入 V3Performance\chain_dll.txt）
./deploy.ps1 -GameDir $gameDir -ChainName custom_third.dll
./deploy.ps1 -GameDir $gameDir -Uninstall
```

- `./build.ps1` 会在测试区编译 `.local/chain-test/{host.exe, partner.dll, partner2.dll, partner_no_exports.dll}`。随后运行 `python -B -m unittest tests.bootstrap tests.chain` 直接以真实的 `dist/version.dll` 验证默认转发、自定义 `chain_dll.txt`（BOM/注释/空行/非法拒绝）、零导出组件、缺失/加载失败、非 `victoria3.exe` 拒绝及跨版本转发行为。
- `./tests/test_deploy.ps1` 在临时夹具中覆盖默认和自定义 `-ChainName`、非法名称拒绝、与 `-Plugin` 互斥、`-UpgradeFrom` 旧包校验、用户资源保留及安装、升级和卸载失败回滚。
- 实机验证时建议先用隔离副本确认两层日志（`stage=version_chain` 与 `stage=runtime`/`reason=session_active`）、原组件功能、读档/退出及停用优化时的转发行为。不要将第三方原件、个人路径、原始日志或本机产物入库。

## 三、新增一项引擎优化的标准流程

1. **只读 PE 逆向与合约取证**
   - 面向 Steam Windows x64 `1.15.3`（`victoria3.exe` `100,431,480` 字节，SHA-256 `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`，基址 `0x140000000`）。
   - 逐指令核实目标函数的完整 Win64 ABI（尤其第 5/6+ 个栈参数、XMM 参数/返回值、结构偏移与锁顺序），并确认不会与现有 27 项生产模块、`src/performance/diag/mp_gui_diag.cpp` 或 `src/performance/profiling/wall_profile.cpp` 产生 MinHook 双重挂钩冲突。
2. **注册特性位与互斥校验**
   - 在 [src/performance/scheduling/features.hpp](../src/performance/scheduling/features.hpp) 中分配独立特性位（切勿复用已退役位号 `47, 48, 51, 56, 57, 59`），并在 `v3::feature::valid(uint64_t mode)` 中显式声明依赖与互斥约束。
   - 在 [src/performance/scheduling/queue_test.cpp](../src/performance/scheduling/queue_test.cpp) 补充 `static_assert`，确保 Release 与 `-DV3_PROFILE` 两种构建下均通过编译校验。
3. **零堆分配热路径实现与离线单测**
   - 将纯逻辑/索引/状态机抽离到无 Win32 依赖的头文件，热路径禁止堆分配且所有异常/越界/重入情况均回退原函数。
   - 编写独立的 `native/<subsystem>/<feature>_test.cpp`，覆盖边界条件、回退路径、联机标志旁路与多线程并发安全，并将其接入 [build.ps1](../build.ps1) 的自动编译与运行列表。
   - 默认构建使用 `-std=c++20 -O3 -Wall -Wextra`。提交前应消除警告，脚本未启用 `-Werror`。
4. **标准化 120 天实机 A/B 与确定性核验**
   - 先按[基准测试指南](BENCHMARKING.md#单项优化实验)隔离新特性，在 `engine.csv` 核对实际模式。常规启动和公开基准命令会清理实验变量，不能直接用于单项验证。
   - 固定输入，跳过首月预热，连续测量 120 个游戏日。比较原版、当前默认组合及候选组合的耗时、CPU 周期、模拟结果哈希和错误差异。
   - 无明确净收益或引入确定性差异的实验方案一律不晋升至 `feature::player`。
5. **晋升默认配置与同步更新**
   - 确认性能提升稳定且通过模拟一致性和报错检查后，将新位加入 `feature::player`，同步更新 [scripts/v3.py](../scripts/v3.py)（`TASK_MODE`）、[src/performance/scheduling/queue_test.cpp](../src/performance/scheduling/queue_test.cpp)、[scripts/compare.py](../scripts/compare.py) / [tests/test_v3.py](../tests/test_v3.py)（保持历史 CSV 列数向后兼容），并补充 [README.md](../README.md)、[docs/RESULTS.md](RESULTS.md) 与 [docs/CHANGELOG.md](CHANGELOG.md)。

---

## 四、核心技术文档与目录约定

### 目录职责

- **根目录**保留 [中文首页](../README.md)、[英文首页](../README.en.md)、[构建脚本](../build.ps1) 和 [部署脚本](../deploy.ps1)。
- **[src/](../src/)** 按组件组织。引擎优化和 C++ 单测在 [performance/](../src/performance/)，原生 Mod 宿主、公共插件接口、示例与框架测试在 [framework/](../src/framework/README.md)。
- [bootstrap/](../src/bootstrap/) 负责游戏入口与链式转发。[launcher/](../src/launcher/) 包含启动器、更新器和 [Steam 启动脚本](../src/launcher/steam/)。跨组件使用的头文件放在 [shared/](../src/shared/)。
- [third_party/](../third_party/) 与 [框架内的 third_party/](../src/framework/third_party/) 各自保留所依赖的 MinHook 版本。[workshop/](../workshop/) 仅存放创意工坊发布材料。
- **[scripts/](../scripts/)** 存放 Python 入口和辅助模块，包括[基准测试](../scripts/benchmark.py)、[对比](../scripts/compare.py)与[人口提取](../scripts/extract_pops.py)。
- **[tests/](../tests/)** 存放 Python 单测、构建后的入口测试和 [PowerShell 部署测试](../tests/test_deploy.ps1)。
- **[docs/](./)** 存放中文指南、[更新日志](CHANGELOG.md)、[实测记录](RESULTS.md)及技术说明。[docs/en/](en/) 使用相同文件名。公开内容必须脱敏。
- **[`docs/save/`](save/README.md)**：可公开分享的开发测试存档通过 Git LFS 按需下载。
- **`.local/`（本地忽略）**：仅用于存放本地测试存档、实机压测原始日志、临时构建中间产物与本机工具链配置（已由 `.gitignore` 忽略，永不提交入库）。

### 文档索引

- [基准测试与复现](BENCHMARKING.md) · [故障排查](TROUBLESHOOTING.md)
- 中文为默认语言。可复用经验只写一次，补到相应中文文档。英文指南按需更新受影响的操作步骤，无须逐条翻译实验笔记。历史数据统一保存于 [docs/RESULTS.md](RESULTS.md)，英文页概述结论并链接到原表。

- **[docs/ARCHITECTURE.md](ARCHITECTURE.md)**：模块加载链、27 项生产特性位清单、已淘汰实验复盘、诊断系统设计与测试矩阵。
- **[docs/ENGINE_RE_NOTES.md](ENGINE_RE_NOTES.md)**：Victoria 3 `1.15.3` 已验证 RVA / 偏移 / ABI / 锁顺序、踩坑记录与基准测试方法。
- **[docs/ROADMAP_SPECS.md](ROADMAP_SPECS.md)**：后续优化与联机方案及评审状态（`W8-INV-SCORE`、联机 `M2` / `M3A` / `M3B` 与交互式 GUI 压力测试）。
- **[docs/RESULTS.md](RESULTS.md)**：统一 5 × 120 天实测基准、[百年稳定性与已知差异](RESULTS.md#百年稳定性测试与已知差异)与历史单点隔离数据。

---

发布时在 `docs/CHANGELOG.md` 增加与 `kPatchVersion` 和标签一致的版本段（例如 `## [v0.4.2] - 2026-12-26`）。发布流程从该段生成说明，英文更新摘要可按需整理。

更新[创意工坊条目](https://steamcommunity.com/sharedfiles/filedetails/?id=3865560872)时，`workshop/README_CN.md`、`workshop/README.md` 和 `workshop/NOTICE.txt` 的下载入口统一指向[最新正式版](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)。先运行 `python -B scripts/publish_workshop.py`，核对条目 ID 为 `3865560872`、两版 BBCode 各不超过 8,000 个 UTF-8 字节。若显示 `new item on --publish`，指定 `--workshop-id 3865560872` 避免重复创建。脚本不转换 Markdown 表格，数据对比用列表。更新封面需加 `--sync-preview`。

只改一种语言的正文时，也要同时提交 `workshop/listing.json` 中对应的标题。单独提交 `schinese` 正文会清空中文标题，即使 Steam 返回成功。发布后分别用 `&l=schinese` 和 `&l=english` 检查访客页的标题、排版和下载链接。

两版首页共用 `docs/RESULTS.md` 的五组实测表。在第一列按 `**年份 · 中文名称** / English name（Mod 名称，测试窗口…）` 填写场景。Mod 只写名称并链接到对应的 Steam 创意工坊条目。更新数据后运行 `python -B scripts/check_docs.py --sync` 并检查差异。文档检查支持 Python 3.11+（内建无代理字符的 `GithubSlugger` 兼容实现并附黄金锚点自检，避免 `github-slugger==0.0.3` 在 Python 3.13 下触发 `UnicodeEncodeError`，同时保持与 Python 3.12 锚点输出一致），在项目根目录运行以下命令。

```powershell
python -m pip install -r scripts/docs-requirements.txt
python -B scripts/check_docs.py
```

## 五、提交前检查与许可协议

提交前请说明改动的用途和影响，并按改动范围检查：

- **玩法与模拟**：说明优化涉及哪些计算，附上模拟一致性验证结果。
- **存档**：涉及存档读写时，保持游戏版本和 Mod 配置不变。启用补丁载入旧档并另存，停用后读取新档并继续游玩。模拟结果或存档状态哈希一致不能替代这项验证。
- **画面**：涉及渲染时，对比同一场景的远景、近景和镜头移动效果，说明可见差异。检查地图、战场和界面信息是否清晰，以及五速无操作后恢复操作或暂停时刷新是否正常。
- **代码**按 [CI 工作流](../.github/workflows/release.yml) 和[常用命令](#常用命令)运行自动发现的 Python 单测及部署测试。改动原生代码时验证诊断版和正式版，每次构建后立即运行 `python -B -m unittest tests.bootstrap`。
- **所有提交**：更新相关文档或测试，排除 `.local/`、`dist/`、构建产物、临时存档和个人路径。

有写权限的协作者可直接推送 `feat/v3mf-v2-platform`，其他贡献者可从 fork 向该分支提交 PR。开发分支推送不打包、不发布，连续推送只保留最新一次检查。工作流从上一次成功推送起计算累计差异，避免漏掉被取消的提交。找不到可用基线时执行完整检查。

- 开发分支推送和以它为目标的 PR 按改动选择检查。仅改 Markdown 时检查文档和元数据，普通 Python 改动追加单测和部署测试，单独改框架示例或测试时追加框架验证。引导、链路、共享夹具、宿主和构建配置改动执行完整检查。
- 开发分支向 `main` 提交草稿时，以推送检查为准。转为正式审查后，CI 对合并结果执行完整检查。确认同一提交已有可合并的正式 PR 时，开发分支推送会让 PR 承担验证。
- 完整检查并行运行框架与公共插件接口、正式版、诊断版及 Python 测试。`Win64 (Standard)` 汇总原生构建和框架结果，查看失败原因时先打开对应的构建日志。`main` 分支通过 PR 合并前完整检查验证，合入后不再重复编译；版本标签（`v*`）和手动构建始终执行完整检查并打包发布。

PR 始终检查文档和版本信息。只改 Markdown 时到此结束。其余改动仅涉及 Python 时加跑脚本和部署测试。修改 `tests/bootstrap.py`、`tests/chain.py`、原生源码、工作流或其他文件时，还会并行验证 Win64 标准版与诊断版（标准版矩阵跑 `tests.bootstrap` 与 `tests.chain`）。改名时同时检查新旧路径。同一 PR 推送新提交会取消旧检查。PR 不打包，只有 `v*` 版本标签可触发发布单一标准 ZIP。

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](../LICENSE)。提交贡献即表示同意您的代码按该项目许可条款发布；`third_party/minhook` 维持原有 BSD-2-Clause 许可不变。
