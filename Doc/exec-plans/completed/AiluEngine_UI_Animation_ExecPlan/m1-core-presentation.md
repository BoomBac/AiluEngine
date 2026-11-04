# M1 — Tween Core & Presentation

> 前置：无　|　输入：`README.md`、`progress.md` 和当前源码　|　验收后才允许进入 M2。

## Purpose

实现**无需 Theme、无需特殊控件支持**的 UI Tween 底座：确定时序、存储活跃动画、对 Transform 做非侵入式 Present、可取消/打断，并安全应对元素销毁和 Widget 移除。

## Scope

- `UIAnimationSystem`、`UIAnimationHandle`、基础 `EUIEase`、属性求值、同属性冲突策略。
- UIElement Presentation Transform：`translation_offset`、`scale_multiplier`、`rotation_offset`（相对基础值）。
- `UIManager` 持有系统，定义单一 Tick 点；活跃动画触发恰当失效。
- 动画销毁/移除/停用处理与确定性测试；一个运行时演示入口。

## Non-goals

- 本阶段不要求 Fade/Alpha 真正显示，不修改 `UIControlVisual` 与 Theme（M2）。
- 不做布局尺寸动画、Sequence、Clip、反射式属性通用绑定、不做每个 UIElement 独立 Animator。
- 不重写 `Widget::Render()`、缓存机制或 UI Event 分发。

## Architecture Constraints

- `UIManager` 拥有一份 AnimationSystem，不使用裸全局服务作为新的强依赖；静态 facade 若添加，也只薄封装 Manager。
- Tween 的 `_target` 只能引用活着的 `UIElement`，不延长目标生命周期；`OnElementDestroying()` 以及 Widget detach/unregister 必须清理实例。
- 新属性只在非序列化的 Presentation 中写入；不得调用现有 `Translate/Rotate/Scale()` 改基值。
- 同一 `(element, property, channel)` 同时只能有一个活跃 Tween；新 Tween 从当前**求值后呈现值**接管旧 Tween。M1 只有 Explicit channel。
- 不在 Tick 内直接执行用户回调；完成事件先入队，迭代结束后释放/失效 handle，再发回调。销毁取消不触发 completed。
- Handle 不允许仅凭复用 index 匹配旧实例：至少含 slot + generation；不能从内存地址推断身份。
- 调用线程与 Widget Update 一致；对 `dt<0`、`dt=0`、`duration<=0` 和异常数值定义确定行为。

## Baseline

- `UIElement::Translate/Rotate/Scale()` 直接改 `_transition/_rotation/_scale` 并 `InvalidateTransform()`。
- `UIElement::Update()` 使用这些字段写 `_transform`、更新 `_matrix/_inv_matrix`；`CalculateWorldMatrix()` 递归结合父元素变换。
- `UIElement::InvalidateTransform()` 递归标记子元素，触发 `Widget::InvalidatePaint(kTransform|kPaint)`。
- `Widget::NeedsUpdate()` 使用 `kEveryFrame || _is_update_dirty`；`UIRenderer::Prepare()` 负责决定实际更新。
- `UIManager::Update()` 已执行 deferred destroy，且 Application 的输入事件处理顺序与 Renderer 的 Prepare 顺序不同。

## Target Outcome

建议的可测试接口（可根据工程命名习惯微调）：

```cpp
// 目标 API 草案；非现有实现。
enum class EUIAnimProperty : u8
{
    kTranslationOffset,
    kScaleMultiplier,
    kRotationOffset
};

enum class EUIEase : u8
{
    kLinear,
    kInQuad,
    kOutCubic,
    kInOutCubic
};

struct UIAnimationHandle
{
    u32 _slot = ~0u;
    u32 _generation = 0u;
};

UIAnimationHandle handle = ui_manager->Animations().To(element, EUIAnimProperty::kTranslationOffset, Vector2f(0.0f, 0.0f), 0.18f,
                                                        EUIEase::kOutCubic);
ui_manager->Animations().Cancel(handle); // optional handle API/manager API，二选一即可
```

规范：

- `translation_final = translation_base + translation_offset`
- `scale_final = scale_base * scale_multiplier`（分量乘，默认 `1,1`）
- `rotation_final = rotation_base + rotation_offset`（全部角度统一为 degree，再按原路径转 radians）
- Tween 插值：`t = clamp(elapsed / duration, 0, 1)`，`value = Lerp(from, to, Ease(t))`。
- Finish 默认采用 **Hold Endpoint**：完成后动画实例消失，但 Presentation 保持终点值；`Cancel()` 默认 **Hold Current**；额外提供 `ResetPresentation(property)` 明确恢复中性值。不能让实例销毁暗中将界面跳回原位。
- `Complete(handle)` 写精确终点、失效 handle，并排队一次 completed 回调；`Cancel(handle)` 不调用 completed。`To()` 同属性 Replace 不应先恢复默认值。

## Relevant Files

