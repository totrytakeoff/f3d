> 本文保留阶段交接记录。2026-12-10 已迁入正式工作区，当前源码、验证与待办见 [PROJECT_STATUS](PROJECT_STATUS.md)，目录对应见 [MIGRATION](MIGRATION.md)。

# f3d-clip 项目现状与交接文档

- 项目日期：2026-12-05（2026-12-10 更新：测量 + SolidWorks 一键打开）
- 上游版本：F3D v4.0.1（BSD-3-Clause）
- 平台：Arch Linux（VTK 9.7.2 / OpenCASCADE 7.9.3 / GCC 16.2.1 / CMake 4.5 / Ninja）
- 交付形态：本地 pacman 包 + 补丁 + 脚本文档

---

## 1. 背景与目标

最初需求是"给 FreeCAD 找一个能像 Glovius 一样快速打开、浏览 STEP 的插件"。调研结论：

1. FreeCAD 官方插件目录（173 个 addon）里**没有**这类插件；
2. FreeCAD 1.1 虽内置 F3D，但只用于 Start 页缩略图，不能交互浏览；
3. F3D 本身能打开 STEP，但缺少 剖面、点选、树搜索、测量；
4. F3D 是开源的，可以直接改。

因此项目目标改为：**在 F3D 上补齐浏览所需功能，形成可安装的本地增强版**。

---

## 2. 当前状态（一句话）

剖面（轴向 + 拖拽）、树搜索、点选同步高亮、相机特写、双击隔离、**两点测量**、**SolidWorks 一键打开（swview）** 均已实现；剩下的主要是解析缓存（秒开）和若干交互细节。

### 已完成并验证

| 功能 | 验证方式 |
|---|---|
| 轴向剖面 `--clip-axis/--clip-offset` | 离屏渲染对比截图 |
| 剖切平面拖拽控件 | 用户交互实测 |
| 树面板搜索框 | 离屏渲染确认控件存在；用户实测过滤 |
| 点选零件 → 树高亮 + 自动滚动 + 3D 橙色描边 + 特写 | `--interaction-test-play` 回放真实点击截图验证（含 EGA 大装配） |
| 双击树行隔离 / 再双击恢复 | 用户实测 |
| 中文名（GBK 转码 + CJK 字体） | 截图验证 |
| 两点测量（HUD、标记球、连线、距离/分量） | 离屏 + `measure_point` 脚本渲染；距离数值与手算一致 |
| SolidWorks 实体零件 → FCStd → f3d | 同步轮 5M32 齿 SLDPRT 实测渲染 |
| SolidWorks 纯网格装配体 → glTF → f3d | 装甲模块 SLDASM 实测：6 零件、中文名、树节点齐 |

### 未完成

| 项 | 说明 |
|---|---|
| 解析缓存（秒开） | 需要改 importer 架构，把 OCCT 结果序列化 |
| 任意角度剖面 | 目前只支持 X/Y/Z 轴向 |
| 逐零件可见性记忆 | 隔离恢复时全部显示，不恢复原状态 |
| 测量吸附（点/边/面中心） | 目前只取光标下可见表面点，无对象吸附 |
| SolidWorks 混合装配（实体+网格） | 目前按“有实体走 FCStd、无实体走 glTF”二选一 |

---

## 3. 交付物清单

```
f3d-clip/
├── f3d-clip-4.0.1-1-x86_64.pkg.tar.zst   # 5.2 MB，pacman -U 安装（Arch）
├── f3d-clip_4.0.1-1_amd64.deb            # 4.1 MB，apt install（Debian sid/forky）
├── deb/                                   # Debian 构建上下文（Dockerfile + pack.sh）
├── PKGBUILD                               # 打包脚本（payload 方式）
├── payload/                               # 包内容
│   ├── opt/f3d-clip/{bin,lib,share,include}
│   └── usr/bin/{f3d-clip,stepview,swview}
│   └── usr/share/f3d-clip/{transcode_step.py,sw_to_gltf.py}
├── patches/0001-f3d-4.0.1-clip-selection-hierarchy.patch   # 剖切/选择/树搜索
├── patches/0002-f3d-4.0.1-measurement.patch                # 两点测量
├── scripts/build.sh                       # 从零复现
├── docs/USAGE.md                          # 使用文档
└── docs/HANDOVER.md                       # 本文档
```

---

## 4. 改动说明

