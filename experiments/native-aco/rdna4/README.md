# RX 9070 XT 离线回放

从仓库根目录运行。原生 Windows D3D12 负责执行，WSL 只做离线编译。程序不会启动游戏、写游戏目录、安装驱动或联网。输出使用新的目录名，保留之前的证据。正式测试期间只启动一个回放进程，避免并发构建。

## 准备

- Windows x64、PCI 1002:7550、带 C++ 和 Windows SDK 的 VS 开发者命令行、Python 3.11+。插件构建沿用根目录说明的子模块、已编译的 dxil-spirv 和 AMD 扩展头文件。
- 将原 P0 资产放在 `obj/replay/runtime`。文件和 SHA-256 见 [runtime.sha256](../rdna3/replay/runtime.sha256)，场景署名和授权见 [原宿主说明](../rdna3/replay/README.md)。上游可以使用 `master.dll` 或插件文件名，哈希固定。这里不分发 SDK、模型、场景或上游二进制。
- A 使用 `2e8290e048cbb691be1ff251614fe93f1c1642a5` 在独立目录编译的无探针 Release。将该构建保存在 `obj/gfx12/base/bin`，亦可用 `--base` 指向其他明确记录的控制版本。B 为当前候选。U 为独立上游。三者从同一输入分别运行。
- [环境记录](../results/gfx1201/environment.json) 包含本轮基线和交付二进制的散列。MSVC 的本地重建可能含不同的链接时间戳，复测以当次 pins.json 为准。

## 构建与运行

在 x64 VS 开发者命令行运行。以下命令假设环境变量 AMD_SDK 指向含 AmdExtD3DDeviceApi.h 的目录。

```bat
set R=experiments\native-aco\rdna4
set D=dlssg_to_xefg_intel_is_better.dll
set U=obj\replay\runtime
python %R%\test_replay.py
python experiments\native-aco\verify_resources.py
python %R%\build_host.py
python %R%\candidate.py shipping --sdk "%AMD_SDK%"
python %R%\candidate.py audit --sdk "%AMD_SDK%" --probe
set B=obj\gfx12\shipping\bin\%D%
set P=obj\gfx12\audit\bin\%D%
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\uhd --verify 480 --samples 480 --loads idle light heavy async
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\qhd --size 2560 1440 1706 960 --expect fused-759-plain --verify 480 --samples 480 --loads idle light heavy async
python %R%\matrix.py --runtime %U% --test %B% --out obj\gfx12\matrix --qhd --forward-base %P% --time-multipliers
python %R%\replay.py --runtime %U% --test %P% --base %P% --out obj\gfx12\tails --size 2560 1440 1706 960 --profile tail --expect fused-759-plain --verify 480 --loads
python %R%\replay.py --runtime %U% --test %P% --base %P% --out obj\gfx12\forward --size 2560 1440 1706 960 --profile physical --flags forward --loads
```

`--loads` 后留空表示只校验。正向深度使用修正了散射分类的控制构建，并与 U 比较。旧 A 先递增未识别次数，随后才根据 PSO 找到 741 或 742。回放仍拒绝任何未识别派发。诊断控制臂在 tail 模式主动让组合派发返回失败，触发真实的 681 + 736 回退。候选臂执行 759 并打开 keepTail。每个相位在围栏完成后读回 1280×720×16 字节，检查物理网格、完整张量和最终图像。tensors 模式用于比较其余网络张量，仪器会拆开尾部，不能据此证明 759 已执行。

## 离线编译与搜索

使用原开发环境的 Mesa 26.3.1、编译专用 RADV、drm-shim、GCC 15、Clang 22、glslang、SPIRV-Tools 和 Python msgpack。Mesa 路径为 `/opt/xefg/26.3.1`。与 [RDNA 3 原版流程](../rdna3/images.py) 一样，部分输入需原开发资产。FIX 指向开发树，需有 results 下 round168-image-kernels、round228-scatter、round382-evidence 三个 zip，以及 obj 下的 r238/driver、r362/driver、r529/fullframe、r623/variants/bias。工具检查导出器、ELF 前导、PAL 模板、驱动及 shader 输入，身份见 [images.json](images.json)。基线 734、745、758、759、783 都要求产物逐字节相同。

```bash
R=experiments/native-aco/rdna4
python3 "$R/compile_images.py" --fixtures "$FIX"
python3 "$R/compile_images.py" --fixtures "$FIX" 734-fast 734-center 783-prefetch 783-mark 758-plain 758-mix16
python3 "$R/search_pool.py"
python3 "$R/schedule.py"
python3 "$R/flow_trial.py"
python3 "$R/locality.py" "$FIX/experiments/native-aco/results" obj/gfx12/locality.json
```

这些命令共用临时导出器，需串行运行。schedule.py 读取固定版本的调度源码和 Ninja 链接参数，只在 obj 下写修改后的副本。locality.py 另需 NumPy、fg-projection-coverage-evidence.zip 和 fg-phase-reuse-evidence.zip。图像编译器复用旧工具的 gfx1201 设备选择分支，使用原生矩阵布局和 wave32。Windows 上通过下列命令测试隔离变体。

```bat
python %R%\candidate.py E03 783-prefetch --sdk "%AMD_SDK%"
python %R%\study.py --runtime %U% --out obj\gfx12\search E03
```

实验 DLL 仅供指定的离线用例。783-mark 依赖支持标记的消费者，758-plain 要求生产者写入零 alpha，540-cache 额外使用三个根常量。这些变体不得直接安装。study.py 检查产物身份和溢出、运行三方校验、短计时及条件满足时的完整计时，记录回退或待审查状态。它不自动改动产品源码。

## 计时含义

每次独立进程预热 64 批，校验第 0–3 批和从 64 开始的 8 或 480 批。每批校验输入色彩、深度、运动向量、可选 HUDless、所有生成相位和真实输出。性能轮不做读回，也不加载探针 DLL。idle 无附加绘制，light 和 heavy 分别加 2 和 24 个视图。async 在 light 的基础上加入独立计算队列，按 6/2/2/2 分配 12 个 64 MiB 缓冲区访问轮次，仅用于 4×。

GPU 时间戳定义 first 为第一次 NGX 求值，later 为后续求值总和，fg 为所有相位之和，batch 从首个绘制开始至最后相位和异步队列都结束。cpu 为主机在各次 NGX 求值调用内的 QPC 时间总和，不包含整个队列提交。单位均为毫秒。每组先做两对 A/A，再做 ABBA 和 BAAB。四对 A−B 均超过两对 A/A 的最大绝对差才标记 gain，反向同理。问号表示证据不足。检查批耗时、首相位与 P95 回退后再决定是否保留。

evidence.py 可从原始运行目录重新核算试验记录，依赖早期稀疏物理跟踪 `obj/gfx12/probe/long/profile.txt`。原始文件留在本机 obj，仓库提交摘要、逐轮耗时和原始文件散列。静态并发度、延迟估计与探针微秒数不作为 Release 性能。
