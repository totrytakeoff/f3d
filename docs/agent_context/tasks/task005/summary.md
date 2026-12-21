# task005 实现记录

## 修改范围

- `plugins/occt/f3d_sw_mesh.cxx`（新增）：无第三方依赖的 C ABI 共享库，输出到受信任工具目录。
- `plugins/occt/CMakeLists.txt`：与 `f3d-step-tess` 一同构建并安装 `f3d-sw-mesh`（`libf3d_sw_mesh.so` / `f3d_sw_mesh.dll`）到 `CMAKE_INSTALL_BINDIR`。
- `payload/usr/share/f3d-clip/sw_convert.py`：新增可选原生解码路径，保留原纯 Python 实现作为回退。
- `bin/swview`、`payload/usr/bin/swview`（保持同步）：场景缓存键加入原生库内容。
- `packaging/windows/f3d_clip_win.py`：Windows 场景缓存键加入 `f3d_sw_mesh.dll` 内容。
- `.github/workflows/build-windows.yml`：便携包必需文件增加 `f3d_sw_mesh.dll`。
- `scripts/test_sw_mesh_native.py`（新增）：原生路径与纯 Python 参考实现的逐值对比测试。
- 本记录。未修改 `AGENTS.md`、其他任务记录、拾取/渲染、显示缓存或 OpenSW vendor；按要求未执行构建或测试。

## 原生库设计与安全边界

- 仅替换 `tables_to_indexed_mesh` 的显示网格解码热点。ABI 版本函数 `f3d_sw_mesh_abi_version()` 返回 `1`，Python 加载时校验版本。
- 每次 `tables_to_indexed_mesh` 将同一次调用的全部表批量传给原生库（表元数据和扁平条带长度数组各一次），不逐顶点/三角面调用 ctypes。
- 分为 `f3d_sw_mesh_measure` 和 `f3d_sw_mesh_fill` 两步：measure 只做边界与溢出校验并返回所需顶点 double 数和索引数；Python 按已验证的尺寸分配 `array("d")` / `array("I")`，fill 直接写入其缓冲区，没有额外大块中间缓冲，也不会按异常声明长度直接分配海量内存。
- 校验内容：
  - 所有描述符偏移不超过输入长度，`offset + 12 * count` 不超过输入长度，长度数组下标不越界；
  - 顶点总数、三角面数、索引数及输出容量使用 64 位检查，防止整数溢出，并限制顶点索引在 `uint32` 范围内；
  - 每个 `float32` 三分量都检查有限值，NaN/Inf 返回“非有限”状态；
  - 所有读取按小端逐字节拼装后 `memcpy` 到 `float`，不依赖对齐；明确要求 Python 侧小端和 `array("d")`/`array("I")` 项目宽度，否则回退。
- 语义与原 Python 一致：SW 米 Z-up 到 glTF 毫米 Y-up 的 `(1000*x, 1000*z, -1000*y)` 在 double 中计算；保留条带奇偶绕序；短条带、负长度、越界长度对 `cursor` 的推进规则与原实现一致；`count == 0` 的表跳过且不消耗条带；结果无索引时返回 `None`；遇到非有限顶点返回 `None`。
- 原生库校验失败（越界、截断、溢出、参数无法表示等）返回错误状态，Python 回退到原纯 Python 实现，保持畸形输入下的原有行为（包括原有异常）。运行库缺失、平台/ABI 不匹配、字节序或数组宽度不符时同样静默回退。

## Python 加载与开关

- 加载路径只从 `sw_convert.py` 自身安装位置推导固定绝对路径，且解析后必须仍位于推导出的可信根目录内：
  - Linux 开发树/安装：`<root>/opt/f3d-clip/bin/libf3d_sw_mesh.so`（开发树 root 为 `payload`，系统安装 root 为 `/`）；
  - Linux AppImage：`<AppDir>/usr/bin/libf3d_sw_mesh.so`（AppImage 将 `/opt/f3d-clip` 映射到 `usr`）；
  - Windows 便携包：`<root>/bin/f3d_sw_mesh.dll`（`sw_convert.py` 位于 `<root>/share/f3d-clip`）。
- 不从 CAD 文件目录、当前目录、`PATH` 或命令行/未验证用户参数加载；仅使用 `Path.resolve()` 后校验仍位于上述可信根目录。
- 测试用禁用开关：环境变量 `SWVIEW_NATIVE_MESH=0` 强制纯 Python 路径；`native_mesh_enabled()` 返回当前是否已加载并使用原生库。模块导入本身不加载 `ctypes` 或库，首次解码时才尝试加载。
- 缓存失效：`bin/swview`、`payload/usr/bin/swview` 和 `packaging/windows/f3d_clip_win.py` 的场景键在原有 `sw_convert.py`/`sw_appearance.py` 内容基础上加入存在的原生库文件内容；单独替换原生库也会使旧场景缓存失效。未发现其他需要同步修改的缓存键实现。

## 构建与打包

- CMake 目标在 `plugins/occt/CMakeLists.txt` 中与 `f3d-step-tess` 一起构建，使用 C++17、隐藏符号并仅导出 C ABI 符号；Linux 共享库安装到 `bin` 目录而不是 `lib`，Windows DLL 安装到 `bin`。
- `scripts/build.sh`、`deb/build.sh`、`packaging/aur/PKGBUILD`、AppImage 脚本均通过 CMake 安装或复制整个安装树，打包时会自动包含该文件；Windows 工作流通过 `cmake --install` 复制安装树并增加文件存在检查。
- `packaging/windows/f3d_clip_win.py` 的 `--convert-only` 与异步查看器转换共用 `sw_convert.py` 的推导逻辑，加载 `<root>/bin/f3d_sw_mesh.dll`。

