# 示例 11 · 用公共插件接口预览线路

这个 C++20 Heavy 工程演示一个主菜单插件。点击「下一条线路」可依次预览 A、B、C 三个虚构站点间的线路和运量。启用「反转示例线路方向」后，再次点击即可看到反向线路。示例不读取战局、不修改存档，也不绘制地图或 ImGui 覆盖层。

## 独立构建

按[仓库接入步骤](../../README.md#从仓库使用公共插件接口)克隆源码，在 `src/framework/` 打开 PowerShell。使用 Win64 C++20 编译器、CMake 3.20 以上版本和 Python 3.11 以上版本。以下命令使用 UCRT64 GCC 和 Ninja。

```powershell
$env:V3MF_SDK = (Get-Location).Path
Set-Location examples/11_dispatch_cpp
cmake -S . -B .local/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build .local/build
ctest --test-dir .local/build --output-on-failure
```

构建只链接头文件目标 `V3MF::SDK`，生成的 `.local/build/plugin/` 包含 DLL、带 SHA-256 的 `plugin.json` 和两个可编辑资源包。构建末尾自动运行 `--check-plugin`。原始清单保留空摘要。仅测试入口也可以运行下列命令。

```powershell
python -B -X utf8 "$env:V3MF_SDK/tools/v3mf_build.py" --test-plugin . --werror
```

## 安装与覆盖

使用支持 API v2 的框架和游戏 `release/1.15.3`。将输出目录中的三个项目一起放入 `binaries\V3Performance\plugins\example.dispatch\`。在管理器中核对文件与摘要，允许 `content`、`gui`、`config`，确保对应服务未被配置关闭，然后重启游戏。禁用插件后重启，示例按钮和线路应消失。

每条线路默认显示 12。需要覆盖时在 DLL 旁新建 `dispatch.user.ini`，使用以下内容。有效数值为 1 至 5000，超出范围使用默认值。该文件由用户维护，不在发行清单内。更新时请保留它，并先备份改过的 GUI 与本地化文件。

```ini
[preview]
units=27
```

## 调用时序与降级

1. 仅在标准入口申请一次 `example.dispatch.labels`。早期模式下，插件等待 `V3MF_EVENT_MAIN_READY` 再读取 `plugin_dir_utf8()` 对应目录下的覆盖文件、注册设置和 GUI。常规模式直接在主线程完成注册。
2. `vfs_ready` 时检查两个 GUI 绑定，再申请独立的面板包 `example.dispatch`。排队成功不代表挂载成功。`content_ready` 时查询实际结果，成功挂载后通过可用的 `v3perf.game.v1` 清理 VFS 负缓存。未挂载时请检查 `v3mf.log` 内的 `example.dispatch` 记录。
3. 文本回调只复制缓存。按钮回调从 `v3perf.session.v1` 获取会话代号，提交一个主线程任务。重复点击会合并，任务发布前复核会话代号与失效计数，然后通过可用的 `v3perf.gui.v1` 请求界面刷新。
4. 切换会话、撤销会话服务或更改配置都会让旧快照失效。即使同名服务以相同会话代号重新注册，也不能发布撤销前排队的数据。服务表只在调用期间借用。会话服务缺失或版本不兼容时预览显示 `--`，配置缺失时使用正向线路。GUI 或内容不可用时不申请面板。

CTest 覆盖早期入口与默认值、直接主线程入口与独立覆盖文件，模拟服务缺失、接口不兼容、绑定、挂载、重复点击、换档、配置变更、服务撤销和重新注册。测试不启动游戏。实际菜单布局、点击和与其他界面 MOD 共存还需要在游戏中验证。
