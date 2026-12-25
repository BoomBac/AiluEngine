# Editor Unified Command History

## Purpose

完全移除旧的 `CommandManager` / `g_pCommandMgr` / `ICommand` 体系，让 Editor 原生编辑、资产编辑器、Inspector、Scene Settings、Foliage、Transform Gizmo 与 Automation 全部共用 `EditorCommandManager` 的单一 Undo/Redo 历史栈，解决组件面板和编辑器各面板 Undo/Redo 不一致、历史互相隔离的问题。

## Scope / Non-goals

- Scope：迁移所有旧 `ICommand` 派生命令到 `IEditorCommand`；将 `g_pCommandMgr` 调用点统一到 `EditorCommandManager::Get()`；为统一管理器补齐 `BeforeHistoryChange()`、撤销视图和显式生命周期清理；同步测试与架构文档。
- Non-goals：不重写 `EditorCommandManager` 的预算/事务/回滚语义；不重构 Scene ECS 或 UI 框架；不顺手修复所有自定义组件编辑器既有的非 Undo 直接写入问题（先完成历史栈统一，组件面板字段迁移作为后续独立任务）。

## Architecture Constraints

- `EditorCommandManager` 是唯一 Undo/Redo 历史。旧 `CommandManager`、`ICommand`、`g_pCommandMgr` 必须彻底删除，不保留双栈或兼容全局指针。
- 命令必须保存稳定的 Scene lifetime / GUID / AssetEditSession 等身份，不保存裸 Scene/Component 指针；`Execute` / `Undo` 返回结构化 `EditorCommandResult`。
- 保留现有 `BeforeHistoryChange` 语义：Undo/Redo 修改历史栈前先触发，使活动输入框提交 pending edit。
- `EditorApp` 负责在资源销毁前显式 `EditorCommandManager::Get().Clear()`。
- 保留用户已有 dirty changes；只修改与本任务相关文件。Windows 下避免破坏 CRLF 的批量操作。

## Relevant Files

- Core：`Editor/Inc/Automation/AutomationCommand.h`, `Editor/Src/Automation/AutomationCommand.cpp`, `Editor/Inc/Common/Undo.h`, `Editor/Src/Common/Undo.cpp`
- Inspector：`Editor/Inc/Inspector/MultiComponentEditor.h`, `Editor/Src/Inspector/MultiComponentEditor.cpp`, `Editor/Inc/Inspector/TransformPropertyCommand.h`, `Editor/Src/Inspector/TransformPropertyCommand.cpp`, `Editor/Inc/Inspector/PhysicsComponentCommand.h`, `Editor/Src/Inspector/ComponentEditors/TransformComponentEditor.cpp`
- App/UI：`Editor/Src/EditorApp.cpp`, `Editor/Src/Launcher/EditorAppProjectHandoff.cpp`, `Editor/Src/Widgets/EditorLayer.cpp`, `Editor/Src/Widgets/EditorDebugImGuiPanels.cpp`
- Panels：`Editor/Src/Widgets/{WorldOutline,SceneSettingsWindow,ObjectDetail,FoliageToolPanel}.cpp`, `Editor/Src/Common/TransformGizmo.cpp`, `Editor/Src/Common/SceneStreamingAuthoring.cpp`, `Editor/Src/Foliage/FoliagePaintSession.cpp`
- Asset editors：`Editor/Src/Editors/{AnimationClipEditor,AnimationControllerEditor,AudioClipEditor,InputActionAssetEditor,SpriteAssetEditor}.cpp`, `Editor/Src/Editors/Widget/WidgetEditor.cpp`
- Tests：`Test/InspectorMultiEditSmoke.cpp`, `Test/AnimationEditorLifecycleSmoke.cpp`, `Test/SceneStreamingAutomationSmoke.cpp`, `Test/FoliageAuthoringSmoke.cpp`, 以及仅声明 `g_pCommandMgr` stub 的测试文件
- Docs：`Doc/architecture/editor-runtime-boundary.md`, `Doc/architecture/cpp-build-boundaries.md`

## Current Milestone

完成（M1–M3 已验证）。

## Progress

