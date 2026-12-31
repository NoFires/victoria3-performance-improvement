# 引擎性能优化

这款补丁加快建造、投资、贸易和人口计算，缩短每周结算时的等待。

## 如何优化的

补丁直接优化游戏引擎。在保留原有模拟规则的前提下，它让多个 CPU 核心分担计算，减少重复工作和等待。

- **多核并行计算**　把长长的建造队列和各州的市场更新拆成小任务。先忙完的核心可以接着分担其他任务。
- **内存复用与 Project Alice 风格 SoA**　贸易与就业更新使用线程本地缓冲池和扁平 CSR SoA 索引，消除上千万次 `GoodsMap` 临时堆分配与 `O(N²)` 扫描，并以运行时 AVX2/SSE2 向量指令加速稠密商品价格更新。
- **经济、人口与每周结算**　复用未变商品中间结果，批量提交人口迁移；用计数索引免去反复扫描整条建造队列，多核并行计算投资优先级后按原序提交。
- **智能渲染与低内存防闪退**　五速挂机减少冗余绘制与界面遍历；`<= 17 GB` 电脑自动开启低内存模式（不改磁盘画质文件、不降细节），启用限速纹理流送（放大突发耗时 `-51.6%`）、流式压缩存档、精简着色器反射、只读字体映射与资源去重，16 GB 笔记本存档峰值压入 `14.95 GiB`。
- **内置统一原生 Mod 框架（v0.6.0）**　内置 `V3ModFramework.dll`，免配置自动加载 `V3Performance\plugins\` 与已启用 Mod 自带的 `native\*.dll`（支持帧级 SEH 故障回滚）。
- **多人联机与诊断日志**　缩短同步校验等待、加快公网入房传输并修复多核/分片提前失步；正式版日志包含硬件环境、同步状态与 32 项失步对比。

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

**16 GB 笔记本（v0.5.4）与 v0.6.0 单机实测**　16 GB 笔记本跑 1878 VC 60 天稳态专用内存 `14.0 GiB`、自动存档峰值 `14.95 GiB`（较 v0.5.1 `-1.92 GiB`）。v0.6.0 同机同日 1878 VC 60 天由原版 `140.97 秒` 降至 `54.41 秒`（**2.59×**，CPU 周期 `-52.6%`，缺页 `-50.6%`，316.8 万次影子校验 `0` 失配，265 MB 存档逐字节一致；Wave 3 峰值组达 `51.17 秒` / **3.06×**）。1836 年无 Mod 跑 8 年由 `458.64 秒` 降至 `314.30 秒`（**1.46×**）。

实际效果因电脑、存档和 Mod 而异。[查看完整实测和测试条件](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/RESULTS.md)

## 怎么安装？

1. 打开[最新补丁下载页](https://github.com/NoFires/victoria3-performance-improvement/releases/latest)，下载 **V3Performance-** 开头的 ZIP 与 `SHA256SUMS.txt` 并核对 SHA-256（跳过 `Source code`）。
2. 退出游戏和启动器。在 Steam 库右键游戏 →「管理 → 浏览本地文件」，打开 `binaries`。
3. **已有 version.dll 或旧版？** 先看[安装与升级指南](https://github.com/NoFires/victoria3-performance-improvement/blob/main/README.md#%E5%AE%89%E8%A3%85%E4%B8%8E%E4%BD%BF%E7%94%A8)。全新安装把 `version.dll` 和 `V3Performance\`（共 10 个文件）复制到 `binaries`。
4. 保持 Steam 运行从 `binaries\V3Performance\Play.exe` 启动；或**先彻底关闭 Steam**，双击 `V3Performance\设置Steam一键启动.cmd` 一键配置或还原 Steam 启动项。
5. **建议在图形设置开启「垂直同步（VSync）」**防撕裂。
6. **自动更新（默认开启）**：`Play.exe` 后台静默检查更新（游戏 DLL 零联网，退出后原子替换 10 个白名单文件）。Steam 启动项 `--` 前加 `--no-update` 或 `V3Performance\update_config.txt` 写 `auto_update=off` 可关闭。**联机请保持全员同版。**

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · [确认是否生效与排错](https://github.com/NoFires/victoria3-performance-improvement/blob/main/docs/TROUBLESHOOTING.md) · [反馈问题](https://github.com/NoFires/victoria3-performance-improvement/issues)

## 常见问题

**为什么会出现画面撕裂？** 请在游戏图形设置中打开**垂直同步（VSync）**。关闭垂直同步在五速推进与鼠标操作切回高帧率时容易产生画面撕裂。

**五速挂机时，为什么画面刷新变慢了？** 补丁会把更多处理器时间留给游戏模拟。移动鼠标、点击或暂停，画面就会恢复正常刷新。

**联机会失步吗？** 仍有可能。纯原版 1.15.3 在第 7 游戏日（约 25 秒）即出现 `MilitaryFormations` 失步；v0.5.4+ 双机测试连续同步 **3,323 刻（约 831 个游戏日 / 22.6 分钟）**。请保持全员补丁、游戏版本、Mod 与加载顺序一致；反馈联机问题请附双端 `V3Performance\v3perf_error.log`、`oos/` 与 `updater.log`。

**怎么卸载？** 退出游戏、启动器和 Steam。若曾使用一键启动脚本，先运行其卸载选项还原启动项；再对照 ZIP 只移走本补丁的 10 个文件。若曾改名第三方 DLL，请按指南还原。仅取消订阅不会卸载补丁。

## 兼容与下载

**单机和联机都能用，装好就能接着玩旧档。** 游戏规则和画面细节照旧。

[下载最新补丁](https://github.com/NoFires/victoria3-performance-improvement/releases/latest) · Steam 版《维多利亚 3》1.15.3 · Windows 64 位
**需要手动安装，仅订阅不会生效。**

打不开 GitHub，或者想找人聊聊游戏？欢迎加入 **QQ 交流群：1030099762**。
