# f3d 工作项目

项目名称待定，正式工作目录为 `/home/myself/workspace/f3d`。目前基于 F3D 4.0.1 开发，命令和软件包暂沿用 `f3d-clip`，当前包修订为 `4.0.1-6`。

提供 STEP 与 SolidWorks 模型浏览、中文部件树搜索、视口点选与树同步、隔离显示、任意方向剖面工具和距离、孔径、夹角和表面间距测量。SolidWorks 输入已内置原生 OpenSW 转换器（模式 A 显示网格直读 / 模式 B OpenSW+OCCT B-Rep 三角化），无需安装 FreeCAD。开发版对 OCCT 读取的完整圆边支持解析直径和中心距。Linux 开发版静态 OCCT 构建在 SW 模式 B 可保留完整导出的 OCCT BRep，用 `./bin/swview --mode=brep 零件或装配路径` 打开；仅从标准本机 `swview-native` 缓存读取，显示网格、LocalBodies、部分转换、单体超 16 MiB 或总量超 64 MiB 时不带实体。单独打开一个 SW 原件后，可在「打开」按钮旁切换 auto/brep（命令 `sw_mode auto` 或 `sw_mode brep`）；按钮表示请求策略，实体可能回退。F5 沿用本次会话对该文件的选择，新文件仍用启动默认，Esc 可取消。最小表面距离在带可用 OCCT 形体的模型上优先使用 OCCT 曲面，缺少实体或计算失败时回退显示网格；SW BRep 的实体干涉需要两个闭合实体。该 SW BRep 结果不保证与原始 SolidWorks 一致。精确建模与配合编辑仍在 CAD 中完成。

