# S3-M1 · 声明式 WidgetAsset 创建、Patch 与结构验证

## Purpose / Scope

Agent 可从结构化树描述创建真正的 WidgetAsset，修改指定元素、层级或布局，保存/重载后正常打开 Widget Editor。以基础 HUD/菜单为最小真实用例。M1 不要求运行时交互和完整多分辨率视觉诊断，后续 M2 完成。

## Relevant Files

`WidgetAsset.*`、`UIElement.*`、`Widget.*`、`UISlot`/Canvas/LinearBox 等真实布局定义、`Basic.*`、`WidgetEditor.*`（`ValidateWorkingAsset`、WorkingRoot、CommitTreeEdit、preview clone、Undo）、`ScriptUI.*`、AutomationContentService/WriteService/AssetService、Scene HUD binding、BuildAssetGraph（共享）。

## Implementation

### 1. 控件 discovery 和 schema

从实际 reflection/Widget Editor 可创建类型获取白名单，明确每种 element 支持的属性、type/default/range、是否 container、可接受 children 数量、父容器对应的 slot 类型。优先复用现有 UI factory/reflection 和 property setter；不要为每个控件复制平行构造类。禁止任意 Object class 实例化、内部 Editor-only 控件/裸指针写入。先覆盖 Canvas、实际 LinearBox 方向模式、Panel、Text、Image、ProgressBar、Button；已有其它可用控件按实际 schema 暴露，不在 M1 实现新控件。

slot 属于父容器语义：Canvas anchors/offset/pivot 等以真实 `CanvasSlot` 为准，LinearBox 则用实际 spacing/size/alignment；非法 parent/child 与 slot 字段必须报错，而不是默默采用默认。设计尺寸/颜色/尺寸/NaN/Inf、字体和纹理资源、树深/元素数量、唯一 GUID 等校验使用既有规则并补足必要限制。

### 2. Create / Inspect

扩展 `asset.create kind=widget`（S0 锁定方法）。输入 `path/design_size/root`，每个 node `type/name/properties/slot/children`，支持 GUID/URI 引用现有纹理/字体等资源；输出真实 GUID、结构和 diagnostics。示例为建议输入，按源码字段收敛：

```json
{
  "kind":"widget", "path":"project://UI/HUD.alasset", "design_size":[1920,1080],
  "root":{
    "type":"Canvas", "name":"Root",
    "children":[
      {"type":"Text","name":"HealthText","properties":{"text":"100 / 100"},"slot":{"anchor":"top_left","offset":[32,32]}},
      {"type":"ProgressBar","name":"HealthBar","properties":{"value":1.0},"slot":{"anchor":"top_left","offset":[32,64]}},
      {"type":"Button","name":"PauseButton","properties":{"text":"Pause"},"slot":{"anchor":"top_right","offset":[-32,32]}}
    ]
  }
}
```

例中的 `anchor/offset` 仅为简洁示意，实际必须包含正确尺寸/边距或明确默认，不能引入第二套布局计算。默认生成 element GUID，若输入 stable authoring id 则只作构建/patch 引用，保留现有 GUID identity。新建资产通过 `ResourceMgr::CreateAsset/SaveAsset` 等正常路径，先验证整树与资源，再提交。`asset.inspect` 或 `ui.inspect_asset` 返回 authored tree 及可编辑字段；不要把 designer arranged rect 当作 runtime state。

### 3. Patch / Undo / Revision

提供 `ui.patch` 或已有 asset patch 的 widget 专用处理。操作包括 add/remove/reparent/reorder/rename/set_property/set_slot；按 GUID 定位，名称必须唯一解析才可作为便利 selector。更新不变节点时保留 GUID、类型和 children；新增节点使用新 GUID；删除子树必须明确并返回 diff。父子 cycle、跨 widget GUID、重复 ID、错误 slot、未知属性、非法资源拒绝。重挂载根据目标父容器 slot 规则转换或要求显式 slot，不能隐式吞掉布局数据。

先 clone/working tree → 计划 → 校验 → 预览 diff → revision/dirty 校验 → 原子内存提交/现有 asset 保存。复用 WidgetEditor 的 working copy/Undo（必要时提取薄领域函数，而非模拟鼠标）；若打开 editor 存在未保存修改且无法协调，返回 conflict。跨文件保存失败按 S0 规则回滚/报告。禁止直接写 `.alasset` JSON 绕过 `PostDeserialize`、资源绑定或 Undo。Patch 后 editor 刷新按既有 reload 机制处理，不保留 stale UI 指针。

