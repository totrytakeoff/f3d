---
task_id: task011
type: summary
status: implemented_pending_qa
from: coder
to: qa
revision: 0
requires_review: true
---
# 识别由同一闭合线框内圆弧构成的整圆

## 改动范围

- `plugins/occt/f3d_step_tess.cxx`
- `scripts/test_sw_conversion.py`
- 本记录。未修改项目状态、AGENTS.md、其他任务文件、CMakeLists 或用户文件；按要求未执行构建、测试和提交。

## f3d-step-tess 分段圆识别

在 `CollectCircles` 原有单边完整圆采集之后，对同一 `TopoDS_Shape` 上 `TopExp::MapShapes(shape, TopAbs_WIRE)` 得到的唯一线框尝试识别分段整圆，通过后复用 `AppendCircleRow` 输出第一段圆弧的 `gp_Circ` 9 元组，保持原二进制格式、显示网格和单边完整圆路径不变。判定全部基于 OCCT 原始拓扑与曲线几何，不读取显示网格，也不按相近端点猜测。必须同时满足：

1. `BRep_Tool::IsClosed(wire)` 为真，边数不少于 2；`BRepTools_WireExplorer` 遍历得到的边数严格等于 `TopExp_Explorer` 统计的线框边数；线框内无重复边（`TopTools_IndexedMapOfShape`），且所有边都不在已成功使用边集中。
2. 按有向拓扑逐边检查：边方向必须为 `FORWARD`/`REVERSED` 且非退化；用 `TopExp::FirstVertex/LastVertex(edge, Standard_True)` 得到有向首尾顶点，必须分别与当前边遍历起点及下一边遍历起点 `IsSame`，起止顶点互不相同，从而验证有向首尾严格连接并在最后一条回接到第一条，同时拒绝断线、重走和方向不一致。
3. 每条边为 `GeomAbs_Circle`，首尾参数有限，参数跨度（`last - first`）严格位于 `(1e-6, 2π - 1e-6)`。
4. 圆心坐标、半径、圆轴坐标有限且半径大于 0；所有圆弧圆心距离与半径差不超过 `tol = 1e-7 * max(1, 半径)`（`gp_Pnt::Distance` 与差值比较），按 `edge.Orientation()` 翻转（`REVERSED` 时取反）后的法向与第一段用 `gp_Dir::IsEqual(..., 1e-7)` 判定一致，因此拒绝不同心、不同半径、不共面或绕行方向相反的弧。
5. 按有向起止参数调用 `curve.Value`，所得点与对应拓扑顶点的 `BRep_Tool::Pnt` 距离不超过 `tol`，确保实际曲线与拓扑点匹配；比较写成对 `NaN` 也会拒绝的形式。
6. 各段参数增量之和严格等于 `2π`（容差 `1e-6` 弧度），累计超过 `2π + 容差` 即拒绝；结合有向连接与同向法向，拒绝缺口、重叠、重复半圆和超过一圈。任一步数值异常即放弃该线框；每条线框在 `try/catch (const Standard_Failure&)` 内，异常只影响可选圆元数据，不影响显示网格。
7. 去重：相邻面共享同一 `TopoDS_Wire` 时由 `MapShapes` 只处理一次；不同线框引用完全相同一组弧（共享边形状）时，成功线框的边会加入 `usedEdges`，后续线框因边已使用而被跳过，同一组弧只输出一次。未新增 OCCT 链接依赖（仅使用已链接的 `TKTopAlgo`/`TKBRep` 头）。

## 测试脚本

`scripts/test_sw_conversion.py` 新增仅依赖 Python 标准库的 `write_planar_step`，临时生成最小 AP214 STEP（平面矩形面保证存在可三角化体，附带被测圆弧面），并新增：

- `test_tess_segmented_circle`：调用真实的 `f3d-step-tess`，验证同一闭合线框内两段半圆识别为一个半径 `1.5` 的圆，同文件内一个原生单边完整圆半径 `0.75` 只输出一次，共 2 行，半径向量等长且正交；期望坐标按 `read_tess_bin` 的 `(x, z, -y)` 变换写为 `(2.5, 0.0, -3.0)` 与 `(-2.0, 0.0, 0.0)`，并通过排序比较避免依赖 OCCT 输出顺序。
- `test_tess_arc_rejections`：分别构造开放 270° 弧、不同圆心两圆弧、方向相反的重复半圆、同一 `EDGE_CURVE` 正反引用两次、圆弧加直线弦的闭合线框，均要求仍输出矩形显示体且圆行数为 0。
- 原有 `test_pair_step_circles` 保持不变，继续验证 `pair.step` 仍恰好输出原有 4 个单边圆（不被分段逻辑重复或误判）。
- 未找到 `f3d-step-tess` 时两个新用例自动跳过。

## 限制与未覆盖

- 仅识别由 2 段及以上真圆弧（`GeomAbs_Circle`）在同一闭合线框内无缝衔接组成的整圆；不识别椭圆、B 样条近似圆弧、跨多个线框的弧，也不做显示网格拟合。
- 长度容限为 `1e-7 * max(1, 半径)`，角度/扫掠容限为 `1e-6` 弧度；容限内视为同圆，超出即拒绝。
- 相邻面去重依赖 OCCT 中不同线框对同一组边的形状共享（`TopoDS_Shape::IsSame` 语义）；若导入器为相邻面生成几何等价但形状不同的独立边对象，则不能仅凭边集去重。
- 合成 STEP 夹具为平面 z=0 上的圆弧，未覆盖相邻面共享线框/边集去重的 STEP 拓扑、空间任意朝向、轴反向圆弧的正向组合及非 XY 平面；真实 OLE 样件 8 个圆的验收、36 mm 中心距、2.500 mm 直径及原几何不变性由 Codex 构建后独立验证。
- C++ 与测试脚本本轮返修未在本机编译或执行，需由 Codex 验证跨平台构建（Linux/Windows）及真实样件。
