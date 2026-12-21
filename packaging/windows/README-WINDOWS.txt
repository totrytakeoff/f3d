F3D-Clip Windows 便携版
=======================

双击 f3d-clip.cmd，或把文件拖到它上面：
  - .SLDPRT / .SLDASM  使用内置 OpenSW 转换后打开（无需 FreeCAD）
  - .STEP / .STP       先规范编码，再用 OCCT 打开
  - 其他格式            直接交给 F3D

在已启动的窗口中，点击顶部“打开”、按 Ctrl+O 或直接拖入 SLDPRT / SLDASM。
转换完成后在当前窗口显示。从命令行直接打开 SW 文件时窗口先出现，并在窗口内后台转换。
等待期间可查看进度，按 Esc 取消，按 F5 重新加载。取消或失败时保留当前窗口。
暂不支持 SLDDRW 工程图。

也可以在命令行使用：
  f3d-clip.cmd model.SLDASM
  f3d-clip.cmd --mode=brep model.SLDPRT
  f3d-clip.cmd --mode=mesh model.SLDASM

SW 转换缓存位于 %LOCALAPPDATA%\f3d-clip，启动日志为 launcher.log。
第一次打开 SW 文件会在后台转换，时间取决于模型大小。
