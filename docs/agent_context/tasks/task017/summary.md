---
task_id: task017
type: summary
status: implemented
from: coder
to: reviewer
revision: 1
---
# 闭合三角网格的质量与惯性估算核心

## 改动

- `vtkext/private/module/F3DMassProperties.h/.cxx`
  - 新增纯 C++20、与 VTK UI 解耦的接口 `F3DMassProperties::Compute(verticesMm, triangles, options, result, error)`，顶点为世界坐标 mm，三角形为 `uint32_t` 索引。
  - `Options::DensityKgPerM3` 为 `std::optional<double>`：缺省表示密度未知，只输出体积、表面积和几何质心，质量与惯量保持 0，不假定默认密度；给出时必须是有限正数。
  - 输入先按坐标精确相等（规范化 `-0.0` 为 `+0.0`）焊接，合并分裂法线/UV 接缝，不使用任意公差，避免闭合漏洞。
  - 校验空输入、大小上限（顶点与三角形均为 100 万）、非有限坐标、越界/重复索引、零面积退化三角形、每条无向边必须恰好两个相邻三角形且方向相反（闭合、流形、方向一致）、单连通壳（拒绝多个不连通壳及内腔）、以及每个顶点处相邻三角形通过共享边连成单一三角扇（拒绝仅在一点夹接的非流形顶点）。
  - 大临时表控制内存：`weldMap`、`edges` 在 `reserve` 前设置 `max_load_factor`，并在阶段结束后通过作用域析构或交换释放；`remap`、`cursor` 及单壳/三角扇校验临时容器同样及时释放。
- `vtkext/private/module/CMakeLists.txt`
  - 将 `F3DMassProperties` 注册到 `f3d::vtkextPrivate` 的 `classes`。
- `scripts/TestMassProperties.cxx`
  - 独立回归：长方体与四面体解析值（含非对角惯量）、旋转/平移后的质心与张量变换、远离原点、全局反向与镜像、未知/非法密度、分裂顶点、坏三角形（空、非有限、越界、重复、退化、零体积）、开放边、方向不一致、重复三角形、非流形边、掐点非流形顶点（两四面体共点）、断开壳与内腔壳，以及双精度下溢拒绝（单位直角四面体密度 `1e-320`、边长 `1e-110` 密度 `7850`，不依赖 `long double` 额外指数范围）。

## 公式与单位

- 输入几何：顶点 mm，体积 mm³，表面积 mm²，质心 mm。
- 密度：输入 kg/m³，换算为 kg/mm³ 时乘 `1e-9`（`KgPerCubicMeterToKgPerCubicMillimeter`）。
- 质量：`m = rho_kg/mm³ * |V_signed|`，单位 kg。
- 有符号四面体分解：以包围盒中心 `R` 为参考点，对每个三角形相对坐标 `p,q,r` 取
  - `V_t = det(p,q,r) / 6`
  - 一阶矩 `M = sum V_t (p+q+r)/4`
  - 二阶矩 `S_ij = sum V_t/20 * (p_i p_j + q_i q_j + r_i r_j + (p_i+q_i+r_i)(p_j+q_j+r_j))`
  - 质心偏移 `c = M / V_signed`，质心 `C = R + c`
  - 绕质心的二阶矩 `J_ij = sign(V_signed) * (S_ij - V_signed c_i c_j)`（全局反向或镜像只改变有符号体积符号，取绝对值后质量为正且张量不变号）
- 惯量张量（关于质心、均匀密度）约定：
  - `I = rho * ∫ (|r|² E - r r^T) dV`，`r = x - C`
  - 对角项 `Ixx = ∫ rho (y²+z²) dV` 等；非对角项为惯性积 `Ixy = -∫ rho x y dV`，对称 `Ixy = Iyx`，单位 kg·mm²。
- 几何近似：结果基于显示三角网格，非 CAD 实体解析 B-rep；不处理密度推断、多零件汇总、缓存或每帧计算。

## 数值稳定性

- 参考点取网格包围盒中心，先减去参考点再做四面体积分，避免远离世界原点时的相减抵消。
- 体积、一阶矩、二阶矩与表面积用 `long double` 累积，最后转换到结果结构并检查全部输出有限。
- 面积/退化判断使用相对 `maxEdge²` 的阈值；零体积判断使用相对包围盒最大边长的 `1e-12 * L³` 阈值，不满足时报“网格退化或体积过小”。
- 转换为结果结构后先检查全部输出有限，再要求双精度的体积、表面积严格为正；给出密度时还要求质量与惯量对角项 `Ixx/Iyy/Izz` 严格为正，避免 `long double` 中间值最终在 `double` 中下溢为零却返回成功。

## 边界

- 仅接受单个连通闭合流形三角壳；多个不连通壳（含内部空腔壳体）保守拒绝，不做布尔并/差或空腔嵌套判断。
- 全局反向或镜像网格按有符号体积绝对值处理，不强制要求三角形朝外。
- 未验证或排除自交、互相穿透或重叠壳体的几何正确性；这类输入不在本核心保证范围内。
- 精确坐标焊接不做容差合并；几乎重合但不完全相同的顶点不会焊接，可能因开放边被拒绝。
- 未使用顶点不参与积分与连通性判断，但仍校验坐标有限。

## 验证

按任务要求未在本地构建或运行测试，待 Codex 独立构建与数值核验。

便于复现的独立测试命令（在仓库根目录）：

```sh
c++ -std=c++20 -O2 -Wall -Wextra -I vtkext/private/module \
  scripts/TestMassProperties.cxx \
  vtkext/private/module/F3DMassProperties.cxx \
  -o validation/test-mass-properties && validation/test-mass-properties
```