补丁 0001：13 个文件 / 666 行；补丁 0002：8 个文件 / 295 行。

### 4.1 选项与 CLI

| 文件 | 改动 |
|---|---|
| `library/options.json` | 新增 `render.clip.axis`（enum none/x/y/z）与 `render.clip.offset`（double，-1…1，步长 0.1） |
| `resources/cli-options.json` | 新增 `--clip-axis`、`--clip-offset`（帮助与补全） |
| `application/F3DOptionsTools.h` | CLI 名到选项名的映射 |
| `library/src/window_impl.cxx` | 每帧渲染调用 `renderer->SetClipFromOptions(axis, offset)` |

**关键设计**：`SetClipFromOptions` 记录上一次从选项推下来的值，值没变就忽略。这样用户拖拽控件改变内部偏移后，不会被每帧的旧选项值覆盖回去。

### 4.2 渲染层 `vtkF3DRenderer`

| 改动 | 说明 |
|---|---|
| `ApplyClipping()` | 按轴和偏移计算 `vtkPlane`，对所有 actor 的 mapper 设置 `vtkPlaneCollection` |
| `EnsureClipWidget()` | 懒创建 `vtkImplicitPlaneWidget2` + `vtkImplicitPlaneRepresentation` |
| `OnClipWidgetInteraction()` | 拖拽回调：从控件平面反算 offset 并重新裁剪 |
| `UpdateSelection(bool zoom)` | 查询 MetaImporter 的选中节点，收集子树内 actor，换橙色 + 加描边 actor + 可选相机推近 |
| `ZoomToActors()` | 沿当前视线方向把相机推到包围球合适距离 |

**踩坑记录**：

1. `vtkImplicitPlaneRepresentation` 必须先 `PlaceWidget(bounds)`（不是 `Place()`），否则控件不显示也不能拖。
2. 选中高亮不能只改 `vtkProperty` 颜色：STEP 材质/贴图会盖住颜色，且深色零件看不出来。改为"改色 + `vtkOutlineFilter` 橙色包围框"双保险。

### 4.3 选择状态 `vtkF3DMetaImporter`

- 新增 `SetSelectedNode(importerIndex, assemblyNodeId)` / `GetSelectedNode()`
- 新增 `ToggleIsolateSelection()`：先全部隐藏，再显示选中子树；再次调用恢复全部
- 依赖导入器写在 data assembly 上的 `flat_actor_id` 属性完成"节点 ↔ actor"映射（`vtkF3DGenericImporter::CreateActorForBlock` 写入）

### 4.4 拾取 `vtkF3DInteractorStyle`

- `OnLeftButtonDown` 记录按下位置
- `OnLeftButtonUp` 若位移 ≤5 px（视为点击而非旋转）则调用 `PickAndSelect`
- `PickAndSelect`：`vtkCellPicker` 射线求交取 actor 和精确交点 → 把渲染用的 coloring 克隆 actor 映射回原始 actor → 在导入器 actor 集合中查下标 → 遍历 data assembly 找 `flat_actor_id` 匹配节点 → 沿"单子节点 + 有 label"的父链上溯到树里真正显示的那一行 → `SetSelectedNode` → `UpdateSelection(true)`
- **踩坑（2026-12-10）**：`vtkPropPicker`（硬件拾取）在 F3D 自定义 render pass 下永远返回 null，真实鼠标点击也是；改用 `vtkCellPicker`。另外渲染的是 MetaImporter 的 coloring actor 克隆，指针与导入器 actor 集合里的原始 actor 不同，必须经 `GetColoringActorsAndMappers()` 映射回 `OriginalActor`，否则 `flat_actor_id = -1`，选中/测量都不触发。
- **踩坑（2026-12-10）**：`vtkF3DCollapseOnLoadVisitor` 会把"所有子节点未命名或与自身同名"的节点标成 `f3d_collapsed`，加载时默认折叠；glTF 装配的每个零件恰好是「有 label 的父节点 + 承载 `flat_actor_id` 的子节点」两层，于是选中子节点时树里根本没有这一行（父行折叠着），看起来就是"点了没同步"。修法是选中时上溯到那一行（见上），树面板再加一层兜底：若选中节点的祖先折叠着，就高亮该祖先行。

### 4.5 树面板 `vtkF3DImguiActor`

