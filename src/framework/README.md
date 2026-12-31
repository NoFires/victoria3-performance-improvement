# V3ModFramework 原生 Mod 框架

自 v0.5.5 起，V3Performance 标准包同时提供性能优化和原生 Mod 框架，适用于 Steam 版《维多利亚 3》1.15.3（Windows x64）。玩家按[标准版安装指南](https://github.com/NoFires/victoria3-performance-improvement#安装与使用)安装一次即可，无需另装框架、运行管理器或配置 `chain_dll.txt`。

## 安装方式

| 使用场景 | 加载方式 |
| --- | --- |
| V3Performance 标准包 | 通过 `binaries\V3Performance\Play.exe` 或已配置的 Steam 启动项启动。性能模块就绪后加载同目录的 `V3ModFramework.dll`。 |
| 独立框架 | 未安装 V3Performance 时，可用独立管理器安装框架自己的 `binaries\version.dll`。该模式只提供框架功能。 |
| v0.5.4 旧版链式安装 | 通过 `binaries\V3Performance\chain_dll.txt` 加载 `binaries\v3mod_framework.dll`。保留此方式供已有安装使用。 |

从 v0.5.4 自动升级后，请确认 `binaries\V3Performance\V3ModFramework.dll` 存在。旧更新器只更新原有文件，缺少框架时请手动安装完整标准包。已有第三方 `version.dll` 时，请先按安装指南处理，避免覆盖。

## 安装插件

只安装可信来源的 DLL。内置框架默认加载 `binaries\V3Performance\plugins\` 中的兼容插件，也兼容旧目录 `binaries\V3ModFramework\plugins\`。全局插件不随播放集切换。

若希望插件随播放集启停，请将插件放进对应 Mod 的 `native\` 子目录。内置版默认关闭此项。要开启扫描，请在 `binaries\V3ModFramework\framework.ini` 中设置下列选项，重启游戏后生效。

```ini
[discovery]
scan_enabled_mods=1
```

此选项适用于播放集中所有已启用的 Mod。独立版和旧链式版默认开启扫描，可将值改为 `0` 关闭。框架日志位于 `binaries\V3ModFramework\v3mf.log`。如需停用内置框架，可在启动游戏的环境中设置 `V3PERF_MOD_FRAMEWORK=0`。

## 构建与开发

### 构建完整补丁

在仓库根目录执行 `./build.ps1`。脚本统一构建性能模块和框架，标准包位于仓库根目录的 `dist/`。环境要求和测试步骤见[贡献指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/CONTRIBUTING.md)。

### 单独开发框架或插件

从仓库根目录执行 `Set-Location src/framework`。使用独立源码与 SDK 压缩包时，进入包含 `include/` 和 `tools/` 的目录。以下命令均在此目录执行。

```powershell
# 构建宿主与示例并运行测试，保留示例清单中的原有哈希
python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --all --no-update-manifest --werror
```

单独构建生成的 `dist/version.dll` 和 `dist/v3mod_framework.dll` 供独立版与旧版链式安装使用。不要用它们覆盖标准包。仅构建宿主时，将 `--all` 换成 `--host`。

链式加载和异常回滚测试会临时编译插件。使用 Zig 时，测试插件和宿主都要指定 `-target x86_64-windows-gnu`，以复用编译缓存。回滚测试应同时显示子进程 `9/9` 和主进程 `54/54` 通过。

### 创建 C++ 插件

在仓库的 `src/framework/` 目录或独立 SDK 根目录执行下列命令。第一条生成示例项目，第二条编译插件并将 DLL 的 SHA-256 写入 `native/plugin.json`。请使用新的项目名，避免覆盖已有源码。

```powershell
python -B -X utf8 tools/v3mf_manager.py new-mod my_first_mod --out .local/mods --lang cpp --with-paradox-mod
python -B -X utf8 tools/v3mf_build.py --bootstrap-zig --plugin .local/mods/my_first_mod
```

编译结果位于 `.local/mods/my_first_mod/native/`。要单独测试这个插件，把其中的 `my_first_mod.dll` 和 `plugin.json` 一起复制到 `binaries\V3Performance\plugins\my_first_mod\`，重启游戏。打开 `binaries\V3ModFramework\v3mf.log`，查找包含插件 ID 的 `loaded plugin` 记录。

如果要随 Mod 分发，请按[安装插件](#安装插件)一节启用扫描。测试播放集开关前先移走全局副本，同一 ID 的全局插件优先。API 与测试示例见[插件开发者指南](docs/PLUGIN_DEVELOPER_GUIDE.md)。

## 可选原生插件与研究工具链

仓库在 `src/framework/` 下附带了独立的单机原生 AI 插件源码与配套离线蒸馏工具链（**不打入 `V3Performance` 默认 10 文件发布包**，默认安装性能补丁不会改变任何原版玩法与模拟规则）：

- **[`plugins/v3_hist_smart_ai/`](plugins/v3_hist_smart_ai/README.md)**（Victoria 3 Historical & Smart AI `v0.5.0`）：面向 `1.15.3` 的单机 C++20 原生 AI 经济规划、生产方式（PM）防断链门控与 24 棵定长残差 GBDT 内联推理插件，与 `V3Performance v0.5.5` 零冲突共存（联机自动旁路，零外部 DLL 依赖）。编译、两种挂载方式与控制台命令见[插件说明](plugins/v3_hist_smart_ai/README.md)，完整评测记录见[实验账本](plugins/v3_hist_smart_ai/EXPERIMENT_LOG.md)。
- **`trainer/`**：纯 Python + NumPy 离线五大病灶遥测诊断器（`telemetry_analyzer.py`）、CMA-ES / 坐标搜索 `.ini` 超参优化器（`hyperparam_optimizer.py`）、反事实优势加权 MLP/GBDT 蒸馏导出器（`distill_mlp_gbdt.py`）与端到端测试（`test_trainer_pipeline.py`）。二进制权重契约见 [`V3AI` v1 权重格式说明](trainer/weights_format.md)。

## 源码目录

```text
src/framework/
├── include/       # C 接口 v3mf.h 和 C++ 封装 v3mf.hpp
├── sdk/           # 定位、配置、内存读取与离线测试工具
├── src/           # 框架宿主、插件发现、加载与回滚
├── tools/         # 构建、管理器和独立打包脚本
├── examples/      # C 插件与带 C++ 插件的 Paradox Mod
├── plugins/       # 可选独立原生插件源码（如 v3_hist_smart_ai，不进默认标准包）
├── trainer/       # 可选 AI 遥测诊断、超参优化与紧凑二进制权重蒸馏工具链
├── tests/         # 接口、加载顺序、回滚与游戏文件检查
├── third_party/   # 框架独立构建所需的依赖
└── docs/          # 插件开发者指南
```

框架设计参考了 [v3x](https://github.com/kleeedolinux/v3x) 和 [Victoria3NativeLoader](https://github.com/JGorbachof/Victoria3NativeLoader)。旧版设计见[交接记录](HANDOFF_FOR_NOFIRES.md)。
