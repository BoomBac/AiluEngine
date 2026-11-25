# E1 环境工具

## Implementation

实现固定共同基线、只读 SDK 快照、Submodule 本地初始化、任务本地 presets、测试项目和启动指令。
运行前检查共享路径、环境变量、CMake cache、Session、可写目录 reparse point 和存活进程。
统一 GPU/Desktop OS 文件独占锁；状态查询不写运行配置。安全清理默认预览，只删除明确管理的干净 Worktree。

## Tests / Acceptance Criteria

- PowerShell parser 无错误。
- 配置不会指向主工作树输出。
- 同名任务/已有目录拒绝覆盖。
- 独占锁竞争失败、异常/进程退出可重新取得。
- dirty/untracked、错误根路径、reparse point 清理被拒绝。

## Validation / Outcomes

2026-11-24：三个 PowerShell 文件 parser、共享依赖实际写入被拒绝、GPU/Desktop 竞争和释放后重获锁均 PASS。
新环境初始化 PASS，未改变原 SDK 或主仓库 presets。具体证据见 progress.md。E1 PASS，进入 E2。
