# Editor 项目启动器进度

## Current Milestone

M1 — 无工程基础生命周期与内置资源分层。状态：NOT STARTED。
当前授权范围：重写执行计划，不实施产品功能。

## Progress

| 项目 | 状态 | 证据/说明 |
| --- | --- | --- |
| 源码调查 | DONE | 复核 EditorMain、Application、EngineRuntime、ResourceMgr、Project/UI 入口 |
| 计划规模评估与拆分 | DONE | 跨 subsystem、六阶段，README + progress + 当前阶段按需读取 |
| M1 Runtime/Resources | NOT STARTED | [阶段文档](m1-runtime-resources.md) |
| M2 UI Shell | NOT STARTED | [阶段文档](m2-ui-shell.md) |
| M3 Browser | NOT STARTED | [阶段文档](m3-project-browser.md) |
| M4 Template | NOT STARTED | [阶段文档](m4-template-creation.md) |
| M5 Handoff | NOT STARTED | [阶段文档](m5-editor-handoff.md) |
| M6 Validation | NOT STARTED | [阶段文档](m6-validation.md) |

原单文件计划由本目录替代；没有功能实现、功能 PASS 或构建结果继承。

## Decision Log

| 日期 | 决策 | 原因/影响 |
| --- | --- | --- |
| 2026-11-17 | 原生 UI/B1，单进程交接 | 复用既有控件、字体、主题和渲染后端 |
| 2026-11-17 | 先资源/生命周期，后 UI 窗口与业务 | 当前 UI 依赖完整服务；避免靠假工程绕过 |
| 2026-11-17 | ResourceSystem 视作 ResourceMgr 别名 | 不引入重复资源 owner |
| 2026-11-17 | 工程加载失败保留基础 UI，清理工程阶段 | 现有全量 Finalize 不能承担可重试回滚 |
| 2026-11-17 | 已提交新工程在打开失败时保留 | 文件创建与运行时激活是不同事务 |
| 2026-11-17 | 按新版指令拆六阶段 | 原单文件缺少可执行细节、Baseline、Target Outcome 和恢复协议 |
| 2026-11-17 | 不凭 UE 参考推断具体进程路径 | 本项目生命周期由实际源码决定 |
| 2026-11-17 | 仓库 TEMPLATE.md 当前未找到 | 直接覆盖新版指令要求的全部章节 |

## Surprises & Discoveries

- Application::UpdateScenes、RenderFrame、PresentFrame 不仅初始化时依赖 Scene/RenderPipeline；UI-only 需要完整帧路径审计。
- ResourceMgr 初始化设置全局 CWD，并默认添加项目域；需显式隔离挂载、缓存和回滚，不能仅允许空 Project。
- UIManager 向 Application 注册 UILayer，UI 动画使用应用帧号，UIRenderer 使用 GPU slot；两种时序不能混用。
- 当前 EngineRuntime 以整体 initialized 标记协调清理；拆阶段后必须覆盖每个中途失败点。
- 原 Empty 模板缺少真实 Main.almap；CreateProject 只创建工程骨架且更改当前工程。
- 工程挂载后重新加载 EngineConfig 可能影响渲染线程/窗口策略，必须经过 M5 安全交接而非直接改全局变量。
- GameUI/UI/Runtime 等已有 dirty changes；开始实施前重新记录基线。
- 磁盘 AGENTS.md 未包含用户本轮新加的全部自定义条款；本目录以当前用户指令为准，不修改 AGENTS.md。

## Validation

| 层级 | 当前结果 |
| --- | --- |
| 文档必需章节、链接、旧引用、空白检查 | PASS，README/progress 必需章节、6 个阶段验收章节、全部本地 Markdown 链接和旧路径引用检查完成 |
| 产品源码检查 | 仅调查，未做实现验收 |
| build-debug | NOT RUN，纯文档修改 |
| 自动化/失败注入 | NOT RUN |
| GPU capture transport/图像分析 | NOT RUN |
| Light/Dark 视觉与原生输入 | NOT RUN |

后续每个阶段结束追加精简记录：日期、commit/dirty baseline、命令、退出码、证据路径、通过/失败/未运行、剩余项。
只记录关键构建错误和处理结果，不粘贴完整日志。正式状态使用 NOT STARTED / IN PROGRESS / PASS / FAIL / BLOCKED，
其中 PASS 必须满足当前 milestone 全部 Acceptance Criteria。

## Blockers

- 当前没有阻塞文档编写的问题。
- 实现风险尚待验证，不提前标记为已解决：无项目资源闭包、资源域卸载、全量 Finalize 拆分、GPU 回滚、配置重载。
- 若构建工具/依赖/权限/fixture 不可用，记录具体阻塞和可继续项，不能将未运行视作 PASS。

## Next Step

获准实施后，仅进入 [M1](m1-runtime-resources.md)：
记录源码与配置基线，列出基础/工程服务的实际依赖和反向清理表，然后实现内置资源模式和阶段失败清理。
M1 不接入最终项目选择业务，不加载后续阶段细节替代当前验收。

## Outcomes

本轮产物为拆分式详细执行计划；产品功能仍未实现，所有阶段未开始。
文档检查通过：共 8 个文件，README/progress 必需章节齐全，六阶段各有独立 Acceptance Criteria，本地 Markdown 链接有效。
Doc/.agents 的 Markdown 中未发现旧单文件路径引用；新增文件空白检查通过。长期架构文档和用户已有代码未修改。

