---
task_id: task016
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在应用内查看、搜索和导出物料清单
## Goal
在中文查看器中通过「清单」按钮打开当前 SW 物料清单，切换层级与汇总、搜索、导出 CSV。复用 task015 的数据、校验和 CSV 写入，不能另做一套解析器或按树节点推断。
## Required Behavior
- 在 vtkext/private/module 的 ImGui 工具栏属性旁加入“清单”，窗口可移动、缩放、关闭，默认不遮挡画面，窄视口注意工具栏与表格裁切。提供命令 bom_panel on|off（可选 toggle）便于测试。仅打开时按需读取，场景切换/重载和失败恢复不能显示旧数据。不得改选中或显隐。无清单时给出可读提示。
- 清单面板中文显示源装配文件、层级/汇总视图切换、实例数、分组数、缺几何数量、引用或材料缺失提示，说明只覆盖已解析的可见组件。提供中文名称/文件/配置/材料搜索和清空，显示过滤计数。滚动表格固定表头，支持列宽调整，区分层级与数量，名称/文件/配置/数量/材料/密度/状态，未知值留空或短横线，缺失与歧义需中文。过长字段显示提示或可横滚，注意 ImGui 不安全格式串、## 与重复 ID。大装配使用 ImGuiListClipper，避免每帧拷贝整个表。允许复用已有 RenderPartProperties 一类路径或添加同等渲染回调。不能使其他面板依赖 BOM。
- 面板“导出完整 CSV”按钮明确导出当前视图全部行，无搜索过滤。复用 task015 bom_export tree|flat，接通应用层 F3DStarter.cxx 的 tinyfd_saveFileDialog，遵循已有 TriggerEvent/命令回调，提供 CTEST_SAVE_BOM_DIALOG_FILE 路径用于测试；处理 UTF-8 中文、空格、反斜杠、双引号，避免将文件名当作命令；取消无副作用，无扩展名补 .csv，已有文件不覆盖。若无原生对话框构建可提示命令。成功、失败在界面可见，错误不能丢失或泄漏旧文档状态。避免修改公共库 ABI。
- 新的自动化脚本或扩展 scripts/test_bom_export.py，至少用应用命令覆盖面板显示和导出对话框替身、无数据，Codex 负责点击、搜索和截图验收。
## Verification
Codex 本地构建，Xvfb 私有桌面执行完整真实模型打开、点击、搜索、切换、导出、检查文件与切换文档。继续验证其他 UI。
## Out Of Scope
不编辑 CAD，不写回属性，不增加其他依赖或大范围重构，不改 AGENTS.md、不读私有样件、不测试不提交不推送。
## Documentation Requirements
docs/agent_context/tasks/task016/summary.md 记录界面、命令和限制。
