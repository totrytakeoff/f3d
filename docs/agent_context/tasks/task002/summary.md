---
task_id: task002
type: summary
status: awaiting_review
from: coder
to: reviewer
revision: 2
---
# 直接启动 SolidWorks 时先显示窗口

## 改动

### 1. `application/F3DStarter.cxx`
- 新增 `AllowInitialAsyncSw`：启动时仅在真实交互式 GUI（非 `--no-render`、无 `--output`/`--output-video`/`--reference`、无命令脚本、交互回放、`--save-statefile`/`--load-statefile`、非 bindings 列表且窗口非 offscreen）才让初始文件组走现有异步 SW 转换流程。其余离线、脚本、回放和状态文件入口保持原有同步转换语义。
- `LoadFileGroup` 在计算相对组索引前取消旧请求；尚无模型时取消请求会记录对应组索引，使空窗口取消后 F5 重试、上下切换和退出都作用于正确文件组。初始转换失败也保留该组可重试。
- 复用 task001 的转换子进程、缓存锁、进度 UI、取消、原路径记录与 F5 重载，不另起窗口。

### 2. 启动脚本
- `bin/swview`、`payload/usr/bin/swview`（保持同步一致）：交互启动不再预先同步转换，而是校验参数/文件后以原始 CAD 路径和 `--scene-hierarchy`（含字体）交给查看器；把解析后的 `--mode` 和原始外观开关导出给查看器转换子进程，并设置 `F3D_SWVIEW_ACTIVE=1`。`--convert-only` 原样同步转换并输出 glTF 路径；`--version`、`--help`、列表类等查看器在加载前退出的参数保留原先同步转换/预热缓存路径；参数错误与 `.slddrw` 提示不变。
- `bin/f3d-clip`、`payload/usr/bin/f3d-clip`：保留预设的 `F3D_CLIP_SWVIEW`（便于测试转换包装与外部配置），未设置时仍指向同目录 `swview`；payload 入口在 `F3D_SWVIEW_ACTIVE=1` 时跳过再次分发，防止 `f3d-clip -> swview -> f3d-clip` 递归启动。
- `packaging/windows/f3d_clip_win.py`：交互式 SW 启动把原始路径、`--scene-hierarchy`、模式和外观环境变量交给查看器，由 C++ 决定交互/离线；`--version` 等提前退出参数、`--convert-only` 仍同步转换。STEP 路径不变。

### 3. 测试 `scripts/test_sw_async.py`
- 新增四种 Linux 入口（`bin/swview`、`bin/f3d-clip`、`payload/usr/bin/swview`、`payload/usr/bin/f3d-clip`）的合成 Xvfb 流程：慢转换时窗口先出现并显示转换标题、Esc 取消后无残留子进程且窗口仍可用、空窗口 F5 重试成功、标题不显示 `sw.gltf`、保存的状态文件保留原始 CAD 绝对路径、F5 重载复用原路径与缓存；并断言转换子进程参数均为 `--convert-only`。
- 新增空窗口取消后退出、取消后上下键切换到下一文件组、启动参数错误/`.slddrw`/`--version` 预热缓存与只读校验、payload 分发无递归及模式/外观环境传递、Windows `f3d_clip_win.py` 交互参数与提前退出同步转换的单元测试。

### 4. 文档
- 更新 `README.md`、`docs/USAGE.md`、`docs/PROJECT_STATUS.md`、`packaging/windows/README-WINDOWS.txt`，说明直接启动先显示窗口走异步流程，以及保留的同步确定性入口。

## 复审返工（revision 1）
- `application/F3DStarter.cxx`：`LoadRelativeFileGroup` 仅在 `LoadedFiles` 非空时保存并恢复相机；空场景首次加载（含取消后 F5）不再还原空窗口占位相机，自动取景；已有模型刷新仍保留当前相机。
- `packaging/windows/f3d_clip_win.py`：`parse_sw_args` 可识别文件名前后的 `--mode=`，文件前的其他选项（如 `--resolution=720,480`）保留并传给查看器，其余参数顺序不变；继续保留 `--convert-only`、早退参数同步转换和既有错误校验。
- `scripts/test_sw_async.py`：
  - 状态文件隔离到临时目录（`XDG_CONFIG_HOME`，四个 Linux 启动入口显式指定临时目录内 `--statefile-filename`），读取时把相对文件路径按状态文件父目录解析。
  - 新增相机回归：对比取消后 F5 与直接首次加载的保存相机，确认自动取景；滚轮改变相机后再 F5，确认已有模型保留相机。
  - Windows 启动器单元测试覆盖 `--mode=` 前后位置、前置查看器选项、早退参数、`--convert-only` 及非法参数。
- 检查 `validation/cc/startup-async1.log`：当前文件内容为 `SW async startup/cancel/replace/failure/success/exit passed`，未包含失败输出；上述相机与参数修复按复审意见完成。

## 复审返工（revision 2）
- `scripts/test_sw_async.py`（仅测试文件，未改生产代码）：
  - `test_windows_launcher_args`：`validation/cc/startup-async2.log` 报 `expected SystemExit for [], None`，因无参数启动应正常打开空查看器窗口。将非法参数表中的 `([], None)` 改为 `(["--convert-only"], None)`（`--convert-only` 缺文件仍触发 `SystemExit`），并新增 `invoke([]) == 0` 的正向断言：无转换、`run_viewer` 仅收到一次空参数 `[]`。
  - 删除未使用的 `import contextlib`（保留实际使用的 `io`）。
  - 环境隔离：`saved_env` 增加 `SWVIEW_PROGRESS`，每次 `invoke` 前清除该变量，避免 `--convert-only` 内部写入 `SWVIEW_PROGRESS=pipe` 影响后续用例，并在 `finally` 恢复原值。
- 按分工未运行测试、未提交，其他回归由 Codex 执行。

## 验证
- 按分工未运行构建、未运行测试、未提交、未推送。
- 需 Codex 执行：`BUILD_JOBS=4 ./scripts/build.sh`、`xvfb-run -a python3 -B scripts/test_sw_async.py`、`xvfb-run -a python3 -B scripts/test_sw_open.py`、`scripts/test_sw_conversion.py`、真实样件直接启动/取消/F5 验收及 Windows 后续打包检查。

## 未测风险
- C++ 初始异步改动尚未编译；`AllowInitialAsyncSw` 的交互判定需在真实构建上确认不改变离线渲染、`--no-render`、状态文件、命令脚本、交互回放行为。
- 新增 GUI 用例尚未运行；Windows 仅做了参数分支单元级检查，未做实际 Windows 构建与桌面验收。
- 保留 `F3D_CLIP_SWVIEW` 外部覆盖后，用户若设置了过期环境变量会优先使用该值；未设置时行为与原入口一致。
- payload `f3d-clip` 仍只在首个参数为 SW/STEP 时转发，选项在前时由查看器直接处理（C++ 异步 SW 路径可用，STEP 编码规范化不经 `stepview`，与既有行为一致）。
