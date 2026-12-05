# S3-M2 · UI 语义树、布局诊断、预览和真实交互

## Purpose / Scope

把真实 UI 状态与布局结果暴露给 Agent，支持多分辨率 preview/validation 和通过正常输入路由的交互测试。Screenshot 表达视觉，Semantic Tree 表达实际可交互状态，两者均有独立证据。

## Relevant Files

`GameUI.*`, `UIElement.*`, `Widget.*`, `UIManager`、`UILayer`、各实际 Layout/Slot/HitTest API、UIRenderer/viewport transform（仅必要只读接入），WidgetEditor Preview/ValidateWorkingAsset、AutomationGameplayService/GameplayRunSession、ViewCaptureService（共享）。先读 game-ui/ui-layout、render-frame-validation 与 editor visual validation。

## Implementation

### 1. Semantic Tree / Runtime Snapshot

建立小型原生只读 inspection value type，由 existing GameUIService/Widget/UIElement 提供。按 widget handle/asset GUID/name、element GUID/path selector 分页/有界返回；多个实例同名返回 ambiguity，不泄露指针。最小字段：widget instance index/generation（run scoped）、asset GUID/revision、ownership、layer、visibility、blocking、viewport/design size/scale/offset、focus scope；element GUID、name/type/semantic role、parent、children order、text/value、effective visible/enabled/focusable/focused、hit-test flags、actual arranged rect、transform/scissor/clip、viewport pixel rect（明确坐标系）、interactable/occlusion（只有实际证据才返回 true/false）。

- 区分 local/arranged/design/pixel 与 Editor GameView host subrect；从真实 transform/clip 计算，不能直接把 raw CanvasSlot 当实际像素坐标。
- effective visibility/enabled 需考虑父链，真实 focus 与 UIManager scope；装饰控件与交互控件不同。`interactable` 以既有 HitTest/InputRoute 语义或具体点 probe 为依据，不能只用 visible&&enabled 猜测；无法判断的遮挡为 unknown，并返回已检测依据。
- 采样在 UI Tick/Measure/Arrange 完成后、owner thread，携带 layout_revision/frame_id/run_step。若 `gameplay.step` 完成但 UI layout 未完成，返回 not_ready/stale，使用现有 frame/capture 请求或安全的 next layout barrier；不直接在 RPC 里递归 Tick/Render/Present。
- `ui.inspect` 可用于 authoring preview 或 live instance；通过 S0 `gameplay.snapshot domains.ui` 汇总。默认少量摘要，指定元素才读细节；无 observer 不常态构造全树 JSON。

### 2. 多分辨率 Preview / Validate

复用 `WidgetAsset::CreateInstance`、`GameUIService::ComputeViewportTransform`、WidgetEditor preview clone、真实 measure/arrange/clip。支持输入设计尺寸、目标 pixel resolution、scaler、match 参数、mock values（按已存在控件 GUID/name，使用 setter）；只改独立 preview clone，不污染 active scene、源 asset/working copy。允许 CPU layout validation 和真实渲染 screenshot 两种独立操作。

建议 `ui.validate_layout` 支持 1920×1080、1280×720、3440×1440、800×600、竖屏 1080×1920（竖屏为约束测试，不保证所有 desktop widget 必须适配；按目标 profile 定义要求）；覆盖实际 scaler 和 DPI 1/1.5/2 的已支持路径。报告每个目标 resolution、actual rect/clip/visibility 与 diagnostics。

检测：无效/非有限尺寸、元素实际可见区域越界、文本 glyph/measure 超出可用布局（按 wrap/ellipsis/clip 预期解释）、资源缺失、重复名称歧义/GUID、按钮无 hit-test 可达点、焦点导航不可达；兄弟重叠、故意裁剪/ScrollView 外内容、装饰 overlay 不一律 error。报告 code、element GUID/path、actual/expected rect、severity、建议；遮挡或焦点可达性无法可靠证明时标 warning/unknown。已有 ValidateWorkingAsset 检查抽取复用，不维护两套规则。

