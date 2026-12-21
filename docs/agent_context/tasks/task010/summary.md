---
task_id: task010
type: summary
status: implemented_pending_qa
from: coder
to: qa
revision: 0
requires_review: true
---
# 查看器测量 SW 实体转换的解析圆边

## 改动范围

- `vtkext/public/module/vtkF3DGLTFImporter.h`
- `vtkext/public/module/vtkF3DGLTFImporter.cxx`
- `vtkext/public/module/vtk.module`
- `scripts/test_measurement.py`
- 本记录。未修改项目状态、AGENTS.md、其他任务文件或用户文件；按要求未执行构建、测试和提交。

## GLTF Importer

- `ImportActors` 在所有支持的 VTK 版本上覆盖；`< 9.6.2` 的颜色修复仍保留原条件，在调用父类后执行。
- 在父类创建 actor 前，仅当文件满足以下条件时读取 glTF primitive 元数据：
  - 使用 `vtksys::ifstream` 以二进制方式打开 `GetFileName()`，支持 UTF-8 路径；文件大小上限 32 MiB，超过则跳过；不处理 GLB。
  - 只读取前 64 KiB，用字节查找 `f3d-clip sw_convert (native OpenSW)` 仅快速预筛掉无关文件；普通 glTF 及旧版/错误 generator 不读取剩余文件。预筛不承担最终判定。
  - 对本项目候选文件读取剩余内容（总大小已受限），若文本中不存在 `f3dOcctCirclesV1` 则直接跳过，避免纯 mesh 输出进行全量 JSON 解析。
  - 全量解析带深度上限 64、事件数上限 200 万，仅捕获 `StopJsonParse` 和 `nlohmann::json::exception`；格式错误或超限时静默降级。
  - 完整解析成功后，以最终 `doc` 中顶层 `asset.generator` 的字符串严格等于 `f3d-clip sw_convert (native OpenSW)` 确认身份（避免重复键和节点名被误判）。
- 先校验再绑定：JSON `meshes` 数组长度必须等于 `Loader->GetInternalModel()->Meshes` 长度，每个 mesh 的 `primitives` 数组长度必须等于模型对应 mesh 的 `Primitives` 长度。对每个 primitive，`extras.f3dOcctCirclesV1` 必须为数组，单 primitive 上限 16384 行、总上限 262144 行；每行恰好 9 个有限数值，且圆心/两个半径端点满足半径相等（相对容差 1e-9）、正交、半径非零且叉积非零。结构不符、类型不符或任一行无效时整体丢弃可选元数据，不抛出到显示路径。
- 校验通过后按 mesh/primitive 索引写入 `Primitives[j].Geometry->GetFieldData()`，数组名为 `F3DOCCTCircles`、9 分量 `vtkDoubleArray`，保持网格局部坐标，不改三角形、点或原有属性；不按 actor 顺序或文件名关联。校验阶段用单个 `vector` 暂存 `(Geometry, vtkSmartPointer<vtkDoubleArray>)`，逐行直接写入数组、不保留中间行副本，无无关 extras 的 primitive 不分配数组，全部校验通过后再统一 `AddArray`。实例平移仍由 `vtkF3DRendererMeasurement.cxx` 读取 actor 矩阵执行。
- `vtkext/public/module/vtk.module` 的 `PRIVATE_DEPENDS` 增加 `VTK::nlohmannjson` 与 `VTK::IOGeometry`（`vtkGLTFDocumentLoader.h`）。

## 测试脚本

`scripts/test_measurement.py` 保持原有全部旧用例，并复用 `test_sw_conversion.py` 的 `find_tess_binary()`、`export_step_gltf()` 从 `testing/measurements/pair.step` 生成 `cad/pair.gltf`：

- `cad-gltf-rim`、`cad-gltf-pair`：不显式指定单位，验证自动识别 `mm`、直径 10.247 mm、双孔中心距 24.000 mm、P1/P2 均为解析圆心，并断言来源行精确为 `几何来源：OCCT 解析圆边；`，排除网格拟合/显示网格。
- `cad-gltf-instance-rim`、`cad-gltf-instance-pair`：两个 node 共享同一 mesh，第二实例沿 X 平移 48 mm，用相应平移后的相机验证解析圆心随实例矩阵移动到 x=48/72。
- `cad-gltf-plain`：同几何改普通 generator，仍得到相同数值但断言来源为 `显示网格`、单位模型单位，且不含 OCCT 来源。
- `cad-gltf-missing-extras`：保留本项目 generator、缺失 extras，回退网格拟合；断言拆为独立的 `P2: 24.000, 4.000, ` 与 `[圆孔圆心]` 两个子串，避免负零舍入差异。
- `cad-gltf-bad-extras`：保留本项目 generator、第一 primitive extras 为退化圆行，整体降级为网格拟合，显示与测量仍正常。
- 未找到 `f3d-step-tess` 时仅跳过新增的 `cad-gltf-*` 用例，旧用例仍运行。

## 限制

- 仅支持本项目当前转换器输出的 `.gltf` 文本，且 `asset.generator` 值需完整出现在文件前 64 KiB 内（本项目 `GltfBuilder` 将 `asset` 写在开头）；不处理 GLB、旧版 generator 或外部 glTF extras。64 KiB 前缀查找只是快速预筛，若字符串跨前缀边界会被当作无关文件跳过。
- 32 MiB JSON 上限、行数/事件数上限与整体降级策略会放弃超大或部分损坏文件中的圆元数据，退化为显示网格拟合；显示几何不受影响。
- 圆元数据只用于已存在的圆边，不补造缺失几何，也不改变测量数值算法。
- 新增 C++ 与测试脚本未在本机执行；真实转换测量、共享实例、损坏元数据处理、旧回归及 Windows/Linux 构建由 Codex 验证，实测反馈后可再调整测试期望或实现。