- `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp`
- `Engine/Inc/UI/UIElement.h`、`Engine/Src/UI/UIElement.cpp`
- `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`
- `Engine/Src/UI/UIRenderer.cpp`
- `Engine/Src/Framework/Common/Application.cpp`
- 新增 `Engine/Inc/UI/Animation/*`、`Engine/Src/UI/Animation/*`（具体名称可收敛成 2–3 个文件）。

## Milestones

此文档只实现 M1；完整路线见 README。M1 内按 M1-0 → M1-1 → M1-2 → M1-3 → M1-4 串行执行，每项有可验证结果。

### M1-0：审计时序与线程（先做，不改代码）

1. 从 `Application::UpdateInputAndEvents` 跟踪 `UIManager::Update`、Layer 的 `OnEvent`、`UIRenderer::Render/Prepare`、`Widget::PreUpdate/Update/Render` 的执行顺序。
2. 核对 `SEPARATE_LOGIC_THREAD` 等构建模式下 UI 的实际调用线程；不要在渲染线程异步更新同一对象。
3. 确定**唯一**动画 Tick 点：原则上在本 UI 帧输入事件已处理后、`UIRenderer::Prepare()` 遍历 `NeedsUpdate()` 之前。若选择在 `Prepare()` 头部 Tick，必须保证每 UI 帧一次，并确认不会发生多 Render pass 重复更新。
4. 记录所选实现、当前帧 ID / delta 来源、一次 UI 帧多次 Prepare 的防护到 `progress.md`（D08）。

**阶段检查**：写出事件→Tick→Widget Update→Paint 时序；确认 `To()` 在输入事件内启动后，本帧首次绘制能看到 `from` 值或首次 Tick 值，无额外一帧卡顿。

### M1-1：最小 Tween 求值器

1. 定义 `EUIAnimProperty` / `EUIEase` / `UIAnimationHandle`，按属性类型路由插值（f32、Vector2f；M2 增加 Color）。禁止运行时用字符串反射查找 getter/setter。
2. 活跃动画可使用连续容器 + free list/slot generations；数组扩容后 handle 仍有效；标记待移除时不使正在遍历的迭代器失效。
3. API 最小集：`To(...)`、`Cancel(handle)`、`Complete(handle)`、`IsPlaying(handle)`、`CancelAll(UIElement*)`、`Tick(dt)`、`ActiveCount()`。`FromTo` 可作为便捷方法但不是必须。
4. 运行条件：零时长立刻设置终点并按文档回调规则结束；负时长按 0 处理；`dt<=0` 不推进；非有限 `dt/duration/value` 明确拒绝或 clamp，不允许 NaN 传播到矩阵。
5. 处理 `To()` 发生在 Tick 回调/遍历期间的重入：回调入队且在 Tick 后执行；回调内创建的新动画从下一 Tick 开始推进。
6. 完成后精确提交 `_to`，必要时最后一次 Dirty；随后删除活跃实例，下一帧不再 Dirty。

**阶段检查**：不依赖 Renderer 的纯逻辑测试（线性/三次 easing、不同 dt 步长、一次大 dt 直接完成、零时长、取消、旧 handle、重复 complete、替换、并行动画）。

### M1-2：Presentation + Transform

1. 在 `UIElement` 内放最小非序列化 Presentation 数据（最好按需分配非中性扩展；如使用固定小结构，要保证静态控件开销可控）。成员符合 `_snake_case`。
2. 新增内部 `SetAnimatedTranslationOffset / ScaleMultiplier / RotationOffset`（或统一枚举分发），只由系统写入；数值相同不重复失效。
3. 在 `UIElement::Update()` 写 `_transform` 的位置合成基础值和 Presentation；保留父子层级矩阵/裁切/HitTest 的现有逻辑。
4. Transform 动画只走 `InvalidateTransform()`，不得触发布局 Dirty；基值在动画运行中被 `Translate()` 外部修改时，最终视觉应立即体现新 base + 当前 offset。
5. 保证 `ResetPresentation()` 恢复偏移 0、乘数 1、角度 0；不修改序列化字段，保存/重新载入 Widget 后不继承运行时 Tween。
6. 注意现有 `_transition` 命名可能造成误解：**本任务不要重命名现有字段**，以免扩大修改范围。

**阶段检查**：100px 基础位置 + 10px offset = 110px；放大比例分量正确；嵌套 Canvas、ScrollView 裁切、命中测试与已存在的 Transform 都不回归。

### M1-3：生命周期 + Widget 协同

