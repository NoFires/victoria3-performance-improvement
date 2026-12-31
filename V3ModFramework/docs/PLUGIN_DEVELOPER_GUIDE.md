# V3ModFramework 插件开发者指南

本文档面向希望使用 C 或 C++（亦可经 C ABI 接入 Rust）为《维多利亚 3》编写原生 DLL Mod 的开发者。

---

## 1. 架构概览与三大参考源融合设计

| 能力维度 | 吸收的设计优势 | V3ModFramework 的落地方案 |
| :--- | :--- | :--- |
| **加载与 `V3Performance v0.5.4` 共存** | 兼容 `V3Performance` 的 `chain_dll.txt` / `version_orig.dll` 规范 | 构建分离出零 `version` 导出的 `v3mod_framework.dll`（供 `V3Performance` 链式加载，零导出覆盖开销）与满 17 导出的独立 `version.dll`；采用无 `SuspendThread` 的单指针原子 `PeekMessageW` IAT 同步点，彻底根除双 MinHook 并发挂起线程死锁，保证所有模式下插件均在**游戏主线程**完成初始化。 |
| **安全插件 SDK 与抗更新定位** | 吸收 `v3x` 的 Append-Only C ABI、`hook_safe` 与 Fail-Closed Anchor | 提供 `V3MF_API` 版本化函数表（`V3MF_HAS` 宏检测）、支持最多 8 个插件共享同一引擎函数的 Win64 通用寄存器保存 Thunk（`hook_safe`）、基于 `.rdata 字符串 -> RIP XREF -> .pdata 函数头 -> Prologue 校验` 的 `V3mfAnchor` 定位器，以及基于帧级 SEH `__try/__except` 的异常隔离与失败自动回滚。 |
| **播放集联动与依赖编排** | 吸收 `Victoria3NativeLoader` 的只读 SQLite / `content_load.json` 与 DAG 排序 | 宿主运行时直接解析玩家当前播放集的 `content_load.json`，按 Mod 启用顺序自动扫描每个已启用 Mod 下的 `native\*.dll`；结合离线 PE 清单（`v3mf_plugin_manifest`）与 `plugin.json` 执行 **DAG 拓扑依赖排序**，并兼容直接加载导出 `V3NL_PluginInit` 的旧插件。 |

---

## 2. 最小完整插件示例

### 2.1 纯 C11 写法

```c
#include "v3mf.h"
#include "v3mf_anchor.h"
#include "v3mf_safe.h"

#define TAG "my_sample"

/* 编译期静态清单：宿主在 LoadLibraryW 之前直接从磁盘 PE 文件读取核验 */
V3MF_PLUGIN_MANIFEST_EX(
    "author.my_sample",                         /* 唯一插件 ID */
    "1.0.0",                                    /* 插件版本 */
    "YourName",                                 /* 作者 */
    "Sample safe hook & console command mod",   /* 简介 */
    "release/1.15*",                            /* 兼容游戏版本匹配串 */
    NULL,                                       /* 前置依赖插件 ID（多个用 ; 分隔） */
    "hook",                                     /* 权限声明：仅使用 hook */
    V3MF_FLAG_MULTIPLAYER_SAFE,                 /* 标记不破坏联机同步 */
    1u                                          /* 最低需要 V3MF_API_VERSION 1 */
);

static const V3MF_API *g_api = NULL;
static volatile LONG64 g_call_count = 0;

static void on_target_pre(V3MF_HookCall *call) {
    (void)call;
    InterlockedIncrement64(&g_call_count);
}

static void cmd_sample_info(const char *args, void *user) {
    (void)args;
    (void)user;
    g_api->print("[%s] game=%s (%s), calls=%lld, dir=%s",
                 TAG,
                 g_api->game_version(),
                 g_api->game_build_id(),
                 (long long)InterlockedCompareExchange64(&g_call_count, 0, 0),
                 g_api->plugin_dir_utf8());
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    g_api = api;
    if (!V3MF_HAS(api, hook_safe)) {
        return V3MF_EFAIL;
    }

    V3mfAnchor anchors[] = {
        {
            .name = "ironman_console_check",
            .anchor_string = "No Console commands in ironman!",
            .ida_pattern = NULL,
            .xref_mode = 0,
            .disp_offset = 0,
        }
    };

    /* Fail-Closed：只要任何锚点未找到或不唯一，立即放弃安装并返回非 0 触发干净回滚 */
    if (v3mf_anchor_resolve_all(api, TAG, anchors, 1) != 0) {
        return V3MF_EFAIL;
    }

    if (api->hook_safe(anchors[0].resolved, on_target_pre, NULL, NULL) != V3MF_OK) {
        api->log(V3MF_LOG_ERROR, TAG, "hook_safe installation failed");
        return V3MF_EFAIL;
    }

    api->register_command("sample_info", "Print sample plugin status", cmd_sample_info, NULL);
    return V3MF_OK;
}
```

