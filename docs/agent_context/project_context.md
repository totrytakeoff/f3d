---
type: project_context
status: active
updated_by: planner
---
# f3d-clip
基于 F3D 4.0.1 的跨平台 CAD 查看器。开发分支 development，先读根目录 AGENTS.md 及其要求的三份文档。C++20 / VTK / OCCT / ImGui，Python OpenSW。源码在仓库根目录。BUILD_JOBS=4 ./scripts/build.sh 生成 Linux 本地运行库，xvfb-run -a python3 -B scripts/test_sw_open.py 做导入回归。Windows 便携包通过独立分支构建。保留源 CAD、装配位姿和原材料，显示网格与解析曲面必须区分。Codex 负责规划、构建、验收和提交，Claude Code 负责实现、自动化测试和总结。避免修改已有 AGENTS.md 工作区差异。
