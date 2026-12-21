---
task_id: task019
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 直接 STEP 的 OCCT 曲面间距
## Goal
将现有最小表面间距工具扩展到直接打开 STEP 的 OCCT 形体。只测两个命中对象的曲面边界最小间距，实体包含时按表面距离计算。保留已有网格回退并明确报告来源。
## Required Behavior
- 在 plugins/occt/module 中保留直接读取的形体与装配实例位置。每个实例持有轻量 TopoDS_Shape 引用，禁止生成磁盘 BRep 或按顶点复制形体。查看器核心不得新增 OCCT 链接依赖，不创建跨场景全局指针表。
- 建议以仅内存有效的私有 VTK 字段数组附带事件回调，依托 vtkObject 的观察者生命周期在插件内持有形体。插件和 renderer 共用私有请求数据结构。严禁从模型文件反序列化指针或对同名数组不安全强转。深拷贝丢失回调或插件未启用视为不支持。严防输入文件控制事件的任意派发。若有更简洁且插件隔离的方案可采用。
- 调用时进入 OCCT 插件，对两个对象全部面的 compound 用 BRepExtrema_DistShapeShape，在装配变换和 actor 世界矩阵正确组合后测量。拒绝奇异或不支持的仿射变换。检查有限、错误、支持状态，捕获 OCCT 异常。优先尝试直接 CAD，当无解析形体或计算失败时用原有三角面算法并明确回退原因。SW glTF 保持网格回退。不得将闭合体的包含误报为表面相交。
- 保留最短线段两端世界坐标，UI 和报告都标识 OCCT 曲面或显示网格，明确算法有容差。清空、换模式或下一次拾取后不留旧来源，考虑状态保存和回放。禁止每帧查询，不能改变导出几何、材料、可见性或树。
- 自动化脚本测试已知曲面间距，至少包含 testing/measurements/pair.step （两实例圆柱面）另加脚本替换 #20 坐标 (24.,0.,0.)→(24.,7.,0.)，用 cad_camera 与 measure_pick 300 400 / 500 470，预期 5.000 mm （旧网格5.095），并覆盖 glTF 网格回退。已有脚本全部通过。必要时补充几何 fixture，优先脚本生成。
## Verification
Codex 独立 Linux 构建，OCCT 命令对照，实际 GUI 拾取，网格回退与完整测量回归。
## Out Of Scope
不改公开库 API、SW 转换器、缓存、CAD 源文件、AGENTS.md。禁止自行构建、测试、提交。
## Documentation Requirements
写 docs/agent_context/tasks/task019/summary.md 并更新 docs/MEASUREMENT.md。
