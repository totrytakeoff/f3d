---
task_id: task006
type: summary
status: implemented
from: coder
to: reviewer
revision: 1
---

# 并行准备装配显示网格与零件外观

## 设计
- `sw_appearance.AppearanceCatalog.prefetch(progress=None, overlap=None)` 新增为上下文管理器，`prefetch_all` 保留原公共行为（内部使用 `overlap=False` 的同一实现）。
- 任务收集、唯一键、`chunksize=4`、进程数公式、串行阈值（`workers <= 1` 或任务少于 8）、打印文案与进度回调均沿用原 `prefetch_all`。
- 主线程在 `__enter__` 中创建 `ProcessPoolExecutor` 并调用 `map`，不创建后台线程、不嵌套并行。默认重叠模式下 `__exit__`（仅当 with 正常退出）按 `map` 原顺序写入 `catalog.records`，保持确定顺序与逐字节输出。
- `sw_convert._convert_assembly` 在 Mode A 根装配显示网格提取前进入 `catalog.prefetch(progress)`，使 `extract_container_meshes` 与外观 worker 重叠；子装配、引用零件与 B-Rep 阶段在结果收集完成后进行。
- 诊断开关：`SWVIEW_OVERLAP=0` 时 `__enter__` 同步提交并收集结果再执行 with 主体，恢复原来的“先外观、后网格”阶段顺序，便于 A/B 计时。
- 外观禁用、少量零件（<8）、空任务集走原串行路径且不创建进程池；B-Rep 模式在进入 B-Rep 分支前调用 `prefetch_all`。

## 错误、回退与取消
- with 主体（如根显示网格提取）抛出的模型错误：`__exit__` 不收集、不执行外观串行回退，只关闭进程池后原样传播，不会被外观回退吞掉或重跑。
- `__enter__` 提交阶段（创建池或 `map`）遇 `Exception`：关闭进程池后对任务执行串行回退；遇 `BaseException`（如 `KeyboardInterrupt`）：关闭进程池并原样抛出，不回退也不吞掉。
- 进程池结果迭代异常：匹配原行为，关闭进程池后对剩余任务执行串行回退；已收集的键由 `record` 跳过，不重复提取。结果迭代与进度回调分离，进度回调异常只关闭进程池并传播，不触发串行回退或重复提取。
- 进程池关闭统一为单次 `pool.shutdown(wait=True, cancel_futures=True)`：取消未启动任务并等待已运行任务收尾；不使用私有属性，也不做二次 shutdown。用户取消的进程树强杀仍由查看器外层进程组/Job Object 负责（POSIX worker 继承同一进程组）。

## 测试
`scripts/test_source_appearance.py` 新增无需私有样件的测试：重叠执行顺序与结果顺序、`overlap=False` 与 `SWVIEW_OVERLAP=0` 的先后顺序、主体模型错误传播且不回退、`__enter__` 提交遇 `BaseException` 关闭池并传播且不回退、worker 失败串行回退并关闭池、进度回调异常不触发串行回退且只关闭一次池、`prefetch_all` 公共行为与池关闭、空/少量任务不建池且确实按顺序执行串行提取。

## 限制
- 重叠仅覆盖根装配显示网格提取；子装配和引用零件网格在收集结果之后读取。
- 默认重叠模式下进度事件会与“解码显示网格”交错，输出文件内容不受影响；需要原进度顺序时使用 `SWVIEW_OVERLAP=0`。
- Python 层关闭只做到取消排队任务并等待已运行任务收尾；强杀运行中的 worker 依赖外层进程组/Job Object 取消路径。
