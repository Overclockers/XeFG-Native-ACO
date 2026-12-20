# E79 · 由卷积所属 Wave 完成合成

128 线程中 Wave w 的第 l 个 Lane 计算第 2w 和 2w+1 行、第 l mod 16 列的各 8 个通道。低半 Wave 产生 0–7，高半产生 8–15。两半用一次 XOR 16 交换，低半保留首行、高半保留次行。每个 Lane 再分别合成该单元的四个子像素。原版按四种子像素把同一单元分给四个 Wave。E79a 取消这种跨 Wave 尾部交换，仍保留建立低分辨率块和插值 halo 的两次工作组屏障。E79b 在第二次屏障后仅按 Wave 一致结果决定是否跳过，并保留 keepTail 约束。

两版各跑 fused、shadow、screen，实际 785 网格均为 120×135×1。每次诊断 24 相位、464 张量、96 投影，另有影子计算的 24 个完整尾层哈希与 v6 一致。E79a 占用 96 VGPR，静态屏障数 3→2，静态指令 2144→1967。[计时](timings.csv)连续 FG 仅省 0.00425 ms，异步整批平均慢 0.03764 ms，异步首相位 P95 稳定慢 0.05636 ms。淘汰。

在本地工具链运行 `bash "$R/v2_rebuild.sh" 758-owned 758-waveskip 758-interleave 758-overlap 758-counted`。按 [E78](../E78/README.md) 建探针并导出参考尾部，按 [E74](../E74/README.md) 使用 E78Audit 为源分别重链 E79a、E79b、E80a、E80b 各自的 P/R。执行 `v2_series.py --shadow E79a E79b E80a E80b`。原始证据以对应编号开头。
