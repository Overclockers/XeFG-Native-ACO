# P6 · 避免 Flip Meter 内部交换链重复进入 Streamline

适用于本机《燕云》的 B 方案，DLSSG 输入、FlipMeter 输出、dlssg-to-xefg 插件。宿主以 [Optiscaler-Venom 765fda1d](https://github.com/LorenzoKy/Optiscaler-Venom/tree/765fda1d8535995d777d97fa49b69cb7edf77f50) 为基础。只替换游戏主目录中的 dxgi.dll，先备份旧文件。不要改动 Streamline 子目录、插帧插件、INI 或注册表。退出游戏后再替换或恢复。OptiScaler 标题应显示 765fda1d-P6。

## 原因与处理

原游戏日志中，AMD 接口和 Flip Meter 使用同一内部交换链 50AA9BD0，Streamline 追踪的游戏侧地址为 50AAB150。启动到退出共 9259 条同类警告。根据 [Streamline 的 DXGISwapChain::Present](https://github.com/NVIDIA-RTX/Streamline/blob/main/source/core/sl.interposer/dxgi/dxgiSwapchain.cpp#L248-L289)，notifyAfterPresent 位于正常底层提交之后，负责筛选后续回调。该警告不能作为丢帧计数。

[补丁](../../../../../rdna4/fsr_compare/p6_flipmeter.patch)只处理 DLSSG 输入的 Flip Meter 内部提交。在创建时通过 OptiScaler 现有的 CheckForRealObject 获取 Streamline 的底层接口，验证同一 HWND 和首缓冲区的 IUnknown 身份，持有独立引用。仅内部 Present 和测试用 Present/Present1 改用这一接口。游戏侧 Streamline、AMD 扩展创建、缓冲区、ResizeBuffers、队列、时间目标和帧索引保持原路径。未识别出相同资源时沿用原路。未过滤警告或更改日志级别。

- 运行后检查 OptiScaler.log 中的 `Fields P6 queued Present route: SL base`。若显示 `unchanged` 则未启用内部路径切换。
- 4× 仍需确认 Flip meter mode 1、generated frames 3、status 0、result 0。新增 `Fields P6 driver notifications` 计数，记录首次 32 条及以后每 2048 条的累计拒绝数。没有该记录就不能判定驱动每帧均成功。
- 测试中使用隐藏窗口，未进入《燕云》。未测显示延迟、画面节奏和实机驱动逐帧通知。

## 隔离验证

使用游戏同版 Streamline 2.14.16 的 interposer、common 和 pcl，主机调用 40 次普通 Present，中间测试 Present1 与 ResizeBuffers。另一轮在普通提交之前额外调用一次 DXGI_PRESENT_TEST。直接创建 DXGI 工厂的对照组正常保留原路径。两版均确认 Streamline 注册 Present 回调、AMD 创建 Flip Meter 交换链且支持 5 张生成帧。两版均出现 NVIDIA OTA 更新器不可用的记录，与交换链警告分开统计。

| 工厂和顺序 | 原版警告 | P6 警告 |
|---|---:|---:|
| Streamline 普通提交优先 | 41 | 0 |
| Streamline 测试提交优先 | 42 | 0 |
| 直接 DXGI 对照 | 0 | 0 |

[结果](routes.csv) · [样本及程序哈希](pins.json)。另用 P3 4×、静态 HUD、HDR 标志、单命令列表的 NGX 回放对比原版和 P6。12 批共 36 张输出与 48 份输入哈希一致，包含起始 4 批。该回放与隐藏窗口验证独立运行。

## 复现

从固定提交检出干净源码及子模块，在源码根目录用 `git apply -p1 --ignore-space-change` 应用补丁，按项目 Release x64 构建。实测为 VS2026 v145，禁用了预构建与打包事件，手动将 resource_build_commit.h 中的 VER_BUILD_COMMIT 标识为 765fda1d-P6，同时给 resource_build_date.h 写入 VER_BUILD_DATE 时间戳。其余使用原项目选项。链接器报告 LNK4098 运行库混用警告，另有 C4819 编码警告。与游戏原版 DLL 的编译环境可能有差异。

按 [P5 步骤](../../../../../rdna4/fsr_compare/README.md)准备 flip4 测试目录。以下 Windows 命令提示符命令中的 SDK 指向源码的 external 目录，G 指向游戏 Win64r，DLL 指向编译的 OptiScaler.dll。输出目录须尚不存在。

```bat
set "P=experiments\native-aco\rdna4\fsr_compare"
set "R=obj\fields-p6"
python -B %P%\p5_chain.py obj\fields-p5\flip4 %R%\stock --streamline "%G%\Streamline" --sdk "%SDK%\streamline"
python -B %P%\p6_verify.py %R%\stock "%DLL%" %R%\compare %R%\report
```
