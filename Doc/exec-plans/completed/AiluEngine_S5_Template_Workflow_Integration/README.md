# S5 模板与游戏开发工作流集成

## Purpose / Scope / Non-goals

将 S5 游戏样例变成主线新建项目可选择的完整工程，FirstPerson 使用标准 Player 的相对鼠标。同步修复 Editor 默认写回源码、动态资源生命周期、原生 SDK 消费和 Widget/HUD 所有权/样式。保留 S5 旧证据和历史运行包；本次仅本地 master 交付。

## Architecture Constraints / Baseline

基线 ae973ddf，S5 作者来源 58928e12。已有用户改动 Editor/dock_layout.json，开工前单独记录字节摘要。各工作流沿用正式资源注册、Editor 工程创建、脚本反射、模板复制和官方套件打包；测试产物统一在 `F:/AiluEngine/TestArtifacts/S5Integration/20261129-01`。不以手动替换包内容或直接注入游戏状态通过验收。

## Target Outcome / Relevant Files

Launcher 真实选择，创建即有可玩的场景、脚本、设置和授权说明。Editor 默认布局只读种子和可写会话状态分离。临时音效注册、取用与释放及其诊断可复验，原生消费者通过公开 SDK。场景 HUD 唯一拥有、动态多实例与实例样式在重开时行为明确。主要入口在 Engine/Res/ProjTemplate、ProjectTemplate、EditorApp、DockManager、ResourceMgr、GameUIService 和 Test。

## Milestone Overview / Known Follow-ups / Resume Protocol

[M1 实现与静态检查](m1-integration.md)，[M2 正式工具和游戏验收](m2-acceptance.md)。M1 的子项可按独立 owner 并行。继续工作时读本页、[progress.md](progress.md) 与当前阶段文件，按最新源码和证据判定。历史 S5 兼容打包证据不代替本轮 master 验收。
