# E91 · 基准与候选静态核对

[内核表](kernels.csv)记录 43 组双目录复现，包含 SPIR-V、body、ELF、IR、编译器摘要和统计。784 的 28 处 NoContraction 定义及操作数逐项比对，所有候选均无 Scratch 与 SGPR/VGPR 溢出。统计中的 NIR texture 为带纹理句柄的操作，ACO image 为有结果的图像操作。静态位置只计算一次，动态循环次数与分歧另计。Latency 与 Inverse Throughput 为编译器估计。

| 槽位 | NIR 纹理 | ACO WMMA / DOT4 | ISA 指令 | VGPR | PAL LDS | 主要依赖 |
|---|---:|---:|---:|---:|---:|---|
| 784 | 56 | 10 / 0 | 1888 | 120 | 1280 | 散射及深度读取后才能求投影坐标，颜色决定共享标记 |
| 785 | 32 | 18 / 80 | 2144 | 96 | 5888 | 插值邻域、两行 WMMA、量化、尾层和六色判断 |
| 645 | 4 | 45 / 0 | 753 | 96 | 6144 | 原始 3×3 及最大池化的四个累加器，共享平坦块分支 |
| 671 | 0 | 36 / 0 | 1726 | 96 | 6144 | skip 与低分辨率插值均就绪后再卷积 |

四种 true16 编码不完整的尾层变体在表中单列，原 LLVM 输出保留。用 v2_isa.audit 对完整 .text 重解码，针对额外 swap 校验寄存器、上下半字与 ACO 最终操作数。未知指令仍报错。原始资料位于 obj/gfx12/images/各标签下的 ir、stats、manifest.json 和 obj/gfx12/isa。运行 v2_static.py 可以重算。
