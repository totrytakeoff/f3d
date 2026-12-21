---
task_id: task018
type: review
status: approved
from: reviewer
to: orchestrator
revision: 2
decision: APPROVED
next_action: next_task
---
# 按选中节点估算零件属性
## Decision
APPROVED

## Reviewer Verification
- 第一版因访问不完整的 MeasurementInternals 编译失败，已提取单位识别。第二轮修复显式 model 被覆盖、切换文档后仍显示旧多选状态。清理模型时重置选中、隔离和显隐撤销，脚本和鼠标共用树定位。
- BUILD_JOBS=4 ./scripts/build.sh 通过，python3 -B scripts/test_mass_properties.py 11 组通过。真实 SLDPRT 未打开测量工具直接得到 2663.70171 mm³，手填 7850 kg/m³ 得 0.0209100584 kg，解析圆心吸附后距离 36.000 mm。
- Xvfb 将同一实际几何置于相距 72 mm 的两个实例。左件质心 X 为 -35.0879919，右件为 36.9120081，切换后不沿用旧密度，修改密度立即清掉旧结果。多选拒绝，打开 STEP 后旧选中消失。validation/cc/bomui-m2 和 pick/mass18d 中核实，折叠祖先、滚动、视口命中、树高亮及展开五张图与改动前逐像素一致。
- 清单 8 组、转换 12 项、外观 16 项、应用内导入、测量核心和 39 项应用用例通过。异步导入回归在第二次返修前通过。
## Remaining Risks
结果仅代表选中显示网格。单次估算在 UI 线程执行，超限或不符合条件时拒绝。未测试原生 Windows 桌面。
