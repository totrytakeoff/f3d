---
task_id: task001
type: review
status: changes_requested
from: reviewer
to: coder
revision: 2
decision: CHANGES_REQUESTED
next_action: revise_same_task
---
# 并发审查
## Reviewer Verification
Codex 在本轮 C++ 编辑后已实际重建，异步 6 场景、文件组删除取消、锁竞争、关闭管道探针、已有 SW 导入与转换、外观和测量回归通过。探针 12 次均低于 2 毫秒。仅余下列并发修订。
## Required Fixes
1. application/F3DStarter.cxx 的 ClearLoadedModel 在 FilesToWatchMutex 之外 clear FilesToWatch，与 dmonFolderChanged 读并发。所有 FilesToWatch 写操作需加锁；dmon_unwatch、dmon_watch 不要持有该互斥锁，避免 dmon 内部锁与回调反序死锁。LoadFileGroupInternal 原有锁范围也缩窄。清除已删场景的待处理 ReloadFileRequested。
2. scripts/test_sw_async.py cleanup_subtree 不要无条件 SIGKILL 记录里可能已回收的 pid 和 pgid。仅对测试私有临时目录拥有的仍存活的包装器及其子进程做兜底清理，验证所有权并保证不触及无关进程。用私有显示即可。
只做这两点，代码要精简。使用 Edit，完成即写 summary.md revision 3。构建与测试由 Codex 执行。
