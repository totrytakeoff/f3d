---
task_id: task001
type: review
status: changes_requested
from: reviewer
to: coder
revision: 1
decision: CHANGES_REQUESTED
next_action: revise_same_task
---
# 第二轮审查
## Reviewer Verification
BUILD_JOBS=4 ./scripts/build.sh 通过。Xvfb 真实总装鼠标取消后重试通过。xvfb-run -a python3 -B scripts/test_sw_async.py 失败，SW_TEST_START:30: 超时。独立探针 bash validation/cc/probe.sh 在转换器先关闭管道再 sleep 1 时取消耗时最高约 0.97 秒。
## Required Fixes
- scripts/test_sw_async.py 直接调用 payload/opt/f3d-clip/bin/f3d，设置 LD_LIBRARY_PATH 参照 bin/f3d-clip。后者强制覆盖测试包装器环境。默认实际转换器优先 ROOT/bin/swview。test_replace 漏设 CTEST_OPEN_DIALOG_FILE，wait_exit 后 log 不能 flush 已关闭文件。标题包含文件名不等于完成，要等标题以 ( 开头并含正确文件名。失败通知与标题恢复之间避免竞态。避免把僵尸判为运行中；失败退出时清理子树。窗口操作只允许测试自己的 Xvfb 显示，不能在用户桌面全局搜索和发送快捷键。可自行在隔离环境执行 xvfb-run -a python3 -B scripts/test_sw_async.py，当前有可用二进制。
- F3DSwConversion.cxx 的 MonitorPosix 循环持 ReapMutex sleep 导致取消阻塞。限定锁作用域，sleep 前释放。保留回收和信号互斥保障。若可行增加关闭管道后阻塞的退出测试。
- F3DStarter.cxx 的 remove_current_file_group 删除尾组后 CurrentFilesGroupIndex 仍可能等于 size，异步准备中取消、重复删除会 erase(end)。删除后立即使当前组索引合法，避免已删除组与遗留模型不一致，空集合也要正确，检查 RemoveEmptyFileGroups 路径；不要令原先上一模型被误认为新源。不要重复处理无变化的文件。
- 聚焦这三点，勿改其他行为。更新 summary.md revision 2，记录确实执行的结果。Codex 会重新构建验收。
