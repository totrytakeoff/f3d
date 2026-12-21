---
task_id: task018
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在零件属性按需估算体积、质量与惯量
## Goal
单选后在零件属性中按需显示 task017 估算结果。保护原始文件、选中联动、爆炸位姿和单位语义。
## Required Behavior
- 在 vtkF3DRenderer 新增独立实现文件和 CMake 条目。使用现有 SelectedEntries、Importer 单选，收集选中节点下所有三角形，不允许跳过出错或不支持的网格；应用每个 actor 完整矩阵，按当前 Measurement.InputUnit 换算到 mm。拒绝未知单位（提示 measure_units mm）、非三角形、爆炸状态、无选择、多选和动态动画场景，设置合理输入限额。检查实际选择层级与 actor 结构，标注范围为选中显示网格。剖切不截断原始几何。
- 属性面板增加清晰可发现的“估算体积 / 质量”操作，允许手填可选正数密度 kg/m³（空表示无密度）。不要从旧 TSV 自动猜密度，不默认任何材料，不跨选择保留旧的手填密度。清晰显示 mm²/mm³、世界质心 mm、可选 kg 和质心惯性矩阵 kg·mm²，明确均匀密度、基于显示网格、未检测自交，失败时显示可读中文原因。支持滚动。按按钮才执行，切换选择、模型、单位、矩阵或爆炸后清空过期结果。不要每帧遍历几何。
- library/src/interactor_impl.cxx 增加 mass_properties [density_kg_m3] 真实调用，输出单行 JSON 数字（包括无密度时 null）或命令错误非零；增加可脚本使用的选取命令如 select_pick x y 或 select_node importer node，复用已有选择逻辑，不能越界崩溃。保持现有鼠标与树行为。参数解析须严格。
- scripts/test_mass_properties.py 自建内嵌 glTF 盒体，包含世界矩阵、单位、未知密度、错误路径和非闭合几何的查看器脚本回归，不依赖私有数据。
## Verification
Codex 构建、数值回归、在私有 Xvfb 桌面点击和切换模型、真实 SW 样件复核。
## Out Of Scope
不改源 CAD、缓存、导出、不改用户文件或 AGENTS.md。不要构建运行或提交。
## Documentation Requirements
docs/agent_context/tasks/task018/summary.md 记录命令和使用范围。
