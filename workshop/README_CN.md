# 引擎性能优化

**让你的维多利亚时代，真正走向 1936 年。**

1836 年开五速，转眼就过了几个月。到了后期，工厂越建越多，贸易遍及全球，日历却总在过周时停住。玩大型 Mod 时，有时一个结算日就要等上近两分钟。

这款原生引擎补丁加快《维多利亚 3》的模拟计算，减少过周等待，**同时支持单机与多人联机**，可从现有存档继续玩。

**仅订阅不会启用优化。** 工坊只提供说明和封面，补丁需要手动安装。
适用于 **Steam 版《维多利亚 3》1.15.3 · Windows 64 位 · 单机与多人联机**。

[点击下载最新补丁（GitHub Releases）](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)
打开后往下找到 **Assets**，下载以 **V3Performance-** 开头的 ZIP 和 `SHA256SUMS.txt`。跳过两个 `Source code` 源码包。

如果你打不开 GitHub，或者只是想聊聊游戏，欢迎加入 **QQ 交流群：1030099762**。

## 五速能快多少？

在 *Cold War Project* 的 2009 年存档里，同样跑完 120 个游戏日，耗时从 **4 分 57 秒缩短到 1 分 46 秒**，节省约 64% 的时间。

- 周结算日平均耗时从 **14.10 秒降到 3.87 秒**。
- 最慢的周结算日耗时从 **109.96 秒缩短到 15.91 秒**。

以下是单机与多人联机实测。倍数表示游戏日期推进速度（对比同一存档未优化基线）。

**纯净原版 · 单机 8 年 · 补丁 v0.4.3**

- 1836 年开局　458.64 → 314.30 秒　**1.46×**

**Mod 存档 · 单机 60 个游戏日 · 补丁 v0.5.0（含 Wave 3）**

- 1878 Victorian Century　156.53 → 51.17 秒　**3.06×**（1.173 天/秒，265 MB 存档逐字节一致）

**Mod 存档 · 单机各 120 个游戏日 · 补丁 v0.4.1**

- 1894 大不列颠　26.78 → 17.75 秒　**1.51×**
- 1902 多线战争　34.26 → 22.85 秒　**1.50×**
- 1920 工业与财富　50.99 → 36.45 秒　**1.40×**
- 1878 Victorian Century　258.41 → 115.45 秒　**2.24×**
- 2009 Cold War Project　297.05 → 105.92 秒　**2.80×**

**多人联机 · 1878 Victorian Century · 异构双机 20 分钟实测 · 补丁 v0.5.0**

- 笔记本客机（14C/20T）　0.253 → 0.7205 天/秒　**2.85×**（连跑 951.75 天 / 2.6 年，3 日校验 589.4 → 136.4 ms / **4.32×**）
- 台式机房主（8C/16T）　0.579 → 1.1328 天/秒　**1.96×**（连跑 1,452.50 天 / 近 4 年，3 日校验 223.6 → 67.8 ms / **3.30×**）

1894 和 1902 两组含《铁与蒸汽》与 Naval Treaty Expanded。实际提升取决于硬件、存档规模和 Mod 组合。

[查看完整测试数据与测试条件](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/RESULTS.md)

## 哪些地方更快了？

- **建造与自主投资**　减少各国反复检查建造队列和投资项目的次数，并行预计算大国自治投资优先级，缓解过周卡顿。
- **市场与人口**　加快商品价格、贸易、人口迁移和就业计算，州贸易模拟改用原地零拷贝快照以减少堆复制开销。
- **多核调度与联机校验**　减少线程等待并自动适配大小核处理器，无锁加速 3 日联机 OOS 校验（顺带加快存档序列化）。
- **五速空闲节流**　五速无操作时降低画面与界面刷新频率（联机采用 50 ms 墙钟节流），操作后 <1 ms 即时恢复，不卡界面。

## 玩法、存档和画面

- **保留原有规则**　沿用原版的 AI 决策、经济规则和随机数顺序。
- **无需重新开档**　补丁只在运行时生效，不改写原有游戏文件或存档。保持游戏版本和 Mod 配置一致，卸载后仍可继续原来的战役。
- **保留画面细节**　不删除建筑模型，不降低贴图分辨率，也不移除地图细节。

## 多人联机

**支持多人联机加速与同步修复。** 建议房主与所有玩家安装同一版补丁，保持游戏版本、Mod 和加载顺序一致。

- 确定性模拟、本地渲染与联机校验优化已在单机、客机与房主统一生效，完整提速数据见上方联机实测。
- 修复原版 1.15.3 引擎 `0xdde080` 联机多核竞态，彻底根除 `4:Counters` (`travel_connection`) 假失步（单机仍保持并行）。
- 上述 20 分钟实测中，客机连续 **3,323/3,323 刻（831 天 / 19.4 分钟）**零失步，房主主跑至 1500.5 s 零失步；第 21.6 分钟（`tick=3324`，1881.1.10）出现一次后期 `[0:RANDOM_COUNT]` 分叉（房主随后记 `oos=1/1534.8s`），待后续排查。其他 Mod 组合仍可能有差异。

## 首次安装

1. 打开[最新补丁下载页](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)，在 **Assets** 下下载文件名含 **win64** 的补丁 ZIP 和 `SHA256SUMS.txt`，核对 ZIP 的 SHA-256。
2. 退出游戏和 Paradox 启动器。在 Steam 库右键《维多利亚 3》，选择「管理 → 浏览本地文件」，打开含有 `victoria3.exe` 的 `binaries` 文件夹。
3. **已有 version.dll 或旧版补丁时，请先停下，不要覆盖。** 标准包内置链式转发：可将第三方 `version.dll` 改名为 `version_orig.dll`，或在 `V3Performance\chain_dll.txt` 中写入单行 `.dll` 文件名共存。升级或切换前请先参考[安装与升级指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.md#%E5%AE%89%E8%A3%85%E4%B8%8E%E4%BD%BF%E7%94%A8)。
4. 确认没有旧版补丁或同名 DLL 后，将 ZIP 中的 `version.dll` 和整个 `V3Performance` 文件夹复制到 `binaries`。
5. 保持 Steam 运行，每次要启用优化时，双击 `binaries\V3Performance\Play.exe` 启动。

**如何确认已生效？** 打开 `V3Performance\v3perf_error.log`，查看本次启动记录。同一行出现 `stage=runtime` 和 `reason=session_active` 就表示补丁已启用。

**如何卸载？** 退出游戏和启动器，对照原 ZIP 只移走本补丁的 6 个文件。若曾为兼容其他工具改名，请按指南还原原文件。取消订阅不会移除手动安装的补丁。

## 源码与反馈

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [故障排查](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/TROUBLESHOOTING.md) · [反馈问题](https://github.com/NoFires/victoria3-performance-improvement/issues)

欢迎在评论区分享你的测试结果。带上处理器型号、游戏年份、主要 Mod 和同一存档跑完一个月的前后耗时，其他玩家就更容易判断自己的存档能快多少。

如果补丁帮你玩到了 1936 年，欢迎点赞、收藏，或分享给一起联机的朋友。

源码和构建流程公开可查。项目采用 MITNC-1.1 许可，MinHook 采用 BSD-2-Clause 许可。
