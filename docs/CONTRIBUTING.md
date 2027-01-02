# 贡献指南（Contributing to V3 Performance）

**简体中文** | [English](en/CONTRIBUTING.md)

[构建测试](#常用命令) · [部署](#部署与卸载) · [引擎优化](#三新增一项引擎优化的标准流程) · [文档与发布](#文档与发布) · [提交前检查](#五提交前检查与许可协议)

## 一、核心要求

1. **不改玩法规则**。保持原有的 AI 决策规则、经济计算结果和随机数序列。
2. **不破坏存档兼容性**。在相同游戏版本和 Mod 配置下，启用补丁后游戏应能读取原有存档，停用后也应能读取启用期间保存的进度。
3. **不显著降低画面质量**。允许轻微视觉差异，地图、战场和界面上的关键信息应保持清晰可辨。

### 工程技术规范

- 优化仅在运行时生效，不改写游戏原文件或玩家存档。
- 未经真实双端联机零失步（OOS）验证的模拟快路径，仅在 `[base + 0x5c9d578] == 0` 时启用，联机时自动回退原版。
- 启用 MinHook 前核对入口或调用点的机器码签名（推荐 24 字节），禁止猜测偏移。核心挂钩准备失败时整批回滚。可选 `mp_gui_diag` 挂钩逐项校验，失败时仅跳过该项。
- 新增优化默认启用前必须通过 [120 天实机对照](#三新增一项引擎优化的标准流程)。离线测试不能替代实机读档、画面、多插件加载或双端联机验证。

## 二、开发环境与构建测试

Windows x64，PowerShell 7+ 或 Windows PowerShell 5.1，MSYS2 UCRT64（`g++` 13+、C++20），Python 3.11+（CI 用 3.12）。[build.ps1](../build.ps1) 依次查找 `-Toolchain`、`V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 和默认 UCRT64 目录。

### 常用命令

在仓库根目录执行。仅改文档时见[文档检查](#文档与发布)。改代码时运行 Python 单测和部署夹具，改原生代码时追加两次构建及对应入口测试。两种构建共用输出目录，诊断版在前，正式版在后。任一步失败时先排查，禁止部署。

**已有安装时，重建前先将匹配的 `dist` 或 `dist-plugin` 另存到构建目录外，供升级或卸载核验。**

```powershell
python -m pip install psutil
python -B -m unittest
./tests/test_deploy.ps1

./build.ps1 -TaskTiming
python -B -m unittest tests.bootstrap
./build.ps1
python -B -m unittest tests.bootstrap tests.chain
```

`build.ps1` 会将本会话的 `TEMP` 和 `TMP` 指向 `.local`。重跑全量 Python 测试前请恢复原值或另开终端，避免 `test_public_room` 读取 `shadercache` 联接时报 `PermissionError`。无需删除缓存。

### 并行与增量构建

脚本从 `PATH` 查找 Ninja，缺失时用 pip 安装到 `.local/ninja/`。离线请预装 Ninja 和 Zig。并发数受逻辑处理器数和可用内存限制。重复构建显示 `ninja: no work to do.` 时仍执行原生测试。

原地升级 Zig 或需全量重建时，等构建结束后再移走 `.local/native/`。可用 `$env:CCACHE_DISABLE = '1'` 绕过编译缓存。比较产物时保持构建路径、库顺序和输出路径斜杠一致，避免链接布局或 DLL 基址变化。

### 历史问题与组合回归测试集

运行 `python -B -m tests.regressions` 或追加组名，例如 `python -B -m tests.regressions 26 27 mp save`。脚本临时编译选中用例，不启动游戏或读取玩家存档。

| 组 | 离线检查 | 另做实机验证 |
|---|---|---|
| `20`、`26` | 商品表容量、原版回退、Freight 加载组合、估价与随机数游标 | 投资选择、运费结算和长局速度 |
| `27` | 4,096 种四节点图的最短路、断链与补给缓存失效 | 原 Mod 与战时存档 |
| `28` | 启动、旧包升级、锁定回滚、第三方文件保护、[20 项发行清单与 14 个链式保留名](../tests/test_release_archive.py) | 实际启动、转发和更新 |
| `plugins` | 内置插件依赖、启停与设置菜单可见性 | 多插件加载与菜单交互 |
| `30` | 各档速度、暂停、焦点、提示框寿命、重入与换档 | 悬停限时修正跨越到期日 |
| `mp` | 基础设施乱序完成、`4:Counters`、重同步和会话重置 | 双机同步 |
| `save`、`memory` | 分段释放与回读、存档头、图形预算和任务池回收 | 双向读档、内存峰值、缺页和画面 |

保留最小失败输入、随机种子和复现步骤，用独立参考结果或不变量验证相邻边界。用例放入现有 `*_test.cpp` 或 `tests/test_*.py`，新原生目标接入 `build.ps1` 的编译与执行步骤，并在 [GROUPS](../tests/regressions.py) 登记。

### 框架与插件开发工具

改动 Hook 管理、SDK、夹具、模板或打包工具时，在 `src/framework/` 运行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror`。Windows 下管理器测试子进程也需传 `-X utf8`，避免重定向中文日志失败。

- **Hook 与接口**　[双 DLL 用例](../tests/hook_service.cpp)覆盖加载顺序、并发争用、字节区间、撤销和主线程采样。扩展 `V3MF_API` 只在末尾追加可选字段，同步[兼容性测试](../src/framework/tests/test_sdk_compat.c)，保留旧表截断和末指针不完整检查。管理器测试 DLL 的普通入口 RVA 须在导出目录外，避免误识别为转发导出。[实机 Hook 对照](BENCHMARKING.md#跨模块-hook-对照)
- **插件工具**　在含空格和中文的独立目录按[模板与调试指南](../src/framework/docs/PLUGIN_DEVELOPER_GUIDE.md#工程模板与调试)验证 C11、C++20、lite、heavy 和 gfx。检查同名冲突、缺失服务、清单不匹配及 `V3MF::SDK` 仅暴露公共头。用 `--check-plugin` 检查成品，D004 应报告单方声明 gfx 与动态运行库导入。官方插件仅允许空权限或单一 `config`。用 `debug-plugin --dll` 核对实际加载副本的 SHA-256 和最近记录，调试符号不得进发布包。

### 部署与卸载

> [!WARNING]
> 先退出游戏和启动器。`victoria3.exe` 运行期间禁止执行 `deploy.ps1` 或替换 DLL。仅需离线验证时跳过部署。

在 Steam 库右键游戏，选择「管理 → 浏览本地文件」，将 `$gameDir` 设为含 `victoria3.exe` 的 `binaries` 路径。以下是独立操作，每次只选一项。

| 操作 | 命令 |
|---|---|
| 首次安装标准版 | `./deploy.ps1 -GameDir $gameDir` |
| [链式转发](#内置链式转发与离线测试) | `./deploy.ps1 -GameDir $gameDir -ChainName version_orig.dll` |
| [普通插件版](#已有第三方-versiondll-时使用插件入口) | `./deploy.ps1 -GameDir $gameDir -Plugin` |
| 保持入口升级 | `./deploy.ps1 -GameDir $gameDir -UpgradeFrom $oldDist`，插件版追加 `-Plugin` |
| 用匹配构建卸载 | `./deploy.ps1 -GameDir $gameDir -Uninstall`，插件版追加 `-Plugin` |

`$oldDist` 指旧发行目录，不能指向游戏目录。升级时不传 `-ChainName`。[部署脚本](../deploy.ps1)逐项核验旧包 SHA-256，拒绝混装、未知同名文件或被修改的旧 DLL。旧文件备份到 `.local/removed-*`，新文件校验后才启用入口。失败时尝试回滚，中断后先核对备份和安装目录。切换入口前卸载原入口，保留用户配置、第三方插件、修改过的菜单资源与日志。

### 已有第三方 version.dll 时使用插件入口

仅当可信宿主能在 `victoria3.exe` 启动早期加载 `plugins\V3PerformanceLoader.dll` 并保持到进程退出时使用。保留同次构建的 `dist` 和 `dist-plugin`，两者仅入口不同。插件版保留第三方 `version.dll`，仍用 `V3Performance\Play.exe` 启动。按[排错指南](TROUBLESHOOTING.md#如何确认补丁已生效)检查 `bootstrap=plugin_entry`。

### 内置链式转发与离线测试

仅用于允许改名和稍后加载的可信第三方 DLL。`-ChainName` 与 `-Plugin` 互斥。自定义名称会写入 `V3Performance\chain_dll.txt`，卸载时脚本还原原件。`tests.chain` 检查默认与自定义转发、非法配置、零导出、加载失败、非游戏进程和版本不匹配。部署夹具另测升级和失败回滚。

实机使用隔离副本核对同一进程的 `stage=version_chain` 和 `stage=runtime` / `reason=session_active`，检查原组件功能、读档、退出和停用优化时的转发。

### 旧安装迁移

1. **演练**　把可信的新版 `SHA256SUMS.txt` 放在解压包根目录，和 `version.dll` 并列。运行 `python -B scripts/rehearse_upgrade.py "$gameDir" "<新版解压目录>" --previous-sums "<旧版清单路径>"`。全新安装或仅有旧独立框架时省略 `--previous-sums`。演练仅操作临时副本，遇到入口归属不明或冲突时停止。
2. **迁移**　完整仓库可用 `./deploy.ps1 -GameDir $gameDir -Migrate`，有旧标准包时追加 `-UpgradeFrom $oldDist`。不可与 `-Plugin`、`-Uninstall` 同用。[迁移工具](../scripts/v3_migrate.py)及 `v3mf_manager.py migrate` 支持 `plan`、`apply`、`status`、`resume` 和 `rollback`。
3. **核验**　旧独立或链式框架需匹配的 `install_receipt.json` 和入口 DLL。仅含已知数据的旧 `V3ModFramework` 目录可单独识别，发现 `Play.exe` 或 `V3TaskQueue.dll` 时不得视作纯数据。冲突保留双方并停止清理。仅在核验旧发行哈希和替代标准入口后备份旧插件入口，保留其他插件及 `binaries\freight\`。
4. **授权**　迁移 DLL 的原授权须匹配插件 ID、旧路径键和实际 SHA-256，且无冲突或 `.fault` / `.pending`，才按新路径续期，不增加权限。未隔离的外置 `mod` 授权可原样保留。核对 `reapproval_required` 并保留原 `trust` 备份。

回归时核对核心日志仍在数据根目录，`logs` 与 `cache` 随用户数据保留。更新器仅接收白名单菜单资源，覆盖前按原件哈希备份，备份冲突时停止。运行 `updater_test` 检查冲突、锁定回滚和原包重试。

## 三、新增一项引擎优化的标准流程

1. **核实入口**　按[引擎记录](ENGINE_RE_NOTES.md#1-目标二进制身份与安全校验门禁)确认 Steam Windows x64 1.15.3 的文件身份，逐指令核实 Win64 ABI、栈和 XMM 参数、返回值、结构偏移与锁顺序。排除与生产模块、`mp_gui_diag` 和 `wall_profile` 的重复挂钩。
2. **注册特性**　在 [features.hpp](../src/performance/scheduling/features.hpp) 分配独立位，保留退役位 47、48、51、56、57、59。在 `valid()` 声明依赖与互斥，在 [queue_test.cpp](../src/performance/scheduling/queue_test.cpp) 补 `static_assert`，验证正式版与诊断版。
3. **实现与测试**　纯逻辑放在不依赖 Win32 的头文件。热路径禁止堆分配，异常、越界和重入时回退原函数。在 `src/performance/<subsystem>/<feature>_test.cpp` 覆盖边界、回退、联机旁路和并发安全。消除 `-Wall -Wextra` 警告。
4. **实机对照**　按[单项优化实验](BENCHMARKING.md#单项优化实验)隔离特性，在 `engine.csv` 核对实际模式。常规启动和公开基准命令会清理实验变量。固定输入，跳过首月预热，连续测量 120 个游戏日，对比原版、当前默认和候选组合的耗时、CPU 周期、模拟哈希与错误差异。
5. **合入默认配置**　仅当净收益稳定且 [compare.py](../scripts/compare.py) 输出 `same_simulation=true`、`added_errors` 和 `removed_errors` 均为 `{}` 时，才加入 `feature::player`。同步 [TASK_MODE](../scripts/v3.py)、编译断言、对比工具和 [Python 测试](../tests/test_v3.py)，保留历史 CSV 兼容性，更新首页、实测记录和更新日志。

## 四、核心技术文档与目录约定

### 目录职责

- **[src/](../src/)** 按组件组织。引擎优化和 C++ 单测在 [performance/](../src/performance/)，原生 Mod 宿主、公共插件接口、示例与框架测试在 [framework/](../src/framework/README.md)。
- [bootstrap/](../src/bootstrap/) 负责游戏入口与链式转发。[launcher/](../src/launcher/) 包含启动器、更新器和 [Steam 启动脚本](../src/launcher/steam/)。跨组件使用的头文件放在 [shared/](../src/shared/)。
- [third_party/](../third_party/) 与 [框架内的 third_party/](../src/framework/third_party/) 各自保留所依赖的 MinHook 版本。[workshop/](../workshop/) 仅存放创意工坊发布材料。
- **[scripts/](../scripts/)** 存放 Python 入口和辅助模块，包括[基准测试](../scripts/benchmark.py)、[对比](../scripts/compare.py)与[人口提取](../scripts/extract_pops.py)。
- **[tests/](../tests/)** 存放 Python 单测、构建后的入口测试和 [PowerShell 部署测试](../tests/test_deploy.ps1)。

### 文档与发布

可复用的结论、条件和验证方法只写入对应中文条目，英文同步受影响的操作。参考[架构](ARCHITECTURE.md)、[后续计划](ROADMAP_SPECS.md)和[故障排查](TROUBLESHOOTING.md)。

两版首页共用 [RESULTS.md](RESULTS.md#五组-120-天实测) 的五组数据。场景首列按 `**年份 · 中文名称** / English name（Mod 名称，测试窗口…）` 填写，Mod 名链接到工坊。改数据后运行 `python -B scripts/check_docs.py --sync` 并检查差异。日常检查使用以下命令。

```powershell
python -m pip install -r scripts/docs-requirements.txt
python -B scripts/check_docs.py
```

发布时在 [CHANGELOG.md](CHANGELOG.md) 添加与 `kPatchVersion` 和标签一致的版本段，发布脚本据此生成说明。

更新[工坊](https://steamcommunity.com/sharedfiles/filedetails/?id=3865560872)时，两份简介和 `NOTICE.txt` 统一链接[最新正式版](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)。用列表替代表格。先运行 `python -B scripts/publish_workshop.py --workshop-id 3865560872` 预演，核对 ID、双语标题及每种语言 BBCode 不超过 8,000 个 UTF-8 字节。即使只改一种语言，也要随正文提交 `listing.json` 里的对应标题，避免标题被清空。更新封面需 `--sync-preview`。发布后分别核对 `&l=schinese` 和 `&l=english` 访客页。

## 五、提交前检查与许可协议

说明改动影响和验证范围。涉及模拟时附对照结果，涉及存档时用相同游戏版本和 Mod 启用补丁读旧档并另存，停用后读新档继续游玩。哈希一致不能代替双向读档。涉及渲染时对比同场景远近景和镜头移动，检查五速空闲后操作、暂停时的刷新及信息可读性。

**提交边界**　公开存档仅通过 Git LFS 放入 [docs/save/](save/README.md)。私人存档、原始日志、构建产物和本机配置留在本地。源码、测试、注释、日志模板和文档均不得含个人用户名、机器路径或原始 SteamID，示例使用 `<Victoria 3>`、`%TEMP%` 等占位符。

**CI**　以[工作流](../.github/workflows/release.yml)和[检查选择脚本](../scripts/ci_scope.py)为准。

- 目标为 `main` 的正式 PR 对合并结果做完整检查，包括文档与元数据、Python、部署、框架与 SDK、正式版和诊断版。仅改 Markdown 也适用。PR 不打包。
- 仅同仓库 `feat/v3mf-v2-platform` 到 `main` 的草稿 PR 暂缓检查，转为正式审查后执行。普通分支推送和合入后的 `main` 推送均不触发此工作流。
- 推送 `v*` 标签或手动运行会完整检查并打包。仅当工作流引用为 `refs/tags/v*` 时执行发布，产物为标准 ZIP 和校验清单。

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](../LICENSE)。提交贡献即表示同意您的代码按该项目许可条款发布；`third_party/minhook` 维持原有 BSD-2-Clause 许可不变。
