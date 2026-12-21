# 2026-12-21 测试包验收

同一源码提交 `b268799`，未发布正式 Release。开发版之后提交的 `1fdf28a` 直接 STEP 曲面距离不在这两份包中。

| 目标 | 检查结果 |
|---|---|
| [Windows 2022 win5](https://github.com/totrytakeoff/f3d/actions/runs/50790123855) | 初次链接失败的清单对话框异常构造调用已改为原样重抛。修复后工作流通过。下载 [artifact](https://github.com/totrytakeoff/f3d/actions/runs/50790123855/artifacts/17433034376) 并用 `unzip -tq` 检查外层和内层 ZIP，通过 |
| Wine 与独立 Xvfb 桌面 | 中文文件名启动，取消和 F5 重试，保留源路径，应用内打开和重载普通、OLE、装配及中文零件，通过 |
| Arch Linux | 在本地用 `git archive b268799` 准备源码副本，使用 `BUILD_JOBS=4 ./scripts/build.sh` 构建，临时将 PKGBUILD 测试包修订调为 6.8。归档内 opt 和 usr 与构建结果及受跟踪 helper 一致，仅打包工具额外创建空调试目录。解包后通过 bwrap 只读挂载 opt，在 Xvfb 运行，清单 8 组与选中属性 11 组全部通过 |
| 跨平台人工核对 | 同一个真实 SLDPRT 网格体积约 2663.70171 mm³，手填 7850 kg/m³ 得 0.0209100584 kg，解析圆心距离 36.000 mm。相同六实例装配导出 6 行零件与 4 组汇总，两个 CSV 逐字节相同。Wine 再次选择同名中文路径时保留已有 CSV、报告错误并返回 1 |

- 本地测试目录为 `validation/cc/arch-b268799` 和 `validation/cc/win5`。测试脚本通过 `CTEST_OPEN_DIALOG_FILE` 与 `CTEST_SAVE_BOM_DIALOG_FILE` 提供选择路径，未验证原生 Windows 文件选择框、文件关联或真实 GPU。
- ZIP 与 Arch 包的 SHA-256、路径见[项目现状](../../../PROJECT_STATUS.md)。
