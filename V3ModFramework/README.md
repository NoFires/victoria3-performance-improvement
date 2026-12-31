# V3ModFramework — 《维多利亚 3》通用 DLL Mod 框架

> **专为《维多利亚 3》（当前针对 `1.15.3` Steam Windows x64）打造的开箱即用原生 DLL 插件底座**  
> 原生兼容 **[V3Performance v0.5.4](https://github.com/NoFires/victoria3-performance-improvement/releases/tag/v0.5.4)** 无缝共存，融合 **[v3x](https://github.com/kleeedolinux/v3x)** 引擎级安全钩子 SDK 与 **[Victoria3NativeLoader](https://github.com/JGorbachof/Victoria3NativeLoader)** 播放集联动管理体验。

---

## 一、三句话看懂它是干什么的

1. **普通脚本 Mod 做不到的事，交给 DLL Mod**：普通 Mod 只能改事件、建筑、法律和界面文本；DLL Mod 直接运行在游戏引擎内部，可以加速底层逻辑、安全拦截/增强引擎函数、监控实时数据、扩展调试指令。
2. **跟 `V3Performance v0.5.4` 零冲突共存**：不用删、不用覆盖 `V3Performance` 的任何文件（也不影响 `V3Performance\Play.exe` 的自动更新），本框架自动挂接在它的 `chain_dll.txt` 链式入口上一起生效；如果没装 `V3Performance`，它也能单独作为 `version.dll` 独立运行。
3. **支持“DLL 跟着普通 Mod 一起走”**：Mod 作者只需把编译好的 `.dll` 放进自己普通 Mod 文件夹的 `native\` 子目录里。玩家在 P 社官方启动器里**勾选该 Mod，DLL 就自动启用；取消勾选该 Mod，DLL 就自动停用**！

---

## 二、玩家怎么安装与使用（最简两步）

1. **先首次编译（或使用已编译的 `dist\` 目录）**  
   双击项目根目录的 **[`一键编译框架与示例.cmd`](./一键编译框架与示例.cmd)**（内置免安装轻量编译器，**不需要安装几 GB 的 Visual Studio**）。
2. **双击打开图形化管理器一键安装**  
   先关闭《维多利亚 3》游戏，双击 **[`一键打开管理器.cmd`](./一键打开管理器.cmd)**：
   - 管理器会自动找到你的 Steam《维多利亚 3》目录，并自动识别你是否装了 **`V3Performance v0.5.4`**；
   - 点击 **「一键安装到游戏」**：
     - **如果你装了 `V3Performance v0.5.4`**：管理器会自动把 `v3mod_framework.dll` 放进 `binaries\` 并配置好 `binaries\V3Performance\chain_dll.txt`，**原封不动保留 `V3Performance` 的全部 9 个文件**。平时照常双击 `V3Performance\Play.exe` 或从 Steam 启动即可同时享受性能优化与所有 DLL Mod！
     - **如果你没装 `V3Performance`**：管理器会自动安装独立版 `binaries\version.dll`，直接从 Steam 或官方启动器进游戏即自动生效。
   - **想卸载还原？** 随时打开管理器点 **「一键无痕卸载」**，自动恢复如初，不碰游戏原文件与任何存档。

---

## 三、DLL Mod 放哪里？

安装完框架后，支持**两种放法**（同时生效）：

| 放法 | 放到哪个文件夹 | 适合什么场景 |
| :--- | :--- | :--- |
| **方式 A：随普通 Mod 一起打包（最推荐）** | `<你的普通 Mod 文件夹>\native\你的插件.dll` | 发创意工坊或整合包！玩家在 P 社启动器播放集里开这个 Mod 就自动加载，关掉就不加载 |
| **方式 B：放全局插件目录** | `<游戏目录>\binaries\V3ModFramework\plugins\你的插件.dll` | 全局常驻工具类插件（无论切哪个播放集都生效，可在管理器里单独勾选开关） |

运行日志保存在：`<游戏目录>\binaries\V3ModFramework\v3mf.log`。  
如果某个第三方 DLL Mod 有 Bug 导致启动闪退，框架自带**防闪退死循环保护**与**故障自动回滚**：下次进游戏会自动跳过上次崩溃的坏插件并在日志里标明原因，不会把游戏卡死。

---

## 四、Mod 作者：5 分钟做出你的第一个 DLL Mod（免装 VS）

你不需要懂复杂的编译环境配置：

1. 双击 **[`一键打开管理器.cmd`](./一键打开管理器.cmd)**（或运行命令行）：
   ```powershell
   python tools/v3mf_manager.py new-mod my_first_mod --out mod/我的新Mod --lang cpp --with-paradox-mod
   ```
2. 它会立刻帮你生成一个带中文注释的完整 Mod 文件夹（既包含标准的 `.metadata/metadata.json`、`localization/simp_chinese/` 简中本地化，也包含 `native/` 下的 C/C++ 插件源码）。
3. 写完代码后，一行命令直接编译成 `.dll` 并自动更新哈希：
   ```powershell
   python tools/v3mf_build.py --plugin mod/我的新Mod/native
   ```
4. **不进游戏就能测会不会崩**！框架自带离线真机体检套件（`v3mf_testkit.h`），只读扫描你电脑上的 `1.15.3` `victoria3.exe`，1 秒验证所有引擎特征码是否 100% 匹配。

---

## 五、目录结构一览

```text
V3ModFramework/
├── 一键打开管理器.cmd          # 双击打开全中文图形化安装 / 播放集 / 插件管理与脚手架工具
├── 一键编译框架与示例.cmd      # 双击一键编译宿主 DLL、示例 Mod 与全套真机离线自检
├── include/
│   ├── v3mf.h                 # 冻结稳定的 C11 核心插件接口（兼容任意 C/C++/Rust 编译器）
│   └── v3mf.hpp               # 面向 C++20 Mod 作者的清爽封装头文件
├── sdk/
│   ├── v3mf_anchor.h          # 抗小版本更新的引擎代码特征码 / 字符串 / .pdata 函数定位器
│   ├── v3mf_safe.h            # 防越界字符串、防路径穿越与防崩溃引擎内存读取辅助库
│   ├── v3mf_ini.h             # 轻量无依赖 INI 配置文件解析器
│   └── v3mf_testkit.h         # 无需开游戏、直接只读映射真实 victoria3.exe 的离线体检套件
├── src/                       # 框架核心源码（version.dll 代理、PE 安全预检、W^X Safe Hook、DAG 加载器）
├── tools/
│   ├── v3mf_manager.py        # 零第三方依赖图形界面 + CLI 管理器（含远程注入与模板生成）
│   └── v3mf_build.py          # 免装 VS 一键构建与 PE 导入/导出合规检查脚本
├── examples/
│   ├── 01_hello_tick_c/       # 示例 1：纯 C 插件（定位 1.15.3 真实引擎锚点 + 帧计数 + 控制台命令）
│   └── 02_mod_with_dll_cpp/   # 示例 2：普通 P 社脚本 Mod + 内置 native/ C++20 DLL 一体化范本
├── tests/                     # 全套自动化测试（ABI、多插件共享钩子与崩溃回滚、链式共存、1.15.3 真机验证）
└── docs/
    └── PLUGIN_DEVELOPER_GUIDE.md  # 进阶 DLL Mod 开发者 API 与安全规范手册
```

进阶 API 说明与代码示例请查阅：**[进阶开发者指南 (docs/PLUGIN_DEVELOPER_GUIDE.md)](./docs/PLUGIN_DEVELOPER_GUIDE.md)**。
