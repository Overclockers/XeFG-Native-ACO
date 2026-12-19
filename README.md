![XeFG Native ACO](docs/assets/banner.svg)

<p align="center"><strong><a href="LICENSE">GPLv3 开源</a> · 官方版本完全免费 · 抵制倒卖 · 请保留原作者署名</strong></p>

**简体中文** · [English](README_EN.md) · [Releases](https://github.com/Overclockers/XeFG-Native-ACO/releases) · [反馈](https://github.com/Overclockers/XeFG-Native-ACO/issues)

这是 [FakeMichau/dlssg-to-xefg](https://github.com/FakeMichau/dlssg-to-xefg) 的 AMD 优化分支。上游让游戏通过 OptiScaler 使用 Intel XeFG，最高支持 6× 插帧。我加了一个 **Dedicated ACO** 开关，让部分 AMD 显卡用专门编译的 GPU 内核来降低插帧开销。

## 支持范围

Dedicated ACO 需要 **Windows x64 和原生 DirectX 12**。

- **RX 9070 系列**（`1002:7550`）已在 9070 XT 上验证 4K 2×–6×。
- **RX 7900 系列**（`1002:744C`）仅限[特定 4K 4× 设置](experiments/native-aco/rdna3/unified-zh.txt)。尚未真卡验证，可能黑屏或触发驱动重置。

## 怎么用

**[下载 v4 测试版](https://github.com/Overclockers/XeFG-Native-ACO/releases/tag/v4-preview)**，选择 `dlssg-to-xefg-aco-unified-x64.zip`。第一次用请先按[上游教程](https://github.com/FakeMichau/dlssg-to-xefg#installing)装好插件，确认能正常插帧。请避开有反作弊保护的在线游戏。

1. 退出游戏，把原插件备份到游戏目录外，再用 v4 包里的同名 DLL 替换它。相对于 `OptiScaler.ini`，通常在这里：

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

下图来自[早期版本 R529 的 4K 离线测试](experiments/native-aco/results/round540-upstream-street.md)。v4 相对上游的游戏帧率提升仍待实测。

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

输出在 `bin\Release`。双架构版保留 `AcoP0Dir` 为空，需有两套原生内核资源。省略 `AcoSdkInclude` 会构建不含专用 ACO 的普通插件。

</details>

[GPLv3](LICENSE) · [源码来源与第三方组件](NOTICE.md)