### 4. 绑定 Scene HUD 和 Build 依赖

复用 World Outline 已有 Scene HUD 写入/Undo 语义，提供现有 Automation 路径或最小补充以绑定 `_game_ui_asset_guid`。不在 Play/Simulate 修改 authored Scene HUD；保存/reload 生效。Widget 树中实际纹理/字体依赖进入 BuildAssetGraph，元素 GUID 不得误算资产引用。动态 Widget 仍使用现有 BuildProfile `additionalAssets`（如未静态引用）；Agent 能明确配置/诊断，不另写 cook 系统。

## Validation / Acceptance Criteria

- [x] 通过真实公开 Automation 从零创建 HUD + PauseMenu WidgetAsset，包含嵌套容器、基础控件、真实纹理/样式字段；在 WidgetEditor 打开、继续编辑和保存，重开后结构/属性/GUID 一致。
- [x] Patch 局部文本、slot、reparent、reorder、add/remove，未改节点 GUID 稳定；Undo/revision/dirty conflict 真实有效，非法修改不会部分提交。
- [x] 无效 class/child/slot/资源、重复 GUID、非有限尺寸、树深/数量限制、路径 traversal 等有结构化错误；预览不写资产，失败无残留。
- [x] 绑定 Scene HUD 后 Play 由既有 GameUIService 创建真实实例，源资产独立；BuildAssetGraph 正确收集 Widget 与纹理/字体依赖，元素 GUID 不当资产引用，保存后 reload。
- [x] 相关 GameUIRuntimeSmoke、Asset/BuildAssetGraph/Script/Widget editor smoke、公开 Automation 创建/Patch 证据、build-debug PASS。涉及现有 Editor UI 修改时按主题规则验收；未执行的既有 M4.A 不继承为通过。

## Outcomes / Resume Protocol

交付领域 factory/asset authoring adapter、validator、Patch、binding 与测试，记录实际 schema/allowlist 和 shared requests。更新 S3 progress，独立 commit，M1 PASS 后 M2。

## Final M1 Acceptance Receipt

Domain gate PASS, `validation_context=approved_glue`; shared source/test/CMake hunks are excluded from the domain commit.
- Public create/Patch/preview/conflicts/save and actual HUD binding: m1-editor-20261204-17; native helper final102 and WidgetAuthoring final76.
- Actual Light/Dark HUD Inspector keyboard/Undo/Redo/Save/reimport: -17; independent Editor cold open and repeat: -18.
- Actual PauseMenu Light/Dark native open/edit/Undo/Redo/Save: -19; independent process -20 compares both persisted full trees/GUIDs.
- Actual Application/GPU owner and public HUD Play instance/lifecycle: native-owner-20261204-05 PASS38; graph-negative01 exit0; existing asset/script/runtime regressions as progress.md.
- Affected-theme assessment: m1-theme-native-assessment-20261204-01.json. Raw original PNG ROI presence/geometry PASS; earlier tool-preview missing-control conclusions withdrawn. No renderer/cache/thread workaround remains.
- Final full wrapper build-debug: m1-build-debug-20261204-03.log exit0. Source/binary/glue freeze: m1-freeze-20261204-02.
- Native Undo back to saved content previously restored revision without source data. The domain fix calls existing SyncRuntimeFromWorking in that branch; independent native/cold checks verify the complete tree and clean state.

Text fonts currently use native font roles/styles, without a persisted font-asset GUID field; no phantom font dependency was invented.
M2 multi-resolution/layout revision/routed game input and S4 Cook/Player remain separate gates.

## Review follow-up (M1 REOPENED)

Commit ab52b7b5 remains the historical domain delivery. Integration found raw-this copied-publication lifetime and invalid staged parent GUID gaps.
Both repairs are implemented; exact approved S3-IR-004 real joined Editor harness is applied as temporary glue.
Focused CPU120, actual owner42, WidgetEditor lifecycle69 and default Debug all PASS; Integration re-review remains pending. Previous native/visual receipts remain valid for their frozen source and are not repeated as proof of the new lifetime behavior.
M2 implementation stays held until Integration completes re-review.

Validation policy: batch related edits then compile only when needed; use the smallest direct defect regression first. Do not repeat unaffected passing
smokes/full Debug/native GUI/captures. Add checks only for new edits, failures or concrete unresolved risks; preserve source/binary identity and independent gates.
