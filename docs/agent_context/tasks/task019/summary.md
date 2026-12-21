---
task_id: task019
type: summary
status: implemented
from: coder
to: reviewer
revision: 2
---
# task019 summary

## 改动

- `plugins/occt/module/F3DOCCTShapeDistance.h/.cxx`（新增）
  - 为每个显示实例在 `vtkPolyData` 的 field data 中附加仅内存有效的 `F3DOCCTShapeRef` 标记数组（`vtkTypeUInt64Array`，仅存观察者 tag，不序列化指针）。
  - 标记数组上挂载私有 `vtkF3DOCCTShapeDistanceCommand`（`vtkCommand` 子类），持有轻量 `TopoDS_Shape` 引用和该实例的装配位姿矩阵；生命周期跟随标记数组观察者。
  - 计算时在插件内校验第二形体的标记数组、通过 `GetCommand(tag)` 获取命令并 `IsA` 验证私有类名，随后组合 actor 世界矩阵与实例位姿，拒绝非有限/奇异/非刚体仿射变换。
  - 对两个形体的全部面构建 `TopoDS_Compound`，调用 `BRepExtrema_DistShapeShape`，检查 `IsDone`、解数量、支持类型、有限结果和端点一致性，并捕获 `Standard_Failure`。闭合体包含按面距离处理，不误报相交。
- `plugins/occt/module/vtkF3DOCCTReader.cxx`
  - `ShapeMap` 同时保留直接读取的 `TopoDS_Shape` 引用。
  - XCAF 实例路径（STEP/IGES/XBF）在既有 `vtkTransformFilter` 输出上附加实例位姿；BREP 和非 XCAF 直读路径附加恒等位姿。
- `plugins/occt/module/vtkF3DFCStdReader.cxx`
  - 直接读取的 FCStd 形体（已含放置位姿）同样附加解析形体引用。
- `plugins/occt/module/CMakeLists.txt`
  - 加入新源文件/私有头，并为模块添加私有目录 `vtkext/private/module` 以共享协议头。
- `vtkext/private/module/F3DOCCTDistanceProtocol.h`（新增）
  - 插件与 renderer 共用的私有请求/状态结构、标记数组名、命令类名、命令事件 id 和容差常量，不引入 OCCT 依赖。
- `vtkext/private/module/vtkF3DRendererMeasurement.cxx`
  - 最小表面距离在第二次拾取时（非逐帧）优先调用 OCCT 曲面计算；成功时保留世界坐标最近点 A/B、距离并标记来源。
  - 无命令/数据无效/无解析形体/变换不支持/计算失败时回退原有显示网格三角面算法，并在消息中给出明确回退原因。
  - 面板和报告通过 `GeometrySource()` 显示“OCCT 曲面”或“显示网格”，消息说明 BRepExtrema 容差为 1e-7 模型单位。
- `vtkext/private/module/F3DMeasurementTools.h/.cxx`
  - `Result` 增加 `OCCTSurface` 来源标志，随 `Value` 的保存/恢复/清空/新建自动维护；最小表面距离的几何来源按该标志返回“OCCT 曲面”或“显示网格”。
- `scripts/test_measurement.py`
  - 生成 `pair-shifted.step`（将 `#20` 坐标 `(24.,0.,0.)` 替换为 `(24.,7.,0.)`），使用 `cad_camera`、`measure_pick 300 400` / `500 470` 验证 `5.000 mm`、`几何来源：OCCT 曲面` 和算法容差，并禁止出现显示网格或旧网格结果。
  - 既有 glTF `gap` 用例增加“显示网格回退：未附带 OCCT 曲面数据”和来源断言。
- `scripts/TestMeasurementTools.cxx`
  - 增加最小表面距离 OCCT 来源在新建/历史恢复中的保留与清空检查。
- `docs/MEASUREMENT.md`
  - 更新工具说明、几何范围、回退原因、容差、来源标识与回归描述。

## 局部返修

- `plugins/occt/module/vtkF3DOCCTReader.cxx`
  - 用 `vtkPolyData::SafeDownCast` 接收 `vtkTransformFilter` 输出并检查空指针，类型不符时不添加该实例块。
  - 仅当 `F3DOCCTCircles` 是 9 分量 `vtkDoubleArray` 时才复制实例圆弧数据，含未验证类型时安全跳过。
- `vtkext/private/module/vtkF3DRendererMeasurement.cxx`
  - Gap 分支先以 `GetGeometry(a/b, false)` 获取数据尝试 OCCT 曲面计算，避免提前生成显示网格 BVH；仅在 OCCT 不可用时才调用 `GetGeometry(a/b, true)` 并检查 `Surface` 后执行 `DistanceTo`。
  - 调用 OCCT 回调时显式传入 `F3DOCCTDistanceProtocol::CommandEventId`，不再使用事件 id 0。
- `plugins/occt/module/F3DOCCTShapeDistance.cxx`
  - `Execute` 校验 event id 必须等于 `CommandEventId`，其它事件直接拒绝。
  - 显式 `distance.SetDeflection(Tolerance)`，使 `BRepExtrema_DistShapeShape` 使用共享容差常量。

## 验证说明

按任务要求未在本工作区运行构建、测试或提交，由 Codex 独立验收。
