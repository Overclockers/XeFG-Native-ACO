# E100 · 原生分辨率（`rw == w, rh == h`）Native ACO 图像路径与 MotionMap 解锁

在默认配置下（`halfInputs = true`），当游戏以**原生分辨率**（`rw == w, rh == h`，不经超分）输入深度与运动矢量时，`FrameGenerator.cpp` 中的 `CaptureInputs` 会先将深度与运动矢量降采样至精确半分辨率（`(w+1)/2 × (h+1)/2`，例如 4K → 1920×1080、1440p → 1280×720、1080p → 960×540），并标记 `frame.resized = true`。

此前 `FrameGenerator.cpp:1522` 的历史门控因 `older.resized || newer.resized` 直接禁用了整个 `nativeImages`（以及 MotionMap），导致所有原生分辨率游戏都无法走 RDNA4 Native ACO 图像与 MotionMap 融合路径。随着 E98/E99 解锁全分辨率与任意超分缩放，半分辨率输入已完全落在 `ID_ACO_FEATURE` / `ID_ACO_FEATURE_8BIT` + `MotionMap` + `tail-map.elf` 的原生支持范围内。

---

## 改动摘要

- `src/FrameGenerator.cpp`：将 `older.resized || newer.resized` 限制收窄为 `navi31 && (older.resized || newer.resized)`，在 RDNA4（`!navi31`）上放行经 `CaptureInputs` 转换后的半分辨率深度/运动矢量进入 `nativeImages` 与 `MotionMap`（`scaled(rw, rh)` 与 `supportedFrame` 仍严格校验尺寸、偏移与边界）。

---

## RX 9070 XT 实测结果（128 样本 ABBA，无探针 Release）

测试环境：Windows x64 D3D12，RX 9070 XT (`PCI 1002:7550`)，离线 Tokyo 场景。A 臂为 `XEFG_ACO_MAP=0`（同源 Release，已开启 `nativeImages` 的非 MotionMap 回退），B 臂为 `XEFG_ACO_MAP=1`（MotionMap 激活，`fused-793-map` + `Full Native ACO MotionMap active`，全程零 `[error]`）。

### 1. 像素质量回读（`street_dump.exe`，第 2 帧生成相位 vs A 臂）

| 场景 | 输出格式 | 输入 ← 渲染 (降采样后) | Phase 1 PSNR (≤1 LSB) | Phase 2 PSNR (≤1 LSB) | Phase 3 PSNR (≤1 LSB) | 真实帧 |
|---|---|---|---:|---:|---:|---:|
| `4K_Native_4x` | R10 (`fmt24`) | 3840×2160 ← 3840×2160 (1920×1080) | 73.25 dB (100.00%) | 73.29 dB (100.00%) | 71.78 dB (100.00%) | inf dB (100%) |
| `1440p_Native_4x` | R10 (`fmt24`) | 2560×1440 ← 2560×1440 (1280×720) | 72.66 dB (100.00%) | 72.63 dB (100.00%) | 69.92 dB (100.00%) | inf dB (100%) |
| `1080p_Nat_RGBA8` | RGBA8 (`fmt28`) | 1920×1080 ← 1920×1080 (960×540) | 63.29 dB (100.00%) | 63.50 dB (100.00%) | 62.69 dB (100.00%) | inf dB (100%) |

### 2. GPU 计时（`street.exe`，128 样本 ABBA，正值表示 B 臂更快）

| 场景 | 负载 | FG 均值 A → B (ms) | FG 差值 (%) | 整批均值 A → B (ms) | 整批差值 (ms) |
|---|---|---:|---:|---:|---:|
| `4K_Native_4x` | idle | 3.4382 → 2.8367 | **+0.6015 (+17.49%)** | 4.1883 → 3.5879 | +0.6004 |
| `4K_Native_4x` | async | 4.9936 → 4.1930 | **+0.8006 (+16.03%)** | 8.1934 → 7.3944 | +0.7989 |
| `1440p_Native_4x` | idle | 1.6994 → 1.3854 | **+0.3140 (+18.48%)** | 2.1964 → 1.8825 | +0.3140 |
| `1440p_Native_4x` | async | 3.5467 → 2.9099 | **+0.6368 (+17.95%)** | 5.5118 → 4.8641 | +0.6478 |
| `1080p_Nat_RGBA8` | idle | 1.1419 → 1.0009 | **+0.1410 (+12.35%)** | 1.5720 → 1.4320 | +0.1400 |
| `1080p_Nat_RGBA8` | async | 2.7081 → 2.3357 | **+0.3723 (+13.75%)** | 4.3267 → 3.9477 | +0.3790 |

---

## 结论

仅改动 1 行门控条件即在 RDNA4 上完整打通原生分辨率（含 10-bit 与 8-bit 输出）的 Native ACO 图像路径与 MotionMap 融合；3 组代表性原生分辨率场景像素质量 100.00% ≤1 LSB，相对已开启 `nativeImages` 的回退路径仍有 **+12.35% 至 +18.48%** 的 FG 加速（整批同步下降 0.14–0.80 ms）。
