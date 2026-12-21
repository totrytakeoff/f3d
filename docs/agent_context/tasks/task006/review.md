---
task_id: task006
type: review
status: approved
from: reviewer
to: orchestrator
revision: 1
decision: APPROVED
next_action: next_task
---
# 并行读取网格与外观
## Decision
APPROVED

## Reviewer Verification
Linux 本机证据位于 validation/cc。
- 交错六轮，阶段分开时 4.525 / 4.574 / 4.625 秒，重叠时 3.822 / 3.723 / 3.773 秒。每次 SW 输出的四个文件与最初纯 Python 版逐字节一致。见 overlap1.log。
- 复审发现先 shutdown(wait=False) 再次等待时实际仍有一个活动子进程，改为只调用一次等待式关闭。poolfail.py 用真实 8 进程池注入模型异常，原异常向上抛出，退出时无活动子进程。16 项外观相关测试通过。
- 最终版本重复三轮独立冷缓存，应用启动到离屏首帧 5.056 / 5.024 / 4.959 秒，四个文件哈希未变，见 cold.log。另一次完整跑分见 ega-bench5，冷 4.926 秒，命中 1.030 / 1.121 / 1.067 秒。编辑过程中一次因转换代码变更导致缓存失效的跑分已剔除。
- 真实 EGA 前台取消测试在检测到 12 个后代进程时发送 Esc，0.119 秒内全部退出，恢复 STEP，锁可获得，重试成功且会话仍指向 SLDASM。见 overlap-ui2.log。cache-o5t9h6r1 记录并发冷启动、命中、引用变化、再次命中。其他测试见 overlap-reg 及 overlap-async.log。

## Remaining Risks
仅验证本机 Linux。同一装配首帧时间仍在 5 秒上下波动，未达到稳定小于 5 秒的水平。桌面交互帧率需另测。
