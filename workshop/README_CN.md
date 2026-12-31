# 引擎性能优化

这款补丁加快建造、投资、贸易和人口计算，缩短每周结算时的等待。

## 如何优化的

补丁直接优化游戏引擎。在保留原有模拟规则的前提下，它让多个 CPU 核心分担计算，减少重复工作和等待。

- **多核并行计算**　把长长的建造队列和各州的市场更新拆成小任务。先忙完的核心可以接着分担其他任务。
- **内存复用与数据缓存**　同一轮贸易计算中，已经查过的条约和商品成本可以直接复用，模拟交易时也能减少整张商品表的复制。
- **经济与人口模拟**　计算市场价格时复用未变化商品的中间结果，批量处理人口迁移，加快就业更新。
- **每周结算**　通过索引直接读取建造项目数量，省去反复清点整条队列的时间。多个核心同时计算投资优先级，再按原版顺序处理结果。
- **智能渲染调度**　五速挂机时，减少重复绘制画面和刷新界面的次数，把更多处理器时间留给游戏模拟。
- **低内存与防闪退优化**　物理内存不超过 17 GB 的电脑自动启用低内存模式：在不改写玩家画质文件、不降低画质细节的前提下，运行期启用纹理流送与上传限速（放大突发耗时降 51.6%）、压缩存档边压缩边释放、精简闲置着色器反射、只读映射字体并去重重复渲染资源，16 GB 笔记本实测自动存档峰值压入 14.95 GiB。
- **战争动员与放大流畅度**　优化编队寻路、海军 AI 准备与补给寻路，降低战争动员卡顿；地图标记短路命中提升 722 倍，远景休眠拉近即恢复，并平滑五速与鼠标操作切换时的帧率。
- **多人联机与诊断日志**　每三个游戏日校验模拟一致性，减少校验等待、加快公网入房传输并修复多核失步与分片边界提前失步问题；正式版日志补强硬件环境、同步状态与 32 项失步对比，排查更直观。

## 游戏能快多少

**单机五速，五个存档各跑 120 天。** 用 v0.5.0 后，推进速度达到原版的 **1.43 到 4.97 倍**。下面是同一台电脑上跑完 120 天的用时。

- **1894** · 大不列颠　26.78 → 17.22 秒（**1.55×**）
- **1902** · 多线战争　34.26 → 21.70 秒（**1.58×**）
- **1920** · [工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)　50.99 → 35.60 秒（**1.43×**）
- **1878** · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)　258.41 → 100.43 秒（**2.57×**）
- **2009** · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)　297.05 → 59.78 秒（**4.97×**）

1894 和 1902 年的存档都用了 [海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) 和 [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)。1878 年的联机存档用单机回放计时。

**过周还要等多久？** 2009 年存档里，周结算日平均从 **14.10 秒缩短到 1.76 秒**，最慢的一次从 109.96 秒缩短到 2.60 秒。

