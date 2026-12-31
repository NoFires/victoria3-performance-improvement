# V3ModFramework 插件开发者指南

本文档面向希望使用 C 或 C++（亦可经 C ABI 接入 Rust）为《维多利亚 3》编写原生 DLL Mod 的开发者。

---

## 1. 开发环境与加载方式

- **完整补丁**　在仓库根目录执行 `./build.ps1`。自 v0.5.5 起，标准包中的 `V3Performance.dll` 在性能模块就绪后加载同目录的 `V3ModFramework.dll`。无需再用旧版 `chain_dll.txt` 挂接框架。
- **单独开发**　在仓库的 `src/framework/` 或独立 SDK 根目录运行 [构建与示例命令](../README.md#构建与开发)。下文中的 `include/`、`sdk/` 和 `examples/` 均相对该目录。C 接口见 [v3mf.h](../include/v3mf.h)，C++20 封装见 [v3mf.hpp](../include/v3mf.hpp)。
- **全局插件**　将编译好的插件安装到 `binaries\V3Performance\plugins\`，框架也会检查旧目录 `binaries\V3ModFramework\plugins\`。
- **随 Mod 发布**　将 DLL 与清单放入 `<Mod>\native\`。内置框架仅在 `binaries\V3ModFramework\framework.ini` 的 `[discovery]` 节设置 `scan_enabled_mods=1` 后，才会依据 `content_load.json` 扫描已启用的 Mod。独立版与旧链式版默认开启该选项。

框架读取插件的 `v3mf_plugin_manifest` 和 `plugin.json`，按依赖关系排列加载顺序，并兼容导出 `V3NL_PluginInit` 的旧插件。完整示例见 [C 插件](../examples/01_hello_tick_c/) 和 [C++ 插件与 Paradox Mod](../examples/02_mod_with_dll_cpp/)。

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

## 5. 离线检查游戏文件

运行框架测试前，可将 `V3MF_VIC3_EXE` 指向本机安装的 `victoria3.exe`。未设置时，测试套件会跳过游戏文件检查。离线校验能验证指定版本的文件与插件定位条件，游戏运行时的行为仍需单独测试。

下面的测试程序使用 [v3mf_testkit.h](../sdk/v3mf_testkit.h) 只读映射游戏文件。将它与插件代码一起编译，运行时用第一个参数传入游戏可执行文件的实际路径。

```c
#include "v3mf_testkit.h"

extern int v3mf_plugin_load(const V3MF_API *api);

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    const V3MF_API *api = v3mf_testkit_open_exe(argv[1], 0);
    if (!api) return 1;
    int rc = v3mf_plugin_load(api);
    v3mf_testkit_close();
    return rc;
}
```
