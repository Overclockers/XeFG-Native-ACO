![XeFG Native ACO](docs/assets/banner.svg)

<p align="center"><strong><a href="LICENSE">GPLv3 开源</a> · 官方版本完全免费 · 抵制倒卖 · 请保留原作者署名</strong></p>

**简体中文** · [English](README_EN.md) · [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases) · [反馈](https://github.com/Overclockers/XeFG-Native-ACO/issues)

这是 [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) 的 AMD 优化分支。上游让游戏通过 OptiScaler 使用 Intel XeFG，最高支持 6× 插帧。我加了一个 **Dedicated ACO** 开关，让部分 AMD 显卡用专门编译的 GPU 内核来降低插帧开销。

v6 预发布版为 RX 9070 系列加入了符合条件的 1440p、3440×1440 尾部融合，以及 4K 4× 的投影和特征提取优化。详见 [E65 离线测试](experiments/native-aco/results/gfx1201/round60/README.md)。[E66–E69](experiments/native-aco/results/gfx1201/round66/README.md) 仅供研究，未在主包启用。

当前源码在 RX 9070 系列上为 **1440p 的 2×、3×、5×、6×** 启用尾部融合，为 **4K 的 3×、5×、6×** 启用投影优化。新增路径要求开启共享光流并使用默认插帧时间。4K 2× 和原有 4× 路径保持不变。具体输入尺寸和实测结果见 [E96 倍率验证](experiments/native-aco/results/gfx1201/v2/E96/README.md)。已发布的 v6 预览包保持原样。

## 支持范围

Dedicated ACO 需要 **Windows x64 和原生 DirectX 12**。

- **RX 9070 系列**（`1002:7550`）已在 9070 XT 上验证[15 种输出和多种缩放输入](experiments/native-aco/results/aco-hudless.md)。
- **RX 7900 系列**（`1002:744C`）当前源码实验性支持 2×–6×，包括 2560×1440 输出、1280×720 输入的 2× 和 1707×961 的 HUDless 输入。详见[支持范围和回放结果](experiments/native-aco/results/navi31-layout.md)。上一版的 1440p 3× 已收到 7900 XTX 正常运行的反馈。[可选直接输出](experiments/native-aco/results/navi31-all.md)已扩展到 15 种输出，默认关闭。先前保存的开启设置会沿用，建议先离线验证。新版仍可能出现错帧、黑屏或驱动重置。

v6 主包为 RX 7900 默认开启[尾部融合](experiments/native-aco/results/navi31-tail.md)，仅在兼容的 2560×1440 和 3840×2160 R10 场景生效。回滚包默认关闭。已有设置优先。Direct output 仍默认关闭，两项可以独立切换。

**7900 用户使用原版 v5 preview 时请关闭 `Tail fusion`。** 已收到 7900 XTX 闪屏反馈。v6 主包和回滚包均修正了两个融合内核的工作组参数。修复版仍待 7900 真机复测。

## 怎么用

**[下载 v6 预发布版](https://github.com/Overclockers/XeFG-Native-ACO/releases/tag/v6-preview)**。7900 和 9070 共用 `XeFG-ACO-v6-preview-x64.zip`。需要回到本轮 RX 9070 优化前的版本时使用 `XeFG-ACO-v6-rollback-x64.zip`。第一次用请先按[上游教程](https://github.com/FakeMichau/dlssg-to-xefg#installing)装好插件，确认能正常插帧。请避开有反作弊保护的在线游戏。

1. 退出游戏，把原插件备份到游戏目录外，再用所选压缩包里的同名 DLL 替换它。相对于 `OptiScaler.ini`，通常在这里：

   ```text
   custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll
   ```

2. 打开 **OptiScaler → Plugins → dlssg-to-xefg**，开启 `Network port`，将 `Wave matrices` 设为 `Auto`，勾选 `Dedicated ACO`。
3. 进入游戏，看到 **`Full ACO: active (dedicated)`** 就说明完整加速已生效。

<details>
<summary>没生效或想恢复原版？</summary>

`ACO: network only` 表示只有网络部分用了 ACO。`ACO: off` 表示未启用，可把鼠标停在灰色开关上查看原因。

取消勾选即可关闭加速。若游戏无法启动，退出后恢复备份。反馈时请附上显卡、驱动、游戏和面板状态。重启前复制插件旁的同名 `.log`，上传前删去用户名和私人路径。

</details>

<details>
<summary>性能和画面验证</summary>

[v4 回放测试](experiments/native-aco/results/aco-unified.md)中，RX 9070 XT 的 480 份整图输出与上游逐位一致。

下图来自[早期版本 R529 的 4K 离线测试](experiments/native-aco/results/round540-upstream-street.md)。这张图不代表 v6 在游戏中的帧率提升。

![RX 9070 XT 离线吞吐提升 1.70%–6.64%](docs/assets/throughput-zh.svg)

</details>

<details>
<summary>从源码构建 Windows x64 插件</summary>

使用 Visual Studio 2026（v145 工具集），确保 CMake 在 PATH 中。在开发者命令提示符下从仓库根目录执行，替换为包含 `AmdExtD3DDeviceApi.h` 的实际目录：

```bat
git submodule update --init
git -C third_party/dxil-spirv submodule update --init third_party/spirv-headers subprojects/dxbc-spirv
msbuild dlssg-to-xefg.sln -m -p:Configuration=Release -p:Platform=x64 "-p:AcoSdkInclude=C:\path\to\amd-headers"
```

v6 主包采用上述命令，7900 的尾部融合默认开启。追加 `-p:AcoNavi31TailTest=false` 可将默认值改为关闭。输出在 `bin\Release`。双架构版保留 `AcoP0Dir` 为空，需有两套原生内核资源。省略 `AcoSdkInclude` 会构建不含专用 ACO 的普通插件。

执行 `python experiments/native-aco/verify_resources.py` 可核对内核文件。详见[GPU 构建范围](NOTICE.md#gpu-resources)和[离线回放工具](experiments/native-aco/rdna3/replay/README.md)。

</details>

[GPLv3](LICENSE) · [源码来源与第三方组件](NOTICE.md)
