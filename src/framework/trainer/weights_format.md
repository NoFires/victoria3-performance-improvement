# `V3AI` v1 紧凑二进制权重格式契约（与 `v3_hist_smart_ai` C++20/SSE2 100% ABI 对齐）

本文档定义 `trainer/distill_mlp_gbdt.py` 导出、由 `plugins/v3_hist_smart_ai/native/v3ai_inference.hpp`（`v3ai::load_model_from_bytes` & `v3ai::infer_model_sse2`）在 **纯 C++20 + SSE2（零外部运行时 DLL、热路径零堆分配）** 下直接读取并内联推理的二进制模型权重契约（`.bin` / `.v3ai`）。

---

## 1. 安全与对齐准则（Fail-Closed Contract）

1. **字节序与精度**：全文件统一采用 **x86_64 小端序（Little-Endian）**，浮点权重采用 IEEE-754 单精度 `float32`，GBDT 节点采用定长 **16-Byte** `V3AiGbdtNode`。
2. **16-Byte 对齐契约**：
   - 文件头 `V3AiWeightsHeader` 固定 **64 字节（`0x40`）**，Payload 起始偏移恒为 `+0x40`（`64 % 16 == 0`）；
   - 标准特征维数 `F = 24` 时，`feat_mean[24]`（`96 B`）与 `feat_inv_std[24]`（`96 B`）以及后续 MLP `W1[32][24]`（`3072 B`）、`B1[32]`（`128 B`）、`W2[16][32]`（`2048 B`）、`B2[16]`（`64 B`）、`W3[16]`（`64 B`）或 GBDT `V3AiGbdtNode`（每个 `16 B`）全部天然落在 16-Byte 边界上；
   - Payload 末尾自动零填充对齐至 16 字节整数倍（`payload_bytes % 16 == 0`），C++ 端加载入 `alignas(16)` 静态槽位后可直接执行 `_mm_load_ps` 四路 SIMD 点积。
3. **IEEE 802.3 CRC-32 与有限数校验**：
   - 多项式：`0xEDB88320`（标准 zlib / Ethernet CRC-32）；
   - `payload_crc32` 覆盖完整 Payload `[0x40 .. 0x40 + payload_bytes)`；`reserved[2]`（`+0x3C`）额外存放头部前 60 字节 `[0x00 .. 0x3B]` 的 `header_crc32`；
   - C++ 加载器同时验证 Magic `"V3AI"`、Version `1`、CRC-32、每个浮点数的 `isfinite`（拦截 `NaN`/`Inf`）以及 GBDT 子节点索引单调有界（防死循环）；任一不通过立即拒绝并自动回退 `planner` / `vanilla`。

---

## 2. 固定 64-Byte 文件头布局（`V3AiWeightsHeader`）

与 `plugins/v3_hist_smart_ai/native/v3ai_types.h` 逐字节一致：

| 偏移 | C 类型 | 字段名 | 契约说明 |
|---|---|---|---|
| `+0x00` | `char[4]` | `magic` | 固定为 `"V3AI"`（`0x56, 0x33, 0x41, 0x49`，小端 `0x49413356u`） |
| `+0x04` | `uint32_t` | `version` | 格式版本号，固定为 `1` |
| `+0x08` | `uint32_t` | `model_type` | `1`=`MLP`, `2`=`GBDT`, `3`=`MLP_RESIDUAL`, `4`=`GBDT_RESIDUAL` |
| `+0x0C` | `uint32_t` | `feature_dim` | 输入特征维数 `F`（标准 `24`，有效范围 `1..32`） |
| `+0x10` | `uint32_t[4]` | `layer_sizes` | MLP: `[H1(32), H2(16), 1, flags(0x01)]`；GBDT: `[num_trees, nodes_per_tree, flags(0x01), 0]` |
| `+0x20` | `uint32_t` | `payload_bytes` | 从 `+0x40` 起的 16-Byte 对齐 Payload 总字节数 |
| `+0x24` | `uint32_t` | `payload_crc32` | Payload `[0x40 .. 0x40 + payload_bytes)` 的 IEEE 802.3 CRC-32 |
| `+0x28` | `float` | `output_scale` | 输出缩放乘数（`0.0f` 视为 `1.0f`） |
| `+0x2C` | `float` | `output_bias` | 输出加性偏置（GBDT 模式下存放 `base_score`） |
| `+0x30` | `float` | `residual_alpha` | `RESIDUAL` 模式下叠加在 `planner.multiplier` 上的残差混合系数（默认 `0.25f`） |
| `+0x34` | `uint32_t[3]` | `reserved` | `reserved[0..1] = 0`；`reserved[2]`（`+0x3C`）存放头部前 60 字节的 `header_crc32` |

---

## 3. 标准 24 维真实状态特征约定（零 TAG 硬编码）

与 `v3ai_extract_features_inline`（`v3ai_types.h`）完全共享同一特征顺序：

