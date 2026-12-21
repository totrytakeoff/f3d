---
task_id: task015
type: review
status: approved
from: reviewer
to: orchestrator
revision: 2
decision: APPROVED
next_action: next_task
---
# 清单读取与命令导出
## Decision
APPROVED

## Reviewer Verification
- 修正带两个字段内换行的 CSV 断言、脚本异常处理、文档缓存拷贝。发现本机出错返回 0，GDB 在退出时定位至 TKDraw 的 Tcl_Exit(0)，记录在 validation/cc/bomexport-3/gdb.log。链接排除 OCCT Draw 测试组件后 ldd 已无 TKDraw/libtcl，错误参数返回 1。
- bom4.log 构建成功。scripts/test_bom_export.py 五组测试通过，含公式防护、中文、引号、逗号、换行、已有文件、损坏清单与类型检查。真实装配 bomexport-4 分层 1278 行、汇总 272 行，csvverify.py 对照全部内容与 1228 个零件总数。
- 应用内从总装切换到无清单 STEP 后无法导出旧数据，脚本报错且返回 1，bom-switch 仅有切换前 CSV。SW 打开回归和 39 项应用测量用例通过。

## Remaining Risks
单 glTF 来源，超出 16 MiB 的清单不加载。命令导出完整清单，尚无面板。Windows 路径与独占创建需在后续包中验证。
