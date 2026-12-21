# Windows 4.0.1-7-win2 验收

2026-12-21，独立打包分支 `packaging/windows-20261221`，提交 `e2de5b7`。[GitHub Actions 构建](https://github.com/totrytakeoff/f3d/actions/runs/50760432237)成功，Windows runner 完成构建、转换和无渲染会话检查。[内部测试包](https://github.com/totrytakeoff/f3d/actions/runs/50760432237/artifacts/17419494665)已下载并验证内层 ZIP，SHA-256 为 `d91aad13b2a0c702492bb345242cf75b43611ab4358d029311f1d87c44f11030`。

本地使用 Wine 和 Xvfb 验证下载包，证据保存在 validation/cc/win2。

- 包内 Python 启动器带中文空格路径打开真实零件。在 Windows 文件锁被另一进程持有期间，窗口先出现并显示转换中。按 Esc 返回空窗口，解除锁后 F5 成功，保存会话中的文件名与输入一致，取景与 Linux 结果一致。GUI 程序没有输出取消日志，改用窗口标题、重载和保存结果确认。
- 包内 f3d.exe 执行打开对话框命令、重新加载、保存会话与输出图像。普通零件、OLE 实体零件、中文路径和装配样件均通过。

尚未在原生 Windows 桌面验证真实鼠标拖放、双击文件关联或显卡驱动兼容性。此包不含后续性能基准或拾取改动。
