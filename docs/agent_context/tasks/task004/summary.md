# task004 实现记录

## 修改范围

- 仅修改 `vtkext/private/module/vtkF3DRenderer.cxx` 的 `vtkF3DRenderer::PickModelActor` 相关拾取路径，以及本记录 `docs/agent_context/tasks/task004/summary.md`。
- 未修改其他源码、构建、测试或提交；构建与验收由 Codex 进行。

## 实现（初稿）

- 在构建 `vtkCellPicker` 拾取列表和 cell locator 之前，对每个候选 actor 做保守的“拾取射线 × 膨胀世界 AABB”初筛。
- 射线与屏幕尺度由 VTK 自带投影得到，不手写相机基或 NDC 推导：
  - `this->DisplayToWorld(vtkVector3d(x, y, 0.0/1.0))` 得到点击像素在近/远裁剪面上的世界点，组成拾取射线。
  - `DisplayToWorld` 计算整窗口近、远裁剪面四角的对角线，取两者较大值作为世界尺度。
  - viewport 按 VTK 顺序 `xMin, yMin, xMax, yMax` 校验（`viewport[2] > viewport[0] && viewport[3] > viewport[1]`），复用当前相机、窗口尺寸与视口。
- 对 actor 世界包围盒（`GetBounds`）三轴膨胀后用 slab 法判断与无限拾取直线是否可能相交；无法确定或非有限/倒置 bounds 一律保留。
- 过滤顺序保持 visibility、opacity、pickable、HasViewProp、去重、裁剪语义与候选原顺序；`hitPosition`、`hitNormal` 与 coloring actor 到 `OriginalActor` 映射沿用命中 picker。
- 未做全量预热。

## 首次精确命中优化

- 两遍容差分别为 `exactTolerance = 1e-5` 与 `edgeTolerance = 0.001`，各自使用同一保守系数 `marginFactor = 4.0` 乘本遍容差和世界对角线，得到 `exactMargin` 与 `edgeMargin`。
- 候选收集阶段只建立一份**有序去重**的宽候选列表（按 `edgeMargin` 保留，记录每项是否属于精确子集 `exactMargin`）。`seenActors` 去重，`PickLocators` 仍按 dataset 缓存复用。
- 第一遍只把精确子集加入 picker 并构建其 locator；命中即返回，不再为宽候选中的无关实例预建 locator。精确子集为空时直接进入第二遍。
- 第一遍未命中才用完整宽候选列表按原顺序重建 picker，并以 `edgeTolerance` 执行第二遍；局部 locator 复用 `PickLocators` 缓存。
- 当精确子集等于宽候选全集（含初筛关闭时）时只构建一次 picker，两遍共用一个 picker 实例，只切换 tolerance，避免无谓重建。
- 宽候选与精确子集的相对顺序、命中 actor/位置/法向与命中原始映射不变。

## 保守条件与异常回退

以下情况保留全部候选（不启用初筛）或保留对应 actor（不参与窄筛选）：

- 窗口/相机不可用，窗口尺寸非正，viewport 非有限或 `xMax <= xMin` / `yMax <= yMin`；
- 任一次 `DisplayToWorld` 结果非有限，射线方向长度 ≤ 1e-12，任一边距非有限或非正；
- actor 包围盒非有限或倒置；
- actor 变换矩阵非有限、非仿射（末行异常）、退化（最小轴向尺度 ≤ 1e-12）或极端非均匀（最大/最小轴向尺度 > 1e3）：`transformIsUncertain` 返回真，actor 同时保留在宽列表与精确子集中。

## 收尾简化（行为不变）

- `addCandidate` 中将 `HasViewProp` 检查移到 `cullEnabled && !actorMayBePicked(actor, edgeMargin)` 初筛之后，避免对已被射线包围盒排除的实例再做线性 `HasViewProp` 查找；过滤条件集合与返回结果不变，仅检查顺序变化。
- 拾取流程合并为统一路径：使用单个 `vtkSmartPointer<vtkCellPicker>`，`exactCount > 0` 时以 `buildPicker(picker, true)` 和 `exactTolerance` 执行第一遍；未命中时，若 `exactCount != candidates.size()` 则新建 picker 并 `buildPicker(picker, false)` 构建完整候选，否则复用已含全部候选的 picker，随后以 `edgeTolerance` 执行第二遍。`hitPosition`、`hitNormal`、`actor` 读取逻辑未改动，各路径命中结果与之前一致。
- 未修改已验证的视口、容差与求交代码；未构建、未测试。

## 风险与依赖假设

- 初筛假设 `vtkProp3D::GetBounds` 返回包含 actor 矩阵、装配位姿和爆炸偏移的世界轴对齐包围盒。若某路径只返回局部包围盒，可能误筛；代码仅能对非有限/异常 bounds 与异常变换保留，无法检测“有限但错误”的 bounds。
- 边距按整窗口近/远面世界对角线乘 `marginFactor * tolerance`；若所用 VTK 版本 cell 容差换算明显大于该系数，可能误筛。边距偏大只会减少筛除，不会误删。
- 射线使用无限直线（不限制近远裁剪段），只保留更多候选，不会误删裁剪范围外的 actor。
- 精确子集的保守性依赖 `exactMargin` 足够覆盖 VTK 在 `SetTolerance(exactTolerance)` 下的实际拾取容差；若不足，第一遍可能漏掉本应命中的精确结果并回退到宽容第二遍，命中可能改变。需要实测比对确认。
- 极端非均匀/异常变换按阈值 1e3 判定为不确定并保留；阈值内的非均匀变换仍依赖世界 AABB 与边距的保守性。

## 需复测项

- 改前后同一批点击（真实 EGA 总装与测试场景）比较命中 actor、命中位置、命中法向与树中对应行完全一致；覆盖背景点击、薄边第二遍命中、透明/隐藏/不可拾取、裁剪、颜色克隆映射。
- 覆盖正交/透视、缩放、旋转实例、装配位姿与爆炸、相机裁切、不同窗口尺寸与子视口、点击边缘像素，确认默认 viewport 下初筛实际生效且拾取命中不变。
- 比较精确第一遍命中、精确未命中回退第二遍、精确子集为空、宽窄候选相同（picker 复用）等路径；确认首次精确命中不预建无关 locator，且每路径结果与改前一致。
- 验证典型首次拾取耗时降至 <50 ms；任何真实命中回退需改进并定位是否由初筛或精确边距引起。
- 检查测量工具（点选、剖面取原点）结果与改前一致；确认 `PickLocators` 冷启动/缓存复用与场景切换清理行为不变。
