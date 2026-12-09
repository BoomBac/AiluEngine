# M4 — Human VFX Editor / Shared Authoring

## Purpose / Scope

交付实际可用的模块式特效编辑器：多 Emitter、实时预览、Inspector、曲线/Gradient、时间控制和模板。所有创作操作与 Agent 共享同一 VfxAuthoring / VfxAsset / VfxPreview。初期不实现节点图、复杂可停靠子编辑器系统或专用时间轴框架。

## Baseline / Relevant Files

`Editor/Inc/Widgets/AssetEditorRegistry.h`、`Editor/Src/Widgets/AssetEditorRegistry.cpp`（已有各资产 editor 注册）；`Editor/Inc/Editors/AssetEditor.h`、现有 Mesh/Material/BlendSpace/Animation 编辑器；`Editor/{Inc,Src}/Animation/AssetPreviewViewport3D.*`、`Editor/{Inc,Src}/Timeline/TimelineView.*`；`Curve.hpp`；M1 Authoring/Command、M3 Preview。优先适配现有编辑器 UI 体系与主题，不单独引入 ImGui 或另造 GUI 框架。

## 1. Layout / interaction

```text
┌ VFX Editor — Explosion.alasset ────────────────────────────────┐
│ Save | Undo | Redo | ▶ | Pause | Step | Restart | Seed | ×1.0 │
├──────────────┬─────────────────────────┬───────────────────────┤
│ Emitters     │ Perspective Preview     │ Emitter / Module Stack│
│ + Add        │                         │ Settings / Capacity   │
│ ☑ Fire       │   orbit / zoom / grid  │ Spawn                 │
│ ☑ Smoke      │   background / ground  │ Initialize / Shape    │
│ ☑ Sparks     │                         │ Update / Over Life    │
│ Duplicate    │   Alive / CPU / Errors │ Output / Material     │
├──────────────┴─────────────────────────┴───────────────────────┤
│ Time ruler  0s          1s          2s     cursor / loop range│
│ Fire        █████                                             │
│ Smoke         ███████████                                     │
│ Sparks      ███                                               │
└────────────────────────────────────────────────────────────────┘
```

结构示意，不要求像素级还原。基于 `AssetEditorRegistry` 注册 VfxAssetEditor，遵循 editor lifecycle、dirty 标记、关闭提示、主题与资源预览。支持资产双击打开、从资产/场景快速定位。组件 Inspector 可选择 VfxAsset、配置 seed/播放参数并控制实际场景实例，不直接修改共享 VfxAsset runtime 状态。

- Emitter 列表：创建、删除（现有 Undo）、启停、重命名、复制、重排、solo 显示；ID 保持稳定，复制生成新 ID。支持多 renderer 的添加/删除/配置。用户切换选中项不改变资产 revision。
- Module Stack 固定顺序：Emitter Settings、Spawn、Initialize、Shape、Update、Over Lifetime、Output；显示 enabled flags / supported state，折叠组；仅展示当前后端可用参数。GPU backend 仅作为未支持状态说明，不出现可执行假选项。
- 参数编辑：复用现有 property widgets（bool/enum/vector/float/asset picker/color），显示 Schema 的单位、范围、默认、提示与错误。支持 constant/random range；可输入 HDR RGB 并独立 alpha。texture/material picker 使用现有 asset picker 和类型检查，不增加资源管理器。
- Timeline：复用 TimelineView 的 time ruler/seek/zoom（若结构不适合，先最小 time ruler）；每 emitter 表示 start delay、发射 duration、最大预期 drain 区间，区分发射与仍可见粒子的时间；loop 标识。拖拽 burst/延迟/时长通过 authoring patch。播放/暂停、step、restart、seed、速度、prewarm、循环预览、固定时间 seek 调用 M3 session；显示 actual tick/time 和 pending 状态。
- Preview 复用 M3 同一 runtime / capture，支持 orbit/zoom/pan/reset、ground、背景、isolate、显示 bounds/particle count/诊断，不通过 UI 独立推进粒子。资产变更触发一次 session restart/rebind（drag 时可 throttled preview draft，commit 后统一版本），保持固定 camera/seed/播放配置。

## 2. Curve / Gradient Editor

优先检查现有动画曲线 UI 是否能复用；数学使用 M1 curve evaluation / `Curve.hpp`，不要为每种曲线复制插值代码。

