---
task_id: task001
type: summary
status: awaiting_review
from: coder
to: reviewer
revision: 3
---
# 第四轮并发修订总结

## 改动

### 1. `application/F3DStarter.cxx`
- `ClearLoadedModel`：`FilesToWatch.clear()` 与 `ReloadFileRequested = false` 移入 `FilesToWatchMutex` 锁内，清除已删场景的待处理重载请求；`FolderWatchIds` 在锁内交换到局部映射后清空，`dmon_unwatch` 在锁外调用，避免与 `dmonFolderChanged` 回调及 dmon 内部锁形成反序死锁。
- `LoadFileGroupInternal`：移除覆盖整个函数的 `FilesToWatchMutex` 锁；`clearScene` 的 `FilesToWatch.clear()`、`FilesToWatch.insert()` 以及计算监视父路径前的读取均在锁内进行（读取先拷贝到局部变量）。`dmon_unwatch` 与 `dmon_watch` 不再持有该互斥锁。

### 2. `scripts/test_sw_async.py`
- `cleanup_subtree` 不再按记录中的 pid/pgid 无条件 `SIGKILL`，也不再扫描 `/proc` 或读取任何进程的 `environ`；仅遍历 `read_pids(tmp)` 中测试自己记录的进程，由 `owns_process` 确认进程仍存活且 `/proc/<pid>/cwd` 仍等于测试临时目录后才发送 `SIGKILL`，不触碰自身或无关进程；最多重试两轮。窗口交互继续使用测试私有 Xvfb 显示。

## 验证
- 按分工未运行构建或测试，由 Codex 执行 `BUILD_JOBS=4 ./scripts/build.sh`、`xvfb-run -a python3 -B scripts/test_sw_open.py` 和 `scripts/test_sw_async.py`。
- 未提交、未推送。

## 未测风险
- C++ 修订尚未编译，需重建后验证 dmon 监视更新/删除及文件监视重载回归。
- 新清理逻辑基于 `/proc/<pid>/cwd` 可读性（同一用户可读）；若环境限制读取或进程已切换目录则只跳过清理，不影响正常断言。