| 下标 | 特征名 | 取值范围与物理语义 |
|---|---|---|
| `0` | `expected_roi` | `[-1.0, 3.0]` 候选建筑单点建造力预期边际净收益 |
| `1` | `output_price_rel` | `[-0.75, 0.75]` 主产出商品市场相对基价偏离 |
| `2` | `input_shortage_severity` | `[0.0, 1.0]` 核心投入品短缺严重度 |
| `3` | `upstream_bottleneck_relief` | `[0.0, 1.0]` 对本市场核心产业链瓶颈的直接缓解度 |
| `4` | `state_available_labor_norm` | `[0.0, 2.0]` 目标州失业 + 可流动农民劳动力充裕度 |
| `5` | `state_qualified_labor_ratio` | `[0.0, 1.0]` 目标州所需高资质岗位（工程师/技师/文员）充足率 |
| `6` | `state_existing_empty_ratio` | `[0.0, 1.0]` 目标州现有非生计建筑空置率 |
| `7` | `state_infra_balance_norm` | `[-2.0, 2.0]` 目标州基础设施富余/赤字归一化比 |
| `8` | `state_market_access` | `[0.0, 1.0]` 目标州市场接入度 |
| `9` | `state_local_resource_potential` | `[0.0, 1.0]` 目标州本地矿产/林业/耕地剩余禀赋潜力 |
| `10` | `literacy_rate` | `[0.0, 1.0]` 国家识字率 |
| `11` | `scaled_debt_ratio` | `[0.0, 1.5]` 国家债务 / 信用上限比 |
| `12` | `interest_to_income_ratio` | `[0.0, 1.0]` 周利息支出 / 周总收入 |
| `13` | `net_treasury_ratio` | `[-1.0, 1.0]` 周净收支平衡 / 周总收入 |
| `14` | `cash_reserves_ratio` | `[0.0, 1.0]` 国库现金储备充盈比 |
| `15` | `tax_waste_ratio` | `[0.0, 1.0]` 行政赤字/征税容量浪费比 |
| `16` | `econ_modernity` | `[0.0, 1.0]` 经济体制现代度（传统主义=`0.0` .. 自由放任=`1.0`） |
| `17` | `land_mobility` | `[0.0, 1.0]` 土地法劳动力流动自由度（农奴制=`0.0` .. 商业化农业=`1.0`） |
| `18` | `gov_ig_industrial_minus_trad` | `[-0.5, 1.0]` 在朝实业家掌权信号减去 `0.5 *` 地主保守派信号 |
| `19` | `is_heavy_or_advanced` | `{0, 1}` 候选是否为钢铁/化工/动力机械等高阶重工业 |
| `20` | `is_extraction_or_tools` | `{0, 1}` 候选是否为矿山/伐木/工具工坊上游基础链 |
| `21` | `is_infra_or_admin` | `{0, 1}` 候选是否为铁路/港口/政府行政基建类 |
| `22` | `is_rural_or_light` | `{0, 1}` 候选是否为农牧种植园/轻工消费品类 |
| `23` | `max_upstream_core_shortage` | `[0.0, 0.75]` 市场煤/铁/工具/木材四大基础投入品最高溢价率 |

---

## 4. Payload 内存布局详解

当 `flags & 0x01`（`V3AI_WEIGHT_FLAG_HAS_NORM`）置位时，Payload 起始处固定存放输入 Z-Score 归一化参数：
1. `+0x40`: `float feat_mean[F]`（当 `F=24` 时为 `96 B`）
2. `+0x40 + 4*F`: `float feat_inv_std[F]`（当 `F=24` 时为 `96 B`）
3. 特征归一化：`x_norm[i] = (raw_features[i] - feat_mean[i]) * feat_inv_std[i]`（尾部 `F .. F_pad4-1` 置 `0.0f`）。

### 4.1 紧凑 2 层 MLP（`model_type == 1` 或 `3`，标准 `24 -> 32 -> 16 -> 1`）

在 `feat_inv_std` 之后依次紧密排列（以 `F=24, H1=32, H2=16` 为例，总文件大小 **5,648 字节**）：
1. `W1`: `float[H1][F]`（行主序，`32 * 24 * 4 = 3072 B`，加载进 `alignas(16) mlp_w1[64][32]`）
2. `B1`: `float[H1]`（`128 B`），隐层 1 激活 `h1 = max(0.0f, W1 * x_norm + B1)`
3. `W2`: `float[H2][H1]`（行主序，`16 * 32 * 4 = 2048 B`）
4. `B2`: `float[H2]`（`64 B`），隐层 2 激活 `h2 = max(0.0f, W2 * h1 + B2)`
5. `W3`: `float[H2]`（`64 B`）
6. `B3`: `float`（`4 B`）+ `12 B` 零填充对齐至 `16 B` 边界
7. 输出标量：`y = (dot(W3, h2) + B3) * output_scale + output_bias`。

### 4.2 定长树集成 GBDT（`model_type == 2` 或 `4`）

在 `feat_inv_std` 之后紧密排列 `num_trees * nodes_per_tree` 个 **16-Byte `V3AiGbdtNode`**（默认 `depth=3 -> nodes_per_tree=15`，上限 `<= 31`）：

```c
typedef struct V3AiGbdtNode {
    int16_t  feature_idx;        /* 分裂特征下标 [0, F-1] (is_leaf == 0 时有效) */
    int16_t  left_child;         /* x_norm[f] <= threshold_or_value 时的子节点下标 (2*i + 1) */
    int16_t  right_child;        /* x_norm[f] >  threshold_or_value 时的子节点下标 (2*i + 2) */
    uint16_t is_leaf;            /* 0 = 内部节点, 1 = 叶子节点 */
    float    threshold_or_value; /* 内部节点为分裂阈值, 叶子节点为预乘 lr 后的叶子增量 */
    uint32_t reserved;           /* 恒为 0 */
} V3AiGbdtNode; /* sizeof == 16 bytes */
```

每棵树从 `idx = 0` 出发遍历至 `is_leaf != 0` 累加叶子值 `sum`，最终输出：`y = sum * output_scale + output_bias`。
