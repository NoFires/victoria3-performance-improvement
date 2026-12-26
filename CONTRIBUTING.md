# 贡献指南（Contributing to V3 Performance）

欢迎为 **V3 Performance**（《维多利亚 3》`1.15.3` Windows x64 运行时性能优化项目）提交代码、逆向分析、测试或文档改进。在动手修改前，请务必阅读以下开发铁律、构建测试流程与技术文档。

---

## 一、四项开发铁律（Iron Laws）

1. **绝不删 3D 模型、绝不降画质**
   - 必须完整保留陆军兵模、海军舰队与 1.15 模块化舰船挂件、城市建筑、地形与原版纹理流预算。
   - 任何渲染侧优化都只能跳过不可见实体或冗余重算，且在镜头拉近、视角移动或玩家操作时当帧即时恢复。
2. **零玩法改动、零原文件修改**
   - 所有优化均仅在运行时内存中生效，禁止修改磁盘上的 `victoria3.exe`、`.gui`、`.txt`、`defines` 或玩家存档。
   - 禁止通过篡改游戏规则、跳过合法 AI/经济计算或修改随机数序列换取帧率。
3. **零模拟确定性漂移与联机安全**
   - 生产优化合入默认配置前，必须在标准化 120 天基准场景中证明 `same_simulation = TRUE` 且报错零增减（`added_errors == 0`、`removed_errors == 0`）。
   - 未经真实双端联机零 OOS 验证的模拟快路径，必须检查多人联机标志 `[base + 0x5c9d578] == 0`，进入联机时自动无损回退原版。
4. **严格 24 字节 PE 签名校验与零隐私泄漏**
   - 每个 MinHook 挂钩点启用前必须校验精确的入口/调用点机器码签名（推荐 24 字节），签名不符或挂载部分失败时必须完整回滚并安全回退原版，绝不猜测偏移。
   - **禁止提交任何本机隐私或环境路径**：源码、测试、注释、文档与日志模板中一律不得出现个人用户名、个人绝对盘符路径、本机工具安装目录、原始 SteamID 或 `.local/` 运行归档路径；示例路径统一使用 `<Victoria 3>\binaries\`、`<path-to-python>`、`%TEMP%` 等通用占位符。

---

## 二、开发环境与构建测试

### 环境要求

- **操作系统**：Windows x64（Windows 10 / 11）
- **C++ 工具链**：MSYS2 UCRT64（`g++` 13+，支持 C++20）
- **脚本环境**：PowerShell 7+（或 Windows PowerShell 5.1）与 Python 3.10+（运行 Python 单元测试与基准工具需安装 `psutil`）

`build.ps1` 会按 `-Toolchain` 参数、`$env:V3_TOOLCHAIN`、`.local/toolchain.txt`、`PATH` 与默认 `C:\msys64\ucrt64\bin` 依次自动定位 UCRT64 工具链，请勿在提交文件中硬编码工具链路径。

### 常用命令

```powershell
# 1. 构建生产 Release 版并自动运行全部 27 项离线 C++ 单元测试
./build.ps1

# 2. 构建剖析探针版（-DV3_PROFILE）并自动运行全部 28 项离线 C++ 单元测试
./build.ps1 -TaskTiming

# 3. 运行全部 13 项 Python 单元测试
python -B -m unittest test_v3 native.test_extract_pops

