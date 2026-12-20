# E71、E72、E76 · 原色观测与编码器

E71P 单独替换 784、785。前者把量化前的 AB、BC、CD 相等位放进 A/B/C 的空闲 alpha，D 全写。后者读取六个 SRV，按原有精确比较计算六色条件，把逐像素结果写入诊断尾部。CPU 在围栏后独立检查 R10 字、SRV 相等位、四个原色面与 RAW 对照。没有保留整段裸帧。检查后复用临时内存。

[运行索引](runs.csv)中的 walk、pan、dense、cross、canopy、traverse 每组 24 个相位、464 张量、96 投影。cut2 与 reset 在第 68 批各有一次不派发，U/A/B 四张输出逐一等于输入。各有 21 个派发相位、406 张量、84 投影。首轮 E71-cut 被原检查器按缺帧拒绝，原日志单独保留。新检查仅接受固定宿主的这两个场景，要求派发集合和复制输出同时符合。

[每相位的相等与混合组](groups.csv)中 issue 指一次 32 Lane 的同子像素访问，wave 指同一 Wave 四轮共 128 个输出，tile 为 32×16 输出。walk 六色全等像素占 67.167%，整块 55.322%。traverse 为 50.075% / 40.710%，canopy 为 49.078% / 39.283%。详见[掩码与容量](capacity.csv)。mode0 到 mode4 依次是全部写、D 取 C、两对相同、全同、两张相机交替恢复。各类按相机、全同、两对、CD、原样的优先级互斥选择。容量为理论值，未计缓存。

## 复现

先按[基线](../E70/README.md)恢复环境。运行 `python -B experiments/native-aco/rdna4/v2_codec.py` 测试独立 CPU 编解码的 780 组序列、16 种 D 掩码、1023 个半步的三个通道、四种边缘尺寸、毒化旧值与非法码字。E71 使用 `bash "$R/v2_rebuild.sh" 783-capture 758-capture`，从带覆盖层的 v6 探针对象重链 E71P。每个场景使用 `replay.py --profile combined --paired v2capture --expect fused-785-pair --verify 8 --loads`，A 为 RAW，B 为 E71P，另指定 host、runtime、scene 和新 out。reset 用 walk 加 --reset。通过 `v2_capture.py` 和 `v2_report.py E71` 后接 runs.csv 中的目录名重算。
