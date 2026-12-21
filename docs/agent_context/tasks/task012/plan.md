---
task_id: task012
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在 Windows 打包时检查解析圆边转换
## Goal
让 Windows 打包 CI 使用实际随包交付的 f3d-step-tess.exe、Python 和 sw_convert 直接检查解析圆边序列化与双实体对应，覆盖与 Linux 相同的几何约束。
## Required Behavior
- 仅编辑 .github/workflows/build-windows.yml，沿用现有 pwsh 中的 STEP 和 swSmoke。用同一包的 f3d-step-tess.exe 处理 source\testing\measurements\pair.step，明确检查进程退出码、输出非空。用内嵌 Python 在已有 swSmoke 检查 read_tess_bin 返回两体，内径 10.246912、中心间距 24、Y 高度 0 和 4，各体 4 个圆。用真实 GltfBuilder 写出 glTF 并检查每个 primitive.extras.f3dOcctCirclesV1 和对应 body 一致。沿用投产的 ctypes 检查。保持简洁，不改触发器权限或打包配置。
- 用随包 f3d.exe --no-render 读取上述 glTF，检查状态文件，不能依赖交互显示或特殊 GPU。不要发布或在 runner 加入私有样件。
## Verification
Codex actionlint、本地 Linux 等价检查、单独打包分支 win4 构建并在 Wine 下实际运行后续验收。该任务代码评审只要求本机检查，远端和 Wine 在提交后进行。
## Out Of Scope
不修改 AGENTS.md、源代码、其他任务、已有命令行行为。不运行构建测试，不提交推送。
## Documentation Requirements
docs/agent_context/tasks/task012/summary.md 记录 CI 覆盖范围。
