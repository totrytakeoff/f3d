> 本文保留阶段交接记录。2026-12-10 已迁入正式工作区，当前源码、验证与待办见 [PROJECT_STATUS](PROJECT_STATUS.md)，目录对应见 [MIGRATION](MIGRATION.md)。

# f3d-clip 开发接管记录

接管日期为 2026-12-10。接续 Claude Code 会话「FreeCAD STEP 快速预览插件」，会话 ID 为 `8188ed01-d6b0-4816-a91d-33f1c09244df`，其早期历史在 `5a0da35b-caaa-453c-976b-dbd38c722b3d` 中。

本次接管由 Codex 基于 GPT-6.1 完成文档核对、源码差异快照和已有二进制的测量冒烟验证。源码快照来自用户本机既有开发状态，其中包含 Claude 会话的改动。

## 开发目标与当前结果

项目目标是形成可快速打开 STEP 和 SolidWorks 的 Linux CAD 浏览器，提供中文部件树、查找、点选、隔离、剖切及测量。当前基于 F3D 4.0.1、VTK 和 OCCT，在独立窗口内工作。

FreeCADOpenSW 已整理成独立的 0.1.1 转换器交付，支持生成可编辑基础实体、实例层级和混合显示网格。FreeCAD 完整大装配的 CPU 显示性能仍有明显限制。后续浏览功能在本目录推进；编辑、配合及回写的跨软件联动仍待实现。

| 项目 | 接管时核对结果 |
|---|---|
| 剖切、树搜索、点选高亮、隔离 | 已有 C++ 补丁与历史交互验收 |
| 两点测量 | 已加入补丁 0002，当前 payload 二进制通过 40 单位距离脚本冒烟验证 |
| SolidWorks 单件 | `swview` 调 OpenSW worker，支持的实体单件交给 FCStd reader |
| SolidWorks 装配 | 当前脚本统一导出逐件 glTF，遍历实体与网格，已超出此前纯网格回退阶段 |
| 视口点选后树中定位 | 当前工作源码仍在调试 collapsed 节点映射、展开和滚动 |
| 原始配合与特征历史 | 转换器仍有恢复范围限制，F3D 当前提供浏览和表面测量 |

`HANDOVER.md` 与 `USAGE.md` 已由此前会话更新到测量阶段，但个别段落仍描述旧行为。例如混合几何只走一条路径的说明已与当前装配 glTF 代码不符。评估现状时结合本文和实际文件。

## 工作目录与版本对应

| 路径 | 用途 |
|---|---|
| `/home/myself/f3d-clip` | 包装脚本、文档、补丁、payload 及发布包 |
| `~/.cache/f3d-clip-build/f3d-src` | 当前实际编辑的 F3D 源码，含未提交修改 |
| `~/.cache/f3d-clip-build/build` | 本机编译目录 |
| `~/.cache/f3d-clip-build/stage` | 最近构建的暂存运行时 |
| `payload/opt/f3d-clip` | `bin/f3d-clip` 实际运行的二进制与库 |
| `deb/ctx/f3d-src` | Debian 构建的上游源码输入，核对时为干净基线 |
| `deb/ctx/Dockerfile`、`pack.sh` | Debian 容器构建及打包 |
| `patches/` | 已整理的功能补丁 0001、0002 |
| `handoff/2026-12-10/` | 本次接管快照、哈希和冒烟验证证据 |

上游基线提交为 `2770a5b90e89ea6939501810c8410386cc3f4fff`。当前工作树有 15 个修改文件。当前 payload 与 stage 的 `libf3d.so.4` 哈希不同，`--version` 中的 4.0.1 不能独立标识补丁状态。

接管时 Claude 会话进程仍在本机运行，源码文件继续变化。快照记录起止时间和哈希，表示捕获到的状态。此前进程仍存在这一点需要在进入同一源码文件修改前复核。

## 已保存快照

[manifest.json](../handoff/2026-12-10/manifest.json) 保存基线提交、工作树状态、运行库与包哈希。[working-source.patch](../handoff/2026-12-10/working-source.patch) 保存相对于上述基线的完整受跟踪源码差异，通过干净基线的 `git apply --check`。[integration-files.tar.gz](../handoff/2026-12-10/integration-files.tar.gz) 保存接管时的脚本、补丁和构建文档。

源码差异中仍有 `DBG3`、`DBG4`、`DBG5` 调试输出及尚未验收的树定位逻辑。该快照用于保全开发现场，功能补丁和发布验收还需要进一步收敛。