- 新增成员 `SceneHierarchyFilter[128]` 与顶部 `InputTextWithHint("Search...")`
- 过滤逻辑：对每个导入器的 data assembly 做 DFS，命中节点及其祖先保留（保留父级路径），节点名字大小写不敏感
- 复选框只负责可见性；名字改为 `Selectable`：
  - 单击 → 选中 + `UpdateSelection(true)`
  - 双击 → `ToggleIsolateSelection()`
- 选中行橙色高亮；若选中节点藏在折叠行下面（见 4.4 的 collapse 踩坑），高亮那个折叠行作为替身
- 3D 里点选零件后树自动滚动到对应行（`ImGui::SetScrollHereY(0.5f)`，仅当选中来自 3D 时触发，点树行本身不滚动）
- 选中行用橙色文字绘制

### 4.6 快捷键 `interactor_impl.cxx`

```cpp
C           -> cycle render.clip.axis
Bracketleft -> decrease render.clip.offset
Bracketright-> increase render.clip.offset
```

**踩坑**：绑定键名必须用 VTK KeySym（`bracketleft`/`bracketright`），字面 `[` `]` 永远匹配不上。另外 `H` 已被"场景树开关"占用，快捷键表是 `F1`。

### 4.7 测量（补丁 0002）

| 文件 | 改动 |
|---|---|
| `vtkF3DRenderer` | `SetMeasuring/GetMeasuring`、`AddMeasurePoint`、`ClearMeasurement`、`GetMeasureDistance/GetMeasurePoint`；标记球 + 管状连线 actor；`UpdateActors()` 里每帧把测量 actor 朝相机方向偏移 0.2% 包围盒对角线 |
| `vtkF3DInteractorStyle::PickAndSelect` | 测量模式下，命中模型 actor 后取 `vtkCellPicker::GetPickPosition`（射线精确交点）加入点，不再走选择/特写；同时把拾取改为 `vtkCellPicker` 并修正 coloring 克隆 actor → 原始 actor 的映射 |
| `interactor_impl` | 命令 `measure` / `measure_point x y z` / `measure_clear`，键 `D`（`M` 已被 metadata 占用），通知显示 ON/OFF |
| `vtkF3DUIActor` / `vtkF3DImguiActor` | 新增虚函数 `RenderMeasurement`，左下角 HUD：距离、dX/dY/dZ、操作提示 |

设计取舍：

- 用 `vtkCellPicker` 取表面点：射线与三角面求精确交点，精度优于深度缓冲反算；8.4M 三角面的整装点击约 140 ms，可接受。
- 标记球半径取包围盒对角线 0.8%，管半径 0.36%；每帧朝相机偏移 0.2% 对角线，避免球心在表面上时被埋一半。
- 第三次点击自动开始新一组；`D` 退出时清空。
- `measure_point` 用**模型坐标**下点，方便脚本出固定截图；glTF 文件经 Y-up 转换，脚本坐标要按导出后的坐标系给。

### 4.8 SolidWorks 一键打开（swview + OpenSW）

不在 f3d 补丁内，是包里的 shell 包装：

1. `swview` 找 FreeCADOpenSW 插件（`FREECAD_OPENSW_ADDON` 或默认路径），按文件 sha1 缓存到 `~/.cache/swview/`；
2. 后台 `freecad`（offscreen）跑插件自带的 `ImportJob.FCMacro`，`request.json → converted.FCStd`，转换结果里带 `result.json.summary`；
3. **实体路径**：summary 里有实体 → 直接 `f3d-clip converted.FCStd`（OCCT 读形状，精确几何）；
4. **纯网格路径**：0 solid + N mesh（老缓存用 FCStd 里 `Document.xml` 有没有 `Part::Feature`/`PartDesign::` 判断）→ `freecadcmd` 跑 `sw_to_gltf.py`：
   - 遍历 `App::Link` 的网格对象，把全局位姿烘进顶点；
   - FreeCAD 是 Z-up，glTF 按 Y-up 约定写：`(x,y,z) → (x,z,-y)`（f3d 打开后与 FCStd 直接打开方向一致，已用同步轮实体网格对照验证）；
   - 一个零件一个 node/mesh，中文名保留；
5. `f3d-clip` 带 `--scene-hierarchy` 和 Noto CJK 字体打开结果。

**踩坑**：

