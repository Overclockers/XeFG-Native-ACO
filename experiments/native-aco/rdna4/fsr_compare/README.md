# RDNA 4 中点复用实验

这个目录只构建 Windows D3D12 离线回放程序。选用 AMD FidelityFX Frame Generation 4.0.2 或当前项目 E96F，使用同一套 Tokyo 绘制和计时逻辑。完整结果见 [9070 XT 对照](../../results/gfx1201/midpoint/README.md)。

## P5 游戏出帧路径 A/B

[结果与边界](../../results/gfx1201/midpoint/fields/p5/README.md)包含 2× 到 6× 的逐图对照，以及单独运行的隐藏交换链检查。以下命令在 Windows 命令提示符里执行。只从现有安装读取程序和配置。使用新的 R 目录。最后一条打包命令会用临时 INI 副本做切换测试，需要游戏处于关闭状态。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\fields-p5"
set "G=E:\Games\yysls\yysls_medium\Engine\Binaries\Win64r"
set "DLL=%G%\OptiScaler\custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.dll"
python -B %P%\build.py %R%\host
for %N in (2 3 4 5 6) do python -B %P%\preview_opti.py %R%\host "%DLL%" "%G%\OptiScaler" %R%\ngx%N --game-inputs --static-hud --n %N
for %N in (2 3 4 5 6) do python -B %P%\preview_opti.py %R%\host "%DLL%" "%G%\OptiScaler" %R%\flip%N --game-inputs --static-hud --n %N --flip-batch
python -B %P%\p5_chain.py %R%\flip4 %R%\chain
python -B %P%\p5_report.py %R% %R%\report
python -B %P%\p5_pack.py %R%\kit
```

## P4 独立交换链与 Frame Index

[4K 160 Hz 实测](../../results/gfx1201/midpoint/fields/p4/README.md)包含两轮 4× 对照、逐段统计和本地交互图。只在独立程序上运行，沿用 P3 的 owned 路线。构建需要本机 OptiScaler 树中的 `OptiScaler/hooks/AmdExtFlipMeter.h`。脚本默认使用 AMD 软件目录内的 PresentMon，可用 `--tool` 指定支持相同命令和 CSV 列的版本。

以下命令用于 Windows 命令提示符。两条 `p4_display.py` 命令会短暂覆盖主屏幕，按 Esc 中止。主屏须为 3840×2160，使用新的构建和采集目录。仅复算数据时只需执行最后一条。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\fields-p4"
python -B %P%\build.py %R%\build --fields --experiment owned --flip-meter
python -B %P%\p4_display.py %R%\build %R%\auto2 --frames 64 --plan SLIEEILS
python -B %P%\p4_display.py %R%\build %R%\limit144 --frames 64 --plan SUDIIDUS --fps 144
python -B %P%\p4_report.py %R%\report %R%\auto2 %R%\limit144
```

默认输出上限为主屏标称刷新率乘 0.96 后向下取整。显式设置更低的 `--fps` 会进一步下调。U、D 区段跳过软件定时。启动顺序、通知错误和 PresentMon 覆盖由报告程序复核。用 `python -B -m unittest discover -s %P% -p "test_*.py"` 运行离线测试。

## P3 插件与独立宿主

