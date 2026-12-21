---
task_id: task002
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 从命令行或系统直接打开 SW 时先显示窗口
## Goal
交互启动一个 SLDPRT/SLDASM 时先有可用窗口，自动走现有异步转换流程。保证进度、取消、再开、文件名、原路径与 F5，不启动第二个窗口。Linux bin/f3d-clip、两份 swview、payload/usr/bin/f3d-clip、Windows f3d_clip_win.py 都要考虑。
## Required Behavior
- 复用 task001 转换和缓存，不递归启动。处理 mode、源外观、树和字体。对有无参数、多文件、STEP 和大小写合理兼容，优先让 C++ 决定交互模式；保留 --convert-only。
- 离线输出、--no-render、statefile、命令脚本、交互回放、版本/帮助、参数错误保留确定性，原先 swview --version 用于测试预热转换不能破坏。查看 bin、payload/usr/bin、packaging/windows、application/F3DStarter.cxx。不要影响其他模型。确保对空窗口取消后的导航、退出和重试有效。
## Verification
在 scripts/test_sw_async.py 或独立测试中新增合成测试，证明慢转换时先出现窗口、可取消与重试、原始路径、无递归。Codex 负责运行 BUILD_JOBS=4 ./scripts/build.sh、原有测试、真实样件、启动入口验收与 Windows 后续打包。请保持代码精简。
## Out Of Scope
本轮不做渲染优化、BOM、测量或发布。禁止修改 AGENTS.md、提交推送或处理私有样件。沿用项目约定。
## Documentation Requirements
更新对应用户文档和 tasks/task002/summary.md，注明未测项，state.json 交给 reviewer。

## 启动验收追加问题
Linux 锁定缓存后用 swview 启动、取消、再开。首次加载后 RenderPiece 在调用 ReflectionColorTexture->Activate 时 SIGSEGV，系统转储 PID 1335737。检查空场景到模型过渡的反射 pass 初始化以及着色器变体与纹理可用性，保留正常情况下的网格反射。另由 CC 修复 vtkext 范围，其余实现保持原分工。

## 复审返工
真实零件取消后 F5 重试错误恢复空场景相机，视野被局部表面填满。首次加载要自动取景，已有模型刷新保留相机。补测试并隔离状态文件。Windows 启动器模式参数前后位置及前置查看器选项也需验证。
