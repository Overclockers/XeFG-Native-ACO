# E95 · 冻结 v6 与干净重建

[E94](../E94/README.md)没有可启用的新组合。本轮 A 是冻结的 v6-preview，B 是从 a97e670 单独导出、使用本项目依赖重建的 E95R。诊断另用 RAW 对 E95P。A 与 B 的 DLL 文件摘要不同，254 项内核资源逐槽相同，包含 Navi 31 的 1758、1759。性能结果仅用于复核这两份构建，不能据此给某项 V2 实验记收益。

## 交付与回滚

[文件清单](inventory.csv)路径以主工作树为根，[内核清单](resources.csv)以本实验工作树为根。两个原压缩包均重新检查 CRC、整包 SHA-256 及包内唯一 DLL 的 SHA-256。包内设置说明不同，原包都保留。

| 用途 | 路径 | DLL SHA-256 |
|---|---|---|
| 继续使用的 v6 | `bin/v6-preview/XeFG-ACO-v6-preview-x64.zip` | `b02915ef7c7ce3093d55004782f122f74ed29821a139769f57c657c70a026399` |
| 原回滚包 | `bin/v6-preview/XeFG-ACO-v6-rollback-x64.zip` | `13a4ac1abd35846e8044382309bc948519909fab0ead596da47238a0d3d1aabf` |
| 重建对照 | `obj/rdna4-v2/obj/gfx12/E95R/bin/` | `f186f65bf77fdc5a427d6a4fb353318a5aa35a7e099b3cbc3fb83c69c341bde4` |

## 正确性与回退

| 检查 | 组数 | 每臂合计 | 观察 |
|---|---:|---:|---|
| [资源及运行故障](faults.csv) | 6 | 504 | 各缺 784、785、786 时均走 758。主动拒绝后拆分，直接视图不可用时 directWritten=false，WMMA 自检失败时 ACO 关闭 |
| [4K 压力](stress.csv) | 10 | 849 | 均为 Full ACO。抖动、非共享和正深度走 758。HUDless、RGBA8、BGRA8 未融合。切镜和重置走 785。DRS 与倍率切换观察到 758、785 |
| [基础矩阵](matrix.csv) | 40 | 3,372 | 37 组 Full ACO。原生等大、half、640×360 输入三组为预期的 network only，分开计数 |

三份表的 U/A/B 读回全部逐位一致。Full ACO 可以走拆分尾部。例如 1920×1080 的 path=frame-gate、tail=508、fused=false。4× 下 2560×1440、3440×1440、3840×2160 分别走 759、788、785。4K 非 4× 走 758，1440p 非 4× 未融合。本次没有覆盖尺寸、格式和所有开关的笛卡尔积。

## 复现

在本机独立工作树恢复[开发输入](../inputs/README.md)。下列 build 和回放命令仅用于未使用的输出目录。每一步保留原始日志，不能在现有目录上重新跑。build 从固定提交导出，生成 E95R、E95P、3 个资源缺失版本、拒绝融合及禁用直接写入版本。配置、命令、依赖、槽位均在各自 build.json。

```bash
R=experiments/native-aco/rdna4
python -B "$R/v2_final.py" build
python -B "$R/v2_inventory.py"
python -B "$R/v2_final.py" faults stress matrix primary audit motion extents
python -B "$R/v2_extents.py"
```

Python 使用安装了 NumPy 的 Windows x64 解释器。原始目录为本树 `obj/gfx12/E95*`。尺寸计时用 --verified 严格核对完全相同配置的矩阵读回，每组重新计时。

## 480 批完整验证与四档对照

[完整诊断](audit/runs.csv)每臂 3,388 项图像。实测 1,440 个生成相位，核对 27,840 个张量，按 RAW 独立还原 5,760 张投影，零差异。图像总摘要与[无探针长测](primary/runs.csv)一致。

[首轮计时](primary/timings.csv)每个进程预热 64 批，随后 480 批。各档独立按 AAAA / ABBA / BAAB 执行。下列数值使用后八轮各四次的均值，单位 ms。

| 负载 | FG A → B | 整批 A → B | 整批 P95 A → B |
|---|---|---|---|
| idle | 3.47302 → 3.47424 | 4.09048 → 4.09155 | 4.29770 → 4.30053 |
| light | 3.46753 → 3.46690 | 5.25663 → 5.25929 | 5.63439 → 5.64201 |
| heavy | 3.45618 → 3.45098 | 18.01967 → 17.97668 | 20.03165 → 20.03256 |
| async | 5.49315 → 5.49410 | 7.75702 → 7.74747 | 8.21096 → 8.18530 |

idle A 的三个相位为 1.50062、0.97698、0.99543，绘制 0.58572，间隔 0.02401，汇合 0.00772。距离 3.30 ms 的 FG 里程碑仍差 0.17302 ms。四档 FG、整批和首相位的均值、P95 均未出现稳定差异。light 绘制中位数慢 0.00484 ms，保留[最慢批及分项](primary/worst.csv)。
