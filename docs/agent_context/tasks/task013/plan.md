---
task_id: task013
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在常用测量中支持解析圆心吸附
## Goal
用户能从真实孔边取解析圆心测两点距离、三点夹角、三点定圆或点到面，能与普通点击混用。不开启时所有操作保持原有语义。
## Required Behavior
- vtkext/private/module/F3DMeasurementTools、vtkF3DRendererMeasurement、vtkF3DImguiActor、library/src/interactor_impl.cxx 增加默认关闭的「吸附解析圆心」复选框和 measure_snap_center on|off 命令。UI 提示靠近可见完整圆边点选，仅适用两点距离、三点夹角、三点定圆、点到面第一个取点。自动遵守重选和撤销。其他模式禁用或隐藏选项，现有单圆和双孔测量、网格顶点开关、脚本指定点不变。保持面板可用，更新交互签名。
- 复用已有圆边筛选逻辑和 actor 变换，靠近边优先解析圆心，无符合条件完整圆时继续原顶点/表面行为，不能将圆孔中心附近的空白、纯网格拟合或非均匀缩放椭圆强制吸入。吸附路径避免为纯网格构建大规模特征边或 locator。不要给普通点击增加显著开销。标记和点坐标为真实解析圆心，报告含 [解析圆心]。GeometrySource 按点来源区分全解析、混合网格、指定坐标，不能宣称曲面距离精确。原有其它测量报告格式兼容。
- scripts/test_measurement.py 覆盖直接 STEP、转换 glTF、中文路径、关闭后不吸附、混合普通点与解析圆心、无解析元数据的后备，以及适用模式边界。至少验证两个 24 mm 间距实例和夹角/点到面，实际点击。必要时 scripts/TestMeasurementTools.cxx 增核心用例。更新 docs/MEASUREMENT.md 有关操作、命令和边界。
## Verification
Codex 独立构建和真实样件、面板、回归验证。
## Out Of Scope
保留原始文件与实体、装配位置。不改 AGENTS.md、无关任务和其他交互，不测试构建、不提交推送、不读私有样件。
## Documentation Requirements
docs/agent_context/tasks/task013/summary.md 记录改动和已知限制。
