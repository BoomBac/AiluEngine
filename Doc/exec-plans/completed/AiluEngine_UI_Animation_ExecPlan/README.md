# AiluEngine UI Animation — ExecPlan

> 状态：**M1 PASS / M2 PASS / M3 IN PROGRESS**　|　原始计划基线：`AiluEngine_Source(3).zip`（2026-10-30 快照）　|　任务级别：中等规模、跨 UI 核心 / Style / Renderer / Popup　|　执行方式：一次一个 Milestone
>
> 本文档是给 Codex / Claude 等实现 Agent 的任务契约。示例 API 是**目标设计**，不是现有代码。实际仓库可能已变化；开始前必须对照当前源码，不得覆盖更新。

## Purpose

给 AiluEngine 自研 UI 增加轻量、可中断、可独立调度的运行时动画：支持 Widget/Element 视觉表现的 Tween、交互状态的 Theme Transition、Popup 入场/退场，同时保留现有 OnDemand 与缓存优化。

## Scope

- UI 侧动画求值器：`UIAnimationSystem`、`UIAnimationHandle`、Easing、属性实例、取消/完成与安全销毁。
- `UIElement` 的非序列化 Presentation 层：动画偏移、缩放系数、旋转偏移、视觉覆盖与透明度。
- `UITheme` / 控件 Style 的可选过渡配置，优先 `Button`，兼顾快速 Hover/Pressed/Focused/Disabled 状态切换。
- `UIRenderer` 元素级 Alpha（包括子树继承的正确行为）及全部适用绘制路径；与 Widget 更新/缓存失效集成。
- Popup 可选 enter/exit 动画、生命周期安全及针对 `kOnDemand` 的性能验证。
- 最小演示/回归场景与自动化测试；若现有仓库无单元测试基础，优先放入已有测试/调试入口，**不要专门引入大型测试框架**。

## Non-goals

- 不制作 Timeline 编辑器、Clip 资源、AnimationController、动画状态机、关键帧序列化或跨系统统一动画系统。
- 不支持布局尺寸 `Width/Height`、Padding、FontSize 等每帧布局属性 Tween；折叠布局动画为后续任务。
- 不实现 Group Opacity / 离屏合成或复杂 Blend/Weight、多轨混合、物理弹簧、动画蓝图。
- 不全面重写 UIEvent、Widget、Style 或 UIRenderer；不改 Dock/Resize/拖拽实时交互语义。
- 不强制为所有控件开启动画；旧场景默认行为保持不变（默认 transition disabled/0ms，按样式显式开启）。

## Architecture Constraints

1. **单一归属**：`UIManager` 拥有 `UIAnimationSystem`；实例引用 `UIElement`，但不拥有元素；元素销毁/脱离 Widget 时及时取消。
2. **属性分层**：现有 `Translate/Rotate/Scale` 是基础值，Tween 写 Presentation，不直接覆写 `_transition/_rotation/_scale`，也不写入序列化 Style。
3. **运行时优先级**：Theme → Local Override → resolved control style → state transition → explicit tween（只替换同通道、同属性）→ present result。详细规则 M1/M2 给出。
4. **事件与视觉分离**：HitTest / Enabled / Focus / Pressed 状态立即有效；过渡动画不能延迟交互状态变化。
5. **布局独立**：M1/M2/M3 的动画不触发布局。Transform 允许 `kTransform|kPaint`；Color/Opacity 只 `kPaint`。绝不因颜色动画调用 `InvalidateLayout()`。
6. **按需调度**：只遍历活跃动画；空列表 O(1) 退出；动画结束不制造后续 dirty。帧更新在现有 Widget 更新**之前**，且同一个 UI 帧仅求值一次。
7. **不增加全量常驻对象**：避免每个控件默认持有 `Animator`、大体积变体和额外堆分配。没有动画的 UI 路径保持短路径。
8. **线程及生命周期**：保持既有 UI 线程/调用约束，不引入动画工作线程；回调不在容器迭代中执行；不得保存已销毁元素的悬挂裸指针。
9. **渲染约定**：颜色插值在当前 runtime 线性颜色空间进行；普通 Element Opacity 是 draw 级 Alpha，而不是隔离组合的 Group Opacity；不改变已有混合顺序/裁切行为。
10. **代码规范**：变量小写下划线、成员前置 `_`、静态变量前置 `s`、常量 `k`+驼峰、类和函数驼峰命名；C++ 代码尽量符合 160 列，遵循仓库实际格式；反射 `.gen.*` 文件只通过既有生成流程更新，不手工大规模修改。
11. **小步提交、独立回归**：每个 Milestone 独立提交；未通过验收不得推进下一阶段；禁止为通过验收绕开性能退化或减少测试覆盖。