Preview capture 使用真实 GameView/preview surface 与现有 capture transport，receipt 记录 asset revision、viewport/scaler、frame/layout revision 和 PNG；不得用静态 mock HTML/SVG 替代实际效果。限制 resolution/请求数，正确 cancel/destroy preview。

### 3. Semantic Interaction

提供 `ui.interact`（S0 方法名可调整）支持 pointer_click、focus/navigate/submit/cancel；文本输入仅当目标是已有支持的 InputBlock 等控件且走真实 input 路由。元素 selector 解析实际 rect，选择合法且可 hit 的点，然后通过现有 `UILayer`/GameUIService input dispatch 或测试用真实 window input，模拟完整 down/up 和 capture/focus 过程。不能直接调用 `Button::OnMouseClick`、`Delegate::Invoke` 或 Lua handler 作为点击验收。导航可用现有 `Navigate/SubmitFocused/CancelActive`；按需记录真正的键盘/手柄路径和 UI blocking 状态。

区分 semantic action 与物理鼠标路径：focus element 若直接用现有 focus API，只证明该 focus 操作，不称 keyboard navigation PASS。返回 target/hit element、route result、consumed/blocked、action receipt/frame、actual focus、诊断；目标被遮挡/disabled 时不触发事件。真实按键/桌面验收遵循资源锁。补齐 `gameplay.assert` 中 widget visible、element text/value、focus、layout_valid（匹配 revision）、ui event occurred 等小量断言，复用原生状态和事件，不能通过视觉猜测。

## Validation / Acceptance Criteria

- [x] HUD/Popup Semantic Tree 含真实 element GUID、rect/clip/focus/text/value；runtime 两实例及 asset/preview 隔离，destroy/reload/scene switch 后 stale handle 明确失败；未完成布局不会返回旧状态假装当前。
- [x] 多分辨率/scale/DPI fixture：anchor 正常、故意固定坐标越界、长文本、裁剪/ScrollView、重复 GUID/名称、丢纹理、被遮挡按钮、不可达 focus；正常 case PASS，缺陷 case 命中具体诊断，有意裁剪不误报 hard error。
- [x] 真实 UI 预览 PNG 与相应 layout/asset revision 对齐，1920×1080、3440×1440、800×600 至少各一；逐图检查可读性、相对布局。按指定 fixture 验证竖屏，不强行要求所有 UI 适配未声明目标。
- [x] 正常按钮触发 Lua 回调，遮挡/disabled 按钮不触发；HUD 空白区域 input pass-through，Popup 阻断 gameplay，关闭后恢复；键盘导航和模拟手柄，真实桌面输入至少一次。旧 GameUIInputScalingSmoke/GameUIRuntimeSmoke 回归。
- [x] 公开 Automation/MCP 运行、UI snapshot/assert/capture（不伪造 click）、build-debug PASS；视觉检查与自动化行为检查分别记录。M4.A 历史未验收项不等价本轮 PASS，物理手柄非本轮必需，模拟与真实键鼠证据明确。

## Outcomes / Resume Protocol

交付 semantic snapshot/validation/preview/interaction、独立数据及截图报告、公共接入请求。记录实际可观测性边界（例如不支持复杂遮挡证明）。更新 progress，独立 commit，M2 PASS 后 M3。

## M2 validation checkpoint · 2026-12-05

Required domain gates PASS using approved_glue. See progress.md final M2 table and manifest.tests/m2-freeze-20261205-01 for exact source/binary/glue scope.
Integration independent review remains separate. Stable layout-version frame and current natural preparation are independent clocks; actual capture/readback frames
are recorded separately. Editor host mapping is supplied by the existing real GameView route, never inferred from direct Widget.InputWindow alone.
The public driver uses reversible public Camera/HUD setup and actual SendInput. Failed attempts are preserved, and passed phases are reused only with explicit provenance.
