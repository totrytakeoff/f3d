---
task_id: task014
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 从 SW 装配实例生成分层和汇总物料清单
## Goal
为后续查看器物料清单与导出提供可信的 SolidWorks 装配层级和数量，区别零件实例、多个实体、共享网格和缺失引用。第一阶段只生成结构化缓存与测试。范围是当前 OpenSW 解析出的可见组件，不能声称覆盖全部隐藏、压缩、采购属性或 CAD 编辑状态。
## Required Behavior
- 在 payload/usr/share/f3d-clip/sw_convert.py 处理 SLDASM 时，额外生成与 sw.gltf 同位置的 sw.bom.json（target.with_suffix(".bom.json")），UTF-8。不要改变已有 glTF、外观、材料、位姿、装配进度与几何输出。可用独立模块 sw_bom.py，若拆模块则保证缓存失效纳入模块内容，优先让小实现留在 sw_convert.py。缺失/禁用外观时仍有结构与配置。不得再次扫描文件树或提取材料，不调用会给 catalog.issues 重复写入的接口，不写绝对路径。失败清理临时文件，BOM 失败不阻止正常打开。
- 对 read_occurrences 的树作稳定的先序遍历，保留未成功提取显示几何的已解析节点。可采用 schema=1、source（仅原始文件名）、rows（不包括根，按层级顺序）与 flat（按零件和配置汇总）。节点至少有 depth 从 0 起、name、path、filename、configuration、kind、quantity、material、density（kg/m³ 数值或 null）、status。树状每次出现数量 1，分层不重复累计子装配，扁平只汇总叶零件，单个零件不因多个 primitive 重复计数。明确区分未加载几何、引用缺失、同名歧义、可见但材料未知；空引用/歧义或缓存恢复无可靠身份时按实例隔离，不能仅按显示名、mesh id 或去掉 -123 合并。单个匹配文件和配置可不区分大小写，引用缺失但文件名与配置已知时可按引用名和配置合并且标明引用缺失。不要将缺失材料默认为 0，数字必须有效正有限。保留中文原文。
- scripts/test_sw_bom.py 纯合成测试嵌套装配、重复件、配置、未解析、重复文件名、无几何、多体、无外观、非法密度与中文路径，不依赖用户数据。验证统计一致。记录面向下一任务的明确 JSON schema。
## Verification
Codex 对照 EGA 解析源和原有输出逐项验收、缓存测试。避免破坏已通过的功能和速度。
## Out Of Scope
不改 UI、AGENTS.md、用户 CAD、装配选择或导出逻辑，不读取真实样件，不构建测试提交。
## Documentation Requirements
docs/agent_context/tasks/task014/summary.md 记录 schema、状态语义及限制。
