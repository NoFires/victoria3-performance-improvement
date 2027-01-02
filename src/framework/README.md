# V3ModFramework 原生 Mod 框架

自 v0.5.5 起，V3Performance 标准包同时提供性能优化和原生 Mod 框架，适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。玩家按[标准版安装指南](https://github.com/NoFires/victoria3-performance-improvement#安装与使用)安装一次即可，无需另装框架或配置 `chain_dll.txt`。使用原生插件时需要先在管理器中逐个授权。

## 安装方式

| 使用场景 | 加载方式 |
| --- | --- |
| V3Performance 标准包 | 通过 `binaries\V3Performance\Play.exe` 或已配置的 Steam 启动项启动。引导程序加载同目录的 `V3ModFramework.dll`，在放行主线程前初始化符合条件的早期插件。 |
| 独立框架 | 未安装 V3Performance 时，可用独立管理器安装框架自己的 `binaries\version.dll`。该模式只提供框架功能。 |
| v0.5.4 旧版链式安装 | 通过 `binaries\V3Performance\chain_dll.txt` 加载 `binaries\v3mod_framework.dll`。保留此方式供已有安装使用。 |

从 v0.5.4 自动升级后，请确认 `binaries\V3Performance\V3ModFramework.dll` 存在。旧更新器只更新原有文件，缺少框架时请手动安装完整标准包。已有第三方 `version.dll` 时，请先按安装指南处理，避免覆盖。

## 安装插件

**升级后，已有 DLL 也需要重新审核。** 内置框架默认扫描 `binaries\V3Performance\plugins\` 中的兼容插件，也兼容旧目录 `binaries\V3ModFramework\plugins\`。全局插件不随播放集切换。

**框架配置目录**　标准包新装使用 `binaries\V3Performance\`。若已有 `binaries\V3ModFramework\` 目录，继续从旧目录读取配置。独立版和旧链式版默认使用旧目录。显式设置 `V3MF_FRAMEWORK_DIR` 时优先使用该路径。下文的 `framework.ini`、`v3mf.log`、`trust\` 和用户配置的全局内容包均在框架配置目录下。

若希望插件随播放集启停，请将插件放进对应 Mod 的 `native\` 子目录。内置版默认关闭此项。要开启扫描，请在 `framework.ini` 中设置下列选项，重启游戏后生效。

```ini
[discovery]
scan_enabled_mods=1
```

此选项适用于播放集中所有已启用的 Mod。独立版和旧链式版默认开启扫描，可将值改为 `0` 关闭。框架日志位于 `v3mf.log`。内置版设置 `V3PERF_MOD_FRAMEWORK=0` 仅停用第三方插件。五个内置插件分别按 ID 开关，不触发模组设置菜单。

性能包先构建五个插件 DLL，再用 `v3mf_build.py --host --bundled-plugins <dist/V3Performance/plugins>` 生成各自的 `plugin.json` 和配套宿主。宿主校验固定目录、ID、DLL 与清单文件的 SHA-256。即使只改了清单换行，也需重新构建配套宿主。独立构建省略此参数，不会按名称信任同名插件。

### 授权与解除隔离

图形库权限 `gfx` 需要 DLL 和 `plugin.json` 共同声明，并由玩家显式授予。`all`、`*`、`content` 和 `gui` 都不包含这项权限。授权绑定文件路径，迁移目录后应重新核对插件来源和摘要，不能直接复制旧授权。

1. 退出游戏，使用与宿主配套的 [管理器](tools/v3mf_manager.py) 打开“插件与播放集”。选择实际生效的副本，点击“权限与信任…”。核对来源、路径、版本、游戏构建和完整 SHA-256。请通过可信发布渠道独立确认文件。随包 `dll_sha256` 只能检查文件与清单是否一致。
2. 只勾选需要的权限，点击“授权所选权限”。未勾选任何权限仍允许该 DLL 执行原生代码。权限仅约束 V3MF 接口，无法阻止 DLL 直接访问进程、文件或网络。来源不明时保留“待授权”。插件开关、启用播放集和打开服务都不会授予权限。
3. 重启游戏。授权绑定到所选 DLL 的来源、路径、ID、SHA-256、申请权限集合与游戏 PE 构建。更新 DLL、改名、切换副本、变更权限或升级游戏后请重新核对。无法读取游戏构建时拒绝授权。标准包、独立版、链式版和 V3NL 插件均执行检查。
4. 发生异常时先用 `doctor` 查找 `D014` 中依赖链末端的故障插件。`startup` 表示加载尚未结束，也可能是进程被强制关闭。确认游戏已退出并查明原因后，选择“解除隔离”再重试。撤销授权不会清除隔离，解除隔离也不会补发授权。撤销对已运行的 DLL 在重启后生效。

在框架源码目录可用下列命令完成相同操作。以只读示例 `example.lifecycle` 为例，`none` 表示允许加载且不给受控接口权限。其他插件可指定申请范围内的名称，例如 `--allow "gui,content"`。后三条命令按需单独使用。自定义用户目录时每条命令都要传入同一 `--user-dir`。

```powershell
python -B -X utf8 tools/v3mf_manager.py list-plugins --game-dir "<游戏根目录>"
python -B -X utf8 tools/v3mf_manager.py trust-plugin example.lifecycle --game-dir "<游戏根目录>" --sha256 "<核对过的完整摘要>" --allow none
python -B -X utf8 tools/v3mf_manager.py revoke-plugin example.lifecycle --game-dir "<游戏根目录>" --sha256 "<核对过的完整摘要>"
python -B -X utf8 tools/v3mf_manager.py clear-quarantine example.lifecycle --game-dir "<游戏根目录>" --sha256 "<核对过的完整摘要>"
```

授权和隔离记录位于框架配置目录下的 `trust\`。它们是本机玩家状态，请勿随 Mod 分发或从他人处导入。无法写入启动保护记录时，宿主跳过该 DLL。旧版 `.crash_guard` 仍按 ID 跳过一次。

## 检查插件加载结果

用 Python 启动 [管理器](tools/v3mf_manager.py)，打开“插件与播放集”。双击插件查看路径、前置依赖和原因。已安装标准包时，自动安装会沿用内置框架。启用、禁用和播放集开关写入 `framework.ini`，下次启动生效。打开播放集扫描前，请确认已启用 Mod 的来源都可信。

在框架源码目录执行下列命令。安装目录参数指向包含 `binaries` 的游戏根目录。如游戏指定了 `-userdir`，查询时用 `--user-dir` 指向相同位置。若同时保留多种宿主，`list-plugins` 和授权相关命令可用 `--mode bundled`、`--mode standalone` 或 `--mode chain` 指定实际启动方式。

```powershell
python -B -X utf8 tools/v3mf_manager.py
python -B -X utf8 tools/v3mf_manager.py list-plugins --game-dir "<游戏根目录>" --user-dir "<游戏用户目录>"
python -B -X utf8 tools/v3mf_manager.py doctor --game-dir "<游戏根目录>" --user-dir "<游戏用户目录>" --format json --report doctor.json
```

- **发现与覆盖**　全局目录优先级从高到低为 `V3Performance\plugins\`、`V3MF_FRAMEWORK_DIR\plugins\` 和 `V3ModFramework\plugins\`。自定义目录仅在指定环境变量时存在。全局插件优先于播放集。同一 ID 在播放集内采用 `content_load.json` 中靠后的已启用副本。管理器的 `shadowed` 和 `overridden` 列出被覆盖文件。`plugins` 包含被拒绝的文件，`rejected` 单列这些记录，统计总数时不要重复相加。校验失败的副本不参与覆盖。
- **下次预计**　`configured_enabled` 表示候选插件的配置开关。`enabled` 还考虑框架开关、授权、隔离和版本检查。`trust`、`requested_capabilities`、`granted_capabilities` 和 `quarantine` 分别显示授权状态、申请权限、实授权限和隔离原因。`load_order` 进一步排除缺失依赖和循环依赖。`[plugins] disabled` 列表和单独的 `插件ID=0` 都可禁用插件。启用时两处限制都会清除。管理器只读取 DLL，不执行入口，也不清除 `.crash_guard`。`READY` 表示具备尝试加载的条件。
- **离线诊断**　`doctor` 输出 `D001` 到 `D014`。先查 `D004` 的入口、清单和哈希，以及 `D013` 的授权和 `D014` 的隔离，再查 `D006` 的前置依赖。`runtime_status=disk_only` 表示本次扫描只检查磁盘。`source` 使用诊断名称，如 `primary_plugins`。`host_source` 使用宿主记录中的名称，如 `primary`。两者标识同一来源。报告会遮盖用户主目录，分享前仍需检查自定义路径。
- **最近记录**　宿主初始化完成或捕获运行期插件异常后，在配置目录更新 `plugins.last.tsv`。管理器按来源、ID、路径摘要和 DLL 的 SHA-256 匹配 `last_state`、`last_reason` 和 `last_blocked_by`。`FAILED` 表示映射或入口失败，`FAULTED` 表示发生异常，`SKIPPED` 表示跳过。沿直接前置逐级查找首个失败项。没有匹配记录时显示“无记录”。进程突然退出时可能仍显示旧快照，请结合隔离原因、`plugins` 命令和 `v3mf.log` 判断。

## 构建与开发

### 可选的通用面板

需要在游戏上方显示工具窗口时，可使用 [通用面板服务](docs/PLUGIN_DEVELOPER_GUIDE.md#通用面板服务)和[交互示例](examples/13_panel_c/panel_demo.c)。[v3mf-overlay](plugins/v3mf-overlay/panels.c) 单独授权 `gfx`，显示窗口的插件申请 `gui`。窗口支持拖动、右下角缩放、滚轮、折叠、勾选和按钮。按 **Ctrl+F8** 切换显隐，也能重新打开点 × 关闭的窗口。

这是本分支的可选组件，标准包仍只内置原有五个插件。已经发布的 v0.6.0 宿主缺少面板调用者身份接口。请用同一源码版本构建宿主和插件，在隔离测试安装中验证，保留正式安装。

### 官方游戏对象检查器

[v3mf-inspector](plugins/v3mf-inspector/inspector.c) 是单独安装的只读开发工具，适用于 Steam Win64 `release/1.15.3` 单机。使用[通用面板](#可选的通用面板)要求的同版宿主，在 `framework.ini` 的 `[data]` 节设置 `enabled=1`。给 `v3mf-overlay` 授予 `gfx`，给检查器授予 `gui` 和 `data`。无需开启脚本、内容包或原版 GUI 挂载。详见[构建和验收](docs/PLUGIN_DEVELOPER_GUIDE.md#官方游戏对象检查器)。

进入单机存档后，窗口显示玩家国家、完整 ID、所属州数、GDP 和人口。可从“浏览所属州”查看所属国与基础设施，或从“浏览全部对象类型”分页查看国家、州、建筑、市场、人物、利益集团和人口群体。滚轮可查看下方操作。勾选“每秒跟踪变化”后，窗口保留最近一次变化的首个字段。点击“复制快照”会重新核验对象，将定位命令和字段写入 Windows 剪贴板。按 **Ctrl+F8** 切换窗口，隐藏后停止取数并清空选择。

### 游戏脚本错误分析中心

[v3mf-script-errors](plugins/v3mf-script-errors/) 在游戏内浏览已写入 `logs/error.log` 和现存轮转文件的错误。可按类型、文件或候选 Mod 查看，进入详情核对脚本行号和引擎来源。按 **Ctrl+F8** 切换窗口，滚轮查看下方操作。隐藏期间仍会采集。修改 Mod 前点“全部标记已读”，再勾选“只显示新增错误”，相同问题再次出现时会显示新增次数。

详情中的“预览源码”读取当前磁盘文件，标出目标行和前后三行。打开“覆盖关系”可切换同一路径的副本，核对其他 Mod 与优先候选在目标行的差异。候选顺序按播放集推断。中文排查建议供人工核对。错误分析插件 1.3.0 可与检查器 1.1.0 配合，跳转到对象或玩家概览，再返回当前错误。

从概览或错误详情进入“搜索事件和脚本符号”。可复制一个名称后点击搜索，或在宿主控制台输入 `v3errors find 1848.1`。选择匹配的原版或 Mod 副本，核对预览，点击“用 VS Code 定位”并确认程序和文件。自定义安装可用 `V3MF_VSCODE_EXE` 指向本机 `Code.exe`。

跨启动排查时，等日志读取完成，在“跨启动对比”确认保存本地基线。下次启动后重新进入该页，查看新增、复现和本次未见的问题。基线只统计本次开始读取活动日志之后的记录。历史轮转分段仍可在概览查看。

使用带[通用面板](#可选的通用面板)的同版宿主。单独安装两个插件，为 `v3mf-overlay` 授予 `gfx`，为错误分析插件 `v3mf-script-errors` 授予 `gui`、`config`。无需开启脚本或游戏数据服务。旧版 v0.6.0 缺少面板依赖的接口。两个工具窗口可以同时启用，重叠时拖动标题栏分开。

“导出全部”会将当前已收录的错误写入框架配置目录下的 `reports/`。报告使用文件和 Mod 编号，实际名称仅在本机面板查看。配套标准包启用 `log_filter` 时，概览和报告另列本进程过滤前的错误总次数与抑制次数。匹配到的条目在详情中也有单独计数。旧宿主、过滤器停用和离线分析只统计日志。详见[安装、计数口径和验收](docs/PLUGIN_DEVELOPER_GUIDE.md#游戏脚本错误分析中心)。

退出游戏后，可在管理器的“脚本错误”页选择日志目录或单个文件，筛选分类并查看本机详情。也可以在 `src/framework/` 运行下列命令生成脱敏报告。使用独立管理器时，请将 [v3mf_error_log.py](tools/v3mf_error_log.py) 和 [v3mf_manager.py](tools/v3mf_manager.py) 放在一起。

```powershell
python -B -X utf8 tools/v3mf_manager.py script-errors --user-dir "<游戏用户目录>" --format markdown --report "<新报告>.md"
```

其他插件可通过只读服务 [v3mf.errors.v1](sdk/v3mf_errors.h) 获取统计、分页读取条目和订阅变更。参见[订阅示例](examples/14_errors_c/error_stats.c)和[接口约定](docs/PLUGIN_DEVELOPER_GUIDE.md#错误摘要服务)。

### 插件 API 与启动顺序

宿主提供 API v2，保留 v1 到 `unsubscribe_hook` 为止的全部字段和偏移。原有 v1 插件仍可加载。新插件可用 `V3MF_HAS` 逐项检查表尾的 EXE 文件摘要、文件大小和早期初始化状态。最低版本按插件实际使用的接口填写。

标准包的内置宿主报告 `V3MF_MODE_BUNDLED_HOST`。默认插件在主线程加载。声明 `V3MF_FLAG_EARLY_INIT` 的插件只有在必需前置就绪时才会提前运行。早期插件可订阅 `v3mf.main_ready` 注册界面和配置。所有插件初始化结束后，宿主在主线程发送一次 `plugins_loaded`。读档和保存另见[游戏生命周期事件](#启用游戏生命周期事件)。接口和验证方法见[开发者指南](docs/PLUGIN_DEVELOPER_GUIDE.md#api-版本与启动阶段)。

### 构建完整补丁

在仓库根目录执行 `./build.ps1`。脚本统一构建性能模块和框架，标准包位于仓库根目录的 `dist/`。环境要求和测试步骤见[贡献指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/CONTRIBUTING.md)。

### 单独开发框架或插件

#### 从仓库使用公共插件接口

开发者直接克隆仓库。头文件、构建工具、模板和示例随源码维护，不单独发布开发包。以下命令只检出框架目录，适合单独开发插件。下面使用 #33 的开发分支，后续开发请把分支名换成与目标运行包匹配的版本标签。

```powershell
git clone --branch feat/v3mf-v2-platform --depth 1 --filter=blob:none --sparse https://github.com/NoFires/victoria3-performance-improvement.git
Set-Location victoria3-performance-improvement
git sparse-checkout set src/framework
Set-Location src/framework
$env:V3MF_SDK = (Get-Location).Path
```

以下命令均从 `src/framework/` 执行。已有工程可直接引用 `include/` 和 `sdk/`，CMake 工程继续使用 `V3MF::SDK`。开发者在自己的目录维护插件，只分发插件 DLL、`plugin.json` 和所需资源。

开发插件需要 Windows x64 和 Python 3.11+。首次可用 `--bootstrap-zig` 安装便携编译器。从[创建 C++ 插件](#创建-c-插件)开始，或查看[线路预览示例](examples/11_dispatch_cpp/README.md)。离线开发无需启动游戏。

以下命令验证完整框架。`python -B -X utf8 tools/make_release.py` 仅生成独立框架运行包和校验单。性能项目的玩家包仍由仓库根目录构建。

```powershell
# 构建宿主与示例并运行测试，保留示例清单中的原有哈希
python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror
```

单独构建生成的 `dist/version.dll` 和 `dist/v3mod_framework.dll` 供独立版与旧版链式安装使用。不要用它们覆盖标准包。仅构建宿主时，将 `--all` 换成 `--host`。

发现测试会在隔离目录临时编译插件，并分别模拟入口报错、异常、DLL 映射失败和旧版 V3NL 入口失败。检查下游 DLL 未映射，独立插件成功启动，再用管理器对照实际状态。使用 Zig 时，测试插件和宿主都要指定 `-target x86_64-windows-gnu`，以复用编译缓存。回滚测试应同时显示子进程 `11/11` 和主进程 `56/56` 通过。

### 创建 C++ 插件

以下命令创建 C++20 玩家国家读取插件。管理器的“新建 Mod 脚手架”也能选择语言和模板。ID 中的点和短横线在目录名中变成下划线。目录已存在时工具会停止，保留原文件。

```powershell
$env:V3MF_SDK = (Get-Location).Path
python -B -X utf8 tools/v3mf_manager.py new-mod my_first_mod --out .local/mods --lang cpp --template objects --with-paradox-mod
python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin .local/mods/my_first_mod --werror
python -B -X utf8 tools/v3mf_build.py --check-project .local/mods/my_first_mod
python -B -X utf8 tools/v3mf_build.py --test-plugin .local/mods/my_first_mod --werror
```

编译将 DLL 的 SHA-256 写入 `native/plugin.json`。`--check-plugin`（兼容 `--check-project`）静态核对成品与清单，输出 JSON。`--test-plugin` 在独立进程运行自己的测试与插件源码，只对可信工程使用。离线环境出现 `missing service=data/objects` 后显示 `PASS` 表示验证了服务缺失时的行为。要在单机战局读取玩家国家，还需开启 `[data] enabled=1` 并授权 `data`。

[七种模板与断点调试](docs/PLUGIN_DEVELOPER_GUIDE.md#工程模板与调试) · [公共插件接口头文件](sdk/v3mf_sdk.h) · [离线测试](sdk/v3mf_testkit.h)

编译结果位于 `.local/mods/my_first_mod/native/`。要单独测试这个插件，把其中的 `my_first_mod.dll` 和 `plugin.json` 一起复制到 `binaries\V3Performance\plugins\my_first_mod\`，在管理器中[核对并授权](#授权与解除隔离)后重启游戏。打开 `v3mf.log`，查找包含插件 ID 的 `loaded plugin` 记录。

如果要随 Mod 分发，请按[安装插件](#安装插件)一节启用扫描。测试播放集开关前先移走全局副本，同一 ID 的全局插件优先。API 与测试示例见[插件开发者指南](docs/PLUGIN_DEVELOPER_GUIDE.md)。如需读取 V3P 已开放的统计，可参考[只读订阅示例](examples/03_hook_stats_c/hook_stats.c)，通过名称查找计数器，避免重复接管游戏入口。

### 启用模组设置

Steam Win64 `release/1.15.3` 的内置和独立宿主均支持。启动时识别到第三方原生插件，主菜单和战局内 Esc 菜单的右上角会自动显示“模组设置”，无需手动创建 INI。即使全部停用、待授权或加载失败，仍可查看原因和阻塞加载的前置插件。显示菜单不会授权或执行被禁用的 DLL。

仅安装框架、内置性能插件或普通工坊 Mod 时不显示菜单。移除最后一个第三方原生插件后，下次启动自动隐藏，旧配置和缓存不会重新开启入口。普通 Mod 中按发现规则登记的原生组件仍算原生插件。

**资源位置**　标准包的菜单资源固定在 `binaries\V3Performance\content_packs\v3mf.settings\`，即使配置仍保存在旧目录。独立版和旧链式版使用框架配置目录下的 `content_packs\v3mf.settings\`。手动安装时复制整个[菜单资源目录](content_packs/v3mf.settings/)。指定 `V3MF_FRAMEWORK_DIR` 后，各版本都从该目录读取配置和菜单资源。`v3mf.settings` 由宿主管理，勿加入 `[content] packs`。

**单独关闭菜单**　在 `framework.ini` 的 `[config]` 节设置 `menu=0`，重启后隐藏两个入口，保留插件配置 API。若旧配置显式关闭了 `[config]`、`[gui]` 或 `[content]` 中的 `enabled`，菜单也不会显示。需要恢复自动行为时删除相关的关闭项，保留其余配置。

1. 可选安装[配置示例](examples/09_settings_c/)。在框架目录执行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/09_settings_c --werror` 或使用配套示例包。将 `settings_demo.dll` 和它自己的 `content_packs` 一起放在框架配置目录下的 `plugins\settings_demo\`，按[授权说明](#授权与解除隔离)核对插件及权限。该插件只演示界面和设置，不修改战局。
2. 重启后打开“模组设置”。左侧每页四个原生插件，选择后可查看版本、作者、依赖、加载状态和选项。右侧每页四项。用加减键按步长调整，点击开关或枚举值可切换或展开选择。示例的“扩展页面”预览当前生效值。

**保存规则**　“应用更改”一次保存各页待改项。“恢复此插件默认值”只重置所选插件的选项草稿。“关闭并取消”丢弃尚未应用的改动。“下次启动”与外部管理器共用 `[plugins]`。启停、重启标记项都要重启游戏，已禁用的 DLL 仍可在列表中重新启用，等它成功加载后才能编辑选项。菜单面向框架发现的原生 DLL。播放集和普通 Mod 仍由原启动器管理。

**排查问题**　首次保存可创建缺失的 `framework.ini`。如果管理器或编辑器已创建或更改配置，菜单拒绝覆盖，请重启后再操作。菜单缺失时检查 `v3mf.log` 中 `menu=1`、`pack=v3mf.settings mounted=1` 和相应界面的 `overlay=1`。其他 Mod 提供完整替换界面时可能看不到入口。内容包可能改变校验和，建议单机使用。详见[开发指南](docs/PLUGIN_DEVELOPER_GUIDE.md#插件配置与自定义页面)。

### 启用主菜单原生插件

Steam Win64 `release/1.15.3` 的内置和独立宿主均可使用。模组设置自动开启时，GUI 服务和内容包一同启用。关闭设置菜单后仍需原生 GUI 时，可在 `framework.ini` 合并以下设置，不需要 `[script]`、`[lifecycle]` 或调试模式。

```ini
[gui]
enabled=1

[content]
enabled=1
```

1. 在框架目录执行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/07_gui_c --werror`。已取得示例压缩包时可跳过编译。
2. 把 [示例](examples/07_gui_c/)的 `gui_demo.dll` 和同级 `content_packs` 目录一起放进框架配置目录下的 `plugins\demo\`。只安装一份。插件自己申请内容包，无需设置全局 `packs`。
3. 重启进入主菜单。点击右上角“发送测试信号”或使用主菜单上的 Home 快捷键。面板应显示“原生插件已响应”，再次激活即可重置。示例仅改变插件内存中的状态，提供简体中文和英语。检查 `v3mf.log` 中的 `menu mounted=1`、`click=1 reply=1`、`click=2 reply=0`。
4. 将 `[gui] enabled` 设为 `0` 并重启即可停用。若还需要其他原生 GUI 插件，仅在管理器中禁用 `example.gui`。已生成的菜单缓存在框架目录的 `generated` 下，禁用后不会因缓存存在而自动挂载。不要将缓存随 Mod 发布。

若日志显示挂载成功却看不到面板，检查游戏的 `error.log` 和其他 Mod 是否也提供 `gui/frontend/frontend_main.gui`。内容包可能影响游戏校验和，建议单机使用。详见[原生 GUI 接口与本地化](docs/PLUGIN_DEVELOPER_GUIDE.md#原生-gui-接口与本地化)。

### 启用游戏数据绑定和战局面板

适用 Steam Win64 `release/1.15.3` 单机。仅取数时，在 `framework.ini` 增加 `[data]` 节并设 `enabled=1`，由插件清单声明 `data`。示例还需要 GUI 与内容包。模组设置启用时会自动开启这两项，玩家数据服务仍需单独开启。已有同名节时合并配置。

```ini
[data]
enabled=1
[gui]
enabled=1
[content]
enabled=1
```

1. 在框架目录运行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/08_panels_c --werror`，或使用配套示例包。将[示例目录](examples/08_panels_c/)中的 `panels_demo.dll` 和 `content_packs` 一起放入框架配置目录下的 `plugins\panels\`，只保留一份。无需设置 `packs`。
2. 重启，加载有玩家国家和市场的单机存档。打开市场，在原版页签上方查看本国州名和基建，点“下一州”切换。点“查看该州”进入对应州，检查本国州数和市场商品种类，再点“本国市场”返回。查看外国市场或州时，卡片统计仍指向玩家。
3. 宿主日志应有 `[example.panels] market=1 state=1`。单项为 0 时检查该面板的源文件、缓存和其他内容包。挂载成功但控件缺失时，检查播放集是否替换同名文件以及游戏 `error.log`。禁用 `example.panels` 后重启即可停用示例，勿分发 `generated` 缓存。

[游戏数据接口](sdk/v3mf_data.h) · [战局面板接口](sdk/v3mf_gui.h) · [取数与刷新示例](docs/PLUGIN_DEVELOPER_GUIDE.md#游戏数据绑定和战局面板)

### 读取游戏对象和指定脚本作用域

在 Steam Win64 `release/1.15.3` 单机中，插件可以查询国家、州、建筑、市场、人物、利益集团和人口群体，也可以选定其中一个对象作为脚本的 `ROOT`。只读插件只需开启 `[data] enabled=1` 和授权 `data`。内置版和独立版均适用。

1. 在 `src/framework/` 下运行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/10_objects_c --werror`。将[示例](examples/10_objects_c/objects_demo.c)生成的 `objects_demo.dll` 放进 `binaries\V3Performance\plugins\`，在 `framework.ini` 中开启 `[data]`。无需 GUI 或内容包。
2. 在管理器中给 `example.objects` [仅授权 `data`](#授权与解除隔离)。重启并载入有领土的单机国家，在 `v3mf.log` 中找 `[example.objects]`。示例从玩家国家找到第一个州，再从州查回所属国。`trigger=-1 rc=0` 表示取数成功、跳过脚本。
3. 要测试以州为根的条件判断，再开启 `[script] enabled=1`，将授权改为 `data` 和 `script` 并重启。应看到相同的国家、州数和州名，以及 `trigger=1 rc=0`。示例只检查作用域，不执行修改战局的 Effect。完成后可移走示例 DLL，恢复原有开关和授权。

[对象接口](sdk/v3mf_objects.h) · [七类取值示例和引用有效期](docs/PLUGIN_DEVELOPER_GUIDE.md#游戏对象和显式脚本作用域)

### 启用启动事件与内容包

仅在 Steam Win64 `release/1.15.3` 上用可信内容做单机测试。开启模组设置或有可加载插件已获 `content` 权限时，默认启用内容服务。手动挂载全局包时，在 `framework.ini` 中添加或更新以下配置，重启生效。

```ini
[content]
enabled=1
packs=base_pack,patch_pack
```

把内容放在框架配置目录下的 `content_packs\<包名>\`，包内直接使用游戏相对目录，例如 `patch_pack\common\scripted_triggers\demo.txt`。按 `packs` 从左到右挂载，同一路径后挂载的文件优先。没有列出的全局目录不会自动挂载。若只用插件提供的包，可省略 `packs`。如只需观察启动顺序，可关闭 `[content]` 并启用 `[startup] enabled=1`。

**验证示例**　另开启 `[script] enabled=1`，在本目录运行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/06_content_c --werror`。将示例的 `content_demo.dll` 和同级 `content_packs` 目录一起放进框架配置目录下的 `plugins\demo\`。示例会在原生 Trigger 注册成功后申请自己的包，无需把 `example.content` 写进全局配置。

进入有玩家国家的单机存档，查看 `v3mf.log` 中的 `vfs_ready`、`pack=example.content mounted=1`、`content_ready`、`first_frame` 和 `pack trigger=1 native_calls=1 rc=0`。若只收到后两项启动事件且 `vfs=0`，请核对构建、用户目录和挂载时机。禁用 `[content]` 并重启后，包不再挂载。框架不修改播放集、原版资源或游戏写入目录。详见[启动顺序和接口](docs/PLUGIN_DEVELOPER_GUIDE.md#启动事件与内容包)。

### 启用游戏生命周期事件

需要在读档时清理缓存或记录保存耗时的插件，可以订阅框架内置的四个事件。此功能默认关闭，适用于 Steam Win64 `release/1.15.3`，独立版可单独使用。保持框架启用，在 `framework.ini` 中添加或更新以下配置，然后重启游戏。

```ini
[lifecycle]
enabled=1
```

在框架源码目录执行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/05_lifecycle_c --werror`。将生成的 `lifecycle_demo.dll` 放入标准包的 `binaries\V3Performance\plugins\` 或独立版的 `binaries\V3ModFramework\plugins\`。只放一份。

单机读档后等一次自动保存，再正常退出。检查 `v3mf.log` 中的 `load and save observers active` 和 `[example.lifecycle]`。每次状态切换应有 `load_transition_begin` 和 `load_transition`，每次保存应有 `save_begin` 和 `save_end`，同一对记录的 `id` 相同。事件异步送到主线程，结束只反映引擎调用的返回情况。关闭时将 `enabled` 改为 `0` 并重启。详见[订阅与状态含义](docs/PLUGIN_DEVELOPER_GUIDE.md#游戏生命周期事件)。

### 启用游戏脚本扩展

仅在单机使用可信插件时开启。在 `framework.ini` 中添加或更新下列配置，重启游戏生效。内置版和独立版都默认关闭。此开关与播放集扫描相互独立。

```ini
[script]
enabled=1
```

可在 `src/framework/` 下运行 `python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin examples/04_script_c --werror`。把编译出的 `script_demo.dll` 放到 `binaries\V3Performance\plugins\`。进入单机战局并选定国家，检查 `v3mf.log` 中的两条 `registered`、`scope=5`、`value=ready` 和 `trigger=1 rc=0`。示例只记录一次结果，不修改战局。测试后移走示例 DLL，将 `enabled` 改为 `0` 并重启。插件作者参阅[游戏脚本扩展](docs/PLUGIN_DEVELOPER_GUIDE.md#游戏脚本扩展)。

## 源码目录

```text
src/framework/
├── include/       # C 接口 v3mf.h 和 C++ 封装 v3mf.hpp
├── sdk/           # 服务接口、上下文检查、错误码、定位与离线测试工具
├── src/           # 框架宿主、插件发现、加载与回滚
├── tools/         # 构建、管理器和独立打包脚本
├── examples/      # C 插件与带 C++ 插件的 Paradox Mod
├── tests/         # 接口、加载顺序、回滚与游戏文件检查
├── third_party/   # 框架独立构建所需的依赖
└── docs/          # 插件开发者指南
```

框架设计参考了 [v3x](https://github.com/kleeedolinux/v3x) 和 [Victoria3NativeLoader](https://github.com/JGorbachof/Victoria3NativeLoader)。旧版设计见[交接记录](HANDOFF_FOR_NOFIRES.md)。
