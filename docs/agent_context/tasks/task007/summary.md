---
task_id: task007
type: summary
status: implemented
from: coder
to: reviewer
revision: 4
---

# 大装配局部查看时跳过视锥外的静态网格

## 修改范围
仅修改 `vtkext/private/module/vtkF3DRenderPass.cxx` 与本文件。

## 设计
- 复用 `Initialize` 中每帧重建 `MainProps`/`ReflectionProps` 的现有循环：候选 actor 判定为视锥外时不加入 `MainProps`，但始终完整加入 `ReflectionProps`。保持原顺序，不再在 `Render` 中构造临时 `mainProps` 全量复制，也不调用 `actor->GetBounds()`。
- 世界包围盒直接使用循环中已解析的 `polyMapper`、`input`：取 `input->GetBounds()` 的局部包围盒，用中心/半长与 `actor->GetMatrix()` 仿射矩阵计算保守 AABB（`|M| * half`）。矩阵非有限、非仿射（末行非 0,0,0,1）或局部包围盒非法时保留该 actor。
- 启用策略（`F3D_CAD_CULL`）：
  - `0`：关闭；`1`：强制开启（诊断用，首个有效帧通过 `std::atomic<bool>` 仅打印一次 `F3D_CAD_CULL: culled X of Y main pass props`）。
  - 未设置或其他值：保守自动模式，无诊断日志。仅当主 pass 候选数（原 prop 数）≥ 256、且 `this->Bounds` 对角线 > 3 倍视窗世界高度时启用。
  - 两种启用方式都排除 `UseRaytracing`，并要求场景 `Bounds` 有效、相机/宽高比/视锥平面有效；估算异常（非有限、无效包围盒、正交 `ParallelScale <= 0`、透视距离/视角非法）时跳过筛选。
- 视窗世界高度与像素边距在 `EstimateViewWorldHeight` 中每个 pass 只计算一次：正交按 `ParallelScale` 取 `2 * ParallelScale`，边距为平行视高 / 视窗高度 * 4；透视按相机位置到场景包围盒中心距离和垂直视角取 `2 * d * tan(viewAngle / 2)` 供自动模式阈值使用，像素边距按当前相机远裁剪面世界高度（`2 * far * tan(viewAngle / 2)`）/ 视窗高度 * 4，不再为每个 actor 重读相机或计算包围盒 8 个角点。角度换算统一使用 `vtkMath::RadiansFromDegrees`。
- 非常规相机不参与筛选：水平视角、显式投影/自定义投影矩阵、离轴投影、用户变换（`UserTransform`/`UserViewTransform`）、窗口中心偏移、视锥剪切、立体渲染均在每个 pass 检查一次并直接回退。自动模式下 prop 数小于 256 的小场景在相机估算前直接跳过。
- 边距：`max(世界 AABB 对角线的 2%, 每 pass 像素边距)`，保证多像素安全边距以容忍相机抖动与小部件画面边缘问题；异常或非常规相机、估算失败时跳过筛选。
- 低成本检测优先：`vtkActor` + `vtkPolyDataMapper` + `VTK_SURFACE` + 仅有面/三角带且无线/点 + 静态输入检查，然后做世界 AABB/视锥测试；只有已确定在视锥外的 actor 才执行较昂贵的蒙皮/变形检查（`WEIGHTS_0`/`JOINTS_0`、`targetN_position` 点数据及 `morphWeights`/`jointMatrices` vertex custom uniforms）。命中任一条件则保留。
- 动态管线与非常规映射回退：通过 `mapper->GetInputAlgorithm(0, 0)` 获取输入来源，仅信任 `vtkTrivialProducer`（`SetInputData` 直接持有的普通数据）或已确认静态的 `vtkF3DPostProcessFilter` 输出（`vtkF3DGenericImporter` 在创建 actor 前已显式 `Update()`）；来源为空或未知管线一律保留，不做剔除。非 poly mapper、网格背景（`vtkF3DOpenGLGridMapper`）、空输入继续跳过剔除。精灵/2D/叠加层不在 `MainProps`，armature 在 `MainOnTopProps`，均不参与筛选。
- 不改写 prop 可见性、颜色、透明、选中状态、几何、mapper 或相机；拾取/测量不走该列表，行为不变。
- 移除 `bindReflectionTextures` 中每帧额外全表扫描：沿用 `Initialize` 循环收集的网格 mapper，空场景首次加载网格仍会刷新反射纹理。

## 风险与需复测项
- 此前 7 张图（全景/local 透视、正交、反射）像素完全一致；48 帧交错跑分：全景 32.02→33.26 ms，5° 放大 37.68→33.37 ms，1.7° 细节 36.87→27.29 ms。新版自动策略需 Codex 复测默认模式（无日志、仅大装配深度放大生效）、`F3D_CAD_CULL=0/1` 对照以及小部件画面边缘像素对比。
- 包围盒依赖 actor 世界矩阵与输入局部包围盒；自定义顶点位移着色器或不被识别的非常规映射可能不在保守筛选范围内，当前已排除蒙皮/变形/动态管线/线点与网格背景。
- 像素边距在透视模式下按相机远裁剪面计算，与 actor 位置无关；远裁剪面很远时边距偏大（更保守、少剔除），属预期。相机参数在单个 pass 内视为不变，非常规相机配置跳过筛选。
- 反射列表完整，反射 pass 不受筛选影响；`MainOnTopProps` 不参与筛选。
