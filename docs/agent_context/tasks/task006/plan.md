---
task_id: task006
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 并行准备装配显示网格与零件外观
## Goal
Task005 后 EGA 冷转换实测 4.58s，冷首帧约 5.77s。profile 显示外观多进程池等待占约 1.2s，读取装配显示网格不依赖外观结果。尝试让两者重叠，消除不必要等待。不能降低质量、不增设新依赖。
## Required Behavior
- 限 payload/usr/share/f3d-clip/sw_appearance.py、sw_convert.py、scripts/test_source_appearance.py。尽量少改。沿用原有 ProcessPoolExecutor、任务数量、串行回退、确定顺序。优先让主线程发起进程池 map 或 submit，另行提取根装配显示网格，随后按原顺序收集结果。可将预取包成上下文管理器，或使用其他清晰的拆分。保留 prefetch_all 公共行为。避免从后台线程 fork、避免嵌套并行，进度报告留主线程。Windows spawn、Linux、禁用外观、少量零件、brep、空任务、任务异常均兼容。模型错误不可被外观的回退吞掉或重跑。任何路径退出都关闭进程池，用户取消应杀干净进程树。不要改变共享网格及位姿、原材料或缓存语义，输入和所有输出逐字节一致。建议提供诊断开关 SWVIEW_OVERLAP=0 恢复串行阶段便于 A/B 测试。
- 写可复现测试覆盖执行顺序、失败传播、回退和池关闭，无需实际私有样本。修改尽量小。
## Verification
Codex 负责交错计时、产物哈希、完整回归、真实 EGA 取消与重试。若实测未改善会据结果调整。
## Out Of Scope
不碰 AGENTS.md 和其他任务，不提交、不推送、不构建或测试、不读取私有样件。
## Documentation Requirements
记录设计和限制于 docs/agent_context/tasks/task006/summary.md。
