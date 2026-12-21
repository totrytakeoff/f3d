---
task_id: task013
type: summary
status: implemented
from: coder
to: reviewer
revision: 1
---
# 在常用测量中支持解析圆心吸附

## 改动

- `vtkext/private/module/F3DMeasurementTools.h/.cxx`
  - `Session` 新增默认关闭的 `SnapCenter` 开关。
  - `GeometrySource()` 保留圆边直径和两孔中心距原有“OCCT 解析圆边”“OCCT 解析圆边与网格拟合”“显示网格”表述；其他测量按点来源区分“OCCT 解析圆心”“OCCT 解析圆心与显示网格”“指定坐标”及混合来源。
  - 解析圆心采样点使用 `解析圆心` 类型，报告 P 行自动带 `[解析圆心]`。
- `vtkext/private/module/vtkF3DRendererMeasurement.cxx`
  - 将圆环筛选重构成 `SelectRing()` 复用，并拆分解析圆环元数据加载与网格特征边提取。
  - 开启吸附后在两点距离、三点夹角、三点定圆和点到面第一个取点中，仅从 `F3DOCCTCircles` 解析元数据查找靠近可见完整圆边的圆环，命中则取真实解析圆心并跳过顶点吸附；无匹配时继续原有顶点/表面行为。
  - 吸附路径仅读取解析元数据，不构建网格拟合特征边或三角面网格；保留对非均匀缩放椭圆的过滤与 actor 位姿变换。
- `vtkext/private/module/vtkF3DImguiActor.cxx`
  - 测量面板增加“吸附解析圆心”复选框，在不适用的四种模式下与顶点吸附一同禁用，并更新交互签名。
- `library/src/interactor_impl.cxx`
  - 新增 `measure_snap_center on|off` 命令。
- `scripts/test_measurement.py`、`scripts/TestMeasurementTools.cxx`
  - 增加直接 STEP、转换 glTF、中文路径、两个 24 mm 间距实例、夹角、三点定圆、点到面、关闭后不吸附、混合普通点与解析圆心、无解析元数据回退、撤销、点到面第二点及不适用模式边界用例；核心用例检查默认关闭与几何来源分类。
- `docs/MEASUREMENT.md`
  - 补充操作说明、命令、几何来源含义和边界，保留原有分段圆说明。

## 返修（revision 1）

- `payload/usr/share/f3d-clip/sw_convert.py`
  - `GltfBuilder.write()` 使用 `urllib.parse.quote(bin_path.name)` 生成 glTF buffer URI，修复中文目录下 `.bin` 文件引用失败的问题；不放宽测试。
- `vtkext/private/module/vtkF3DRendererMeasurement.cxx`
  - `SelectRing()` 新增 `snapOnly` 参数区分解析圆心吸附与原有圆边/双孔工具。吸附时在循环内跳过非解析圆（兼容缓存中已存在的网格拟合圆）。
  - 吸附时以命中位置的 14 像素对应世界长度限制实际 hit 到 rim 的三维距离（通过同深度 `DisplayToWorld` 计算），避免投影重合时吸附到被遮挡的远处圆心。原有圆边与双孔行为不变。
- `scripts/test_measurement.py`
  - 新增 `cad-gltf-snap-occluded`：在同一 primitive 的解析圆前方 36 mm 加入不透明遮挡矩形，点选遮挡面时不得吸附到后方解析圆心。

## 验证

按任务要求未在本地构建或运行测试，待 Codex 独立构建和验收。

## 已知限制

- 解析圆心吸附只使用转换产物中已有的完整解析圆元数据，不进行纯网格圆拟合，也不能恢复非均匀缩放后成为椭圆的边。
- 圆心坐标为解析几何，但混合测量中的其他点仍来自显示网格，不能视为精确曲面测量。
- 圆边命中仍沿用原有屏幕投影 14 像素范围与可见性判断。
