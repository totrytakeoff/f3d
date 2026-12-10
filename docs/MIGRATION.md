# 工作区迁移记录

2026-12-10 从 Claude Code 会话 `8188ed01-d6b0-4816-a91d-33f1c09244df` 的最后完成状态迁入 `/home/myself/workspace/f3d`。项目正式名称待定。

迁移前，最新会话已完成 collapsed 部件树节点的点选同步与自动滚动，清理调试输出，重建 Arch 与 Debian 包，并将本机需要的 gl2ps 加入 Arch 运行库。会话历史报告了真实点击回放与 Debian 容器回放通过，迁移后的验证另行记录于 PROJECT_STATUS。

## 目录对应

| 旧位置 | 正式位置 |
|---|---|
| `~/.cache/f3d-clip-build/f3d-src` | 项目根目录的完整 F3D 源码 |
| `~/f3d-clip/bin`、`payload/usr` | 同名目录的免安装/已安装包装脚本 |
| `~/f3d-clip/payload/opt` | 迁入后由当前源码重新构建的 `payload/opt` |
| `~/.cache/f3d-clip-build/build`、`stage` | 新生成的 `build/` 及其暂存目录 |
| FastFloat、gl2ps 的本地构建输入 | `.deps/` |
| 旧发行包 | `dist/legacy/` |
| 旧补丁、使用说明和交接记录 | `patches/`、`docs/` 和 `handoff/` |

迁移以复制和重新构建完成，旧目录继续作为历史来源。新的开发入口是工作区项目根目录，运行脚本按自身所在目录寻找运行库和 helper。

## 源码与版本管理

上游基线为 `2770a5b90e89ea6939501810c8410386cc3f4fff`。原始工作树的完整差异在迁移前后进行了字节比较，随后提交为 `98e23b5`，在 `development` 分支保留 Claude 的 15 个源码文件改动。

[handoff/migration.json](../handoff/migration.json)记录迁移来源、源码差异哈希和旧软件包哈希。本轮新的布局和脚本改动在同一分支继续提交。原 CMake 构建目录含旧绝对路径，因此从新根目录重新配置和编译。

此轮包修订号提高到 `4.0.1-2`。上游版本与原命令名暂保留，便于复用验证和依赖设置。

## 构建入口变化

`scripts/build.sh` 直接编译当前根目录，不再自动克隆另一份源码并跳过有冲突的补丁。历史补丁用于追踪与移植。Debian 容器同样构建根目录内容，避免对已经含功能的源码再次套用补丁。

`bin/swview` 和已安装版本优先使用同目录的 runner 及配套 helper。helper 的执行路径通过环境变量传递，可处理路径中的引号字符。

源码、当前运行库、已验证功能和待解决问题见 [PROJECT_STATUS](PROJECT_STATUS.md)。
