---
task_id: task007
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 大装配局部查看时跳过视锥外的静态网格
## Goal
减少放大观察局部时的无效绘制。保守筛除相机视锥之外的静态装配实例。保留全部对象、网格、层级和交互。先通过基准比较收益，再决定是否默认启用。
## Required Behavior
- 优先只改 vtkext/private/module/vtkF3DRenderPass.cxx。对大型场景在 main pass 送入 VTK 前用当前真实相机的 GetFrustumPlanes 与 actor 世界 AABB 做保守测试，适当边距避免薄边被裁。不要开启全局 VTK culler。保留顺序。静态三角面和普通 CAD 模型可筛，跳过非刚体动画、蒙皮/变形、线点、网格背景、精灵、屏幕叠加、异常投影、光线追踪等不确定情形。不能影响阴影、网格反射所需的视锥外物体，反射列表保持完整。不得写回可见性、几何或相机。避免小场景开销。移除之前网格反射每帧额外全表扫描，可在既有循环中搜集网格 mapper。不可破坏空场景后第一次网格加载。
- 提供诊断开关 F3D_CAD_CULL=0/1 便于对照。可通过仅在诊断时打印首个有效帧的筛除数供验收，避免逐帧输出，默认无新日志。方法保持精简，勿修改其他任务。
## Verification
Codex 负责构建、真实 EGA 全景和局部视图（透视/正交/反射开关）逐像素对比、同模型同相机旋转渲染耗时、拾取、测量及 SW 初始空场景重试。视觉差异和无收益的路径需调查。
## Out Of Scope
不碰 AGENTS.md，不读取私有样件，不提交、不推送、不构建或测试。勿做 LOD、实例合并或改变 CAD 数据。
## Documentation Requirements
记录设计及风险于 docs/agent_context/tasks/task007/summary.md。

## 返工
初稿 48 帧均值全景关闭 31.76ms、开启 40.14ms，局部视图也有反向开销。避免逐 actor GetBounds() 触发管线，复用 Initialize 循环已有的 actor、polyMapper 和 input，通过 input 的局部 bounds 与 actor 变换得保守 AABB，先执行低成本检测再做昂贵属性检查。注意动态管线与非常规映射的回退。避免每帧复制完整列表。诊断日志线程安全。

## 默认启用策略
第二次复审中 7 张图像素完全一致。48 帧交错跑分全景 32.02→33.26 ms，5° 放大 37.68→33.37 ms，1.7° 细节 36.87→27.29 ms。仅大装配深度放大默认启用，自动模式无诊断日志，保留 0/1 强制关闭及诊断。用已有场景 bounds 估计大小，异常情况回退。增加像素对应的安全边距。