- [x] M1 Core：`EditorCommandManager` 增加 `BeforeHistoryChange()` / `UndoViews()`；移除 `CommandManager` / `ICommand` / `g_pCommandMgr` 并迁移全部旧命令类。
- [x] M2 调用点：迁移所有 UI 编辑器、面板、Gizmo、Foliage、Inspector 和应用生命周期。
- [x] M3 测试与文档：适配测试、更新架构文档、完成 `build-debug` 和最小 smoke/测试验证。

## Decision Log

- D01：统一使用 `EditorCommandManager` 的契约和历史栈，旧 `CommandManager` 直接删除而非长期保留适配壳。
- D02：保留具体命令的无参 `Execute()` / `Undo()` 便利重载供既有单元测试直接驱动，同时 `EditorCommandManager` 使用带 `EditorCommandContext` 的虚接口。
- D03：`EditorCommandManager::UndoViews()` 改为按当前 Undo 栈计算，避免 Redo 清理后旧视图残留。
- D04：`EditorCommandManager` 的实现从 `AutomationCommand.cpp` 移到 `Common/Undo.cpp`，使只编译 `Undo.cpp` 的独立测试目标无需引入整套 Automation 源文件；Terrain 共享历史预算访问改为头文件内联。
- D05：`TransformCommand`、`SceneQueuedCommand`、`FoliageStrokeCommand`、`SetSceneHudAssetCommand`、`FoliageBakePanelCommand` 从裸指针改为 Scene weak lifetime + 实体 GUID 校验；`Widget*EditCommand` 与 `AssetEditCommand` 增加结构化失败返回。

## Surprises & Discoveries

- `build-debug` 默认目标不构建全部 `EXCLUDE_FROM_ALL` smoke；单独构建发现 `InspectorMultiEditSmoke`、`EditorStreamingUiSmoke`、`FoliageAuthoringSmoke` 只编译 `Undo.cpp`，因此需要把 `EditorCommandManager` 实现放到 `Undo.cpp`（并给 `Test` 目标补 `Undo.cpp`），而不是给所有测试加整套 Automation 依赖。
- 具体命令的无参 `Execute()`/`Undo()` 便利重载不能查询 `SceneMgr::Get().ActiveScene()`，否则不初始化 Application host 的 FoliageAuthoringSmoke 会在命令测试阶段提前失败；改为传入空 `EditorCommandContext`，命令自身用 weak Scene/entity 解析目标即可。

## Validation

- `cmake --build --preset build-debug`：PASS（Editor 及默认目标完成编译链接）。
- 单目标构建：`InspectorMultiEditSmoke`、`FoliageAuthoringSmoke`、`EditorStreamingUiSmoke`、`SceneStreamingAutomationSmoke`、`Test`：PASS。
- 运行 `Test.exe --automation-security-tests`：PASS（Automation command tests 6/6 等全部通过）。
- 运行 `InspectorMultiEditSmoke.exe`（使用 `TestArtifacts/editor-unified-command-history/inspector_project` 的 empty 模板与隔离 cache）：PASS（25 组件、215 字段 undo/redo 等全部 PASS）。
- 运行 `FoliageAuthoringSmoke.exe`、`EditorStreamingUiSmoke.exe`、`SceneStreamingAutomationSmoke.exe`（产物位于 `F:\AiluEngine\TestArtifacts\editor-unified-command-history\`）：全部 PASS。
- 源码 grep：`Editor/`、`Test/` 中已无 `g_pCommandMgr`、旧 `CommandManager`、旧 `ICommand`、`DECLARE_COMMAND` 残留。

## Outcomes

`EditorCommandManager` 成为唯一 Editor 历史栈；旧 `CommandManager` / `ICommand` / `g_pCommandMgr` 已删除；Inspector、Transform/Physics 命令、Scene Settings/Streaming、Foliage、Transform Gizmo、Widget/Sprite/Animation/Audio/InputAction 编辑器与 Automation 共用同一 Undo/Redo 历史。旧命令迁移为 `IEditorCommand`，具备稳定 Scene/entity 身份校验与结构化失败返回。组件面板中仍在直接写字段的自定义 ComponentEditor 的 Undo 接入保留为后续独立任务。
