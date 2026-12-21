---
task_id: task001
type: review
status: changes_requested
from: reviewer
to: coder
revision: 0
decision: CHANGES_REQUESTED
next_action: revise_same_task
---
# 第一轮实现审查
## Decision
CHANGES_REQUESTED

## Reviewer Verification
- BUILD_JOBS=4 ./scripts/build.sh 通过，见 validation/cc/build2.log。首轮原同步回归 scripts/test_sw_open.py 通过。
- Xvfb 下验证真实 EGA。旧版转换时无法旋转或取消。新版 validation/cc/ega-zxelbj02 下的 busy、rotate 与 cancelled 截图显示旋转和取消均生效。Esc 检测到停止耗时 0.116 秒，重试 1228/1228，保存文件列表正确。validation/cc/lock-rwokorml 下验证取消等待同键锁、重试和退出，不影响持有者和既有缓存。
## Findings / Required Fixes
- 将 600 多行子进程管理从 F3DStarter.cxx 拆到独立的应用内部模块，避免并行维护重复命令构造。保持主线程非阻塞。处理 Start 失败后未结束的 SwTasks 条目，避免新建监控线程失败后遗留僵尸或 std::terminate。去掉无用的 ShutdownAsyncSwConversion、任务 id 等冗余状态。
- 处理系统调用失败。Windows 必须检查 Job 设置和分配、ResumeThread、NUL 的 INVALID_HANDLE_VALUE，失败时清理挂起进程和所有句柄，不能留下不可取消的子树。POSIX 保证进程组建立成功再启动转换，避免 waitpid 回收后 Cancel 向可能复用的 PID 发信号，消除多余的 kill(pid) 风险。注意管道和线程回收。可用 posix_spawn + POSIX_SPAWN_SETPGROUP。
- 异步结果缺失时不得在主线程同步调用转换。校验已准备的源和组仍有效，去掉无意义的空请求。全失败时不要改 AppOptions、LibOptions、DynamicOptionsEntries 或停止原模型动画。处理删除当前组后加载下一 SW 组失败和空窗口取消后重新打开。验证已有同步回归。
- 避免按字节截断中文导致无效 UTF-8，长文件名/窄窗口应看见取消按钮。保持其他语言或自定义快捷键的行为，避免每次进度更新直接强制 render，优先 requestRender。
- 鼠标取消和重新加载通过，见 validation/cc/ega-148ilie9。上一轮 CC 会话在写测试前以 143 结束，尚缺交互回归脚本和总结。请在本轮一并补齐。测试仅用合成样件，不能硬编码本机路径。质量验收由 Codex 执行。
