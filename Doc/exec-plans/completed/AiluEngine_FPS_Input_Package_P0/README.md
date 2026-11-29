# FPS 输入与正式包发布

## Purpose / Scope / Non-goals

让标准 Windows Player 用 Lua 获取无限相对鼠标移动，并让官方 AiluBuild 自行发布 IRON ROOM。范围为输入、脚本生命周期和 Stage 最终目录提交。沿用既有匹配套件、静态 Verify 与正式 Player；其他 FPS 缺口留在实验台账。

## Architecture Constraints

窗口负责 OS 设备和光标资源，游戏脚本显式选择相对模式；默认鼠标仍服务 UI。独立处理请求状态、当前实际捕获、窗口焦点和终止。包发布须保留已有包、候选、回滚以及失败报告语义。测试只使用任务目录内项目副本。新增命名与改动遵循 AGENTS.md，集中执行 Debug 构建。

## Baseline / Target Outcome

基线 `bb4b8292`。此前 Lua 只获得全局屏幕坐标差，IRON ROOM 的两名作者都曾收到 COMMIT_FAILED/exit 3。目标为官方命令直接 exit 0 的包，且该包通过真实连续转身、暂停/恢复、失焦/退出的窗口输入验证。静态检查、构建、成功发布与真实画面分别记录。

## Relevant Files

Windows 输入与窗口实现、Input/ScriptInput、MouseDevice、场景生命周期、BuildPipeline/PackageManifest 和 RuntimeSuite、官方 AiluBuild、Player。定位以实际差异为准。复现参考 `F:/AiluEngine/TestArtifacts/LuaRoomFPS/20261129-001`；本轮证据在 `F:/AiluEngine/TestArtifacts/FPS-P0/20261129-01`。

## Milestones

1. [M1 修复与静态检查](m1-implementation.md)，两个独立 owner 可并行处理同一阶段的两条问题。
2. [M2 集成、发布与实际输入](m2-validation.md)，M1 通过后进行。

## Known Follow-ups / Resume Protocol

打开本页、[progress.md](progress.md) 与当前 milestone；使用实际 Git 差异和证据目录恢复。验证结论限本次 Windows Debug 范围。