**双人联机**　使用同一份 1878 年的 [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 存档。

- **Intel Core i7-12700H（笔记本）**　游戏速度为原来的 **2.85 倍**
- **AMD Ryzen 7 9700X（台式机）**　游戏速度为原来的 **1.96 倍**

原版取早期 50.25 个游戏日的平均速度，补丁版取约 20 分钟的平均速度。

**16 GB 笔记本实测（v0.5.4）**　1878 年 VC 存档跑 60 天（含自动存档，纯默认配置、不改画质文件）：稳态专用内存 `14.0 GiB`（较 v0.5.1 `-1.20 GiB`），自动存档峰值 `14.95 GiB`（较 v0.5.1 `-1.92 GiB`，压入 16 GB 物理内存线内），缺页率在直启修复后降低 `22.8%`。

**其他单机实测**　1878 年存档推进 60 天从 2 分 37 秒缩短到 51 秒（**3.06×**，v0.5.0）。1836 年无 Mod 开局跑 8 年，从 458.64 秒缩短到 314.30 秒（**1.46×**，v0.4.3）。

实际效果因电脑、存档和 Mod 而异。[查看完整实测和测试条件](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/RESULTS.md)

## 怎么安装？

1. 打开[最新补丁下载页](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)，在 **Assets** 下下载以 **V3Performance-** 开头的 ZIP 和 `SHA256SUMS.txt`，核对 SHA-256。跳过两个 `Source code` 源码包。
2. 退出游戏和启动器。在 Steam 库右键《维多利亚 3》，选择「管理 → 浏览本地文件」，打开 `binaries` 文件夹。
3. **已有 version.dll 或旧版补丁？** 不要直接覆盖或改名，先看[安装与升级指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.md#%E5%AE%89%E8%A3%85%E4%B8%8E%E4%BD%BF%E7%94%A8)。首次安装且无同名文件时，把 ZIP 里的 `version.dll` 和整个 `V3Performance` 文件夹解压到这里。
4. 保持 Steam 运行，以后每次从 `binaries\V3Performance\Play.exe` 启动游戏；**推荐先完全关闭 Steam**，再双击 `V3Performance\设置Steam一键启动.cmd`（英文为 `Setup_Steam_Launch.cmd`）一键写入 Steam 启动项（自动备份 `localconfig.vdf.v3perf.bak`，支持一键卸载还原）。
5. **建议在游戏图形设置中打开「垂直同步（VSync）」**，否则容易出现画面撕裂。
6. **自动更新提醒（默认开启）**：`Play.exe` 启动后默认在后台静默检查 GitHub 更新（游戏 DLL 绝不联网，离线零阻塞），退出游戏后自动原子替换补丁文件。如需关闭，请在 Steam 启动项 `--` 前加 `--no-update`，或在 `V3Performance\update_config.txt` 写入 `auto_update=off`。**多人联机务必保持全员版本一致。**
7. **维护与更新节奏**：`v0.5.4` 后作者近期优化灵感基本掏空，后续更新不会再这么频繁，主要转向维护、大版本适配与社区 Bug 修复。

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [确认是否生效与排错](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/TROUBLESHOOTING.md) · [反馈问题](https://github.com/NoFires/victoria3-performance-improvement/issues)

## 常见问题

**为什么会出现画面撕裂？** 请在游戏图形设置中打开**垂直同步（VSync）**。关闭垂直同步在五速推进与鼠标操作切回高帧率时容易产生画面撕裂。

**五速挂机时，为什么画面刷新变慢了？** 补丁会把更多处理器时间留给游戏模拟。移动鼠标、点击或暂停，画面就会恢复正常刷新。

**联机会失步吗？** 仍有可能。实测纯原版 1.15.3 在第 7 游戏日（约 25 秒）即出现 `MilitaryFormations` 失步；v0.5.4 收紧了启动分片与多核加速边界，双机测试中保持同步 **3,323 刻（约 831 个游戏日 / 22.6 分钟）**，随后出现既有失步。建议所有人使用相同的补丁、游戏版本、Mod 和加载顺序；反馈联机问题时请附上房主与客机双方的 `V3Performance\v3perf_error.log`、`oos/` 目录及 `updater.log`（如涉及更新）。

**怎么卸载？** 退出游戏、启动器和 Steam。若曾使用一键启动脚本，先运行其卸载选项还原启动项；再对照 ZIP 只移走本补丁的 9 个文件。若曾改名第三方 DLL，请按指南还原。仅取消订阅不会卸载补丁。

## 兼容与下载

**单机和联机都能用，装好就能接着玩旧档。** 游戏规则和画面细节照旧。

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Steam 版《维多利亚 3》1.15.3 · Windows 64 位
**需要手动安装，仅订阅不会生效。**

打不开 GitHub，或者想找人聊聊游戏？欢迎加入 **QQ 交流群：1030099762**。
