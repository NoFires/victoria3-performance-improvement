# 引擎性能优化

**把最舍不得弃的那一局，玩到 1936 年。**

开局时，五速一眨眼就过了一个月。到了后期，却要盯着同一个日期，等全世界算完这周的账。

这款补丁加快建造、投资、贸易和人口计算，缩短每周结算时的等待。**单机和联机都能用，装好就能接着玩旧档。** 游戏规则和画面细节照旧。

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Steam 版《维多利亚 3》1.15.3 · Windows 64 位
**需要手动安装，仅订阅不会生效。**

打不开 GitHub，或者想找人聊聊游戏？欢迎加入 **QQ 交流群：1030099762**。

## 能省多少时间？

- **单机五速**　[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 年存档，跑完 60 天从 **2 分 37 秒缩短到 51 秒**，推进速度达到原版的 **3.06 倍**（v0.5.0）。
- **Mod 存档 120 天（v0.5.0）**　1894 大不列颠 26.78 → 17.22 秒（**1.55×**）；1902 多线战争 34.26 → 21.70 秒（**1.58×**）；1920 工业与财富 50.99 → 35.60 秒（**1.43×**）。
- **Mod 存档 120 天（v0.4.1 原同基线，待补测）**　1878 Victorian Century 258.41 → 115.45 秒（**2.24×**）；2009 Cold War Project 297.05 → 105.92 秒（**2.80×**）。
- **纯净原版 8 年（v0.4.3）**　1836 年开局 458.64 → 314.30 秒（**1.46×**）。
- **后期过周**　[Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) 2009 年存档，周结算日平均耗时从 **14.10 秒降到 3.87 秒**，最慢的一次从 110 秒缩短到 16 秒（v0.4.1）。
- **双人联机**　[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 实测，笔记本客机的平均推进速度达到原版的 **2.85 倍**，台式机房主达到 **1.96 倍**（v0.5.0）。

联机对比使用同一份存档。原版取早期 50.25 个游戏日的平均速度，补丁版取约 20 分钟的平均速度。实际效果因电脑、存档和 Mod 而异。[查看完整实测](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/RESULTS.md)

其他实测 Mod　[工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) · [海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) · [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)

## ⚙️ 我们是如何优化游戏的？

补丁直接优化游戏引擎。在保留原有模拟规则的前提下，它让多个 CPU 核心分担计算，减少重复工作和等待。

- **多核并行计算**　把长长的建造队列和各州的市场更新拆成小任务。先忙完的核心可以接着分担其他任务。
- **内存复用与数据缓存**　同一轮贸易计算中，已经查过的条约和商品成本可以直接复用，模拟交易时也能减少整张商品表的复制。
- **经济与人口模拟**　计算市场价格时复用未变化商品的中间结果，批量处理人口迁移，加快就业更新。
- **每周结算**　通过索引直接读取建造项目数量，省去反复清点整条队列的时间。多个核心同时计算投资优先级，再按原版顺序处理结果。
- **智能渲染调度**　五速挂机时，减少重复绘制画面和刷新界面的次数，把更多处理器时间留给游戏模拟。
- **多人联机**　每三个游戏日，游戏都会检查各方的模拟结果是否一致。补丁减少了校验时的线程等待，也加快了存档数据的处理，并修复了一处多核计算引起的失步问题。

## 怎么安装？

1. 打开[最新补丁下载页](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)，在 **Assets** 下下载以 **V3Performance-** 开头的 ZIP 和 `SHA256SUMS.txt`，核对 SHA-256。跳过两个 `Source code` 源码包。
2. 退出游戏和启动器。在 Steam 库右键《维多利亚 3》，选择「管理 → 浏览本地文件」，打开 `binaries` 文件夹。
3. **已有 version.dll 或旧版补丁？** 不要直接覆盖或改名，先看[安装与升级指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.md#%E5%AE%89%E8%A3%85%E4%B8%8E%E4%BD%BF%E7%94%A8)。首次安装且无同名文件时，把 ZIP 里的 `version.dll` 和整个 `V3Performance` 文件夹解压到这里。
4. 保持 Steam 运行，以后每次从 `binaries\V3Performance\Play.exe` 启动游戏。

## 常见问题

**五速挂机时，为什么画面刷新变慢了？** 补丁会把更多处理器时间留给游戏模拟。移动鼠标、点击或暂停，画面就会恢复正常刷新。

**联机会失步吗？** 仍有可能。v0.5.0 修复了一个导致失步的问题。双机测试中，双方保持同步约 831 个游戏日，随后出现了一次不同类型的失步。建议所有人使用相同的补丁、游戏版本、Mod 和加载顺序。

**怎么卸载？** 退出游戏和启动器，对照 ZIP 只移走本补丁的 6 个文件。若曾改名第三方 DLL，请按指南还原。仅取消订阅不会卸载补丁。

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [确认是否生效与排错](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/TROUBLESHOOTING.md) · [反馈问题](https://github.com/NoFires/victoria3-performance-improvement/issues)
