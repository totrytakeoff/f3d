---
task_id: task008
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 识别内置 SW 转换器输出的毫米单位
## Goal
Codex 用原始 SLDPRT 直接打开并执行 measure_mode distance 和两个指定坐标 (0,0,0)、(3,4,0)，报告为 5.000 模型单位，应为 5.000 mm。当前仅匹配旧版 sw_to_gltf (f3d-clip)，漏掉当前 asset.generator。先解决单位识别，再做解析圆。
## Required Behavior
- vtkext/private/module/vtkF3DRendererMeasurement.cxx 限定 glTF asset.generator 精确匹配 f3d-clip sw_convert (native OpenSW) 和旧版 sw_to_gltf (f3d-clip)，避免用文件名或任意字符串命中。优先用已经解析的 VTK metadata，若无请做小开销、限制读取量的稳妥解析。普通 glTF、混合未知仍为模型单位，STEP 和显式用户指定单位保持原行为。考虑中文路径和超大文件。不要改变几何或单位缩放算法。
- 在 scripts/test_measurement.py 加入自动测试真实转换器生成的合成 SLDPRT（可用 scripts/test_sw_conversion.py 的 fixture 生成能力）、普通 glTF、误导性同名节点、旧版 generator、显式用户覆盖，断言报告。不依赖私有样件。改动尽量小。
## Verification
Codex 构建和验收，含直接打开显示网格和实体转换真实零件。
## Out Of Scope
不改其他任务，不做解析圆，不修改 AGENTS.md，不读私有样件，不测试不提交。
## Documentation Requirements
记录到 docs/agent_context/tasks/task008/summary.md。