## Baseline（已核对的代码事实）

以下事实基于上传的 2026-10-30 源码快照，不代表当前分支的最新状态：

| 设施 | 现状 / 风险 | 代码入口 |
| --- | --- | --- |
| UI 管理器 | `UIManager::Update(dt)` 主要清理待销毁 Widget/Element；`OnElementDestroying()` 已有状态清理 | `Engine/Src/UI/UIFramework.cpp` |
| 主循环 | `Application::UpdateInputAndEvents()` 中调用 `UIManager::Update(dt)`，事件分发随后发生；需审计合适 Tick 点 | `Engine/Src/Framework/Common/Application.cpp` |
| Widget 更新 | `UIRenderer::Prepare()` 使用 `NeedsUpdate()` 选择 `Widget::PreUpdate/Update`；不应把动画 Tick 放进每个 Widget 内 | `Engine/Src/UI/UIRenderer.cpp` |
| Widget 缓存 | `Widget::InvalidatePaint()` 区分 Layout/Transform 与 Paint；所有失效会使绘制帧缓存失效 | `Engine/Src/UI/Widget.cpp` |
| Transform | `UIElement` 存储 `_transition/_rotation/_scale`，`Update()` 构造 `_transform` 并更新矩阵；`InvalidateTransform()` 递归子元素 | `Engine/Inc/UI/UIElement.h`、`Engine/Src/UI/UIElement.cpp` |
| 状态 | `GetVisualState()` 优先级为 Disabled > Pressed > Hovered > Focused > Normal；状态 setter 目前直接 `InvalidatePaint()` | `Engine/Src/UI/UIElement.cpp` |
| Style | `Button::RenderImpl()` 使用 `GetCurrentVisual()`，且直接把视觉前景色赋给子 `Text` | `Engine/Src/UI/Basic.cpp` |
| 透明度缺口 | `UIControlVisualOverride::SetOpacity()` 有字段和标记，但 `ApplyTo(UIControlVisual&)` 未处理；`UIControlVisual` 尚无 `_opacity` | `Engine/Inc/UI/Style/UIStyles.h`、`Engine/Src/UI/Style/UIStyles.cpp` |
| Popup | `ShowPopupAt()` 创建 Popup Widget；`HidePopup()` 当前直接出栈、隐藏、注销并待销毁，立即调用 `_on_close` | `Engine/Src/UI/UIFramework.cpp` |
| 既有 Curve | `Animation/Curve.hpp` 提供 Bezier/Hermite 数学，未提供 UI Tween 生命周期/调度 | `Engine/Inc/Animation/Curve.hpp` |

**重点风险**：`UIRenderer::Prepare()` 才真正驱动 Widget 更新，而 `UIManager::Update()` 在 Application 输入处理时较早发生。必须在 M1 明确 `TickAnimations` 的执行时机、线程及每帧一次保证，否则容易产生一帧延迟、漏帧或重复 Tick。

## Target Outcome

- 示例 API（根据实际架构微调命名，但语义保持）：

```cpp
UIAnimationHandle handle = UIManager::Get()->Animations().To(panel, EUIAnimProperty::kTranslationOffset, Vector2f(0.0f, 0.0f), 0.18f,
                                                               EUIEase::kOutCubic);
UIManager::Get()->Animations().To(panel, EUIAnimProperty::kOpacityMultiplier, 1.0f, 0.18f, EUIEase::kOutCubic);
```

- `UITheme` 可配置 Button 的 Hover/Pressed 等颜色/边框过渡。快速往返不跳变，且无过渡配置时与旧实现一致。
- Popup 可选择 150–180ms 淡入 + 位移与退场；缺省保留原来瞬时关闭行为。
- 正在运行的动画只引发正确的失效；结束后 `kOnDemand` Widget 自动回归休眠，缓存命中恢复；元素卸载/销毁、Popup 连续关闭无悬挂引用与重复回调。

