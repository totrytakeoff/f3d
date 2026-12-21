---
task_id: task005
type: plan
status: ready_for_implementation
from: planner
to: coder
revision: 0
requires_review: true
---
# 加速 SolidWorks 显示网格转换并保留纯 Python 回退
## Goal
EGA 冷转换 5.2–5.9 秒，首帧 6–7 秒。cProfile 显示 tables_to_indexed_mesh 处理约 350 万顶点和 257 万三角面的 Python 循环占用明显。原始 CAD、装配层级、位姿、外观及 glTF 所有输出须保持逐字节一致。将转换耗时实际降低，目标首帧接近 5 秒。
## Required Behavior
- 仅加速显示网格解码热点。考虑用 CMake 在 plugins/occt 与 f3d-step-tess 一同构建安装无第三方依赖的极小原生共享库。Linux 与 Windows 置于受信任的已安装工具目录，打包时自动包括。用 Python ctypes 以固定绝对路径加载（从脚本安装位置及项目结构推导，禁止从 CAD 目录、当前目录、PATH 或未验证的用户参数加载），只从可信应用目录加载。保持原纯 Python 路径，缺库、平台/版本不匹配时仍正常。提供测试用禁用开关，确认加速是否真正启用。不要引入新的依赖包。不要修改 OpenSW vendor。
- 保留 SW 米 Z-up 到 glTF 毫米 Y-up，double 精度边界、float 输出、顺序及奇偶绕序完好。按网格批量传递，避免逐顶点 ctypes。C++ 解析所有数据前校验每个偏移、输入和输出边界、整数溢出、截断与非有限值。只用对齐安全的读取，明确小端要求，不可用时回退。不得从异常长度直接分配海量内存。缓存键已有 sw_convert.py 内容，若单独更换原生库会改变语义则确保失效策略。
- 添加自动化与原 Python 路径逐值对比，包括不连续表、短条带、异常/越界、NaN、奇偶、随机多表。保留不依赖本机构建的既有测试。
## Verification
Codex 负责构建、实际加速有无对照、多轮计时、异常输入、真实装配全量文件哈希、冷暖缓存、并发和引用变化。性能未改善或几何不一致则返工。
## Out Of Scope
不改拾取和渲染、不替换原有显示缓存、不改无关文件、不提交推送、禁止读取私有样件、修改 AGENTS.md 或运行构建。
## Documentation Requirements
更新 docs/agent_context/tasks/task005/summary.md，写清适用路径、验证要求与风险。
