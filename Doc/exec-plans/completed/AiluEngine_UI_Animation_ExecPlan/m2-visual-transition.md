# M2 — Visual Transition & Element Opacity

> 前置：**M1 全部验收通过**。只读取 README、progress、当前 M2 文档。不能以补做 M1 基础能力来“绕过”前置失败。

## Purpose

在已有 Tween/Presentation 基础上完成实用 UI 交互动画：Theme 状态过渡、Button（包括子文本）背景/边框/内容色平滑变化，及可由 Tween 控制的元素级透明度。实现视觉动画而不破坏样式解析和缓存。

## Scope

- 扩充 `EUIAnimProperty`：Opacity（或 OpacityMultiplier）、Background Tint、Border Color、Content Color；可选 Border Width、Corner Radius（如果已有 DrawVisual 能安全支持）。
- 将视觉状态切换转成可中断的 Present Style Tween；**第一批只接入 Button**，其余控件沿用直接切换直到验证成功。
- Theme Transition 配置和序列化/Theme Revision 处理。
- 元素级 Alpha 的继承绘制，覆盖 Text / Image / Quad / Border 等常见路径。
- 颜色插值、兼容性、状态优先级和中途切换测试。

## Non-goals

- 不做色彩空间转换的重构、不做 brush texture 交叉淡入、不对 BackdropBlur 多帧重建算法动手。
- 不支持真正的 Group Opacity；不做文字内容/字号/间距布局动画。
- 不要求所有控件自动进入 Transition；不全面替换所有 `GetCurrentVisual()`，先限定已接入控件与通用绘制上下文。

## Architecture Constraints

- **Style 只提供目标值，不持久保存逐帧结果**。当前视觉数值放在非序列化 Presentation 中；动画不得触发 `ResolveStyle()` 每帧重新执行。
- `GetVisualState()` 的逻辑优先级 Disabled > Pressed > Hovered > Focused > Normal 完全不改变。
- Theme 和 Local Override 先得到 resolved style。状态动画读取目标 `GetVisual(new_state)`，但新动画的 `from` 必须来自当前真正呈现的值。
- 同属性优先级：explicit Tween > Theme Transition；explicit Tween 期间 Theme 目标变化后必须保留最新目标，explicit 结束后回到最新 Theme/状态，不可跳回过期快照。可采用“暂停 Theme 通道 + 结束时重新采样”或“显式 Tween 取消 Theme 同属性实例”的简单方案，但必须有测试。
- 状态动画默认关闭或 0ms（存量主题不变）；启用时 opt-in，建议 Hover 100–140ms、Pressed 70–100ms；具体时间由主题配置，不强制写死在 Button。
- Color 数据遵循 `UIControlVisual::_content_color` 的 runtime 线性空间；不要把 sRGB 序列化格式的值直接当插值空间。
- Alpha 不改变 hit test/Focus/Visibility；Alpha 为 0 的元素仍可能接收事件，只有业务明确设置 visibility/input 才禁用交互。

## Baseline

- `UIControlVisual` 现有 `_background`、`_content_color`、`_border_color`、`_border_width`、`_corner_radius`，**没有** `_opacity`。
- `UIControlVisualOverride::_opacity` / `SetOpacity()` 已存在；`ApplyTo()` 没处理 `_opacity`，其余字段按 mask 应用。
- `EUIBrushType`：`kNone`、`kColor`、`kTexture`、`kNineSlice`、`kBackdropBlur`；非颜色刷子不能随意按普通颜色混合其资源身份。
- `Button::RenderImpl()` 读取 `GetCurrentVisual()`，随后将 `_content_color` 直接赋给其 `_text->_color`，再绘制视觉与子节点。
- 状态 setter 只 `InvalidatePaint()`；控件的 `EnsureStyleResolved()` 路径有 Theme Revision 和本地 override。

## Target Outcome

