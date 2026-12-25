# E99 · MotionMap 全分辨率扩展与 8-bit（RGBA8 / BGRA8）输出解锁

在 E97/E98 完成 `tail-map.elf` 参数化并解锁 4K / 1440p / 3440×1440 任意超分缩放后，E99 进一步将 **RDNA4 Native ACO MotionMap（`motion-map-noedge.elf` + `stem-map-whole.elf` + `tail-map.elf`）** 扩展至：

1. **全部 15 档 `SupportedAcoOutput` 输出分辨率**（涵盖 `1280×720`、`1600×900`、`1920×1080`、`1920×1200`、`2560×1080`、`2560×1440`、`2560×1600`、`2880×1620`、`2880×1800`、`3200×1800`、`3440×1440`、`3840×1080`、`3840×1600`、`3840×2160`、`5120×1440`）的任意超分缩放比例（`0 < rw < w, 0 < rh < h`）；
2. **8-bit SDR 输出格式**（`DXGI_FORMAT_R8G8B8A8_UNORM` / `fmt28` 与 `DXGI_FORMAT_B8G8R8A8_UNORM` / `fmt87`），复用既有 MotionMap + `tail-map.elf` 融合链路（typed UAV 由硬件完成 R10 / RGBA8 / BGRA8 写回转换）。

---

## 改动摘要

- `src/FrameGenerator.cpp`：将 `mapCandidate` 门控从 `(uhd || qhd || uwqhd)` + `tenBit` + `ColorMark::WithCamera` 放宽为 `supportedOutput` + `(tenBit || eightBit)` + `(eightBit || mark == NetworkPort::ColorMark::WithCamera)`。
- `src/NetworkPort.cpp`：
  - 在 `Recording` 新增 `plainTailHeight`，UNet 尾部延迟融合与 `NativeImagePass` 统一按 `(plainTailWidth, plainTailHeight)` 匹配全部 `SupportedAcoOutput` 分辨率，并将 `full` 派发检查泛化为 `(fullWidth + 7) / 8 × (fullHeight + 7) / 8`；
  - 将 `ID_ACO_FEATURE_8BIT` 路由进入 `ImagePass` 与 `NativeImagePass` 的 `mapFeat` / `mapEligible` 检查，并将 `ID_ACO_COMPOSE_8BIT` 纳入 `plain` / `compose` 与 `DispatchSeen` 尾部保持判断（避免 `Layer::SdkImage` 在进入 `NativeImagePass` 前被 `other-dispatch` 提前刷出未融合尾部）。

---

## RX 9070 XT 实测结果（128 样本 ABBA，无探针 Release）

测试环境：Windows x64 D3D12，RX 9070 XT (`PCI 1002:7550`)，离线 Tokyo 场景。A 臂为 `XEFG_ACO_MAP=0`（同源 Release 非 MotionMap 回退），B 臂为 `XEFG_ACO_MAP=1`（MotionMap 激活，`fused-793-map` + `Full Native ACO MotionMap active`，全程零 `[error]`）。

### 1. 像素质量回读（`street_dump.exe`，第 2 帧生成相位 vs A 臂）

| 场景 | 输出格式 | 输出 ← 渲染 (倍率) | Phase 1 PSNR (≤1 LSB) | Phase 2 PSNR (≤1 LSB) | Phase 3 PSNR (≤1 LSB) | 真实帧 |
|---|---|---|---:|---:|---:|---:|
| `1080p_Qual_4x` | R10 (`fmt24`) | 1920×1080 ← 1280×720 (4×) | 67.02 dB (99.49%) | 71.88 dB (100.00%) | 72.04 dB (100.00%) | inf dB (100%) |
| `3840x1600_4x` | R10 (`fmt24`) | 3840×1600 ← 2560×1066 (4×) | 72.55 dB (100.00%) | 72.84 dB (100.00%) | 72.36 dB (100.00%) | inf dB (100%) |
| `5120x1440_4x` | R10 (`fmt24`) | 5120×1440 ← 3413×960 (4×) | 71.31 dB (99.93%) | 74.06 dB (100.00%) | 69.05 dB (100.00%) | inf dB (100%) |
| `4K_RGBA8_4x` | RGBA8 (`fmt28`) | 3840×2160 ← 2560×1440 (4×) | 64.33 dB (99.98%) | 64.71 dB (100.00%) | 64.52 dB (100.00%) | inf dB (100%) |
| `1440p_BGRA8_4x` | BGRA8 (`fmt87`) | 2560×1440 ← 1706×960 (4×) | 62.56 dB (99.96%) | 63.25 dB (100.00%) | 63.17 dB (100.00%) | inf dB (100%) |

