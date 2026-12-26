# 开发测试存档 / Benchmark saves

[基准测试指南](../BENCHMARKING.md) · [Benchmark guide](../en/BENCHMARKING.md)

存档尚未上传。以下为计划使用的文件名。存档仅供开发测试，正常游玩无需下载。

Saves are pending upload. The filenames below are reserved for developer tests. Playing with the patch requires no downloads from this folder.

| 文件 / File | 场景 / Scenario | Mod |
|---|---|---|
| `1894.v3` | 轻量档 / Lightweight save | Naval Treaty Expanded + Iron & Steam: Naval Overhaul |
| `1902.v3` | 多线战争档 / Multi-front war | Naval Treaty Expanded + Iron & Steam: Naval Overhaul |
| `1920.v3` | 大型 Mod 后期档 / Late game with a major mod | Industry & Wealth v3.0 DEV |
| `1878.v3` | 多人联机档 / Multiplayer save | Victorian Century |
| `2009.v3` | 现代剧本档 / Modern-day scenario | Cold War Project v0.3.1 |

## 按需下载 / Download on demand

仓库默认跳过本目录的 Git LFS 对象。上传后，在仓库根目录运行以下命令。只需一个存档时，将示例文件名换成目标文件名。

By default, cloning leaves small Git LFS pointers here. Once the saves are available, run the following from the repository root. Replace the filename to select another save.

```sh
git lfs install --local
git lfs pull --include="docs/save/1894.v3" --exclude=""
```

需要全部存档时 / To fetch all saves

```sh
git lfs pull --include="docs/save/**" --exclude=""
```

请使用副本测试，保留原始存档。脚本仍从 `.local/` 读取输入，所需目录、Mod 和清单见上方指南。

Test on copies. The benchmark script reads inputs from `.local/`. See the guide above for the required layout, mods and manifests.

## 上传前 / Before uploading

确认存档可公开分享并检查个人信息。使用装有 Git LFS 的本地 Git 客户端添加文件，提交前用 `git lfs ls-files` 确认已跟踪，并更新上表。

Check sharing permissions and remove private information. Add the files using a local Git client with Git LFS installed, verify them with `git lfs ls-files` before committing, and update the table.