```cpp
// 目标风格示意，具体成员放入 UIButtonStyle 或其适合的通用 Style 结构。
struct UITransitionStyle
{
    f32 _duration = 0.0f;                      // 默认关闭，保证旧 UI 不变
    EUIEase _ease = EUIEase::kOutCubic;
    u32 _property_mask = 0u;                  // 例如 background/content/border
};

// Theme 指定某 Button Style 使用 transition 后：
// Normal -> Hovered (0.12s) -> Pressed (0.08s) -> Normal
// 每次状态切换从当时已呈现的值继续，不闪跳、不重排。
```

透明度语义明确拆分成两种：

- `UIElement` 自身的 opacity（0..1，默认 1）和动画 Presentation opacity multiplier（默认 1）；用于任意节点的 Fade。
- `UIControlVisual` 的可选 `_opacity`（默认 1），用于 Theme / Local Style 的视觉状态透明度；M2 需要确定它如何传播到该控件的子文本，不能只让背景渐隐。

推荐渲染语义：有效 Alpha 在进入 Element Render scope 时根据**父 scope × 本节点元素 opacity × 当前呈现视觉 opacity**计算，再由统一 draw 路径应用一次。不要一边修改 `visual` 颜色 Alpha、一边又在 `DrawVisual()` scope 中乘，导致二次衰减。这个策略必须在代码中明确并用重叠文本测试验证。

## Relevant Files

- `Engine/Inc/UI/Style/UIStyles.h`、`Engine/Src/UI/Style/UIStyles.cpp`
- `Engine/Inc/UI/Style/UITheme.h`、`Engine/Src/UI/Style/UITheme.cpp`
- `Engine/Inc/UI/UIElement.h`、`Engine/Src/UI/UIElement.cpp`
- `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`
- `Engine/Inc/UI/Basic.h`、`Engine/Src/UI/Basic.cpp`
- `Engine/Src/UI/Container.cpp`、`Engine/Src/UI/TextRenderer.cpp`
- `Editor/Src/Widgets/EditorTheme.cpp`、`Editor/Src/Widgets/StyleThemeEditor.cpp`
- M1 新增动画代码、反射生成工具及相应生成文件。

## Milestones

此文件只包含 M2。执行顺序 M2-0 → M2-1 → M2-2 → M2-3 → M2-4。

### M2-0：绘制路径审计（不先改代码）

1. 列出 `UIRenderer::DrawVisual` / DrawText / DrawImage / DrawQuad 等绘制入口和 Alpha 应用点，确认各 Brush 类型最终写入哪个 Render Node/Vertex。
2. 检查 Text、Icon、Image、Button、Border、Canvas、Popup 的 RenderImpl 中，谁读取 `GetCurrentVisual()`，谁直接读取 `_resolved_style` 或 `_color`；找出 M2 需要接入的最小集合。
3. 检查 Alpha 混合的 straight vs premultiplied 约定及 clipping/stencil；不允许修改混合模式仅为兼容动画。
4. 定下 opacity 一次性合成点（建议 UIElement Render scope + renderer 统一 draw），并写入 `progress.md` 的新 Decision。

**阶段检查**：有一张小表明确 Draw 类型、入参颜色、现有混合位置、拟应用 scope Alpha 的具体函数；确认不会双乘。

### M2-1：Present Style 及颜色插值

1. 让 `UIAnimationSystem` 支持 `Color` / `Vector4f` 插值（若未做 Border/Corners，则只实现 Color）。
2. 在 `UIElement` 增加只供动画读写的 `GetPresentedVisual()` 或等价非临时接口：无动画时返回 resolved 当前状态视觉，动画时返回稳定存储的 Present Visual。避免返回局部 `UIControlVisual` 指针。
3. `UIControlVisual` 的 `_background` 是 Brush：仅当 `from._background._type == to._background._type` 且相应资源语义兼容时，允许对 `_tint` 做颜色插值；Texture GUID、UV、Slice、BackdropBlur 资源属性不可插值。否则在选定时点**离散切换**，保持兼容（推荐立即更新非插值字段）。
4. `_content_color`、`_border_color` 按线性颜色插值；如包含 `_border_width/_corner_radius`，需要 clamp 非负并确认绘制 API 接受 Vector4f。
5. Render 使用实际 Present Style，样式数据不能每帧被写回 Theme 或 Local Override。

