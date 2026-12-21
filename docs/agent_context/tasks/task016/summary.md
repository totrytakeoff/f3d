---
task_id: task016
type: summary
status: implemented
from: coder
to: reviewer
revision: 0
---
# 在应用内查看、搜索和导出物料清单

## 改动

- `vtkext/private/module/vtkF3DRenderer.h`、`vtkF3DRendererBOM.cxx`
  - 新增物料清单面板可见状态、文档版本号和导出状态接口：
    - `GetBOMPanelVisible` / `SetBOMPanelVisible`
    - `GetBillOfMaterialsRevision`：`ResetBillOfMaterials()` 时递增；模型切换、清空、重载、替换 importer 时同时清空文档、错误和导出状态。
    - `SetBOMExportStatus` / `GetBOMExportStatus`：供面板显示成功或失败结果。
  - `GetBillOfMaterials` 仍返回借用指针，只在当前帧渲染期间使用；面板每帧通过版本号判断文档是否变化，不缓存跨场景指针。
- `vtkext/private/module/vtkF3DUIActor.h/.cxx`、`vtkF3DImguiActor.h/.cxx`、`vtkF3DImguiActorBOM.cxx`（新增，已加入 `vtkext/private/module/CMakeLists.txt`）
  - 工具栏“属性”旁新增“清单”按钮；工具栏按视口宽度分行，窄视口下避免按钮被裁切。
  - 面板可移动、缩放、关闭，首次打开位于右上角并限制在视口内；默认不打开，仅在打开时调用 `GetBillOfMaterials` 按需读取。
  - 显示源装配文件、层级/汇总切换、实例数（叶零件出现次数）、分组数（当前视图行数）、缺几何数量；显示引用缺失、引用歧义、几何缺失、材料缺失、身份未验证提示；说明仅覆盖已解析的可见组件。
  - 搜索支持中文名称、文件、配置、材料（ASCII 不区分大小写），提供清空按钮和“显示 X / Y 行”过滤计数。
  - 表格使用 `ImGuiListClipper`，固定表头、可调整列宽、支持横向滚动；只按源行索引渲染可见行，仅当文档版本、视图或搜索文本变化时重建索引列表。
  - 列：层级（仅层级视图）、名称、文件、配置、数量、缺几何、材料、密度、状态；未知值显示短横线，状态中文显示；过长或含换行的字段悬停显示原文提示。
  - 所有用户文本使用 `TextUnformatted` 或常量格式串 `%s`，避免把名称中的 `##` 或 `%` 当作格式化/ID 指令；表格行使用源行索引作为唯一 ID。
  - “导出完整 CSV”按钮触发 `TriggerEvent` 命令 `bom_export_dialog tree|flat`，导出当前视图全部行，不受搜索过滤影响；面板显示导出成功/失败文本。
- `library/src/interactor_impl.cxx`
  - 新增命令 `bom_panel on|off|toggle`（无参数等同 `toggle`），非法参数抛出用法错误；切换后面板按需读取。
  - `bom_export tree|flat <file.csv>` 成功和失败都会写入渲染器导出状态，失败仍按原有异常路径返回非零退出码；复用 task015 的校验、CSV 序列化和不覆盖写入。
- `application/F3DStarter.cxx`
  - 新增命令 `bom_export_dialog tree|flat`，优先读取 `CTEST_SAVE_BOM_DIALOG_FILE` 作为对话框替身；未设置时在启用 tinyfiledialogs 的构建中调用 `tinyfd_saveFileDialog`，未启用时记录错误并通过界面通知提示改用 `bom_export tree|flat <文件.csv>`。
  - 对话框路径按 UTF-8 处理，兼容中文、空格、反斜杠和双引号；无扩展名自动补 `.csv`。路径通过固定命令前缀 `bom_export <mode>` 加转义后的单个参数传给现有命令，文件名不会成为命令。取消（空路径或对话框返回空）无副作用；已有文件由 `WriteCsv` 独占创建拒绝覆盖。
  - 失败时记录日志、触发界面通知并重新抛出 `command_runtime_exception`，命令行脚本仍以非零退出；成功/失败同时显示在清单面板状态行。
  - 未修改公共库头文件或 ABI。
- `scripts/test_bom_export.py`
  - 新增应用命令检查：`bom_panel on|toggle|off` 显示渲染；`bom_export_dialog` 通过 `CTEST_SAVE_BOM_DIALOG_FILE` 测试带中文、空格、反斜杠和双引号的路径、自动补 `.csv`、与直接导出一致、取消无副作用、已有文件不覆盖；缺失物料清单时面板可打开且对话框导出失败不生成文件。

## 命令

```text
bom_panel on
bom_panel off
bom_panel toggle
bom_export_dialog tree
bom_export_dialog flat
bom_export tree|flat <file.csv>     # 已有底层命令，无对话框
```

测试替身环境变量：

```text
CTEST_SAVE_BOM_DIALOG_FILE=<目标路径（可无 .csv 扩展名）>
```

空值表示取消。

## 验证

按任务要求未在本地构建或运行测试，待 Codex 独立构建，在 Xvfb 私有桌面下验证点击、搜索、切换、导出与切换文档截图。

## 已知限制

- 面板只显示当前唯一 glTF 模型同目录同名的 `.bom.json`；多模型、非 glTF 或无清单时显示可读错误。
- 文档缓存仍按 task015 规则在模型切换、清空、重载或替换 importer 时失效；同一模型打开期间外部修改 `.bom.json` 不会自动刷新。
- 未验证真实 Windows 原生保存对话框外观；路径转义、UTF-8 转换和 `.csv` 补全为跨平台代码。
- 不编辑 CAD、不改变选择或显隐状态，也不写回任何属性。

## UI 返修

- 实例数固定按 `document.Rows` 叶零件数量统计，分组数固定为 `document.Flat.size()`，缺几何与引用/材料等状态计数同样按叶行统计，不随层级/汇总切换变化；统计与提示补充单位“件”；删除重复的版本重置逻辑。
- 汇总视图合并为“零件 / 文件”一列，优先显示文件名，文件名为空时回退到名称，悬停显示完整路径；修正表格列数与表头列定义不一致。
- 层级视图按深度缩进，装配行以“装配”前缀和强调色区分；名称/文件悬停显示完整路径。
- 默认面板尺寸调整为 `min(920, 可用宽度) × min(560, 可用高度)`，表头材料列显示完整密度单位 `kg/m³`；`solidworks materials|` 前缀仅在展示时去除，悬停提示保留完整原文。
- 无清单错误页改为引导打开含可见组件的 SolidWorks 装配体（SLDASM），无数据时隐藏导出按钮。
- 工具栏分行逻辑改用公共 helper，去掉重复的 `wideToolbar || midToolbar` 条件和窄屏下多余的独立分隔行。
