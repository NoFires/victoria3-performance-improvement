# 示例 12 · 共享图形宿主与地图路线覆盖层（`v3mf.gfx.v1` + `v3mf.map_overlay.v1`）

这个 C++20 Heavy 工程演示如何通过公共宿主服务 `v3mf.gfx.v1` 与 `v3mf.map_overlay.v1` 协作，在**零静态图形库导入**（不链接 `d3d11.dll`/`dxgi.dll`/`d3dcompiler_47.dll`/`dwmapi.dll`）和 `-fno-exceptions -fno-rtti` 约束下实现：

1. **双清单能力声明**：DLL 导出 `v3mf_plugin_manifest` 与 `plugin.json` 同步声明 `["content", "gui", "config", "gfx"]`、`min_api_version: 2`、`early_init: true`。
2. **按需订阅与零开销退避**：当配置项 `overlay_enabled` 为 `0` 时，不注册任何 `v3mf.gfx.v1` 回调，也不向 `v3mf.map_overlay.v1` 提交箭头槽位，保持零 DXGI/CArrow 挂钩；开启后通过 `VK_F8` 热键切换合成调试面板显隐，面板隐藏时不构帧且不拦截鼠键输入。
3. **DXGI 生命周期与设备丢失隔离**：在 `ResizeBuffers`（`is_before=1`）和 `DeviceLost`（`is_lost=1`）时立即释放渲染目标状态，调用 `notify_device_lost()` 将旧设备活跃箭头槽位永久退入 `RetiredArrowSlots`（永久扣减 8,192 配额，绝不向死设备提交或覆写他人槽位），并在设备重建后的下一有效 `Present` 重建逻辑资源并重新提交合成线路。
4. **声明式地图线路批次与降级**：使用 `V3MF_ArrowViewBatch` 提交 1–4 条合成站点折线，处理帧预算延迟（句柄为 `0` 时下帧渐进推进）、首条活跃箭头增量更新（`update_arrow`）、槽位耗尽（`V3MF_EQUOTA`）告警降级、会话换档（`V3MF_EVENT_SESSION_RESET` 同设备复用而不永久退槽）、服务撤销（`V3MF_EVENT_SERVICE_REMOVED` 不解引用失效指针）以及多插件共存故障隔离。

## 独立构建

在克隆仓库的 `src/framework/` 目录设置 `$env:V3MF_SDK`，然后用 MSVC 或 UCRT64 GCC 配合 CMake 3.20+ 与 Ninja 在仓库外目录独立构建：

```powershell
$env:V3MF_SDK = (Get-Location).Path
cmake -S examples/12_gfx_overlay_cpp -B "$env:TEMP\v3mf_gfx_overlay_build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$env:TEMP\v3mf_gfx_overlay_build"
ctest --test-dir "$env:TEMP\v3mf_gfx_overlay_build" --output-on-failure
```

仅编译运行离线测试（便携 Zig Clang）：

```powershell
python -B -X utf8 "$env:V3MF_SDK/tools/v3mf_build.py" --test-plugin examples/12_gfx_overlay_cpp --werror
```

## 离线测试边界

CTest / `--test-plugin` 使用 `v3mf_testkit.h` 与本地模拟的 `V3MF_Gfx`、`V3MF_MapOverlay`、`V3MF_Config` 及 `V3PerfSessionV1` 服务表，覆盖 API 版本门控、关闭开关零订阅零分配、热键切换与鼠键捕获仲裁、Resize 与设备丢失/重建（含 `RetiredArrowSlots` 永久扣配额）、`DXGI_ERROR_DEVICE_REMOVED` 后处理退避、换档同设备复用、8,192 配额耗尽 `V3MF_EQUOTA` 降级、服务撤销防 UAF、ABI 不兼容降级与双插件共存故障隔离。实际游戏渲染画质、窗口焦点与多模组并存仍需在实机环境中验证。
