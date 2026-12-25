# RX 9070 XT 离线回放

从仓库根目录运行。原生 Windows D3D12 负责执行，WSL 只做离线编译。程序不会启动游戏、写游戏目录、安装驱动或联网。输出使用新的目录名，保留之前的证据。正式测试期间只启动一个回放进程，避免并发构建。

## 准备

[E66–E69](../results/gfx1201/round66/README.md) 在包含 Navi 31 修复的 E65 上测试第四张投影纹理的描述符复用、分组写入和共享标记。该组使用独立的 `base66` 对照。历史试验沿用原提交编号，candidate.py 从 main 完整历史中的对应版本和 2e8290e 还原构建输入，无需变基前的备份分支。浅克隆或不含 Git 历史的源码包无法执行这一步。

- Windows x64、PCI 1002:7550、带 C++ 和 Windows SDK 的 VS 开发者命令行、Python 3.11+。插件构建沿用根目录说明的子模块、已编译的 dxil-spirv 和 AMD 扩展头文件。
- 将原 P0 资产放在 `obj/replay/runtime`。文件和 SHA-256 见 [runtime.sha256](../rdna3/replay/runtime.sha256)，场景署名和授权见 [原宿主说明](../rdna3/replay/README.md)。上游可以使用 `master.dll` 或插件文件名，哈希固定。这里不分发 SDK、模型、场景或上游二进制。
- A 使用 `2e8290e048cbb691be1ff251614fe93f1c1642a5` 在独立目录编译的无探针 Release。将该构建保存在 `obj/gfx12/base/bin`，亦可用 `--base` 指向其他明确记录的控制版本。B 为当前候选。U 为独立上游。三者从同一输入分别运行。
- [环境记录](../results/gfx1201/environment.json) 包含本轮基线和交付二进制的散列。MSVC 的本地重建可能含不同的链接时间戳，复测以当次 pins.json 为准。

## 构建与运行

E48 起的 4K 单资源对照使用 [E26b 复测流程](../results/gfx1201/round48/README.md)，以已验收的 8ff4ab1 DLL 作 A。下列早期命令仍以各自原版本作对照。

[E60–E65](../results/gfx1201/round60/README.md) 增加独立计算队列的强度控制、双队列时间戳、深度 Gather 和权重共享。使用 --loads light async3 async6 async9 async 固定额外绘制两个视图。单独构建带 --trace-queues 的宿主并在 replay.py 中传同名参数，才能采集队列时间戳。这套诊断不会写入正式计时表。复核历史 E26b 和基于它的 785 试验需要先重建固定版本的 783-sparse。

在 x64 VS 开发者命令行运行。以下命令假设环境变量 AMD_SDK 指向含 AmdExtD3DDeviceApi.h 的目录。

```bat
set R=experiments\native-aco\rdna4
set D=dlssg_to_xefg_intel_is_better.dll
set U=obj\replay\runtime
python %R%\test_replay.py
python experiments\native-aco\verify_resources.py
python %R%\build_host.py
python %R%\candidate.py base --baseline --sdk "%AMD_SDK%"
python %R%\candidate.py shipping --sdk "%AMD_SDK%"
python %R%\candidate.py audit --sdk "%AMD_SDK%" --probe --control
set B=obj\gfx12\shipping\bin\%D%
set P=obj\gfx12\audit\bin\%D%
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\uhd --verify 480 --samples 480 --loads idle light heavy async
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\qhd --size 2560 1440 1706 960 --expect fused-759-plain --verify 480 --samples 480 --loads idle light heavy async
python %R%\matrix.py --runtime %U% --test %B% --out obj\gfx12\matrix --qhd --forward-base %P% --time-multipliers
python %R%\replay.py --runtime %U% --test %P% --base %P% --out obj\gfx12\tails --size 2560 1440 1706 960 --profile tail --expect fused-759-plain --verify 480 --loads
python %R%\replay.py --runtime %U% --test %P% --base %P% --out obj\gfx12\forward --size 2560 1440 1706 960 --profile physical --flags forward --loads
python %R%\replay.py --runtime %U% --test %P% --base %P% --out obj\gfx12\physical --profile physical --expect fused-758-plain --loads
```

