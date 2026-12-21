---
task_id: task009
type: review
status: approved
from: reviewer
to: orchestrator
revision: 0
decision: APPROVED
next_action: next_task
---
# 保留单条完整 OCCT 圆边
## Decision
APPROVED

## Reviewer Verification
- Linux circles2.log 构建通过。validation/cc/circles-2 下 10 个转换、16 个外观、12 个原生网格测试通过。验证三进程同键冷启动只转换一次、热命中、引用更新、再次命中。
- 双孔 STEP 旧网格前缀逐字节相同，追加 600 字节，2 个实体各有 4 条圆。实测相机与两处像素命中正确。此时查看器仍按显示网格拟合。
- ole 与 sw-model 两件 SLDPRT 的二进制和 glTF 内容与旧版一致。EGA 1,228 个实例、272 个共享网格，egacircles 的 glTF、bin、外观 JSON 和材料 TSV 与 profile1 逐字节一致。

## Remaining Risks
两件真实样件由 OpenSW 导出的 STEP 分别有 104 和 24 条圆弧，没有单条闭合圆边。计划另做同一拓扑线框内分段完整圆的严格识别。
