<div align="center">

![XeFG Native ACO](docs/assets/banner.svg)

**简体中文** · [English](README_EN.md)

[![GPLv3](https://img.shields.io/badge/license-GPLv3-383442)](LICENSE)
![Windows x64](https://img.shields.io/badge/Windows_x64-D3D12-383442)
![RDNA](https://img.shields.io/badge/RDNA-3_%2F_4-e33550)
![v4](https://img.shields.io/badge/v4-preview-e33550)

**[下载预告](#release) · [兼容性](#support) · [快速安装](#install) · [性能](#perf) · [提交反馈](#feedback)**

</div>

# XeFG Native ACO

我只是想让我的 9070 XT 插帧再快一点，结果折腾了六百多轮。

插帧也要花 GPU 时间。开到 4×，每渲染一帧，显卡还得生成三帧。我想知道，能不能让这三帧算得更快，同时让每一个像素都和上游对得上？

这是基于 [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) 的 AMD 优化分支。我用 Mesa 的 ACO 编译器为特定 RDNA 显卡生成原生 GPU 机器码，把它们打进同一个 OptiScaler 插件。游戏里勾选 **Dedicated ACO** 就能试，不需要自己编译着色器。

<a id="release"></a>

> [!IMPORTANT]
> **v4 测试包尚未公开发布。** 发布后请在 GitHub Releases 找 `dlssg-to-xefg-aco-unified-x64.zip`。GitHub 自动生成的 Source code 是源码包。已有上游插件的玩家可以先看[替换步骤](#install)。

## 这个版本有什么不同？

| | 上游插件 | 本分支 |
|---|---|---|
| 让 DLSS 帧生成输入接入 Intel XeFG，最高 6× | 支持 | 保留 |
| OptiScaler 菜单、共享光流、半分辨率运动矢量和深度 | 支持 | 保留 |
| AMD 矩阵加速 | 已有 WMMA 等实现 | 保留，另加可选的原生 ACO 内核 |
| 查看哪些阶段用上了 ACO | — | 面板区分完整加速、仅网络加速和关闭，并提示原因 |

上游已有 DX12 和 Vulkan 支持。**本分支新增的 Dedicated ACO 仅面向 Windows x64 原生 D3D12**。如果你只想用多倍插帧，或主要在 Linux / Proton 上玩，可以直接从上游开始。

<a id="perf"></a>

## 到底快了多少？

在 RX 9070 XT 的一次 4K 离线街景测试中，4× 输出吞吐从 **186.30 提高到 195.20 FPS**。这是历史版本 R529 对比上游 [`03f7b5c`](https://github.com/FakeMichau/dlssg-to-xefg/commit/03f7b5c9b8fc5ee5ce2b8eadc2fb67e7b800f8e6) 的结果，不能据此推算 v4 在游戏里的帧率。

![R529 离线街景输出吞吐提升，2× 到 6× 分别为 1.70%、2.75%、4.78%、5.63%、6.64%](docs/assets/throughput-zh.svg)

| 倍率 | 上游 FPS | R529 FPS | 提升 |
|---|---:|---:|---:|
| 2× | 110.60 | 112.48 | +1.70% |
| 3× | 151.92 | 156.09 | +2.75% |
| 4× | 186.30 | 195.20 | +4.78% |
| 5× | 216.78 | 229.00 | +5.63% |
| 6× | 243.26 | 259.41 | +6.64% |

两边使用相同的动画、抖动序列和 GPU 工作负载，运动矢量和深度为 2560×1440，输出为 3840×2160。每档交换运行顺序，预热 64 批再测 480 批。吞吐包含真实帧和生成帧。[测试方法与计时汇总](experiments/native-aco/results/round540-upstream-street.md)

**放进游戏会怎样？** 在[《燕云十六声》4K 4× 换序复测](experiments/native-aco/results/yysls-4x-game-gap.md)中，两个历史版本 R382 和 R510 每批生成三帧的正常 GPU 耗时为 6.174 和 6.148 ms，基本持平。R510 还出现过一次长停顿。没有显示端逐帧数据，无法判断屏幕实际停了多久。

**v4 验证了什么？** RX 9070 XT、驱动 `32.0.32031.5009`、XeFG `1.3.1.78` 下，4K 2×–6× 等回放中核对的 **480 份整图输出与上游逐位一致**。本轮计时只对比了 v3，v4 对上游的游戏性能仍待实测。[v4 验证记录](experiments/native-aco/results/aco-unified.md)

<a id="support"></a>

## 我的显卡能用吗？

| 游戏实际使用的 GPU | Dedicated ACO 状态 |
|---|---|
| RX 9070 系列 · `1002:7550` | 主要测试平台为 RX 9070 XT，已复核 4K 2×–6×。能否完整加速还取决于驱动和游戏输入。 |
| RX 7900 系列 · `1002:744C` | **实验性，仅限特定 4K 4× 输入，尚无真卡验证。** |
| 其他设备或自检未通过 | 不启用专用内核。普通 XeFG 仍取决于原有插件和游戏环境。 |

> [!WARNING]
> 7900 实验路径可能导致画面异常、黑屏或驱动重置。先保存工作。替换 DLL 前请确认游戏允许使用插件，避免在有反作弊保护的在线游戏中测试。

<details>
<summary>RX 7900 玩家请先看这里，为什么选了 4K 和 4× 还不够？</summary>

游戏交给插件的纹理也要匹配。下列条件需要同时满足：

- XeFG 1.3.1 可识别的默认模型，4×，关闭动态分辨率以保持尺寸固定。
- 输入颜色和输出均为全幅 3840×2160，格式为 `R10G10B10A2_UNORM`。这个格式不能证明游戏开了 HDR，实机 HDR 链路仍待测。
- 深度和运动矢量均为全幅 2560×1440，反向深度，运动矢量不含抖动。
- 打开 `Share flow nets between fake frames` 和 `UI interpolation`，关闭 `Debug lines`。

有些条件由游戏引擎决定。设置都对了仍未启用时，请把面板提示和日志发给我。

</details>

<a id="install"></a>

## 安装与回滚

### 已经用上了 dlssg-to-xefg

1. 退出游戏。找到 OptiScaler 实际加载的插件，把原 DLL **备份到游戏目录以外**。从 `OptiScaler.ini` 所在目录算起，通常在这里：

   ```text
   custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll
   ```

2. 从 v4 压缩包取出同名 DLL，替换原文件。包内没有 `custom` 目录层级。保留原来的 `libxess_fg.dll`、`libxell.dll` 和配置文件。
3. 启动游戏，打开 **OptiScaler → Plugins → dlssg-to-xefg**。开启 `Network port`，把 `Wave matrices` 设为 `Auto` 或 `AMD intrinsics`，勾选 `Dedicated ACO`。首次安装默认关闭，升级沿用已有设置。
4. 进入实际游戏，等生成帧出现，再对照[状态表](#status)检查。切换开关会重建 XeFG 上下文，等 GPU 计时恢复后再比较。

**想撤回？** 能进菜单就取消勾选 `Dedicated ACO`。如果游戏无法启动，退出游戏后把备份的 DLL 放回原位。

<details>
<summary><strong>第一次用 OptiScaler？从这里开始</strong></summary>

1. 先按 [OptiScaler 安装指南](https://github.com/optiscaler/OptiScaler/wiki/Installation) 配置目标游戏，确认能打开菜单，找到 `OptiScaler.ini`。
2. 下载[上游插件发行包](https://github.com/FakeMichau/dlssg-to-xefg/releases)，解压到 `OptiScaler.ini` 所在目录，让它创建 `custom`。若游戏未提供，在该目录准备 XeFG 1.3.1 或 1.3.4 的 `libxess_fg.dll`。7900 实验路径需要 1.3.1。
3. 根据游戏选择一条输入路径：

   | 游戏情况 | OptiScaler 设置 |
   |---|---|
   | 游戏自带 DLSS 帧生成 | `FG Input` → `DLSSG via Nvngx`，`FG Nvngx` → `dlssg-to-xefg`，再在游戏内打开 DLSS 帧生成。 |
   | 需要其他输入 | `FG Input` 选 `OptiFG (Upscaler)` 或 `FSR 3.1 FG`，`FG Output` → `DLSSG`，`FG Nvngx Replacement` → `dlssg-to-xefg`。这条路径还需要 OptiScaler 的 `streamline` 目录中有 Streamline DLL。 |

4. 点击 **Save Settings**，重启游戏。先确认上游插件能正常插帧，再按[替换步骤](#install)安装 v4。这样遇到问题时就能判断是哪一步出了错。

</details>

<a id="status"></a>

## 怎么确认 ACO 生效了？

| 插件面板 | 含义与操作 |
|---|---|
| `Full ACO: active (dedicated)` | 最近生成的一帧中，网络、特征处理和合成都走了专用路径。 |
| `ACO: network only` | 只有网络用了 ACO。查看下方原因，确认游戏输入是否匹配。 |
| `ACO: waiting for a generated frame` | 还在等待生成帧。进入游戏并确认帧生成已开启。 |
| `ACO: off` | 专用路径关闭。看面板说明，或把鼠标停在灰色开关上。 |
| `Full ACO: failed` | 关闭 Dedicated ACO，保存日志，必要时恢复原 DLL。 |

**第一次测试**建议保留默认设置，每次只改一项。3× 和 4× 可开启共享光流来减少重复计算，代价是离开画面的物体边缘可能出现残影。5×、6× 和恒定帧率模式始终共享光流。`Half-res MVs and depth` 建议先关，原生分辨率下可尝试开启，但运动边缘可能变差。游戏提供无 HUD 画面时，若界面出现重影，可以试着关闭 `UI interpolation`，7900 实验路径要求保持开启。

## 常见问题

**没有插件标签页？** 先检查是否多解压了一层目录，确认选中了 `dlssg-to-xefg` 并保存重启。若连上游插件都无法加载，先排查 OptiScaler 配置。

**已经显示完整加速，为什么 FPS 没变？** 插帧只占一部分 GPU 时间。固定同一存档、视角、分辨率、倍率和限帧设置，等内核准备完成后，交替开关 ACO，分别记录面板 GPU 耗时与游戏帧率。4× 面板显示的是三个生成相位的合计耗时。

<a id="feedback"></a>

## 需要你的帮助

尤其想听到 **RX 7900 真卡**和不同驱动版本的结果。即使开关一直是灰色，也欢迎在本项目的 Issues 页面提交反馈。插件每次启动都会重写同目录下的 `dlssg_to_xefg_intel_is_better.log`。**重启前先复制日志**，上传前遮掉用户名、私人路径等信息。

```text
显卡 / PCI ID / 驱动版本：
游戏、版本和图形 API：
插件版本 / OptiScaler 版本 / XeFG 版本：
输出与渲染分辨率 / HDR / 动态分辨率 / 插帧倍率：
面板状态原文和提示：
复现步骤、预期和实际结果：
同场景 ACO 关闭 → 开启的 GPU 耗时和 FPS（可选）：
附件：脱敏日志、面板截图
```

## 我是怎么折腾出来的

一开始，我盯着面板上的毫秒数。后来发现，就连把同一段测试从连续提交改成每秒提交 48 次，GPU 频率和耗时都会跟着变。于是我把输入录下来，交换新旧版本的测试顺序，再把输出逐像素对一遍。[《燕云十六声》面板复核](experiments/native-aco/results/yysls-4x-panel.md)记录了这个过程。

<details>
<summary>深入一点，看看 ACO、WMMA 和一个舍入误差</summary>

WMMA 让一组 GPU 线程协作完成矩阵乘加，适合这里的 INT8 网络。上游已经利用了这些指令。我用 Mesa ACO 提前编译针对具体 GPU 的内核，调整数据布局和调度，把机器码封装成 PAL ELF，随 DLL 分发。v4 包含 178 个 gfx1201 内核和 42 个 gfx1100 内核。运行时按 D3D12 设备选择资源，必要时执行矩阵布局和读回自检。

一个容易踩的坑是浮点舍入。处理带抖动的运动矢量时，改变中间结果的舍入位置就会改变像素。[第 623 轮](experiments/native-aco/results/round623-jitter.md)保留了缩放与相减之间的舍入点，之前找到的 71 张反例才全部恢复一致。

开发中使用了 AI 辅助编写代码和整理实验。判断结果时，我看的是整图对照、GPU 派发记录和换序计时。

</details>

<details>
<summary>从源码构建 Windows x64 插件</summary>

使用 Visual Studio 2026（v145 工具集），确保 CMake 在 PATH 中。在开发者命令提示符下从仓库根目录执行，替换为包含 `AmdExtD3DDeviceApi.h` 的实际目录：

```bat
git submodule update --init
git -C third_party/dxil-spirv submodule update --init third_party/spirv-headers subprojects/dxbc-spirv
msbuild dlssg-to-xefg.sln -m -p:Configuration=Release -p:Platform=x64 "-p:AcoSdkInclude=C:\path\to\amd-headers"
```

输出在 `bin\Release`。双架构版保留 `AcoP0Dir` 为空，需有两套原生内核资源。省略 `AcoSdkInclude` 会构建不含专用 ACO 的普通插件。

</details>

## 致谢与许可

感谢 [FakeMichau](https://github.com/FakeMichau/dlssg-to-xefg) 的上游实现、[Nukem9](https://github.com/Nukem9/dlssg-to-fsr3) 的启发，以及 [OptiScaler](https://github.com/optiscaler/OptiScaler)、[Mesa](https://www.mesa3d.org/) 和 [Intel XeSS](https://github.com/intel/xess) 项目。

本项目采用 [GNU GPL v3](LICENSE)。第三方组件遵循各自的许可。

[源码来源与预编译资源说明](NOTICE.md) · 实验报告为节选，不含原始跟踪文件和日志。