`--loads` 后留空表示只校验。正向深度使用修正了散射分类的控制构建，并与 U 比较。旧 A 先递增未识别次数，随后才根据 PSO 找到 741 或 742。回放仍拒绝任何未识别派发。诊断控制臂在 tail 模式主动让组合派发返回失败，触发真实的 681 + 736 回退。候选臂执行 759 并打开 keepTail。每个相位在围栏完成后读回 1280×720×16 字节，检查物理网格、完整张量和最终图像。tensors 模式用于比较其余网络张量，仪器会拆开尾部，不能据此证明 759 已执行。

## 离线编译与搜索

使用 XeFG-ACO2 内的 Mesa 26.3.1、编译专用 RADV、drm-shim、GCC 15、Clang 22、glslang、SPIRV-Tools 和 Python msgpack。Mesa 路径为 `/opt/xefg/26.3.1`。RDNA 3 和 RDNA 4 共用[项目内离线输入](../results/gfx1201/v2/inputs/README.md)。首次在空目录使用时运行 `python3 experiments/native-aco/rdna4/v2_assets.py restore`。已解包时仅需校验。驱动及着色器的原始固定值见 [images.json](images.json)。

```bash
R=experiments/native-aco/rdna4
FIX=obj/gfx12/fixtures
python3 "$R/v2_assets.py" verify
python3 "$R/compile_images.py" --fixtures "$FIX"
python3 "$R/compile_images.py" --fixtures "$FIX" 734-fast 734-center 783-prefetch 783-mark 758-plain 758-mix16
python3 "$R/search_pool.py"
python3 "$R/schedule.py"
python3 "$R/flow_trial.py"
python3 "$R/locality.py" "$FIX/experiments/native-aco/results" obj/gfx12/locality.json
```

这些命令共用临时导出器，需串行运行。schedule.py 读取固定版本的调度源码和 Ninja 链接参数，只在 obj 下写修改后的副本。locality.py 另需 NumPy、fg-projection-coverage-evidence.zip 和 fg-phase-reuse-evidence.zip。图像编译器复用旧工具的 gfx1201 设备选择分支，使用原生矩阵布局和 wave32。

下列命令重建后续实验。736 和网络层 644、671 都会先核对原版。LOCAL_MIX 和 EAGER_COLOR 还需 GNU patch。isa.py 通过 libLLVM-22.so 读取 PAL ELF 的代码段，遇到不支持的编码就停止该对象并留空计数。它使用 results/gfx1201/profile-4k.csv 的资源表，结果写入 obj/gfx12/isa。

~~~bash
python3 "$R/compile_images.py" --fixtures "$FIX" 736 736-omit1 783-omit1 758-omit1 783-omit2 758-omit2
python3 "$R/compile_images.py" --fixtures "$FIX" 783-neighbors 783-block 758-block 758-LOCAL_MIX 758-EAGER_COLOR
python3 "$R/compile_images.py" --fixtures "$FIX" 758-equal 758-rows 758-pitch19 758-pitch20 758-pitch24 758-octets
python3 "$R/compile_images.py" --fixtures "$FIX" 783-geometry 783-compact 783-offsets 783-sparse
python3 "$R/compile_images.py" --fixtures "$FIX" 759-1080 759-ultra
python3 "$R/pool_variants.py"
python3 "$R/decoder_trials.py"
python3 "$R/pool_fusion.py"
python3 "$R/decoder_fusion.py"
python3 "$R/decoder_fusion.py" --audit
python3 "$R/flow_trial.py" --joint
python3 "$R/fusion_cost.py" obj/gfx12/fusion.csv
python3 "$R/isa.py"
~~~

Windows 上使用下列命令测试隔离变体。

```bat
python %R%\candidate.py E03 783-prefetch --sdk "%AMD_SDK%"
python %R%\study.py --runtime %U% --out obj\gfx12\search E03
python %R%\candidate.py E17 645-fuse1 --sdk "%AMD_SDK%"
python %R%\candidate.py E18 671-fuse10 --sdk "%AMD_SDK%"
python %R%\candidate.py E18audit 671-audit10 --probe --sdk "%AMD_SDK%"
python %R%\replay.py --runtime %U% --test obj\gfx12\E18audit\bin\%D% --base %P% --profile tensors --fusion E18 --out obj\gfx12\E18tensor --loads
python %R%\candidate.py E28 540-joint --sdk "%AMD_SDK%"
python %R%\candidate.py E40 --graph barriers --sdk "%AMD_SDK%"
python %R%\candidate.py E41 --graph reuse --sdk "%AMD_SDK%"
python %R%\study.py --runtime %U% --out obj\gfx12\fusion E17 E18 E28 E40 E41
```

