---
task_id: task004
type: review
status: approved
from: reviewer
to: orchestrator
revision: 4
decision: APPROVED
next_action: next_task
---
# 实例拾取
## Decision
APPROVED

## Reviewer Verification
Linux 开发版，见 validation/cc/pick5.log、pick/results 和 pick-final-reg。初稿误读视口顺序使筛除失效，之后首个真实命中仍慢，最终版分两遍建候选和定位器。
- EGA 转换结果和 pair.step 各用透视与正交相机，每种 21×21 个位置、每点两轮。改动前后 1,764 个位置、3,528 次测试的命中状态与世界坐标全部一致，四张渲染图逐像素一致。
- EGA 首次背景点耗时从透视 175.03、正交 184.28 毫秒降至 8.53、9.21 毫秒。第二遍全网格耗时中位数从 21.66、24.32 毫秒降至 7.38、7.02 毫秒。
- 另用五次独立进程分别首次点模型中心，透视 15.02 / 15.36 / 15.55 / 15.46 / 18.74 毫秒，正交 30.84 / 31.50 / 28.28 / 29.58 / 27.59 毫秒。全部命中，世界坐标与改动前一致。
- Xvfb 载入含 80 个前置实例与多子节点的合成模型，折叠目标父节点并滚走，视口点击后树自动滚回高亮父行，展开后目标子行高亮。五个阶段截图与修改前逐像素一致。
- 转换 6 项、外观 7 项、SW 应用内打开及测量核心与 12 个用例通过。

## Remaining Risks
采样有限，尚未系统覆盖所有装配位姿、裁切、非均匀缩放和亚像素薄边。拾取时间不含下一帧重绘和用户输入延迟。Windows win2 不含此改动。
