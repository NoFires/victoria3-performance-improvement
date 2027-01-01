# Victoria 3 Historical & Smart AI 安装说明

适用于 Windows 64 位《维多利亚 3》1.15.3，**仅供单机使用**。插件会改变 AI 的经济决策，对所有播放集生效。建议先备份存档。联机前请移出插件并重启游戏。

## 选择一个安装包

- **plugin** 适合已有 V3ModFramework 的玩家。使用 V3Performance v0.5.5 时，请先确认 `binaries\V3Performance\V3ModFramework.dll` 存在。若从 v0.5.4 升级后缺少该文件，请先手动安装完整的 v0.5.5 标准包。
- **standalone** 自带独立框架，无需性能补丁。仅用于全新安装。如果已有 `binaries\version.dll`、`binaries\V3ModFramework\framework.ini` 或其他加载器，请勿覆盖。此包默认关闭播放集中的原生插件扫描。

## 安装与检查

1. 关闭游戏。打开 Steam 库，右键《维多利亚 3》，选择「管理」→「浏览本地文件」。
2. 解压后将包内的 `binaries` 文件夹复制到刚打开的游戏目录，与同名文件夹合并。若提示替换已有文件，请取消并核对旧安装。
3. 使用性能补丁时，通过 `binaries\V3Performance\Play.exe` 或已配置的一键启动进入游戏。独立包可直接从 Steam 启动。
4. 打开 `binaries\V3ModFramework\v3mf.log`，查找 `loaded plugin 'v3_hist_smart_ai'`。同次启动的 `eff_mode=neural` 和 `weights=OK` 表示模型已加载。推进游戏并正常退出后，查看末尾的 `session:`。若 `building_writes` 或 `pm_writes` 大于零，说明插件实际调整了建造或生产方式评分。

## 停用与更新

关闭游戏后，将 `binaries\V3ModFramework\plugins\v3_hist_smart_ai` 整个文件夹移出游戏目录。更新时再放入新版 **plugin** 包，保留现有框架。若曾在 `binaries\V3Performance\plugins` 或播放集 Mod 中安装同名插件，请一并移走旧副本。

停用后，游戏会沿用存档中已经做出的决策。要回到启用前的进度，请读入备份。

仅在独立框架由本包安装、文件未经替换且没有其他插件依赖时，才可一并移除本包的 `binaries\version.dll` 和 `binaries\V3ModFramework\framework.ini`。
