# 项目内离线输入

本机保留包位于主工作树 `bin/offline/native-aco-inputs-v2.zip`，SHA-256 为 `43d87afef1ff82ddf1bd1093d1dd8e6074edb7d33a803cdc44945f1bfd905854`。独立工作树默认把包解到自身的 `obj/gfx12/fixtures`。两份均为普通文件。移除工作树或清理 obj 前保留主工作树的包，迁机时随仓库单独复制。包包含开发材料和编译专用驱动，仅本机保存，未加入发布文件或 Git。不要把该驱动安装到系统中。

[清单](../../../../rdna4/v2_assets.sha256)固定 67 项，包括 RDNA 3 与 RDNA 4 共用的历史输入、两套 RADV 配置和库、重编源码与对象、统计归档和 Windows 构建头文件。两个 ICD 使用相对路径，生成器在实验目录中设置已校验库的绝对路径。编译器源码使用 GCC 文件名前缀映射，以固定断言中的逻辑文件名。映射不要求该逻辑目录存在。

本机 Windows 回放另用当前仓库内的 v6、旧实验宿主、独立上游和 Tokyo 运行库。编译需要本机 VS、Windows SDK、仓库内的 dxil-spirv 和 Vulkan-Headers 依赖，以及 XeFG-ACO2 的 `/opt/xefg/26.3.1` 工具链。开发材料包不包含通用工具链或运行库。

## 干净目录重建

从包含本分支源码的干净工作树执行。首次运行需要恢复输入，已有目录使用 verify。非标准工作树可在 restore 时传入 `--archive`。脚本在写入前验证每个成员，不覆盖已有目录。

```bash
R=experiments/native-aco/rdna4
python3 -B "$R/v2_assets.py" restore
python3 -B "$R/v2_assets.py" verify
bash "$R/v2_rebuild.sh"
python3 -B experiments/native-aco/rdna3/build.py
python3 -B "$R/compile_images.py" 734 745 758 759 783 736
python3 -B "$R/v2_independent.py" .
```

本机复核在 `obj/gfx12/independent` 下进行。52 个 gfx1100 文件与全部入库 Navi 31 ELF 逐字节一致。六个 gfx1201 通用内核及六个 E70 标签符合冻结摘要，其中 E70 的 SPIR-V、ACO body、ELF 和清单双目录一致。见[核对结果](rebuild.json)。这是离线重编验证，RDNA 3 实机仍未测。

清理时缺失的三个 RADV 对象通过冻结 C 源及 Mesa 的 compile_commands.json 重编，沿用原哈希。790 和 791 的 SPIR-V 从保存的汇编、原根表顺序和描述符别名关系生成，经 spirv-val、PAL 着色器签名、原始 gfx1201 body 和重建 gfx1100 ELF 核验。可在独立副本中用 `python3 -B "$R/v2_restore.py"` 重做这五项并检查原件。
