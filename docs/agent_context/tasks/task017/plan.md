---
task_id: task017
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 闭合三角网格的质量与惯性估算核心
## Goal
为零件属性提供可验证的闭合三角网格体积、均匀密度质心与惯性张量估算核心。仅在用户明确请求且输入合格时使用。标明几何近似，不回写原 CAD 或宣称直接来自实体内核。
## Required Behavior
- 新增 vtkext/private/module/F3DMassProperties.h/.cxx，注册到 CMake，与 VTK UI 解耦，纯 C++20 可单独测试。输入三维顶点、索引三角形，已换算到世界坐标 mm。支持显式均匀密度 kg/m³，密度未知也可给体积、面积和几何质心，不得输出默认质量。质量 kg、质心惯性张量 kg·mm²，输出惯量对角和非对角项，注明约定。可用简单的 vector<array> 接口。
- 顶点按精确相同坐标焊接以处理分裂的法线/UV 接缝，避免任意公差闭合漏洞。拒绝空、非有限、越界、退化、非流形、开放边、方向不一致和零体积；只支持单个连通闭合壳体，多个不连通壳（含内腔）保守拒绝。校验边相邻方向、数量与连通性。全局反向和镜像应给相同正质量。不得把互相交叉或自交排除能力说成已验证。可加大小上限与可读错误信息，避免过高内存。
- 使用相对局部参考点的有符号四面体体积分和一、二阶矩，累积稳定，移轴至质心，避免远离原点产生消减。明确长度与密度换算。为后续 renderer 集成留简洁接口。不要每帧计算。
- scripts/TestMassProperties.cxx 独立回归，覆盖带已知解析值的长方体、四面体、旋转与平移、远离原点、反向、非对角惯量、未知/非法密度、分裂索引、坏三角形、断开和非流形网格。附便于复现测试的命令。
## Verification
Codex 本地构建和独立数值核验。后续 task018 接入选中零件及 UI。
## Out Of Scope
不在本任务做 UI、密度推断、任意 CAD 实体体积、碰撞、跨零件汇总与持久化。不改 AGENTS.md、用户 CAD、不读私有模型、不自行测试构建提交。
## Documentation Requirements
docs/agent_context/tasks/task017/summary.md 记录公式单位、数值稳定性与边界。
