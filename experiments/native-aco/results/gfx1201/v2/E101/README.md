# E101：HUDless 模式（`XEFGD_UI_MODE_BACKBUFFER_HUDLESS`）接入 Native ACO MotionMap 融合管线

## 1. 背景与目标

此前在 `FrameGenerator.cpp`（`mapCandidate`）和 `NetworkPort.cpp`（`NativeImagePass` / `DispatchTailCompose`）中，RDNA4 Native ACO MotionMap 融合路径仅支持 `uiMode <= 1`（无 UI 或自动 UI）。一旦游戏提供 HUDless 颜色缓冲（`uiMode == 4`，即 `XEFGD_UI_MODE_BACKBUFFER_HUDLESS`），`FrameGenerator` 会禁止 `motionMap`，`NativeImagePass` 也会把 `(*words)[14] == 4` 的合成回退到拆分路径（独立执行 `UNet10` 尾层与 `ID_ACO_COMPOSE` / `ID_ACO_COMPOSE_8BIT`），白白损失全链路融合收益。

E101 为 `uiMode == 4` 新增专用融合内核 `tail-map-hudless.elf`（资源 ID `797`），复用现有 8 表根签名 `ID_ACO_TAIL_COMPOSE_ROOT`（无需新增根签名或手写汇编序言），在不影响任何非 HUDless 路径的前提下，将 HUDless 模式（含 10-bit、8-bit 与原生分辨率组合）完整接入 RDNA4 Native ACO MotionMap 融合管线。

## 2. 改动说明

- **`experiments/native-aco/kernels/tail_compose_map.comp`**：
  - 新增 `#ifndef HUDLESS` / `#define HUDLESS 0` 条件编译分支（`HUDLESS=0` 时生成产物与原 `tail-map.elf` 逐字节一致）。
  - 在 `HUDLESS=1` 下，复用闲置的 `set=4`（常规模式下仅用于调试态 `keepTail != 0` 的 `tailOutput`）为 `layout(set=4, binding=0) uniform texture2D hudTex[65536]`，并通过 Push Constant DW 32–33 传入 `hudlessIdx` 和 `backIdx`（相对 `min(Srv8, Srv10)` 的 32-byte 描述符偏移），可兼容任意堆位置与先后顺序的 `hudless`（`Srv 8`）与 `back`（`Srv 10`）描述符。
  - 在 `color()` 末尾精确复现 `src/shaders/SharpBlend.hlsl`（`uiMode == 4`）的 HUD 掩码混合：
    `uiD = clamp(length(scene - shown) * 20.0, 0.0, 1.0)`，`uiS = uiD * uiD * (3.0 - 2.0 * uiD)`，`result = shown + (1.0 - uiS) * (result - scene)`。
- **`experiments/native-aco/rdna4/compile_motion_map.py`**：
  - 扩展离线 RADV/ACO 导出器支持 65536 长度采样纹理数组绑定（类型码 `5`），新增 `tail-map-hudless` 目标（`tables_758_hudless = ['0', '00', '3', '2', '5', '0000', '24', '2']`，`user_data_limit=46`，8 套描述符表完全沿用 `r238` 的 `s[0..12]` ABI）。
  - 使用 `--fixtures .../obj/rdna4-v2/obj/gfx12/fixtures` 编译生成 `experiments/native-aco/elf/tail-map-hudless.elf`（`wave32 vgpr=96 lds=5888 bytes=12804 sha256=b2526c86e62f3bfa`），其余 4 个 ELF 均逐字节 `[MATCH]`。
- **`src/NativeAcoImageIds.h` & `src/NativeAco.rc`**：注册 `ID_ACO_TAIL_MAP_HUDLESS 797` 并打包 `tail-map-hudless.elf`。
- **`src/FrameGenerator.cpp`**：`mapCandidate` 放行 `uiMode == XEFGD_UI_MODE_BACKBUFFER_HUDLESS`（无需额外 `ColorMark::WithCamera` 限制）。
- **`src/NetworkPort.cpp`**：
  - 导入 `port.mapTailHudless`；`NativeImagePass` 在 `r.mapped` 下放行 `(*words)[14] == 4`；`ImagePass` 的 `allowAnyScale` 移除仅限 `ColorMark::WithCamera` 的限制。
  - `DispatchTailCompose` 接收 `hudlessCompose`，校验 `inc == 32`、描述符对齐与索引范围后，将 `set=4` 绑定为 `min(Srv8, Srv10)` 并写入 `hudIndices`（DW 32–33），日志标记 `fused-797-map-hudless`。

