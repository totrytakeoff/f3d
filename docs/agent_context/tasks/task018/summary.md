---
task_id: task018
type: summary
status: implemented
from: coder
to: reviewer
revision: 2
---
# 在零件属性中按需估算体积、质量与惯量

## 改动

- `vtkext/private/module/vtkF3DRenderer.h`、`vtkF3DRendererMassProperties.cxx`（新增，已加入 `vtkext/private/module/CMakeLists.txt`）
  - 新增独立实现文件，提供 `EstimateMassProperties(densityKgPerM3, result, error)`，界面按钮和 `mass_properties` 命令共用同一核心。
  - 单位识别由 `vtkF3DRendererMeasurement.cxx` 的共用 `EnsureMeasurementUnit()` 负责：`SetMeasuring()` 与估算都调用它，后者无需打开测量面板或启用测量工具即可识别 SW 转换 glTF、STEP/FCStd 的毫米单位；显式 `measure_units mm|cm|m|in` 不被覆盖，`measure_units model` 显式声明未知模型单位并通过 `MarkMeasurementUnitExplicit()` 同步 `UnitModelRevision` 且置 `UnitInitialized=true`，不再调用 `EnsureMeasurementUnit()` 自动识别，估算会拒绝未知单位（保留显式显示单位）。估算直接通过 `GetMeasurement().InputUnit` 读取输入单位，不再依赖前向声明的 `MeasurementInternals`。
  - 使用 `Importer` 单选节点与现有 `SelectedEntries`：校验选中节点确实存在于对应导入器 DataAssembly，按选中节点子树收集 actor 并核对当前高亮 actor 集合完全一致，不跳过任何无法识别或不同步的网格；节点上的非法 `flat_actor_id`（越界或非 actor）直接报错，不静默忽略。
  - 拒绝无选择、多选、未知输入单位（提示按 D 在测量面板设置模型输入单位，同时保留 `measure_units mm` 提示）、爆炸状态（`Explode.Factor > 1e-6`）、含动画场景（`GetNumberOfAnimations() > 0`）、无网格/空网格、非 `VTK_TRIANGLE` 单元、缺失 mapper/多项式数据、非有限矩阵或坐标、非法选择层级及不一致选择高亮。
  - 按 `GetMeasurement().InputUnit` 经 `F3DMeasurementTools::MillimetersPerUnit()` 换算到 mm；每个顶点应用 actor 完整 `GetMatrix()`（含用户矩阵、位置、旋转、缩放与平移），输出世界坐标 mm。不改动原始 CAD、缓存、源显示数据或剖切设置，剖切平面只作用于渲染，不会截断用于估算的原始几何。
  - 网格读取只扫描一次：先用 `GetCellType`/`GetCellPoints` 校验三角形拓扑与点索引范围，再在索引合法后读取顶点坐标并应用矩阵，避免非法索引时 `GetCell` 提前读取顶点，也避免逐三角面重复扫描；清理了不再使用的 include。
  - 输入限额：顶点与三角形各 1,000,000（与 `F3DMassProperties` 一致），选中对象最多 4096；只在显式调用时遍历几何，不逐帧计算。
  - `GetMassPropertiesSelectionState()` 以 importer 指针、模型修订号与 `vtkF3DMetaImporter::GetSelectionRevision()` 判断选择/模型变化；`GetMassPropertiesStateSignature()`（非 const，返回 POD）只记录输入单位、爆炸参数及签名；单选节点（`GetSelectedNodes().size() == 1`）且 actor 数不超过 4096 时遍历 `SelectedEntries` 记录所有 actor 矩阵 MTime 的最大值（vtk 时间戳全局递增），单选单个 actor 时仍记录 actor 指针与 actor MTime；多选不逐帧遍历，不再每帧用 `ostringstream` 遍历全部选中 actor 或序列化矩阵；未估算且无错误时不查询矩阵状态，大装配多选不会构造巨量字符串。
- `vtkext/private/module/vtkF3DImguiActor.h/.cxx`
  - 零件属性面板增加可滚动的独立内容子窗口和“体积 / 质量估算”区域；窗口尺寸约束、子窗口高度和横向滚动条按视口大小收紧，适配小窗口查看长数值与惯性矩阵。
  - 提供手动密度输入框（kg/m³，可留空），不会从旧 TSV、材料信息或默认材料推断；空文本/纯空白表示无密度，非有限、非正数或非数字文本报可读中文错误并与空密度严格区分。密度文本变化立即清空旧结果与旧错误。
  - 只有点击“估算体积 / 质量”按钮才调用核心；显示表面积 mm²、体积 mm³、世界质心 mm；提供密度时显示密度 kg/m³、质量 kg 和 3×3 质心惯性矩阵 kg·mm²，未提供密度时明确显示未计算。失败显示中文原因。
  - 结果区标注范围：均匀密度、基于选中显示网格、未检测自交、剖切不截断原始几何；密度字段上方固定显示“选中显示网格 · 均匀密度（kg/m³，可留空）”，输入后单位仍可见。
  - 选择/模型修订号变化时清空旧结果与手填密度，即使属性面板期间关闭也在每帧检查；输入单位、actor/矩阵 MTime 或爆炸状态变化时清空旧结果，不跨选择保留密度。未估算且无错误时不查询矩阵状态。
