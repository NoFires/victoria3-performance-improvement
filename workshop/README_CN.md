**工坊不含补丁文件，仅订阅不会生效。** 请前往 [GitHub 下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)，按下方说明手动安装。

如果你觉得这款 Mod 有用，欢迎在工坊点击**「订阅」**，让更多受后期卡顿困扰的玩家发现它。感谢大家的支持！

# 引擎性能优化

这款补丁加快建造、投资、贸易和人口计算，缩短每周结算时的等待。

## 如何优化的

- **建造与投资**　把长队列拆成小任务，用索引统计项目数量。单机时多个核心并行计算投资优先级，再按原版顺序处理结果。
- **贸易与人口**　复用同一轮计算中的条约和商品成本，减少商品表复制，批量处理迁移和就业更新。
- **战争与地图**　减少部队和补给寻路中的重复计算，拉近镜头时恢复远景中暂缓更新的模型。
- **五速与内存**　空闲时减少重复绘制和界面刷新。物理内存不超过 17 GiB 时自动启用低内存模式，通过纹理流送和分段释放存档缓冲降低峰值，保留画质设置。
- **多人联机**　加快同步校验和进房时的状态重建。部分模拟优化仅在单机生效。

## 游戏能快多少

**单机五速，五个存档各跑 120 天。** 用 v0.5.0 后，推进速度达到原版的 **1.43 到 4.97 倍**。下面是同一台电脑上跑完 120 天的用时。

- **1894** · 大不列颠　26.78 → 17.22 秒（**1.55×**）
- **1902** · 多线战争　34.26 → 21.70 秒（**1.58×**）
- **1920** · [工业与财富](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737)　50.99 → 35.60 秒（**1.43×**）
- **1878** · [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)　258.41 → 100.43 秒（**2.57×**）
- **2009** · [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030)　297.05 → 59.78 秒（**4.97×**）

1894 和 1902 年的存档都用了 [海军条约拓展](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) 和 [铁与蒸汽：海军大修](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174)。1878 年的联机存档用单机回放计时。

1878 年档的玩家分配和 2009 年档的 Mod 内容与原版对照有变化。

**过周还要等多久？** 2009 年存档里，周结算日平均从 **14.10 秒缩短到 1.76 秒**，最慢的一次从 109.96 秒缩短到 2.60 秒。

**双人联机（v0.5.0）**　使用 1878 年 Victorian Century 存档。

- **Intel Core i7-12700H（笔记本）**　游戏速度为原来的 **2.85 倍**
- **AMD Ryzen 7 9700X（台式机）**　游戏速度为原来的 **1.96 倍**

原版取前 50.25 个游戏日，补丁版取约 20 分钟的平均速度，包含失步后的数据。

**16 GB 笔记本实测（v0.5.4）**　1878 年 VC 存档默认设置运行 60 天，平时私有提交约 14.0 GiB，自动存档峰值 14.95 GiB，比 v0.5.1 分别低 1.20 和 1.92 GiB。修复直启问题后，缺页率降低 22.8%。

实际效果因电脑、存档和 Mod 而异。[查看完整实测和测试条件](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/RESULTS.md)

## 怎么安装？

1. 在上方下载页的 **Assets** 中选择以 **V3Performance-** 开头的 ZIP 和 `SHA256SUMS.txt`，核对 SHA-256。跳过 `Source code` 源码包。
2. 退出游戏和启动器。在 Steam 库右键《维多利亚 3》，选择「管理 → 浏览本地文件」，打开 `binaries` 文件夹。
3. **已有 version.dll 或旧版补丁？** 不要直接覆盖或改名，先看[安装与升级指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.md#%E5%AE%89%E8%A3%85%E4%B8%8E%E4%BD%BF%E7%94%A8)。首次安装且无同名文件时，把 ZIP 里的 `version.dll` 和整个 `V3Performance` 文件夹解压到这里。
4. 保持 Steam 运行，用 `binaries\V3Performance\Play.exe` 启动游戏。若想从 Steam 直接启动，先完全退出 Steam，再运行 `V3Performance\设置Steam一键启动.cmd`。脚本会备份原设置，支持一键还原。
5. 标准版默认自动更新。`Play.exe` 在后台检查更新，退出游戏后安装。要关闭更新，在 `V3Performance\update_config.txt` 写入 `auto_update=off`。

[确认是否生效与排错](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/TROUBLESHOOTING.md) · [反馈问题](https://github.com/NoFires/victoria3-performance-improvement/issues)

## 常见问题

**画面撕裂怎么办？** 请在游戏图形设置里开启**垂直同步（VSync）**。

**五速挂机时，为什么画面刷新变慢了？** 补丁会把更多处理器时间留给游戏模拟。移动鼠标、点击或暂停，画面就会恢复正常刷新。

**联机会失步吗？** 仍有可能。v0.6.0 仅使用内置插件时，双机五速连续推进 581 个游戏日未失步。请保持各端游戏、补丁、插件、Mod 版本和加载顺序一致。反馈时附上双方脱敏后的日志和 `oos` 相关记录。

**怎么卸载？** 退出游戏、启动器和 Steam。若配置过一键启动，先用脚本还原启动项。对照已安装版本的 ZIP，只移走随包文件，保留个人配置和第三方插件。若改名过第三方 DLL，按指南还原。仅取消订阅不会卸载补丁。

## 兼容与下载

**单机和联机都能用，装好就能接着玩旧档。** 游戏规则和画面细节照旧。

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Steam 版《维多利亚 3》1.15.3 · Windows 64 位

打不开 GitHub，或者想找人聊聊游戏？欢迎加入 **QQ 交流群：1030099762**。
