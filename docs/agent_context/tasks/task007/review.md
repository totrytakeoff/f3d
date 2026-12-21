---
task_id: task007
type: review
status: approved
from: reviewer
to: orchestrator
revision: 4
decision: APPROVED
next_action: next_task
---
# 主渲染过程的视锥筛选
## Decision
APPROVED

## Reviewer Verification
- 初稿强制开启时全景帧时间从 31.76 升至 40.14 ms。改为复用输入网格的局部包围盒，按既有变换推导世界包围盒。避免全景开销，只对大场景局部放大自动启用。保留反射列表，独立维护本网格反射纹理。
- Linux 最终构建 cull5.log 成功。EGA 1280×800，全景、两级放大、正交、网格、侧面及高角度七组，默认及强制开启与改动前的图像逐像素一致，开关对照的九个位置拾取相同，详见 validation/cc/cull-adaptive2.log。
- 48 帧离屏旋转，关闭、自动、自动、关闭，比较每种设置的两轮平均帧时间。全景 31.54 → 31.15 ms，放大 36.51 → 33.80 ms，细节 35.83 → 25.87 ms。全景自动策略跳过筛选，差异视为波动。见 cull-perf3.log。
- 原生零件三入口取消再 F5 测试 cull-f5.log 通过。cull-reg 下 6 项转换、16 项外观、应用内打开与测量核心和 12 个应用用例通过。

## Remaining Risks
同机单一大总装、离屏计时。动态几何、非常规相机和光追场景保留保守路径。尚未覆盖原生 Windows 桌面、所有硬件或大型动画。
