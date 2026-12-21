---
task_id: task015
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在查看器读取物料清单并导出 CSV
## Goal
让查看器按需读取 task014 清单，先完成可复用的 C++ 数据层与命令行 CSV 导出。后续 task016 用同一份数据和导出逻辑做 ImGui 面板。确保表格可用 Excel 打开，复杂中文路径可用，绝不把显示数据当 CAD 写回。
## Required Behavior
- 参考 vtkF3DRenderer::EnsurePartMaterialsLoaded，新增独立小模块（vtkext/private/module 下，注册到 CMakeLists），通过 vtkF3DRenderer 提供清单访问和导出方法。只读当前 glTF 对应的同目录同 stem .bom.json，按需加载并在模型切换、清空、重载后清除缓存，不允许继续显示旧清单。多个 importer 时拒绝歧义或保留文档边界，不要随意拼接在一起。UTF8 路径含中文及空格，考虑 Windows。数据读取验证 schema、类型、数字有限与有效数量、数组长度、深度和文件大小上限，不信任任意字段路径。异常可读提示，缺失损坏不可影响查看器。使用现有 VTK nlohmannjson，避免另写 JSON 解析器。
- library/src/interactor_impl.cxx 新增命令 bom_export tree|flat <file.csv>。只接受 csv 路径，不允许静默覆盖已有文件，失败清理自身新建文件、报错且不误报成功。两种结构均输出完整清单。导出 UTF-8 BOM、CRLF、RFC4180 双引号转义及逗号/换行处理，中文表头，层级、类型、名称、文件、配置、数量、材料、密度 kg/m³、状态、路径等与 schema 一致，缺失密度留空。文本字段处理电子表格公式注入风险（含前导空格和制表符、换行、= + - @）。原始数据不要被转义改变。为 UI 复用提供表格数据和序列化/写文件 API；原始文档路径不从 JSON 推算，禁止改动已存在的 CAD 或其他文件。
- scripts/test_bom_export.py 通过真实查看器命令和临时夹具验证两个视图、中文、特殊字符、表头与数值、Excel 安全、未知密度、无效数据回退、路径安全、已有文件保留。可用 testing/measurements/fixture.gltf 和 .bin 副本配合自建清单。使用绝对路径脚本，命令含空格路径正确引用。核对脚本宿主语法。不得依赖用户样件。
## Verification
Codex 构建和验收，测试真实装配数量、状态、重载与样件、导出几何保持。
## Out Of Scope
不做面板、原生保存对话框（task016 处理）、编辑 CAD、计算质量或改既有装配树。禁止改 AGENTS.md、其他任务、私有模型、构建测试提交推送。
## Documentation Requirements
docs/agent_context/tasks/task015/summary.md 记录接口、运行方法与限制。
