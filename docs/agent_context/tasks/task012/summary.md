---
task_id: task012
type: summary
status: implemented_pending_qa
from: coder
to: qa
revision: 0
requires_review: true
---
# 在 Windows 打包时检查解析圆边转换

## 改动范围

- `.github/workflows/build-windows.yml`
- 本记录。未修改 AGENTS.md、源代码、其他任务、项目状态、触发器权限或打包配置；按要求未运行构建、测试、actionlint 或提交。

## Windows 打包 CI 覆盖

在现有 `Assemble portable package` 步骤内沿用 `pwsh` 与已有 `swSmoke` 内嵌 Python，使用刚打好的便携包中的 `f3d-step-tess.exe`、嵌入式 Python、`f3d_sw_mesh.dll` 与 `f3d.exe`：

- **解析圆边序列化**：用包内 `f3d-step-tess.exe` 处理仓库自带的 `source\testing\measurements\pair.step` 输出 `pair-tess.bin`，明确检查进程退出码为 0、输出文件存在且长度非零。
- **双实体圆元数据**：在 `swSmoke` 中调用包内 `sw_convert.read_tess_bin` 读取上述二进制，要求恰好返回 2 个带顶点、索引和圆数据的实体；每个实体 4 个圆，每行 9 个浮点；小圆直径为 `10.246912`（容差 `1e-3`），大圆半径为 `10.0`（容差 `1e-3`），两半径向量等长且正交；每个实体 2 个小圆共享同一 X 轴心、Y 高度为 `0` 和 `4`、Z 为 `0`，两实体轴心间距为 `24`。
- **glTF 序列化与对应关系**：用真实 `sw_convert.GltfBuilder` 的 `add_mesh` / `add_node` / `write` 将上述两个实体写出为 `pair.gltf`（含同目录 `.bin`），重新读取 JSON 检查恰有 2 个 primitive，每个 `primitive.extras.f3dOcctCirclesV1` 与对应 body 的圆行完全一致。注意二进制缓冲区写为 `pair.bin`，与 `pair-tess.bin` 不冲突。
- **沿用投产 ctypes 检查**：保留原有 `convert_sw`、安装目录校验、`native_mesh_enabled()`（加载 `f3d_sw_mesh.dll`）以及 `tables_to_indexed_mesh` 结果断言。
- **无渲染读取 glTF**：用包内 `f3d.exe --no-render --save-statefile=pair.json pair.gltf` 加载生成的 glTF，检查退出码为 0 且状态文件 `files` 仅含一项、文件名为 `pair.gltf`，不依赖交互显示或 GPU。

测试仅使用仓库已提交的 `pair.step` 与合成夹具，不发布产物、不在 runner 加入私有样件。

## 未验证项

按要求未运行 actionlint、Linux 等价脚本、Windows 打包（win4）及 Wine 验收；跨平台 YAML 语法与包内实机行为由 Codex 在提交后独立验证。
