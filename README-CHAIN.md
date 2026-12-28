# Victoria 3 · 链式兼容版（实验）

[English](#english)

适用 Steam Windows x64 1.15.3 单机。若游戏目录已有你信任的第三方 `version.dll`，且它允许改名和延迟初始化，可用这份独立包。无需额外的插件加载工具，渲染设置保持不变。游戏目录没有第三方 `version.dll` 时，选标准包。

**一份 ZIP 可在不同电脑上分别安装**，无需重新编译。包里没有第三方 DLL 或它的哈希，也没有固定 Windows 安装盘符。每位玩家要在自己的电脑上安装。请勿把装好的游戏目录或安装记录复制给其他玩家。

## 安装前

1. 退出游戏和启动器。在 Steam 中选择「管理 → 浏览本地文件」，找到包含 `victoria3.exe` 的 `binaries`。
2. 在游戏目录外备份第三方 `version.dll` 和需要保留的配置。确认原件来自可信来源。它会在游戏进程中运行，格式和哈希检查无法判断它是否安全。必须依赖原名、必须在最初的版本查询前运行或与性能优化修改同一处代码的组件可能无法共用。
3. 如已安装本项目的其他版本，请先用原包卸载。安装器发现 `dxgi.dll`、`version_orig.dll` 等冲突文件时会停止。请先确认文件来源和依赖它的插件，勿覆盖或删除。
4. 将 ZIP 完整解压到游戏目录外，保留原包供卸载。双击脚本优先使用 64 位 PowerShell 7。系统阻止执行时请核实来源和本机策略，勿关闭系统防护。

## 安装和启动

双击 **Install.cmd**，粘贴游戏根目录或 `binaries` 的完整路径。检查显示的文件路径与 SHA-256。信任原件并同意安装时输入大写 `YES`，其他输入取消。脚本只接收该目录已有的 `version.dll`，要求它是普通的 x64 DLL，至少提供 17 个版本接口中的一个。安装时不会运行它。

出现 `Installed` 后，原件留在同一目录，改名为 `version_orig.dll`。新的 `version.dll` 负责转交查询。`V3Performance` 内有五个程序文件和一份由当前 Windows 用户保护的 `.chain-install` 安装记录。不要改名、移动或自行替换这些文件。

保持 Steam 运行，双击 `binaries\V3Performance\Play.exe`，在 15 分钟内启动游戏。打开 `binaries\V3Performance\v3perf_error.log`，使用本次启动的 UTC 时间和相同的 `pid` 对照两条记录。

| 记录 | 含义 |
|---|---|
| `stage=version_chain`、`reason=chain_ready` | 第三方库已载入。`partner_exports` 是接入接口数，`system_fallbacks` 是由系统补齐的数量，两者之和应为 17。 |
| `stage=runtime`、`reason=session_active` | 本次性能核心已激活。仍需在游戏中独立确认第三方功能。 |
| `receipt_invalid` 或 `entry_hash_mismatch` | 原组件未接入。确认使用安装时的 Windows 账户，检查安装记录和入口是否完整。 |
| `partner_missing`、`partner_hash_mismatch` 或 `partner_unsafe_file` | 文件缺失、内容改变或文件类型不安全。停止使用，检查原件和安装包。 |
| `partner_load_failed`、`partner_identity_failed`、`partner_already_present` 或 `partner_no_exports` | 组件加载或校验失败，或没有可用版本接口。不要将游戏能运行视为兼容成功。 |
| 无本次链式记录 | 检查游戏版本、实际入口和目录写权限。目录不可写时检查 `%TEMP%\v3perf_error.log`。 |

从 Steam 普通启动，没有激活环境标记且没有未过期的凭证时，性能核心关闭，链式入口仍会尝试初始化已验证的原组件。上次取消启动后应等待凭证超过 15 分钟。

## 卸载、升级与恢复

关闭游戏和启动器。以安装时的 Windows 账户双击 **原包中的 Uninstall.cmd**，输入同一游戏目录。出现 `Uninstalled` 后，确认原组件已恢复为 `version.dll`。脚本保留日志。升级第三方组件、切换入口、迁移电脑或更换 Windows 账户前先完成卸载。使用过旧版实验包的玩家需用旧包的卸载脚本恢复原件。

如果安装后文件被替换，入口不会自动信任新文件。卸载器发现原件、记录或程序文件不匹配也会停止。请核对备份、安装记录和原包，保留现场。文件移动失败时脚本尝试回滚，若提示回滚不完整，请保留提示中的恢复目录。断电或进程被强制结束时需要人工核实。

## 可选命令行

显式传入游戏目录即表示已确认原件和本次操作，跳过交互提示。以下为两个独立操作，按需选择一条。

```powershell
./install_chain.ps1 -GameDir '<Victoria 3>'
./install_chain.ps1 -GameDir '<Victoria 3>' -Uninstall
```

---

## English

[简体中文](#安装前)

**Experimental chain package for Victoria 3 1.15.3 on Steam, Windows x64, single-player.** Use it only if you trust the existing `version.dll` and the component can be renamed and loaded after startup begins. It requires no separate plugin host and leaves graphics settings unchanged. If the folder has no `version.dll`, use the standard release instead.

### Before installation

1. Exit the game and launcher. In Steam, right-click Victoria 3 and choose **Manage → Browse local files**. Locate `binaries` containing `victoria3.exe`.
2. Back up the existing `version.dll` and settings outside the game folder. The component runs in the game process. File and hash checks cannot establish trust. Components that require their original name, handle the earliest version queries or modify the same code as the patch may be incompatible.
3. Remove any previous installation using its original package. The installer stops if it finds conflicting files such as `dxgi.dll` or `version_orig.dll`. Leave them in place and check which tools installed or use them.
4. Extract this whole ZIP outside the game folder. Keep it for removal. The scripts prefer 64-bit PowerShell 7. If execution is blocked, check the package source and local policy. Keep system protections enabled.

### Install and verify

Open **Install.cmd** without arguments. Paste the game folder or `binaries` path. Review the displayed path and SHA-256. Enter uppercase `YES` to approve the original file and install. Any other reply cancels. The installer checks for a regular x64 DLL with at least one supported version export without executing it.

When you see `Installed`, the original file is present as `version_orig.dll` beside the new `version.dll`. Keep both files, the five programs under `V3Performance` and the account-protected `.chain-install` record together. Use the same ZIP for separate installations on different computers. Do not copy an installed folder or installation record between users.

With Steam running, open `binaries\V3Performance\Play.exe` and start the game within 15 minutes. Find this launch by UTC time in `binaries\V3Performance\v3perf_error.log`. Check both records for the same `pid`.

| Log entry | Meaning or action |
|---|---|
| `stage=version_chain` and `reason=chain_ready` | The original component loaded. `partner_exports` plus `system_fallbacks` should total 17. Check its actual behavior in the game. |
| `stage=runtime` and `reason=session_active` | Performance optimizations are active. |
| `receipt_invalid` or `entry_hash_mismatch` | Verify the installing Windows account, record and entry file. |
| `partner_missing`, `partner_hash_mismatch` or `partner_unsafe_file` | Stop and check the original file against your backup. |
| Other `partner_*` failures | Check the reported error and compatibility requirements. A running game alone does not confirm the component loaded. |
| No chain record | Check the game build and installation path. If the log folder is unwritable, check `%TEMP%\v3perf_error.log`. |

A normal Steam launch without an activation flag or valid token leaves the optimizations off. The chain entry still tries to initialize the approved component. After a cancelled launch, allow over 15 minutes for the token to expire.

### Uninstall, update and recover

Close the game and launcher. Under the installing Windows account, open **Uninstall.cmd** from the original package and select the same directory. After `Uninstalled`, verify that the original `version.dll` is back. Logs remain.

Uninstall before changing entries, updating either package or the original DLL, moving computers or switching Windows accounts. Use the previous uninstaller for older experimental builds. An unexpected replacement will not be approved automatically. If verification or rollback fails, keep the package, backups and any reported recovery folder. Check the files before retrying, especially after power loss or a forced shutdown.

### Optional command line

Supplying the folder explicitly skips the interactive trust prompt. Choose **one** command for the operation you intend.

```powershell
./install_chain.ps1 -GameDir '<Victoria 3>'
./install_chain.ps1 -GameDir '<Victoria 3>' -Uninstall
```
