# 加载、旋转与拾取基准

`scripts/benchmark_cad.py` 在隔离的临时缓存、配置和输出目录中调用 `bin/f3d-clip`
的显式 `benchmark_cad` 命令，采集模型加载后旋转渲染和像素网格拾取的原始 JSON 数据。
普通启动和交互不会触发该命令，不增加依赖或常规加载开销。

## 用法

```bash
xvfb-run -a python3 -B scripts/benchmark_cad.py testing/measurements/pair.step \
  --runs 3 --frames 60 --grid 8 --resolution 1600,1000

# 指定持久化输出目录，保存 trials.json、summary.json 和 logs/
python3 -B scripts/benchmark_cad.py model.SLDASM --output validation/benchmark \
  --runs 3 --frames 120 --grid 8 --sw-mode auto
```

常用参数：`--runs` 次数、`--frames` 计时帧数（1..240）、`--grid` 网格边长
（1..32）、`--warmup` 不计入的预热帧（0..30）、`--angle` 每帧旋转角度
（-90..90）、`--resolution`、`--timeout`（有限正数秒）、`--sw-mode`。未指定
`--output` 时结果 JSON 打印到标准输出，所有临时目录在结束或失败后清理。脚本只
读取输入 CAD，并校验运行前后 CAD 主文件（装配还包含引用零件）的大小、修改时间
和 SHA-256 未变化。

## 数据解释

- `trials[].benchmark.frames_ms`：命令脚本中逐帧调用 `Window.render()` 的 CPU
  `steady_clock` 墙钟毫秒原始序列。首帧渲染和预热帧不计入。每帧绕当前焦点旋转
  固定角度，结束后恢复原相机状态。`trials[].summary.render_fps_from_sum`、帧时间
  p50/p95 由脚本汇总。
- `startup_to_first_frame_ms`：从进程 `Popen` 启动到读取到
  `BENCHMARK_CAD_FIRST_FRAME` 日志行的近似时延，包含进程启动、加载/转换、首帧
  渲染及日志管道调度延迟，没有独立校准该误差。
- `benchmark.picking`：按像素网格对模型执行两次 `PickModelActor`。`cold` 首次
  拾取包含定位器缓存建立，`warm` 复用缓存。记录 `first_pick`、冷暖命中/未命中
  次数、每次耗时和命中世界坐标。未命中可能只是网格点落在背景区域。
- SolidWorks 输入：脚本先在独立缓存中用 `swview --convert-only` 分别计时冷转换
  和缓存命中转换。随后查看器试次从另一个空缓存开始，首个试次为 `sw_cold`，后续
  为 `sw_cache_hit`。缓存核对只比较 `swview-native/*.model/` 下的模型文件，
  验证 `sw.gltf` 与 `sw.bin` 非空、冷/暖路径与内容一致、命中试次未改动模型文件，
  忽略锁文件及共享的 Mesa/F3D 缓存（`cache_hit`、`cache_verified`）。
- `renderer_environment`：优先按行首匹配渲染窗口报告的 `OpenGL renderer string:`
  行（其次 `Renderer:` 行），忽略 GLX 扩展或 vendor 行。再按该行中的
  llvmpipe/softpipe/swrast 等关键字粗略区分软件与硬件渲染，无法识别时为
  `unknown`。不同渲染环境的帧时间不可直接比较。
- 限制：结果反映离屏批处理时 CPU 观测到的渲染调用耗时。桌面交互帧率和 GPU 执行时间需另测。
