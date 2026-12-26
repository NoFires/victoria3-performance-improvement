---
name: 启动报错 / Bug 反馈
about: 反馈启动报错、卡顿、崩溃、联机或 Mod 兼容问题（请附带 v3perf_error.log）
title: '[Bug] '
labels: bug
---

### 1. 现象简述 / Problem Description
<!-- 简要描述遇到了什么报错或现象，例如双击 Play.exe 报错、过周卡顿、闪退或联机问题 -->

### 2. 问题类型快速勾选 / Quick Checklist
- [ ] **Windows 11「智能应用控制（Smart App Control）」拦截报错 `0xc0e90002`**（提示 `V3Memory.dll` 等“没有被指定在 Windows 上运行”——请先尝试右键压缩包「属性」勾选「解除锁定」后重新解压，或关闭智能应用控制）
- [ ] 启动器（Paradox Launcher / `dowser.exe`）未弹出，或使用了 `Play.exe` 一键直启回退 / `--direct`
- [ ] 游戏内过周卡顿 / 画面掉帧 / 界面操作卡顿
- [ ] 运行期闪退（CTD）
- [ ] 联机（MP）不同步（OOS）、进房缓慢、点击无反应或断线

### 3. 环境信息 / Environment
- **补丁版本 / Patch Version**：`v0.4.2`
- **游戏版本与平台 / Game Version & Platform**：例如 Steam 正版 Victoria 3 `1.15.3`
- **安装位置类型 / Install Location**：例如 `<SteamLibrary>\steamapps\common\Victoria 3\binaries\`（无需贴出本机用户名）
- **是否启用其他 Mod / Other Mods or DLLs**：

### 4. 诊断日志 / Error Log (`v3perf_error.log`)
<!-- v0.4.2 的 v3perf_error.log 会自动记录启动激活链、43 项优化计数、活跃期每 60 秒快照、首 14 天/Top-8 过周卡顿拆解以及 GUI/联机错误（用户目录路径与 SteamID 均已自动脱敏）。请将 <Victoria 3>\binaries\V3Performance\v3perf_error.log（或 %TEMP%\v3perf_error.log）内容粘贴到下方代码块中 -->

```text
（粘贴 v3perf_error.log 内容）
```
