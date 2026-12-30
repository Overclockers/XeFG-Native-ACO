![XeFG Native ACO](docs/assets/banner.svg)

<p align="center"><strong><a href="LICENSE">Open source under GPLv3</a> · Official builds are free · Avoid paid reuploads · Keep the original credits</strong></p>

[简体中文](README.md) · **English** · [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases) · [Issues](https://github.com/Overclockers/XeFG-Native-ACO/issues)

This AMD-focused fork of [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) (currently synced to upstream **`build-36`**) adds a **Dedicated ACO** switch. Upstream brings Intel XeFG to OptiScaler at up to 6× frame generation; this fork replaces the neural network and image composition passes with GPU kernels compiled specifically via ACO for select AMD GPUs on native Windows DirectX 12 to further reduce frame-generation overhead.

### Highlights (`v12-preview`)

- **Full Native ACO Pipeline on RDNA4**: Covers optical-flow and fusion networks, MotionMap, `quarters` sub-cell edge repair, HDR16 scRGB / HUD-less direct output, and the full reworked Cleaner UI (`tail-map-still`, `centre-blend`, `still-ui-grown`).
- **Low-Overhead 4 KB Bitmap Cleaner UI Fast Path**: `still-ui-grown` (`10×10` LDS tile cache) emits a `≤ 4 KB` L0 summary bitmap so `tail-map-still` can branchlessly pre-scan `6×5` cells across 4 idle WMMA threads and bypass Cleaner UI work on clean regions while overlapping detection with StemMap / U-Net.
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
- **RX 7900 series (RDNA3, `1002:744C`)**: Experimental 2×–6× Dedicated ACO with optional `Tail fusion` and `Direct output` (see [layout results](experiments/native-aco/results/navi31-layout.md) and [tail fusion notes](experiments/native-aco/results/navi31-tail.md)). Test offline first.

## Quick start

**[Download the latest preview (v12-preview)](https://github.com/Overclockers/XeFG-Native-ACO/releases/tag/v12-preview)** (or browse all [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases)). Both RX 9000 and RX 7900 use `XeFG-ACO-v12-preview-x64.zip`; if you need to revert to the prior release, use `XeFG-ACO-v12-rollback-x64.zip` from the same release page. Follow [upstream’s installation guide](https://github.com/FakeMichau/dlssg-to-xefg#installing) for OptiScaler v10 first and avoid online games protected by anti-cheat.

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

- **`v12-preview` (RX 9070 XT, upstream `build-36` + ACO Cleaner UI 4 KB bitmap fast path)**:
  - Correctness regression: Passed `4K SDR (SHARPER_EDGE=1/0)`, `4K SDR Overlay`, `4K HDR16 scRGB` (0 NaN/Inf), `4K HDR16 Overlay`, `1440p SDR`, `1440p Centre UI`, and `4K CLEAN_UI=0` (0 errors).
  - Offline throughput (12-run `AAAAABBABAAB`, default Cleaner UI 100% vs `v10-preview`):
    - `4K 4× Async`: FG mean **−2.30%** (`4.807 → 4.697 ms`, `later −4.23%`, `P95 −2.94%`)
    - `1440p 4× Async`: FG mean **−2.05%** (`3.123 → 3.059 ms`)
    - `4K 4× Idle`: FG mean **−0.51%** (`3.098 → 3.083 ms`)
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
