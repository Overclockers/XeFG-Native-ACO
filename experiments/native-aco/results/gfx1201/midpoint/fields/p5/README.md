# FSR Fields P5 游戏出帧路径对照

## 选择出帧路径

A 使用 NvngxFG 和 auto，游戏内的 Streamline 负责调度。B 使用 DLSSG 和 FlipMeter，由 OptiScaler 创建交换链并调用 AMD 驱动扩展。两者均选择 dlssg-to-xefg 和 P3。已有游戏安装中的 OptiScaler 为 765fda1d，本地供参考的源码为 424b183b。测试使用游戏目录中 DLL 的独立副本。[哈希记录](pins.json) · [复现步骤](../../../../../rdna4/fsr_compare/README.md)

本机上一次实际游戏会话的日志显示 A，4× 时 Anti-Lag 2 设置 26144 微秒。切换 UI 合成方式时曾出现 useHUD true 和 XeFG fallback，随后重新选中 FSR Fields 并成功捕获。4× 标签不足以证明插帧后端及出帧方式。

## 已测试的部分

- 通过现有 OptiScaler DXGI 代理在隐藏 HWND 上创建 3840×2160 R10 三缓冲交换链，核对三个缓冲区、DXGI_PRESENT_TEST 和设备状态。日志显示自定义插件已初始化，驱动返回能力掩码 0x29C3、最多 5 张生成帧、状态 0，并成功创建 Flip Meter 交换链。这里没有向游戏提交输入，也没有显示画面。
- 分开用回放宿主调用 NGX 插件。对照每相位单独提交、提供独立 OutputReal 的 A，与单条命令列表记录全部相位、只给每张生成帧独立 UAV、OutputReal 为空的 B。B 按本地 OptiScaler 源码模拟调用，未声称复现已安装版本的全部内部行为。每种倍率单独运行两次，输入使用 Tokyo 树冠场景、反向深度、HUDLess、静态 HUD 保护、HDR 标志、2560×1440 渲染及 3840×2160 输出。
- [逐倍率结果](comparison.csv)汇总启动时的 4 批和预热后的 8 批。240 份输入哈希、180 张插帧输出哈希全部一致。180 张包含起始重置时的复制图，120 张为稳态插帧。4× 组的 36 张全部一致，其中 24 张为稳态。每组稳态插帧均互不重复且与真实帧不同。2× 保持原生 AMD 路线。对照不覆盖不同游戏输入、颜色空间或真实显示顺序。

## 游戏内验证

使用打包目录里的 Capture.cmd 采集当前 A，完全退出游戏后用 B-FlipMeter.cmd 切换并重新启动。保持无边框全屏、4×、153 FPS 及相同场景，使用同样方式采集 B。A-Nvngx.cmd 可在退出后切回。切换只替换 FrameGen 下的 FGInput 和 FGOutput 字段，写入前保存完整带时间戳的备份。按原始 INI 副本执行 A → B → A，结果逐字节一致。

Status.cmd 分别报告当前配置与最近日志。B 需要检查 chain_created、frame_index_4x、last_generation 和 last_limit_us。期望分别为 true、true、Fields 4x、26144。驱动配置成功不保证每次通知都生效。日志可能滞后，默认日志级别也可能省略单次错误。

采集工具等待 6 秒切回游戏，然后按进程 ID 采集约 20 秒，在工具目录的 captures 下保存数据。对比显示间隔波动、P99、超过 10 ms 的数量、未显示数量和硬件合成比例。失焦或首尾日志不匹配时剔除整轮。原有游戏 PresentMon 记录用于离线验证 CSV 解析。尚未完成 B 的实机游戏采集，不能断定其体感或延迟优于 A。
