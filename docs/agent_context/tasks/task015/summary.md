---
task_id: task015
type: summary
status: implemented
from: coder
to: reviewer
revision: 2
---
# 在查看器读取物料清单并导出 CSV

## 改动

- `vtkext/private/module/F3DBillOfMaterials.h` / `.cxx`（已注册到 `vtkext/private/module/CMakeLists.txt` 的 `classes`）
  - 只读加载与模型 glTF 同目录同 stem 的 `.bom.json`（schema 1），使用现有 `VTK::nlohmannjson`。
  - 公开 API：
    - `PathFromUtf8` / `PathToUtf8` / `SiblingBomPath`：UTF-8 路径转换与同目录 BOM 路径推导，兼容 Windows。
    - `LoadFile` / `LoadForModel`：读入并校验为 `Document`（`Rows`、`Flat` 与 schema 字段对应），失败返回可读中文错误，不修改任何文件。
    - `MakeTable(document, flat)`：返回 UI 可复用的 `Table`（中文列名与单元格文本，不含 CSV 转义或公式防护），供 task016 面板使用。
    - `SerializeCsv(document, flat)`：UTF-8 BOM、CRLF、RFC4180 双引号转义；文本列对前导空白后的 `= + - @` 及前导制表符/换行加前导单引号，内存中的原始数据不变；缺失材料/密度输出空单元格。
    - `WriteCsv(document, flat, csvPath, error)`：只接受 `.csv`（大小写不敏感），使用独占创建（POSIX `fopen("wbx")`，Windows `_wfopen(..., L"wbx")`），拒绝覆盖已有文件/目录；写入或关闭失败时只删除本次新建的文件并返回错误；检查 `fs::remove` 结果，删除失败时在错误中如实附带原因。
  - 校验：根对象与 `schema == 1`、字段缺失/类型/状态枚举、整数范围、`quantity >= 1`、`0 <= missing_geometry <= quantity`、树行 `quantity == 1` 与装配行 `missing_geometry == 0`、flat 仅 `kind == "part"`、`density` 为 null 或正有限数、树 `depth` 范围为 0..128 且首行 0、不得跳级、`rows`/`flat` 各不超过 100000 条、文件不超过 16 MiB、JSON 嵌套深度不超过 16、单字段不超过 1 MiB。文件中的路径/名称只作文本校验与输出，绝不作为文件系统路径使用。
- `vtkext/private/module/vtkF3DRendererBOM.cxx`、`vtkF3DRenderer.h/.cxx`
  - `vtkF3DRenderer::GetBillOfMaterials(error)` 返回缓存 `Document` 的只读指针（直到缓存被 Reset 前有效，失败返回 `nullptr` 与错误文本），不复制文档；`ExportBillOfMaterialsCsv(flat, csvPath, error)` 按需加载并缓存；在 `ResetInteractionCaches()`（切模型、清空、重载）与 `SetImporter()` 中清除缓存。
  - 仅当场景恰有一个 importer 且为带文件名的 glTF importer 时读取对应 BOM；没有 glTF、多个 importer 或非 glTF 模型返回明确错误，不拼接多个文档。
- `library/src/interactor_impl.cxx`
  - 新增命令 `bom_export tree|flat <file.csv>`。参数数目或模式错误直接抛出带用法的 `std::invalid_argument`（不使用会被 `triggerCommand` 吞掉的 `check_args`）；视图非法、文件已存在、BOM 缺失/损坏/无效时抛出 `command_runtime_exception`，错误文本统一带 `bom_export:` 前缀；不触发渲染或改动 CAD。
- `application/F3DStarter.cxx`
  - 命令脚本循环捕获 `f3d::interactor::command_runtime_exception`，记录可读的 `ex.what()` 并返回 `EXIT_FAILURE`，避免预期导出错误穿透应用层或仍以 0 退出；原有 `triggerCommand` 返回 false 时仍按原行为记录错误并停止脚本。
- `scripts/test_bom_export.py`
  - 通过真实 `bin/f3d-clip`、`--command-script`、临时目录（含“中文 目录”与空格文件名）和 `testing/measurements/fixture.gltf` 副本验证 tree/flat 两个视图、中文表头与数值、逗号/引号/换行/制表符、Excel 公式防护、未知密度（空单元格）、flat 无 `depth` 列且已合并项 `name`/`path` 为空、`missing_geometry` 输出、原始模型/BOM 不被改动、缺失/损坏/多类无效数据回退（查看器仍可正常打开）、路径安全（非 CSV、目录、已有 CSV、已有模型不可覆盖、BOM 内相对路径不被使用）、非法视图与参数（均断言命令失败并以非零退出）。tree CSV 行尾断言为 9 个 CRLF 与 11 个 LF（9 条记录结束加特殊名称/路径中内嵌的 2 个 LF）。

## 运行方法

```sh
python3 scripts/test_bom_export.py --viewer bin/f3d-clip
```

查看器内命令：

```text
bom_export tree "绝对路径 清单.csv"
bom_export flat "绝对路径 汇总.csv"
```

也可以在 `--command-script` 文件中使用以上命令；命令脚本会拒绝静默覆盖并返回非零退出码。

## CSV 列

- tree：`层级, 类型, 名称, 文件, 配置, 数量, 缺失几何, 材料, 密度 (kg/m³), 状态, 路径`
- flat：`类型, 名称, 文件, 配置, 数量, 缺失几何, 材料, 密度 (kg/m³), 状态, 路径`（无 `层级`）

`类型` 输出 schema 原始值 `assembly`/`part`；`材料`/`密度` 为 null 时为空单元格；公式防护仅在 CSV 序列化时添加前导 `'`，`Document`/`Table` 原始数据不变。

## 验证

按任务要求未在本地构建或运行测试，待 Codex 独立构建验收。

## 已知限制

- 仅读取当前唯一 glTF 模型的同目录同 stem `.bom.json`；多模型场景直接拒绝，不合并多份清单。
- 缓存仅在模型切换、清空、重载或替换 importer 时清除；同一模型打开期间外部替换 `.bom.json` 不会自动刷新。
- 不做质量计算、不编辑 CAD、不写回任何几何或装配数据；CSV 导出是单向只读序列化。
- 未实现 ImGui 面板与原生保存对话框（task016）。
