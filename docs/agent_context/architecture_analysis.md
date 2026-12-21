---
type: architecture_analysis
status: approved
updated_by: planner
review_required: false
---
# 交互加载架构审查
7e9c5aa 的 F3DStarter 在 LoadFileGroupInternal 中同步等待 vtksysProcess，主线程阻塞。Linux 和 Windows 转换器已经有独立进程、缓存与锁。沿用它们，交互式导入分准备和提交两步。只在事件循环中提交当前请求，保留原场景直到准备成功，所有引擎、渲染和窗口操作限主线程。用任务标识和源路径防止乱序加载，关闭时回收子进程。离线输出与脚本保留同步语义。验收需关注文件组变化、失败后恢复、进程树、锁和多次切换。
