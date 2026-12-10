# f3d-clip 使用文档

## 1. 这是什么

`f3d-clip` 是 [F3D](https://github.com/f3d-app/f3d) 4.0.1 的本地增强构建，面向 **快速查看 STEP/IGES 装配体**：

- 装配树 + 搜索
- 零件点选、高亮、特写、隔离
- 任意方向剖面（中文面板、XYZ 位置、Yaw/Pitch/Roll 旋转、反向剖切、点击定位）
- 两点距离测量
- 一键打开 SolidWorks `.sldprt` / `.sldasm`（内置原生 OpenSW + OCCT，无需 FreeCAD）
- 渲染质量与 F3D 上游一致（PBR、阴影、地面反射、抗锯齿）

它作为独立查看器运行。FreeCADOpenSW 负责 SW 转换，FreeCAD 承担后续 CAD 编辑。

## 2. 安装

```bash
sudo pacman -U f3d-clip-4.0.1-3-x86_64.pkg.tar.zst
```

- 安装到 `/opt/f3d-clip`，命令为 `f3d-clip`、`stepview`、`swview`
- 本轮 Arch 包已附带 `gl2ps` 运行库；其余依赖由包管理器检查
- 不会覆盖系统的 `f3d`；想让它成为默认查看器，可自行 `alias f3d=f3d-clip` 或建符号链接

卸载：`sudo pacman -R f3d-clip`

## 3. 打开文件

```bash
f3d-clip 模型.step                      # 原始打开
f3d-clip 模型.step --scene-hierarchy    # 带装配树面板
stepview 模型.step                      # 推荐：自动处理 GBK→UTF-8 + 中文字体 + 树面板
```

`stepview` 会在 `~/.cache/stepview/` 缓存转码结果，同一文件第二次打开不再转码。

### 打开 SolidWorks 文件

```bash
swview 零件.SLDPRT
swview 装配体.SLDASM
```

源码工作树默认提取原始外观：

```bash
./bin/swview 装配体.SLDASM \
  --hdri-ambient --ambient-occlusion --tone-mapping --anti-aliasing=fxaa
```

设置 `SWVIEW_SOURCE_APPEARANCE=0` 可关闭。默认流程提取体级原色、透明度和材料元数据，随 glTF 输出 `sw.appearance.json`。面级外观、实例覆盖与贴图尚未完整恢复，范围及样件结果见 [APPEARANCE](APPEARANCE.md)。

`swview` 做的事（**零 FreeCAD 依赖**）：

1. 内置 `sw_convert.py` + `opensw_vendor` 直接读取 `.SLDPRT` / `.SLDASM` 装配层级与已校验的 `DisplayLists` 全局位姿；
2. 默认 `auto` 模式：优先用 **模式 A（`--mode=mesh`）** 直读 SW 内嵌显示网格，缺失显示网格的零件自动回退 **模式 B（`--mode=brep`）**，通过 OpenSW Parasolid→STEP + 内置 OCCT 三角化器 `f3d-step-tess` 生成几何；
3. 提取可关联的原始体级颜色、透明度和材料元数据，以 **共享网格实例化** 导出带完整装配层级的 glTF，并缓存在 `~/.cache/swview-native/`。

主文件、装配目录内 CAD 文件元数据、转换模式或外观开关变化后会生成新缓存；同键并发由文件锁保护，命中缓存直接秒开。

注意：`.slddrw` 工程图不支持；模式 A 基于显示三角网格，如需强制 B-Rep 重建可传 `--mode=brep`。

### 中文乱码的两个原因

1. **文件本身是 GBK**（SolidWorks 导出的 STEP 常见），F3D 按 UTF-8 读 → 乱码
   → `stepview` 自动转码（逐行尝试 UTF-8，失败则按 GB18030 解码后重编码）
2. **F3D 默认字体没有中文字形** → 显示成 `?`
   → 需要 `--font-file=/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc`
   → `stepview` 会自动找字体；手动运行时记得加这个参数

## 4. 界面与操作

### 鼠标

| 操作 | 功能 |
|---|---|
| 左键拖动 | 旋转 |
| 右键拖动 | 推拉（缩放） |
| 中键拖动 | 平移 |
| 滚轮 | 缩放 |
| **左键单击零件** | 选中：树上高亮并自动滚动到该行 + 橙色描边 + 相机特写 |
| **Ctrl + 左键单击** | 多选／取消多选多个零件 |
| **右键单击（视口或树行）** | 打开零件操作菜单：隐藏、孤立／恢复隔离前、特写、半透明、修改颜色与材质、显示全部 |
| 左键单击空白 | 取消选中 |

### 键盘

| 按键 | 功能 |
|---|---|
| `C` | 开关剖面及剖面工具面板 |
| `[` / `]` | 沿当前剖面法向微调位置（步长 5%） |
| `R` | 相机复位到全景 |
| `H` | 显示/隐藏装配树 |
| `D` | 测量模式开/关（见下）|
| `F1` | 快捷键表 |
| `E` | 边线显示开关 |
| `G` | 地面网格开关 |
| `X` | 坐标轴开关 |
| `Space` | 播放/暂停动画（有动画时） |

### 装配树

- 顶部 **Search...** 输入框：按零件名过滤，大小写不敏感，保留父级路径
- 每行前的复选框：显示/隐藏该子树
- **单击**零件名：选中（橙色 + 3D 描边 + 特写）；`Ctrl+单击` 可多选；在 3D 里点零件也会选中并滚动到对应树行
- **双击**零件名：孤立显示该零件（或当前多选）；再次双击**恢复隔离前的逐件可见性**
- **右键**任意行或 3D 视口中的零件：打开快捷菜单（隐藏、孤立/恢复、特写聚焦、设为半透明、修改颜色/透明度/金属度/粗糙度及恢复原材质、显示全部）
- 窗口顶部提供**极简常驻工具栏**：一键切换装配树、剖面、测量、边线、全部显示，以及前/右/俯/等轴/复位/正交视角

### 剖面工具

按 `C` 开关剖面并打开中文 **剖面工具** 面板：

- **显隐与内壁着色**：可分别开关「启用剖切」、「显示剖面平面」（半透明剖面与边框，无多余法向箭头）和「内壁着色」（深色区分剖切露出的实体内壁）
- **快捷方向与反向**：提供 `+X` / `-X` / `+Y` / `-Y` / `+Z` / `-Z` 快捷按钮、「反向剖切」和「重置居中」
- **位置与旋转**：支持「法向偏移」、`X / Y / Z` 位置滑条，以及 `偏航 Yaw` / `俯仰 Pitch` / `滚转 Roll` 角度滑条（`Ctrl+单击` 滑条可直接输入数值）
- **点击定位与视口拖拽**：默认开启「点击模型定位剖面」，左键单击模型表面可将剖面移动到点击位置的切面；需要时可勾选「拖拽视口平移剖面」，左键上下拖动沿法向平移剖面，取消勾选即恢复视角旋转
- `[` / `]` 快捷键可沿当前法向继续微调

### 测量工具

按 `D` 打开右侧测量面板，选择两点距离、三点角度、三点圆、圆边拟合、面平面关系或两对象最小表面距离。支持顶点吸附、替换点、撤销、历史结果、复制与单位换算。暂停或关闭面板保留结果，`Esc` 暂停、Backspace 撤销。

完整操作、计算范围、坐标和精度说明见 [MEASUREMENT](MEASUREMENT.md)。当前结果基于显示网格，圆边使用拟合，Face planes 使用局部三角面法向。实际 CAD 解析几何的精确测量仍需相应几何接口。

## 5. 命令行

```text
--clip-axis <none|x|y|z>   剖面轴，默认 none
--clip-offset <double>     剖面位置，-1…1（相对包围盒半宽），默认 0
--scene-hierarchy          显示装配树
--font-file <path>         指定 TTF/OTF/TTC 字体（中文必需）
--up <direction>           上方向，如 +Z
--output <file.png>        离屏渲染截图
--resolution <w,h>         输出分辨率
--command-script <file>    启动后执行的命令脚本（见“距离测量”）
```

示例：

```bash
# 半剖 + 截图
f3d-clip 模型.step --clip-axis y --clip-offset 0 --up=+Z \
  --output=/tmp/cut.png --resolution=1600,1000

# 带树和中文
f3d-clip 模型.step --scene-hierarchy --up=+Z \
  --font-file=/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc
```

## 6. 本轮验证与性能边界

迁移后的构建已打开主体框架的 20.4 MB STEP、SW 实体单件及网格单件，并转换渲染了 6 个零件、51,562 三角面的装甲模块。EGA 装配的点击回放已验证树定位和高亮，详情见 [PROJECT_STATUS](PROJECT_STATUS.md)。

首次转换、文件加载和旋转帧率是三个独立指标。本轮验证包含截图与交互回放，尚未记录可与 SolidWorks 严格对比的帧率。SW 缓存可以减少重复转换，glTF 加载可以复用已导出的显示三角面；具体收益需按同一模型测量。

## 7. 常见问题

**中文显示成 `?`**：没传 `--font-file`，或字体文件不存在。

**树里名字是乱码**：STEP 文件是 GBK 编码，用 `stepview` 或先转码。

**剖面拖拽手柄不出现**：确认按过 `C`（轴不是 none）；离屏 `--output` 渲染不显示控件，只有交互窗口才有。

**双击隔离后怎么恢复**：再双击同一个零件名恢复全部显示。目前恢复不会记住隔离前逐件隐藏的状态。

**打开 SW 装配体后树里没零件 / 空白**：装配体经 glTF 显示；先看终端的转换摘要、警告与导出错误，再检查 `~/.cache/swview/<hash>.job/child.log`。转换器未读出的几何无法由查看器补全。

**测量数值不对**：先确认单位和拾取位置。实体导出的细分参数为 `min(1.0, max(0.05, 包围盒对角线 × 0.008))` 毫米，不能将该参数视为测量误差保证。SW 原有显示网格的精度由源文件决定；精确曲面测量需在 CAD 中进行。