- FreeCAD 的 `getGlobalPlacement` 在 Link 上才有，普通对象用 `Placement`；
- `freecadcmd -c "<code>"` 里 `sys.argv` 不可靠（会带上 `-c`），helper 改用 `SWVIEW_GLTF_SRC/DST` 环境变量传路径；
- FreeCAD 会把 XDG 配置写进用户目录，转换/导出都用 job 临时 XDG 目录隔离；
- mesh-only 的 FCStd 用 f3d 直接打开是**空白**（OCCT 读不到网格），必须走 glTF。

---

## 5. 构建与复现

### 5.1 环境

- Arch Linux，`vtk 9.7.2`、`opencascade 7.9.3`、`cmake`、`ninja`、`gcc`、`patchelf`、`bsdtar`
- 需要 `gl2ps`（运行时；仓库有包，构建时本地解包即可）

### 5.2 两个 Arch 打包坑

1. **VTK 9.7.2 的 CMake 配置要求 `FastFloat ≥ 8.0`**，而仓库 `fast_float 9.0.0` 的版本文件按"主版本必须相同"判定为不兼容，导致 `FastFloat::fast_float` 目标缺失。
   解决：本地解包 fast_float，写一个跳过版本检查的 `FastFloatConfig.cmake` shim，`-DFastFloat_DIR=<shim>`。
2. **`libvtkRenderingGL2PSOpenGL2.so` 未链接 `gl2ps`**（Arch 打包问题），链接 f3d 时报 `gl2psTextOptColor` 未定义。
   解决：本地解包 `gl2ps`，配置时加
   `-DCMAKE_EXE_LINKER_FLAGS="-L<gl2ps>/usr/lib -lgl2ps -Wl,-rpath,<gl2ps>/usr/lib"`。

### 5.3 Debian 包（容器构建）

Arch 构建的二进制无法跨发行版使用（glibc 2.43、VTK 9.7、OCCT 7.9 soname 全都不匹配），因此 Debian 包是在 **Debian sid（forky）容器**里用发行版自带库重新编译的：

```bash
cd ~/f3d-clip/deb
docker build --network host -t f3d-clip-deb -f ctx/Dockerfile ctx
docker create --name tmp f3d-clip-deb
docker cp tmp:/out/f3d-clip_4.0.1-1_amd64.deb ~/f3d-clip/
docker rm tmp
```

容器内版本：VTK 9.6.2 / OCCT 7.9.2 / fmt 12 / glibc 2.43。

**Debian 打包坑**：Debian 把 OCCT 的 DRAW/Test 工具库拆成单独包（`libocct-draw-dev`、`libocct-ivtk-dev`），而 f3d 的链接行里带 `-lTKDraw -lTKXSDRAW...`；不装这两个包会以 `cannot find -lTKDraw` 失败。

**兼容范围**：生成的 `libf3d.so.4` 需要 `GLIBC_2.43`，因此只能运行在 Debian sid/forky 及之后的发行版；Debian 13（trixie，glibc 2.41）、Ubuntu 24.04/25.10 都无法加载。要覆盖 stable，需要在对应发行版（且 VTK ≥ 9.4 可得）里另行编译。

### 5.4 命令

见 `scripts/build.sh`，核心步骤：

```bash
git clone --depth 1 --branch v4.0.1 https://github.com/f3d-app/f3d
git apply patches/0001-f3d-4.0.1-clip-selection-hierarchy.patch
git apply patches/0002-f3d-4.0.1-measurement.patch

cmake -S f3d -B build -GNinja -DCMAKE_BUILD_TYPE=Release \
  -DF3D_PLUGIN_BUILD_OCCT=ON \
  -DF3D_MODULE_RAYTRACING=OFF -DF3D_MODULE_EXR=OFF -DF3D_MODULE_FFMPEG=OFF \
  -DFastFloat_DIR=<shim> \
  -DCMAKE_EXE_LINKER_FLAGS="-L<gl2ps>/usr/lib -lgl2ps -Wl,-rpath,<gl2ps>/usr/lib"

cmake --build build -j$(nproc)
```

安装到暂存目录并去掉构建机 rpath：

```bash
DESTDIR=$PWD/stage cmake --install build --prefix /opt/f3d-clip
patchelf --set-rpath '$ORIGIN/../lib' stage/opt/f3d-clip/bin/f3d
```

打包：

```bash
cd ~/f3d-clip && makepkg -f --nodeps
```

---

## 6. 测试记录

