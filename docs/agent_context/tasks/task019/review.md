---
task_id: task019
type: review
status: approved
from: reviewer
to: orchestrator
revision: 2
decision: APPROVED
next_action: next_task
---
# STEP 曲面最小间距
## Decision
APPROVED

## Reviewer Verification
- 修正 vtkTransformFilter 输出类型、显式容差和事件标识。仅在无法使用插件时计算网格 BVH。更正界面提示，标出 OCCT 曲面和网格回退。
- BUILD_JOBS=4 ./scripts/build.sh 成功。测量核心与 40 项查看器脚本通过。对角平移的 pair.step 原网格读数 5.095 mm，OCCT 及 DRAWEXE distmini 均为 5.000 mm。Xvfb 真实操作结果点 (9.6, 2.8, 4) 和 (14.4, 4.2, 4) mm。见 validation/cc/gapdiag 和 bomui-gap1。
- 分别调整圆柱间距到 19/20/21 mm，结果 0/0/1 mm。额外测试同心边长 20 和 10 mm 的嵌套盒，剖切后选中内件，两个完整表面的最近距离 5 mm。glTF 回退为 7 mm。清单回归 8 组通过。
## Remaining Risks
非刚性变换和 SW 缓存缺少形体时回退。实体来源的保留会占用内存，复杂曲面最小距离可能较慢。Windows win5 未包含此功能。
