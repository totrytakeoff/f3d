---
task_id: task002
type: review
status: approved
from: reviewer
to: orchestrator
revision: 2
decision: APPROVED
next_action: next_task
---
# SW 直接启动
## Decision
APPROVED

## Reviewer Verification
Linux Xvfb，证据位于本机 validation/cc。
- 首次取消再打开曾因网格反射纹理为空而崩溃。修复后用 BUILD_JOBS=4 ./scripts/build.sh 重建成功，见 startup2.log。
- 锁定真实零件的缓存，通过 bin/swview、安装目录副本中的 f3d-clip 和 bin/f3d-clip 分别直接启动，转换期间只有一个可见窗口。取消后 Ctrl+O 再开见 startup-p0ge_ns9，F5 初次重试错误恢复空相机见 startup-kfegpc69。复审修正后见 startup-ow14q9l7，三个入口的相机均与 Ctrl+O 结果完全一致。会话保留原文件名，缓存只有一份。
- scripts/test_sw_async.py 覆盖四个启动入口、取消退出、文件组导航、首次取景和缩放后重载、应用内切换和失败、子进程回收。Windows 启动器用替身验证参数分派，含无参数空窗口。详见 startup-async3.log。
- startup-reg 下 SW 转换 6 项、外观 7 项、应用内打开与拖放、测量核心和 12 个应用用例通过。离线模式另测 mesh 和 brep，见 offline。两份 swview 一致。

## Remaining Risks
Windows 打包和桌面交互需另验。Linux 安装入口用临时目录模拟。大模型的最终导入及首帧渲染仍占用 UI 线程。