## Relevant Files

**UI 核心与调度**

- `AiluEngine/Engine/Inc/UI/UIFramework.h`、`Src/UI/UIFramework.cpp`：Manager、Popup、销毁钩子。
- `AiluEngine/Engine/Inc/UI/UIElement.h`、`Src/UI/UIElement.cpp`：Presentation、Matrix、状态与失效。
- `AiluEngine/Engine/Inc/UI/Widget.h`、`Src/UI/Widget.cpp`：Root、UpdateMode、缓存失效和 `Destory()`（现有拼写，勿随意重命名）。
- `AiluEngine/Engine/Src/Framework/Common/Application.cpp`：更新/事件时序。

**Style / Renderer / 组件**

- `AiluEngine/Engine/Inc/UI/Style/UIStyles.h`、`Src/UI/Style/UIStyles.cpp`：Visual/Transition/Override。
- `AiluEngine/Engine/Inc/UI/Style/UITheme.h`、`Src/UI/Style/UITheme.cpp`：主题默认值与修订。
- `AiluEngine/Engine/Inc/UI/Basic.h`、`Src/UI/Basic.cpp`：Button、Text、CheckBox 等。
- `AiluEngine/Engine/Inc/UI/UIRenderer.h`、`Src/UI/UIRenderer.cpp`：Prepare、DrawVisual、文字/图片绘制上下文。
- `AiluEngine/Engine/Inc/UI/Container.h`、`Src/UI/Container.cpp`：Canvas、Popup 相关容器和 ScrollView。
- `AiluEngine/Editor/Src/Widgets/EditorTheme.cpp`、`StyleThemeEditor.cpp`：Theme 实际展示/编辑入口（必要时接入）。
- `AiluEngine/Engine/Inc/Animation/Curve.hpp`：仅可选择性复用插值数学。

**建议新文件（不是必须强制照搬）**

- `Engine/Inc/UI/Animation/UIAnimation.h`
- `Engine/Inc/UI/Animation/UIAnimationSystem.h`
- `Engine/Src/UI/Animation/UIAnimationSystem.cpp`

如当前工程已有更合适的子目录与命名，保持现有组织方式，避免无必要的接口层数。

## Milestones

| Milestone | 必要交付 | 必须通过的验收 | 文档 |
| --- | --- | --- | --- |
| **M1 — Core & Presentation** | Tween 求值、Handle、变换呈现层、失效、销毁处理 | 插值/中断/移除/无布局重排；离线逻辑测试 | [`m1-core-presentation.md`](m1-core-presentation.md) |
| **M2 — Style & Opacity** | Theme Transition、Button、视觉插值、元素 Alpha | 多次 Hover/Pressed 无跳变；子文本同步；透明度/剪裁正确 | [`m2-visual-transition.md`](m2-visual-transition.md) |
| **M3 — Popup & Performance** | 可选 Popup Enter/Exit、关闭幂等、性能回归 | Popup 各关闭路径正确；OnDemand 静止恢复缓存命中 | [`m3-popup-optimization.md`](m3-popup-optimization.md) |

## Current Milestone

**M3（实施与自动化收尾，待用户视觉/原生输入验收）**。M1/M2 已通过；本轮仅实施 M3。最终 Debug/Release 构建、Popup 生命周期/输入/重入、三缓存及双主题 Editor 程序化功能检查通过，已取得模块引入前原 UI 基线。详见 [`m3-validation.md`](m3-validation.md) 与 [`progress.md`](progress.md)。用户要求不抓帧、自行确认；尚未宣布 M3 PASS，不归档。

用户反馈的缩放文本抖动已修复：非单位变换不再逐字形像素取整；新增真实 raster 字体回归、Debug/Release 与完整 runtime 通过。使用报告中 `ui-animation-m3-text-scale-20261104-001` 下的新版启动器复验，M3 仍待用户实际确认。

## Progress

唯一进度记录见 [`progress.md`](progress.md)。代码推进时更新那里，不要反复在 README 复制流水账。

## Decision Log

初始化时已确定：