## 3. RX 9070 XT 实测结果

测试环境：RX 9070 XT（gfx1201），Release 无探针 DLL，离线 Tokyo 场景开启 `LAB_HUD=1`（`XEFGD_UI_MODE_BACKBUFFER_HUDLESS`）。对照组 A 为 `XEFG_ACO_MAP=0`（Native ACO 拆分路径），受测组 B 为 `XEFG_ACO_MAP=1`（Native ACO MotionMap + `fused-797-map-hudless`），每组 128 样本 ABBA 计时，全部零 `[error]`。

### 3.1 像素回读质量（`street_dump.exe`，A vs B）

| 场景（`LAB_HUD=1`） | 输出 ← 渲染（格式 / 倍率） | p0 PSNR（≤1 LSB） | p1 PSNR（≤1 LSB） | p2 PSNR（≤1 LSB） | p3 PSNR（≤1 LSB） |
|---|---|---|---|---|---|
| `4K_HUDless_4x` | 3840×2160 ← 2560×1440（R10G10B10A2 / 4×） | 70.33 dB（99.81%） | 72.92 dB（100.00%） | 72.50 dB（100.00%） | inf dB（100.00%） |
| `1440p_HUDless_4x` | 2560×1440 ← 1706×960（R10G10B10A2 / 4×） | 70.22 dB（99.77%） | 72.32 dB（100.00%） | 71.87 dB（100.00%） | inf dB（100.00%） |
| `4K_HUDless_RGBA8` | 3840×2160 ← 2560×1440（R8G8B8A8 / 4×） | 64.34 dB（99.98%） | 64.71 dB（100.00%） | 64.54 dB（100.00%） | inf dB（100.00%） |
| `1440p_Nat_HUDless` | 2560×1440 ← 2560×1440（R10G10B10A2 / 4×） | 72.70 dB（100.00%） | 72.69 dB（100.00%） | 69.94 dB（100.00%） | inf dB（100.00%） |

非 HUDless 回归复核（`4K_NoHUD_Reg`，`LAB_HUD=0`）：`p0=70.65 dB (99.87%)`，`p1=72.89 dB (100.00%)`，`p2=72.48 dB (100.00%)`，`p3=inf dB (100.00%)`，无回退。

### 3.2 128 样本 ABBA 性能（`street.exe`，A → B，正值表示 B 更快）

| 场景（`LAB_HUD=1`） | 负载 | FG 均值（ms） | FG 变化 | 整批均值（ms） | 整批变化 |
|---|---|---|---|---|---|
| `4K_HUDless_4x` | idle | 3.9368 → 3.1838 | **+0.7530 ms (+19.13%)** | 4.7043 → 3.9529 | +0.7513 ms |
| `4K_HUDless_4x` | async | 5.8662 → 4.8604 | **+1.0059 ms (+17.15%)** | 8.5610 → 7.5652 | +0.9958 ms |
| `1440p_HUDless_4x` | idle | 1.8608 → 1.5260 | **+0.3348 ms (+17.99%)** | 2.3858 → 2.0509 | +0.3349 ms |
| `1440p_HUDless_4x` | async | 3.7919 → 3.1565 | **+0.6353 ms (+16.75%)** | 5.7115 → 5.0760 | +0.6356 ms |
| `4K_HUDless_RGBA8` | idle | 3.8844 → 3.1452 | **+0.7392 ms (+19.03%)** | 4.6559 → 3.9145 | +0.7414 ms |
| `4K_HUDless_RGBA8` | async | 5.5358 → 4.7353 | **+0.8006 ms (+14.46%)** | 8.2310 → 7.4378 | +0.7932 ms |
| `1440p_Nat_HUDless` | idle | 1.7837 → 1.4396 | **+0.3442 ms (+19.30%)** | 2.3538 → 2.0102 | +0.3436 ms |
| `1440p_Nat_HUDless` | async | 3.6656 → 3.0041 | **+0.6615 ms (+18.05%)** | 5.8446 → 5.2113 | +0.6332 ms |

## 4. 结论

保留全部 E101 改动。HUDless 模式在 4K/1440p、10-bit/8-bit 以及原生分辨率组合下均稳定命中 `fused-797-map-hudless`，FG 耗时降低 **14.46%–19.30%**（4K async 最高节省 **1.0059 ms**），且像素误差控制在 64–73 dB PSNR（≥99.77% ≤1 LSB）。
