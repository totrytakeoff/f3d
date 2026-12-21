---
task_id: task003
type: summary
status: ready_for_review
from: coder
to: reviewer
---
# task003 实现摘要

## 改动文件

- `library/src/interactor_impl.cxx`：新增仅显式调用的 `benchmark_cad [frames [grid [warmup [angle_deg]]]]` 命令。
  - 参数校验与上限：frames 1..240、grid 1..32、warmup 0..30、angle -90..90，整数需为整数；
    无渲染器、无模型数据（importer actor/cell 为 0）、窗口尺寸非法或渲染窗口/相机缺失时失败并不输出结果行。
  - 使用现有 `measurementRenderer`、`Window`、`PickModelActor`：先渲染首帧并输出
    `BENCHMARK_CAD_FIRST_FRAME` 标志；预热帧不计入；随后按确定角度逐帧旋转 render，
    记录 `steady_clock` 墙钟毫秒序列；结束后恢复相机位置、焦点、视上、视角、平行缩放、
    裁剪范围、窗口中心和投影模式。
  - 恢复相机后对像素网格做冷/暖两轮 `PickModelActor`，记录首拾取、冷暖命中/未命中、
    每次耗时和命中坐标。
  - 输出单行 `BENCHMARK_CAD {json}`（schema `benchmark_cad_v1`），含帧序列、拾取、窗口尺寸、
    渲染窗口类名和 `ReportCapabilities()` 摘要。
- `scripts/benchmark_cad.py`：隔离临时缓存/配置/输出目录运行，支持分辨率、次数、帧数、
  网格、预热、角度、超时与 SW 转换模式；SolidWorks 在独立缓存中分别计时
  `swview --convert-only` 冷/缓存命中转换并校验缓存，再在另一空缓存运行查看器冷/命中
  试次；缓存核对只比较 `swview-native/*.model/` 下的模型文件，验证 `sw.gltf` 和
  `sw.bin` 非空且冷暖一致，不把锁文件或共享 Mesa/F3D 缓存算作变化；校验输入 CAD 哈希
  与元数据；汇总 FPS、p50/p95；校验 `--timeout` 为有限正数；超时杀进程组并清理临时
  目录；记录硬件与软件渲染环境信息和数据限制说明。已移除可覆盖输入或改变脚本语义的
  `--extra-arg`。
- `docs/BENCHMARK.md`：简明用法与数据解释，记录 SW 缓存核对范围和 `--timeout` 约束。

## 未做与待验证

按约定未运行构建或测试，未提交、未推送、未读取私有样件、未改 AGENTS.md 或其他任务。
待 Codex 构建并验证 `pair.step`、单零件、真实 EGA 装配、错误输入及原有测量回归。
