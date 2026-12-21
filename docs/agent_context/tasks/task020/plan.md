---
task_id: task020
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 两件 STEP 实体的干涉体积检查
## Goal
为可用的直接 STEP 实体提供两件干涉体积检查。与两表面最短距离分开。面接触、相互包含和正体积相交不可混淆。
## Required Behavior
- 复用 task019 的实例曲面数据及装配与 actor 矩阵。单一有效闭合 solid 对单一有效闭合 solid，要求数据来源可靠、位姿和单位明确。OCCT 非破坏模式复制或保护源实体，BRepAlgoAPI_Common 后检查执行状态和结果，按实体累计正体积，缺陷/无效/异常返回可读“无法判断”。严禁改原显示网格、源 CAD、部件位置或数据，拒绝爆炸、动画、非刚性或奇异变换，绝不静默漏掉多 actor。
- 对直接 STEP 经 OCCT 的两件计算相交体积，基于内核容差说明判断范围。完全包含返回内件体积；相切或分离只可称“未检出正体积干涉”，不能宣称严格无接触。显示网格、SW glTF 等无实体时明确不可用，提示可用网格表面最小距离，不能以零间距或 AABB 当成真实干涉。
- 工具栏「属性」面板选中恰好两件后有检查按钮，显示结果、单位 mm³ 或不能检查原因。仅按需运行，不在每帧执行。选择、加载、爆炸、矩阵变化时清除旧结果，防止误读。脚本 interference_check 输出结构化 JSON 或报错非零。给 select_pick 增加可选 toggle 参数复用 Ctrl+点击，默认语义保持。对用户输入严格解析。
- 为内核运算设置合理几何复杂度限制或中断预算，避免未知复杂模型导致长时间卡顿。对 OCCT 缺失和未开插件的构建保持兼容，不加库公共 ABI。
- 新增可复现的脚本跨真实查看器测试，覆盖已知相交体积、刚好接触、分离、包含、选择不足及无原实体等情形。可复用 pair.step 和脚本替换实例位姿。明确精度和适用范围。
## Verification
Codex 独立构建，脚本与 Xvfb 点击选择和切换，额外使用两个实体盒及嵌套盒验证。
## Out Of Scope
不修改用户文件或 AGENTS.md。不做整机自动全配对、编辑、汇总或 SW 解析实体恢复。禁止自行测试构建提交。
## Documentation Requirements
更新 docs/MASS_PROPERTIES.md 说明选择操作、命令和适用范围，写 docs/agent_context/tasks/task020/summary.md。
