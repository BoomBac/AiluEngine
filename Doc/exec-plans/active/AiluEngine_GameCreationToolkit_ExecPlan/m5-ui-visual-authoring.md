# M5 — Declarative Game UI & Visual Presets

> M5 PASS · 2026-12-16。本轮停在 M5。前置 M4 PASS。将引擎现有 UI 与渲染功能包装为 Agent 易创作的少量、可编辑、即用能力。

## Purpose / Scope / Non-goals

实现 Python 声明式 Widget builder → 真实 WidgetAsset；复用 Lua UI 数据和交互，提供样式/布局快捷方式。提供少量视觉环境预设，提升普通场景的首轮呈现。不是 HTML/CSS Runtime、不是新 UI renderer、不是新材质/后处理算法、不重构已有 UI layer。

## Baseline / Relevant Files

`Doc/architecture/game-ui.md`（WidgetAssetValidation、GameUIService ownership、scale mode/input）、`Doc/architecture/content-authoring.md`、`Editor/Src/Assets/WidgetAuthoring.cpp`、`Editor/Src/Automation/{AutomationUIService,AutomationUIPreviewService,AutomationContentService}.cpp`、`Engine/Inc/UI/{GameUI,WidgetAsset}.*`（实际位置核对）、布局/Style 控件及 Lua bindings、`Test/NativeUIUsabilityAcceptance.py`、`Test/GameUIRuntimeSmoke.cpp`、`Engine/Res/ProjTemplate/`。
视觉预设先读当前 Scene environment / light / camera / postprocess owner 和现有渲染展示模板；禁止引入同名配置子系统。使用既有 UI preview 和渲染 capture。

## Architecture Constraints / Target Outcome

### A. Widget Builder

Python 层构建 typed AST（仅 SDK 内存数据）与 leaf/container/slot 描述，再降为现有 WidgetAsset body，通过正式 `asset.create kind=widget` 或已存在的 Widget authoring 更新事务提交。直接支持 Text、Image、Button、ProgressBar、可用 row/column/canvas/border 等现有布局；Grid/List/数据模板只有 owner 已具备时接入，第一版允许用 builder 展开固定数节点。不能发明底层 child slot 语义。调用真实 WidgetAssetValidation 之前做快速诊断，返回 source node id、path、实际/期望 slot、错误码。
例如（新 SDK 期望接口，不是当前 Lua API）：
```python
hud = UI.column(id="hud", padding=16, spacing=8, children=[
    UI.text("金币", id="title"),
    UI.text("0", id="balance"),
    UI.progress(id="capacity", value=0),
    UI.button("建造", id="build_button"),
])
game.ui.create("project://UI/HUD.alasset", hud, design_size=(1280, 720))
```
- 显式稳定 node IDs 映射为现有 element GUID（沿 owner 提供的方式）；绝不把 node id 当 runtime handle。相同内容重复编译应复用已有资产或明确 no_change。
- 正常编辑器和 Agent 修改权威 WidgetAsset；更新只通过 existing edit/transaction/revision 校验，若缺安全更新接口，先增加窄的现有 WidgetAuthoring owner patch（不可整文件 blind overwrite）。若仍不支持 in-place 更新，则明确创建新版本 + 受控换绑，保留旧资产，不把丢失手工改动当成功。
- 绑定 UI 由正常 Lua 小段代码使用当前公开 API、按钮 callback、现有 data API、element GUID/path；不在 Widget 资产中加入另一套表达式求值器。样板 Lua 可由 SDK 输出到 project-local 正常 ScriptAsset，并按 M2 生命周期清理订阅；借用 scene HUD 与独立 menu 实例明确区分。
- 保留现有 scale mode，支持设置 design/reference resolution；检查 16:9、16:10、窄一些的窗口，真实 GameView/Player hit-test 与截图一致。能力不足时明确 layout unsupported，不通过截图猜最终布局。
- 至少两种布局风格（经营仪表面板、暂停菜单）。字体、颜色、间距、按钮状态统一引用 existing style/theme；主题不修改 Editor 全局主题或共享 runtime 资产。提供简短 builder examples。

### B. 环境视觉预设

第一版仅三套：Stylized Outdoor、Cozy Interior 和 2D Unlit（或 checkout 对应可用路径）。每套为可读配置/recipe 样例，包括现有 sky/ambient/light、shadow、exposure/tonemap、AO/Bloom/Fog（实际支持才写）、适用相机、默认质量档。使用真实已有 component/asset/global owner；通过 SDK 预览、明确应用目标和 affected fields。不能调用 Editor 私有配置改动所有项目，不能把 presets 写进 Renderer 热路径。
应用默认创建/修改工具拥有的光源/环境设置；用户手工改过的字段按 revision 冲突处理。若是全局项目配置要独立展现 diff 并显式授权。重复应用同 preset id 不复制无限光源。3D preset 同一测试场景固定视角对照，2D 正交/Unlit 不被环境雾压黑，关闭/切换恢复既有配置（只承诺可恢复的 owner 范围）。unsupported 无效项诊断而不是静默忽略。
视觉方案以合理亮度、清晰阴影、主体可读为目标，不承诺某种真实商业游戏画风；优先现有引擎能力而非新增效果。

### C. 真实案例

基于 M4 park 创建 HUD（余额、游客/容量进度、设施按钮、暂停/恢复）和暂停菜单，绑定 M4 economy/placement 事件，通过实际 GameView/Player 输入操作；不只检查预览 mock。用户手工改 Text/布局后 Agent 增加新按钮，验证保留或明确报 revision conflict。用同一 3D 场景对比基础与两种 3D preset，另外用简单 2D sprite 验证 Unlit。保存重开后 UI 与场景属性一致。

## Validation / Acceptance Criteria

- [x] Builder 产生真实 WidgetAsset，Editor 可打开和编辑；重开保存/资产引用/GUID 正确。非法 slot、重复 id、错误图片引用、多版本/用户改动冲突有定位。
- [x] HUD 值实际更新、按钮真实命中、暂停/恢复可操作，至少三种窗口比例，真实 capture + layout/hit-test 证据；实例销毁和脚本重载没有重复订阅。
- [x] 三个 preset 应用、保存/重开，3D 对比真正截图、主体清晰，无新增 Renderer 架构；2D Unlit 正常、相同 preset 重复应用无重复实体。
- [x] 原生 Game UI preview、相关 runtime test、M4 park Cook/Player（若 UI 影响交付）通过。性能/视觉结论注明环境；更新 progress PASS。

## Known Follow-ups / Outcomes / Resume Protocol

虚拟化大型列表、复杂响应式布局、rich animation、动态 UI 生成和额外预设应由实际创作证据驱动。保留原 WidgetAsset 为唯一权威。初始 NOT_RUN；最终验收 PASS，证据与历史失败见 progress.md 的 M5 final acceptance。

## Outcomes — 2026-12-16

已交付 `ailu/ui.py`、`ailu/visuals.py` 和 `examples/ui_kit/`；使用方法见 Toolkit 的 ui-authoring.md/visual-presets.md。
最终 ui-run08、presets-run03、WidgetEditor02、完整CPU/GPU回归、84个Python合同及Debug构建通过。WidgetEditor实际打开/编辑/保存/磁盘读取独立于Dock视觉；后台Player键盘输入独立于Editor语义pointer_click。详细证据、失败保留及NOT_RUN边界在progress，不以PNG存在替代行为。

本次没有新增UI renderer或Renderer预设热路径。连续多尺寸字体缓存上限、窄窗口遮挡、非管理环境字段与物理前台输入边界保留，不扩大保证。M5完成后等待用户另行授权后续阶段；本轮不进入M6。