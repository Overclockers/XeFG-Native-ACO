# E78 · 完整块一致时跳过尾层

758-skip 在 E77 基础上仅对全块 512 个输出均命中六色条件且 keepTail 为零时统一返回。固定网格 120×135 整除 4K。边缘工作组仍是满块，混合块保留原 halo、范围判断、两次共享装载屏障和颜色合成。没有每 Lane 提前退出。

[记录](runs.csv)中 combined 使用与 Release 相同的 ELF。E78-count 单独使用 758-counted，借尾部 UAV 回读每个单元的编号、哨兵和组投票，CPU 检查组内 128 项一致。24 相位共命中 215,092 / 388,800 组，每相位精确匹配 E71 独立采集。E78-reference 和 E78-shadow 用 v6 与受测 ELF 强制 keepTail，完整计算每个 1920×1080×16 字节的尾部，24 个哈希完全相等。计数来自诊断兄弟内核，未对 Release 做硬件计数。各组 84 项图像、464 张量、96 投影零差异。

[初筛](timings.csv)连续提交 FG 平均省 0.02870 ms，A/A 0.03493。异步平均省 0.00379，A/A 0.03494。收益未证实。基于 [E74](../E74/README.md) 的流程重编 758-skip、758-counted。用覆盖层构建 E78Audit，重链 E78sP、E78cP。依次以 E78Audit、E78cP、E78sP 作为 B 臂调用 replay.py，附加 --profile combined --paired v2 --v2-tail --expect fused-785-pair --verify 8 --loads，目录依次为 E78-reference、E78-count、E78-shadow。
