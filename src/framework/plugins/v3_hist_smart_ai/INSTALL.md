# Victoria 3 Historical & Smart AI 安装说明

适用于 Windows 64 位《维多利亚 3》1.15.3，**仅供单机使用**。插件会改变 AI 的经济决策，启用后对所有播放集生效。联机前请移出插件并重启游戏。

## 选择一个安装包

- **plugin** 适合已有 V3ModFramework 的玩家，包括已安装完整 V3Performance v0.5.5 的玩家。沿用原来的启动方式。
- **standalone** 自带独立框架，无需性能补丁。仅用于全新安装。如果已有 `binaries\version.dll`、`binaries\V3ModFramework\framework.ini` 或其他加载器，请勿覆盖。此包默认关闭播放集中的原生插件扫描。

## 安装与检查

1. 关闭游戏。打开 Steam 库，右键《维多利亚 3》，选择「管理」→「浏览本地文件」。
2. 解压后将包内的 `binaries` 文件夹复制到刚打开的游戏目录，与同名文件夹合并。若提示替换已有文件，请取消并核对旧安装。
3. 启动游戏。打开 `binaries\V3ModFramework\v3mf.log`，查找 `loaded plugin 'v3_hist_smart_ai'`。同次启动的 `eff_mode=neural` 和 `weights=OK` 表示模型已加载。

## 停用与更新

关闭游戏后，将 `binaries\V3ModFramework\plugins\v3_hist_smart_ai` 整个文件夹移出游戏目录。更新时再放入新版 **plugin** 包，保留现有框架。若曾在 `binaries\V3Performance\plugins` 或播放集 Mod 中安装同名插件，请一并移走旧副本。

仅在独立框架由本包安装、文件未经替换且没有其他插件依赖时，才可一并移除本包的 `binaries\version.dll` 和 `binaries\V3ModFramework\framework.ini`。