## 自动化测试

`scripts/test_sw_mesh_native.py`：

- 测试内保留原纯 Python 实现的独立参考副本，逐位比较 `array("d").tobytes()` 与 `array("I").tobytes()`。
- 覆盖：简单/奇偶绕序条带、短条带、`length < 3` 和负数长度、不连续且未对齐的多表、多表混合随机数据（固定种子）、零顶点表、NaN/±Inf、越界偏移、截断数据、超大声明计数与超出 `int64` 的长度、负偏移、禁用开关、原生确实被调用而不是回退。
- 无本机构建时原生相关用例自动跳过，禁用开关和纯 Python 回退用例仍运行；既有 `scripts/test_sw_conversion.py` 等不依赖本机构建的测试未改动。
- 未执行该测试，需在构建后由 Codex 运行。

## 验证要求（由 Codex 执行）

1. Linux 本机构建后确认 `payload/opt/f3d-clip/bin/libf3d_sw_mesh.so` 存在，`native_mesh_enabled()` 为真，并运行 `python3 -B scripts/test_sw_mesh_native.py`；同时确认 `SWVIEW_NATIVE_MESH=0` 时确实走纯 Python。
2. 运行既有 `scripts/test_sw_conversion.py`（无需本机构建的路径仍应通过）。
3. 真实装配冷/暖转换对比：原生启用与禁用时 glTF、二进制网格、外观 JSON/TSV 全量逐字节一致；多轮计时确认转换耗时/首帧有实际改善。
4. 异常输入（上述测试矩阵及构造的大计数）不触发异常内存分配；原生拒绝时回退结果与纯 Python 一致。
5. 缓存验证：原生库内容变化导致场景键变化并重新转换；冷启动、命中、引用文件更新、并发调用行为不变。
6. Windows 构建确认 `bin/f3d_sw_mesh.dll` 被打包并实际被 `sw_convert.py` 加载；Linux AppImage/DEB 安装布局下加载路径正确。

## 风险与说明

- 原生库只处理显示网格解码，不介入拾取、渲染、B-Rep 路径或缓存结构；纯 Python 路径完整保留。
- 畸形表在原生校验失败时回退 Python，因此原有特殊/异常行为保持不变，但这类输入不会获得加速。
- C ABI 结构 `F3dSwTable` 固定为 4 个 `uint64`（偏移、顶点数、长度数组起始、长度数），Python 与 C++ 必须同步修改；ABI 版本号用于拒绝不匹配的旧/新库。
- 加载路径依赖安装布局（开发树 `payload/usr/share`、系统 `/usr/share`、AppImage `usr/share`、Windows `share/f3d-clip`）；若后续打包改变目录结构，需要同步更新 `_native_mesh_library_path` 与 `swview` 的缓存键推导。
- 缓存键加入原生库字节会在库升级时使旧缓存整体失效（符合语义变化后的失效要求），代价是升级后首次转换重新生成一次。
- 未在本机编译/运行，C++ 编译选项、Windows MSVC 导出及真实样件加速幅度需由 Codex 构建 QA 确认。

## 复审修改（2026-12-21）

- `payload/usr/share/f3d-clip/sw_convert.py`：`import ctypes` 移入原生库加载的异常保护范围，缺少 `ctypes`（如 `sys.modules["ctypes"] = None` 导致 `ImportError`）或底层扩展加载/接口异常时 `native_mesh_enabled()` 返回 `False`，解码回退纯 Python；`_tables_to_indexed_mesh_native` 中的 `import ctypes` 同样捕获 `ImportError` 并回退。
- `bin/swview` 与 `payload/usr/bin/swview`（保持完全一致）：新增的原生库内容读取包在 `OSError` 保护内，路径不可读时跳过哈希更新，不阻止纯 Python 转换。
- `packaging/windows/f3d_clip_win.py`：`f3d_sw_mesh.dll` 哈希读取同样捕获 `OSError`，库文件不可读时不阻断转换。
- `scripts/test_sw_mesh_native.py`：删除复制的纯 Python 参考实现，直接以 `sw_convert._tables_to_indexed_mesh_python` 对照；新增 7 顶点两条带 `[4, 3]` 的期望索引 `[0,1,2,1,3,2,4,5,6]` 回归测试（纯 Python 与默认/原生路径均验证），以及强制 `sys.modules["ctypes"] = None` 时 `native_mesh_enabled()` 为假并回退纯 Python 的测试。
- `.github/workflows/build-windows.yml`：已检查安装布局（`cmake --install` 到 `install/bin`，打包后为 `<root>/bin/f3d_sw_mesh.dll`；嵌入 Python 的 `python312._pth` 追加 `..\share\f3d-clip`，`sw_convert.py` 位于 `<root>/share/f3d-clip`）。原有嵌入 Python 包内转换 smoke 改为同时断言导入的是安装目录中的 `sw_convert`、`native_mesh_enabled()` 为真，并用 7 顶点 `[4, 3]` 样例校验输出索引 `[0,1,2,1,3,2,4,5,6]` 与 21 个顶点坐标分量，不再只检查 DLL 存在。
- 其余生产代码未改动；本次未运行测试或构建，未提交、未推送。
