# f3d 工作项目

项目名称待定，正式工作目录为 `/home/myself/workspace/f3d`。目前基于 F3D 4.0.1 开发，命令和软件包暂沿用 `f3d-clip`，当前发布版本为 `4.0.1-5`。

提供 STEP 与 SolidWorks 模型浏览、中文部件树搜索、视口点选与树同步、隔离显示、任意方向剖面工具和距离、孔径、夹角和表面间距测量。SolidWorks 输入已内置原生 OpenSW 转换器（模式 A 显示网格直读 / 模式 B OpenSW+OCCT B-Rep 三角化），无需安装 FreeCAD。测量基于显示三角面，精确建模与配合编辑仍在 CAD 中完成。

## 下载

在 [GitHub Release](https://github.com/totrytakeoff/f3d/releases/tag/v4.0.1-clip5) 下载 x86_64 的 Arch 安装包、AUR 构建文件压缩包、Debian sid 安装包、AppImage 和 SHA-256 校验清单。AUR 压缩包内含 `PKGBUILD` 和 `.SRCINFO`。AppImage 使用 Debian sid 构建，运行取决于目标系统库的兼容性。

## 本机运行

```bash
cd /home/myself/workspace/f3d
./bin/stepview /absolute/path/model.step
./bin/swview /absolute/path/model.SLDASM
```

`H` 切换部件树，`D` 打开测量工具，`C` 开关剖面工具。树中单击选择，双击隔离/恢复。距离、圆孔、角度、平面关系与最小表面距离的操作见 [MEASUREMENT](docs/MEASUREMENT.md)，其余见 [USAGE](docs/USAGE.md)。

SW 原生支持已内置（不依赖 FreeCAD）：默认 `SWVIEW_MODE=auto`（优先模式 A 直读显示网格秒开，缺失显示网格的零件自动回退模式 B OpenSW+OCCT B-Rep）；可通过 `--mode=mesh` / `--mode=brep` 或 `SWVIEW_MODE` 显式指定。

SW 输入默认提取源颜色及材料信息并生成共享实例的 glTF；设置 `SWVIEW_SOURCE_APPEARANCE=0` 可关闭原始外观提取。范围与实际渲染结果见 [APPEARANCE](docs/APPEARANCE.md)。

## 构建与打包

本机已迁入完整源码、现有上游 Git 记录和 Claude 会话的功能改动。直接构建当前检出的源码，构建输出写入 `build/`。

```bash
BUILD_JOBS=4 ./scripts/build.sh
PKGDEST="$PWD/dist" makepkg -f --nodeps
```

构建脚本使用 Arch 的开发工具、VTK、OCCT 和 fmt 等依赖。FastFloat 与 gl2ps 的本机构建兼容处理保留在脚本中，必要时下载并解包到 `.deps/`。新运行库发布到 `payload/opt`，随后 `bin/f3d-clip` 即使用本次构建。

Debian 构建使用整个项目根目录作为上下文。

```bash
docker build --network host --build-arg BUILD_JOBS=4 \
  -f deb/Dockerfile -t f3d-workspace-deb .
mkdir -p dist
container=$(docker create f3d-workspace-deb)
docker cp "$container:/out/." dist/
docker rm "$container"
```

Debian 包使用 sid 环境构建，兼容范围由其实际 libc/VTK/OCCT 依赖决定。历史包与本轮包分别保存在 `dist/legacy/` 和 `dist/`，哈希见对应清单。

## 项目资料

- [项目现状](docs/PROJECT_STATUS.md)记录已完成能力、当前验证与后续事项。
- [迁移记录](docs/MIGRATION.md)记录来源、目录对应和版本基线。
- [开发约定](AGENTS.md)说明源码入口、构建产物和验证范围。
- [中文界面](docs/LOCALIZATION.md)说明汉化范围、字体依赖和脚本兼容性。
- [上游 README](docs/UPSTREAM_README.md)、[贡献指南](CONTRIBUTING.md)和 [AI 使用政策](AI_POLICY.md)保留在源码中。
- `docs/HANDOVER.md` 和 `docs/TAKEOVER.md` 保留历史交接内容，当前状态以本页及项目现状文档为准。

上游 F3D 采用 [BSD-3-Clause](LICENSE.md)，第三方许可见 [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES.md)。FreeCADOpenSW 的许可与交付位于其独立目录中。
