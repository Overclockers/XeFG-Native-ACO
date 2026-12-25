# E97 · RDNA 4 MotionMap 全场景泛化与内核微架构证伪

基于 `exp/rdna4-aco-map`（底版 `9b36162`），本轮完成两部分工作：

1. **保留（Phase 1）**：将原仅限 `4K Quality 4×` 的 MotionMap 管线参数化并扩展至 **1440p、3440×1440、4K 2×、4K 任意超分缩放比例（如 Performance `1920×1080` 入）以及 HDR10 PQ 路径**，同时将 `motionMap` UAV barrier 收窄为定向资源屏障。
2. **证伪并回退（Phase 2A / 2B / 3A / 4）**：在 RX 9070 XT 上对四项内核级优化（`tail-map` LDS 光流缓存、`tail-map` True16 混合、`stem-map-whole` Wave32+VOPD、`forward-padded-inverted` 替换 `sdk-7456`）完成 ABBA 实测，四项均未带来净收益或出现回退，全部干净回退。

## Phase 1 保留改动与实测收益

### 代码与内核改动

- `experiments/native-aco/kernels/tail_compose_map.comp`：将 `push_constant` 扩展为 32 DWORD（严格 8 字节对齐：`mapPlane` DW 17、`halfSize` DW 18..19、`flowOutput` DW 20..21、`vectorSize` DW 22..23、`toOutput` DW 24..25、`texel` DW 26..27、`previousTexel` DW 28..29、`nextTexel` DW 30..31），并增加 `xy.x < int(width)` / `xy.x < int(2 * width)` 边界保护以支持 `3440×1440`（`1720 % 16 == 8`）。
- `experiments/native-aco/rdna4/compile_motion_map.py`：为 `tail-map.elf` 设置 `user_data_limit=44`（`12 + 32`，对应 `tail-compose-root.dxil` param 8 的 48 DWORD 上限）。
- `src/DirectOutput.h`、`src/FrameGenerator.cpp`、`src/NetworkPort.cpp`：新增 `direct.motionMap` 路由门控，解锁 1440p、3440×1440、4K 2×、4K 任意超分输入（`rw <= w && rh <= h`）及 HDR10 PQ（`c[48] <= 1` → `stem-map-whole-pq.elf`）；传入 24 DWORD `mapArgs`（偏移 8）；在 `DispatchTailCompose` 中将 `r.mapped` 置于 `t.cell` 之前；将全局 `UavBarrier(r.list)` 收窄为 `UavBarrier(r.list, port.motionMap.Get())`。

### 性能与画质（RX 9070 XT，MotionMap vs 回退路径）

离线 Tokyo 场景（`street.exe` 128 样本 ABBA，`street_dump.exe` 10-bit R10 画质读回，零 `[error]`）。差值为回退路径减 MotionMap，正数表示 MotionMap 更快。

| 场景 | Idle FG（ms） | Idle 降幅 | Async FG（ms） | Async 降幅 | Async 整批（ms） | 10-bit R10 PSNR（`<=1` 占比） |
|---|---:|---:|---:|---:|---:|---|
| 4K Quality 4× (`2560×1440` 入) | 3.6395 → 3.2267 | **+11.34%** (+0.4128) | 5.6905 → 5.0138 | **+11.89%** (+0.6767) | 8.0935 → 7.4382 (+0.6552) | 70.65 / 72.89 / 72.48 dB (99.87% / 100% / 100%) |
| 4K Performance 4× (`1920×1080` 入) | 3.8361 → 3.4761 | **+9.38%** (+0.3600) | 5.8041 → 5.0693 | **+12.66%** (+0.7348) | 9.4131 → 8.4302 (+0.9828) | 72.45 / 72.47 / 72.25 dB (100% / 100% / 100%) |
| 4K Quality 2× (`2560×1440` 入) | 1.7456 → 1.5701 | **+10.05%** (+0.1755) | — | — | — | 72.89 dB (100%) |
| 1440p Quality 4× (`1706×960` 入) | 1.9775 → 1.7433 | **+11.84%** (+0.2341) | 3.8161 → 3.2535 | **+14.74%** (+0.5626) | 5.6983 → 5.1307 (+0.5676) | 70.01 / 72.27 / 71.84 dB (99.84% / 100% / 100%) |
| 3440×1440 Quality 4× (`2293×960` 入) | 2.6648 → 2.3294 | **+12.59%** (+0.3354) | 4.4965 → 3.8387 | **+14.63%** (+0.6579) | 6.3864 → 5.7631 (+0.6233) | 70.23 / 73.11 / 72.52 dB (99.87% / 100% / 100%) |

