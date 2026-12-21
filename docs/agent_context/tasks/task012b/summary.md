# task012b 实现记录

## 修改范围

- `bin/swview`、`payload/usr/bin/swview`（保持同步）：`sync` 缓存键的 Python here-doc 接收第 5 个参数 `$tess`（即脚本实际选中的 `f3d-step-tess` 路径）。仅当 `mode` 为 `auto` 或 `brep` 且路径非空、是普通文件、可读取时，在哈希中加入明确分隔标记 `b"\0f3d-step-tess\0"` 和该文件完整字节；`mesh` 路径不加入任何 tess 信息，保持原有键。读取失败（`OSError`）静默跳过，不破坏纯显示转换；空字符串或目录不会按文件读取。路径通过独立参数引用，带空格/中文的路径不受影响；未新增子进程。
- `packaging/windows/f3d_clip_win.py`：`scene_key` 使用模块 `TESS` 路径，以与 Linux 相同的条件和分隔标记纳入 tess 字节；`mesh` 以及 `TESS` 为空/不存在/不可读/为目录时跳过，不阻断转换。文件锁、装配引用失效与输出路径语义未改。
- `scripts/test_sw_cache_key.py`（新增，仅依赖标准库）：使用临时目录和合成 SLDPRT 的轻量独立测试。
  - Windows：直接加载 `packaging/windows/f3d_clip_win.py` 的 `scene_key`，在临时副本上以同一路径、同大小不同内容的 tess 验证 `auto`/`brep` 键变化、`mesh` 键不变；并验证空字符串、不存在路径和目录路径不报错且不纳入 tess。
  - Linux：把 `bin/swview` 复制到含空格和中文的临时目录，使用临时 stub 转换器和临时 `f3d-step-tess` 执行 `--convert-only`，验证同一路径同大小不同 tess 内容使 `auto`/`brep` 重新转换、`mesh` 命中旧缓存，以及 tess 缺失时转换仍成功。非 Linux 或缺少 `flock`/`python3` 时跳过该部分。不改写真实工具和缓存。
- 本记录。未修改 `AGENTS.md`、项目状态或其他文件；未改转换器本身。

## 验证（由 Codex 执行）

- `python3 -B scripts/test_sw_cache_key.py`：可在 Linux 和 Windows 上运行，Windows 键测试无需构建。
- 真实样件冷启动、命中、并发、装配引用更新和应用内重载按计划由 Codex 独立验收。
- 本次按要求未运行构建或测试，未提交、未推送。