| 用例 | 命令/方法 | 结果 |
|---|---|---|
| 小模型裁切 | `--clip-axis z --clip-offset 0/0.5/-0.5 --output` | 三张图不同 → offset 生效 |
| 总装半剖 | `--clip-axis y --clip-offset 0` | 内部结构露出 |
| 树搜索框 | `--scene-hierarchy --output` | 顶部 "Search..." 存在 |
| 选中高亮/特写 | 开发期 hook 选中节点 0:11（大腿） | 橙色描边 + 相机推近 |
| 中文显示 | 转码后 + Noto CJK 字体 | 零件名正常 |
| deb 安装 | 干净 Debian sid 容器 `apt install ./f3d-clip.deb` | 依赖解析成功，`--version` 正常，STEP/IGES reader 已注册 |
| deb 离屏渲染 | 干净 sid 容器 + `xvfb-run f3d-clip test.step --output` | 成功输出 PNG（RENDER_OK） |
| 测量命令链 | `--command-script` 里 `measure` + 两个 `measure_point`，STL 盒 40×10×200 | HUD 显示 40.000，dX/dY/dZ 正确，标记球/连线落点正确 |
| 测量方向一致性 | 同步轮 FCStd 直接打开 vs 网格导出 glTF 打开 | 朝向一致（Y-up 转换验证） |
| swview 实体 | `swview 沈化改-同步轮5M32齿.SLDPRT` | 转换 + 渲染成功，树里有零件名 |
| swview 网格装配 | `swview 装甲模块.SLDASM` | 6 零件 glTF，中文树名正确 |

性能：

- 177 MB、2108 件总装：加载约 60 s，峰值内存 2.0 GB
- 8 MB 单件 STEP：2.77 s；同模型 FCStd：1.05 s

---

## 7. 已知问题

1. **点选同步依赖 `flat_actor_id`**：若某个导入器没有在节点上写该属性，点击选不中（当前 OCCT/STEP 正常）。测量不受影响——它只要求 actor 属于某个导入器的 actor 集合。
2. **拖拽控件只在交互窗口出现**，`--output` 离屏渲染不显示控件（裁剪本身有效）。
3. **剖面仅轴向**，normal 固定为 X/Y/Z。
4. **隔离恢复**会把所有节点设为可见，不保留用户之前的隐藏状态。
5. **字体**需显式传 `--font-file`；`~/.config/f3d/config.json` 实测不生效（路径未确认）。
6. 软件包与系统 `f3d` 并存，不冲突；想默认使用需自行 alias/软链。
7. **测量精度**取决于三角化精度（按包围盒对角线的 0.8% 弦高误差细分），没有顶点/边/面中心吸附。
8. **SW 装配体混合几何**（部分实体 + 部分网格）目前只会走其中一条路；`.slddrw` 不支持。
9. `swview` 首次转换耗时取决于模型（几秒到几十秒），之后走 sha1 缓存；SW 文件改动后缓存键变化会自动重转。

---

## 8. 后续路线（建议顺序）

1. **缓存加速**：首次打开后把 tessellation 存成 `.vtm/.vtp`（或转 FCStd/glTF），第二次秒开；SW 的 FCStd/glTF 缓存已有。
2. 测量增强：吸附（顶点/边/面中心）、点到面距离、多段测量。
3. 任意角度剖面：允许拖拽控件旋转 normal。
4. 隔离恢复记忆原始可见性。
5. 测量/剖面接口整理后，按上游风格拆成独立 PR（clip plane 与 selection 是通用需求，上游接受概率较高）。
6. 处理 `~/.config/f3d` 配置路径，让字体设置持久化。
7. SW 混合装配：实体与网格合并导出同一份 glTF（实体用 `Shape.tessellate`）。

---

## 9. 源码管理建议

- 当前源码曾位于 `/tmp/f3d-src`（临时目录，重启可能丢失）；**补丁已完整保存**，按 `scripts/build.sh` 可重建。
- 建议将 `~/f3d-clip` 纳入 git：
  - 提交 `patches/`、`docs/`、`scripts/`、`PKGBUILD`
  - `payload/` 与 `.pkg.tar.zst` 体积大，可用 `.gitignore` 排除或走 Release 附件
- 上游跟踪：F3D 每几个月发版，升级时重新 apply 补丁并检查冲突点：
  - `vtkF3DRenderer`（改动最大）
  - `vtkF3DImguiActor`（ImGui 层级面板）
  - `vtkF3DMetaImporter`（选择状态）
