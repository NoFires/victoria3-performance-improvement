# V3ModFramework 插件开发者指南

本文档面向希望使用 C 或 C++（亦可经 C ABI 接入 Rust）为《维多利亚 3》编写原生 DLL Mod 的开发者。

---

## 1. 开发环境与加载方式

- **完整补丁**　在仓库根目录执行 `./build.ps1`。标准包在放行主线程前加载 `V3ModFramework.dll`，无需再用旧版 `chain_dll.txt` 挂接框架。
- **单独开发**　克隆仓库后，在 `src/framework/` 运行 [构建与示例命令](../README.md#构建与开发)。下文中的 `include/`、`sdk/` 和 `examples/` 均相对该目录。C 接口见 [v3mf.h](../include/v3mf.h)，C++20 封装见 [v3mf.hpp](../include/v3mf.hpp)。
- **全局插件**　将编译好的插件安装到 `binaries\V3Performance\plugins\`，框架也会检查旧目录 `binaries\V3ModFramework\plugins\`。
- **配置与日志**　通过 `api->framework_dir_utf8()` 取得实际目录。标准包新装使用 `binaries\V3Performance\`，已有 `binaries\V3ModFramework\` 时沿用旧目录。独立版和旧链式版默认使用旧目录。设置 `V3MF_FRAMEWORK_DIR` 时优先使用指定路径。插件自己的内容包放在 `api->plugin_dir_utf8()` 对应目录下。
- **随 Mod 发布**　将 DLL 与清单放入 `<Mod>\native\`。内置框架仅在 `framework.ini` 的 `[discovery]` 节设置 `scan_enabled_mods=1` 后，才会依据 `content_load.json` 扫描已启用的 Mod。独立版与旧链式版默认开启该选项。

首次安装或更新 DLL 后请先[核对并授权](../README.md#授权与解除隔离)，包括下文所有示例。框架读取插件的 `v3mf_plugin_manifest` 和 `plugin.json`，按依赖关系排列加载顺序，并兼容导出 `V3NL_PluginInit` 的旧插件。完整示例见 [C 插件](../examples/01_hello_tick_c/) 和 [C++ 插件与 Paradox Mod](../examples/02_mod_with_dll_cpp/)。

### 工程模板与调试

[快速创建和编译](../README.md#创建-c-插件)从仓库的 `src/framework/` 目录开始。`new-mod` 支持 `--lang c` 和 `--lang cpp`，可加 `--with-paradox-mod` 生成普通 Mod 的元数据及中英文本地化。管理器 GUI 和命令行使用同一个生成器。插件 ID 会保留，目录名和 DLL 名中的点、短横线转为下划线。例如 `demo.economy` 的工程目录为 `demo_economy`。不同 ID 可能指向同名目录，生成器拒绝覆盖。

| `--template` | 生成的功能 | 申请权限 | 实机还需开启的节 |
|---|---|---|---|
| `basic`（默认） | 注册状态命令，记录服务可用情况 | 无 | 无 |
| `lifecycle` | 订阅 `save_end`，读取保存状态和战局代数 | 无 | `lifecycle` |
| `objects` | 在主线程读取一次玩家国家 | `data` | `data` |
| `script` | 注册原生 Trigger，以玩家首州为根求值 | `data script` | `data`、`script` |
| `config` | 定义布尔设置，监听即时修改 | `config` | `config`，显示菜单另按[配置指南](#插件配置与自定义页面)设置 |
| `gui` | 在主菜单放置本地化按钮，点击写日志 | `gui content` | `gui`、`content`，连同 `native/content_packs` 一起安装 |
| `service` | 发布带版本和大小的服务表，生成客户端头文件 | 无 | 无 |

服务节均需 `enabled=1`。模板不代替玩家授权，也不自动安装。清单与原生源码同时声明权限，修改后重新编译并核对文件。未申请受控接口的 DLL 同样需要信任。`config` 模板的标签随普通 Mod 的本地化加载。只装 DLL 时可能显示原始键。

**公共插件接口**　将 `include/` 和 `sdk/` 加入头文件搜索路径。引入 [v3mf_sdk.h](../sdk/v3mf_sdk.h) 即可使用 C11 接口、C++20 封装和七类服务的获取函数。`v3mf_sdk_services(api)` 返回通过可用性检查的服务表位掩码。服务表可见仍需逐次检查调用结果，特别是授权、战局状态和重入限制。`v3mf_sdk_is_main(api, GetCurrentThreadId())` 检查当前线程。`v3mf_result_name(rc)` 返回状态名称，日志应同时保留数值。v1 和 v2 中 `V3MF_EARG` 与 `V3MF_EFAIL` 共用 `-1`。

**宿主版本**　宿主提供 API v2，基础模板只要求 v1。将 `api->api_version` 与清单中的 `min_api_version` 比较。需要 v2 才能工作的插件将最低版本设为 2，可降级的插件仍可填 1。对可选字段逐项检查 `V3MF_HAS`，详见[API 版本与启动阶段](#api-版本与启动阶段)。

**CMake 工程**　默认 `--profile lite` 使用 Zig。`--profile heavy` 生成 CMake 工程，接口目标 [V3MF::SDK](../cmake/V3mfSdkConfig.cmake) 只提供公开头文件。设置 `V3MF_SDK` 为仓库内 `src/framework/` 的绝对路径。以下命令适用于已配置 UCRT64、Ninja、CMake 3.20 以上和 Python 3.11 以上的 Win64 终端。

```powershell
$env:V3MF_SDK = (Get-Location).Path
python -B -X utf8 tools/v3mf_manager.py new-mod demo.bridge --out .local/mods --profile heavy --lang cpp --template service
Set-Location .local/mods/demo_bridge
cmake -G Ninja -S . -B .local/build -DCMAKE_BUILD_TYPE=Release
cmake --build .local/build
python -B -X utf8 "$env:V3MF_SDK/tools/v3mf_build.py" --check-plugin .local/build/plugin
```

构建会在 `.local/build/plugin/` 生成 DLL 和带摘要的清单，源清单保持原样。工程存在 `native/plugin.rc` 时启用资源编译。增删资源或切换工具链后用新的构建目录复验，避免误发上一次的文件。模板默认不创建图形设备，不附带 ImGui。`--test-plugin` 和 F5 仍使用 Zig 编译离线测试入口，外部库和新增源文件需配套测试。

**成品检查**　`--check-plugin <工程目录>`（兼容 `--check-project`） 只读检查 `native/plugin.json` 和同目录 DLL，也支持直接指定清单所在目录。无需编译器。检查导入和导出、ID、版本、最低 API、游戏版本声明、权限、依赖上限、自依赖和 DLL 摘要。JSON 的 `ok` 为假时退出码为 1。用于有双份清单的开发工程。单 DLL 可用 `--check-pe` 检查。能否在目标安装启动还要结合实际构建、依赖和授权。

**离线测试与断点**　`--test-plugin <工程目录>` 将 `native/` 源码和 `tests/` 下一个 `test_*.c` 或 `test_*.cpp` 入口链接成独立程序并运行，超时 45 秒。它会执行工程代码，只用于可信项目。`--prepare-debug <工程目录>` 只编译调试程序。使用 Zig 构建时，`.local/debug/` 下有 `test_plugin.exe` 和 PDB 符号，二者应保留在本机。设置 `V3MF_SDK` 为仓库内 `src/framework/` 的绝对路径后，从该环境打开 VS Code，在安装 C/C++ 扩展的 Windows 环境中打开生成的工程目录，在 `v3mf_plugin_load` 处下断点并按 F5。调试入口不会启动游戏。

默认用 `v3mf_testkit_open_mock` 创建没有游戏和内置服务的环境。测试走到入口、启动事件、主线程调度和状态命令。可选服务缺失时记录提示并保留命令。要检查正常分支，在调用插件入口前用 `v3mf_testkit_provide(name, table)` 放入模拟表，用 `v3mf_testkit_emit` 派发宿主事件。用 `v3mf_testkit_step()` 排空任务并执行一次帧回调，最后用 `v3mf_testkit_withdraw(name)` 检查服务消失。测试代码和插件通过同一份 API 表交互，控制函数只在创建测试环境的翻译单元内调用。夹具按单线程、单插件设计，不模拟真实授权、引擎执行、Hook 安装或完整故障隔离。每次调度最多执行 1024 个任务，超出返回 `V3MF_EQUOTA`。

```powershell
# 仅在有游戏文件时使用。映射 PE 并运行插件测试，不运行游戏。
python -B -X utf8 tools/v3mf_build.py --test-plugin .local/mods/my_first_mod --game-exe "<Victoria 3>\binaries\victoria3.exe"
# 在测试安装中按插件 ID 比对磁盘文件和启动记录。未安装时不执行此项。
python -B -X utf8 tools/v3mf_manager.py debug-plugin my_first_mod --game-dir "<Victoria 3>" --dll .local/mods/my_first_mod/native/my_first_mod.dll
```

`debug-plugin` 只读核对同名副本、选中来源、构建摘要、权限差额、关闭的服务、依赖阻塞和最近一次匹配此文件的启动记录。`matches_build=false` 时先核对安装位置，`last_state=null` 表示缺少匹配记录。历史 `LOADED` 不能证明当前进程仍在使用这个文件。需要时追加 `--user-dir` 和 `--log-lines 10`。日志只查末尾 256 KiB，按 ID 返回至多 100 行，可能包含旧版消息或私人数据。请勿提交原始日志。

### 扩展插件、服务还是宿主

| 想实现的功能 | 从哪里开始 | 怎么验证 |
|---|---|---|
| 单个插件的统计或命令 | 从 [C 示例](../examples/01_hello_tick_c/hello_tick.c) 的 `v3mf_plugin_load` 读起。用 `register_command` 注册宿主命令 | 查看 `v3mf.log` 中的 `loaded plugin`。用宿主的 `exec_capture` 检查 `api->print` 输出。命令不会自动出现在游戏控制台 |
| 主菜单按钮和状态文字 | 用 [GUI 服务](#原生-gui-接口与本地化)注册动作和只读查询，再申请带语言文件的菜单包 | 在主菜单验证发送和重置、切换语言、禁用后的重启回退 |
| 可拖动的独立工具窗口 | 用 [通用面板服务](#通用面板服务)提交 UTF-8 文本和控件，主线程轮询事件 | 运行 [C 示例](../examples/13_panel_c/panel_demo.c)，切换 Ctrl+F8、折叠分组并重置计数 |
| 在多个插件间共享能力 | 参照 [C++ 示例](../examples/02_mod_with_dll_cpp/native/mod_companion.cpp)。事件通知订阅者，服务提供可查询的函数表 | 分别检查服务存在、依赖缺失、初始化失败和版本不匹配。示例只检查脚本文件是否存在，不执行脚本 |
| 观察读档和保存 | 订阅[游戏生命周期事件](#游戏生命周期事件)。自定义事件使用带前缀和版本的名字 | 核对开始与结束记录的操作 ID。`plugins_loaded` 只表示插件加载阶段结束 |
| 增加通用宿主能力 | 在源码树的 `include/v3mf.h` 中向 `V3MF_API` 尾部追加字段，在 `src/host_core.c` 的 `populate_api_table` 中赋值。按需同步 C++ 封装和离线测试接口 | 保持既有字段偏移，用 `V3MF_HAS` 兼容短表或空指针。在 `tests/test_abi_and_sdk.c` 中验证新旧边界，另测初始化失败和回滚 |

### API 版本与启动阶段

Win64 的 `V3MF_API` 保留 v1 到 `unsubscribe_hook` 的 352 字节前缀。v2 在表尾追加以下可选函数。仅检查版本号无法排除短表或空指针。C 使用 `V3MF_HAS(api, exe_size) ? api->exe_size() : 0`，C++20 的 `v3mf::Context` 同名方法已做检查。

| 字段 | x64 偏移 | 返回值与有效期 |
| --- | --- | --- |
| `exe_sha256()` | 352 | EXE 文件的 SHA-256 摘要，由宿主持有的 64 个小写十六进制字符组成。不可用时返回空串。 |
| `exe_size()` | 360 | 磁盘文件的字节数，类型为 `uint64_t`。不可用时返回 0。`image_size()` 表示映射后的大小。 |
| `is_early_init_phase()` | 368 | 早期阶段为非零，主线程绑定后为 0。 |
| `get_service_from(plugin_id, service_name)` | 376 | 仅返回指定插件当前注册的服务。服务不存在或提供者不符时返回 NULL。 |

较早的 v2 宿主没有最后一项。使用前检查 `V3MF_HAS(api, get_service_from)`。离线 testkit 没有服务提供者信息，该槽位为空。

内置插件使用[公开性能服务表](../sdk/v3mf_performance.h)。运行时校验游戏版本后，在早期加载前提供 `v3perf.boot.v1`。插件在 `v3mf_plugin_load` 读取启动参数，通过 `register_service` 注册只读服务表，所选功能位受 `requested` 限制。运行时按插件 ID 和服务名取表，核对表长与版本后应用策略。启动选择在重启后生效。采样时重新查询服务，撤销后不得继续使用旧指针。

内置引导优先提供 EXE 身份。缺失时，宿主首次查询任一身份字段会流式读取当前 EXE 并缓存结果。避免在高频回调中首次查询。离线 testkit 的摘要始终为空，`v3mf_testkit_open_exe` 提供实际文件大小，`v3mf_testkit_open_mock` 返回大小 0，两者均模拟主线程已绑定。

1. **早期入口**　标准包报告 `V3MF_MODE_BUNDLED_HOST`（5）。在 DLL 清单中声明 `V3MF_FLAG_EARLY_INIT`，确保 `plugin.json` 的 `early_init` 与之相符。只有必需前置已就绪时，宿主才会在工作线程调用 `v3mf_plugin_load`。此时 `main_thread_id()` 为 0。可订阅事件，有 `content` 权限时可申请内容包。不要创建窗口或图形设备，也不要等待主线程。
2. **主线程注册**　首次 `PeekMessageW` 绑定主线程，宿主准备已启用的服务后，向早期插件发送一次无载荷的 `V3MF_EVENT_MAIN_READY`（`v3mf.main_ready`），随后加载其余插件。早期插件在这个回调里注册 GUI、配置和脚本。普通入口、因必需前置延迟的入口及未启用早期加载的宿主，均在主线程的 `v3mf_plugin_load` 直接注册。按实际阶段判断，避免等待已发出的通知。早期入口失败后会回滚，主线程不重试。
3. **加载完成**　宿主尝试发布 GUI、配置和脚本注册后，在主线程发送一次 `V3MF_EVENT_PLUGINS_LOADED`。随后处理已启用的[启动通知](#启动事件与内容包)。界面、战局和玩家对象各有自己的就绪条件。

用 `tests/test_abi_and_sdk.c` 和 `tests/test_sdk_compat.c` 验证字段偏移、短表及离线身份。`tests/test_chain_and_discovery.c` 在隔离子进程中验证工作线程初始化、首次轮询绑定、回滚和重复轮询。设置 `V3PERF_TEST_TRACE` 时内置宿主默认跳过，需在游戏子进程环境中同时指定 `V3PERF_MOD_FRAMEWORK=1`。标准基准会清除父进程的 `V3PERF_*` 变量。

插件清单要与二进制一致。宿主的最低 API 版本和强制构建匹配取自 DLL 导出的清单。需要限制版本时用 `V3MF_PLUGIN_MANIFEST_EX` 并设置 `V3MF_FLAG_REQUIRE_BUILD`。用 `--no-update-manifest` 测试构建后，分发前再用 `--plugin` 重新生成匹配的 `dll_sha256`。

### 权限声明和故障处理

导出的非空 `capabilities` 优先，否则读取 `plugin.json` 中的字符串或字符串数组。缺省、空数组和 `none` 均不申请受控接口。`all` 和 `*` 只申请原有八项。未知名称或两份清单仅一方声明 `gfx` 会阻止加载。旧插件如需安装挂钩、修改内存或执行命令，请补上对应声明。仅记录日志、订阅事件、注册命令或读取开放的 V3P 统计时可用 `none`。V3NL 插件只审核执行资格。

| 申请项 | 受控接口 |
| --- | --- |
| `hook`、`patch`、`exec` | 安装或撤销挂钩、写字节补丁、执行命令或捕获输出 |
| `script`、`content`、`gui` | 游戏脚本、内容包、原生 GUI 绑定。带界面的内容包同时需要 `gui` 和 `content` |
| `data`、`config` | 战局数据和本插件配置。导航到原版面板还需 `gui` |
| `gfx` | 声明图形库依赖，必须在 DLL 静态清单和 `plugin.json` 中都明确写出，再由玩家单独授予 |

`gfx` 占第 8 位（`0x100`）。`content`、`gui` 和通配符都不会隐式申请它。旧的两位十六进制授权仍有效。图形库可能在进入插件入口前由系统加载，因此已申请 `gfx` 的插件缺少这一授权时不能映射。静态检查与管理器 `doctor` 的 D004 共用导入规则。只有双方都声明 `gfx` 时才允许 `d3d11.dll`、`dxgi.dll`、`d3dcompiler_47.dll` 和 `dwmapi.dll`。宿主和 `--check-pe` 裸 DLL 检查只使用基础白名单，动态编译器运行库始终禁用。静态导入检查无法约束插件自行加载库的行为。

其他权限可以只授予一部分。使用前检查服务指针和 `V3MF_EPERM`，可选功能缺失时禁用对应功能。核心条件不满足时入口返回非零值，宿主回滚注册并阻断下游，下次启动仍可重试。受控服务还要满足开关、线程、游戏版本和时机要求。保留事件由宿主发出，插件自定义事件请使用自己的命名空间。

宿主在入口、事件、命令及其输出接收、主线程任务、帧回调、安全挂钩、GUI 与脚本关键词等边界捕获可处理的结构化异常。故障 DLL 进入持久隔离，已经加载的必需依赖方沿依赖链停用。只有根故障需要手动解除隔离。服务表直调、独占挂钩内部、插件自建线程、已造成的内存破坏以及已挂载的内容不保证可回滚。请只在可丢弃的测试环境中验证异常处理。

运行 `python -B -X utf8 tools/v3mf_build.py --all --werror --no-update-manifest`。其中 [管理器集成测试](../tests/test_manager_py.py) 在子进程中核对 `DllMain` 是否执行、授权收窄、文件替换、回调抛错、初始化中断和恢复。验证依赖时应同时保留一个无关插件，确认它仍可收取事件并执行队列任务。

### 读取 V3P 统计

[可编译的 C 示例](../examples/03_hook_stats_c/hook_stats.c)按名称查找造船队列缓存命中次数，不依赖游戏地址。运行 `python -B tools/v3mf_build.py --bootstrap-zig --plugin examples/03_hook_stats_c` 后，仅在测试目录的插件文件夹放入 `hook_stats.dll`。在 `v3mf.log` 中检查首个样本和退出查询，再与同一进程的 `[ship_queue_batch] hits` 核对。

1. 用 `V3MF_HAS` 逐项检查 v1 后期追加的 `query_hook` 到 `unsubscribe_hook`。旧宿主或离线 testkit 缺少接口时跳过。独立宿主可以列出自己的入口，未启用 V3P 对应功能时找不到该计数器。
2. `enum_hooks(fn, user)` 返回登记数，负值表示失败。通过快照的 `kind` 区分任务模块、框架共享 Hook、独占 Hook 和字节补丁。`writers` 为写入方数量，观察者不计入。回调期间可重入查询。用 `query_hook(target, &info)` 查询精确起始地址，C 调用前设置 `info.struct_size = sizeof(info)`。需要判断区间时枚举 `protected_begin` 和 `protected_size`。快照不保证后续安装成功，实际冲突返回 `V3MF_EHOOK_CONFLICT`。
3. 仅对 `ACTIVE` 且 `counter` 非空的入口调用 `subscribe_hook(target, fn, user)`。未登记返回 `V3MF_ENOTFOUND`，已登记但未开放返回 `V3MF_EPERM`。订阅占用每个插件 32 个事件名额中的一个，故障回滚时自动清理。取消时用相同的三个参数调用 `unsubscribe_hook`。
4. 主线程处理消息时最多每 250 毫秒采样一次，首次发送当前值，之后仅发送变化值。`V3MF_EVENT_HOOK_SAMPLE` 的 `data` 指向本次回调独享的 `V3MF_HookInfo` 副本，仅在回调期间有效。`emit_event` 无法模拟这类投递。数值可能合并多次更新，退出前需要最终值时主动查询。此接口无法改写参数、跳过原函数或修改返回值。

| 计数器 | 出现条件与含义 |
|---|---|
| `ship_queue.hits` | 启用造船队列优化时的缓存命中总数 |
| `task.batches` | 启用任务批处理策略时，批处理入口的调用总数 |
| `task.waits` | 启用等待优化且记录统计时，等待入口的调用总数 |

---

## 2. 最小完整插件示例

### 2.1 纯 C11 写法

```c
#include "v3mf.h"
#include "v3mf_anchor.h"
#include "v3mf_safe.h"

#define TAG "my_sample"

/* 编译期静态清单：宿主在 LoadLibraryW 之前直接从磁盘 PE 文件读取核验 */
V3MF_PLUGIN_MANIFEST_EX(
    "author.my_sample",                         /* 唯一插件 ID */
    "1.0.0",                                    /* 插件版本 */
    "YourName",                                 /* 作者 */
    "Sample safe hook & console command mod",   /* 简介 */
    "release/1.15*",                            /* 兼容游戏版本匹配串 */
    NULL,                                       /* 前置依赖插件 ID（多个用 ; 分隔） */
    "hook",                                     /* 权限声明：仅使用 hook */
    V3MF_FLAG_MULTIPLAYER_SAFE,                 /* 标记不破坏联机同步 */
    1u                                          /* 最低需要 V3MF_API_VERSION 1 */
);

static const V3MF_API *g_api = NULL;
static volatile LONG64 g_call_count = 0;

static void on_target_pre(V3MF_HookCall *call) {
    (void)call;
    InterlockedIncrement64(&g_call_count);
}

static void cmd_sample_info(const char *args, void *user) {
    (void)args;
    (void)user;
    g_api->print("[%s] game=%s (%s), calls=%lld, dir=%s",
                 TAG,
                 g_api->game_version(),
                 g_api->game_build_id(),
                 (long long)InterlockedCompareExchange64(&g_call_count, 0, 0),
                 g_api->plugin_dir_utf8());
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    g_api = api;
    if (!V3MF_HAS(api, hook_safe)) {
        return V3MF_EFAIL;
    }

    V3mfAnchor anchors[] = {
        {
            .name = "ironman_console_check",
            .anchor_string = "No Console commands in ironman!",
            .ida_pattern = NULL,
            .xref_mode = 0,
            .disp_offset = 0,
        }
    };

    /* Fail-Closed：只要任何锚点未找到或不唯一，立即放弃安装并返回非 0 触发干净回滚 */
    if (v3mf_anchor_resolve_all(api, TAG, anchors, 1) != 0) {
        return V3MF_EFAIL;
    }

    if (api->hook_safe(anchors[0].resolved, on_target_pre, NULL, NULL) != V3MF_OK) {
        api->log(V3MF_LOG_ERROR, TAG, "hook_safe installation failed");
        return V3MF_EFAIL;
    }

    api->register_command("sample_info", "Print sample plugin status", cmd_sample_info, NULL);
    return V3MF_OK;
}
```

### 2.2 现代 C++20 写法（`#include "v3mf.hpp"`）

```cpp
#include "v3mf.hpp"

V3MF_PLUGIN_MANIFEST("author.cpp_mod", "1.0.0", "YourName", "C++20 companion plugin", "release/1.15*");

static v3mf::Context g_ctx;

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    g_ctx = v3mf::Context(api, "cpp_mod");
    if (!g_ctx.valid()) return V3MF_EFAIL;

    g_ctx.info("Loaded on Victoria 3 %.*s from %.*s",
               (int)g_ctx.game_version().size(), g_ctx.game_version().data(),
               (int)g_ctx.plugin_dir().size(), g_ctx.plugin_dir().data());
    return V3MF_OK;
}
```

---

## 3. 五条黄金安全铁律

1. **`DllMain` 保持空白或极简**：所有扫描、挂钩、读文件工作一律放在 `v3mf_plugin_load`、`V3MF_EVENT_PLUGINS_LOADED` 事件或 `on_frame` 中完成，切勿在 `DllMain` 内调用 `LoadLibrary` 或创建线程同步锁。
2. **优先使用 `api->hook_safe` 而非手写 `hook_raw`**：
   - 手写 Detour 一旦猜错引擎函数的参数个数（比如把 6 参数函数写成 4 参数），会直接破坏栈上传参导致几分钟后莫名闪退；
   - `hook_safe` 转发 16 个整数参数槽（`RCX, RDX, R8, R9` 和 12 个栈槽）及浮点参数（`XMM0..XMM3`）。同一目标最多允许 8 个订阅者。修改参数或跳过原函数会影响其他订阅者。
3. **坚持 Fail-Closed（宁可不生效，绝不盲猜地址）**：不要把 `exe + 0x123456` 硬编码写死在插件里。使用 `V3mfAnchor` 先验证字符串、XREF 与函数头特征字节；一旦游戏更新导致匹配失败，返回非 `0`，宿主会回滚经框架安装的挂钩和补丁，撤销命令、帧回调、事件及服务注册，并在 `v3mf.log` 中记录原因。宿主还会移除尚未执行的 `run_on_main` 任务。插件自建线程和正在执行的代码需自行管理。
4. **注意线程边界**：
   - 早期入口所在线程不能执行主线程操作。首次主线程 `PeekMessageW` 轮询先处理可选启动事件。每轮依次分发宿主队列事件和生命周期事件、处理配置、执行 `run_on_main` 任务并调用 `on_frame`。一次回调对应一次消息轮询，不能据此计算渲染帧率或游戏 tick 数。投递时需检查返回值，保持 `user` 的生命周期直到任务执行结束。
   - `emit_event` 在发送线程同步调用订阅者，传入的 `data` 没有自动复制。异步处理前自行复制需要的字段，避免持有引擎锁时分发事件。
   - `hook_safe` 的 `pre`/`post` 回调运行在调用该引擎函数的线程上（经常是后台并行 Tick 工作线程！），务必使用原子操作（如 `InterlockedIncrement64`）保护共享变量，切勿在高频热路径钩子里加慢速全局锁或做磁盘 I/O；
   - `exec_command` 和 `exec_capture` 在调用线程执行命令。需要主线程操作时用 `run_on_main` 投递。`reload [id]` 会广播 `config_reload`，订阅方检查可选的 ID 并重读自己的配置。更换插件 DLL 后需重启进程。
5. **多人联机安全**：任何会改变游戏模拟状态、随机数推进次数或并行分片顺序的插件，**严禁**添加 `V3MF_FLAG_MULTIPLAYER_SAFE` 标志，以免引发联机 OOS（失步）。

---

## 4. 跨插件服务通信（`register_service` / `get_service`）

如果你开发了一个底层能力插件（如自定义脚本解析器或 UI 扩展库），希望供其他 DLL Mod 调用：

1. 在底层插件的 `plugin.json` / `V3MF_PLUGIN_MANIFEST_EX` 中设定固定 ID（如 `"core.my_bridge"`），并在 `v3mf_plugin_load` 中调用：
   ```c
   api->register_service("core.my_bridge.v1", &g_my_bridge_vtable);
   ```
2. 在消费方的 `V3MF_PLUGIN_MANIFEST_EX` 中将 `"core.my_bridge"` 写入 `dependencies`。宿主合并导出清单与 `plugin.json` 中的必需依赖，按 ID 忽略大小写去重。每个插件最多声明 16 个不同前置，超出时跳过该插件。宿主在映射消费方 DLL 前再次确认所有前置已经完成初始化。缺失、禁用、循环依赖、版本限制、映射失败、入口返回错误和异常都会阻断下游。消费方仍应检查服务是否存在、版本和函数指针是否匹配。
   ```c
   const MyBridgeVTable *bridge = (const MyBridgeVTable *)api->get_service("core.my_bridge.v1");
   ```
   运行中必需前置发生回调故障时，宿主先停止派发给下游，再从依赖链末端逐个回滚框架资源。DLL 保持映射。表和函数指针由提供者维护。建议共用 C 头文件，新表头依次声明 `uint32_t struct_size, abi_version`，仍可读取第二个字段名为 `version` 的旧表。显式注销、初始化失败和异常回滚时，宿主先阻止新查询，在锁外按服务触发 `V3MF_EVENT_SERVICE_REMOVED`。回调读取 `const V3MF_ServiceRemoved *` 的 `name` 并清空本地缓存，事件返回后不再持有载荷。发生异常时再触发 `V3MF_EVENT_PLUGIN_FAULTED`，最后释放登记槽位。原始表指针没有引用计数，提供者要保证在途调用结束前表和代码仍然有效。用真实宿主测试插件间通信。用 `v3mf_service_checked(api, name, version, sizeof(Table))` 或 C++ 的 `v3mf::service<Table>(ctx, name, version)` 在使用前重新查询，再检查回调非空。离线测试可模拟服务的加入和撤销。

---

### 排查加载顺序

在 `plugin.json` 中写入 `"optional_dependencies": ["example.ui"]` 可声明可选前置。宿主只在同阶段且必需前置都已就绪的候选间优先加载它。找不到可选插件、插件被禁用或初始化失败时，消费方仍可加载，应检查服务是否可用。若剩余候选互相等待可选前置，宿主按发现顺序选取一个继续。必需前置形成的环仍会阻止加载。

宿主扫描插件根目录及一层子目录。`plugin.json` 的 `dll` 可明确指定安全的相对路径，只有被点名的文件使用这份清单。未指定时，清单用于同目录的 DLL。导出清单的 ID 优先，其次为 JSON 的 ID，最后由文件名派生。同一 ID 只保留一个候选，选定后若初始化失败，不会改用低优先级副本。详见[发现规则和管理器输出](../README.md#检查插件加载结果)。

排查时先看 `skip_reason` 和 `blocked_by`。预检缺少可用前置会返回 `missing_dependency`。上次运行因前置初始化失败或回调故障而停用时，`last_reason` 为 `dependency_failed`，`last_blocked_by` 指向直接前置。测试时同时检查入口调用记录和模块是否已映射，避免在下游 DLL 初始化代码已经执行后才跳过入口。

### 插件配置与自定义页面

[启用方法与安装目录](../README.md#启用模组设置) · [C / C++ 接口](../sdk/v3mf_config.h) · [完整配置示例](../examples/09_settings_c/settings_demo.c) · [示例语言与页面](../examples/09_settings_c/content_packs/example.settings/)

**最小接入**　在清单的能力列表中加入 `config`，经用户授权后用 `v3mf_config_get(api)` 查询 `v3mf.config.v1`。`all` 和 `*` 包含此权限。未声明的老插件和 V3NL 插件不自动获得权限。取不到服务时可沿用原默认值。

宿主按启动时静态识别的第三方原生插件决定是否默认开启配置服务和菜单。仅有内置性能插件或普通工坊 Mod 时不挂载菜单。全部停用或加载失败时仍显示列表、原因和阻塞者，失败插件不能提供选项回调。`[config] menu=0` 可独立关闭菜单，`[config] enabled=0` 还会关闭配置服务。显式关闭 GUI 或内容服务也会隐藏菜单。配置服务不要求启用脚本或玩家数据服务。

```c
#include "v3mf_config.h"

static const V3MF_Config *settings;
static int32_t scale = 100;

static void changed(const char *event, void *payload, void *user) {
    (void)event; (void)payload; (void)user;
    settings->get("scale", &scale);
}

/* 在 v3mf_plugin_load 内调用。标签键由插件随包提供。 */
static int setup_settings(const V3MF_API *api) {
    settings = v3mf_config_get(api);
    if (!settings) return V3MF_OK;
    V3MF_Option item = {
        sizeof(V3MF_Option), V3MF_CONFIG_NUMBER, 0,
        "scale", "MYMOD_SCALE", 100, 50, 200, 5, 2, 0, NULL
    };
    if (settings->define(&item) || settings->get("scale", &scale))
        return V3MF_EFAIL;
    return api->on_event(V3MF_EVENT_CONFIG_CHANGED, changed, NULL);
}
```

**值的约定**　选项、标签和枚举键在 `define` 时复制。所有读写使用 `int32_t`，避免不同小数点习惯或浮点舍入影响存档外配置。数值控件按步长加减，枚举可点击当前值展开选择。自动页面无需插件编写 GUI。要让游戏解析标签，请随普通 Mod 或通过 `content` 挂载相应的 UTF-8 BOM 本地化文件。

| 类型 | 值与校验 |
|---|---|
| `V3MF_CONFIG_BOOL` | 仅 0 或 1。 |
| `V3MF_CONFIG_NUMBER` | `minimum < maximum`、`step > 0`。上界和默认值必须落在从下界起计算的步长网格。`decimals` 限 0 至 3。上例的 100 显示为 1.00，每次增减 0.05。 |
| `V3MF_CONFIG_CHOICE` | `choices` 提供 2 至 8 个语言键，存储从 0 开始的索引。发布后保持原有顺序，新增项放在末尾。 |

配置保存到框架目录的 `framework.ini` 中，每个插件独立使用 `[cfg.<插件 ID>]` 节。不要把设置写进游戏存档。ID 最长 123 字节。键长 1 至 48 字节，可用 ASCII 字母、数字、下划线和连字符，忽略大小写判重。语言键最长 95 字节，另允许点号。`disabled` 是宿主开关保留名。每个插件最多 32 项，进程最多 1024 项。无效的已存数值回退默认值并记录警告，不在加载时自动改写文件。

**时序与通知**

1. 在常规加载入口定义选项，随即可以 `get` 读取当前值。若 `V3MF_HAS(api, is_early_init_phase) && api->is_early_init_phase()` 成立，在入口订阅 `V3MF_EVENT_MAIN_READY`，等主线程回调再注册配置和 GUI。未标记的选项默认即时生效。需要重新构造 Hook 或初始化资源的选项声明 `V3MF_CONFIG_RESTART`，保存后 `get_saved` 返回下次启动值，`get` 保持本次运行值。
2. 菜单跨页保留草稿。“应用更改”交由下次主线程轮询一次提交，写入成功才更新内存。每个有即时变化的插件收到一次 `config_changed` 事件，载荷为空，按键重读所需值。没有即时改动时不发送通知。`reload [id]` 保持原有 `config_reload` 通知语义。
3. 在 `plugins_loaded` 之后的普通主线程任务中可用 `set(key, value)` 和 `reset(key)` 直接保存单项。配置窗口打开、插件正在初始化、变更通知、GUI 或脚本回调期间会拒绝直接写入。工作线程或未获授权的调用返回 `V3MF_EPERM`。插件只能访问自己的选项。禁用的 DLL 不加载，菜单仍提供下次启动开关。
4. 对照 `V3MF_CONFIG_ECONFLICT` 检查外部编辑，重启后再操作。`V3MF_CONFIG_EIO` 时检查文件权限、磁盘空间、512 KiB 上限和配置内容。写入失败不会发送变更通知。`V3MF_EARG`、`V3MF_EEXIST`、`V3MF_EQUOTA` 分别提示参数、同插件重名或配额问题。

**扩展页面**　需要额外展示内容时声明 `config gui content`。用 `register_bool` 注册调用 `settings->page_active()` 的可见性函数，控件根节点设置 `visible = "[自己的可见性函数]"`。在 `vfs_ready` 验证函数已发布后，调用 `request_page("包 ID", "V3MF控件类型")`。一个插件只能申请一个扩展页，空间为 600×226 逻辑像素。控件文件放在 `content_packs/<包 ID>/gui/<类型>.gui`。申请会同时排队该内容包，不要再重复申请。未提供页面时可只为翻译调用普通的 `request_pack`。`V3MFSettings` 名称前缀留给宿主。

### 通用面板服务

[v3mf.panel.v1](../sdk/v3mf_panel.h) 由 [v3mf-overlay](../plugins/v3mf-overlay/panels.c) 提供。适用于独立工具窗口。需要嵌入原版市场或州页签时用[战局面板](#游戏数据绑定和战局面板)。同一进程可同时使用这两类界面。

**构建和授权**

1. 在隔离的测试安装使用本分支构建的完整宿主。已发行的 v0.6.0 尚无 `v3mf.panel.clients.v1`，面板提供者在旧宿主上会报告缺少调用者身份接口。保留标准包的 20 项布局，勿单独替换正式安装的 DLL。
2. 在 `src/framework/` 下执行以下命令，在独立目录编译并回写两份清单的哈希。使用可通过 `python -m ziglang` 调用的 Zig，或将 Zig 放到 PATH。

   ```powershell
   $out = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("v3mf-panel-" + [guid]::NewGuid()))
   # 一并构建检查器或脚本错误分析插件时，保留两个插件共用的相对头文件位置。
   Copy-Item -LiteralPath "plugins/diagnostic_link.h" -Destination $out.FullName
   foreach ($source in "plugins/v3mf-overlay", "examples/13_panel_c") {
       $dest = Join-Path $out.FullName (Split-Path $source -Leaf)
       Copy-Item -LiteralPath $source -Destination $dest -Recurse
       python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin $dest --werror
       if ($LASTEXITCODE) { throw "面板编译失败" }
       python -B -X utf8 tools/v3mf_build.py --check-plugin $dest
       if ($LASTEXITCODE) { throw "成品校验失败" }
   }
   $out.FullName
   ```

3. 将每个目录中的 DLL 和配套 `plugin.json` 成对复制到测试安装的 `V3Performance/plugins/v3mf-overlay/` 和 `V3Performance/plugins/example.panel/`。在[管理器](../README.md#安装插件)核对来源及摘要，分别授权提供者的 `gfx` 和使用者的 `gui`。两者都是需要单独许可的原生插件。无需申请 `hook`、`data` 或 `script`，也无需自行挂载 GUI 文件。
4. 重启后检查 `v3mf.log` 中提供者先于示例加载。勾选「每秒刷新」观察计数，取消后验证计数停止，点击「重置计数」。按 **Ctrl+F8** 切换窗口或点 × 关闭。禁用示例后重启，检查不再显示该窗口。

**编写消费方**

在导出清单与 `plugin.json` 中声明 API v2 和 `gui`。必须显示窗口的插件按[示例清单](../examples/13_panel_c/plugin.json)填写必需依赖 `v3mf-overlay`。能无窗口运行的插件可用 `optional_dependencies`，并处理服务缺失。普通初始化或主线程回调中通过 `v3mf_panel_get(api)` 核对提供者、版本和函数表。早期插件等到 `plugins_loaded`，确保普通插件已经加载。

| 操作 | 约定 |
|---|---|
| `create` / `destroy` | 初始隐藏。每个插件最多 4 个窗口，全局 12 个。句柄只在本进程、本插件、本次创建期间有效。越权或失效返回 `V3MF_EPERM`。 |
| `set_rows` | 整批替换，最多 64 行。每行填写 `struct_size`，步长传 `sizeof(V3MF_PanelRow)`。标题、标签和值各限 127 个 UTF-8 字节。服务复制所有文本，非法输入保留原内容。传零行可清空。 |
| 点击与刷新 | 只更新文本行时，按下和抬起仍在同一控件上的点击有效。更换控件的类型、ID、标签、选中状态或调整布局会取消跨刷新点击。新控件绘制后才接受按下操作。 |
| 行类型 | 文本行 ID 为 0，可携带值。按钮、复选框、分组使用窗口内唯一的非零 ID。勾选或展开时 `checked=1`。分组控制到下一个分组之前的行。 |
| `show` | 传 1 显示并置顶，传 0 隐藏并排除在快捷键之外。点 × 关闭的窗口可以通过快捷键再打开。最后一个窗口被显式隐藏或销毁后，提供者在下一次主线程轮询撤销图形订阅。 |
| `set_refresh_interval` | 0 关闭刷新，50 至 60000 毫秒开启。只在可见时产生刷新请求。计时使用系统时间，不代表游戏日期。 |
| `poll` | 在自己的 `on_frame` 中初始化事件的 `struct_size` 并读到 `V3MF_ENOTFOUND`。显隐与刷新合并，按钮和状态变化按发生顺序排队。每窗最多 32 条待处理操作，队列满时拒绝新操作并保持原状态。显式隐藏、点 × 或按 Ctrl+F8 隐藏时，丢弃尚未轮询的 `CLICKED` 和 `CHANGED`。收到 `CHANGED` 后同步本地状态，收到 `SHOWN` 后按本地状态重新提交控件。 |

参考[完整示例](../examples/13_panel_c/panel_demo.c)。图形订阅由提供者在其主线程回调中发起。`show` 成功表示请求已接收，图形订阅失败会回滚并产生 `V3MF_PANEL_UNAVAILABLE`，修复后显式调用 `show` 重试。每次主线程回调重新查询服务，失去提供者时停止使用旧表。读取战局时只把文本副本交给面板，不保存游戏对象引用。

**验证边界**

首版支持 D3D11 单采样、默认用途的 RGBA8 和 BGRA8 后缓冲区，包括对应的 sRGB 格式。其他格式或逻辑客户区小于 240 × 118 时跳过绘制及鼠标拦截。字体由 Windows 提供。多显示器缩放、其他覆盖层并用、真实游戏输入和换档仍需实机检查。

[面板测试](../tests/test_panel.c)随框架 `--all` 运行，覆盖权限、失效句柄、跨插件隔离、隐藏丢弃未读操作、按下到抬起之间的文本刷新与控件替换、输入和订阅失败回滚。在带桌面的 Windows 上设置 `$env:V3MF_PANEL_WARP = "1"` 后执行全量测试，还会创建隐藏窗口，用软件 D3D11 交换链读回两种格式的面板内外像素，验证显隐、调整大小和设备重置通知。测试结束后清除该环境变量。这项测试不启动游戏。

### 原生 GUI 接口与本地化

[启用选项与示例安装](../README.md#启用主菜单原生插件) · [C 和 C++ 共用头文件](../sdk/v3mf_gui.h) · [完整插件](../examples/07_gui_c/gui_demo.c) · [控件定义](../examples/07_gui_c/content_packs/example.gui/gui/V3MFDemoPanel.gui)

**选择接口**　已有普通 Mod 的 GUI 文件时，在插件清单中声明 `gui`。游戏可以在数据绑定表达式中直接调用无参数全局函数，无需战局、玩家国家或原生脚本服务。若需要宿主把插件的控件加进主菜单，声明 `"gui content"`。`all` 和 `*` 包含这两个权限，未声明权限的旧插件不能注册。模组设置自动开启时会启用 GUI 和内容服务。玩家单独关闭菜单后，可用 `[gui] enabled=1` 和 `[content] enabled=1` 显式启用所需服务。

**注册时序**

1. 在常规 `v3mf_plugin_load` 或早期插件的 `V3MF_EVENT_MAIN_READY` 回调中调用 `v3mf_gui_get(api)` 获取 `v3mf.gui.v1`。返回空时保留其他功能，避免挂载引用缺失函数的界面。宿主检查游戏构建和 GUI 注册窗口。
2. 用 `register_action(name, fn, user)` 注册 `void fn(void *)`，用 `register_bool(name, fn, user)` 注册 `int fn(void *)`。成功表示已排队。名称为 `V3MF` 加至少一个 ASCII 字母、数字或下划线，总长最多 63 字节。加入自己的插件前缀。动作、布尔和文本函数共享名称空间，忽略大小写判重，调用时保留声明大小写。每个插件最多 16 项，整个进程最多 64 个槽，包括已撤回的申请。
3. 在 `plugins_loaded` 或 `vfs_ready` 用 `is_registered(name)` 检查发布结果。若使用菜单包，只在 `vfs_ready` 回调内调用 `request_menu_pack("example.gui", "V3MFDemoPanel")`。它同时申请对应目录，不能再用 `request_pack` 重复申请。该方法检查控件文件存在，定义语法和本地化键仍由游戏解析。
4. 在 `content_ready` 调用 `menu_mounted("example.gui")`。返回 1 表示内容包和生成的菜单都已挂载，0 表示至少一项未挂载。`V3MF_Content.mounted` 只检查包目录，事件计数不把派生菜单额外算作一个内容包。`first_frame` 不保证控件已经创建。

**控件与语言文件**　目录相对 DLL。控件的类型名和文件名必须一致，也按 `V3MF` 前缀命名。使用有明确尺寸的独立控件。多个插件共用右上角的竖向容器，按申请顺序排列，避免使用全屏遮罩。当前没有滚动或分页，控件总高度需适合目标分辨率。

```text
content_packs/example.gui/
  gui/V3MFDemoPanel.gui
  localization/simp_chinese/v3mf_demo_l_simp_chinese.yml
  localization/english/v3mf_demo_l_english.yml
```

使用带 BOM 的 UTF-8 语言文件，首行为 `l_simp_chinese:` 或 `l_english:`。保持语言间的键一致，键名带插件前缀。按钮通过 `onclick = "[V3MFDemoSend]"` 调用 C 函数。`text = "[SelectLocalization(V3MFDemoHasReply, 'V3MF_DEMO_REPLY', 'V3MF_DEMO_IDLE')]"` 根据布尔查询选择语言键，状态保存在插件内。示例仅在主菜单按钮上复用 `center_capital`（默认 Home），不重写全局快捷键。自行制作插件时请移除示例快捷键或避免冲突。

**线程和失败处理**　绑定回调只在主线程执行。`user` 必须在插件有效期内一直可用。动作可修改插件自身状态，耗时操作应移出回调。布尔和文本查询可能每帧多次执行，只读取缓存值，不做 I/O、发命令或改变战局。重入及非主线程调用不分发到插件，布尔查询回落为假，文本查询返回空串。回调异常时宿主执行插件故障回滚，已交给游戏的函数地址继续由宿主持有。已挂载界面需重启才能移除。

| 返回码 | 处理方法 |
|---|---|
| `V3MF_EPERM` | 在主线程和有效插件回调内操作，检查权限、服务开关以及回调地址是否属于当前 DLL。 |
| `V3MF_EARG` / `V3MF_ENOTFOUND` | 检查函数名、控件名、包 ID 和 `gui/<控件名>.gui`。 |
| `V3MF_EEXIST` / `V3MF_EQUOTA` | 更换冲突的名字，合并重复注册，检查绑定或内容包数量。 |
| `V3MF_EBUSY` | 仅在入口注册，在 `vfs_ready` 申请菜单包，在 `content_ready` 后查询。 |

**覆盖与回退**　主菜单入口只对已知的 1.15.3 原版主菜单生成副本，保存在框架目录 `generated/menu-<摘要>/`。同批已有内容包提供 `gui/frontend/frontend_main.gui`、菜单源文件不符或缓存不可校验时，跳过合成菜单。其他已挂载资源仍然有效。后加载的 DLC 或播放集 Mod 仍可覆盖菜单。不要发布生成的游戏文件，也不要把挂载成功当成控件已经显示的证据。开启插件后应实查语言、按钮和状态变化。

### 游戏数据绑定和战局面板

[开关与示例安装](../README.md#启用游戏数据绑定和战局面板) · [数据接口](../sdk/v3mf_data.h) · [示例代码](../examples/08_panels_c/panels_demo.c) · [控件和语言文件](../examples/08_panels_c/content_packs/example.panels/)

**取数**　在插件清单声明 `data` 并开启 `[data] enabled=1`。加载时以 `v3mf_data_get(api)` 查询 `v3mf.data.v1`。服务缺失时可保留其他功能。`all` 和 `*` 包含此权限，未声明的旧插件与 V3NL 插件不自动获得。无需开启脚本服务或网络服务。仅在战局稳定、有玩家国家的单机主线程任务内调用。每次调用均复核当前插件身份，不能通过转交表指针借用权限。

```c
/* 在 on_frame 或 run_on_main 任务内按需执行，d 为已检查的 V3MF_Data 指针。 */
char country[128], price[64];
uint32_t count;
if (!d->read("GetPlayer.GetNameNoFormatting", country, sizeof(country)) &&
    !d->list_size(V3MF_DATA_MARKET_GOODS, &count) && count &&
    !d->read_item(V3MF_DATA_MARKET_GOODS, 0, "Goods.GetMarketPrice|2", price, sizeof(price))) {
    /* 在本次任务内复制所需字段。返回值是游戏格式化文本。 */
}
```

| 入口 | 表达式或参数 | 注意事项 |
|---|---|---|
| `read` | `GetPlayer.GetGDP\|0`、`GetMetaPlayer.GetPlayedOrObservedCountry.GetTotalPopulation`、`[TimeKeeper.GetCurrentDate.GetString]` | 支持单条取值链，可选方括号和末尾精度 0 至 6。只接受上述三个根，后续段以 `Get`、`Is`、`Has` 或 `Calc` 开头。最多 10 段，每段最多 80 字节，去掉外层方括号后共 255 字节以内。禁止传参、拼接多条表达式和任意命令。 |
| `list_size` 和 `read_item` | `V3MF_DATA_STATES` 对应 `State.GetID`、`State.GetNameNoFormatting`、`State.GetInfrastructure\|1` | 索引从 0 开始。每次重新取得玩家的州列表。切换国家、换档或延迟导航前需重新核对 ID。 |
| 同上 | `V3MF_DATA_MARKET_GOODS` 对应 `Goods.GetKey`、`Goods.GetMarketPrice\|2` | 玩家的首个市场，按游戏供需差额排序。商品顺序会变化。`Goods.GetName` 可能含提示框标记，按键匹配应使用 `GetKey`。 |
| `open_panel` | `V3MF_DATA_OPEN_MARKET, 0` 或 `V3MF_DATA_OPEN_STATE, row` | 还需 `gui` 权限和 GUI 服务。只允许两种界面导航。返回成功仅说明游戏接受调用，显示结果需另行核对。 |

读取成功返回 `V3MF_OK`，输出为调用方持有的 UTF-8 字节串，可能含本地化、格式标记和舍入，不能当作模拟原值。失败会清空有效输出，`V3MF_DATA_ESIZE` 时扩大缓冲区重试。`V3MF_EARG` 表示入口参数或表达式不合规，`V3MF_ENOTFOUND` 表示行已越界。`V3MF_DATA_EPARSE` 或 `V3MF_DATA_ECONTEXT` 时核对游戏版本、函数和上下文，勿逐帧反复提交未知表达式。`V3MF_DATA_ESTATE` 应清缓存等候，`V3MF_DATA_EMP` 应停用，`V3MF_DATA_EFAULT` 表示本进程服务已关闭。越权或工作线程返回 `V3MF_EPERM`，GUI、脚本回调内或递归取数返回 `V3MF_EBUSY`。

**战局内交互**　`v3mf.gui.v1` 在表尾增加三项，旧接口的偏移不变。需要新功能时使用 `v3mf_gui_panels_get(api)`，它会先判断宿主是否提供完整表尾。普通 GUI Mod 只使用文本绑定时也可这样查询。

1. 用 `register_text` 注册 `void fn(char *out, size_t capacity, void *user)`。填入以 NUL 结尾的 UTF-8，容量 512 字节含结尾，窗口用 `raw_text = "[V3MFPlayerState]"` 读取。不要保存传入指针。将可翻译标签留在语言文件中。
2. 声明 `gui content` 并开启对应服务。等 `vfs_ready` 且所有绑定均已发布，调用 `request_panels("example.panels", "V3MFMarketCard", "V3MFStateCard")`。只用一个面板时另一项传 `NULL`。两个类型都放在同一个内容包的 `gui/<类型名>.gui` 下。每个 ID 只能排一次，勿重复调用 `request_pack`。
3. 在 `content_ready` 分别用 `panel_mounted(id, V3MF_GUI_PANEL_MARKET)` 和 `panel_mounted(id, V3MF_GUI_PANEL_STATE)` 查询。控件按申请顺序插在原版页签前，共用该面板的上下文。原版文件校验失败、锚点不唯一、同批内容包提供完整替换或缓存异常时，仅跳过相应目标的派生界面。后加载的 Mod 仍能覆盖。
4. GUI 回调只读缓存或记录意图，例子在主线程收到显示请求后最多每 500 毫秒刷新一次。按钮动作在下一次 `on_frame` 再处理，打开州前复核行 ID。主线程任务也可由 `run_on_main` 调度。不要在频繁查询里遍历全部商品或将读取结果直接拼成可执行脚本。

### 游戏对象和显式脚本作用域

[对象接口](../sdk/v3mf_objects.h)由独立服务 `v3mf.objects.v1` 提供，沿用 `[data]` 开关和 `data` 权限。加载时用 `v3mf_objects_get(api)` 查询。未授权、旧宿主、服务关闭或游戏构建校验失败时可返回 `NULL`。不需要改动 `V3MF_API`、`V3MF_Data` 或 `V3MF_Script` 的表布局。[示例的安装和授权](../README.md#读取游戏对象和指定脚本作用域) · [完整 C 示例](../examples/10_objects_c/objects_demo.c)

在有玩家国家的单机战局中，从主线程的 `on_frame`、`run_on_main` 任务、事件或命令回调访问。只在本次回调内使用 `V3MF_ObjectRef`。插件可以缓存服务表和复制出来的文本，不能跨帧、跨插件或跨嵌套回调转交引用。GUI 和脚本回调内只记录意图，等下一次主线程任务重新选取对象。

```c
/* o 是已检查的 const V3MF_Objects *。按国家列表取州，按州归属反查。 */
V3MF_ObjectRef country, state, owner;
uint32_t count;
char name[256];
if (!o->player(&country) && !o->state_count(&country, &count) && count &&
    !o->state_at(&country, 0, &state) && !o->state_owner(&state, &owner) &&
    owner.scope.id == country.scope.id &&
    !o->read(&state, "State.GetNameNoFormatting", name, sizeof(name))) {
    /* name 已复制到本地。此处也可将 &state 传给 o->eval_trigger。 */
}
```

| 对象 | `V3MF_SCRIPT_` 常量后缀 | 作用域类型值 | 验证过的 `read` 表达式 |
|---|---|---:|---|
| 国家 | `COUNTRY` | 5 | `Country.GetNameNoFormatting` |
| 州 | `STATE` | 76 | `State.GetNameNoFormatting` |
| 建筑 | `BUILDING` | 8 | `Building.GetNameNoFormatting` |
| 市场 | `MARKET` | 51 | `Market.GetNameNoFormatting` |
| 人物 | `CHARACTER` | 11 | `Character.GetFullName` |
| 利益集团 | `INTEREST_GROUP` | 44 | `InterestGroup.GetNameNoFormatting` |
| 人口群体 | `POP` | 63 | `Pop.GetNameNoIcon` |

- `next(type, &cursor, &ref)` 从 `uint32_t cursor = 0` 开始，按该类对象的数据库顺序跳过空槽。`V3MF_ENOTFOUND` 表示结束。游标和 `state_at` 的从零起算的行号都可能变化。按需限制每次查询量，尤其不要每帧遍历全部人口。
- `resolve(&scope, &ref)` 在当前战局中按类型和完整 ID 查找。`scope.reserved` 必须清零。有效 ID 含高 8 位代数，`0` 有效，`UINT32_MAX` 无效。类型未知、保留位非零或 ID 超范围返回 `V3MF_EARG`，没有匹配对象返回 `V3MF_ENOTFOUND`。从脚本回调复制的类型和 ID 只能作为同一战局的查询条件，换档或返回菜单必须清空。不同战局可能复用相同 ID。
- `read` 的首段必须与对象匹配，后续段沿用[数据表达式限制](#游戏数据绑定和战局面板)。返回本地化 UTF-8 文本，人物和人口等名称可包含提示框标记。对象引用过期、槽位已复用或州与所属国不再匹配时，相关操作可返回 `V3MF_OBJECT_ESTALE`（`-36`）。丢弃引用并从当前战局重新查询。
- `eval_trigger(&ref, text, &result, error, capacity)` 和 `run_effect(&ref, text, error, capacity)` 另需 `[script] enabled=1` 和 `script` 权限。选定对象作为解析和执行时的 `ROOT`。失败直接返回错误，不会改用玩家国家。先检查返回码，`V3MF_OK` 且 `result == 0` 才表示条件为假。仅使用适用于目标作用域的脚本。Effect 可以改变战局，框架无法撤销已经执行的写入。
- 权限不足或缺少有效的主线程回调时返回 `V3MF_EPERM`。对象检查沿用 `V3MF_DATA_*` 和重入保护，进入脚本执行后沿用 `V3MF_SCRIPT_*`。加载中应等候，联机时应停止调用。脚本错误缓冲区可能为空，务必检查数值返回码。

### 官方游戏对象检查器

[v3mf-inspector](../plugins/v3mf-inspector/inspector.c) 组合使用 `v3mf.panel.v1`、`v3mf.objects.v1`、`v3mf.data.v1` 和 `v3perf.session.v1`。适用 Steam Win64 `release/1.15.3` 的单机存档。插件只读取预设字段，不接收任意表达式，不执行 Trigger、Effect 或原版界面跳转。标准包未内置或预授权这个工具。

**安装到隔离环境**

1. 使用本分支的完整宿主。按[通用面板服务](#通用面板服务)的构建步骤，将循环中的 `examples/13_panel_c` 换成 `plugins/v3mf-inspector`。两个目录的 DLL 和回写了 SHA-256 的 `plugin.json` 分别放到测试安装的 `V3Performance/plugins/v3mf-overlay/` 与 `V3Performance/plugins/v3mf-inspector/`。插件依赖顺序由清单指定。v0.6.0 的宿主无法提供面板所需的调用者身份。
2. 在实际生效的 `framework.ini` 中合并 `[data]` 节并设置 `enabled=1`。用[管理器](../README.md#授权与解除隔离)核对摘要，为提供者授权 `gfx`，为检查器授权 `gui` 和 `data`。检查器使用面板绘制，无需设置 `[gui]` 或 `[content]`。重启后在 `v3mf.log` 核实两个插件均已加载。

**浏览和定位**

- 首次打开显示玩家概览。所属州列表用 `state_at` 取行，进入详情时按完整 ID 重新解析并验证归属。全局列表按数据库顺序跳过空槽，每页最多读取四个名称，额外探测一个对象以判断能否翻页。保留最近 32 页的返回位置，也能回到第一页。增删对象可能改变顺序，用“重新读取本页”更新。
- 在宿主命令接口调用 `v3inspect` 可打开玩家概览，调用 `v3inspect state 0x01000007` 可定位指定州。示例 ID 需替换为当前战局中的有效值。类型可用 `country`、`state`、`building`、`market`、`character`、`interest_group`、`pop`。支持十进制或带 `0x` 的十六进制，范围为 0 至 4294967294。保留代数高位。命令通过 V3MF 注册，游戏原生控制台不会自动识别。
- 同时安装[脚本错误分析插件](#游戏脚本错误分析中心) 1.3.0 和检查器 1.1.0，概览和详情末尾会显示“返回脚本错误分析”。两个插件互为可选工具，可独立安装。升级时按新摘要重新核对授权。检查器仍需单机存档和数据服务才能读取对象。
- 详情显示名称、完整 ID、作用域和名称取值表达式。国家附带州数，玩家国家另有 GDP 和人口。州附带所属国和基础设施。名称过长或缺失时仍能查看 ID。字段是游戏格式化后的文本，可能含本地化标记。勾选跟踪时建立新基准，之后按一秒间隔比较文本，同一次采样只显示首个变化的字段。取整后的值可能掩盖细微变化。
- “复制快照”在当前回调重新读取字段，复制首行定位命令及后续文本。复制会替换系统剪贴板内容。当前线程没有活动窗口时，尝试使用前台窗口。仅允许使用游戏进程自己的窗口，其他情况提示复制失败。面板缩略长文本时保留 UTF-8 边界，复制采用读取到的字段原文。换档、切换玩家、关闭窗口或对象失效会清空旧选择。即便新战局出现相同 ID，也需重新选择。

**实现和验证**

宿主命令可来自其他线程，只解析类型、ID 并记录战局代数。主线程每次只消费最新一条定位请求，在自己的回调中取得新引用。跨回调只保存查询条件、游标和文本副本。切页后丢弃旧行的点击事件。窗口可见且未跟踪时，每秒核验玩家及当前选择，不重新扫描列表或重复读取本地化字段。联机或无法确认单机状态时停止访问对象。

[离线测试](../tests/test_inspector.c) 随 `tools/v3mf_build.py --all --werror --no-update-manifest` 运行，模拟每次回调引用失效、稀疏列表、归属变化、命令排队、读到一半切档和剪贴板忙。剪贴板由测试替身接收。实机验收时请核对同一存档中概览与原版州面板的数据，检查暂停和五速下的刷新、近远景移动时窗口外的输入、中文长名称、复制后重新定位。隐藏窗口、切换玩家、返回菜单、换档后，确认旧对象与变化记录均已清除。离线测试无法验证真实存档的字段值、DPI 和输入焦点。

### 游戏脚本错误分析中心

[v3mf-script-errors](../plugins/v3mf-script-errors/script_errors.c) 是按需安装的游戏内诊断工具，解析器以 Win64 `release/1.15.3` 的日志格式为依据。通过 `v3mf.task.v1` 做文件读取与分析，通过 `v3mf.panel.v1` 显示文本副本。无需 `hook`、`script`、`exec` 或 `data`。插件不拦截游戏日志、不执行脚本、不修改存档。配置服务不可用时采用默认值。

**安装和使用**

1. 使用包含面板调用者身份接口的同版完整宿主，先在隔离安装中验证。按[通用面板服务](#通用面板服务)的构建步骤，把循环里的 `examples/13_panel_c` 换成 `plugins/v3mf-script-errors`。将每个 DLL 与回写哈希后的 `plugin.json` 放入各自目录 `V3Performance/plugins/v3mf-overlay/` 和 `V3Performance/plugins/v3mf-script-errors/`。如已有同版面板，只保留一份。用管理器核对来源及摘要，分别授予 `gfx` 和 `gui,config`。标准包的五个内置插件和默认授权保持原状。
2. 进入游戏后查看概览，选择分类 → 文件组 → 错误 → 详情。每页六项。也可从“按 Mod 候选查看”反查同一来源的文件。列表默认按次数排序，勾选后按最近读到的顺序排序。脚本行号取自正文，`[file.cpp:line]` 仅标识引擎来源。长文本可在详情翻段。用宿主命令 `v3errors` 重新打开概览，`v3errors status` 只输出落盘记录总数。
3. 先等历史追赶结束，再按全局、分类或单条标记已读。标记记录当时的累计次数。若已读 12 次后又出现 3 次，详情显示 15 次、未读 +3。只看新增时隐藏没有增长的条目。全局标记也包含其他页面。读档时保留历史，在收到战局重置信号后显示分界后的采集量。这个分界依据读取进度，无法还原积压日志写入时所属的存档。已读状态仅保留到进程退出。
4. 需要保存启动偏好时，退出后在实际生效的 `framework.ini` 合并以下选项。面板上的勾选只影响当前浏览，配置服务的设置变更会重新应用偏好。

   ```ini
   [cfg.v3mf-script-errors]
   refresh_ms=250
   only_new=0
   recent=0
   ```

**采集和计数**

- [日志读取器](../plugins/v3mf-script-errors/log_reader.c) 使用宿主的用户目录，支持 `-userdir`。首次从仍可用的 `error.5.log` 至 `error.1.log` 和活动 `error.log` 依次读入，可能包含历史启动记录。文件只读且共享读、写和删除，按文件身份、偏移和尾部校验识别改名、截断与重写。相同内容的不同文件分别计数。首批轮转已满、分段不连续、临时无法读取时会提示。已被覆盖的历史无法补回。
- 可见时默认每 250 毫秒请求读取，`refresh_ms` 支持 250 至 2000，步长 250。隐藏时每秒检查一次。有积压时缩短调度间隔，每批最多读 256 KiB 并做 256 次候选文件探测，串行使用一个后台任务。主线程不等待磁盘。半行保留到下一批，最新完整记录通常在收到下一条时间戳或一次静默轮询后确认。缺少 `Script location` 的脚本系统错误最多再等待四次静默轮询。异常长时间延迟的续行可能无法归并。
- [解析器](../plugins/v3mf-script-errors/error_parser.c) 用时间戳分隔多行记录。按引擎来源和规范化正文匹配，忽略时间戳及行首尾空白，保留键名、文件、脚本行号与有意义的数字。哈希相同时再比较原字段。本地化重复键另按两个文件归组，每个键仍有独立记录。无法分类的有效记录归入“其他”。源文本中的损坏 UTF-8 尽可能替换为 `U+FFFD` 并统计修复数。
- 分类列表、已读、跨启动基线和 `v3mf.errors.v1` 沿用落盘记录。`log_filter` 的摘要是累计值且正文可能截断，单列摘要条数，不能逐条加回原错误。错误存储和服务发布的数值快照合计限制在 32 MiB 以内，最多保留 32,768 条不同记录，单条正文上限为 16 KiB（含结尾零字节）。超限新条目另计，已有条目仍可累计。面板、任务临时缓冲区和播放集信息另计。

**过滤前计数**

- 在本分支的标准包中使用配套的 `V3TaskQueue.dll` 和 `V3ModFramework.dll`。由 `v3_simulation` 启用的原有 [log_filter](../../performance/diag/log_filter.cpp) 提供数据。插件不安装额外挂钩。独立宿主、旧版、入口校验失败、停用过滤或默认的 `record` 模式下，仍可使用落盘统计。
- 概览的“本次过滤前”对应本进程从挂钩生效起到采样时进入该入口的全部 `err(4)` 调用。包括锁外放行的豁免项，另列 `critical(5)`。抑制次数包括以摘要代替原文的调用。切换存档、日志轮转和 60 秒空闲窗口重置不清空计数。游戏在此入口之前自行跳过的事件无法观测。其他日志目标也可能经过同一入口，因此不能用全局总数减去日志条数推算抑制量。
- 详情只为本次活动日志中出现过的条目查询匹配值。使用引擎源文件名、引擎行号和规范化正文的两个 64 位指纹，忽略时间戳，合并来源及内容相同的不同 logger。只匹配参加去重的 `err(4)`，不含豁免消息。来源格式、编码修复、哈希冲突和分组容量可能影响匹配。未匹配时不推算。全局计数独立于匹配结果。
- [v3perf.log_filter.v1](../sdk/v3mf_log_filter.h) 为宿主保留服务。用 `v3perf_log_filter_get(api)` 获取，在 `V3PerfLogCounts.struct_size` 填入结构大小。调用 `read(NULL, &counts)` 取总量，或用 `v3perf_log_key` 构造查询键后读取对应的 `matches` 和 `matches_suppressed`。未就绪返回 `V3MF_ENOTFOUND`，写入繁忙返回 `V3MF_EBUSY`，后续轮询再查。无需跨模块传递正文或回调。

**源码预览和同路径覆盖**

- [来源解析](../plugins/v3mf-script-errors/mod_resolver.c) 按本次启动的 `content_load.json` 读取 `enabledMods`，以游戏的 `game/` 目录和最多 127 个不同的本地 Mod 目录为查找范围。读取 `.metadata/metadata.json` 获取显示名。每个文件保留所有已扫描的匹配来源。按 Mod 统计时一个来源对同一条错误只计一次，不同来源的次数可能重叠。
- 从错误详情进入“覆盖关系”，按播放集从后往前列出同路径副本，游戏目录排在最后。列表首项是该顺序下的优先候选。磁盘匹配无法证明游戏实际挂载了该 Mod。缺失或损坏的元数据、未扫描的根目录、替换声明会影响判断。遇到 `replace_path`、`replace_paths` 提示时核对声明范围。压缩包、独立挂载的 DLC、虚拟文件和同一对象在不同文件中的重复定义不在排序范围内。修改播放集或增删副本后重启，再核对来源。
- [源码预览](../plugins/v3mf-script-errors/source.c) 仅在点击后由后台读取。使用游戏目录白名单和已匹配的相对路径，拒绝网络路径、越界路径、重解析点、多硬链接和不一致的最终路径。只展示 `.txt`、`.gui`、`.yml`、`.gfx`、`.asset`、`.lua`、`.json` 的 UTF-8 文本。每个副本从头最多扫描 8 MiB，保留目标行及前后三行，单行最多 511 字节。支持 UTF-8 BOM、CRLF、LF 和 CR。点“重新读取当前副本”查看磁盘改动。超出范围、编码异常或文件已删除时清空旧内容并提示。
- “▶”标出日志所指的行。没有行号时展示文件开头。双文件错误按正文对应的文件定位，避免文件分组顺序改变后对错行。选择较早的副本时，面板同时读取优先候选的目标行，比较经过显示处理的两行文本。遇到截断时仅给出预览。磁盘内容可能已变更，相同行不能证明两个文件完全一致。

**事件和脚本符号搜索**

1. 在概览或详情进入“搜索事件和脚本符号”，手动点击“读取剪贴板中的单个符号并搜索”，或使用宿主命令 `v3errors find 1848.1`。支持 1 至 96 个 ASCII 字符，可含字母、数字、下划线、点、连字符和 `@`。只查名称或片段，不接受文件路径和正则表达式。能从未知条件、效果或事件 ID 提取名称时，详情会提供“查找定义”。
2. [搜索器](../plugins/v3mf-script-errors/symbols.c) 按需读取原版和本次播放集的本地目录，搜索 `events` 以及 `common` 下的 `scripted_triggers`、`scripted_effects`、`script_values`、`on_actions`、`scripted_lists`、`scripted_modifiers`、`scripted_guis`、`scripted_buttons`、`scripted_rules` 和 `scripted_progress_bars`。只识别 UTF-8 文本中未加引号的顶层赋值。事件名须含点。跳过注释、引号内文字和嵌套块。无法推断动态拼接、宏展开或运行时实际生效的定义。
3. 搜索不区分大小写，完整名称优先。同名定义按播放集倒序列出各副本，每页六项。点击结果查看具体文件和定义行。返回时保留结果页，点击“重新搜索当前磁盘副本”更新。查找期间返回或隐藏面板会停止后续扫描。
4. 单个后台任务最多迭代 96 步，累计读取到 512 KiB 后在文件边界让出，下一批继续。最大目录深度 8，单文件上限 8 MiB，单次最多检查 16,384 个文本文件、65,536 步和 256 MiB，保留 240 条结果。范围受限时缩小关键词，结合候选 Mod 手动核对。

**用 VS Code 定位**

在报错源码或定义预览中选择“用 VS Code 定位第 … 行”，核对程序及脚本的绝对路径后确认。无行号时明确打开第 1 行。[定位实现](../plugins/v3mf-script-errors/editor.c) 只调用本机 `Code.exe`，使用 `--reuse-window --goto` 传入一个含行号和第 1 列的文件参数。不会执行脚本、写入文件或通过 shell 解释路径。预览后文件被替换、内容时间或大小改变时，先重新读取。已发出请求仅说明 Windows 接受了进程创建请求，编辑器中的最终位置仍需核对。

默认查找 Windows 用户安装记录和用户级、系统级常规目录。其他安装方式可在启动游戏前设置 `V3MF_VSCODE_EXE`，填入本机固定磁盘上 `Code.exe` 的完整路径。指定无效路径时不会改用其他程序。不要填写 `code.cmd`、参数或含引号的命令行。确认页含本机路径，勿直接分享截图。

**排查建议和对象检查器**

[诊断规则](../plugins/v3mf-script-errors/diagnosis.c) 优先匹配具体错误短语，无法匹配时提供相应分类的检查步骤。建议仅供定位，不改动源码。必要时在副本上复现，核对前后文、作用域、依赖和覆盖顺序。

检查器 1.1.0 可用时，错误详情提供跳转。支持 `state id=0x01000007`、`country_id: 15`、`scope=76 id=52` 等含明确类型和完整 ID 的文本。仅接受检查器支持的七种类型。没有明确对象、对象有歧义、仅来自历史分段或只在上次战局重置前采集到时打开玩家概览。报错位置、国家标签、源码里的数字不会用作对象 ID。已积压的日志无法证明对象属于当前存档，跳转后还需核对名称和归属。

[工具间跳转](../plugins/diagnostic_link.h) 通过 `get_service_from` 按提供者查询 `v3mf.inspector.open.v1` 和 `v3mf.script-errors.resume.v1`。点击只传类型与数值 ID。检查器沿用单机、战局代数和对象有效性检查，在自己的主线程回调里读取对象。错误分析插件不取得对象引用、游戏数据或命令执行权限。服务缺失时仍可打开各自的面板。

**保存和比较跨启动基线**

1. 使用可比较的存档与测试步骤。等追赶完成，进入“跨启动对比”并选择“将本次活动日志设为基线”。再次确认后才会替换框架配置目录下的 `script-errors-baseline.v1`。取消操作保留旧文件。退出后可移除此文件以清除基线。
2. 下次启动后复现相同过程，点“刷新对比”。该页显示点击时的快照，优先列出新增问题，再列出复现问题和前后次数。点击条目可查看含历史记录的完整详情。上次有、本次尚未见到的问题按类型汇总。观察时间、播放集、日志过滤和脚本行号变化都可能影响结果，未再见不代表已修复。
3. [基线](../plugins/v3mf-script-errors/baseline.c) 只统计首次接入活动 `error.log` 时已有和之后采集的记录，包含接入后的正常轮转。启动时已有的历史分段只在概览统计。若游戏沿用上次活动日志，其原有内容仍会纳入。已读和战局重置不清空本次统计。存在采集缺口、无效或丢弃记录、未完成的日志行时会拒绝保存和比较。最后一条尚未确认时等一次静默轮询后重试。
4. 文件用 SHA-256 摘要匹配引擎来源和规范化正文，忽略时间戳，保留文件、行号和有意义的数字差异。只保存摘要、分类、次数、时间和格式校验字段。采用临时文件写入和替换，读取时验证长度、校验值和排序。基线留作本地对照，分享问题使用下方的脱敏报告。

**导出报告**

[脱敏导出](../plugins/v3mf-script-errors/report.c) 只在主动点击后写入框架配置目录 `reports/script-errors-*.md` 或 `.json`，使用新文件名，不覆盖旧报告。无论当前筛选如何，导出上次读取完成的全部已收录条目。已读进度、时间、版本、类型、行号、诊断代码和采集缺口使用固定字段。原始正文、脚本源码、用户路径、实际文件名和 Mod 名称均不进入报告。例如 `events/F1.txt`、`F1/M2` 表示事件文件 1 匹配到候选 Mod 2，可在本次运行的本地详情页核对。编号不能跨启动比较。分享前检查报告内容，勿附未经处理的日志或面板截图。

JSON 的 `log_filter` 单列本进程总数，每行的 `before_filter` 和 `suppressed` 为该条目的过滤前和抑制次数。不可用时用 `null`，Markdown 用短横线表示。各行独立采样，活动日志仍在增长时与总量可能有时间差。报告不包含匹配指纹、搜索内容、剪贴板和编辑器路径。

**验证方法**

[核心测试](../tests/test_script_errors.c) 和[面板测试](../tests/test_script_errors_panel.c) 随 `tools/v3mf_build.py --all --no-update-manifest --werror` 运行。用构造数据覆盖跨块中文、多行拼接、缺段与轮转、容量上限、已读竞态、失效按钮、长文本、路径限制和报告脱敏。实机验收请在隔离用户目录核对原始日志与面板，检查加载阶段、暂停、五速、切换存档、近远景镜头操作及其他覆盖层并用。按“日志记录”核对落盘条数，另核对本进程过滤前计数。停用插件并重启后确认没有新报告或额外文件写入。

Windows 的 `TMP` 可能包含 8.3 短目录名。预览、搜索和编辑器定位会比对预期路径与文件句柄返回的规范路径。两者写法不一致时会拒绝读取，请为游戏、Mod 和编辑器指定完整长路径。[测试目录](../tests/script_errors_fixture.h) 在创建样例前展开短目录名。在启用 8.3 别名的磁盘上，可将测试进程的 `TMP` 和 `TEMP` 分别设为同一目录的长路径和短路径，核对核心、面板、符号三项测试均通过。

[过滤器测试](../../performance/diag/log_filter_test.cpp) 用连续 10,005 次相同错误验证默认保留 5 次、抑制 10,000 次、输出 20 个累计摘要，并覆盖窗口重置和槽位复用。停用过滤器重启时预期仅保留日志读数。[符号与定位测试](../tests/test_script_symbols.c) 验证注释、嵌套、精确匹配、硬链接拒绝、中文路径传参及确认后替换文件。手动验收时对照 VS Code 状态栏的文件和行号，检查取消、编辑器缺失以及不同来源同名定义。

覆盖场景可准备两个 Mod 的同路径副本，在同一行写入不同的示例文本。对照优先候选与另一份文本，交换顺序后重启核对，再检查无行号、文件缩短和缺失时的提示。基线验收用两次启动各触发一条相同错误和一条不同错误，预期新增、复现、本次未见各一条。检查已读与旧轮转分段不影响对比。用[检查器测试](../tests/test_inspector.c)核对对象直达、联机拒绝和服务撤销。实际战局另验切档期间点击、检查器独立停用和双向跳转。

#### 错误摘要服务

[v3mf.errors.v1](../sdk/v3mf_errors.h) 由 `v3mf-script-errors` 自 1.2.0 起提供。第三方工具可在清单的 `optional_dependencies` 中列出该插件。只读查询和订阅无需额外能力。缺少提供者时可继续加载，工具应显示统计不可用。服务注册失败时原面板仍可工作。

1. 包含 `v3mf_errors.h`，在宿主回调内用 `v3mf_errors_get(api)` 按插件 ID 和服务名查找，检查空值。不要跨回调缓存返回的服务表。初始化 `V3MF_ErrorSummary` 的 `struct_size` 后调用 `summary`。首次发布前或写入期间可能返回 `V3MF_EBUSY`，稍后再试。
2. 使用本次摘要的 `revision` 调用 `read`。条目从 1 开始，容量为 1 至 64，步长固定为 `sizeof(V3MF_ErrorEntry)`。按实际返回数推进，越过末项返回 `V3MF_ENOTFOUND`。读到 `V3MF_EBUSY` 时丢弃这次已读各页，下一帧重新获取摘要。避免在主线程循环重试。版本号仅在提供者本次加载期间有效。
3. 用 `on_event` 订阅 `V3MF_EVENT_ERRORS_CHANGED`（`v3mf.errors.changed.v1`）。首次加载主动读一次。提供者在主线程合并变更，每 250 毫秒至多发一次空载荷通知，面板隐藏时也可收到。多次写入可能对应一次通知。其他插件也能发送同名事件，回调只需设置刷新标志，下一帧从指定提供者重读。不要解引用载荷或按通知次数计数。

| 字段 | 读数含义 |
|---|---|
| `source`、`records` | `V3MF_ERRORS_DISK` 表示来自日志。总次数含未收录的 `untracked`，过滤摘要另计入 `filter_summaries`。 |
| `distinct`、`unread`、`current`、`kinds` | 仅统计已收录条目。分别为去重条数、未读次数、本次活动日志次数、十类错误的分项统计。标记已读不减少总次数。 |
| `flags` | `WAITING` 等待日志，`CATCHING_UP` 追赶积压，`HISTORY_FULL` 首次轮转已满，`PARTIAL` 有缺段、无效或未收录记录，`PENDING` 有待确认的末行或记录。宏名带 `V3MF_ERRORS_` 前缀。 |
| `id`、`file_id`、`second_file_id`、`line` | 条目和文件使用本次加载内的编号，文件或行号未知时为 0。返回的是数值副本，不含原文、路径、Mod 名、源码或游戏对象指针。 |

可按[通用面板服务](#通用面板服务)的命令构建 [14_errors_c](../examples/14_errors_c/error_stats.c)，将循环中的示例目录改为 `examples/14_errors_c`。安装并核对该示例后运行 `errorstats`，对照面板上的总次数和未读次数。再标记已读，核对总次数保持不变。用[并发读取测试](../tests/test_errors_service.c)验证满容量分页、过期版本和快照一致性。

#### 管理器离线分析

退出游戏后，在管理器的“脚本错误”页选择日志目录或一份 `.log`，点击“离线分析”。可按类型筛选、翻页或双击条目查看本机原文。切换输入后请重新分析。“导出全部 · 脱敏”包含当前输入的所有已收录条目。文件使用本次分析的编号，原始文本和实际文件名只在本机查看。

命令行模式只需同目录的 [v3mf_manager.py](../tools/v3mf_manager.py) 和 [v3mf_error_log.py](../tools/v3mf_error_log.py)，无需启动游戏或加载 DLL。在 `src/framework/` 执行以下命令，输入参数三选一。省略时按管理器规则查找游戏用户目录。

```powershell
python -B -X utf8 tools/v3mf_manager.py script-errors --user-dir "<游戏用户目录>"
python -B -X utf8 tools/v3mf_manager.py script-errors --logs-dir "<日志目录>" --report "<新报告>.json"
python -B -X utf8 tools/v3mf_manager.py script-errors --log "<单份日志>.log" --format markdown --report "<新报告>.md"
```

- 默认输出脱敏 JSON 到标准输出。`--report` 同时创建新文件，已有文件不会被覆盖。分享前确认缺段、编码修复、无效和超限计数。请勿分享本机详情截图。
- 目录模式从最早可用的 `error.5.log` 至 `error.log` 依次读取，按引擎来源和规范化正文归并。离线模式按已关闭的文件处理，会确认末尾未换行的记录。读取中检测到改写或轮转时放弃结果。离线报告不推断游戏内已读进度、Mod 加载顺序或当前存档。
- 只选择普通本地文件，避免网络路径、链接和重解析点。输入合计上限为 64 MiB，正文上限 16 KiB，归并文本预算 24 MiB，最多收录 32,768 条不同错误。输入过大时可单独分析一个分段，分段间可能有重复条目。
- [离线测试](../tests/test_error_log.py)覆盖轮转、长记录、损坏编码、读中变更、报告脱敏和拒绝覆盖。与游戏内统计对照时，要使用同一组完整日志，等末条确认后再核对。避免把已过滤的重复次数或缺失的历史计入预期值。

### 启动事件与内容包

[启动配置与示例](../README.md#启用启动事件与内容包)适用于独立和内置宿主。`[startup] enabled=1` 开启只读启动通知。`[content] enabled=1` 同时开启通知和挂载服务。未指定 `[content] enabled` 时，模组设置开启或可加载插件已获 `content` 权限都会启用内容服务。显式设为 `0` 会关闭内容服务和设置菜单。两项均关闭时保留原有 `plugins_loaded`。无需开启 `[lifecycle]` 或扫描播放集。

在 `v3mf_plugin_load` 中用 `api->on_event` 订阅。脚本关键词按[启动阶段](#api-版本与启动阶段)在主线程注册。以下通知在 `plugins_loaded` 之后、主线程首次消息轮询时各分发至多一次，每个订阅者收到一份仅在回调内有效的 `V3MF_StartupEvent`。检查 `struct_size`，按 `sequence` 判断顺序。事件名和服务名均由宿主保留。

| 事件常量 | 事件名 | 可做的事 |
|---|---|---|
| `V3MF_EVENT_VFS_READY` | `vfs_ready` | 基础搜索路径已验证。可完成资源生成后申请挂载，或检查脚本关键词是否已注册。没有确认窗口时跳过本事件。 |
| `V3MF_EVENT_CONTENT_READY` | `content_ready` | 已关闭申请并完成本轮尝试。检查 `vfs_ready`、`requested`、`mounted`、`failed`，按 ID 查询各包。失败不会阻塞其他包。 |
| `V3MF_EVENT_FIRST_FRAME` | `first_frame` | 框架即将处理第一轮主线程任务和帧回调。此时可能尚未渲染首帧、加载世界或创建 GUI。 |

**申请内容包**　导出清单的能力字符串声明 `content`，需要自定义脚本时用 `content script`。`all` 和 `*` 也包含此权限。用 `V3MF_HAS(api, get_service)` 检查表长，再查询 `api->get_service(V3MF_CONTENT_SERVICE)`。服务名为 `v3mf.content.v1`，返回 `const V3MF_Content *`。检查非空、`struct_size` 和 `version == 1`。在入口或 `vfs_ready` 主线程回调中调用 `request_pack("example.content")`，宿主只接受 DLL 同级 `content_packs/example.content/`。示例见[完整代码](../examples/06_content_c/content_demo.c)。普通文件包直接写在全局列表即可，无需 DLL 或脚本服务。

声明 `V3MF_FLAG_EARLY_INIT` 且实际进入早期阶段时，可在加载入口所在的启动线程申请普通内容包。此时主线程尚未绑定，宿主只排队，不挂载。绑定后保留原有队列和撤销结果，后续申请只能在主线程进行。早期与常规申请共用包 ID 和配额，无需在 `v3mf.main_ready` 重复申请。菜单、扩展页面和战局面板仍在 `vfs_ready` 申请，勿提前用 `request_pack` 占用同一 ID。`v3mf.settings` 是宿主保留的包 ID。

- 包 ID 为 1 至 63 字节，允许 ASCII 字母、数字、点、下划线和短横线。不能以点或下划线开头，不能以点结尾。拒绝盘符、分隔符、路径跳转、缺失目录和包目录或其直接父目录上的重解析点。只加载可信目录。
- 最多接受 64 个包。全局 `packs` 最长 510 字节，按配置顺序先申请，再按插件实际申请顺序加入队列。同一 ID 忽略大小写，第一次成功申请保留。`V3MF_EEXIST` 表示重复，`V3MF_ENOTFOUND` 表示目录不可用，`V3MF_EPERM` 表示权限或线程不符，`V3MF_EBUSY` 表示窗口已关闭或结果尚不可用。
- `request_pack` 返回 0 只表示排队成功。已排队的插件在队列封闭前失败或回滚时撤回其申请。主动申请被拒应直接检查返回码。`failed` 统计配置拒绝与已排队但未挂载的项。`content_ready` 起可在主线程调用 `mounted(id)`，1 为已挂载，0 为未挂载。挂载成功也不能保证脚本解析成功。
- 每个目录挂到虚拟根，后挂载的同路径文件优先，随后游戏加载的 DLC 或播放集仍可覆盖。仅保证搜索路径顺序，各类游戏数据库的合并行为由引擎决定。已挂载资源可能被引擎持有，故障后不热卸载。停用或改序需要重启。内容可能影响校验和与玩法，未验证联机同步。

### 游戏生命周期事件

**会话重置**　使用[公开服务头文件](../sdk/v3mf_services.h)中的 `v3perf_session_get(api)` 查询可选服务 `v3perf.session.v1`。服务可用时，每次复用战局缓存前比对 `session_gen()`。切换会话后丢弃旧结果。服务不可用时停用依赖该校验的功能，勿推断为单机。

订阅 `V3MF_EVENT_SESSION_RESET`（`v3mf.session_reset`）可在主线程收到 `const V3SessionResetEventV1 *` 副本。检查 `struct_size` 后读取 `session_gen` 和 `reason`。载荷只在回调内有效。较新的会话可能覆盖尚未分发的旧通知，退出时也可能不再投递。不要等待通知来保证当前 tick 的数据有效。这里的 `session_gen` 与下方读档事件的 `generation` 独立。

**读档与保存**　普通插件在主线程入口查询生命周期服务，早期插件在 `V3MF_EVENT_MAIN_READY` 回调中查询。

按[启用说明](../README.md#启用游戏生命周期事件)配置后，检查 `V3MF_HAS(api, get_service)` 和 `V3MF_HAS(api, on_event)`，再用 `api->get_service(V3MF_LIFECYCLE_SERVICE)` 取得 `const V3MF_Lifecycle *`。检查指针、`struct_size` 和 `version == 1` 后再订阅。关闭开关、构建不匹配、入口冲突或使用离线测试宿主时，服务不可用。此时可像[完整 C 示例](../examples/05_lifecycle_c/lifecycle_demo.c)一样停用相关功能。服务名 `v3mf.lifecycle.v1` 和下表四个事件名由宿主保留，插件注册同名服务或主动发布这些事件会收到 `V3MF_EPERM`。

| `api->on_event` 使用的常量 | 事件名 | 记录时机 |
|---|---|---|
| `V3MF_EVENT_LOAD_TRANSITION_BEGIN` | `load_transition_begin` | 进入状态切换任务。`generation` 加一。 |
| `V3MF_EVENT_LOAD_TRANSITION` | `load_transition` | 离开同一任务，保留起始状态标签。 |
| `V3MF_EVENT_SAVE_BEGIN` | `save_begin` | 进入 `SaveGameState`，记录调用时的代数和原始格式字节。 |
| `V3MF_EVENT_SAVE_END` | `save_end` | 离开同一次保存调用。 |

回调中把 `data` 视为 `const V3MF_LifecycleEvent *`，先检查非空和 `struct_size >= sizeof(V3MF_LifecycleEvent)`。每个订阅者收到独立副本，只在回调期间有效。需要异步处理时自行复制。没有游戏对象指针、路径或文件名。

- **配对**。`sequence` 是进程内统一递增的发布序号。用 `operation_id` 匹配起止，值等于起始序号。嵌套或并发调用可能交错。`elapsed_us` 测量引擎调用耗时，开始和未完成记录为 0。
- **状态**。`status` 取 `V3MF_LIFECYCLE_BEGIN`（0，进入）、`RETURNED`（1，正常返回）、`UNWOUND`（2，异常展开）、`INCOMPLETE`（3，正常关闭时已发出开始但未观察到结束），后三项共用 `V3MF_LIFECYCLE_` 前缀。正常返回不能证明世界已经可访问、保存已落盘或玩家没有取消。异常仍按引擎原有路径传播。
- **代数**。`generation()` 返回最近一次已分发的切换开始代数。保存起止沿用保存开始时的值。新开与读档都可能是 `Empty` 到 `Game`，退出也可能是 `Game` 到 `Empty`。标签缺失时两字段为空。不要据此判定存档身份或菜单状态。`save_format` 对切换事件为 `UINT32_MAX`，保存时保留原始数值。
- **线程**。`source_thread_id` 标识引擎调用线程。宿主在主线程轮询消息时按顺序投递，两条记录可能在同一轮到达。插件无法在回调里阻止操作。不要等待另一条事件或依赖开始回调来保证旧游戏指针仍有效。主线程正常退出时会在 `process_exit` 前尝试清空队列，强制结束和非主线程退出不保证尾部通知。
- **积压**。队列为 64 次操作各预留起止两条记录。容量用尽时整对略过，游戏继续执行。`dropped_operations()` 返回累计略过的操作数，主线程也会记录告警。如果计数增加，清空依赖完整时间线的缓存，避免把缺失的切换当作仍在原战局。

### 游戏脚本扩展

[脚本服务](../sdk/v3mf_script.h)使用 `v3mf.script.v1`。支持 Windows x64 Steam 版 1.15.3，默认关闭。单机测试时按[框架说明](../README.md#启用游戏脚本扩展)开启，并在插件的 `V3MF_PLUGIN_MANIFEST_EX` 能力字符串中写入 `"script"`。如果还需要 Hook，写入 `"hook script"`。默认基础模板不申请受控接口权限。启用此项前复核已有插件的声明，`all` 和 `*` 也包含脚本权限。只给可信插件开启。不要发布依赖此服务的联机玩法。

[完整 C 示例](../examples/04_script_c/script_demo.c)同时演示注册和调用。C++ 也可以直接包含 `v3mf_script.h`。脚本服务 ABI 仍为 v1，宿主 API v2 沿用原有插件入口。

1. 在 `v3mf_plugin_load` 里调用 `v3mf_script_get(api)`。宿主较旧、未启用、版本或机器码不符、调用方未获授权时返回 `NULL`。表指针不能把权限转给其他插件。宿主只接受带插件归属的调用，插件自己创建的线程要通过 `run_on_main` 投递。
2. 在加载时用 `register_trigger` 和 `register_effect` 登记名字、回调和用户数据。名字匹配 `v3mf_[a-z0-9_]+`，最长 63 字节。两类共用名字空间，每个插件最多 32 个，宿主本轮最多接收 128 个。函数必须位于调用插件自身。返回 `V3MF_OK` 代表已排队。所有插件初始化结束后宿主才向游戏注册，在 `plugins_loaded` 或首帧用 `is_registered(name)` 逐项确认。初始化失败的插件不会发布关键词。
3. 游戏脚本可直接使用这些名字。值由引擎按字符串读取。`trigger` 返回非零表示条件成立，`effect` 回调没有返回值。`scope` 是本次回调的作用域类型和标识，`value` 是本次调用借用的 UTF-8 文本。需要保留时复制内容，不缓存游戏指针。回调可能运行在模拟工作线程，保持 Trigger 只读，不阻塞、不做磁盘 I/O、不递归调用执行器。插件失效时已发布的关键词留到进程退出，Effect 不再执行，Trigger 返回假。单个关键词回调异常会停用该关键词。
4. 需要从原生代码调用游戏脚本时，用 `eval_trigger_text` 求值或 `run_effect_text` 执行。只在主线程、稳定的单机战局内调用，这两个入口仍以当前玩家国家为根。要指定其他对象，使用[对象服务](#游戏对象和显式脚本作用域)。文本最长 32,768 字节。服务不会自动执行 Mod 文件，也不负责挂载内容包。普通 Mod 仍由游戏启动器加载，`native/` 放 DLL。

```txt
if = {
    limit = { v3mf_example_country = yes }
    v3mf_example_note = ready
}
```

| 返回值 | 调用方处理 |
|---|---|
| `V3MF_OK` | Trigger 另读 `result` 的 0 或 1。Effect 表示执行器已返回，检查预期行为和游戏 `error.log`。实测未知 Effect 可能只写入游戏日志。 |
| `V3MF_EARG`、`V3MF_EEXIST`、`V3MF_EQUOTA` | 检查参数、关键词长度、重复名称和配额。 |
| `V3MF_SCRIPT_ELATE` | 已错过注册窗口。改在宿主启动时注册并重启，勿重跑引擎初始化。 |
| `V3MF_SCRIPT_ESTATE`、`V3MF_EBUSY` | 当前没有稳定的玩家国家，或执行器、随机数作用域正忙。推迟到后续帧，避免循环等待。 |
| `V3MF_SCRIPT_ETHREAD`、`V3MF_EPERM`、`V3MF_SCRIPT_EMP` | 检查主线程、插件权限和联机状态。联机直接停用。 |
| `V3MF_SCRIPT_EPARSE` | 检查错误缓冲区、引号和花括号。不要把解析失败当成条件为假。 |
| `V3MF_SCRIPT_EFAULT`、`V3MF_SCRIPT_EOFF` | 本次执行器故障或已停用。查看 `v3mf.log`，重启前不要继续调用。 |

**验证。** [离线测试](../tests/test_script.c)检查登记、同名拒绝、未授权访问、作用域、回调异常与清理。设置 `V3MF_VIC3_EXE` 后还会只读映射本机游戏并检查入口签名与虚表。离线测试不执行游戏代码。实机用[示例](../examples/04_script_c/script_demo.c)确认触发器结果、Effect 回调和日志。会修改游戏状态的插件必须单独验证存档与模拟结果，框架不能撤销已经执行的游戏效果。

## 5. 离线检查游戏文件

运行框架测试前，可将 `V3MF_VIC3_EXE` 指向本机安装的 `victoria3.exe`。未设置时，测试套件会跳过游戏文件检查。离线校验能验证指定版本的文件与插件定位条件，游戏运行时的行为仍需单独测试。

下面的测试程序使用 [v3mf_testkit.h](../sdk/v3mf_testkit.h) 只读映射游戏文件。将它与插件代码一起编译，运行时用第一个参数传入游戏可执行文件的实际路径。

```c
#include "v3mf_testkit.h"

extern int v3mf_plugin_load(const V3MF_API *api);

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    const V3MF_API *api = v3mf_testkit_open_exe(argv[1], 0);
    if (!api) return 1;
    int rc = v3mf_plugin_load(api);
    v3mf_testkit_close();
    return rc;
}
```
