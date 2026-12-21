---
task_id: task010
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 让查看器测量 SW 实体转换的解析圆边
## Goal
将 task009 的 SolidWorks B-Rep 完整圆绑定到对应的 VTK primitive，利用现有解析圆拾取与测量逻辑，验证在普通、实例化和损坏元数据场景下的行为。
## Required Behavior
- vtkext/public/module/vtkF3DGLTFImporter.cxx/.h 中使 ImportActors 覆盖在各支持 VTK 版本工作，原来 < 9.6.2 的颜色修复保留条件。参考本机 VTK 头的只读副本 validation/cc/headers/vtkGLTFImporter.h, vtkGLTFDocumentLoader.h。Loader->GetInternalModel()->Meshes[i].Primitives[j].Geometry 是局部 vtkPolyData。精确按索引附加名为 F3DOCCTCircles 的 vtkDoubleArray，9分量，保持局部坐标，实例变换由 vtkF3DRendererMeasurement.cxx 执行。禁按 actor 顺序或文件名猜测，不改原几何。
- 仅本项目生成的 .gltf（asset.generator 精确为 f3d-clip sw_convert (native OpenSW)），文件读取使用 vtksys::ifstream 支持 UTF8，使用 VTK 自带的 nlohmannjson，必要时在 public/module/vtk.module 添加依赖。限定文件大小（例如 32 MiB），跳过不相关的大文件，常规 glTF 和纯 mesh 生成文件尽可能避免重复全量 JSON 解析。无需 GLB。数组长度和模型中每个 mesh 的 primitive 数量均须一致，先验证再绑定，包含上限、行恰好 9 个有限数、等半径正交非零、异常时降级。损坏的可选数据不能导致显示失败、越界或其他 primitive 错配。避免深递归与过量分配。
- scripts/test_measurement.py 用 task009 生成的 pair.gltf 和实际测量命令，测内径约 10.247 mm、双孔中心距 24 mm 与 OCCT 解析圆边来源，不显式指定单位。验证共享 mesh 第二实例平移，普通 generator/缺失或错误 extras 不出现解析来源。参考 CAD 原夹具，SW 变换 (x,z,-y) 后相机可能为 12,104,0 焦点 12,4,0 上 0,0,-1，视角 30，800x800 透视，像素 300 400、500 400。可由 Codex 调整实测反馈。保持现有旧用例。
## Verification
Codex 负责构建、QA、真实转换测量和原有回归；实测未通过由 CC 修改。
## Out Of Scope
不改测量数值精度逻辑、不把纯网格标作 CAD，不改 AGENTS.md、用户文件和其他任务，不读私有样件，不测试构建提交。
## Documentation Requirements
docs/agent_context/tasks/task010/summary.md 记录限制。
