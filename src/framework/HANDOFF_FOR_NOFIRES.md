# V3ModFramework — 技术架构与协同交接说明（Handoff Notes for NoFires）

> **历史交接记录**　下文保留 v0.5.4 时期的独立框架、链式安装和测试数据。自 v0.5.5 起，仓库根目录的 `build.ps1` 统一构建标准包。下文的相对路径和命令均以 `src/framework/`（独立源码包的根目录）为基准。当前用法见[框架说明](README.md)。

本文档概述 `V3ModFramework`（针对《维多利亚 3》`1.15.3` Win64，参考 `Victoria3NativeLoader` 与 `v3x`，以 `V3Performance v0.5.4` 为共存基座）的核心底层契约、防冲突设计与复现验证命令。

---

## 1. 许可证与代码纯净度（Clean-Room Guarantee）

- 全仓核心宿主（`src/`）、稳定 C11 ABI 与 C++20 封装（`include/`）、Header-Only SDK（`sdk/`）、构建与管理脚手架（`tools/`）、示例与测试套件（`examples/`、`tests/`）均为 **100% Clean-Room 独立编写，采用标准 MIT License**。
- 唯一的第三方代码为 `third_party/minhook`（上游原版 `TsudaKageyu/minhook`，BSD 2-Clause License，保留原始 `LICENSE.txt`）。
- **零 GPL / 零 Apache-2.0 / 零外部传染条款**：你可以自由将本工程保留为独立 MIT 配套仓库、改名，或直接合并入你自己的许可证体系（包括 `MITNC-1.1`）。

---

## 2. 与 `V3Performance v0.5.4` 的底层零冲突共存设计

针对 `V3Performance v0.5.4` 的 `native/bootstrap/version.cpp`、`version_chain.hpp` 与 `Play.exe` 自动更新机制，做了 4 项专门对齐：

1. **构建分离双二进制（消除 `version_chain` 覆盖开销）**：
   - `dist/v3mod_framework.dll`（`-DV3MF_BUILD_VERSION_PROXY=0`）：**不导出**任何 `version.dll` 符号，仅导出 `v3mf_get_api` 与 `v3mf_host_init_sync`。当通过 `binaries\V3Performance\chain_dll.txt` 被 `v3::chain::prepare` 加载时，直接触发 `V3Performance` 的 `chain_loaded_no_overrides` 快速路径，使全部 17 个版本 API 零 TLS 开销直通 `V3Performance` 预解析的 `System32\version.dll`。
   - `dist/version.dll`（`-DV3MF_BUILD_VERSION_PROXY=1`）：供未安装 `V3Performance` 的环境独立使用，导出全部 17 个 `version.dll` 符号（`InitOnceExecuteOnce` 解析 `%SystemRoot%\System32\version.dll`，进出严格保护 `GetLastError()`/`SetLastError()`，并支持通过 `V3ModFramework\framework.ini` `[chain] next_dll`、`chain_dll.txt` 或 `version_orig.dll` 做带 TLS 防重入守卫的二级转发）。
2. **满足 `LOAD_LIBRARY_SEARCH_SYSTEM32` 单文件约束**：
   - `V3Performance` `version_chain.hpp` 使用 `LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)` 加载伙伴 DLL。`v3mod_framework.dll`（及所有插件模板）静态消除一切 `libgcc`/`libstdc++`/`libwinpthread` 依赖，PE 导入表仅含 `KERNEL32.dll` 与系统 UCRT `api-ms-win-crt-*`（每次构建由 `v3mf_build.py` 的纯 Python PE 解析器强制校验）。
3. **根除双 MinHook 并发 `SuspendThread` 死锁 & 统一主线程加载**：
   - `V3Performance` 在 `StartChain` 加载伙伴 DLL 后立即进入 `StartPerformance -> V3StartTasks` 批量调用 `MH_EnableHook`（`Toolhelp32` + `SuspendThread`）。
   - 为彻底避免两个独立 MinHook 实例在后台线程并发枚举并互相 `SuspendThread` 引发死锁，`v3mod_framework.dll` 在 `DllMain(DLL_PROCESS_ATTACH)` 中**不创建后台抢跑挂钩线程、不在 Loader Lock 内做文件 I/O 或 `LoadLibrary`**，仅执行无 `SuspendThread` 的**单指针原子 IAT 替换**（主模块 `USER32.dll!PeekMessageW`，带完整 PE `SizeOfImage` RVA 边界校验）。
   - 当游戏主线程首次进入 `PeekMessageW` 时（此时已离开 Loader Lock，且已越过 `V3Performance` 的 `GetCommandLineW` 5s `g_tasks_ready_event` 同步屏障，`V3StartTasks` 已全部装钩完毕），通过 `InitOnceExecuteOnce` 在**真正的游戏主线程**初始化本框架的 MinHook 与插件生命周期。
