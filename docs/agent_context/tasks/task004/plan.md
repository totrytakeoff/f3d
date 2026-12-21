---
task_id: task004
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 在拾取前排除射线不可能碰到的实例
## Goal
真实 EGA 1228 实例首次背景点击 132–259 ms。vtkF3DRenderer::PickModelActor 在每次点击时预先为所有候选大网格建 locator，并重复线性查找。减少无关实例的成本，保留完整几何和拾取语义。
## Required Behavior
- 仅修改 vtkext/private/module/vtkF3DRenderer.cxx 中相关拾取路径。以保守的射线与世界包围盒初筛减少 picker 和 locator 构建，保持候选顺序和身份。须容纳精确和薄边第二遍 tolerance=0.001（按 VTK 视口对角线与焦平面确定，透视远端也要足够宽），支持正交、透视、缩放、旋转实例、相机裁切、视口、颜色克隆。对边界异常、非有限值或不确定场景宁可保留。避免修改渲染器矩阵或相机状态。可减少重复查找，但不能绕过 visibility、opacity、pickable、HasViewProp、clip、原 actor 映射和 hit normal。禁止全量预热。
- 优先简明可维护方案。不要为了改善指标改变测量算法、画质、场景导入或缓存。测试比较需覆盖相同命中和位置。
## Verification
Codex 将重建，比较改前后批量拾取、测量与真实装配交互。目标为典型首次拾取 <50 ms，任何真实命中回退需改进。
## Out Of Scope
禁止修改 AGENTS.md 和其他任务，不读私有样件，不构建测试，不提交推送。
## Documentation Requirements
记录在 docs/agent_context/tasks/task004/summary.md，含保守条件、风险和需复测项。

## 复审返工
初稿将 viewport 错当作 x0,x1,y0,y1，默认 0,0,1,1 导致剔除永远关闭。手写相机投影也有偏差风险。简化为 VTK 自带的屏幕反投影和射线与膨胀 AABB 求交，复用当前视口与相机。保留异常回退。

## 首次命中优化
5 次独立进程中心点透视中位数 52.52 ms，正交 34.81 ms。主因是首次命中前按更宽的第二遍容差预建了无关定位器。考虑分两遍选择候选，第一遍 exactTolerance 只收紧初筛裕量，未命中保持第二遍完整宽容差与原候选顺序，保留异常回退。继续比较完整命中和世界坐标。