2026-12-10 17:54 的 Arch 包和 17:55 的 Debian 包已包含 `swview` 与 glTF helper。此前本会话较早看到的软件包未包含这些文件，现已重新核对最新包目录。Debian 包在文档中标注 sid/forky 与 glibc 2.43 限制，本次接管只核对包内容和哈希，未重复执行容器安装。

## OpenSW 接口及几何流转

FreeCADOpenSW 的本机路径为 `/home/myself/workspace/SW/FreeCADOpenSW`，完整协议见该目录 `docs/HANDOVER.md`。

`swview` 定位转换器，在缓存工作目录写入 `request.json`，调用独立 FreeCAD GUI worker，然后读取 `converted.FCStd` 和 `result.json`。装配统一进入 `sw_to_gltf.py`，按显示树提取并三角化实体、保留网格，将全局位置烘焙到顶点。glTF 当前逐个 Piece 写节点，包含多 Body 的零件可能产生多个 Piece；核对覆盖率应按原装配实例映射，不能只比较节点数。

当前 helper 的 `add_shape` 使用包围盒对角线乘 0.008 后限制在 0.05–1.0 范围的细分参数。该参数只属于此转换路径。STEP 的 OCCT reader 使用自身配置，两点测量落在显示三角面上。现有“弦高约尺寸 0.8%”说明不能直接作为所有文件测量误差的保证。

当前转换器结果包含可读文字 `summary` 与 `warning`。错误在 JSON 的 `error` 字段中，worker 错误结束也可能返回进程退出码 0。包装器对成功、失败、缺件和警告的判断应以转换协议为依据。

## 可复现的当前验证

接管时使用当前 `bin/f3d-clip` 对 40×10×20 的三角盒执行以下测量脚本。

```text
measure
measure_point 0 0 20
measure_point 40 0 20
```

[截图](../handoff/2026-12-10/validation/measurement.png)显示距离 40.000、dX 40.000、dY/dZ 0.000，两个标记和连线可见。测试模型、命令脚本与日志均在同目录。该验证覆盖命令到 HUD 的测量链，鼠标拾取及表面测量精度仍需要交互验收。

完整「主体框架」FCStd 导出的 STEP 已在本机 f3d-clip 打开，中文层级和实体可见。该 STEP 位于 `/home/myself/workspace/SW/experiments/主体框架复测/主体框架.step`，约 20.4 MB，含 1,053 个实体实例。另有 144 个原精度显示网格实例保存为同目录 STL，四个无几何实例只有占位。该轮 STEP 单文件窗口只显示实体。测试记录见 OpenSW 的 `docs/VALIDATION.md`。

本机免安装命令如下。

```bash
/home/myself/f3d-clip/bin/stepview /absolute/path/model.step
/home/myself/f3d-clip/bin/swview /absolute/path/model.SLDASM
```

## 接管后待处理事项

1. 收敛视口点选与树节点映射。重点检查 `vtkF3DInteractorStyle::PickAndSelect` 的 coloring actor → OriginalActor 映射，以及 `vtkF3DImguiActor` 的 `f3d_collapsed`、祖先展开和滚动逻辑。用实际点击、树选、过滤及隔离恢复验收，再清理调试输出。
2. 对齐工作源码、0001/0002 补丁、stage、payload 和两种发布包。当前构建脚本把补丁已应用与补丁冲突都归为 skip，可能产出漏改功能的构建。首次变更后出包需要区分这两个状态并提高包修订号，记录哈希和测试结果。
3. 补齐转换完整性判断。当前缓存键主要依赖总装自身字节，引用零件更新和相同总装字节位于不同目录的情况尚未纳入失效判断。并发同键转换、`warning` 与缺失占位显示、单件网格路径也需要覆盖。
4. 验证全装配 glTF 的坐标、可见性和实例覆盖率，包含多实体零件、外部缓存子装配、重复 Link 及纯网格文件。当前导出器烘焙顶点并按实例重复数据，共享几何和缓存加速仍有优化空间。
5. 测量功能继续围绕鼠标拾取、裁剪、单位与吸附改进。编辑回写与 FreeCAD 装配联动作为单独功能设计，浏览性能实测与编辑能力分别验证。

进入上游贡献前，读取源树的 `AI_POLICY.md` 和贡献指南。当前本机文档与开发结果可继续用于用户指定的项目。