1. `UIManager` 析构时先停止/清空动画，再销毁 Widget，避免 `UIElement::~UIElement()` 回调进已销毁系统。
2. 接入 `UIManager::OnElementDestroying(UIElement*)` 调用 `CancelAll`；确认 `RemoveChild`/`ClearChildren`、跨 Widget reparent、`UnRegisterWidget`、`Widget::Destory()` 均不会留下活跃裸指针。Detach 是否保留 Presentation，需确定一致语义并记入 Decision Log；推荐离开 UI 树时取消（保留当前值），再次挂载不自动播放。
3. `Widget` 处于 `kOnDemand` 时 Transform Tween 会在每次值变化时请求更新；不必改成 `kEveryFrame`。Paint-only 的唤醒由 M2 验证。
4. 隐藏/禁用目标策略：默认 UI 逻辑时间仍可推进、不可见时无绘制；若未挂载 Widget 可直接完成或取消，不保留孤儿实例。明确选一个策略并覆盖测试。
5. Manager 关闭时批量取消，不触发用户 completed；回调持有 Weak/Handle 而不是无条件访问目标裸指针。

**阶段检查**：动画 50% 时删除目标、删除父 Canvas、关闭 Widget、重复 Cancel、替换多个动画，均不崩溃；目标销毁后 `ActiveCount()` 归零；旧 handle 不能取消下一位复用槽实例。

### M1-4：演示 + 性能记录

1. 在已有 UI 调试/演示位置放 3 个最小样例：Move、Scale、Rotate；加一个按钮在动画中途反向以测连续性。
2. 增加 `UIAnimationSystem` 活跃数、求值次数、Tick CPU 耗时统计；尽量复用现有 Profiler，非强制集成新的 profiling UI。
3. 在无动画运行 1000 静态控件时核对额外 Tick 不遍历树；在活跃 100 个 Tween 时观测 `UIRenderStats`。
4. 如受当前环境限制无法运行 Editor，留下可由 CI/开发机复验的测试入口、断言和具体复现步骤，不把缺失运行环境当做 PASS。

## Current Milestone

M1-0～M1-4 **PASS（2026-11-04）**。本阶段关闭，具体证据见 [`m1-validation.md`](m1-validation.md)。

## Progress

进展、测试证据和提交记录只写 `progress.md`。执行前先核对当前分支，完成一个子项就追加一次日志。

## Decision Log

- 必须落地的局部决策：动画 Tick 点、动画完成/取消后的值保持语义、detach 时取消策略、回调时序、handle 复用规则。
- 如果偏离目标语义，需要在 `progress.md` 写明原因与回归影响，不能隐式修改。

## Surprises & Discoveries

- `UIElement::ApplyTransform()` 在上传快照中为空，实际合成点是 `UIElement::Update()`；不要只往空函数里写代码而不接更新链。
- `InvalidateTransform()` 递归下发，因此父动画有全子树 CPU 成本；M1 必须记录开销，M3 再决定是否需要优化，不先发明另一套 Dirty 系统。
- `Widget::SetPosition()` 会让 Root `Translate(position)`；Presentation offset 必须叠加到此基础上，不能覆盖。

## Validation

**必须全部 PASS 才允许进入 M2**：

- [x] 构建成功：Engine + Editor；相关配置下编译无新增警告/错误。
- [x] 逻辑：线性/OutCubic 端点准确；`dt=0` 不推进；`dt>duration` 精确落终点；持续 N 帧结束后 `ActiveCount=0`。
- [x] 生命周期：销毁目标/父节点/Widget 自动取消；generation handle 不误指向复用槽；完成/取消回调语义一致。
- [x] 中断：同属性在 40% 被替换，新动画 `from=current_present`，没有从 base 或旧 `from` 跳变。
- [x] Transform：基础位置与动画 offset 叠加；父子变换、HitTest、裁切无回归。
- [x] Dirty：纯 Transform Tween 每帧无 Layout Dirty；完全静止时不触发额外 Paint/Update。
- [x] Debug 演示：Move/Scale/Rotate 能运行，动画中移除元素不崩溃。

**测试记录建议**（实际值填到 progress，不可预填 PASS）：`TestUIAnimationInterpolation`、`TestUIAnimationReplacement`、`TestUIAnimationLifecycle`、`TestUITransformPresentation`；缺少现有测试设施时可采用最小现有验证入口。

## Known Follow-ups

M2 扩充 Color / Opacity 与 Theme Channel；M3 处理 Popup 和最终基准。Sequence/Clip/Layout 动画不在当前范围。

## Outcomes

**PASS**。新增 `UI/Animation/UIAnimation.h`、`UIAnimationSystem.h/.cpp`，完成 typed Tween/handle、单一帧 Tick、Hold/Reset、Presentation 合成与销毁协同；新增离线/运行时/双主题/像素回归与原生 Debug 演示。`build-debug`、CPU/生命周期/序列化/Transform/Dirty 和实际 PNG 均通过，详见 [`m1-validation.md`](m1-validation.md)。保留既有 self-slot pivot 与轴对齐 clipping 边界。M2 已解除前置阻塞，未在本次实施。

## Resume Protocol

先读 README + progress + 本文件；确认 Git 状态；执行 `progress.md` 的 Next Step；一次只解决当前未通过检查；验证通过并补记录后才读取 M2。