实验 DLL 仅供指定的离线用例。783-mark 依赖支持标记的消费者，758-plain 要求生产者写入零 alpha，540-cache 额外使用三个根常量。这些变体不得直接安装。study.py 检查产物身份和溢出、运行三方校验、短计时及条件满足时的完整计时，记录回退或待审查状态。它不自动改动产品源码。

## 计时含义

每次独立进程预热 64 批，校验第 0–3 批和从 64 开始的 8 或 480 批。每批校验输入色彩、深度、运动向量、可选 HUDless、所有生成相位和真实输出。性能轮不做读回，也不加载探针 DLL。idle 无附加绘制，light 和 heavy 分别加 2 和 24 个视图。async 在 light 的基础上加入独立计算队列，每批固定 12 个 64 MiB 缓冲区访问轮次。E96 宿主允许 2×–6×，绘制期间分配 6 轮，其余 6 轮按累计整除分给生成相位。4× 仍为 6/2/2/2，6× 为 6/1/1/1/1/2。双队列时间戳诊断仍限 4×。

验证[倍率扩展](../results/gfx1201/v2/E96/README.md)时，给 `matrix.py` 加 `--expanded`。这会检查 1440p 2×–6× 的 759、4K 3×–6× 的 785 和 4K 2× 的 758。历史回放保留原条件。`replay.py --flags custom_time --loads` 使用新版宿主设置非默认插帧时间，并核实插件接受了该参数。

GPU 时间戳定义 first 为第一次 NGX 求值，later 为后续求值总和，fg 为所有相位之和，batch 从首个绘制开始至最后相位和异步队列都结束。cpu 为主机在各次 NGX 求值调用内的 QPC 时间总和。新版宿主另记 submit，覆盖各相位命令列表的 Close 和 ExecuteCommandLists，旧宿主的这列留空。单位均为毫秒。每组先做两对 A/A，再做 ABBA 和 BAAB。四对 A−B 均超过两对 A/A 的最大绝对差才标记 gain，反向同理。问号表示证据不足。检查批耗时、首相位与 P95 回退后再决定是否保留。

evidence.py 可从原始运行目录重新核算试验记录。传入 --trace obj/gfx12/physical/check-B.txt 可使用新的全相位跟踪，缺省读取本机早期的稀疏跟踪。原始文件留在本机 obj，仓库提交摘要、逐轮耗时和原始文件散列。静态并发度、延迟估计与探针微秒数不作为 Release 性能。

## 故障和历史状态

以下命令的运行目录需尚未创建。故障控制只修改隔离副本。自检失败时要求观察到预期警告和关闭状态，其他故障仍要求 Full ACO。每组的全部输入及输出仍须与独立上游一致。

~~~bat
set Q=--size 2560 1440 1706 960
python %R%\candidate.py missing --fault missing --sdk "%AMD_SDK%"
python %R%\candidate.py copy --fault copy --sdk "%AMD_SDK%"
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\switch25 %Q% --n 6 --switch --loads
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\selftest25 %Q% --fail-test --loads
python %R%\replay.py --runtime %U% --test obj\gfx12\missing\bin\%D% --out obj\gfx12\missing25 %Q% --expect replay=combined-dispatch-declined --loads
python %R%\replay.py --runtime %U% --test obj\gfx12\copy\bin\%D% --out obj\gfx12\copy25 %Q% --expect directWritten=false --loads
python %R%\replay.py --runtime %U% --test %B% --out obj\gfx12\cut25 %Q% --scene cut --expect fused-759-plain --loads
python %R%\fault_evidence.py --out obj\gfx12\faults.csv obj\gfx12\switch25 obj\gfx12\selftest25 obj\gfx12\missing25 obj\gfx12\copy25
~~~

## 有条件省略第四张投影的写入