**阶段检查**：Normal/hover 中途修改 Theme 目标后，下一帧可以平滑收敛到最新目标；无 transition 时直接跳到新样式，视觉与旧代码一致。

### M2-2：Theme 状态过渡与 Button 集成

1. 在 `UIButtonStyle`（或已验证更合适的每控件样式结构）增加可序列化的 `UITransitionStyle`；不要在每个按钮实例重复分配大型配置。
2. `SetHovered/SetPressed/SetFocused/SetInteractiveEnabled` 等状态变化触发通用 `OnVisualStateChanged(old,new)` 或等价小型方法；避免在每个 setter 重复过渡逻辑，同时保留原 `InvalidatePaint` 语义。
3. `OnVisualStateChanged` 应在 Resolve Style 最新状态之后取 `to`。若 Style Dirty，需要先 `EnsureStyleResolved()`；**不得每帧重复 resolve**。
4. `from` 采样当前 Present，而不是旧状态目标。无对应 style / 时长为 0 / 禁用 transition 时立即切换并清理 stale Transition 实例。
5. 将 `Button::RenderImpl()` 的 `GetCurrentVisual()` 改为 Present 视觉，确保 `_text->_color` 同帧使用同一个 `_content_color`；可抽取小 helper 供后续 Text/Icon/CheckBox 接入。
6. Hover → Pressed → Hover → Normal 快速往返；Disabled 立即禁止交互而不是等动画结束。Focused state 仍遵循现有优先级。
7. Theme 热更新与 Widget 重新挂载：应从当前 Present 调整到新 resolved 目标，或在 Revision 变化时明确 snap；选择一种一致规则并增加用例。

**阶段检查**：Button 背景与文字不出现不同步；同一 property 的 explicit Tween 生效期间不会被 Hover Transition 抢写；短时间内多次触发状态不发生颜色瞬跳。

### M2-3：元素级 Opacity 与绘制继承

1. 新增 `UIElement` 元素 opacity 或使用既定 Base/Presentation 模型，默认 1；为 Tween 开放 `kOpacityMultiplier` 或 `kOpacity`，明确它是乘数还是绝对值，API 不得混淆。
2. 若将 `_opacity` 加入 `UIControlVisual`，按项目的反射生成流程处理 `APROPERTY`/`.gen` 并修补 `UIControlVisualOverride::ApplyTo()` 对 `kOpacity` 的处理；旧 Theme 加载时默认 1。
3. 在 `UIElement::Render()` 入口 push 一个轻量的 Renderer Paint/Opacity scope，离开时 pop（异常/提前 return 路径安全）。子 Render 继承父 Alpha；至少验证 Text、Image、Quad、Border、Icon、普通 Brush。
4. 允许每个 draw 的 Alpha 只在最终提交前乘一次；不得直接永久写回 Text `_color.a` 或修改共享 Material/Brush。
5. Opacity Tween 应触发 **Paint Dirty 而非 Transform/Layout Dirty**。即使 Widget 为 `kOnDemand`，Paint Build 也必须响应 Dirty；不可假设 `Widget::Update()` 必须执行才能绘制。
6. `opacity=0` 时仍保持逻辑交互语义；若绘制路径决定跳过 draw，应避免意外跳过子组件状态与脏标记清理。
7. 不把 Element Opacity 描述成真正 Group Opacity：两层重叠半透明图形不等价于先合成后整体淡出，文档和测试中应注明。

**阶段检查**：父 0.5 × 子 0.5 → 最终子 draw Alpha 0.25；淡入时文字与背景同步变化；重复绘制/缓存播放不残留上一帧 Alpha；裁切/图片显示无异常。

### M2-4：回归与 Theme 存储