- 显示归一化 age [0,1]，标明值单位，适配数值范围；支持选 key、add/remove/move、数值输入、排序约束、Linear/Hermite（只显示实际实现类型）、constant endpoint。M1 若未支持 Hermite，本期可保留 Linear，不构造不可用 UI。
- Gradient：颜色与 alpha 展示；可用 RGBA key 的单列表而不是两个独立模型；支持 HDR 颜色数值输入、色条、位置/alpha 编辑。预览颜色映射仅供显示，保存原始线性 HDR。
- Random between curves：两条 curve 编辑和区间预览，M1 支持时启用；固定随机系数的语义在 tooltip 中说明。
- 拖动交互用 local draft 值或 edit transaction 开始/结束，避免每个 mouse move 一个 revision/Undo/asset save。commit 时校验一次完整 key 列表并经 M1 command，失败恢复原值，Escape 取消。Agent 同期修改导致 revision conflict 时刷新/提示，不覆盖对方修改；不允许 UI 直接写 raw mutable pointer。
- 提供模块默认/复制粘贴（只复制允许字段）、常用曲线 preset（fade out、fade in/out、grow/shrink），应用 preset 是普通 patch，不是另一套存储格式。

## 3. Templates / Agent parity

以现有 `.alasset` 示例或小型 canonical body template 提供 blank/fountain/fire/smoke/explosion（从 M2/M3 已验收资产提炼）。Agent 能从 asset.query/inspect 或 vfx.describe 的示例发现模板，复制创建时使用新 asset GUID、Emitter ID，引用现有资源；不能将所有模板隐藏在 GUI 专用静态函数里。

提供一个最小真实工具示例（创建 explosion、patch smoke、capture），可放在项目文档或既有 Agent skill/tool-help 位置；不要为此做第二套 MCP server、插件或大量手写 schema 文档。验证 `automation.list_methods` / vfx.describe 返回能力，与实际 UI 一致。

针对 GUI 功能逐项检查：Add/duplicate/delete/reorder emitter、renderer 编辑、曲线 key、颜色、素材、参数模式、播放、预览/capture、保存均有等价的 Agent 入口。确实只属于个人 UI 状态（窗口布局、折叠面板、鼠标悬停）不需要向 Agent 暴露。若需要新增字段，同一 typed model、validator、schema、patch、GUI 同时更新；禁止出现 GUI 专有持久化字段。

## Validation / Acceptance Criteria

- [x] 不改 C++/HLSL，仅通过 GUI 创建多 Emitter 爆炸、烟雾或火焰，曲线与材质可编辑，保存/关闭/重开结果一致。
- [x] Agent create/patch 后打开同一 VfxAssetEditor，显示新状态；GUI 编辑后 `asset.inspect` 返回同一数据；两个客户端同时基于旧 revision 修改时不静默覆盖，错误可恢复。
- [x] 对曲线拖动、颜色编辑、添加/删除/复制/重排 emitter、renderer 变更分别验证单次 Undo/Redo、保存与重新加载；非法范围/资源类型有清晰错误。
- [x] Timeline seek、pause、step、restart、seed 修改与 M3 Agent preview 相同 tick/simulation 摘要；持续拖动不会无限重启作业或阻塞 Editor；关闭 editor/session 后资源释放。
- [x] UI 能显示 capacity/Alive/dropped/resource readiness；同一错误由 Agent 与 GUI 获得相同诊断来源；播放真实 scene 不受独立 Preview 操作影响。
- [x] 完成 authoring parity matrix（每个持久化编辑字段、Agent 操作、UI 入口、测试结果），未知或尚未实现能力明确不可用。未新建通用 VFX Graph 或重复 Editor API。

## Outcomes / Next Step / Resume

提供 UI 截图、模板、GUI/Agent 交替修改记录、parity matrix，更新 progress.md。M5 增加组合功能时，必须同时增加对应 authoring schema、GUI 与 Agent 支持，不留下 UI-only 能力。


## Implementation receipt / current gate (2026-12-07)

**M4 ACCEPTED.** [m4-validation-report.md](m4-validation-report.md) maps the six criteria to build18,120 real-control/lifecycle checks,12 GUI/Agent
numerical comparisons, complete hidden native-message authoring/Capture and final Light/Dark PNGs. Field coverage is in
[m4-parity-matrix.md](m4-parity-matrix.md). Physical input and exhaustive theme-state/artistic/performance certification are not claimed.
The alleged blank preview was a visual misreading, disproved by original hashes/RGBA; no rendering fix is claimed. M5 has not started.
