# f3d 项目工作约定

正式工作目录是当前仓库根目录 `/home/myself/workspace/f3d`，名称待定。命令和包名暂保留 `f3d-clip`。当前开发分支为 `development`。

先读 `README.md`、`docs/PROJECT_STATUS.md` 和 `docs/MIGRATION.md`。`docs/HANDOVER.md`、`docs/TAKEOVER.md` 与 `handoff/2026-12-10/` 是历史资料；结合当前文件验证其中的旧路径和结论。

## 源码与构建

- 当前根目录就是 F3D 源码。直接修改这里的源码并使用 `scripts/build.sh` 构建，避免继续改 `~/.cache/f3d-clip-build/f3d-src`。
- 上游基线是 `2770a5b90e89ea6939501810c8410386cc3f4fff`，Claude 功能导入提交是 `98e23b5`。历史补丁位于 `patches/`，当前源码已经包含这些功能。
- 本机构建：`BUILD_JOBS=4 ./scripts/build.sh`。运行 `./bin/f3d-clip`、`./bin/stepview` 或 `./bin/swview`。
- `build/`、`.deps/`、`payload/opt/`、`validation/` 和 `dist/` 是忽略的本地产物。`payload/usr/` 是需要提交的安装脚本和 helper。
- Debian 构建使用 `deb/Dockerfile`，以项目根目录作为上下文，编译当前源码。
- `bin/swview` 和 `payload/usr/bin/swview` 同步修改，分别覆盖免安装和系统安装入口。

## 现有约束与验证

- SW 转换由独立的 FreeCADOpenSW 提供，查看器本身处理显示几何。保留原始 CAD、实体与装配位姿；显示缓存不能取代可编辑文档。
- 当前两点测量使用显示三角面。精度、单位和交互验收以真实样件为准，不把截图通过等同于精确曲面测量通过。
- 影响选中的修改需验证视口点击、树中对应行、折叠祖先与自动滚动；影响导出的修改需检查装配位置及几何完整性。
- SW 缓存有同键文件锁，键包含转换代码与 CAD 元数据。修改缓存逻辑需验证冷启动、缓存命中、引用更新和并发调用。
- 迁移回归日志、截图和测量 fixture 在 `validation/migration/`，摘要及哈希在 `handoff/migration-validation.json`。这些验证有明确范围，尚无与 SolidWorks 的严格帧率对比。
- 遵守上游 `AI_POLICY.md`。本地修改与提交保持可追踪，向上游提交时如实披露 AI 参与。
