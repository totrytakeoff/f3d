---
task_id: task020
type: review
status: blocked
from: reviewer
to: orchestrator
revision: 0
decision: BLOCKED
next_action: resume_implementation
---
# 两件实体干涉检查待实现

CC 在读取计划后返回 HTTP 402，重试结果相同。本任务尚无实现或代码评审。恢复后以 plan.md 为准。task019 已经能测曲面距离，零距离不能判断是否存在正体积干涉。

## 独立验收准备

在本机 `validation/cc/gapdiag/` 下用 OCCT DRAWEXE 创建了以下样件。未提交模型或本地私有文件。

- 对边长均为 10 mm、第一件起点为 (0, 0, 0)、第二件起点为 (x, 0, 0) 的两个盒子，x 取 5、10、12。用 `bcommon` 与 `vprops` 分别得到相交体积 500、0、0 mm³。已确认 800×800 视口、相机 (10, 5, 110)、焦点 (10, 5, 10)、上方向 +Y、透视 30°，点击 (278, 400) 和 (464, 400) 可命中两个不同对象。
- 以原点为中心的边长 20 mm 和 10 mm 的嵌套盒应有 1000 mm³ 相交体积，表面距离 5 mm。相机 (0, 0, 100)、焦点原点，其余参数相同，先点 (500, 400)，再执行 `clip_axis -z` 与 `clip_origin 0 0 0` 并点 (400, 400) 选到内件。剖切不应影响完整实体计算。
