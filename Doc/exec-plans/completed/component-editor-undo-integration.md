# Component Editor Undo Integration

## Purpose

让自定义 `ComponentEditor` 中仍直接修改组件字段并调用 `MarkSceneDirty()` 的参数统一接入 `EditorCommandManager` 的 Undo/Redo 历史，覆盖按钮、复选框、下拉、对象/资产选择、滑块、文本输入、颜色选择以及动态数组（Collider2D Shape、Postprocess Lens Flare、Environment Clouds/Paint 等）编辑。

## Scope / Non-goals

- Scope：新增可复用的 `ComponentEditSession` / `ComponentStateCommand` 辅助设施；迁移 Light、Camera 手写字段、StaticMesh 材质/插槽、Animator、SpriteRenderer、PostprocessVolume、RigidBody2D、Collider2D、DDGI、SurfelGI、LightProbe/Group、Script、Tag、Environment 等自定义编辑器的直接写入。
- Non-goals：不改变组件面板布局、不重构渲染/资产系统；不修改既有 dirty changes（尤其是 EnvironmentComponentEditor 的 cloud 工作）；不把临时调试动作（如预览模式、bake/update request）伪装成持久化编辑。无自定义编辑器的单选择通用组件仍走 `ReflectedPropertyPanel`。

## Architecture Constraints

- 所有可撤销修改必须走 `EditorCommandManager::Get()`；命令保留 Scene weak lifetime + 实体 GUID，不保存裸 ECS 组件指针。
- 连续编辑（滑块、InputBlock 文本、颜色选择器）按字段 key 合并为单个 pending command，在 `BeforeHistoryChange`、焦点丢失/Return/鼠标释放/颜色选择器关闭、切换到其它字段、面板销毁时提交。
- 离散编辑（CheckBox/Dropdown/资产选择/按钮）立即提交；无变化不写历史。
- Helper 复用 `ComponentEditorHelpers.cpp` 附近的现有风格，不新增全局状态或额外 service locator；保留已有 UI 控件与布局。

## Relevant Files

- New helper：`Editor/Inc/Inspector/ComponentEditCommand.h`, `Editor/Src/Inspector/ComponentEditCommand.cpp`
- Custom editors：`Editor/Src/Inspector/ComponentEditors/*.cpp` 及对应 `Editor/Inc/Inspector/ComponentEditors/*.h`
- Helpers/tests：`Editor/Inc/Inspector/ComponentEditorHelpers.h`, `Editor/Src/Inspector/ComponentEditorHelpers.cpp`, `Test/InspectorMultiEditSmoke.cpp`, `Test/CMakeLists.txt`

## Current Milestone

已完成。

## Progress

- [x] M1 通用 helper + Light/Camera 手写字段。
- [x] M2 其余简单组件编辑器：Animator、SpriteRenderer、PostprocessVolume、RigidBody2D、Collider2D、DDGI、SurfelGI、LightProbe/Group、Script、Tag。
- [x] M3 Environment 复杂字段/云层/绘制 + StaticMesh 材质与插槽。
- [x] 验证：build-debug + 相关 smoke（InspectorMultiEditSmoke 等）。

## Decision Log

- D01：使用类型擦除的 `ComponentStateCommand` + per-editor `ComponentEditSession`，以最小侵入方式包装既有回调，不改动面板布局。
- D02：连续字段按 key 合并 pending command；`BindContent` 统一给内容树中 InputBlock/Slider 挂载提交点。
- D03：`ShowEditorColorPicker` 增加可选关闭回调，颜色选择器关闭时提交所属 session 的 pending command；通过有限生命周期 token 避免面板销毁后回调悬空。
- D04：材质/资产类编辑不标记 Scene dirty，由 `AssetSystem::Authoring().MarkModified(guid)` 负责资产 dirty 与 revision。
- D05：`CoverageRemapCommand`、`VfxComponentPropertyCommand` 与 `ComponentStateCommand` 统一使用 Scene weak lifetime + 实体 GUID；预览/烘焙/诊断/运行时夹具动作保留为 transient direct writes。

## Surprises & Discoveries

- 裸 `Render::Material` 在无 shader 时 `SurfaceType` setter 会拒绝切换，回归测试因此以 Cull Mode 验证材质命令路径。
- `ComponentEditSession::AfterHistoryNavigation` 统一请求面板重建，避免为每个自定义编辑器单独维护 Undo/Redo 后的控件回填逻辑。
- SurfelGI 的 `_debug_lighting_mode` / `_debug_draw_tile_grid` 与 LightProbeGroup 的 preview/bake 请求属于 transient 状态，保持直写。

## Validation

- `cmake --build --preset build-debug`：PASS。
- `InspectorMultiEditSmoke`：PASS（25 registered components / 215 field checks；camera custom editor undo；light slider undo/redo；static mesh material cull undo/redo；无 Scene dirty）。
- `FoliageAuthoringSmoke`：PASS（54 checks）。
- `EditorStreamingUiSmoke`：PASS（2205 checks）。
- `SceneStreamingAutomationSmoke`：PASS（76 checks）。
- `Test --automation-security-tests`：PASS（6 passed / 0 failed）。

## Outcomes

自定义组件编辑器的可撤销修改已统一进入 `EditorCommandManager` 共享历史；连续编辑合并、离散编辑即时提交、颜色选择器/失焦/回车/鼠标释放/切换字段/面板销毁均会提交 pending command，材质编辑按资产语义标记 dirty。无自定义编辑器的通用单选择反射面板仍保持原路径，作为后续独立工作。