- D01：沿用现有 UI 系统，**不复用骨骼动画控制器**。
- D02：默认动画仅作用在 Presentation，不更改布局或序列化基础值。
- D03：同一元素、同一属性、同一通道，新 Tween 从当前呈现值替换旧 Tween；不同属性可并行。
- D04：Theme Transition 和 explicit Tween 分开通道；同一属性显式 Tween 优先，无 weighted blending。
- D05：Element Opacity 先做逐 Draw Alpha，Group Opacity 留待单独方案。
- D06：不主动改变所有控件默认交互外观；Theme Transition 必须 opt-in 或零时长兼容。

新的设计决策写到 `progress.md`，标注日期、原因及受影响 Milestone。

## Surprises & Discoveries

- 源码中 `UIControlVisual` 没有 `_opacity`，但 `UIControlVisualOverride` 有；这是功能缺口而不是已完成的 Alpha 路径。
- `UIRenderer::Prepare()` 同时完成 Update 和绘制数据准备；动画时钟必须避开多次 render pass 重入。
- `Widget::InvalidatePaint()` 即使只有 Paint Dirty 也使缓存失效；不能只凭“不调用 Widget::Update”推断动画免费。
- `Button` 子文本颜色是 Render 路径中直接赋值；过渡方案要避免 Button 背景与 Text 不同步。
- 压缩包主要是源码快照，缺少可直接使用的构建/单测工程环境；此文档的代码尚未实际编译验证。

## Validation

全局验收门槛：

1. 在当前仓库可用的 Debug 配置中完整编译 Engine + Editor；如资源/工具链不齐，记录具体命令、失败原因及覆盖范围，不得声称“已通过”。
2. 对每个 Milestone 独立跑对应测试，不得用最终人工演示替代单位级用例。
3. 记录动画前/后 Perf 对比：静态 1000 按钮、100 个活跃 Tween、Popup 重复开关；检查 `UIRenderStats` 中 `_ui_layout_count`、`_ui_widget_update_executed_count`、`_ui_cache_hit_count` / `_ui_cache_miss_count`、`_ui_paint_build_time`。
4. 性能取多帧稳定区间并记录机器/配置，**不要虚构固定百分比改善**；静态场景不能出现持续动画 Tick/Invalidate。
5. 修改 Reflection/Style 的序列化字段时，按仓库生成流程更新 `.gen` 文件，检查旧 Theme/Widget 数据的兼容性。
6. 使用 Debug 检查资源生命周期、Widget 移除、快速输入重入，不得出现 UAF、重复完成回调和孤儿动画。

## Known Follow-ups

- LayoutTransition（Accordion/Collapsible 高度与布局）、Timeline/Sequence/Parallel DSL、Group Opacity、动画可视化编辑器、弹簧/惯性、性能高级 batching。
- 若后续需要多组件共享动画曲线，可抽取纯数学 Easing 到基础库；M1 不以此为前置。

## Outcomes

M1、M2 已通过验收。M2 完成颜色/opacity/Theme Transition、Button/IconButton、公共 Alpha scope，以及用户验收发现的移出释放与浮动窗口位置修复；Debug、CPU/runtime、双主题 PNG/像素及 100 颜色过渡性能验证通过，用户于2026-11-04确认“M2测试通过”。证据及独立提交见 [`m2-validation.md`](m2-validation.md) 和 [`progress.md`](progress.md)。本轮已实施 M3；自动化与构建证据见 [`m3-validation.md`](m3-validation.md)，必要验收尚未全部闭合，计划保持 active。

## Resume Protocol

1. 阅读 `README.md` + `progress.md` + **当前** `mX-*.md`（只加载当前里程碑，不读取后续详文）。
2. 检查最新 Git commit/working tree 与上次 `progress.md` 中记录是否一致；源码快照只作为基线，不覆盖新代码。
3. 复述本次要做的 1–3 个子任务；先审计具体函数，再修改；遵循本文件架构约束。
4. 每完成一个可验证小步：编译/运行相关测试并在 `progress.md` 写事实、提交/变更路径、阻塞项和下一步。
5. 如果出现设计冲突、性能退化、验收失败：停止推进，写 Decision Log / Surprises & Discoveries，优先修复当前 Milestone。
6. 通过全部 Acceptance Criteria 后：记录验证证据与 Outcomes，将 `Current Milestone` 改为下一阶段，并只在那时读取下一份 `mX`。
