---
task_id: task014
type: review
status: approved
from: reviewer
to: orchestrator
revision: 2
decision: APPROVED
next_action: next_task
---
# 装配物料清单数据
## Decision
APPROVED

## Reviewer Verification
- 初版漏传子装配文件名和配置。保留解析时已有字段，增加独立的缺少几何数量、未确认身份的实例路径，使用同目录独占临时文件。修正空引用但有显示网格的测试预期。
- 真实 EGA 与改动前独立遍历的原始实例树逐行核对，1278 行含 50 个子装配和 1228 个零件实例。子装配 50 个文件名及配置均存在。248 个零件引用文件名按配置区分为 272 组，逐项数量一致。826 个实例有密度，330 个材料未知，72 个外部引用缺失但有显示几何。详见 validation/cc/egabom2 和 checkbom.py。
- 原 glTF、bin、外观 JSON、材料 TSV 逐字节一致。8 项清单、12 项转换、16 项外观、缓存键、并发和引用更新测试通过。

## Remaining Risks
仅统计当前解析出的可见组件，不能覆盖解析前已略过的隐藏、压缩或无法读取的子树。物料数据只作查看参考，尚未完成查看器面板。