### 2.2 现代 C++20 写法（`#include "v3mf.hpp"`）

```cpp
#include "v3mf.hpp"

V3MF_PLUGIN_MANIFEST("author.cpp_mod", "1.0.0", "YourName", "C++20 companion plugin", "release/1.15*");

static v3mf::Context g_ctx;

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    g_ctx = v3mf::Context(api, "cpp_mod");
    if (!g_ctx.valid()) return V3MF_EFAIL;

    g_ctx.info("Loaded on Victoria 3 %.*s from %.*s",
               (int)g_ctx.game_version().size(), g_ctx.game_version().data(),
               (int)g_ctx.plugin_dir().size(), g_ctx.plugin_dir().data());
    return V3MF_OK;
}
```

---

## 3. 五条黄金安全铁律

1. **`DllMain` 保持空白或极简**：所有扫描、挂钩、读文件工作一律放在 `v3mf_plugin_load`、`V3MF_EVENT_PLUGINS_LOADED` 事件或 `on_frame` 中完成，切勿在 `DllMain` 内调用 `LoadLibrary` 或创建线程同步锁。
2. **优先使用 `api->hook_safe` 而非手写 `hook_raw`**：
   - 手写 Detour 一旦猜错引擎函数的参数个数（比如把 6 参数函数写成 4 参数），会直接破坏栈上传参导致几分钟后莫名闪退；
   - `hook_safe` 自动转发全部 16 个整数参数槽（`RCX, RDX, R8, R9` + 12 个栈槽）和浮点参数（`XMM0..XMM3`），还允许多个不同作者的 DLL Mod 同时挂载同一个引擎函数而不冲突！
3. **坚持 Fail-Closed（宁可不生效，绝不盲猜地址）**：不要把 `exe + 0x123456` 硬编码写死在插件里。使用 `V3mfAnchor` 先验证字符串、XREF 与函数头特征字节；一旦游戏更新导致匹配失败，返回非 `0`，宿主会自动回滚所有已注册资源并在 `v3mf.log` 中记录原因。
4. **注意线程边界**：
   - `v3mf_plugin_load`、`on_frame`、`run_on_main` 与 `V3MF_EVENT_PLUGINS_LOADED` 保证运行在**游戏主线程**；
   - `hook_safe` 的 `pre`/`post` 回调运行在调用该引擎函数的线程上（经常是后台并行 Tick 工作线程！），务必使用原子操作（如 `InterlockedIncrement64`）保护共享变量，切勿在高频热路径钩子里加慢速全局锁或做磁盘 I/O；
   - 控制台命令回调运行在控制台输入线程上，若需读写游戏主线程状态，请调用 `api->run_on_main(fn, user)` 投递到下一帧主线程执行。
5. **多人联机安全**：任何会改变游戏模拟状态、随机数推进次数或并行分片顺序的插件，**严禁**添加 `V3MF_FLAG_MULTIPLAYER_SAFE` 标志，以免引发联机 OOS（失步）。

---

## 4. 跨插件服务通信（`register_service` / `get_service`）

如果你开发了一个底层能力插件（如自定义脚本解析器或 UI 扩展库），希望供其他 DLL Mod 调用：

1. 在底层插件的 `plugin.json` / `V3MF_PLUGIN_MANIFEST_EX` 中设定固定 ID（如 `"core.my_bridge"`），并在 `v3mf_plugin_load` 中调用：
   ```c
   api->register_service("core.my_bridge.v1", &g_my_bridge_vtable);
   ```
2. 在上层业务插件的 `V3MF_PLUGIN_MANIFEST_EX` 中将 `"core.my_bridge"` 写入 `dependencies` 字段。宿主 DAG 拓扑排序器会保证 `core.my_bridge` 先完成加载，上层插件随后直接调用：
   ```c
   const MyBridgeVTable *bridge = (const MyBridgeVTable *)api->get_service("core.my_bridge.v1");
   ```
   若底层插件因故障被宿主禁用，其名下服务会被自动注销，`get_service` 安全返回 `NULL`。

---

## 5. 离线真机体检（`sdk/v3mf_testkit.h`）

每次发布插件或游戏小版本更新后，无需启动庞大的游戏客户端，编写一个 15 行的测试程序即可离线对着真实 `victoria3.exe` 完成全套锚点验证：

```c
#include "v3mf_testkit.h"

extern int v3mf_plugin_load(const V3MF_API *api);

int main(void) {
    const V3MF_API *api = v3mf_testkit_open_exe(
        "D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\victoria3.exe", 0);
    if (!api) return 1;
    int rc = v3mf_plugin_load(api);
    v3mf_testkit_close();
    return rc;
}
```
