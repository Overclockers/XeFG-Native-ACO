# E98 · 1440p / 3440×1440 任意超分缩放解锁与全管线定向 UAV Barrier 证伪

基于 `exp/rdna4-aco-map`（`66c26f2`），本轮完成两项推进：

1. **保留（E98-S1）**：解除 `1440p (2560×1440)` 与 `3440×1440` 在 MotionMap 路径上对固定渲染分辨率（`1706×960` / `2293×960`）的硬编码门控，使两者在平衡档、性能档及动态分辨率（任意超分输入 `0 < rw < w, 0 < rh < h`）下均可直接命中参数化 `tail-map.elf`，同时确保 `XEFG_ACO_MAP=0` 回退时不会误入写死分辨率的 `759`/`788` 内核。
2. **证伪并回退（E98-S2）**：将 `RecordConv`、`RunCoarse`（L0）、`RunRefine`（L0）及 `RunUNet` 内部 12 处全局 `UavBarrier(list)` 收窄为 `UavBarrier(list, dst.buffer.Get())`；100% 逐位一致，但 RX 9070 XT 正/反向（ABBA + BAAB）双轮 160 样本实测均证实 `async` 稳定回退约 2.4%–2.9%，已完整回退。

## E98-S1 保留改动与实测收益

### 改动说明

- `src/FrameGenerator.cpp`：将 `mapCandidate` 从 `qhdTail`（`1706×960`）与 `cellTail`（`2293×960`）拆出，允许 `uhd / qhd / uwqhd` 在满足 `0 < rw < w && 0 < rh < h`、R10、反向深度、Auto UI 与默认计时条件时直接设置 `direct.motionMap = true`；保持 `direct.fuseTail` 与 `direct.cellTailWidth` 仍对应原有非 MotionMap 固定缩放回退。
- `src/NetworkPort.cpp`：在 `ImagePass` 中当 `activeScope->motionMap` 为真时允许 `2560×1440` 与 `3440×1440` 的任意超分渲染尺寸设置 `r.plainTailWidth`；在 UNet 尾层延迟派发门控中允许 `scope->motionMap && r.mapped` 走 `tail-map.elf`，而 `r.mapped == false` 时仅在原有 `scope->fuseTail` 成立时延迟。

### 性能与画质（RX 9070 XT，128 样本 ABBA，MotionMap vs 回退路径）

| 场景 | Idle FG（ms） | Idle 降幅 | Async FG（ms） | Async 降幅 | Async 整批（ms） | 10-bit R10 PSNR（`<=1` 占比） |
|---|---:|---:|---:|---:|---:|---|
| 1440p Performance 4× (`1280×720` 入) | 2.0989 → 1.6452 | **+21.62%** (+0.4537) | 4.1056 → 3.3488 | **+18.43%** (+0.7568) | 9.0761 → 7.3859 (+1.6902) | 71.94 / 71.95 / 71.70 dB (100% / 100% / 99.99%) |
| 1440p Balanced 4× (`1485×835` 入) | 2.0583 → 1.8654 | **+9.37%** (+0.1929) | 3.9348 → 3.6513 | **+7.20%** (+0.2835) | 8.6189 → 7.9451 (+0.6737) | 72.04 / 72.01 / 71.77 dB (100% / 100% / 99.99%) |
| 3440×1440 Performance 4× (`1720×720` 入) | 3.1501 → 2.6217 | **+16.77%** (+0.5284) | 4.9797 → 4.0134 | **+19.40%** (+0.9663) | 9.4695 → 9.8631 (-0.3936) | 72.75 / 72.73 / 71.93 dB (100% / 100% / 100%) |

- 注：`1440p Performance` 与 `3440×1440 Performance` 的降幅高达 16.8%–21.6%，原因是原先非 Quality 缩放比不仅无法进 MotionMap，也无法进 `759`/`788` 尾层融合，只能退回未融合路径；解锁后同时吃满尾层融合与 MotionMap 双重收益。

## E98-S2 证伪与回退：全管线定向 UAV Barrier（4K Quality 4×，160 样本）

将 UNet / Coarse / Refine 内部 12 处单缓冲写入后的 `UavBarrier(list)` 改为 `UavBarrier(list, dst.buffer.Get())`（每 4× 帧约 46 次），在 RX 9070 XT 上与 E98-S1 基线做正反向两轮 160 样本交叉测试：

| 轮次与方向 | 画质（B vs A） | Idle `medFG`（ms） | Async `medFG`（ms） | Async 整批（ms） | 结论 |
|---|---|---:|---:|---:|---|
| 正向 ABBA（A=全局, B=定向） | 100.00% 逐位一致 (`inf dB`) | 3.3590 → 3.4104 (-1.53%) | 5.3072 → 5.4611 (-2.90%) | 7.8065 → 8.0036 (-0.1971) | 定向更慢 |
| 反向 BAAB（A=定向, B=全局） | 100.00% 逐位一致 (`inf dB`) | 3.3916 → 3.3809 (+0.31%) | 5.3132 → 5.1865 (+2.39%) | 7.9043 → 7.5292 (+0.3750) | 全局更慢被证伪，全局更快 |

两轮交叉方向结论一致：在 AMD RDNA 4 DX12 驱动（32.0.32031.5009）下，对串行依赖的内部神经网络张量逐层指定 `pResource != nullptr` 反而比空资源 `UavBarrier(list)` 在 `async` 负载下慢 **2.4%–2.9%**。已完整回退，仅保留 E97 中 `motionMap` 单次定向屏障。
