---
task_id: task012b
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 实体转换工具变化时更新 SW 缓存
## Goal
修复 f3d-step-tess 独立升级后仍命中不含解析圆的旧 SW 转换缓存。当前只纳入 Python/可选显示网格库，task011 仅改二进制导致 task009 的缓存不失效。
## Required Behavior
- 在 bin/swview 和 payload/usr/bin/swview 同步修改，Python here doc 接收实际选择的 tess 可执行文件路径。packaging/windows/f3d_clip_win.py 在 scene_key 中使用 TESS。仅 auto/brep 在文件存在时纳入 tess 字节内容和明确分隔标记，mesh 路径保持原有键。文件不存在（空字符串）或不可读不能破坏纯显示转换，不能将当前目录当作文件。保持文件锁、装配引用失效行为和输出路径语义，注意带空格与中文路径。避免额外子进程。不要改转换器本身。
- 加入最小回归测试，使用临时目录副本和合成 SLDPRT，验证同一路径同大小不同 tess 内容会使 auto/brep 失效，mesh 仍命中。可覆盖 Linux 和 Windows scene_key，禁止改写真实工具。尽可能精简。既有打包测试没有构建环境也应继续运行。
## Verification
Codex 独立验证真实样件、冷启动、命中、并发和引用更新、应用内重载，Windows 便携包后续验收。
## Out Of Scope
不改 AGENTS.md、用户 CAD 或其缓存，不提交、不推送、不运行测试或构建，不读私有样件。
## Documentation Requirements
docs/agent_context/tasks/task012b/summary.md。
