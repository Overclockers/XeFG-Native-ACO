# P1.3 多帧生成热切换

在 OptiScaler 左侧选择 `dlssg-to-xefg`，进入 Settings，勾选 `FSR Fields MFG (3x-6x)` 用 FSR Fields，取消勾选用 XeFG。默认勾选。点击 Save Settings 可保留选择，键为 `[Plugin.dlssg-to-xefg]` 下的 `FsrFieldsMfg`。2× 在支持的输入上保持原生 FSR。配置不兼容时保留原有 XeFG 回退。

在每批的第一张生成帧读取开关。切换时先清空旧的计时窗口，重置目标路径的历史，首批重复当前真实帧。首次使用时初始化对应后端，可能有短暂停顿。两者都运行过后会继续保留两套上下文，增加显存占用。非活动路径不执行推理。比较耗时请保持该页打开，等数值稳定后比较每张真实帧对应的 GPU 时间。

## 回放

使用 `experiments/native-aco/rdna4/fsr_compare/build.py` 编译回放程序，使用 `preview_build.py` 编译插件。按 P1.2 的方式执行 `preview_opti.py HOST PLUGIN RUNTIME OUT --toggle --game-inputs`。默认 4×。在第一张生成帧提交后模拟点击菜单控件，切换时不等待 GPU 空闲。

- 在第 64、66、68、70 批的第一阶段之后切换。第 65、67、69、71 批的所有输出均为对应真实帧，确保没有读到上次使用该后端时的历史。其余采样批次的生成帧互不相同，并且与真实帧不同。两套上下文各创建一次。
- 4× 使用真实游戏日志中记录的 4K R10、2560×1440 输入、独立真实帧输出、HDR 标志和 UI 插值。额外使用 `--dxgi-reference` 核对启用 DXGI 设备信息替换后所有采样输出一致。
- 2× 以 `--start-xe --n 2 --toggle --game-inputs` 测试，四次点击均未创建 XeFG 上下文。3×、5×、6× 覆盖共享输出，6× 以关闭开关启动。
- 使用安装目录的 OptiScaler DXGI 代理和 AMD 库，在独立主机里通过插件菜单回调模拟点击。尚未验证游戏内实际点击、显示节奏和显存增量。
