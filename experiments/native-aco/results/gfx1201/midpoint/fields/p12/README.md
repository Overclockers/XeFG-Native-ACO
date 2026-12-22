# FSR Fields P1.2 在 OptiScaler 下的版本查询

RX 9070 XT，驱动 32.0.32031.5009，OptiScaler 765fda1d（20261119_154838）。用游戏安装目录中的同版 DXGI 代理和 AMD 库，在单独的 D3D12 回放程序中复现。没有启动游戏。测试由回放程序调用插件 NGX 接口，未覆盖游戏的 Present、延迟、HUD 观感和实际帧率。

## 复现和修正

- P1.1 的版本列表与创建请求都归入 FG。查询已创建上下文时，OptiScaler 的日志显示 `GET_PROVIDER_VERSION (6), Indirect type: General`，接着查询 Upscaling 并记录 4.1.2。插件拒绝这个结果，记录 `wrong provider` 并切换到 XeFG。
- OptiScaler 的 `FfxApiProxy::GetIndirectType` 对两种版本查询都取 header 后的第一个字段。`GetVersions` 在这里放 createDescType，`GetProviderVersion` 在这里放 versionId 输出。P1.2 在查询前用 FG 类型标记初始化这个位置。标记与目标 ID 不同，未写入有效结果仍会触发回退。继续校验库哈希、完整版本 ID 和名称。
- P1.2 在同一代理下记录 `Indirect type: FG`，返回 `0xf600000001000002 4.0.2`。4× 首帧重置后的下一批记录 `captured true | phase count 3`。2× 使用 AMD 原生生成，正常情况下不抓取中间数据。

## 验证

4K R10 输出，2560×1440 反向深度和运动矢量，HUDLess 已提供，UI 插值开启，输出共用。测试读取第 0–3 和第 64–71 批，合计 36 个 4× 输出，包括首批重置。三种对照的 36 个输出哈希均与 P1.2 的 OptiScaler 回放一致。

| 对照 | 一致的输出 |
| --- | --- |
| P1.1，独立 NGX 回放 | 36/36 |
| P1.1，同版代理，测试目录关闭 EnableFfxInputs | 36/36 |
| P1.2，同版代理打开 DXGI 设备信息替换，按 LUID 确认同一卡 | 36/36 |

同版代理还测试了 2× 和 6×。独立 NGX 回放 `preview_check.py` 的 15 项全部通过。对照中关闭输入拦截只用于定位原因，游戏配置保持原样。

## 复测

在仓库根目录使用 `experiments/native-aco/rdna4/fsr_compare` 中的脚本。先用 `build.py` 生成默认回放主机，再用 `preview_build.py` 生成插件。运行 `preview_opti.py HOST PLUGIN RUNTIME OUT`，其中 RUNTIME 为含 AMD 库的 OptiScaler 文件夹，其父目录应有同版 dxgi.dll。每次使用新的 OUT。默认 4×，用 `--n 2` 或 `--n 6` 改倍率。先保留一次默认输出目录，再用 `--dxgi-reference 默认输出目录` 对比启用 DXGI 设备信息替换的结果。旧版可以用 `--expect-mismatch` 复现，或用 `--no-ffx-input` 做对照。

P1.2 DLL SHA-256 为 `62dd2227c4e9d3a8ee774207a9bf31cfba8d897b0cdf902e682ccf1bd6625644`。