见 [P3 测量、开关和适用条件](../../results/gfx1201/midpoint/fields/p3/README.md)。使用已有的本地编译依赖，在仓库根目录的 Windows 命令提示符运行。R、D 指向新的目录。OPTI 指向已有的 OptiScaler 运行库目录。OLD 指向保存的 P1.3 插件 DLL。构建和回放不会写入游戏目录。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\fields-p3"
set "D=obj\fields-p3-report"
set "DLL=%R%\release\bin\dlssg_to_xefg_intel_is_better.dll"
python -B %P%\build.py %R%\fields --fields
for %V in (direct fused edges hud guard clean) do python -B %P%\build.py %R%\%V --fields --experiment %V
python -B %P%\build.py %R%\paced --fields --experiment owned
python -B %P%\p3_run.py %R%\runs %D% --builds %R%
python -B %P%\p3_validate.py %R% %D% --collect --pace
python -B %P%\build.py %R%\host
python -B %P%\preview_build.py %R%\release --p3
python -B %P%\preview_check.py %R%\host %DLL% "%OPTI%" %R%\check
python -B %P%\preview_opti.py %R%\host %DLL% "%OPTI%" %R%\off --game-inputs
python -B %P%\preview_opti.py %R%\host %DLL% "%OPTI%" %R%\on --game-inputs --static-hud
python -B %P%\preview_opti.py %R%\host %DLL% "%OPTI%" %R%\toggle --game-inputs --toggle-hud %R%\off %R%\on
python -B %P%\preview_opti.py %R%\host %DLL% "%OPTI%" %R%\xe --game-inputs --toggle --static-hud
python -B %P%\p3_plugin.py %R%\check\hud-4x-separate "%OLD%" %DLL% %R%\plugin-ab %D%\plugin.csv
```

在批处理文件里将循环变量写为 `%%V`。独立宿主的 `--pace` 默认使用离屏 DXGI 交换链。加上 `--window` 会打开单独的回放窗口。两种方式都不能用来直接推断游戏的显示间隔。已有数据可省略 `--builds`、`--collect` 和 `--pace`，给定新的报告目录重新核算。正式计时应关闭其他 GPU 负载。

## P1 插件与 P2 单队列对照

见 [测量和限制](../../results/gfx1201/midpoint/fields/p2/README.md)。P1 需要本机 VS、已构建的 dxil-spirv 及 ACO 头文件，另外需要原 OptiScaler 安装中的 AMD 和 XeFG 运行库。默认 Release 不含该入口。在仓库根目录的 Windows 命令提示符执行。将 OPTI 指向包含两个 AMD DLL、libxess_fg.dll、libxell.dll 的文件夹。离线测试全部在新建目录中进行。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\fields-preview"
python -B %P%\preview_build.py %R%\p1
python -B %P%\build.py %R%\host
python -B %P%\preview_check.py %R%\host %R%\p1\bin\dlssg_to_xefg_intel_is_better.dll "%OPTI%" %R%\smoke
python -B %P%\build.py %R%\fields --fields
python -B %P%\build.py %R%\direct --fields --experiment direct
python -B %P%\build.py %R%\batch --fields --experiment batch
python -B %P%\build.py %R%\visibility --fields --experiment visibility
python -B %P%\p2_run.py %R%\runs %R%\report --builds %R%\fields %R%\direct %R%\batch %R%\visibility
```

## 4.0.2 内部数据与 6× 合成

[实测及适用范围](../../results/gfx1201/midpoint/fields/README.md)。仅供本机离线验证。先按下节构建 `%R%\build`（hybrid）和 `%R%\ab-build`（fusion），再运行以下命令。需要 NumPy、Windows SDK 10.0.26100.0 及已验证的 AMD 4.0.2 DLL。探针会保留数 GB 的诊断读回，计时进程不读回图像。各实验输出使用独立的新目录。

```bat
python -B %P%\build.py %R%\probe-build --probe
python -B %P%\build.py %R%\fields-build --fields
python -B %P%\probe_run.py %R%\build %R%\probe-build %R%\captures
python -B %P%\field_run.py %R%\ab-build %R%\build %R%\fields-build %R%\field-runs
python -B %P%\field_report.py %R%\field-runs %R%\captures %R%\field-report
python -B %P%\field_capture.py %R%\field-runs %R%\field-report %R%\field-view
python -B %P%\field_view.py %R%\field-view %R%\field-report %R%\fields.html
```

`probe_codegen.py` 从本地 SDK 生成 D3D12 命令列表的转发方法。探针在编号 65 读取字段，GPU 实验只在多倍模式把字段保存在显存中。两个模式都依赖 4.0.2 的资源命名与布局。field 与原来的 hybrid 通过独立构建区分。没有改变游戏 DLL 的运行行为。

## FSR FG 与 XeFG 多帧融合

建议先看[多帧实测](../../results/gfx1201/midpoint/fusion/README.md)。`--hybrid` 只编译一个 FSR 宿主，运行时无需 XeFG 插件、libxell、libxess_fg 或 OptiScaler.ini。2× 由 AMD 直接写输出，不创建投影资源。3× 至 6× 每对真实帧生成一次私有 FSR 中点，每个目标时刻使用项目的 XeFG 运动投影和自定义重建。此模式需要下面列出的开发依赖、DXC 和 tokyo.mesh。

