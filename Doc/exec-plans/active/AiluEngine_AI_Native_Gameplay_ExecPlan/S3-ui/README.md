# S3 · Game UI AI Native

## Purpose / Scope

让 Agent 像编写结构化网页一样创建/修改 AiluEngine WidgetAsset，同时能够获取真实语义树、布局诊断、预览与输入交互证据。扩展游戏 UI 实用复用、样式、动态数据和表现动画能力，最终产物仍由现有 UI Runtime 与 Widget Editor 使用。

## Non-goals / Architecture Constraints

不引入 HTML/XML renderer、第二套 UI tree、完整 MVVM、Web accessibility 标准、Editor Dock 重构或另建 AIUIManager。Game UI 与 Editor 共用 UIElement/Widget/布局/渲染，但本期只面向 Game UI；公共 UI 原生改动需回归 Editor。保留 `GameUIHandle` generation + element GUID 语义；写 asset、mock preview、live instance 严格隔离。真实交互必须走 input routing/hit-test/focus，不直接触发 click delegate 冒充用户输入。

## Baseline

`WidgetAsset` 可序列化元素树与 design size；`WidgetEditor` 有 working copy、tree edit undo、ValidateWorkingAsset、多分辨率预览和 Mock HUD。`GameUIService` 有 runtime handle、scene HUD、focus/navigation、四种 scaler、diagnostics、blocking input 和 Lua Text/Image/Progress/Button API；UIAnimation 已有 Tween/presentation 层。S0 已提供 `asset.create kind=widget`，本阶段复用；实际 GameUI M4.A 仍有历史 USER_SKIPPED，不视为 PASS。优先复用源码。

## Target Outcome

通过公开 Automation 创建 WidgetAsset 和绑定 Scene HUD，Patch 保留 GUID；Agent 能读取树结构、有效 visibility/clip/rect/hit-test、按多个目标分辨率验证并生成真实 screenshot，点击/导航真实 UI，Lua 动态驱动 HUD、菜单与列表，保存/重载/Cook 正常。

## Relevant Files / Write Allowlist

`Engine/{Inc,Src}/UI/**`（只改必要公共控件及 game UI），`Engine/{Inc,Src}/Assets/WidgetAsset.*`、`ScriptUI.*`、`Editor/{Inc,Src}/Editors/Widget/**`、`AutomationUI*`、S3 专属测试/文档。Scene HUD binding、AssetDocument/BuildAssetGraph、共享 ScriptSystem、AutomationContentService/ReadModel/GameplayRunSession/CMake 等交集成者。首读 `Doc/architecture/{game-ui,ui-layout,ui-design-system}.md`、`Doc/game-ui-workflow.md`、`Doc/editor-theme-visual-validation.md` 与相关源码；渲染/截图读 render-frame-validation skill。

## M1 implementation and current usage

M1 domain acceptance at ab52b7b5 used exact approved IR001/002/003 temporary glue. Integration review has REOPENED M1 for publication callback lifetime and invalid staged parent GUID repairs. Both repairs now passed focused validation; Integration re-review remains pending and M2 implementation is held. These interfaces require Integration-owned shared registration/binding/closure; see progress.md for receipts and the distinction from clean-head/S4 acceptance.

- `ui.describe`: read-only native control whitelist, serialized defaults, editable field types/enums/ranges, parent-created child slot schema, depth/count/byte/operation limits. Panel is an unreflected runtime type; use the actual one-child Border. HorizontalBox/VerticalBox preserve the existing LinearBox orientation.
- Existing `asset.create` remains the creation path: `{kind:"widget", asset_path:"project://HUD.alasset", widget:{_design_size:[1280,720],_root:...}}`. Use the actual defaults and slot representation rather than an invented layout schema. Strict create validation is approved temporary IR001 glue; legacy load and register_existing stay on the pre-existing path.
- `ui.inspect_asset`: exactly one asset_guid or asset_path; source=authored, GUID, editing/published revision, dirty flag and serialized tree. No runtime/layout claims.
- `ui.validate`: either `{widget:...}` for an unsaved draft, or one asset selector + expected_revision + operations for nonmutating patch preview. Returns candidate tree and GUID diff for patch preview.
- `ui.patch`: destructive_write, Edit only, expected_revision required, dirty editor copies rejected. Operations use authored GUIDs: add(parent_guid,index,node), remove(guid,subtree:true for nonempty trees), reparent(guid,parent_guid,index,slot), reorder(guid,index), rename(guid,value), set_property(guid,property,value), set_slot(guid,slot). Slot objects use the destination parent schema; new nodes may omit _guid to generate one. A batch cannot recycle source identities deleted earlier in the same batch.
- Patch publishes one isolated candidate through existing EditorCommandManager/AssetRegistry. It is undoable in the existing Automation command stack; `saved:false` explicitly means persistence is separate. Use existing asset.save with the returned current revision, then reimport/reopen. No extra save/publish subsystem or raw .alasset patching.
- WidgetEditor observes existing publication, retains its old saved baseline/selected GUID and reconstructs independent working/preview copies. Native-input, cold-reopen and Light/Dark evidence is recorded in progress.md.

Native APIs are in UI/WidgetEditing.h, implemented alongside WidgetAsset. Native regression extends WidgetAssetValidationSmoke. Test/NativeUIAuthoringAcceptance.py runs public production Automation against only native-ui's private Editor/project/session under the Desktop wrapper; use -B and a new output folder under manifest.tests. Optional --visual covers HUD, --visual-menu covers PauseMenu, --reopen-receipt compares persisted full trees in a new process; --hud requires approved IR002-A. Capture completion is separate from image/visual acceptance.

Shared approval and provenance are tracked in integration-request.md and progress.md. Current shared proposals are documents only unless a specific approved patch/hash is recorded as applied. Scene HUD binding and brush cook dependency closure remain Integration-owned.

## Milestones

| Gate | 结果 | 文档 |
| --- | --- | --- |
| M1 | 声明式 Widget authoring、Patch、资产校验 | [m1-widget-authoring.md](m1-widget-authoring.md) |
| M2 | Semantic Tree、多分辨率验证、预览及真实交互 | [m2-observation-validation.md](m2-observation-validation.md) |
| M3 | Style/Widget 复用、动态列表/Lua、动画预设及领域闭环 | [m3-runtime-usability.md](m3-runtime-usability.md) |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

见 [progress.md](progress.md)。各 gate 独立 PASS，才能进入下一阶段。

## Known Follow-ups

完整 MVVM/Binding Graph、复杂 virtualized List/Grid、完整多语言/主题系统、World Space UI、全 Editor Accessibility Tree。优先最小真实场景验证，不构建新复杂系统。

## Resume Protocol

读根契约/协议、本 README、progress、当前 milestone，核对 S0 与 worktree/manifest。发现公共缺口按 integration-request 提交，禁止操作其它领域 worktree。
