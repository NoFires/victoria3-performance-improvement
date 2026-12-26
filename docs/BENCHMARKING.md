# 基准测试与复现

**简体中文** | [English](en/BENCHMARKING.md)

[测试结果](../RESULTS.md) · [构建与部署](../CONTRIBUTING.md) · [返回首页](../README.md)

## 用自己的存档跑一组对照

自选存档无需历史场景的 `warm/` 目录。先按[贡献指南](../CONTRIBUTING.md)构建并部署标准版，保留与安装文件匹配的 `dist/`。关闭游戏并保持 Steam 运行。使用与存档匹配的 Mod 播放集启动过一次游戏后，确认游戏用户目录中有 `pdx_settings.json` 和 `content_load.json`。在仓库根目录运行以下命令，替换尖括号内的占位符。

```powershell
$game = '<Victoria 3>'
$save = '<path-to-save.v3>'
python -B benchmark.py base  --game-dir "$game" --save "$save"
python -B benchmark.py tuned --game-dir "$game" --save "$save"
python -B compare.py ".local/<base_run>" ".local/<tuned_run>"
```

- `--game-dir` 接受游戏根目录、`binaries` 或 `victoria3.exe`。脚本默认读取 Windows 文档目录下的游戏设置。可在两组命令中指定同一 `--user-dir "<Victoria 3 user directory>"` 或加上 `--visible` 显示窗口。运行中不要操作游戏。自选存档不能与固定场景参数混用。
- 安装补丁后，两组都会对照 `dist/` 逐个校验文件的 SHA-256。新版将许可声明嵌入 `Play.exe`，共校验六个文件。旧版另有 `V3Performance/MinHook-LICENSE.txt`，安装目录与 `dist/` 中的这份文件也必须匹配。`compare.py` 可读取这两种历史记录。若原版组也安装了补丁，两轮的文件清单和哈希必须一致。
- `--save` 支持含有效日期的 `SAV0100` 文本存档和 `SAV0103` 二进制存档。脚本在独立目录内复制存档、设置和播放集，直接读取已安装的 Mod。工作区与输入目录应分开。两组按顺序运行，复用独立着色器缓存。若存在未消费的 `.launch_armed`，测试会停止并保留凭证。
- 从存档日期的下月 1 日起计时 120 个游戏日，每年 365 天。测量结束后继续运行至下一个半年自动存档日的次日，以便校验状态。比如 1843 年 1 月档从 2 月 1 日计到 6 月 1 日，比较 7 月 1 日的存档。
- 比较时使用两轮打印的目录，核对输入哈希、Mod、DLC、工作线程、渲染后端、窗口和引擎记录。自选档不会套用同年份历史档的海战令牌特例。个别优化可能没有触发，零命中不能证明其有效。原始存档、设置副本、绝对 Mod 路径和日志只留在本机 `.local/`，分享结果前请脱敏。

离线验证可运行 `python -B -m unittest test_benchmark_save test_benchmark_install test_benchmark_custom test_compare_custom`。这些测试使用合成数据，不启动游戏。

## 场景与输入

首页展示的是 **v0.4.1 在 DX11 下的五组 120 天实测**。[开发测试存档](save/README.md)通过 Git LFS 按需下载。仓库不提供游戏、Mod 副本或原始运行目录。只克隆仓库可以跑离线单测，无法直接重跑全部历史场景。

下表列出 [benchmark.py](../benchmark.py) 当前支持的参数。每个参数都要分别用于 `base` 和 `tuned`。指定年份不能代替匹配的输入文件。

| 首页场景 | 参数 | 当前测量窗口 | 额外输入或限制 |
|---|---|---|---|
| 1894 · 轻量档 | `--year 1894 --navy-copy` | 120 天 | `warm/save games/input.v3` 须匹配 `INPUT_HASH`，另需两份固定海军 Mod |
| 1902 · 多线战争档 | `--war 1` | 120 天 | 1 月战争存档、对应运行清单和海军 Mod 副本。7 月档是另一场景 |
| 1920 · 大型 Mod 后期档 | `--year 1920` | 120 天 | `iw1920` 下的存档、清单及匹配的 Mod |
| 1878 · 多人联机档 | `--year 1878` | **60 天** | 依赖 `vc1878` 存档、清单及 Mod。该命令不能复现首页的 120 天窗口 |
| 2009 · 现代剧本档 | 暂无入口 | 不适用 | 仅有历史结果 |