在仓库根目录使用 Windows 命令提示符运行，输出目录需尚不存在。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\hybrid-local"
python -B %P%\build.py %R%\build --hybrid
python -B %P%\fusion.py %R%\build %R%\run
python -B %P%\fusion_report.py %R%\run %R%\report
```

另有研究用的 `--fusion`，默认仅对照 4×、6×。如手工指定 2×，只运行原生 AMD。多倍对照还需要 E96F 的依赖。最后两条命令可选，使用独立回放取图，生成本地 HTML 需要 NumPy。

```bat
python -B %P%\build.py %R%\ab-build --fusion
python -B %P%\fusion.py %R%\ab-build %R%\ab
python -B %P%\fusion_report.py %R%\ab %R%\ab-report
python -B %P%\fusion_capture.py %R%\ab-build %R%\ab-report %R%\capture
python -B %P%\fusion_view.py %R%\capture %R%\ab-report %R%\compare.html
```

投影取自 [XeFGSplatPadded.hlsl](../../../../src/shaders/XeFGSplatPadded.hlsl)，构建时只在副本内移动资源寄存器并适配反向深度。合成由 [fusion.hlsl](fusion.hlsl) 完成，使用两张真实颜色、当前深度和运动、投影场及中点颜色。每相位重建运动场，并根据投影一致性、两端色差和静态像素决定采样权重。双模型对照在同一直接队列上各执行一次推理，XeFG 提供真实帧副本。两种方案都未读取模型内部张量。可在本目录用 `python -B -m unittest test_fusion` 检查分流。

## 早期中点实验复现

需要 Python 3.11+、VS x64、Windows SDK 的 fxc、FidelityFX SDK v2 和 Agility 615。默认路径在 [build.py](build.py)，可用 `--opti`、`--vcvars`、`--runtime` 和 `--plugin` 覆盖。运行库目录需要冻结版 libxell.dll、libxess_fg.dll、tokyo.mesh 和 OptiScaler.ini。E96F 的 SHA-256 必须与 E96 最终发布候选一致。构建器只复制本地依赖，仓库不附带测试机的这些文件。需要设备 1002:7550。

在仓库根目录逐条运行下面的命令。目标目录必须尚不存在。各轮串行运行，避免另一项 GPU 任务同时计时。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\midpoint-local"
python -B %P%\build.py %R%\base-build
python -B %P%\run.py %R%\base-build %R%\native
python -B %P%\multi.py %R%\base-build %R%\base
python -B %P%\build.py %R%\refine-build --refine
python -B %P%\multi.py %R%\refine-build %R%\refine --scenes canopy walk cross traverse
python -B %P%\build.py %R%\splat-build --splat
python -B %P%\multi.py %R%\splat-build %R%\splat --scenes canopy walk cross traverse
python -B %P%\report.py %R%\report --native %R%\native --base %R%\base --refine %R%\refine --splat %R%\splat
```

## 实现边界

- `MIDPOINT_REPLAY` 启用离线中点和真值功能，`FSR4_COMPARE` 仅在此构建中选择 AMD。通常的 Street 宿主无需 FidelityFX SDK。AMD 的 prepare、generate、真实帧复制和资源转换都在计时内。加载时校验实际 provider，拒绝降级。
- 两个中点方案使用相同的 [合成着色器](anchor.hlsl)。首个请求先产生一张私有中点，再生成首张。到中点时原样复制。其他时刻只读取相邻颜色、运动和可选深度，每次单独派发，不提前访问未来调用方输出。渲染器保证前后两张真实颜色在整批期间有效。在插件中必须另行验证资源寿命和复制成本。
- `base` 用当前指向上一帧的 UV 运动反求采样位置。`refine` 比较六个种子的一致性，用反向深度择近。`splat` 把每个当前输入像素投到目标时刻，单个 32 位原子最大值同时记录 10 位对数深度优先级和 22 位源像素索引。每个格子保留同一来源的两个运动分量，空洞沿用 base。后两版均增加三张图一致时的静态保护。没有读写 AMD 内部网络张量。
- 真值用第二套 Street 资源独立渲染。每对真实帧之间骨骼动画前进 N 个整数 tick，相机前进一个常规步长，补帧按相机连续函数和中间整数 tick 绘制。关闭抖动，避免参考采样位置差异。验证和正式计时使用不同的动画步长与抖动条件。正式计时沿用原宿主正常抖动和一帧一个动画 tick。
- `scores.csv` 的 k=N 行表示切回真实帧，绝对残差为零，时序残差保留。其余行记录每图 RGB 误差平方和、通道数、绝对误差 P99、同屏相邻残差差分 P95、固定 HUD 内改变的通道数和双边图像摘要。`phases.csv` 的 PSNR 汇总同一相位的平方误差后计算，分位数列是逐图分位数的均值。没有进行运动对齐或人眼标定。
- `report.py` 复核本地资产、原始计时 SHA-256、调用顺序、后端、输入、真值及 XeFG 中点哈希。保留本机原始目录才能从头复算。各轮编译时间、程序哈希可能不同。
