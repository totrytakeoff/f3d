---
task_id: task008
type: summary
status: implemented_pending_qa
from: coder
to: qa
revision: 1
requires_review: true
---
# 识别内置 SW 转换器输出的毫米单位

## 改动

- `vtkext/private/module/vtkF3DRendererMeasurement.cxx`
  - 移除上一版自制的 JSON 扫描器，改用 VTK 随附的 nlohmann JSON（`#include <vtk_nlohmannjson.h>` + `#include VTK_NLOHMANN_JSON(json.hpp)`）。
  - 新增实现约 78 行：仅读取文件前 64 KiB 前缀（`.gltf` JSON 文本，或 `.glb` 首个 JSON chunk），用 `nlohmann::json::parse` 的回调监听解析事件。回调仅在顶层 `asset` 键对应的完整对象解析结束时捕获字符串类型 `generator`，并立即抛出自定义异常退出解析，不读取长文件其余部分；顶层 `asset` 不完整、JSON 截断/异常、`generator` 为前缀扩展字符串或仅出现在节点名中时均按未知单位处理。BOM 由 nlohmann 解析器处理。
  - 使用 `vtksys::ifstream`（`#include <vtksys/FStream.hxx>`）以二进制方式打开文件，兼容中文等非 ASCII 路径。
  - 仍要求 `generator` 与 `f3d-clip sw_convert (native OpenSW)` 或旧版 `sw_to_gltf (f3d-clip)` 精确相等。
  - 非 glTF 输入（STEP/FCStd 等）以及显式 `measure_units` 的既有逻辑不变；几何与单位缩放算法未改动。
- `vtkext/private/module/vtk.module`
  - `PRIVATE_DEPENDS` 增加 `VTK::nlohmannjson`。
- `scripts/test_measurement.py`
  - 复用 `scripts/test_sw_conversion.py` 的 `make_fixture` 生成合成 SLDPRT，调用真实 `payload/usr/share/f3d-clip/sw_convert.py` 转换为 glTF（放在中文目录路径下），不依赖私有样件。
  - 抽出公共 `run_case` 供原有测量用例和新增单位用例共用，消除重复的启动与断言逻辑。
  - 已核对 `F3DMeasurementTools.cxx` 的 `UnitName` 与报告格式：毫米为 `mm`、未知为 `模型单位`（不是“毫米”），测试断言 `距离：5.000 mm` / `输入单位：mm` / `输入单位：模型单位` 与实现一致。
  - 新增 5 个用例：`units-sw-convert`、`units-user-override`、`units-legacy-generator`、`units-plain-gltf`、`units-misleading-gltf`。

## 限制

- 只读取文件前 64 KiB；`asset` 位于更靠后位置的超大文件会按未知单位处理（本项目转换器把 `asset` 写在 JSON 开头）。
- 按任务约定未执行构建、测试私有样件、提交或推送；由 QA 构建并验收直接显示网格和实体转换两条路径。