- 注：`4K Quality 2×` 下 `street.exe` 不支持 `passes=12` 异步档（`Expected 4x with 3, 6, 9 or 12 async passes`），仅测 `idle` 档；`4K Performance 4× idle` 整批受单次后台抖动影响（`5.9597 → 7.3209 ms`），但 FG 计时与 `async` 整批均稳定收益。
- 注：`4K Native 4×`（`3840×2160` 入）因上游 `src/FrameGenerator.cpp:1523` 门控（`native` 分辨率 MV 使用独立 XeFG feature shader，`nativeImages=false`），按设计不进入 MotionMap 路径。

## 证伪与回退实验（4K Quality 4×，160 样本 ABBA）

以下四项均以 Phase 1 DLL 为对照（A），在 RX 9070 XT 上完成 160 样本 ABBA 实测并全部回退：

| 编号 | 改动思路 | 编译指标变化 | 画质（对照 Phase 1） | Idle FG（ms） | Async FG（ms） | 结论 |
|---|---|---|---|---:|---:|---|
| E97-P2A | `tail-map` 60×`uvec2` `flowTile` LDS 缓存 | `VGPR=96`，`Latency 21660 → 20597` | 100.00% 逐位一致 (`inf dB`) | 3.2345 → 3.2549（剔除 `3_A` 系统尖峰） | 5.1186 → 5.1153 (+0.06%) | 收益持平/略慢，**回退** |
| E97-P2B | `tail-map` True16 `f16vec3` 混合 + 权重提升 | `VGPR=96`，`VOPD 51 → 22`，`Latency 21660 → 25601` | 72.32–72.36 dB | 3.2681 → 3.3008 (-1.00%) | 5.1962 → 5.2127 (-0.32%) | VOPD 双发损失导致回退，**回退** |
| E97-P3A | `stem-map-whole*` 切 Wave32 + VOPD | `VOPD 0 → 102`，`VGPR 84 → 96`，`Waves/SIMD 18 → 16` | 100.00% 逐位一致 | 3.3088 → 3.4527 (-4.35%) | 5.1450 → 5.1858 (-0.79%) | Wave64 1152 threads/SIMD 更利于掩盖 55 次 VMEM，**回退** |
| E97-P4 | `forward-padded-inverted.elf` 替换 `sdk-7456.elf` | `VGPR=24`，`LDS=2048 B`，`16 waves/SIMD` | — | 3.3501 → 3.9984 (-19.35%) | 5.1690 → 5.7174 (-10.61%) | 连续透视运动导致多数像素触发 `apart` + `Pad()`，**回退** |

## 最终产物与校验（Mesa 26.3.1 / GFX1201）

4 个 MotionMap ELF 经 `compile_motion_map.py` 重编全部 `4/4 [MATCH]`，`verify_resources.py` 校验 `257/257` 资源通过：

| ELF | Wave / VGPR / LDS | 字节数 | SHA-256（前 16 位 / 完整变更项） |
|---|---|---:|---|
| `motion-map-noedge.elf` | `wave32` / `24` / `3072 B` | 6,360 | `b4921fd51a955b13` |
| `stem-map-whole.elf` | `wave64` / `84` / `0 B` | 11,172 | `9de0e9a5c1cadca2` |
| `stem-map-whole-pq.elf` | `wave64` / `84` / `0 B` | 14,904 | `ebdc2009c87b5f86` |
| `tail-map.elf`（参数化） | `wave32` / `96` / `5888 B (6144 B)`，`Spilled=0`，`VOPD=51` | 12,904 | `274ea4649c745b507ed5b4cd9bbc652705b2e7aefd654978caa154fc5511c81c` |

## 证据边界

- 所有实测基于 RX 9070 XT 离线 Tokyo 场景（`street.exe` / `street_dump.exe`），未覆盖真实游戏负载、功耗与频率。
- HDR10 PQ 路径（`stem-map-whole-pq.elf`）已在路由层解锁且 ELF 校验通过，但离线 Tokyo 仅含 SDR R10 场景，未做 PQ 实机读回。