# 4. 部署到本地游戏目录 / 彻底卸载（切勿在 victoria3.exe 运行期间执行！）
./deploy.ps1 -GameDir '<Victoria 3>\binaries'
./deploy.ps1 -Uninstall
```

> [!WARNING]
> **切勿在 `victoria3.exe` 进程运行时执行 `./deploy.ps1` 或覆盖 `<Victoria 3>\binaries\` 下的任何 DLL。** 日常开发与单元测试应完全离线完成，待确认无游戏进程后再部署实机测试。

---

## 三、新增一项引擎优化的标准流程

1. **只读 PE 逆向与合约取证**
   - 面向 Steam Windows x64 `1.15.3`（`victoria3.exe` `100,431,480` 字节，SHA-256 `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`，基址 `0x140000000`）。
   - 逐指令核实目标函数的完整 Win64 ABI（尤其第 5/6+ 个栈参数、XMM 参数/返回值、结构偏移与锁顺序），并确认不会与现有 27 项生产模块、`native/diag/mp_gui_diag.cpp` 或 `native/profiling/wall_profile.cpp` 产生 MinHook 双重挂钩冲突。
2. **注册特性位与互斥校验**
   - 在 [native/scheduling/features.hpp](native/scheduling/features.hpp) 中分配独立特性位（切勿复用已退役位号 `47, 48, 51, 56, 57, 59`），并在 `v3::feature::valid(uint64_t mode)` 中显式声明依赖与互斥约束。
   - 在 [native/scheduling/queue_test.cpp](native/scheduling/queue_test.cpp) 补充 `static_assert`，确保 Release 与 `-DV3_PROFILE` 两种构建下均通过编译校验。
3. **零堆分配热路径实现与离线单测**
   - 将纯逻辑/索引/状态机抽离到无 Win32 依赖的头文件，热路径禁止堆分配且所有异常/越界/重入情况均回退原函数。
   - 编写独立的 `native/<subsystem>/<feature>_test.cpp`，覆盖边界条件、回退路径、联机标志旁路与多线程并发安全，并将其接入 [build.ps1](build.ps1) 的自动编译与运行列表。
   - 确保编译选项 `-std=c++20 -O3 -Wall -Wextra -Werror` 零警告。
4. **标准化 120 天实机 A/B 与确定性核验**
   - 先使用 `V3PERF_TASK_TEST` 单独隔离验证新特性位，采用项目统一口径（跳过首月预热、连续测量 120 个游戏日）对比原版与当前默认组合的耗时、CPU 周期、`same_simulation` 哈希与日志报错增减。
   - 无明确净收益或引入确定性差异的实验方案一律不晋升至 `feature::player`。
5. **晋升默认配置与同步更新**
   - 确认稳定正收益与 100% 确定性一致后，将新位加入 `feature::player`，同步更新 [v3.py](v3.py)（`TASK_MODE`）、[native/scheduling/queue_test.cpp](native/scheduling/queue_test.cpp)、[compare.py](compare.py) / [test_v3.py](test_v3.py)（保持历史 CSV 列数向后兼容），并补充 [README.md](README.md)、[RESULTS.md](RESULTS.md) 与 [CHANGELOG.md](CHANGELOG.md)。

---

## 四、核心技术文档与目录约定

### 目录职责约定（`docs/` vs `.local/`）

- **`docs/`（入库维护）**：统一沉淀与更新项目公开知识，包括模块架构、逆向 RVA / 偏移 / ABI / 锁顺序记录、已否决路线与避坑清单，以及后续阶段路线图与 Gate-1 技术契约；**所有内容必须严格脱敏，禁止包含任何本机路径或个人隐私**。
- **`.local/`（本地忽略）**：仅用于存放本地测试存档、实机压测原始日志、临时构建中间产物与本机工具链配置（已由 `.gitignore` 忽略，永不提交入库）。

### 文档索引

- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)**：模块加载链、27 项生产特性位清单、已淘汰实验复盘、诊断系统设计与测试矩阵。
- **[docs/ENGINE_RE_NOTES.md](docs/ENGINE_RE_NOTES.md)**：Victoria 3 `1.15.3` 已验证 RVA / 偏移 / ABI / 锁顺序、踩坑记录与基准测试方法。
- **[docs/ROADMAP_SPECS.md](docs/ROADMAP_SPECS.md)**：已完成 PE 复核的后续优化与联机阶段设计蓝图（`W8-INV-SCORE`、联机 `M2` / `M3A` / `M3B` 与交互式 GUI 压力测试）。
- **[RESULTS.md](RESULTS.md)**：统一 5 × 120 天实测基准、100 年长程验证与历史单点隔离数据。

---

## 五、提交前检查与许可协议

提交 Pull Request 前，请确认：
- `./build.ps1`、`./build.ps1 -TaskTiming` 与 `python -B -m unittest test_v3 native.test_extract_pops` 全部通过；
- 不包含任何 `.local/`、`dist/`、构建产物、临时存档或本机个人路径；
- 变更已同步更新相关文档或测试。

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](LICENSE)。提交贡献即表示同意您的代码按该项目许可条款发布；`third_party/minhook` 维持原有 BSD-2-Clause 许可不变。