1. 验证已有深色/浅色 Theme 读取行为一致；未配置 transition 的旧控件无视觉行为变化。
2. 使用已有 StyleThemeEditor（如已支持相应字段）展示/调整配置；不为了 UI 配置工具单独增加复杂控制器，至少 Theme JSON/序列化支持即可。
3. 完成 4 种按钮场景：普通 Button、嵌套 Canvas 中 Button、含 Text/Icon Button、禁用/焦点边界状态；做快速鼠标反复穿越的测试。
4. 跑颜色/透明度/Theme revision 自动化或最小调试样例；记录 100 个并行颜色 Transition 的性能数据。
5. 核对 `.gen` 文件由生成器正确生成；旧 Asset 反序列化不会报错或默认 opacity=0。

## Current Milestone

M2：PASS / USER_ACCEPTED。2026-11-04 用户明确确认“M2测试通过”；既有自动化、Debug 构建、图像/像素和性能证据均通过。M3 前置已满足，本轮只收尾 M2；详见 `progress.md` 与 `m2-validation.md`。用户要求不抓帧、自行确认继续有效。

## Progress

将所有真实实施进度、验证、Commit、阻塞写入 `progress.md`；M1 未通过时不得更改 Current Milestone。

## Decision Log

必须明确：`UIControlVisual::_opacity` 与元素透明度的组合方式；Scope 在哪里生效且不双乘；Brush 属性不可插值时的离散策略；Theme 热更时的过渡行为；explicit 和 Theme property 竞争规则。

## Surprises & Discoveries

- 现有 `UIControlVisualOverride::SetOpacity()` 并不意味着 UI 已支持 Alpha；从 Visual 数据到实际绘制 Shader 路径必须完整贯通。
- Button 的 `_text->_color` 由父 RenderImpl 直接写入，不一定经普通 Style Resolve；接入 Presentation 时要处理这种特殊路径。
- UI Brush 可能引用 Texture / NineSlice / BackdropBlur；所谓“背景颜色 Tween”不能被实现成盲目 `Lerp(UIBrush)`。

## Validation

**全部 PASS 方可进入 M3**：

- [x] `Button` Normal/Hovered/Pressed/Focused/Disabled 过渡正确，快速打断无瞬跳。（Widget 事件回归通过；用户先确认移出释放通过，再明确确认“M2测试通过”。）
- [x] Button 文本、背景、边框同帧使用一致的 Present 值；Hover 淡入能看见连续中间帧。（数值+中间时点 PNG 通过；不声称逐帧连续 capture。）
- [x] 非法/非同类 Brush 安全降级，无悬挂 texture 资源或不合理混合。
- [x] 父子 Opacity 相乘语义正确，Text/Image/Border/Quad/裁切处理正常，不双乘。
- [x] Alpha 和 Color 动画不触发布局更新，动画完成后不继续导致 Dirty。
- [x] Theme Revision 变化及旧主题反序列化正确；未启用 transition 的控件外观/行为保持原样。
- [x] explicit Tween / Theme Transition 同属性竞争规则有测试，且不会产生过期目标跳变。
- [x] Engine + Editor 构建成功；有运行时截图/肉眼复核或可复现操作记录。

## Known Follow-ups

M3 验证多 Popup 的 Alpha/Widget 缓存关系；复杂交叉淡入、Group Opacity、所有控件统一支持与 Layout Transition 后续再做。

## Outcomes

已实现可序列化 transition/base opacity/visual opacity、Button / 原生 IconButton 呈现色、公共 Render scope + AppendNode 一次性 Alpha、颜色通道优先级和生命周期，以及用户验收发现的移出释放与浮动窗口位置修复。Debug、CPU/runtime、双主题 10 PNG 与固定阈值像素、100 活跃颜色过渡性能均通过。用户于2026-11-04明确确认“M2测试通过”，本阶段 PASS / USER_ACCEPTED。独立提交见 `progress.md`；控件边界、失败轮次、数值与恢复记录见 `m2-validation.md`。M3 待下一轮执行。

## Resume Protocol

只加载 README、progress 和本文件；从 `Next Step` 开始；先过 M2-0 绘制审计再修改；每完成一小步构建并复核视觉路径；失败留在本阶段；全部通过才解锁 M3。
