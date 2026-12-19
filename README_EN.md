![XeFG Native ACO](docs/assets/banner.svg)

<p align="center"><strong><a href="LICENSE">Open source under GPLv3</a> · Official builds are free · Avoid paid reuploads · Keep the original credits</strong></p>

[简体中文](README.md) · **English** · [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases) · [Issues](https://github.com/Overclockers/XeFG-Native-ACO/issues)

This AMD-focused fork of [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) adds a **Dedicated ACO** switch. Upstream brings Intel XeFG to OptiScaler at up to 6× frame generation. I added GPU kernels compiled specifically for select AMD cards to reduce the cost of generating frames.

## Compatibility

Dedicated ACO requires **Windows x64 and native DirectX 12**.

- **RX 9070 series** (`1002:7550`) — tested on the 9070 XT at 4K, 2×–6×.
- **RX 7900 series** (`1002:744C`) — experimental 4K 4× only. Untested on physical cards. Black screens or driver resets are possible.

<details>
<summary>RX 7900 requirements</summary>

Use the default XeFG 1.3.1 model at 4× with dynamic resolution off. The game must supply full-frame 3840×2160 `R10G10B10A2_UNORM` color input and output, 2560×1440 reversed depth and matching jitter-free motion vectors. Enable `Share flow nets between fake frames` and `UI interpolation`. Disable `Debug lines`.

</details>

## Quick start

**[Download the v4 preview](https://github.com/Overclockers/XeFG-Native-ACO/releases/tag/v4-preview)** and select `dlssg-to-xefg-aco-unified-x64.zip`. Follow [upstream’s installation guide](https://github.com/FakeMichau/dlssg-to-xefg#installing) first and check that frame generation works. Avoid online games protected by anti-cheat.

1. Exit the game, back up the plugin outside the game folder and replace it with the same-named DLL from v4. The usual path relative to `OptiScaler.ini` is

   ```text
   custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll
   ```

2. Open **OptiScaler → Plugins → dlssg-to-xefg**. Enable `Network port`, set `Wave matrices` to `Auto` and check `Dedicated ACO`.
3. Enter gameplay and look for **`Full ACO: active (dedicated)`** to confirm full acceleration.

<details>
<summary>Troubleshooting and rollback</summary>

`ACO: network only` means only the network uses ACO. If you see `ACO: off`, hover over the disabled checkbox for the reason.

Uncheck Dedicated ACO to disable acceleration. If the game won’t start, close it and restore the backup. When reporting an issue, include your GPU, driver, game and panel status. Copy the matching `.log` next to the DLL before restarting and redact usernames and private paths before sharing.

</details>

<details>
<summary>Performance and image checks</summary>

In [v4 replay tests](experiments/native-aco/results/aco-unified.md) on the RX 9070 XT, all 480 full-frame outputs matched upstream bit for bit.

The chart shows an [earlier 4K offline benchmark with R529](experiments/native-aco/results/round540-upstream-street.md). In-game FPS gains for v4 versus upstream remain unmeasured.

![RX 9070 XT offline throughput gains of 1.70%–6.64%](docs/assets/throughput-en.svg)

</details>

<details>
<summary>Build the Windows x64 plugin from source</summary>

Use Visual Studio 2026 with toolset v145 and CMake on PATH. From a developer command prompt in the repository root, substitute the directory containing `AmdExtD3DDeviceApi.h`.

```bat
git submodule update --init
git -C third_party/dxil-spirv submodule update --init third_party/spirv-headers subprojects/dxbc-spirv
msbuild dlssg-to-xefg.sln -m -p:Configuration=Release -p:Platform=x64 "-p:AcoSdkInclude=C:\path\to\amd-headers"
```

Output goes to `bin\Release`. For the dual-architecture build, leave `AcoP0Dir` empty and include both sets of native kernel resources. Omitting `AcoSdkInclude` builds the standard plugin without Dedicated ACO.

</details>

[GPLv3](LICENSE) · [Source and third-party credits](NOTICE.md)
