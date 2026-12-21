---
task_id: task011
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 识别由同一闭合线框内圆弧构成的整圆
## Goal
实测 OpenSW 导出的一件 SLDPRT 有 104 条圆弧但没有单独闭合圆边，其中 8 个完整的圆线框分别由两段半圆组成。另一件样件只有开弧。让 SW 转换在 OCCT 解析拓扑上识别由分段圆弧组成的整圆，保留已有单边圆，不凭显示网格或相近端点推断。
## Required Behavior
- 仅修改 plugins/occt/f3d_step_tess.cxx 和测试。利用 OCCT 原始拓扑中的单个闭合 TopoDS_Wire，拒绝包含直线、非圆、退化、重复边、未连通、非有限及开放的线框；所有有向边首尾拓扑严格相连，成环且无重走，每条为真圆弧且同圆心、同半径、同平面，各段沿统一方向（考虑 edge.Orientation() 和 circle.Axis() 反向）。总圆心角一整圈，拒绝重复/重叠/缺口，严谨误差容限与首尾实际曲线点，避免仅依赖角度总和，可用 BRepTools_WireExplorer 并确认遍历了所有边。若仅实现两弧也可，优先简洁可靠。异常只影响元数据。若相邻面共享线框/边，同一组弧仅输出一次；不要重复单边圆。复用已有构造 tuple 逻辑，保持二进制格式和原始显示网格。若需新增 OCCT 链接依赖保持各平台一致。
- 可在 scripts/test_sw_conversion.py 或独立自动化测试为原有 testing/measurements/pair.step 合成分段圆（不更改原文件，临时处理），验证两段半圆识别成功，开弧/不同心或同一半圆重复拒绝，原有整圆无重复。可选用独立小型 C++ OCCT 测试替代。不要引入大型 fixture，不使用私有样件。
## Verification
Codex 构建并独立对比真实 OLE 8 个圆，另一件为 0，验证 2.500 mm 直径、36 mm 中心距和几何不变，以及合成回归。
## Out Of Scope
禁止改 AGENTS.md、用户 CAD、单独 STEP 读取器、业务 UI、已有测量语义，不读私有样件、不自行构建测试提交推送。
## Documentation Requirements
docs/agent_context/tasks/task011/summary.md 记录判定条件和未覆盖范围。