- `vtkext/private/module/vtkF3DMetaImporter.h/.cxx`、`vtkF3DInteractorStyle.cxx`、`library/src/interactor_impl.cxx`
  - 新增 `vtkF3DMetaImporter::FindNodeForActor(actor, importerIndex, nodeId)` 公共映射：从导入器 actor 找到装配树行（保留单子节点带 label 祖先上溯），供普通鼠标左键选择、右键上下文菜单、`select_pick` 共用；多选 Toggle、右键不破坏已有选择和渲染行为保持不变。
  - `vtkF3DMetaImporter::GetSelectionRevision()` 记录实际选择变更（含先取消再重选同一对象），供属性面板廉价失效判断。
  - `vtkF3DMetaImporter::Clear()` 开头调用 `ClearSelection()`，并清理与旧装配节点有关的显隐缓存（隔离状态、隔离前显隐、显隐撤销栈），避免切换模型后残留旧选择 id 与“已选 2 个零件”。
  - 新增 `mass_properties [density_kg_m3]`：最多接受 1 个密度参数，严格解析为有限正数；成功时用 `log::info` 输出单行 JSON，失败或参数错误抛出命令运行时异常并以非零退出。无密度时 `density_kg_m3`、`mass_kg`、`inertia_kg_mm2` 输出 `null`。
  - 新增 `select_pick x y`：严格解析整数坐标并校验窗口范围后渲染并调用 `PickModelActor(x, y)`，映射交给共用 helper；空处点击清空选择。越界、非法参数、未映射对象抛出运行时异常，命令脚本以非零退出，不越界崩溃。现有鼠标与树选择行为未改动。
- `scripts/test_mass_properties.py`
  - 自建内嵌 glTF 单位盒（含列主序世界矩阵：缩放 + 45° Z 旋转 + 平移），不依赖私有数据。
  - 覆盖无密度（null）、指定密度质量与惯量解析值、cm→mm 单位换算、SW 转换 glTF（`asset.generator` 为 `f3d-clip sw_convert (native OpenSW)`）未开测量即自动识别 mm 且显式 `measure_units model` 保持未知并拒绝估算、剖切不截断几何、未知单位提示 `measure_units mm`、无选择、非法密度（0/负数/非数字/NaN/inf/多余参数）、缺失一面的非闭合网格、`select_pick` 越界与严格参数、空处拾取清空选择、模型文件不被修改。

## 命令

```text
mass_properties [density_kg_m3]
select_pick x y
```

`mass_properties` 成功输出单行 JSON 示例：

```json
{"centroid_mm":[...],"density_kg_m3":null,"inertia_kg_mm2":null,"mass_kg":null,"surface_area_mm2":52.0,"volume_mm3":24.0}
```

提供正数密度时：

```json
{"centroid_mm":[...],"density_kg_m3":1000.0,"inertia_kg_mm2":{"ixy":5e-06,"ixz":0.0,"ixx":4.5e-05,"iyy":4.5e-05,"iyz":0.0,"izz":2.6e-05},"mass_kg":2.4e-05,"surface_area_mm2":52.0,"volume_mm3":24.0}
```

- `centroid_mm`：世界坐标 mm（已按输入单位换算）。
- `surface_area_mm2` / `volume_mm3`：mm² / mm³。
- `density_kg_m3`：输入密度；未提供为 `null`。
- `mass_kg`、`inertia_kg_mm2`（`ixx/iyy/izz/ixy/ixz/iyz`，质心、均匀密度、kg·mm²）：仅提供密度时输出数字，否则为 `null`。

## 使用范围与限制

- 只估算当前单选节点的显示三角网格；范围在面板中明确标注为“选中显示网格”。
- 仅支持闭合、流形、单壳、全三角形网格；开放边、非流形、非三角形单元、多壳/内腔、退化几何由 `F3DMassProperties` 拒绝并返回中文原因。
- 未检测自交；不解析 CAD B-rep，不读/改源 CAD、缓存或导出文件。
- 要求已知输入长度单位；未知单位时提示按 D 打开测量面板设置模型输入单位，也可用 `measure_units mm|cm|m|in` 声明；`measure_units model` 显式声明模型单位未知并拒绝自动识别，估算会报未知单位。
- 爆炸状态和含动画场景整体拒绝；切换选择、模型、单位、矩阵或爆炸后面板结果失效。
- 测试脚本未在本地运行（按任务要求不构建、不提交），待 Codex 独立构建、数值回归与私有桌面交互验收。

## 未改动

- 未修改 UIActor 基类公共接口、AGENTS.md、项目状态或其他用户文件。
