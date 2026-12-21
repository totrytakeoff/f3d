---
task_id: task012b
type: review
status: approved
from: reviewer
to: orchestrator
revision: 1
decision: APPROVED
next_action: next_task
---
# 转换工具独立升级时刷新 SW 缓存
## Decision
APPROVED

## Reviewer Verification
- 修复前在中文临时目录用旧版 f3d-step-tess 缓存真实零件，再换新版工具，仍命中旧版的 0 个圆。修复后同一路径替换会重建并识别 8 个圆，重复访问正常命中。见 validation/cc/tesscache.py。
- Linux 两个入口逐字节一致，sh -n 通过。test_sw_cache_key.py 覆盖 Linux 脚本和 Windows scene_key，同长度内容变更使 auto/brep 失效，mesh 键不变。verifycache.py 验证并发冷启动、命中、引用变更、再次命中。Xvfb test_sw_open.py 通过。
## Remaining Risks
工具内容变化会使 auto 的纯显示结果也重新生成一次。明确 mesh 模式不受影响。Windows 原生运行仍需包验收。