注：8-bit 格式峰值 `peak = 255`，62.5–64.7 dB 且 `99.96%–100.00%` 像素误差 ≤ 1 LSB 等效于 R10 的 71–74 dB 亚 LSB 精度。

### 2. GPU 计时（`street.exe`，128 样本 ABBA，正值表示 B 臂更快）

| 场景 | 负载 | FG 均值 A → B (ms) | FG 差值 (%) | 整批均值 A → B (ms) | 整批差值 (ms) |
|---|---|---:|---:|---:|---:|
| `1080p_Qual_4x` | idle | 1.4624 → 1.3620 | **+0.1004 (+6.87%)** | 1.9451 → 1.8297 | +0.1154 |
| `1080p_Qual_4x` | async | 3.0705 → 2.5963 | **+0.4742 (+15.44%)** | 4.8033 → 4.3282 | +0.4751 |
| `3840x1600_4x` | idle | 3.8358 → 3.0065 | **+0.8293 (+21.62%)** | 6.6500 → 5.1701 | +1.4799 |
| `3840x1600_4x` | async | 5.5927 → 4.6053 | **+0.9875 (+17.66%)** | 8.9568 → 7.1934 | +1.7634 |
| `5120x1440_4x` | idle | 4.0407 → 3.1402 | **+0.9006 (+22.29%)** | 4.5808 → 3.6689 | +0.9119 |
| `5120x1440_4x` | async\* | 6.3291 → 5.7442 | **+0.5849 (+9.24%)** | 11.3819 → 14.9654 | -3.5834\* |
| `4K_RGBA8_4x` | idle | 4.1831 → 3.4682 | **+0.7149 (+17.09%)** | 7.1240 → 6.5628 | +0.5612 |
| `4K_RGBA8_4x` | async | 5.9120 → 5.1520 | **+0.7600 (+12.85%)** | 8.3601 → 7.6187 | +0.7413 |
| `1440p_BGRA8_4x` | idle | 2.2986 → 1.8201 | **+0.4785 (+20.82%)** | 7.5727 → 4.2082 | +3.3645 |
| `1440p_BGRA8_4x` | async | 3.8874 → 3.5496 | **+0.3378 (+8.69%)** | 9.0616 → 7.8930 | +1.1686 |

\* `5120x1440_4x async` 四臂均出现单帧系统级长尾抖动（`maxBatch` 345–667 ms）拉高了整批均值；按中位数统计，A 臂 `medFG = 6.0397 ms / medBatch = 8.0440 ms`，B 臂 `medFG = 5.8947 ms (+2.40%) / medBatch = 8.0462 ms`（整批中位数基本持平，FG 均值与中位数均为正向收益）。

---

## 结论

E99 在不新增任何离线编译 ELF 的前提下，通过放宽分辨率门控、补齐 `plainTailHeight` 以及打通 `ID_ACO_FEATURE_8BIT` / `ID_ACO_COMPOSE_8BIT` 的尾部保持与融合判断，成功将 RDNA4 Native ACO MotionMap 覆盖到全部 15 档 `SupportedAcoOutput` 分辨率与 `RGBA8`/`BGRA8` 8-bit 输出；5 组代表性实测场景均零报错、亚 LSB 像素一致，FG 加速 **+6.87% 至 +22.29%**。