E11a 的三个专用内核只在 4K 指定配置使用。候选版本必须在派发 784 前成功导入 785 和拆分消费者 786。若要单测拆分，另外构建替换原资源编号的故障副本。只有明确声明固定四倍时序的离线 E28 能用 --fixed-phases，共用的光流计算不涉及调用方未来的输出纹理。

~~~bat
python %R%\candidate.py E11guard --paired --sdk "%AMD_SDK%"
python %R%\candidate.py E11audit --paired --probe --sdk "%AMD_SDK%"
python %R%\candidate.py E11split 783-omit1 758-omit1 736-omit1 --fault split --sdk "%AMD_SDK%"
set G=obj\gfx12\E11guard\bin\%D%
set H=obj\gfx12\E11audit\bin\%D%
python %R%\replay.py --runtime %U% --test %G% --out obj\gfx12\guard11 --verify 480 --expect fused-785-pair --loads
python %R%\replay.py --runtime %U% --test %H% --base %P% --out obj\gfx12\guard11physical --paired --profile physical --expect fused-785-pair --loads
python %R%\replay.py --runtime %U% --test %H% --base %P% --out obj\gfx12\guard11tensors --paired --profile tensors --loads
python %R%\replay.py --runtime %U% --test obj\gfx12\E11split\bin\%D% --out obj\gfx12\split11 --expect replay=combined-dispatch-declined --loads
python %R%\replay.py --runtime %U% --test %G% --out obj\gfx12\guard11full --verify 480 --verified obj\gfx12\guard11 --expect fused-785-pair --samples 480 --loads idle light heavy async
~~~

--verified 仅复用已完成的独立校验，复核三臂的身份、输入、宿主、配置、图像和路由。计时始终重新运行。study.py 在第三轮起要求短测两个顺序的均值都超过 A/A 才自动延长测试。也可以手工追加独立确认。保留标准始终检查四对差值。

## E45d 与 E26

E45d 使用 783-sparse、758-omit1 和 736-omit1。--specialized 通过实际几何参数决定能否进入该路径。--paired offsets 要求诊断版的三个物理资源身份完全匹配。projections 在原有 UAV 转 SRV 前读回四张 R10 纹理。控制臂的每张纹理都要与恢复后的候选纹理逐字节散列一致。校验器要求所有相位共同确定唯一的 C、D 槽位。读回只在诊断构建启用。

~~~bat
python %R%\candidate.py E45safe --specialized --sdk "%AMD_SDK%"
python %R%\candidate.py E45audit --specialized --probe --sdk "%AMD_SDK%"
set G=obj\gfx12\E45safe\bin\%D%
set H=obj\gfx12\E45audit\bin\%D%
python %R%\replay.py --runtime %U% --test %H% --base %P% --out obj\gfx12\pixels --profile projections --paired offsets --expect fused-785-pair --loads
python %R%\replay.py --runtime %U% --test %H% --base %P% --out obj\gfx12\tensors --profile tensors --paired offsets --loads
python %R%\replay.py --runtime %U% --test %G% --out obj\gfx12\guard45full --expect fused-785-pair --verify 480 --samples 480 --loads idle light heavy async
python %R%\candidate.py E26a 759-1080 --sdk "%AMD_SDK%"
python %R%\candidate.py E26b 759-ultra --sdk "%AMD_SDK%"
python %R%\replay.py --runtime %U% --test obj\gfx12\E26a\bin\%D% --size 1920 1080 1280 720 --out obj\gfx12\screenE26a --expect fused-759-1920 --loads idle async
python %R%\replay.py --runtime %U% --test obj\gfx12\E26b\bin\%D% --size 3440 1440 2293 960 --out obj\gfx12\screenE26b --expect fused-759-3440 --loads idle async
~~~

对 E45d 单独构建 --specialized --fault missing784、missing785、missing786 和 decline785。前三种情况应观察到 fused-758-plain，最后一种必须观察到 replay=combined-dispatch-declined。E26 的两个试验 DLL 临时占用 759 槽位，只允许在相应的单一尺寸下离线运行。

## 后续实验及完整读回

固定的 --control 使用 c1606c1，包含 E25 和投影读回。--extents 从 0df999f 构建，并在隔离副本为 1920 或 3440 单独分配 787、788。该参数可以同时指定两个宽度。用 study.py 测组合时需要指定 --width。无实验参数的 candidate.py 使用当前源码。

