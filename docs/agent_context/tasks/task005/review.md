---
task_id: task005
type: review
status: approved
from: reviewer
to: orchestrator
revision: 2
decision: APPROVED
next_action: next_task
---
# 显示网格解码
## Decision
APPROVED

## Reviewer Verification
- 初版误用条带末尾作为索引起点。独立七顶点两条带样例复现，修复后结果为 0 1 2 1 3 2 4 5 6，已加入自动化。另复现并修正 ctypes 不可用时的导入错误。
- Linux 本机 BUILD_JOBS=4 ./scripts/build.sh 成功。scripts/test_sw_mesh_native.py 共 12 项通过。临时 AppImage 和 DEB 目录布局均由动态加载器日志确认加载库，缺库和缺 ctypes 可回退。两份 swview 一致，actionlint 通过。
- EGA 交错六轮直接转换，纯 Python 6.179 / 6.278 / 6.128 秒，原生 4.576 / 4.424 / 4.676 秒。每轮 glTF、bin、外观 JSON 和材料 TSV 的 SHA-256 与改动前分别一致。RSS 约 335 MiB，仅统计主进程。见 validation/cc/native1.log 和 profile1。
- Linux 启动缓存用副本验证三进程冷启动只转换一次，随后命中。更新引用文件时间后双进程重建一次，再次命中。见 cache-xxvd35ri。native-reg 记录转换、外观、应用内打开和测量回归。异步入口回归见 native-async.log。

## Remaining Risks
仅加速已解析的显示网格，不会提高曲面精度。Windows 最新 DLL 尚需打包验证。单个装配的计时不能代表所有模型。
