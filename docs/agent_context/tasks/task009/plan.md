---
task_id: task009
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在 SW 实体转换时保留完整圆边
## Goal
让 SolidWorks B-Rep 转换可以保留 OCCT 完整圆边，支持现有单圆直径与双孔中心距工具，避免在有精确边时拟合显示网格。仅包括 B-Rep 真正给出的完整圆边，mesh 模式不伪造 CAD 数据。此次实现生产端，后续 task010 在查看器绑定到真实 primitive。
## Required Behavior
- plugins/occt/f3d_step_tess.cxx 按每个输出 BodyMesh 对应的同一 Shape 采集完整圆的中心和两个垂直半径端点（9 个 double，单位 mm），参照 plugins/occt/module/F3DOCCTShapeConverter.cxx 的 F3DOCCTCircles 规则，排除非圆、开弧、退化、非有限、异常。不可污染三角网格。保留老二进制前缀兼容性。可在 batch 输出文件末尾追加带版本魔数和逐体计数的可选扩展，其余旧格式可读。无有效圆时不写。明确边界和长度检查，损坏的可选元数据不能导致网格失效。
- payload/usr/share/f3d-clip/sw_convert.py 读取同一体对应的圆，Z-up 转 Y-up mm，保留双精度。对每个真正有圆的 B-Rep primitive，写入 glTF primitive.extras.f3dOcctCirclesV1，值为数组，每行恰好 9 个数。共享网格局部坐标，不烘焙实例矩阵。无圆或纯显示路径不得改变输出。不要按文件名或拓扑猜关联。保持现有读取、缓存行为和可测性，尽可能精简。
- scripts/test_sw_conversion.py 或独立测试：包含旧格式、损坏扩展、多体、无圆、真实 testing/measurements/pair.step 通过本项目 tess 和 Python 导出 glTF，确认正确位置、直径约 10.247、中心距 24、无轴变换错误。可加 --fixture 参数输出临时合成 SW 生成器 glTF 供后续测量端验收。无构建时保留原有测试可运行。
## Verification
Codex 独立构建、验证真实 SW OLE 和 STEP、多体、显示与网格未改变。
## Out Of Scope
不要修改查看器、现有用户 CAD、AGENTS.md、其他任务，不私自构建测试、提交推送、不读私有样件。禁止把网格拟合标为解析或宣称能恢复所有 SW CAD。
## Documentation Requirements
记录格式与风险于 docs/agent_context/tasks/task009/summary.md。
