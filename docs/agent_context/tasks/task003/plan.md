---
task_id: task003
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 建立可复测的大装配加载、旋转和拾取基准
## Goal
在优化前采集基准。Linux 本地可通过 scripts/benchmark_cad.py 对指定 SW / STEP / glTF 模型调用 bin/f3d-clip，记录 JSON。复用命令脚本和离屏渲染，默认不干扰交互，无新的依赖或常规加载开销。
## Required Behavior
- 在 library/src/interactor_impl.cxx 增加仅显式调用生效的 benchmark_cad 命令，利用现有 measurementRenderer、Window、PickModelActor。首帧渲染后做确定角度旋转并逐帧 render，记录原始 CPU 墙钟毫秒序列。预热帧不计入，合理限制帧数。用像素网格多次拾取，记录首拾取、冷暖命中及未命中、坐标和耗时。保留相机状态。记录 renderer 环境（若能方便取得）。无数据显示或非法参数需可判失败。
- Python 脚本在独立临时缓存和输出目录运行，区分 SW 转换冷/命中和总耗时，记录进程启动到首帧完成标志的近似时延（明确误差），复核真正吃到缓存。保存试次和汇总统计如 FPS、p50/p95；设置超时并避免临时文件残留。支持分辨率、次数和帧数。输入 CAD 不可写。记录硬件和软件渲染差别，不能误称交互实测或精确 GPU 时间。不强制特定性能数值。
## Verification
Codex 构建并测试 pair.step、单零件、真实 EGA 装配、错误输入，验证结果和原有测量回归。
## Out Of Scope
这轮不改优化策略、转换格式或用户交互。禁止碰 AGENTS.md、改无关文件、读取私有样件、运行构建、推送或提交。
## Documentation Requirements
提供简明用法、数据解释与 docs/agent_context/tasks/task003/summary.md，状态交给 reviewer。

## C++ 复审
初版构建未通过。GetSize 只提供无参重载。改用现有 nlohmann JSON 和 vtkCamera::DeepCopy，保留输出字段，去掉手写 JSON 和无用计时。独立 CC 仅处理此 C++ 文件，脚本与文档由原 CC 负责。
