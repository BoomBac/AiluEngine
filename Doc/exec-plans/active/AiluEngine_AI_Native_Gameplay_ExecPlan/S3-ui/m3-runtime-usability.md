# S3-M3 · 可复用 Widget、Style、动态 UI 与领域闭环

## Purpose / Scope

补齐 Agent 制作实际游戏 UI 最常用的复用与动态数据能力：HUD、菜单、背包/列表、简单动画反馈。优先已有 UI Style/Theme/Animation 实现；仅添加可由真实样例消费的最小能力，不实现完整 MVVM、通用表达式 DSL 或大型 UI 框架。

## Relevant Files

`GameUI.*`, `WidgetAsset.*`, `UIElement/Widget/UIManager`、现有 Style/Theme、Animation/UIAnimationSystem、容器与 List/Grid 控件、`ScriptUI.*`, WidgetEditor、AssetHandler/BuildAssetGraph/ScriptSystem（共享）。涉及公共 Editor 控件必须检查 UI design-system、layout 和实际 Light/Dark 回归。

## Implementation

### 1. 样式与 Widget 复用

先审计现有 Theme、UIStyle、UIBrush、资源和控件状态样式是否可持久化/共享。提供 Agent 可查询/使用的样式 token/复用资产：颜色、字体、间距、brush、普通/hover/pressed/disabled/focused 状态（以已有控件实际支持为准）。若已有可复用 Style Asset/Theme 直接沿用；否则新增最小 game-side style preset/asset，只包含有真实消费者的字段，明确优先级（控件 override > style > game default，按现有 resolver 收敛），不全局覆盖 Editor Theme。资产引用需 AssetRegistry/BuildAssetGraph 支持，缺资源有诊断。

Widget 复用优先 `WidgetAsset::CreateInstance`/CloneUIElementTree；支持实例化可复用的 row/card/menu 模板并在合法容器内插入。明确实例内部 element GUID 的命名空间与动态节点身份，不能让复制多个模板产生歧义 GUID；若嵌入同一 widget tree，应按现有 identity 规则 remap 子树 GUID，保留模板来源，不在运行时共享可变 UIElement。模板资产引用采用正常依赖闭包；不引入跨 widget 任意递归，拒绝 cycle、深度/数量超限。初版可采用复制式 template authoring（明确 copy 而非 linked prefab），运行时模板实例按原生 API 创建。

### 2. 动态列表与 Lua 控制

先列现有 ScriptUI 公开方法、控件类型与事件。补齐最小 typed handle API：创建/销毁/插入模板实例、定位子元素（GUID/path）、更新文本/图片/进度/显隐/enabled、需要的列表项点击与 Slider/CheckBox 等实际可用控件值；通用反射写入仅限明确白名单并复用 property setter/失效机制。没有必要新增通用脚本属性表达式。

实现简单数据驱动 list/grid（优先已有 ListView/Grid/容器和数据源机制）：数据包含稳定 item key、模板引用和受支持字段；增删/更新通过最小 diff，保留未改变 item 的 identity/selection/focus；若虚拟化能力不适合动态 game widgets，先限制合理上限的普通列表，报告上限，不重新写虚拟化。禁止每帧销毁重建整树。对事件订阅遵循 ScriptSystem owner 清理、GameUI generation 和已有 weak EventView；回调自毁、reload、切场景、删除列表 item 不泄漏，不访问 stale handle。

简单 binding：先提供 Lua typed API 和变动时更新（或现有数据绑定机制）；如确有需要，增加只绑定稳定字段→指定控件属性的最小 binding，不创建 MVVM/DataContext 全套。血量未变不触发 layout/paint invalidation；只读 runtime state 不写回 WidgetAsset。

### 3. 表现动画预设

复用 `UIAnimationSystem`/UIStyles 已有 Tween/presentation 语义。提供少量可配置预设（fade、translate/scale 等实际支持属性）、duration/easing、触发方式（show/hide 或按钮 feedback，按实际能力）、cancel/restart 行为、时间来源（明确是否受 game pause/time scale 影响）。不要新增动画系统或每帧更改会强制 relayout 的属性；不承诺现有系统不支持的 group opacity。Agent 可创建/使用预设并读取有效运行状态，重复启动/取消/销毁不产生悬挂引用。

### 4. 领域 E2E

从公开 API 创建 HUD、PauseMenu 和 10 项 inventory list，用样式复用与模板；Lua 更新血量/进度、动态新增/删除 item、菜单 open/close，读取真实状态；button action、键盘导航、blocking input、UI transition 均有断言。注入一个布局缺陷和一个事件/绑定缺陷，Agent/driver 用公开 inspect/validate/patch 与 Lua 修复，同一 replay 复验。禁止使用 Engine 源码改动修复 fixture；源资产与运行状态分离。

## Validation / Acceptance Criteria

- [x] 可复用样式与模板能从公开 authoring 接口使用，局部 override 有确定优先级；保存/reload/依赖闭包正确；Editor theme 不被 game preset 污染。
- [x] 动态列表增删/更新、item keys/GUID identity、事件、focus/selection 正常；空列表、容量、重复 key、错误模板、销毁/切场景/reload/回调自毁测试，无 stale handles 或 leaked subscriptions。
- [x] Lua typed value 操作、脚本热重载和 NoLua 构建（若受影响）；重复相同值不造成不必要的 layout/paint，有限压力测试验证不每帧重建树，不要求盲目优化到某性能数字。
- [x] 动画预设真实输出采样、暂停策略、取消/restart、销毁正确；不伪造表现层状态，截图及数值分开验收。
- [x] 真实公开 MCP 领域 E2E/缺陷修复、GameUIRuntimeSmoke/GameUIInputScalingSmoke/UIAnimationSmoke、相关 Editor 控件/Script regression、build-debug PASS；至少一个隔离 Cook/Player smoke 证明真实运行时依赖（已有 GameUIM4AcceptanceSmoke 优先复用）。涉及 Editor UI 改动时 B1 Light/Dark 原生交互/视觉通过。