4. **零触碰 `Play.exe` 9 文件白名单**：
   - 共存安装器仅写入 `binaries\v3mod_framework.dll`、`binaries\V3ModFramework\` 与 `binaries\V3Performance\chain_dll.txt`，与 `Play.exe` 后台自动更新替换的 9 个白名单文件零交集。

---

## 3. 核心宿主与 SDK 关键技术特性

- **W^X 永久 Trampoline 池与纯 SSE2 Win64 `v3mf_safe_thunk`（`src/safe_hook.c`）**：
  - 数据槽位页（`PAGE_READWRITE`）与 16 字节跳转存根页（生成后切 `PAGE_EXECUTE_READ`，满足 W^X）严格分离。
  - `v3mf_safe_thunk` 含完整 `.seh_proc` / `.seh_stackalloc 0x358` / `.seh_endprologue` 展开信息，纯 SSE2（零 `-mavx` 全局污染，避免非 AVX 指令集隐患）保存 16 个整数参数槽（`RCX, RDX, R8, R9` + 12 个栈槽）、`XMM0..XMM5`、`RAX/R10/R11`，支持同一引擎函数最多 8 个订阅者（`pre` 正序、`post` 逆序、独立 `scratch[2]`、`skip_original` 短路）。
  - **永不运行时 `MH_RemoveHook`**：一旦目标函数首次 `MH_CreateHook` + `MH_EnableHook` 成功，卸载（`unhook`）或异常回滚仅执行 `MH_DisableHook` 而永久保留 Trampoline 与槽位（后续复挂同一地址直接复用），彻底杜绝在途线程或 `hook_pre` SEH 故障同步回滚时的 Trampoline Use-After-Free。
- **加载前离线 PE64 安全预检与防 TOCTOU（`src/pe_inspect.c`）**：
  - 在 `LoadLibraryW` 之前以 `CreateFileW(..., FILE_SHARE_READ)` 持有文件句柄直至映射结束，直接在磁盘字节流中有界解析 PE64 导出表与编译期静态 `v3mf_plugin_manifest`、计算标量 FIPS 180-4 SHA-256、校验 `min_api_version` 与 `game_builds`（支持 `release/1.15.3`、`release/1.15*`、`<TimeDateStamp>-<SizeOfImage>` 如 `1.15.3` 的 `6b0d428d-612f000`）；不合规 DLL 绝不映射进进程。
- **双通道发现 + Kahn DAG 拓扑排序 + 帧级 SEH 回滚（`src/host_core.c`）**：
  - 自动扫描 `binaries\V3ModFramework\plugins\` 与 `<userdir>\content_load.json` 中已启用 Paradox Mod 的 `<mod>\native\`（完整支持 UTF-8 中文路径与 `\uXXXX` 代理对转义）；
  - 执行 Kahn 拓扑排序（自动隔离缺失依赖与循环依赖），兼容 `V3NL_PluginInit(NULL)` 旧插件 ABI；
  - 使用 `-fms-extensions` 原生帧级 `__try / __except` 包裹全部插件入口与回调（严禁 VEH 内裸 `longjmp`），插件初始化失败或运行期硬件异常时按 `HMODULE` 归属自动回滚其名下全部钩子、内存补丁（逆序还原原始字节）、控制台命令、帧回调、事件与跨插件服务，并配合 `.crash_guard` 防止启动闪退死循环。
- **离线真机测试套件（`sdk/v3mf_testkit.h`）**：
  - 按 PE Section `VirtualAddress` 只读映射真实 `victoria3.exe`（`PAGE_READONLY`），提供 `.text` IDA 特征码、`.rdata/.data` 精确字符串、RIP-relative XREF 及 `.pdata`（含 `UNW_FLAG_CHAININFO` 链式展开）函数起点反推，毫秒级离线验证插件锚点。

---

## 4. 一键构建与 185 项自动化测试复现

无需安装 Visual Studio（自动拉取便携 Zig Clang 至 `.local/py_zig`，亦提供 `CMakeLists.txt` 兼容 Clang/MSVC）：

```powershell
# 首次在新机器上自动准备便携 Zig Clang 并执行全量 -Werror 构建、PE 导入/导出门禁与 5 套测试矩阵
python tools/v3mf_build.py --bootstrap-zig --all --werror

# 一键打包生成 release_out/ 下的 Runtime ZIP、Source+SDK ZIP 与 SHA256SUMS.txt
python tools/make_release.py
```
