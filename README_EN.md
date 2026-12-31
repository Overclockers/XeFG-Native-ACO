![XeFG Native ACO](docs/assets/banner.svg)

<p align="center"><strong><a href="LICENSE">Open source under GPLv3</a> · Official builds are free · Avoid paid reuploads · Keep the original credits</strong></p>

[简体中文](README.md) · **English** · [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases) · [Issues](https://github.com/Overclockers/XeFG-Native-ACO/issues)

This AMD-focused fork of [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) (currently synced to upstream **`build-36`**) adds a **Dedicated ACO** switch. Upstream brings Intel XeFG to OptiScaler at up to 6× frame generation; this fork replaces the neural network and image composition passes with GPU kernels compiled specifically via ACO for select AMD GPUs on native Windows DirectX 12 to further reduce frame-generation overhead.

### Highlights (`v14-preview`)

- **Navi 32 (`RX 7700 XT / 7800 XT`, PCI `1002:747E`) Dedicated ACO Support**: Admits `1002:747E` into the existing `gfx1100` RDNA3 ACO path (with automatic `740 clear` + `792 WMMA` hardware self-tests on first use). Verified on real RX 7700 XT hardware (~6% lower GPU frame-gen time).
- **RDNA4 `HUD+UI` Centre-Cropped `tailOutput` Store + Targeted UAV Barrier**: When HUD-less input and UI interpolation (`runCentre`) are active, `tail-map-still` restricts `tailOutput` writes strictly to the centre square (eliminating 98.2% of wasted VRAM writes, saving ~98 MB/real-frame at 4K 4×) and narrows the UAV barrier before `centre-blend` to the output resource. 100% bit-exact (`inf dB`), improving 4K HUD+UI 4× Async FG mean by `0.89%` and 1440p HUD+UI `later`/`P95` by `0.84%–0.97%`.
- **Full 19-ELF Native ACO Pipeline on RDNA4**: Covers optical-flow and fusion networks, `16×16` grouped-read `MotionMap`, `GROUPED` `StemMap`, `quarters` sub-cell edge repair, HDR16 scRGB / HUD-less direct output, and the **complete 5-pass Native ACO Cleaner UI pipeline** (`still-ui-detect`, `panels-detect`, `still-ui-known`, `panels-found`, `still-ui-grown`, `tail-map-still`, `centre-blend` — zero HLSL DXIL Cleaner UI detection passes remaining on RDNA4).
- **`16×16` MotionMap + `d16` Packed FP16 Composition + 4 KB Bitmap Fast Path**:
  - `motion-map-noedge` upgraded to `16×16` (1 cell/thread) with 256-thread coalesced `18×18` LDS loads and grouped 5-way/9-way reads (VGPR `72 → 48`); `stem-map-whole` adopts branchless 9-way `FlowOf` and 64-bit grouped `MapBuf2` reads.
  - Non-scRGB `tail-map*` / `tail-map-still` paths use packed FP16 `d16` sample/load/store and deferred masking (keeping all 6 texture samples overlapped in flight, `72.1–72.4 dB` PSNR visually lossless on SDR/HDR10), while 16-bit HDR scRGB stays full FP32 (100% bit-exact).
  - `still-ui-grown` (`10×10` LDS tile cache) emits a `≤ 4 KB` L0 summary bitmap so `tail-map-still` can branchlessly pre-scan `6×5` cells across 4 idle WMMA threads and bypass Cleaner UI work on clean regions while overlapping detection with StemMap / U-Net.
- **Full Upstream `build-31` ~ `build-36` Parity**:
  - `Sharper edge` option (on by default, synced into ACO MotionMap and StemMap)
  - Cleaner UI panel neighborhood anchoring (prevents lit walls/roads from false-triggering panels) and 3-pass center detection (prevents doubling of moving markers and scope reticles)
  - RenoDX compatibility (Cleaner UI root signature trimmed to 61/64 DWORDs)
  - Distortion field support (`DistortInputs`, improving image quality in games like Monster Hunter Wilds)
  - UTF-8 path handling (fixes non-ASCII path crashes) and built-in **SpeedTest** tab
- **Works Under OptiScaler GPU Spoofing**: Queries true hardware PCI IDs via DXCore `HardwareID` so AMD optimizations stay active even when spoofing an NVIDIA GPU.

## Compatibility

Dedicated ACO requires **Windows x64 and native DirectX 12** with [OptiScaler v10](https://github.com/optiscaler/OptiScaler-nightly/releases).

- **RX 9000 series (RDNA4, `1002:755x` / `1002:759x`)**: Full 2×–6× Native ACO support (MotionMap, `quarters`, Cleaner UI, `Sharper edge`, HDR16 scRGB, HUD-less, and upscaled inputs). Unverified SKUs or new drivers automatically run a `740` + `792` GPU safety self-test on first use.
- **RX 7900 / 7800 / 7700 series (RDNA3, Navi 31 `1002:744C` & Navi 32 `1002:747E`)**: Experimental 2×–6× Dedicated ACO (requires a recognized XeFG `1.3.1` runtime), running automatic `740` + `792` GPU safety self-tests on first use, with optional `Tail fusion` and `Direct output` (see [layout results](experiments/native-aco/results/navi31-layout.md) and [tail fusion notes](experiments/native-aco/results/navi31-tail.md)). Test offline first.

## Quick start

**[Download the latest preview (v14-preview)](https://github.com/Overclockers/XeFG-Native-ACO/releases/tag/v14-preview)** (or browse all [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases)). RX 9000 and RX 7900/7800/7700 share `XeFG-ACO-v14-preview-x64.zip`; if you need to revert to the prior release, use `XeFG-ACO-v14-rollback-x64.zip` from the same release page. Follow [upstream’s installation guide](https://github.com/FakeMichau/dlssg-to-xefg#installing) for OptiScaler v10 first and avoid online games protected by anti-cheat.

1. Exit the game, back up the original DLL outside the game directory, and replace it with `dlssg_to_xefg_intel_is_better.dll` from the archive. Relative to `OptiScaler.ini`, the usual path is:

   ```text
   OptiScaler\custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll
   ```

2. Open **OptiScaler → Plugins → dlssg-to-xefg**:
   - Leave `Variant` on `Auto` (or `WMMA (AMD)`)
   - Check **`Dedicated ACO`**
   - Optionally tune `Cleaner UI strength` (`100%` default, `0%` off) and `Sharper edge` (on by default)
3. Return to gameplay and verify **`Full ACO: active (dedicated)`** in the status panel.

<details>
<summary>Troubleshooting and rollback</summary>

- `ACO: network only`: Only the neural network runs on ACO (e.g., an unsupported resolution, format, or pass configuration).
- `ACO: off`: Hover over the disabled checkbox or status line to see the reason.
- Uncheck `Dedicated ACO` to fall back to upstream kernels. If the game fails to start, close it and restore your backup or install the rollback archive.
- When opening an issue, include your GPU, driver version, game, and panel status, and copy `dlssg_to_xefg_intel_is_better.log` next to the DLL before restarting (redact personal paths first).

</details>

<details>
<summary>Performance and image checks</summary>

- **`v14-preview` (RDNA4 HUD+UI centre-cropped `tailOutput` + targeted UAV barrier + Navi 32 support)**:
  - RX 9070 XT correctness: **100% bit-exact (`inf dB`)** vs `v13-preview` across all tested cases (0 errors); offline throughput (12-run `AAAAABBABAAB`):
    - `4K HUD+UI 4× Async`: FG mean **−0.89%** (`4.554 → 4.513 ms`, `first −1.57%`, `P95 −1.07%`)
    - `4K HUD+UI 4× Idle`: FG mean **−0.37%** (`3.068 → 3.056 ms`)
    - `1440p HUD+UI 4× Async`: FG mean **−0.48%** (`3.036 → 3.021 ms`, `later −0.84%`, `P95 −0.97%`)
    - `4K Upscaled 4× Async` (non-HUD+UI control): parity (`+0.18%` within `0.016 ms` noise, `later −0.13%`)
  - RX 7700 XT (`1002:747E`, driver `32.0.32031.5009`, 1440p 6× in-game): passed `740 clear` + `792 WMMA` self-tests, GPU frame-gen time `6.30–6.37 → 5.94–5.96 ms` (~**+6%**).
- **`v13-preview` (RX 9070 XT, upstream `build-36` + 16×16/GROUPED MotionMap&StemMap + full ACO Cleaner UI detection + non-scRGB `d16` FP16 compose)**:
  - Correctness regression: Passed all 8 offline checks (`4K SDR SE=1/0`, `4K Overlay`, `4K HUD+UI`, `4K Native Quarters`, `4K CLEAN_UI=0`, `4K HDR16 scRGB`, `1440p Centre UI`); `4K HDR16 scRGB` is **100% bit-exact**, and all 10-bit SDR/HDR10 cases measure **72.14–72.43 dB PSNR** (`max_diff ≤ 2/1023`, 0 errors).
  - Offline throughput (12-run `AAAAABBABAAB`, default Cleaner UI 100% vs `v12-preview`):
    - `4K Native 4× Async (quarters=1)`: FG mean **−1.81%** (`4.665 → 4.581 ms`, `later −2.11%`, `batch −1.04%`)
    - `4K Upscaled 4× Async`: FG mean **−1.02%** (`4.589 → 4.543 ms`, `later −1.74%`, `batch −0.73%`)
    - `1440p Upscaled 4× Async`: FG mean **−0.98%** (`3.040 → 3.011 ms`, `later −1.54%`, `P95 −1.49%`)
    - `4K HUD+UI 4× Async`: `later` mean **−1.89%** (`2.476 → 2.429 ms`)
    - `4K Upscaled 4× Idle`: parity (`2.998 → 2.998 ms`, `−0.03%`)
- **`v12-preview` (vs `v10-preview`)**: `4K 4× Async` FG mean **−2.30%** (`4.807 → 4.697 ms`), `1440p 4× Async` **−2.05%**, `4K 4× Idle` **−0.51%**.
- Historical baseline: In earlier [v4 replay tests](experiments/native-aco/results/aco-unified.md) on RX 9070 XT, all 480 full-frame outputs matched upstream bit for bit. The chart below shows the earlier [R529 4K offline baseline](experiments/native-aco/results/round540-upstream-street.md):

![RX 9070 XT earlier R529 4K offline baseline](docs/assets/throughput-en.svg)

</details>

<details>
<summary>Build the Windows x64 plugin from source</summary>

Requires Visual Studio 2026 (toolset `v145`) and CMake on `PATH`. From a developer command prompt in the repository root, point `AcoSdkInclude` to the directory containing `AmdExtD3DDeviceApi.h`:

```bat
git submodule update --init
git -C third_party/dxil-spirv submodule update --init third_party/spirv-headers subprojects/dxbc-spirv
msbuild dlssg-to-xefg.sln -m -p:Configuration=Release -p:Platform=x64 "-p:AcoSdkInclude=C:\path\to\amd-headers"
```

Output goes to `bin\Release\dlssg_to_xefg_intel_is_better.dll`. Omitting `AcoSdkInclude` builds the standard plugin without Dedicated ACO. Optional flags include `-p:BuildNumber=... -p:BuildCommit=...` and `-p:AcoNavi31TailTest=false`.

Verify bundled kernels and RCDATA slots:

```bat
python experiments/native-aco/verify_resources.py
python experiments/native-aco/rdna4/verify_dll.py bin/Release/dlssg_to_xefg_intel_is_better.dll
```

RDNA4 MotionMap / Cleaner UI ELFs can be reproducibly rebuilt in WSL/Linux via `experiments/native-aco/rdna4/compile_motion_map.py`. See [GPU build coverage](NOTICE.md#gpu-resources) and [offline replay instructions](experiments/native-aco/rdna3/replay/README.md).

</details>

[GPLv3](LICENSE) · [Source and third-party credits](NOTICE.md)