## Outcomes / Resume Protocol

交付 Widget/Style/列表/Lua/动画预设最小工作流指南（API/ownership/lifetime/threading/data flow/失败行为/验证）、3 个 milestone commits、fixture/截图和共享 glue 请求。明确暂未支持的完整 MVVM/世界空间 UI 等。M3 PASS 后停止扩展并通知集成者。

## Architecture Constraints / Baseline / Target Outcome · implementation checkpoint

M2 final Integration PASS at29044653, approvalc065399d;19 shared paths/eight exact patches remain local. M3 starts only after that gate.
There is no registered game StyleAsset or per-Widget theme resolver. Initial presets copy persistent control override fields from existing WidgetAssets,
with local override bits winning. Templates flatten into ordinary asset trees, remapping every element GUID and retaining copy provenance; no linked recursion.
Runtime dynamic list uses existing ordinary VerticalBox/HorizontalBox child slots (128 items, bounded template/tree), rather than modifying Editor ListView.
Stable keys reconcile with staged new clones, MoveChild ordering and incremental Button channel changes. Runtime values never mutate authored source.
Script facade uses typed Widget asset values, existing value setters and complete Widget/list/item identities. Borrowed HUD lists/tweens need IR007 script-owner cleanup;
old copied Lua subscription callbacks need exact per-instance epoch. Both remain Integration-owned and are not locally invented shared implementations.
Animations reuse existing UIManager/UIAnimationSystem translation/scale/opacity presentation, real-time UI clock, explicit cancel/restart and honest playing/inactive state.

## Milestones / Current Milestone / Progress

Current S3 milestone is M3 VALIDATING (not passed). Implementation sequence within this gate: copy authoring/styles; keyed runtime/list+typed Lua; presentation;
then targeted native/NoLua/public MCP defect-repair and real isolated Cook/Player smoke. No later milestone is started before all M3 acceptance criteria pass.
The three S3 milestone deliveries remain independently reviewable; M1/M2 prior commits and all failed receipts are retained. M3 focused build/native receipts are recorded in progress.md; full public/Cook/actualPlayer acceptance remains pending.

## Decision Log / Surprises & Discoveries

Prefer baked Widget control presets over introducing a StyleAsset handler/global theme, and a simple bounded keyed container over virtualized Editor ListView changes.
Existing GameUIM4AcceptanceSmoke writes a player-stub, so it can support packaged-runtime closure but cannot alone prove actual Player.exe execution.
Real Player smoke must reuse the actual Player delivery runner or equivalent current executable path; do not relabel a stub as Player PASS.

## Validation / Known Follow-ups / Outcomes / Resume Protocol

Build only once related domain code, exact approved shared glue and fixtures are ready. New native targets plus affected Script/animation regressions, scoped NoLua,
public MCP E2E/controlled layout+binding repairs and actual isolated Cook/Player are required. Reuse old unaffected M2 PNG/theme/input phase evidence explicitly.
No full MVVM, custom renderer, global game theme, linked prefab graph, virtualized game list or new animation clock is added. These remain follow-ups.
Resume at this file + S3 README/progress and IR007; verify latest head/dirty/shared provenance. Outcome remains NOT_VALIDATED until actual receipts cover this gate.

### Current validation context

M2 identity final closure12e4f006 at14eecf43 supersedes the historical start baseline above. M3 uses12approved exact glue patches/21shared paths,
including IR010 manual Session reload synchronization. Native focused results and failed public attempts remain independently indexed in progress.md.
No game UI theme or Editor geometry was modified; unaffected exact M1/M2 Light/Dark/input/capture evidence is reused, never relabelled as new M3 visual proof.
Pending required gates: complete fresh public runtime with real animation output and input, actual isolated Cook/officialPlayer, PNG inspection, final freeze/review.

### Owner acceptance checkpoint / independent review pending

All five required domain criteria above have owner evidence. Source context is approved_glue12patch/21shared, not clean HEAD or integrated S4.
Native receipt: manifest.tests/m3-native-receipt-20261205-01/receipt.json; build aggregate plus necessary07 Editor/package_player increment.
Public: m3-public-20261205-03 authoring reuse + fresh08 complete runtime, exact saved trees, real input and animation output, natural Editor exit0/restoration.
Cook: m3-delivery-20261205-01 successful collect/build/verify/closure. Actual officialPlayer:03PASS/naturalexit0, exact01Cook inventory reuse.
Actual PNGs inspected separately from readback/numeric checks. Player source Assets isolation and all restoration/inventory checks passed.
Failures01..05/public06..07preflight and delivery01..02 remain retained. M3 owner validated; await Integration independent final gate before calling M3 final PASS.

### Final independent acceptance

Integration9d43b37384a822911a0e155fec1b007040fde3dc formally approves M3 PASS(approved_glue) at2dfd41a3.
Independent receipt and exact scopes are indexed in progress.md. All required criteria above are closed; no feature expansion or new native/build is authorized by this closure.
Preserve12exact patches/21shared paths outside domain commits. Formal branch integration and joint S4 wait for Integration's remaining domain gates.