路径相对于本地 `.local/`。所有场景均需 `warm/pdx_settings.json` 和预热后的 `warm/shadercache`。海军场景还需 `warm/content_load.json` 和 `navy/` 下的对应副本。具体输入检查见 `fixture_save()` 和 `replay()`。当前脚本设置半年自动保存，历史 1878 和 2009 两组使用每月自动保存。

## 运行一组对照

1. 使用 Windows x64、Steam 游戏 1.15.3、Python 3.11+ 和 `psutil`。若游戏不在 [v3.py](../v3.py) 的默认路径，两组均加上 `--game-dir "<Victoria 3>"`。
2. 准备匹配的输入，按贡献指南部署正式版并保留相同的 `dist`。关闭游戏，确保没有未消费的启动凭证。脚本会移动并复用着色器缓存，依次运行各组，不要并发测试。
3. 以 1894 档为例，在仓库根目录执行以下命令。记录每轮打印的运行目录，比较时将占位符换成对应路径。

```powershell
python -B benchmark.py base --year 1894 --navy-copy
python -B benchmark.py tuned --year 1894 --navy-copy
python -B compare.py ".local/<base_run>" ".local/<tuned_run>"
```

一次 A/B 只能说明本轮差异。做 ABBA 时，再按 `tuned → base` 跑一对，两次比较均把原版目录放在前面。保留每轮结果、测试顺序和汇总方法。比较前固定硬件、渲染后端、Mod 内容及顺序、自动保存周期和工作线程数。预热首月，从次月 1 日起统计实际窗口。记录用时、天/秒、CPU 周期和周结算峰值，加速比为原版耗时除以优化版耗时。

## 单项优化实验

普通命令运行默认组合。`benchmark.py` 启动时清除外部 `V3PERF_*`，`Play.exe` 也会清除实验设置。只在终端设置 `V3PERF_TASK_TEST` 无法完成单项实验。

当前公开命令行没有单独选择实验特性的参数。开发测试入口须在启动游戏进程时同时传入 `V3PERF_TEST_TRACE` 和 `V3PERF_TASK_TEST`，并从 `engine.csv` 核对实际模式与预期掩码。未确认模式时，不把默认组合的收益归给单项优化。

### 如何排查实验没有生效

遇到候选组合和默认组合耗时相近时，先判断实验参数有没有到达引擎，再讨论优化是否有效。按下面的顺序检查，适用于使用当前启动链的实验。

1. 在 [benchmark.py](../benchmark.py) 检查命令行解析后的环境清理，再看 [v3.py](../v3.py) 给子进程传入了什么。通过 [Play.exe](../native/play.cpp) 进入游戏时还会清理测试变量。
2. 在 [engine.cpp](../native/engine.cpp) 搜索 `V3PERF_TEST_TRACE`。仅开启记录时引擎才读取 `V3PERF_TASK_TEST`，否则使用 `feature::player`。
3. 对照 [features.hpp](../native/scheduling/features.hpp) 检查 `engine.csv` 第 9 列（[compare.py](../compare.py) 中的 `r[8]`），确认有效组合只改变了目标位及其必要依赖。没有记录或模式不符的轮次不参与归因。

## 结果判读

- **模拟结果**。查看 [compare.py](../compare.py) 的 `same_simulation`，并确认 `added_errors` 和 `removed_errors` 均为 `{}`。错误增减为空表示两组没有差异，原有报错仍可能存在。
- **存档状态**。`same_save_state` 比较归一化后的状态，忽略可变文件头与本地时间等元数据。模拟结果比较还会按场景处理已验证的提示令牌。两者都不能证明文件逐字节相同。
- **存档兼容性与画面**。按[提交前检查](../CONTRIBUTING.md#五提交前检查与许可协议)另做双向读档和同场景画面对比。
- **长期稳定性**。单独记录崩溃、分叉和缺少对照的场景。[百年测试](../RESULTS.md#百年稳定性测试与已知差异)与 120 天基准的结论不能互相替代。
