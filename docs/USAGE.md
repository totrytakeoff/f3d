# f3d-clip 使用文档

## 1. 这是什么

`f3d-clip` 是 [F3D](https://github.com/f3d-app/f3d) 4.0.1 的本地增强构建，面向 **快速查看 STEP/IGES 装配体**：

- 装配树 + 搜索
- 零件点选、高亮、特写、隔离
- 轴向剖面（可拖拽）
- 两点距离测量
- 一键打开 SolidWorks `.sldprt` / `.sldasm`（借助 FreeCAD + FreeCADOpenSW 转换）
- 渲染质量与 F3D 上游一致（PBR、阴影、地面反射、抗锯齿）

它作为独立查看器运行。FreeCADOpenSW 负责 SW 转换，FreeCAD 承担后续 CAD 编辑。

## 2. 安装

```bash
sudo pacman -U f3d-clip-4.0.1-2-x86_64.pkg.tar.zst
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

源码工作树提供原始外观试验：

```bash
SWVIEW_SOURCE_APPEARANCE=1 ./bin/swview 装配体.SLDASM \
  --hdri-ambient --ambient-occlusion --tone-mapping --anti-aliasing=fxaa
```

该模式提取体级原色、透明度和材料元数据，随 glTF 输出 `sw.appearance.json`。面级外观、实例覆盖与贴图尚未完整恢复，范围及样件结果见 [APPEARANCE](APPEARANCE.md)。

`swview` 做的事：

1. 用后台 FreeCAD（offscreen）+ 独立的 [FreeCADOpenSW](../../SW/FreeCADOpenSW/README.md) 把 SW 文件转成 FCStd，缓存在 `~/.cache/swview/`；
2. 实体单件直接交给 `f3d-clip`；
3. 装配体和纯网格单件经 `sw_to_gltf.py` 导出显示几何与全局位姿，再交给查看器。装配体包含实体时也走此分支，树中保留各零件条目。

主文件、装配目录内 CAD 文件元数据或转换器代码变化后会生成新几何缓存。显示 helper 或外观开关变化只重建场景缓存。同一几何键由文件锁保护，并发调用只转换一次。缓存命中后直接打开转换产物。

依赖：`freecad` 在 PATH 中，且装有 FreeCADOpenSW 插件
（`~/.local/share/FreeCAD/v1-1/Mod/FreeCADOpenSW`，或设置 `FREECAD_OPENSW_ADDON`）。
转换在后台运行，耗时取决于文件规模和转换器能读取的几何。大装配首次转换可能较久；诊断日志在缓存的 `<hash>.job/child.log` 中。

注意：`.slddrw` 工程图不支持；装配体若只有网格，测量/剖面仍可用，但没有精确曲面。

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
| 左键单击空白 | 取消选中 |

### 键盘

| 按键 | 功能 |
|---|---|
| `C` | 循环剖面：无 → X → Y → Z → 无 |
| `[` / `]` | 沿当前轴移动剖切面（步长 10%） |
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
- **单击**零件名：选中（橙色 + 3D 描边 + 特写）；在 3D 里点零件也会选中并滚动到对应树行
- **双击**零件名：单独显示该零件（隔离）；再双击同名行恢复全部

### 剖面拖拽

按 `C` 切到某个轴后，场景中出现**半透明剖切平面 + 手柄**：

- 鼠标拖动平面：实时剖切（类似 SolidWorks 的剖面视图）
- 拖拽时剖切位置会同步到偏移量，`[` `]` 可继续微调
- 剖面只支持 **X / Y / Z 轴向**，不支持任意角度平面

### 距离测量

按 `D` 进入测量模式（左下角出现 Measurement 面板）：

1. 左键单击模型表面 → 放置第一个点（橙色小球）；
2. 再单击第二处表面 → 两点之间画出橙色连线，面板显示：
   - `Distance`：两点空间直线距离
   - `dX / dY / dZ`：三个轴向分量
3. 第三次单击 → 清掉上一组，从新点开始；
4. 再按 `D` 退出测量并清除。

数值使用当前加载场景的坐标单位，HUD 提示 `model units (mm for CAD files)`。本项目的 SW 导出 helper 保留 FreeCAD 的毫米数值；其他输入仍需用已知尺寸确认尺度。测量点取自鼠标射线与显示三角面的交点，曲面细分、裁剪及遮挡边界上的结果需要结合模型检查。

脚本 / 命令行也能下点（`measure_point x y z` 用模型坐标），适合出固定截图：

```bash
f3d-clip 模型.step --scene-hierarchy \
  --command-script <(printf 'measure\nmeasure_point 10 20 30\nmeasure_point 40 20 30\n') \
  --output=/tmp/measure.png --resolution=1200,800
```

可用命令：`measure`（开关）、`measure_point x y z`、`measure_clear`。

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
