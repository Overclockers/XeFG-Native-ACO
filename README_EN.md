<div align="center">

![XeFG Native ACO](docs/assets/banner.svg)

[简体中文](README.md) · **English**

[![GPLv3](https://img.shields.io/badge/license-GPLv3-383442)](LICENSE)
![Windows x64](https://img.shields.io/badge/Windows_x64-D3D12-383442)
![RDNA](https://img.shields.io/badge/RDNA-3_%2F_4-e33550)
![v4](https://img.shields.io/badge/v4-preview-e33550)

**[Upcoming release](#release) · [Compatibility](#support) · [Quick start](#install) · [Benchmarks](#perf) · [Feedback](#feedback)**

</div>

# XeFG Native ACO

I wanted frame generation to run a little faster on my 9070 XT. Six hundred experiments later, here we are.

At 4×, the GPU has to generate three frames for every frame the game renders. How much time could I shave off those three frames while keeping every pixel identical to upstream?

This is an AMD-focused fork of [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg). I used Mesa’s ACO compiler to generate native GPU code for specific RDNA chips and packed it into a single OptiScaler plugin. You can try it by checking **Dedicated ACO** in the game menu. You don’t need to compile shaders yourself.

<a id="release"></a>

> [!IMPORTANT]
> **The v4 preview has no public release yet.** Once published, look for `dlssg-to-xefg-aco-unified-x64.zip` under GitHub Releases. GitHub’s automatic source archives contain source code. Already running upstream? [Skip to the DLL swap](#install).

## What changes in this fork?

| Feature | Upstream | This fork |
|---|---|---|
| Route DLSS Frame Generation input to Intel XeFG at up to 6× | Yes | Yes |
| OptiScaler menu, shared optical flow, half-resolution motion vectors and depth | Yes | Yes |
| AMD matrix acceleration | Includes WMMA | Adds optional native ACO kernels alongside existing implementations |
| ACO diagnostics | — | Reports full, network-only or inactive acceleration and explains why |

Upstream supports DX12 and Vulkan. **Dedicated ACO requires native D3D12 on Windows x64**. If you just want multi-frame generation or mainly play on Linux / Proton, upstream is a good place to start.

<a id="perf"></a>

## How much faster?

In a 4K offline street scene on an RX 9070 XT, output throughput at 4× rose from **186.30 to 195.20 FPS**. This historical test compared R529 with upstream [`03f7b5c`](https://github.com/FakeMichau/dlssg-to-xefg/commit/03f7b5c9b8fc5ee5ce2b8eadc2fb67e7b800f8e6). It does not predict in-game FPS on v4.

![R529 offline throughput gains from 2× through 6× were 1.70%, 2.75%, 4.78%, 5.63% and 6.64%](docs/assets/throughput-en.svg)

| Multiplier | Upstream FPS | R529 FPS | Gain |
|---|---:|---:|---:|
| 2× | 110.60 | 112.48 | +1.70% |
| 3× | 151.92 | 156.09 | +2.75% |
| 4× | 186.30 | 195.20 | +4.78% |
| 5× | 216.78 | 229.00 | +5.63% |
| 6× | 243.26 | 259.41 | +6.64% |

Both builds ran the same animation, jitter sequence and GPU workload with 2560×1440 motion vectors and depth, and 3840×2160 output. I reversed the run order at each multiplier and measured 480 batches per run after 64 warm-up batches. Throughput counts rendered and generated frames together. [Method and timings](experiments/native-aco/results/round540-upstream-street.md)

**What happened in a game?** In a [4K 4× retest of Where Winds Meet](experiments/native-aco/results/yysls-4x-game-gap.md), two earlier builds, R382 and R510, were effectively tied. Normal GPU time for all three generated frames averaged 6.174 and 6.148 ms respectively. R510 also had one long stall. Without presentation data, I can’t tell how long it lasted on screen.

**What did I verify on v4?** On an RX 9070 XT with driver `32.0.32031.5009` and XeFG `1.3.1.78`, **all 480 full-frame outputs matched upstream bit for bit** in replay tests including 4K at 2×–6×. The timing comparison covered v3 and v4 only. In-game performance against upstream still needs testing. [v4 validation](experiments/native-aco/results/aco-unified.md)

<a id="support"></a>

## Will it work on my GPU?

| GPU used by the game | Dedicated ACO |
|---|---|
| RX 9070 series · `1002:7550` | Tested primarily on the RX 9070 XT at 4K, 2×–6×. Full acceleration depends on the driver and game inputs. |
| RX 7900 series · `1002:744C` | **Experimental. Specific 4K 4× inputs only. Untested on physical RX 7900 hardware.** |
| Other devices or failed self-checks | Dedicated kernels stay off. Standard XeFG depends on your game and plugin setup. |

> [!WARNING]
> The experimental 7900 path may cause visual corruption, black screens or driver resets. Save your work first. Check the game’s modding rules before replacing DLLs and avoid testing in online games protected by anti-cheat.

<details>
<summary>RX 7900 owners — why selecting 4K and 4× may not be enough</summary>

The textures the game supplies must also match. All of these conditions apply together.

- A recognized default XeFG 1.3.1 model at 4×. Disable dynamic resolution to keep dimensions fixed.
- Full-frame 3840×2160 color input and output in `R10G10B10A2_UNORM`. This format alone doesn’t establish that HDR is active. In-game HDR still needs testing.
- Full-frame 2560×1440 depth and motion vectors, reversed depth and motion vectors without jitter.
- Enable `Share flow nets between fake frames` and `UI interpolation`. Disable `Debug lines`.

The engine controls some of these inputs. If your settings look right and ACO stays off, please send the panel message and log.

</details>

<a id="install"></a>

## Install or roll back

### Already using dlssg-to-xefg?

1. Exit the game. Find the plugin DLL OptiScaler actually loads and **back it up outside the game directory**. Relative to the folder containing `OptiScaler.ini`, the usual path is

   ```text
   custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll
   ```

2. Replace that file with the identically named DLL from the v4 archive. The archive has no `custom` directory tree. Keep your existing `libxess_fg.dll`, `libxell.dll` and configuration files.
3. Launch the game and open **OptiScaler → Plugins → dlssg-to-xefg**. Enable `Network port`, set `Wave matrices` to `Auto` or `AMD intrinsics`, then check `Dedicated ACO`. It defaults to off on a fresh install. Upgrades preserve your choice.
4. Enter gameplay, wait for a generated frame and [check the status](#status). Toggling ACO rebuilds the XeFG context. Wait for GPU timings to return before comparing runs.

**To roll back**, uncheck `Dedicated ACO`. If the game won’t start, close it and restore the original DLL from your backup.

<details>
<summary><strong>New to OptiScaler? Start here.</strong></summary>

1. Follow the [OptiScaler installation guide](https://github.com/optiscaler/OptiScaler/wiki/Installation) for your game. Check that you can open the menu and locate `OptiScaler.ini`.
2. Extract the [upstream plugin release](https://github.com/FakeMichau/dlssg-to-xefg/releases) beside `OptiScaler.ini` so it creates the `custom` folder. Unless the game provides it, place `libxess_fg.dll` from XeFG 1.3.1 or 1.3.4 there too. The experimental 7900 path requires 1.3.1.
3. Pick an input route in OptiScaler.

   | Game setup | Settings |
   |---|---|
   | Built-in DLSS Frame Generation | Set `FG Input` to `DLSSG via Nvngx` and `FG Nvngx` to `dlssg-to-xefg`. Enable DLSS Frame Generation in the game. |
   | Other inputs | Choose `OptiFG (Upscaler)` or `FSR 3.1 FG` for `FG Input`, set `FG Output` to `DLSSG` and `FG Nvngx Replacement` to `dlssg-to-xefg`. This route also needs Streamline DLLs in OptiScaler’s `streamline` folder. |

4. Click **Save Settings** and restart the game. Get upstream frame generation working before [installing v4](#install). That gives you a working baseline if anything goes wrong.

</details>

<a id="status"></a>

## Is ACO active?

| Plugin panel | What it means |
|---|---|
| `Full ACO: active (dedicated)` | The last generated frame used dedicated kernels for the network, feature processing and composition. |
| `ACO: network only` | Only the network ran on ACO. Check the reason underneath and compare the game inputs against the requirements. |
| `ACO: waiting for a generated frame` | Enter gameplay and check that frame generation is enabled. |
| `ACO: off` | The dedicated path is inactive. Read the panel message or hover over the disabled checkbox. |
| `Full ACO: failed` | Turn off Dedicated ACO, save the log and restore the original DLL if needed. |

**Start with the defaults** and change one setting at a time. Sharing flow networks at 3× and 4× saves work but can leave artifacts around objects moving off screen. Sharing is always on at 5×, 6× and in constant FPS mode. Leave `Half-res MVs and depth` off initially. At native resolution, enabling it may cost some edge accuracy in motion. If the game supplies a HUD-less image and you see UI ghosting, try disabling `UI interpolation`. The 7900 experiment requires it on.

## Troubleshooting

**Missing plugin tab?** Check for an extra folder level, select `dlssg-to-xefg`, save and restart. If the upstream plugin also fails to load, check your OptiScaler setup first.

**Full acceleration but unchanged FPS?** Frame generation accounts for only part of the GPU workload. Keep the save, camera, resolution, multiplier and frame cap fixed. Once the kernels are ready, alternate between ACO off and on. Record both panel GPU time and game FPS. At 4× the panel sums all three generation phases.

<a id="feedback"></a>

## Help test this build

I’m especially interested in **physical RX 7900 cards** and other driver versions. Even a permanently grey checkbox is worth reporting on the project’s Issues page. The plugin overwrites `dlssg_to_xefg_intel_is_better.log` next to the DLL at launch. **Copy it before restarting** and redact usernames and private paths before sharing.

```text
GPU / PCI ID / driver:
Game, version and graphics API:
Plugin / OptiScaler / XeFG versions:
Output and render resolutions / HDR / dynamic resolution / multiplier:
Exact panel status and tooltip:
Steps to reproduce, expected and observed behavior:
Same-scene GPU time and FPS with ACO off → on (optional):
Attachments: redacted log and panel screenshot
```

## What took so many experiments?

At first I watched the milliseconds in the panel. Then I found that simply switching from continuous submission to 48 submissions per second changed the GPU clock and the timings. So I captured the inputs, reversed the order of the builds and compared the outputs pixel by pixel. The [Where Winds Meet panel investigation](experiments/native-aco/results/yysls-4x-panel.md) walks through that process.

<details>
<summary>Under the hood — ACO, WMMA and a rounding error</summary>

WMMA lets a group of GPU threads cooperate on matrix multiply-accumulate operations, a good fit for this INT8 network. Upstream already uses these instructions. I used Mesa ACO to compile kernels ahead of time for specific chips, tuned their data layouts and scheduling, and packaged the machine code as PAL ELF objects inside the DLL. v4 contains 178 gfx1201 kernels and 42 gfx1100 kernels. At runtime the plugin selects resources for the D3D12 device and checks matrix layout and GPU readback where required.

Floating-point rounding caught me out. Moving a rounding step while handling jittered motion vectors changed pixels. [Round 623](experiments/native-aco/results/round623-jitter.md) restored the rounding point between jitter scaling and subtraction. All 71 previously failing images matched again.

I used AI to help write code and organize experiments. I checked the results against full-frame comparisons, GPU dispatch records and timings taken in both run orders.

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

## Credits and license

Thanks to [FakeMichau](https://github.com/FakeMichau/dlssg-to-xefg) for the upstream implementation, [Nukem9](https://github.com/Nukem9/dlssg-to-fsr3) for the inspiration, and the [OptiScaler](https://github.com/optiscaler/OptiScaler), [Mesa](https://www.mesa3d.org/) and [Intel XeSS](https://github.com/intel/xess) projects.

This project uses [GNU GPL v3](LICENSE). Third-party components retain their own licenses.

[Source and precompiled resource notes](NOTICE.md) · Reports are excerpts and omit raw traces and logs.
