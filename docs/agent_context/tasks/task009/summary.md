---
task_id: task009
type: summary
status: implemented_pending_qa
from: coder
to: qa
revision: 0
requires_review: true
---
# B-Rep 转换保留完整圆边

## 改动范围

- `plugins/occt/f3d_step_tess.cxx`
- `payload/usr/share/f3d-clip/sw_convert.py`
- `scripts/test_sw_conversion.py`
- 本记录。未修改查看器、OpenSW vendor、构建脚本、项目状态或其他任务文件；按要求未执行构建、测试和提交。

## f3d-step-tess 二进制扩展

旧格式前缀完全不变：`uint32 numBodies`，随后每个体依次为 `uint32 nVerts, uint32 nIdx, float32 verts[nVerts*3], uint32 idx[nIdx]`。旧读取器可忽略尾部数据。

对每个实际输出的 `BodyMesh`，在同一 `TopoDS_Shape` 上按 `F3DOCCTCircles` 规则采集完整圆边：`MapShapes(shape, TopAbs_EDGE)`，跳过退化或非闭合边，取 `BRepAdaptor_Curve`，要求 `GeomAbs_Circle`、参数跨度与 `2π` 相差不超过 `1e-9`、半径有限且大于 0；写入圆心和 X/Y 轴上两个半径端点共 9 个 `double`（OCCT 形状坐标，mm）。额外排除非有限坐标并捕获 `Standard_Failure`。三角网格写出路径未改变。

仅当至少一个输出体存在有效圆时，才在全部体网格数据末尾追加：

- 8 字节魔数 `F3DOCCT\0`（小端无关的原始字节）
- `uint32 version = 1`
- `uint32 bodyCount`（等于前缀 `numBodies`，包含零圆体的逐体计数）
- `uint32 counts[bodyCount]`
- 按体顺序排列的 `sum(counts)` 条记录，每条 `9 × float64`：`cx cy cz ux uy uz vx vy vz`

## sw_convert.py

- `read_tess_bin` 增加旧格式边界/长度检查（截断体数据抛 `ValueError`）；解析尾部可选扩展前先完成全部网格读取。
- 扩展解析严格校验魔数、版本、体数、计数区长度、剩余字节是否为 `72` 的整数倍以及记录总数与计数之和一致，并拒绝非有限值。任何解析异常或校验失败都整体忽略扩展，只返回网格（不丢失、不改变三角网格）。
- 扩展记录从 Z-up mm 转 Y-up mm：`(x, y, z) -> (x, z, -y)`，保留双精度，以 `float` 列表存入 `read_tess_bin` 返回的每体第三项（`circles` 或 `None`）。无圆或旧格式为 `None`。
- `GltfBuilder.add_mesh` 兼容原三元组 `(verts, indices, material)` 和可选第四项 `circles`。仅当某 primitive 真正有非空有效圆时，写入 `primitive.extras.f3dOcctCirclesV1`（数组，每行恰好 9 个 double）；坐标保持共享网格局部坐标，不烘焙实例矩阵。显示网格路径不产生 `extras`，输出与旧版一致。
- 单零件与装配导出循环均按体传递 `circles`，不按文件名或拓扑猜测关联。

## 测试脚本

`scripts/test_sw_conversion.py` 新增：

- `test_tess_old_format_and_no_circles`：旧格式读取、空计数扩展、无 `extras` 且二进制网格不变。
- `test_tess_multi_body_circles`：多体分别携带不同数量的圆，校验 Z-up→Y-up 转换与 glTF extras 写入。
- `test_tess_corrupt_extension`：截断、尾随字节、错误魔数/版本/体数、异常计数、NaN 记录均不使网格失效且不写 `extras`。
- `test_pair_step_circles`：调用本机构建的真实 `f3d-step-tess` 处理 `testing/measurements/pair.step`，再经 `read_tess_bin` 与真实 `GltfBuilder` 导出 glTF。校验 2 个体位置分别在 x≈0 与 x≈24、孔半径 `5.123456`（直径约 10.247）、两孔中心距 24、圆柱轴线为 glTF Y 且半径向量位于 XZ 平面（无轴变换错误）、glTF accessor 边界与 `extras.f3dOcctCirclesV1` 行长度。未构建时该测试自动跳过，其余纯 Python 测试仍可运行。
- `--fixture PATH`：`.gltf` 结尾时把 `testing/measurements/pair.step` 经过真实 tess 和 `GltfBuilder` 导出到 PATH（同时写出相邻 `.bin`），供后续测量端验收；其他后缀保持原有的合成 SLDPRT 生成行为，兼容现有 CI。构建产物查找支持 `F3D_STEP_TESS` 环境变量及常见构建/安装路径。

## 风险与限制

- 仅保留 OCCT 拓扑中实际存在且满足完整圆规则的边，不拟合显示网格，也不能恢复被 STEP 导出丢失或无解析圆边的几何。
- 扩展为追加式格式；旧读取器会忽略附加数据，新读取器要求魔数之后的长度精确匹配，否则整体丢弃圆元数据（网格仍可用）。
- 二进制依赖本机小端布局，与现有网格格式一致；跨字节序文件未支持。
- 新增 C++ 与测试未在本机执行，需由 Codex 构建后验证真实 SW OLE、STEP、多体、显示与网格未改变。
