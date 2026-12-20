# E92 · 专用 ACO 优化器

在冻结 Mesa 的独立编译副本中先复现 758-control。v2_dot.cpp.inc 只尝试在同一基本块内把以零开始的 DOT4 前移，越过的定义不能是该 DOT4 的输入。v2_chain.cpp.inc 只尝试前移可重排的私有描述符读取，保留同步与缓存字段，不跨写入、屏障、控制流和固定定义。正常寄存器分配、等待和冒险处理保持原样。

两版都要求导出器固定 gfx1201、原始 785 SPIR-V 哈希、Wave32、128 线程、80 个 DOT4 和 18 个 WMMA。日志分别记录 moved=0。当前两个合法性窗口没有找到可以移动的指令。最终 ELF 均等于 758-omit1 的 42cd2e13…a60c。未对相同二进制重复计时，未宣称优化器收益。

在 XeFG-ACO2 运行 `python3 "$R/image_compiler.py" --versions image-v2dot image-v2chain`，接着 `bash "$R/v2_rebuild.sh" 758-control 758-v2dot 758-v2chain`。详见[哈希表](../E91/kernels.csv)与 obj/gfx12/E92*.log。

## E92c · 调度代价

第三版仅在固定 785、gfx1201、128 线程、Wave32、80 个 DOT4 和 18 个 WMMA 同时匹配时，把就绪点积的调度延迟设为 16。保留 ACO 的依赖关系、读写顺序检查、寄存器分配和等待插入。以 image-v2ilp 构建后重编 758-v2ilp。编译日志记录 ILP=1。ELF 为 6fb18ad7…c4a1，静态指令 2144→2155，VGPR 96，零溢出。实际性能单独实测。

[E92c 实测](../E92c/timings.csv)每轮预热 64 批、计时 192 批。连续 FG 3.48517 → 3.48545 ms，整批 4.11127 → 4.11125 ms。异步 FG 平均省 0.01280 ms，低于 0.01771 ms 的 A/A，整批慢 0.00300 ms。[诊断](../E92c/runs.csv)的 24 相位、464 张量和 96 张投影一致，未证实性能收益。运行 `v2_confirm.py E92c` 复现。
