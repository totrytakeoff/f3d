---
task_id: task001
type: review
status: approved
from: reviewer
to: orchestrator
revision: 3
decision: APPROVED
next_action: next_task
---
# 已运行窗口的 SW 转换
## Decision
APPROVED

## Reviewer Verification
本机 Linux，留档于 validation/cc。
- BUILD_JOBS=4 ./scripts/build.sh 成功，见 build6.log。两个 swview 经 cmp 确认一致。
- xvfb-run -a python3 -B scripts/test_sw_async.py 覆盖取消后再开、替换、失败、退出以及关闭管道后的取消与退出。结果见 async-final.log。
- xvfb-run -a python3 -B scripts/test_sw_open.py、scripts/test_sw_conversion.py 六项、scripts/test_source_appearance.py 七项以及 Xvfb 下 scripts/test_measurement.py 核心与十二个应用用例通过，见 r3/。
- 真实 EGA 进入转换后原 STEP 可旋转，Esc 回收进程并恢复标题，重试加载全部 1228 个实例，会话保留 SLDASM 路径。见 ega-ph4s97qh/。鼠标取消见 ega-fp0sh3_g/。
- 持有同键锁时退出、删除当前文件组后取消、监视写入与已删除源的回调隔离通过，见 lock-bp3fip3l/ 与 watch-jwcmmkrq/。关闭输出后阻塞的独立探针见 probe2.log。

## Next Action
转入直接启动。交互任务覆盖进程转换阶段，VTK 导入和首帧仍在主线程。新版 Windows 构建及真实桌面验证单独跟进。
