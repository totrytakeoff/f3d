# Grid 反射崩溃修复总结

## 问题
空场景加载第一个模型时，`vtkF3DRenderer::ConfigureGridUsingCurrentActors()` 把 `GridMapper` 的 `ReflectionStrength` 设为配置值（默认 0.5）并显示 Grid。但 `vtkF3DRenderPass` 在渲染空场景时已完成一次性初始化，后续 `Initialize()` 因 `InitializeTime == MTime` 提前返回，跳过了把 `BakeReflectionPass` 颜色/深度纹理绑定到 GridMapper 的逻辑。随后 `vtkF3DOpenGLGridMapper::RenderPiece()` 在 `ReflectionStrength > 0` 时直接调用 `ReflectionColorTexture->Activate()`，空指针解引用导致 SIGSEGV。

## 修复
- `vtkext/private/module/vtkF3DRenderPass.cxx`：将反射纹理绑定提取为 `bindReflectionTextures`，在已初始化和新初始化两条路径都会对当前 prop 列表中的 GridMapper 刷新 `BakeReflectionPass` 纹理；没有烘焙 pass（如 raytracing 路径）时显式清空纹理。
- `vtkext/private/module/vtkF3DOpenGLGridMapper.{h,cxx}`：新增 `HasReflectionTextures()`，统一用于 `ReplaceShaderValues`（声明与实现两段着色器替换）、`SetMapperShaderParameters`、`RenderPiece` 的 Activate/Deactivate 以及 `GetNeedToRebuildShaders`。纹理暂不可用时安全退化为无反射着色器，纹理就绪后通过 `ShaderBuiltWithReflection` 状态变化触发 shader 重建，恢复正常网格反射，而不是永久关闭图形效果。

## 验证状态
未在本机构建或运行（由 Codex 负责 `BUILD_JOBS=4 ./scripts/build.sh`、回归测试及真实样件启动验收）。静态检查覆盖了 Grid 可见性切换、反射 pass 初始化和 mapper 全部着色器/参数/渲染路径的空纹理保护。