~~~bash
python3 "$R/compile_images.py" --fixtures "$FIX" 783-camera 758-camera 736-camera 783-dual 758-dual 736-dual 758-packed
python3 "$R/deep_fusion.py"
python3 "$R/batch_pool.py"
python3 "$R/schedule.py" ssa-control ssa-reuse
python3 "$R/isa.py"
~~~

~~~bat
python %R%\candidate.py E19 648-fuse4 --sdk "%AMD_SDK%"
python %R%\candidate.py E30 645-strips --sdk "%AMD_SDK%"
python %R%\candidate.py E10a 783-camera 758-camera 736-camera --sdk "%AMD_SDK%"
python %R%\candidate.py E46 783-dual 758-dual 736-dual --sdk "%AMD_SDK%"
python %R%\candidate.py E47 783-sparse 758-packed 736-omit1 --sdk "%AMD_SDK%"
python %R%\candidate.py extentWide --extents 3440 --sdk "%AMD_SDK%"
python %R%\candidate.py wideProbe --extents 3440 --probe --sdk "%AMD_SDK%"
python %R%\candidate.py wideMiss788 --extents 3440 --fault missing788 --sdk "%AMD_SDK%"
set W=obj\gfx12\extentWide\bin\%D%
set V=obj\gfx12\wideProbe\bin\%D%
set S=--size 3440 1440 2293 960
python %R%\replay.py --runtime %U% --test %V% --base %V% %S% --out obj\gfx12\wideTail --profile tail --expect fused-788-plain --verify 480 --loads
python %R%\replay.py --runtime %U% --test obj\gfx12\wideMiss788\bin\%D% %S% --expect replay=combined-dispatch-declined --out obj\gfx12\missing788 --loads
python %R%\replay.py --runtime %U% --test %W% %S% --out obj\gfx12\wideFull --expect fused-788-plain --verify 480 --samples 480 --loads idle light heavy async
python %R%\replay.py --runtime %U% --test %H% --base %P% --out obj\gfx12\combined480 --profile combined --paired offsets --expect fused-785-pair --verify 480 --loads
python %R%\audit_evidence.py --out obj\gfx12\checks.json obj\gfx12\combined480 obj\gfx12\wideTail
python %R%\projection_cost.py obj\gfx12\combined480 obj\gfx12\guard45full --out obj\gfx12\cost.csv
python %R%\camera_dependencies.py obj\gfx12\images\783-sparse\base.s --out obj\gfx12\camera.csv
python %R%\replay.py --runtime %U% --test %G% --scene traverse --loads variable --expect fused-785-pair --verify 480 --samples 480 --out obj\gfx12\dynamic45
python %R%\replay.py --runtime %U% --test %G% --scene traverse --loads variable --expect fused-785-pair --samples 480 --out obj\gfx12\variableRepeat
python %R%\variable.py obj\gfx12\dynamic45 obj\gfx12\variableRepeat --out obj\gfx12\variable.csv
~~~

E19 和 E30 的诊断 DLL 在同一变体上加 --probe，用 --profile tensors --fusion E19 或 E30 校验物理派发和张量。645-stacked 需要三份同时就绪的输入，编译后不生成可直接替换 645 的清单。单相位实验 645-strips 按三段分别读取原始边界。E10a、E46、E47 用 E45d 作计时对照。

traverse 的相机沿近街轨迹行进。variable 在额外视图和独立计算队列上施加可变负载，每 40 个位置变一次。回放逐批校验视图数量，并保持输入视图不变。variable.py 对两轮交叉试验按相同的 480 个动画位置重新分组，保留全部样本。projection_cost.py 还会核对诊断与计时进程的宿主身份、输入和图像读回。

## 累计版本复核

以下示例继续使用前文的 W、P 和 U。受保护的超宽版按编译清单重建，verify_dll.py 以只读数据资源方式核对 Windows DLL 内两张资源表的全部槽位。这里 P 是带探针的 --control，只用于正向深度诊断。计时用无探针的基线。

