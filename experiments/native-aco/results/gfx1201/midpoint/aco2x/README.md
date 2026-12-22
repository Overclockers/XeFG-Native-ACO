# 2× 补测 · 关闭 Dedicated ACO 后和 FSR FG 比较

只切换 XeFG E96F 的 Dedicated ACO。用独立的 INI 和运行日志确认 off 为 XeFG 1.3.1、Network port、WMMA (AMD)、ACO off。xe 为同一 DLL 的 Full ACO。fsr 为 AMD FidelityFX Frame Generation 4.0.2。没有测关闭 Network port 或其他 XeFG 版本。两个分辨率各验证了 4 个冷启动与 8 个预热后的批次，三方输入哈希一致，XeFG 开关两侧 24 张生成图逐位一致。

| 输出与负载 | XeFG 关 ACO | FSR FG | XeFG 开 ACO | FSR 比关 ACO 少用的 CPU 录制时间 |
|---|---:|---:|---:|---:|
| 4K 连续 | 1.989 | 1.997 | 1.608 | 0.118 |
| 4K 异步竞争 | 3.255 | 3.232 | 3.067 | 0.121 |
| 1440p 连续 | 1.057 | 1.422 | 0.878 | 0.106 |
| 1440p 异步竞争 | 2.245 | 2.449 | 2.235 | 0.121 |

时间单位为 ms。中间三列是 GPU 插帧均值。4K 连续时 6 组有 1 组 FSR 较快，异步竞争时 6 组有 4 组 FSR 较快。4K 异步整批 GPU 均值分别为 5.530、5.525、5.339，前两者相差不到 0.006 ms。1440p 两档共 12 组 FSR 的 GPU 插帧时间都比关闭 ACO 的 XeFG 长。CPU 录制只统计各自宿主调用区间，未测交换链、Present、游戏线程或输入延迟，不能和 GPU 时间直接相加或推算游戏帧率。

使用 [上轮](../README.md) 同一 RX 9070 XT、Tokyo walk、R10、带 HUD 输入、相同 2× 宿主和库。4K 输入 2560×1440，1440p 输入 1706×960。每档三种实现的六种排列各跑一次，72 个进程各预热 64 批并采样 192 批。与上轮采样长度和运行时负载可能不同，比较以本表同一行为准。

[三方汇总](summary.csv) · [各组关 ACO 减 FSR 的差值](off_minus_fsr.csv) · [输入与输出复核](images.csv) · [逐进程计时](runs.csv)

本机原始目录为 `obj/mlfg-p0/aco2x`。以下命令在仓库根目录使用[原生 2× 宿主](../native-pins.json)复现，目标目录需要尚未创建。其他机器可先按[构建说明](../../../../rdna4/fsr_compare/README.md)构建 base，再替换 b4 路径。

```bat
python -B experiments/native-aco/rdna4/fsr_compare/compare_2x.py obj/mlfg-p0/b4 obj/mlfg-p0/repeat-2x
python -B experiments/native-aco/rdna4/fsr_compare/verify_2x.py obj/mlfg-p0/repeat-2x obj/mlfg-p0/summary-2x
```
