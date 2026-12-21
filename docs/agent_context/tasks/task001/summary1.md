---
task_id: task001
type: summary
status: awaiting_review
from: coder
to: reviewer
revision: 0
---
# 第二轮实现总结

## 改动
- 将 SolidWorks 异步子进程管理、命令构造、状态解析与同步转换从 `application/F3DStarter.cxx` 拆分到新应用内部模块 `application/F3DSwConversion.{h,cxx}`，并加入 `application/CMakeLists.txt`。同步与异步共用 `BuildConvertCommand` 与 `RunConversionSync`。
- POSIX 改用 `posix_spawn` + `POSIX_SPAWN_SETPGROUP` 在 exec 前建立独立进程组；移除 fork/setsid 与 `kill(pid)` 回退。取消与 `waitpid` 回收共用互斥锁，进程组信号不会打到复用的 PID。管道由单个 poll 监控线程读取，线程创建失败时 kill 进程组、回收子进程并关闭 fd。
- Windows 检查 `CreatePipe`/`SetHandleInformation`/NUL `INVALID_HANDLE_VALUE`/Job 创建、设置、分配与 `ResumeThread` 失败，失败时终止挂起进程并关闭全部句柄；监控改用单线程 `PeekNamedPipe` 轮询，避免额外线程创建失败终止进程。
- `SwTasks` 仅在实际 `Start()` 成功后登记；移除 `ShutdownAsyncSwConversion`、请求 id 等冗余状态。`StartAsyncSwLoad` 在无可转换源时返回 false，不创建空请求。
- 异步结果缺失时 `LoadFileGroupInternal` 不再同步调用转换。完成前校验文件组仍存在且路径一致、源文件仍为普通文件；过期结果直接丢弃。全失败在修改选项、动态选项条目、动画或场景前快速返回，保留原模型、选项与索引。
- 修复删除当前组后下一 SW 组失败时的索引处理，以及空窗口取消后的界面恢复与重新打开。
- 状态字段按 UTF-8 边界截断；ImGui 转换浮层限制最大宽度并自动换行，窄窗口和长文件名下取消按钮仍可见。
- 新增 `scripts/test_sw_async.py`：使用合成样件和临时慢转换包装器，在 Xvfb+xdotool 下覆盖 Esc 取消后空窗口重开、新请求替换、失败保留原模型、退出时清理子进程。

## 验证
- 本轮按分工未运行构建或测试，交由 Codex 构建验收：
  - `BUILD_JOBS=4 ./scripts/build.sh`
  - `xvfb-run -a python3 -B scripts/test_sw_open.py`
  - `xvfb-run -a python3 -B scripts/test_sw_async.py`

## 未测风险
- Windows 代码路径未在本机编译/实测（Job 失败清理、PeekNamedPipe 排空与取消）。
- `test_sw_async.py` 尚未实际执行，xdotool 焦点与窗口查找在部分窗口管理器/Xvfb 配置下可能需微调。
- 未做真实装配体长时间转换与取消后的缓存锁并发压力测试。
