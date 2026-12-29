# 开发测试存档 / Benchmark saves

[基准测试指南](../BENCHMARKING.md) · [Benchmark guide](../en/BENCHMARKING.md)

全部 5 份开发测试存档已通过 Git LFS 提供（总计 `215.67 MiB`）。存档仅供开发与回归测试，正常游玩无需下载。

All 5 benchmark saves are available via Git LFS (`215.67 MiB` total). These saves are for developer and regression testing only; playing with the patch requires no downloads from this folder.

| 文件 / File | 场景 / Scenario | Mod | LFS 大小 / Size | 解压后 `.v3` SHA-256 / `.v3` SHA-256 |
|---|---|---|---:|---|
| `1894.zip` (`1894.v3`) | 轻量档 / Lightweight save | [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) + [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) | `25.68 MiB` | `d2f452420f2614053acde7f2a2fd8181d83923050d000a1b78e6f1ec807aee39` |
| `1902.zip` (`1902.v3`) | 多线战争档 / Multi-front war | [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) + [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174) | `28.70 MiB` | `4769701f84beffba475bfe0a48eb8fd69c56f2a876f3b3d20b4214a03be311e8` |
| `1920.v3` | 大型 Mod 后期档 / Late game with a major mod | [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737) | `49.71 MiB` | `2e01db4021cf09e67758c0244227d3748ab22d9a2c8c2f1b0a4ab17da792855d` |
| `1878.v3` | 多人联机档 / Multiplayer save | [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) | `50.39 MiB` | `7f544f83a667e543694c626d167c2468fc9c8655620977d33a0e6cc2e73e59db` |
| `2009.v3` | 现代剧本档 / Modern-day scenario | [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) | `61.19 MiB` | `5bc18fdd874173a0b9028c965a53a94287f970fa3d6baa64027d7fe33b68c811` |

`1894.zip` 与 `1902.zip` 为未压缩文本存档的 ZIP 打包（节省约 `247.31 MiB` Git LFS 流量），使用前请先解压出其中的 `1894.v3` / `1902.v3`。其余三份 `.v3` 本身已采用游戏内置 ZIP 格式存储。

`1894.zip` and `1902.zip` package uncompressed text saves into ZIP archives (saving `247.31 MiB` of Git LFS bandwidth); extract `1894.v3` / `1902.v3` before use. The other three `.v3` files already use the game's native ZIP container.

## 按需下载 / Download on demand

仓库默认跳过本目录的 Git LFS 对象。在仓库根目录运行以下命令按需拉取；只需单个存档时，将示例文件名换成目标文件名。

By default, cloning leaves small Git LFS pointers here. Run the following from the repository root to fetch on demand, replacing the filename as needed.

```sh
git lfs install --local
git lfs pull --include="docs/save/1894.zip" --exclude=""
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