~~~bat
python %R%\verify_dll.py %W%
python %R%\matrix.py --runtime %U% --test %W% --forward-base %P% --qhd --out obj\gfx12\matrix26
python %R%\matrix.py --runtime %U% --test %W% --forward-base %P% --stress wide --out obj\gfx12\stressWide
python %R%\matrix.py --runtime %U% --test %W% --forward-base %P% --stress uhd --out obj\gfx12\stress26
python %R%\matrix.py --runtime %U% --test %W% --forward-base %P% --qhd --time-multipliers --out obj\gfx12\matrix26timed --only 3840-2x 2560-2x 3840-3x 2560-3x 3840-5x 2560-5x 3840-6x 2560-6x
python %R%\replay.py --runtime %U% --test %W% --expect fused-785-pair --verify 480 --samples 480 --loads idle light heavy async --out obj\gfx12\ext4K
python %R%\replay.py --runtime %U% --test %W% --size 2560 1440 1706 960 --expect fused-759-plain --verify 480 --samples 480 --loads idle light heavy async --out obj\gfx12\extQHD
~~~

若首轮某些负载的完整插帧未超过噪声且无稳定回退，只再做一次独立确认。复制该轮 replay.py 命令，改用新的输出目录，将 --loads 设为所有未确认负载。保留两次测试。下面列出本轮的复测选择，重新运行时依据新测量决定是否传入 --primary-repeat 和 --wide-repeat。打包工具会拒绝复用原始时间戳、改动主机或输入、只复核部分未确认负载及任何稳定回退。

~~~bat
python %R%\replay.py --runtime %U% --test %W% %S% --expect fused-788-plain --verify 480 --samples 480 --loads async --out obj\gfx12\wideRepeat
python %R%\replay.py --runtime %U% --test %W% --expect fused-785-pair --verify 480 --samples 480 --loads idle --out obj\gfx12\ext4Krepeat
python %R%\replay.py --runtime %U% --test %W% --size 2560 1440 1706 960 --expect fused-759-plain --verify 480 --samples 480 --loads idle --out obj\gfx12\extQHDrepeat
python %R%\replay.py --runtime %U% --test %W% --n 3 --expect fused-758-plain --verify 480 --samples 480 --loads idle --out obj\gfx12\ext3xrepeat
python %R%\acceptance.py --release %W% --multipliers obj\gfx12\matrix26timed --multiplier-repeat obj\gfx12\ext3xrepeat --qhd-repeat obj\gfx12\extQHDrepeat --primary obj\gfx12\ext4K --primary-repeat obj\gfx12\ext4Krepeat --matrix obj\gfx12\matrix26 --stress obj\gfx12\stress26 --wide obj\gfx12\wideFull --wide-repeat obj\gfx12\wideRepeat --wide-tail obj\gfx12\wideTail --wide-stress obj\gfx12\stressWide --wide-missing obj\gfx12\missing788 --qhd obj\gfx12\extQHD --out obj\gfx12\reports26 --package obj\gfx12\validated-E26b
~~~

## 全原生 ACO MotionMap 管线复现编译

`motion-map-noedge.elf`、`stem-map-whole.elf`、`stem-map-whole-pq.elf` 与 `tail-map.elf` 的 GLSL 源码位于 `experiments/native-aco/kernels/{motion_map_noedge,stem_map_whole,tail_compose_map}.comp`，可由 `compile_motion_map.py` 逐字节复现编译。脚本直接从仓库内的 `elf/feature-pair.elf`（783 根签名）与 `elf/tail-pair.elf`（758 根签名）提取 PAL `.note` 模板，自动编译内嵌的 RADV 导出器，并逐字节核对 SHA-256。

在配备离线 Mesa 26.3.1 工具链（`/opt/xefg/26.3.1`）、`glslangValidator`、`spirv-val`、`clang`、`gcc` 与 `python3-msgpack` 的 Linux/WSL 环境中运行：

```bash
python3 experiments/native-aco/rdna4/compile_motion_map.py --fixtures obj/gfx12/fixtures
python3 experiments/native-aco/verify_resources.py
```

如需覆盖仓库中的 `.elf` 文件，追加 `--write` 并运行 `python3 experiments/native-aco/verify_resources.py --write`。若 `tail-map` 需指定自定义 RADV ICD，可传入 `--tail-icd <path>`。
