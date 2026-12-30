![XeFG Native ACO](docs/assets/banner.svg)

<p align="center"><strong><a href="LICENSE">GPLv3 开源</a> · 官方版本完全免费 · 抵制倒卖 · 请保留原作者署名</strong></p>

**简体中文** · [English](README_EN.md) · [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases) · [反馈](https://github.com/Overclockers/XeFG-Native-ACO/issues)

这是 [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) 的 AMD 原生 ACO 优化分支（当前同步至上游 **`build-36`**）。上游让游戏通过 OptiScaler 使用 Intel XeFG，最高支持 6× 插帧；本分支新增 **Dedicated ACO** 开关，在 Windows 原生 DirectX 12 下用面向 AMD GPU 专门编译的原生 ACO 内核替代网络与图像合成管线，进一步降低插帧 GPU 开销。

### 核心特性（`v12-preview`）

- **RDNA4 全链路 Native ACO 加速**：覆盖光流/融合网络、MotionMap、`quarters` 四分之一格高精度边缘修复、HDR16 scRGB / HUD-less 直出，以及全套重构版 Cleaner UI（`tail-map-still`、`centre-blend`、`still-ui-grown`）。
- **低开销 Cleaner UI 4 KB 位图快路径**：`still-ui-grown`（`10×10` LDS 缓存）生成 `≤ 4 KB` 的 L0 摘要位图，`tail-map-still` 复用 WMMA 空闲线程做无分支 `6×5` cell 预扫跳过空白区，并与 StemMap / U-Net 并行重叠。
- **同步上游 `build-31` ~ `build-36` 全部画质与兼容修复**：
  - `Sharper edge` 边缘锐化（默认开启，已同步至 ACO MotionMap / StemMap）
  - Cleaner UI 面板邻域锚点防误判（防止亮墙/路面误判）与屏幕中央 3-pass 检测（防止移动标记与瞄准镜标线重影）
  - 兼容 RenoDX（Cleaner UI Root Signature 精简至 61/64 DWORD）
  - 镜头畸变场支持（改善《怪物猎人：荒野》等游戏画质）
  - UTF-8 路径修复（避免中文路径崩溃）、内置 **SpeedTest** 对照面板
- **兼容 OptiScaler GPU 伪装**：通过 DXCore `HardwareID` 识别真实硬件 PCI ID，避免在伪装 NVIDIA 显卡时误关 AMD 优化通道。

## 支持范围

Dedicated ACO 需要 **Windows x64 和原生 DirectX 12**（需搭配 [OptiScaler v10](https://github.com/optiscaler/OptiScaler-nightly/releases)）。

- **RX 9000 系列（RDNA4，`1002:755x` / `1002:759x`）**：完整支持 2×–6× 全链路 Native ACO（含 MotionMap、`quarters`、Cleaner UI、`Sharper edge`、HDR16 scRGB、HUD-less 及常见缩放分辨率）。新卡或新驱动首次启用会自动运行 `740` + `792` GPU 安全自检。
- **RX 7900 系列（RDNA3，`1002:744C`）**：实验性支持 2×–6× Dedicated ACO，含可选 `Tail fusion` 与 `Direct output`（详见[支持范围与回放结果](experiments/native-aco/results/navi31-layout.md)、[尾部融合说明](experiments/native-aco/results/navi31-tail.md)）。建议离线验证后再长期启用。

## 快速上手

**[下载最新预发布版（v12-preview）](https://github.com/Overclockers/XeFG-Native-ACO/releases/tag/v12-preview)**（或查看全部 [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases)）。RX 9000 与 RX 7900 共用主包 `XeFG-ACO-v12-preview-x64.zip`；如需回退至上一版，请使用同页提供的回滚包 `XeFG-ACO-v12-rollback-x64.zip`。首次使用请先按[上游教程](https://github.com/FakeMichau/dlssg-to-xefg#installing)在 OptiScaler v10 中配好 XeFG。请避开有反作弊保护的在线游戏。

1. 退出游戏，将原插件备份到游戏目录外，再用压缩包内的 `dlssg_to_xefg_intel_is_better.dll` 覆盖。相对于 `OptiScaler.ini`，路径通常为：

   ```text
   OptiScaler\custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll
   ```

2. 进入游戏打开 **OptiScaler → Plugins → dlssg-to-xefg**：
   - 将 `Variant` 保持 `Auto`（或 `WMMA (AMD)`）
   - 勾选 **`Dedicated ACO`**
   - 按需调整 `Cleaner UI strength`（默认 `100%`，`0%` 关闭）与 `Sharper edge`（默认开启）
3. 回到画面后，面板显示 **`Full ACO: active (dedicated)`** 即表示完整 Native ACO 加速已生效。

<details>
<summary>没生效或想恢复原版？</summary>

- `ACO: network only`：仅网络部分走了 ACO（例如当前分辨率、图像格式或开关不命中直出/融合路径）。
- `ACO: off`：未启用，将鼠标悬停在开关或状态文字上可查看原因。
- 取消勾选 `Dedicated ACO` 即可切回上游路径；若无法启动，退出游戏并恢复备份或换用回滚包。
- 反馈问题时请附上显卡型号、驱动版本、游戏名、面板状态，并在重启游戏前复制 DLL 同目录的 `dlssg_to_xefg_intel_is_better.log`（上传前删去个人路径）。

</details>

<details>
<summary>性能与画面验证</summary>

- **`v12-preview`（RX 9070 XT，上游 `build-36` + ACO Cleaner UI 4 KB 位图快路径）**：
  - 正确性回归：通过 `4K SDR (SHARPER_EDGE=1/0)`、`4K SDR Overlay`、`4K HDR16 scRGB`、`4K HDR16 Overlay`、`1440p SDR`、`1440p Centre UI`、`4K CLEAN_UI=0` 全部离线验证（0 错误，HDR16 0 NaN/Inf）。
  - 离线吞吐（12 轮 `AAAAABBABAAB`，默认 Cleaner UI 100% 对比 `v10-preview`）：
    - `4K 4× Async`：FG 平均耗时降低 **2.30%**（`4.807 → 4.697 ms`，`later +4.23%`，`P95 +2.94%`）
    - `1440p 4× Async`：FG 平均耗时降低 **2.05%**（`3.123 → 3.059 ms`）
    - `4K 4× Idle`：FG 平均耗时降低 **0.51%**（`3.098 → 3.083 ms`）
- 历史基线参考：早期 [v4 回放测试](experiments/native-aco/results/aco-unified.md) 中 RX 9070 XT 的 480 份整图输出与上游逐位一致；下图为早期 R529 4K 离线吞吐基线（[测试说明](experiments/native-aco/results/round540-upstream-street.md)）：

![RX 9070 XT 早期 R529 离线吞吐基线](docs/assets/throughput-zh.svg)

</details>

<details>
<summary>从源码构建 Windows x64 插件</summary>

需要 Visual Studio 2026（`v145` 工具集）且 CMake 在 `PATH` 中。在开发者命令提示符下从仓库根目录执行（将 `AcoSdkInclude` 替换为包含 `AmdExtD3DDeviceApi.h` 的目录）：

```bat
git submodule update --init
git -C third_party/dxil-spirv submodule update --init third_party/spirv-headers subprojects/dxbc-spirv
msbuild dlssg-to-xefg.sln -m -p:Configuration=Release -p:Platform=x64 "-p:AcoSdkInclude=C:\path\to\amd-headers"
```

输出位于 `bin\Release\dlssg_to_xefg_intel_is_better.dll`。省略 `AcoSdkInclude` 会构建不含 Dedicated ACO 的常规版本；可附加 `-p:BuildNumber=... -p:BuildCommit=...` 写入版本号，或 `-p:AcoNavi31TailTest=false` 更改 Navi 31 尾部融合默认值。

核对与复现内核资源：

```bat
python experiments/native-aco/verify_resources.py
python experiments/native-aco/rdna4/verify_dll.py bin/Release/dlssg_to_xefg_intel_is_better.dll
```

RDNA4 MotionMap / Cleaner UI ELF 可通过 WSL/Linux 下的 `experiments/native-aco/rdna4/compile_motion_map.py` 逐字节复现构建。详见 [GPU 构建范围](NOTICE.md#gpu-resources) 和 [离线回放工具](experiments/native-aco/rdna3/replay/README.md)。

</details>

[GPLv3](LICENSE) · [源码来源与第三方组件](NOTICE.md)