开发分支优化了大装配转换内存占用，增加转换进度显示和两种旧版 OLE 单实体零件的读取支持，适用范围和测试结果见 [项目现状](docs/PROJECT_STATUS.md)。这些改动尚未包含在下方发布包中。[Windows 4.0.1-7-win6 便携测试包](https://github.com/totrytakeoff/f3d/actions/runs/50832580607/artifacts/17452182531) 支持窗口内打开 SW、后台转换、取消重试、解析圆心吸附、物料清单、选中零件的质量估算、STEP 曲面间距与实体干涉检查；win6 不含本次 Linux 开发版的 SW 模式 B 实体保留功能。另见[构建记录](https://github.com/totrytakeoff/f3d/actions/runs/50832580607)。

开发版可点击「清单」查看、筛选并导出 SolidWorks [装配物料清单](docs/BOM.md)。选中单件后点击「属性」，可以[估算体积、质心、质量和惯量](docs/MASS_PROPERTIES.md)。所选零件对应一个具有刚性位姿的有效 OCCT 闭合实体时，STEP 和支持的 SW 模型优先按实体积分；其他情况回退原显示网格估算。质量和惯量需要手填均匀密度。直接打开 STEP，或在 Linux 开发版静态 OCCT 构建的模式 B 中保留两个闭合实体的 SW 模型上，按住 Ctrl 加选第二个实体，在「属性」中点击「检查实体干涉」可查看交集体积。

## 下载

[GitHub Release](https://github.com/totrytakeoff/f3d/releases/tag/v4.0.1-clip6) 提供 x86_64 的 Ubuntu DEB、AppImage、Arch 安装包、AUR 构建文件和 SHA-256 校验清单。

Ubuntu 22.04、24.04、26.04 可以使用同一份 DEB，由 apt 自动安装系统依赖。

```bash
sudo apt install ./f3d-clip_4.0.1-6_amd64.deb
f3d-clip
```

同一份 AppImage 可在这三个版本上免安装启动。文件自带 Python 和 CAD 运行库，启动时自动解包，无需安装 FUSE。

```bash
chmod +x ./f3d-clip-4.0.1-6-x86_64.AppImage
./f3d-clip-4.0.1-6-x86_64.AppImage
```

两种入口都可以在命令末尾传入一个 STEP 或 SolidWorks 文件路径。

## 本机运行

开发版可直接启动 `./bin/f3d-clip`，点击顶部“打开”、按 `Ctrl+O` 或把 `.SLDPRT` / `.SLDASM` 拖进窗口。无需预先转换或指定启动参数。从命令行或系统直接打开 SW 文件时，窗口先出现并在窗口内后台转换，可查看进度、按 Esc 取消或按 F5 重试。转换失败或取消时保持当前窗口可用。

```bash
cd /home/myself/workspace/f3d
./bin/stepview /absolute/path/model.step
./bin/swview /absolute/path/model.SLDASM
```

`H` 切换部件树，`D` 打开测量工具，`C` 开关剖面工具。树中单击选择，双击隔离/恢复。距离、圆孔、角度、平面关系与最小表面距离的操作见 [MEASUREMENT](docs/MEASUREMENT.md)，其余见 [USAGE](docs/USAGE.md)。

SW 原生支持已内置（不依赖 FreeCAD）：默认 `SWVIEW_MODE=auto`（优先模式 A 直读显示网格秒开，缺失显示网格的零件自动回退模式 B OpenSW+OCCT B-Rep）；可通过 `--mode=mesh` / `--mode=brep` 或 `SWVIEW_MODE` 显式指定。

Linux 开发版大装配交互降载默认关闭，可用 `F3D_CAD_LOD=1 ./bin/f3d-clip` 试用：全景旋转、平移或缩放期间暂略投影包围盒不足 8 像素的小件，松开后恢复，放大近看时不启用。另可选 `F3D_CAD_INSTANCING=1` 合并绘制至少 8 个几何和材质一致的可见不透明三角网格实例。拾取、导出和测量仍使用原物体。视锥剔除或交互降载生效时恢复普通绘制，剖切和带贴图的物体也沿用普通绘制。

开发版在「剖面」面板新增「测量截面」（命令 `clip_measure [1|2]`），标明来源为显示网格，输出净面积（mm²）、含孔周长（mm）及逐环 JSON；重叠按可见实例累加，双平面各自测量完整截面，不完整截面会给出提示，单位未知时需先设置 `measure_units mm`。测量面板新增默认关闭的「吸附解析边与端点」（`measure_snap_feature on|off`），适用于有 OCCT 形体的 STEP 及保留实体的 SW，范围、优先级与回退见 [MEASUREMENT](docs/MEASUREMENT.md)。

SW 输入默认提取源颜色及材料信息并生成共享实例的 glTF；设置 `SWVIEW_SOURCE_APPEARANCE=0` 可关闭原始外观提取。范围与实际渲染结果见 [APPEARANCE](docs/APPEARANCE.md)。

## 构建与打包

本机已迁入完整源码、现有上游 Git 记录和 Claude 会话的功能改动。直接构建当前检出的源码，构建输出写入 `build/`。

```bash
BUILD_JOBS=4 ./scripts/build.sh
PKGDEST="$PWD/dist" makepkg -f --nodeps
```

构建脚本使用 Arch 的开发工具、VTK、OCCT 和 fmt 等依赖。FastFloat 与 gl2ps 的本机构建兼容处理保留在脚本中，必要时下载并解包到 `.deps/`。新运行库发布到 `payload/opt`，随后 `bin/f3d-clip` 即使用本次构建。

Ubuntu 构建使用 22.04 容器和锁定的编译工具链、VTK、OpenCASCADE，以整个项目根目录作为上下文。

```bash
docker build --network host --build-arg BUILD_JOBS=4 \
  -f deb/Dockerfile -t f3d-workspace-deb .
mkdir -p dist
container=$(docker create f3d-workspace-deb)
docker cp "$container:/out/." dist/
docker rm "$container"
```

开发版的 Arch 与 DEB 安装包包含桌面入口及 freedesktop STEP/STP/SLDPRT/SLDASM 缩略图助手：文件管理器需支持缩略图并允许预览，不会修改用户默认应用。AppImage 仅携带 desktop 元数据，不附带缩略图集成，无需手工安装桌面文件。

GitHub Actions 从同一份构建产物生成 DEB 和 AppImage。两个包分别在三套 Ubuntu 容器中通过基本安装与渲染检查后，发布工作流才会上传附件。历史包保存在 `dist/legacy/`，本轮产物和校验清单保存在 `dist/4.0.1-6/`。

## 项目资料

- [项目现状](docs/PROJECT_STATUS.md)记录已完成能力、当前验证与后续事项。
- [迁移记录](docs/MIGRATION.md)记录来源、目录对应和版本基线。
- [开发约定](AGENTS.md)说明源码入口、构建产物和验证范围。
- [中文界面](docs/LOCALIZATION.md)说明汉化范围、字体依赖和脚本兼容性。
- [上游 README](docs/UPSTREAM_README.md)、[贡献指南](CONTRIBUTING.md)和 [AI 使用政策](AI_POLICY.md)保留在源码中。
- `docs/HANDOVER.md` 和 `docs/TAKEOVER.md` 保留历史交接内容，当前状态以本页及项目现状文档为准。

上游 F3D 采用 [BSD-3-Clause](LICENSE.md)，第三方许可见 [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES.md)。FreeCADOpenSW 的许可与交付位于其独立目录中。
