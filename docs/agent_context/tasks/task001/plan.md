---
task_id: task001
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 交互式 SW 异步转换
## Goal
已运行窗口中用打开、Ctrl+O、拖入或 F5 读取 SLDPRT/SLDASM。转换期间可旋转旧模型，持续显示文件名、阶段或真实计数和取消入口。成功后才在主线程加载并更新标题、树和原文件记录。
## Relevant Files
application/F3DStarter.{cxx,h}、vtkext/private/module/vtkF3DImguiActor.cxx、bin/swview、packaging/windows/f3d_clip_win.py、sw_progress.py、scripts/test_sw_open.py。优先使用现有机制，避免新增外部依赖。
## Required Behavior
- 取消立即生效，取消按钮或 Esc，提供可测试命令。停止对应转换子树，保留其他进程和共享缓存，退出不遗留任务。
- 新请求覆盖旧请求，切换到普通文件、移除文件组、失败、退出时不得由过期结果覆盖。失败保留原模型、选项、当前索引。注意多文件组、文件监视和重载相机语义。
- 复用跨平台转换及缓存锁，保留同步启动、离线渲染、命令脚本和回放。仅真实交互循环走异步。避免渲染线程访问竞争和阻塞等待。
## Verification
Coder 增加可重复的交互回归，建议 Xvfb+xdotool，模拟慢转换，验证取消、替换、失败、成功和退出。Codex 负责运行 BUILD_JOBS=4 ./scripts/build.sh、xvfb-run -a python3 -B scripts/test_sw_open.py、新测试和真实装配，反馈后由 coder 修订。
## Documentation Requirements
写 tasks/task001/summary.md，列出改动、用例、未测风险。更新 state.json 到 awaiting_review。不要自行批准。
## Out Of Scope
本轮不改外部启动行为、BOM、测量、渲染算法、打包发布或 git 历史。禁止外发模型、读取凭证或修改已有 AGENTS.md。
## Acceptance Criteria
真实窗口保持响应，进度可见，取消/失败和替换不破坏原场景或缓存，成功可重载，无残留进程，同步路径回归通过。
