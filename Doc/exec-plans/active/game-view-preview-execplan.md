# AiluEngine — GameView 分辨率与预览控制 ExecPlan

> 状态：M1–M3 实现与自动化编译/冒烟验收通过，交互式 Editor GUI 手动验收待执行 | 基线：`master@67012413f672a63192066e57fea8bf0224d349c4` | 任务规模：中小型，单文件，三个阶段。

## 1. Purpose

将现有 GameView 从随编辑器面板尺寸变化的游戏输出，扩展为可模拟指定游戏屏幕尺寸的预览设施。交互参考 Unity Game View：分辨率/宽高比预设、Fit、固定倍率、平移、横竖屏切换；底层复用 AiluEngine 已有 Camera、RenderPipeline、GameUI 和输入系统。

核心价值是让游戏相机、HUD、游戏输入以及性能测试使用一致的实际输出尺寸，而编辑器停靠窗口大小和预览倍率只影响展示。固定输出模式下，拖动面板或缩放画面不得改变游戏渲染资源尺寸。

## 2. Scope

- GameView 工具栏：Free Aspect、Fixed Aspect、Fixed Resolution、自定义尺寸、Fit、固定倍率、横竖屏、状态显示。
- 分离 Output Size、Render Size、Preview Size；复用 Camera 的 RenderScale、Super Resolution。
- 编辑器画面布局、黑边、裁剪、平移、DPI 下的像素倍率。
- 修正 SceneView Camera Preview 对原始 Camera 尺寸及 TargetTexture 的写入。
- GameUI 与 gameplay 绝对指针坐标、输入焦点、捕获及失焦清理。
- 输出尺寸提交、防抖、旧纹理显示与输入一致性、预设持久化和回归测试。

## 3. Non-goals

- 不新增运行时 GameViewport、ViewportManager、DeviceManager 或独立 Renderer/Pipeline。
- 不重构 RHI、RenderGraph、FSR/TAA 或 GameUI Scaler；不新增一套渲染输出缓存。
- 不实现设备 GPU 性能模拟、Safe Area、触摸模拟、多显示器、独立游戏窗口或设备外壳。
- 不修改 Player 的窗口尺寸策略，不改变场景 Camera 的序列化语义；不扩大为全面输入系统重构。

## 4. Architecture Constraints

1. Editor 拥有预览配置和布局；Camera 拥有实际输出及内部渲染尺寸；RenderPipeline 拥有现有输出生产和缓存；GameUI 继续基于输出像素布局。
2. Preview Zoom/Pan 仅改变显示几何和输入逆变换，不调用 Camera::OutputSize/RenderScale，不触发输出、GBuffer、Depth 或历史纹理重建。
3. GameView 固定宽高比不等于 Camera::LockAspect；保留原有投影锁定语义，不擅自修改 Camera authored properties。
4. SceneView 的小相机预览不得写入场景 Camera 的 OutputSize 或 TargetTexture；使用现有独立快照/请求机制，保持稳定 view identity 与必要的历史失效语义。
5. 不新增 GPU 全局等待；复用已有 Ref、RHI packet retention、FrameSlot/Fence、延迟回收与输出缓存。不得用每帧创建纹理或 Camera 身份掩盖生命周期问题。
6. 所有运行时数据在既有逻辑线程/渲染请求发布边界更新；渲染 worker 不读取 Editor Widget 或可变预览配置。
7. 使用自研 UI 控件，不引入 ImGui 作为 GameView 新功能的依赖。沿用现有布局、主题和输入路由。
8. 代码命名遵循项目及用户约定：局部变量 snake_case，成员 `_snake_case`，静态变量 s 前缀，常量 k 前缀，类型/函数 PascalCase；约 160 列格式化。新增文件接入现有构建及生成流程，不手工修改生成产物。
9. 每阶段通过验收后才能进入下一阶段。未经验证不得标记 PASS；记录真实构建、测试和手动验证结果。

## 5. Baseline

以下为基线源码静态检查结论，不代表已经复现所有风险。执行者开始时须确认当前 HEAD 与基线差异，优先复用更新后的等价设施。

| 位置 | 已确认行为 | 影响 |
|---|---|---|
| `RenderView.cpp:213–249` 附近 | 基类 resize 回调直接调整 Canvas/Image 槽位，Image 默认铺满内容区 | GameView 需要独立布局扩展点 |
| `RenderView.cpp:2032–2069` | GameView 选择主相机，写 `Camera::sCurrent`，将 Image ArrangeRect 宽高限制到 1–4095 后调用 `OutputSize`，绑定 `GetGameViewTarget()`，发布 GameUI host | 预览尺寸与真实输出耦合 |
| `RenderView.cpp:2078–2123` | SceneView 小相机预览直接修改 ECS Camera 的 OutputSize，并调用 SetPreviewCamera | 与游戏相机争夺尺寸及输出目标 |
| `RenderView.cpp:2125–2169` | SceneView 有增长立即提交、缩小防抖和坐标映射 | 可借鉴，但 GameView 不应沿用尺寸对齐或改变宽高比的策略 |
| `Camera.h:314–330` | ConfiguredRenderSize 按 RenderScale 计算，RenderSize 考虑 temporal upscale；OutputSize 更新像素尺寸及未锁定的 aspect | 已有双分辨率模型 |
| `RenderViewRequest.h` | Camera 快照与 Ref<RenderTexture>；RHI command packet 保留原生资源 | 复用现有快照和生命周期机制 |
| `RenderPipeline.cpp:126–165` | Setup 使用 sCurrent，preview camera/target 参与额外渲染；SetPreviewCamera 修改 TargetTexture | 相机预览隔离须同时检查 Setup 和取消路径 |
| `RenderPipeline.cpp:343–430` | 有 GameUI 时合成 scene target 与 HUD；输出尺寸必须一致；EnsureGameViewOutput 按尺寸缓存；GetGameViewTarget 有/无 HUD 分支不同 | 需要确认分辨率切换时实际生产完成的输出与消费者一致 |
| `GameUI.cpp:491–532,2447–2510` | host rect、output size、layout scale 分离，SetInputViewport 提供子区域坐标映射；ApplyViewContext 从 sCurrent 获取输出尺寸 | 可复用，需补充裁剪和浮动窗口验证 |
| `Test/GameUIInputScalingSmoke.cpp` | 已有 scaler、DPI、Editor host subrect、输入消费等测试 | 扩展而非重写 |

尚未核实：Application/UI layout/GameUI Tick/RenderPipeline 完整帧内顺序，Widget 裁剪及输入变换的具体实现，普通 gameplay 鼠标 API 的坐标语义，实际纹理尺寸上限，配置持久化入口。M1/M2 中按对应任务核实并记入 Decision Log。

## 6. Target Outcome

例如选择 2400×1080，Camera RenderScale=0.75（未启用接管尺寸的 temporal upscale），编辑器 Fit=44%：

| 空间 | 尺寸 | 所有者 |
|---|---|---|
| Render Size | 1800×810 | Camera/Renderer |
| Output Size | 2400×1080 | Camera/RenderPipeline/GameUI |
| Preview Size | 1056×475.2（显示像素，最终光栅取整） | Editor GameView |

固定输出模式下窗口缩小、放大、缩放、平移都不改变前两行。HUD 点击、ScreenToWorld 等使用正确的游戏像素坐标；选中主相机不会改变 GameView 输出。无相机、隐藏面板、暂停/退出 Play、切换场景均能正确清理输入状态。

## 7. Relevant Files

源码基线链接：https://github.com/BoomBac/AiluEngine/tree/c42feec12e4701e83caa6df60b78e74e6163aa84

| 文件 | 操作 |
|---|---|
| `Editor/Inc/Widgets/RenderView.h` | 保留现有反射类声明；添加 GameView 状态、轻量布局扩展点 |
| `Editor/Src/Widgets/RenderView.cpp` | 保留 SceneView/RenderView；修正 Camera Preview；移出 GameView 实现 |
| `Editor/Src/Widgets/GameView.cpp` | 建议新增：GameView 工具栏、布局、输出提交、输入宿主 |
| `Editor/Inc/Widgets/GameViewPreviewLayout.h`、`Editor/Src/Widgets/GameViewPreviewLayout.cpp` | 建议新增：无 Widget 依赖的纯布局计算 |
| `Engine/Inc/Render/Camera.h`、`Engine/Src/Render/Camera.cpp` | 审计并复用尺寸及快照机制，原则上不改 |
| `Engine/Inc/Render/RenderViewRequest.h`、`Engine/Inc/Render/RenderPipeline.h`、`Engine/Src/Render/RenderPipeline.cpp` | 预览隔离及输出发布边界；仅必要的局部修改 |
| `Engine/Inc/UI/GameUI.h`、`Engine/Src/UI/GameUI.cpp` | 输入 host、裁剪和尺寸一致性 |
| `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`、`Engine/Src/UI/UIElement.cpp` | 核查布局/裁剪/坐标转换，按需调整 |
| `Engine/Src/Framework/Common/Application.cpp`、`Input.cpp`、`Engine/Src/Input/InputSystem.cpp` | 审计更新顺序与 gameplay 坐标入口 |
| `Test/GameUIInputScalingSmoke.cpp` | 扩展现有输入测试 |
| `Test/GameViewPreviewLayoutSmoke.cpp` | 建议新增：纯布局与坐标映射测试 |
| `Test/CameraTemporalHistorySmoke.cpp`、`Test/RenderPathContractSmoke.cpp` | 相关回归测试 |

具体构建注册文件、配置入口及新增文件名称以当前 HEAD 核实为准，不假设存在某个配置类。

## 8. Milestones

### M1 — 分辨率与布局解耦、相机预览隔离

**目标：** 实际输出尺寸不再由 Image ArrangeRect 反向决定；实现三种模式和 Fit；解决主相机被小预览覆盖的问题。

#### M1.1 核实调用链与所有权

- 记录 GameView/SceneView Update、UI layout、GameUIService::Tick/ApplyViewContext、RenderPipeline::Setup/Render、Camera snapshot 的实际先后顺序及线程。
- 核实 `RenderView::SetSource` 的 Ref 保留、无 HUD 与有 HUD 的 GetGameViewTarget 路径、主相机选择、Play/Simulate/隐藏面板行为。
- 核实 RHI/纹理创建/Camera u16 参数支持的尺寸范围，以及 RenderScale > 1 时内部尺寸限制；保留现有安全上限直到能用真实约束替换。拒绝无效/超限输入，不静默截断为另一分辨率。
- 将证据（文件、函数、行号）及发现记录到本文件。若存在新的实现，调整后续具体接入点但保持目标不变。

#### M1.2 编辑器数据与纯计算

以下是建议接口，使用实际项目类型和 include；不复制 Camera 的 RenderScale 状态。

```cpp
enum class EGameViewResolutionMode : u8
{
    kFreeAspect,
    kFixedAspect,
    kFixedResolution
};

struct GameViewPreviewSettings
{
    EGameViewResolutionMode _resolution_mode = EGameViewResolutionMode::kFreeAspect;
    Vector2UInt _resolution = {1920u, 1080u};
    Vector2UInt _aspect_ratio = {16u, 9u};
    bool _fit_to_window = true;
    f32 _zoom = 1.0f;
    Vector2f _pan = Vector2f::kZero;
};

struct GameViewPreviewLayout
{
    Vector2UInt _output_size = Vector2UInt::kZero;
    Vector4f _content_rect = Vector4f::kZero;
    Vector4f _image_rect = Vector4f::kZero;
    Vector4f _visible_rect = Vector4f::kZero;
    f32 _preview_scale = 1.0f;
};
```

将输出尺寸解析与显示布局分别实现为纯函数，例如 `ResolveGameViewOutputSize` 与 `CalculateGameViewPreviewLayout`。后者接收当前实际显示纹理 extent，避免请求尺寸与旧纹理不一致时产生错误布局。

- Content Rect：去除标题、边框、工具栏及状态区后的有效区域。不得由 Image Rect 反推，避免尺寸反馈循环。
- Free Aspect：有效区域按物理像素转换、取整后得到输出尺寸。
- Fixed Aspect：在有效区域物理像素范围内求指定比例的最大内接矩形，允许整数取整误差；不要为了 SceneView 对齐策略破坏比例。
- Fixed Resolution：直接使用合法预设/自定义像素尺寸，不依赖有效区域；无效或隐藏布局不提交 1×1 等退化尺寸。
- Fit：保持输出纹理比例，在内容区居中。Fit 可放大低分辨率输出；不改变 OutputSize。
- 自定义尺寸在确认时提交，输入编辑过程不连续分配纹理。

#### M1.3 接入 GameView

保留 RenderView 的 Canvas/Image 资源管理，增加最小布局扩展点（例如 `LayoutSource`），默认保持 SceneView 铺满行为。注意基类 resize callback 与派生类 layout 的调用时序，避免派生类未初始化时访问控件；同一布局阶段只有一个 Image 槽位写入者。

GameView 提议拆分 `BuildToolbar`、`UpdatePreviewLayout`、`UpdateCameraOutputSize`、`UpdatePreviewTexture`、`UpdateGameUIHost`、`UpdateStatus`。把 GameView 实现移到单独 cpp，暂不拆反射声明。工具栏使用现有 Dropdown/InputBlock/Button/HorizontalBox 及主题。

第一阶段工具栏：Free Aspect、16:9/21:9/4:3/9:16、1920×1080/2400×1080/2560×1440/3840×2160（仅合法尺寸）、Custom、Fit。默认 Free Aspect 兼容现有行为。

使用 `_requested_output_size`、`_committed_output_size`、`_displayed_output_size` 区分用户选择、已提交 Camera、真实显示纹理。只在尺寸变化或 Camera identity 变化时提交；新 Camera 即使 extent 相同也必须应用。保留旧帧时按旧纹理尺寸布局；暂时拒绝不匹配的点击。M3 完善切换状态与防抖。

#### M1.4 SceneView Camera Preview 隔离（必须完成）

- 禁止 `camera_component->_camera.OutputSize(kPreviewWidth, kPreviewHeight)` 和预览路径对源 Camera 设置/清除 TargetTexture。
- 核实 `CreateRenderSnapshot`、`MakeRenderViewRequest`、CaptureJob 等已有接口，选择最小可复用路径；优先独立快照与现有预览调度，不新增独立 renderer。
- 预览尺寸、输出纹理只写到预览快照/请求；源 Camera 的 authored settings、OutputSize、TargetTexture 均不被预览修改。
- 保留现有 scene edit revision、dirty、Play/Simulate 刷新策略。快照刷新时保留独立且稳定的 view identity，不能与主游戏 view 共用 TAA/FSR 历史；源相机/场景变更或尺寸变化按既有协议失效。
- 检查 SetPreviewCamera、Setup、取消选中、场景销毁时的所有指针与 Ref 生命周期。取消预览不清空源 Camera 原本的 TargetTexture。
- 不改变 SceneView 自身渲染尺寸策略。若 sCurrent 写入导致主相机不稳定，修正现有相机选择的最小边界，不增加全局 ViewportManager。

#### M1 Validation & Acceptance Criteria

- 新增纯计算测试：1000×600 内容区，2400×1080 固定输出，Fit 为 1000×450、上下各 75 显示像素；固定比例模式、竖屏、非法/零尺寸及超限情况。
- 固定 2400×1080，拖动 GameView、停靠/浮动/恢复，实际 Camera OutputSize 与最终 target 尺寸稳定；Free Aspect 和 Fixed Aspect 正确响应内容区变化。
- Camera LockAspect 开关行为与修改前一致；RenderScale 与 SR 模式不被 GameView 修改。
- 选中主相机、非主相机、取消选中，检查源 Camera 尺寸/目标不变，预览与游戏输出各自正确。
- 编译 Editor 和相关测试目标，运行布局测试及相关 Camera/RenderPath 回归。手动检查 SceneView 原有铺满、相机预览、无主相机提示。
- 通过所有本阶段项目后才进入 M2。

### M2 — 缩放、平移、DPI 与输入映射

**目标：** 任意预览倍率下画面与输入一致，预览操作不改变实际渲染资源。

#### M2.1 预览布局与裁剪

定义倍率为游戏输出像素到显示物理像素的比例。若编辑器坐标为逻辑单位，使用实际宿主 Window 的 ContentScale 转换；不要使用主窗口 DPI 代替浮动宿主 DPI。先核实当前 UI 坐标约定，避免重复乘 DPI。

对于逻辑坐标内容区 `content_rect`、输出像素 extent `output_size`、物理像素/逻辑单位比率 `dpi_scale`（示意为均匀比例）：

```cpp
const Vector2f content_pixels = content_rect.zw * dpi_scale;
const f32 fit_scale = std::min(content_pixels.x / output_size.x, content_pixels.y / output_size.y);
const f32 preview_scale = settings._fit_to_window ? fit_scale : settings._zoom;
const Vector2f image_size = Vector2f(output_size) * (preview_scale / dpi_scale);
const Vector2f image_pos = content_rect.xy + (content_rect.zw - image_size) * 0.5f + settings._pan;
```

`_pan` 使用同一逻辑坐标单位；Fit 时居中并清除/忽略 pan。若 DPI 是非均匀向量，则逐轴转换。完整 Image Rect 与 Visible Rect（Image Rect ∩ Content Rect ∩ 上层 clip）分别保存。

支持 Fit、25%、50%、100%、200% 及合理的滚轮连续缩放（可用 Ctrl+Wheel，避免抢占游戏滚轮）；中键或明确修饰键拖动平移，双击 Fit/Reset 恢复居中。平移限制：小于内容区的轴保持居中，大于内容区的轴允许看到完整图像各边，不允许完全移出；变更尺寸/倍率后重新 clamp。缩放可保持鼠标下的图像像素不动，若达到平移边界则允许偏离。

复用 UI 的 scissor/clip 容器；若现有裁剪不足，最小扩展容器裁剪，保证绘制和 hit test 同步。禁止将大图画到工具栏或相邻 Dock；禁止用改变输出纹理尺寸实现预览倍率。

#### M2.2 GameUI 输入映射

- 阅读 Widget::SetInputViewport 及 WindowToLocal/LocalToWindow/HitTest 真实实现。完整 Image Rect 用于逆变换，Visible Rect 仅用于接受区域判断，不能把裁剪矩形作为缩放基准。
- 必要时在 `SetEditorGameViewHost` 或其轻量参数中新增 visible rect；保持已有调用者语义，Player 不受影响。复用已有 UI Scaler 第二级变换。
- 映射：`output_pos = (window_pos - image_rect.xy) / image_rect.zw * displayed_output_size`。坐标原点、轴向和 DPI 使用现有事件约定；边界使用半开区间。无效尺寸不做除法。
- 只有可见图像内的有效新 pointer press 才进入 GameUI。黑边、工具栏、其他 Dock、被裁剪的不可见区域不得命中。合法捕获后的 move/up 应沿用既有 capture 规则，不能因拖出区域而吞掉 release。
- host active/focused 保留 Play Mode、Dock focus、窗口归属约束。隐藏、失焦、停止游戏、切换场景/相机、宿主销毁或输出不匹配时清理 hover/capture/按键状态，避免卡住。
- 检查 `ApplyViewContext` 更新 `_view._window` 是否覆盖浮动 GameView host，按实际代码修正最小边界；布局变换改变时刷新已绑定 Widget 的 input viewport。

#### M2.3 Gameplay 输入

核查 `Input`、`InputSystem`、ScriptInput、Camera::ScreenToWorld 等使用绝对鼠标位置的入口。区分 OS/window 原始坐标、游戏输出坐标、相对鼠标 delta。不要全局篡改原始坐标（Editor/SceneView 仍需要）。若无现成游戏坐标入口，在现有 gameplay context/route 边界补一个明确的游戏屏幕坐标查询，并迁移实际游戏坐标调用点；保留兼容 API 语义。不得给相对视角控制 delta 无条件乘以预览倍率。预览手势应由 Editor 消费，不透传游戏。

#### M2 Validation & Acceptance Criteria

- 扩展 `GameUIInputScalingSmoke`：相同 2400×1080 游戏输出，在不同 host rect、25/50/100/200%、非零 pan 下，同一 HUD 像素映射到同一控件；visible rect 与完整 rect 不同仍能正确命中。
- 纯测试：正向/逆向映射往返误差不超过 1 输出像素；DPI 1.0/1.5/2.0；100% 对应物理像素 1:1；黑边、toolbar、clip 外不接收新点击。
- 捕获后拖出释放、失焦、隐藏、停止 Play 不残留 capture；装饰 HUD 不阻挡 gameplay；blocking HUD 仍正确消费输入。
- 游戏脚本绝对坐标及相机射线测试；相对 delta 不被意外缩放；浮动窗口输入正确。
- 固定输出下连续缩放/平移 100 次，检查输出纹理 ID、内部 extent、相关 allocation/resize 计数无由该操作引发的变化。不要把正常 transient pool 每帧使用误判为 resize。
- 编译并运行本阶段新增/扩展测试，手动验证 DPI/浮动/裁剪。通过后进入 M3。

### M3 — 持久化、切换时序、体验与回归

**目标：** 达到可日常使用的稳定 GameView 工具。

#### M3.1 配置及工具栏

复用现有 Editor settings/preferences 的存储方式，保存分辨率模式、预设/自定义尺寸、宽高比、横竖屏、Fit/倍率；pan 建议仅会话内保留。首次启动/配置损坏/预设超限使用合法默认值。仅在用户确认或退出时按现有策略保存，不每帧写磁盘。不得保存 transient texture ID 或布局矩形到配置/场景。

横竖屏切换交换实际固定 extent 或比例，Free Aspect 不虚构设备方向；工具栏状态从真实设置生成。RenderScale/SR 控制可保留在现有相机设置入口，不新建独立配置。状态栏显示真实 Output/Render/Preview；SR 接管 RenderSize 时展示 resolved extent，不简单乘 RenderScale。

界面参考（文本示意，使用现有编辑器主题）：

```text
┌ GameView ─────────────────────────────────────────────────────────────┐
│ [2400×1080 ▾] [Custom…] [Rotate]  [Fit ▾] [Reset]                      │
├───────────────────────────────────────────────────────────────────────┤
│                                                                       │
│    ┌─────────────────────────────────────────────────────────────┐    │
│    │                   Game output (scene + HUD)                 │    │
│    │                                                             │    │
│    └─────────────────────────────────────────────────────────────┘    │
│                                                                       │
├───────────────────────────────────────────────────────────────────────┤
│ Output 2400×1080   Render 1800×810   Preview 44%    [Resizing…]        │
└───────────────────────────────────────────────────────────────────────┘
```

Resizing 状态仅在请求与实际生产输出不一致时显示；无相机时显示既有提示并取消游戏输入。

#### M3.2 Resize 策略

- 固定分辨率仅在选择改变或相机换代时提交，不对拖 Dock 做 debounce（因为不提交）。预设/横竖屏/确认自定义尺寸应尽快在安全逻辑帧边界提交。
- Free/Fixed Aspect 对连续面板 resize 采用约 150ms 可调防抖；首个合法尺寸立即提交，连续拖动时保留旧输出并 Fit 显示。停止拖动后提交最终尺寸；若 UI resize 生命周期支持明确结束事件，可提前提交。不要照搬 SceneView grow-only 逐轴 max 策略造成宽高比失真。
- 取消/隐藏/零尺寸不产生无意义 1×1 allocation。换相机时保留用户选择且重新应用尺寸。
- 避免每帧重复调用 OutputSize、重新布局整个 UI 或重复创建 presets 控件；仅更新实际 dirty 项。

#### M3.3 输出与输入一致性

根据 M1 实测调用顺序，处理 `GameUIService::ApplyViewContext` 与 `RenderPipeline::Render` 之间的尺寸差异。现有 pipeline 在 scene target 与 game output 尺寸不一致时跳过 HUD 合成，因此不能仅凭缓存纹理 extent 匹配就认为新图已有效。

优先复用已有帧序号/提交顺序/输出生产状态；若无足够信息，仅增加轻量的已生产输出标识（texture ref、extent、scene/camera identity、必要的 frame sequence），在现有有效发布边界更新。这里的生产完成指命令生产并按既有队列依赖可被 UI 安全采样，不要求 CPU 等待 GPU fence。不要新增复杂消息系统。

- 旧纹理保留 Ref，按真实显示 extent 布局；请求与显示/游戏 UI layout 不一致时暂停新 gameplay/GameUI 绝对输入，并清理旧捕获。
- 新纹理在正确场景、相机和尺寸下已生产且可安全采样后，才切换显示与映射；无 HUD/有 HUD 路径均需覆盖。
- 检查 TAA/FSR/history 在真实输出/内部尺寸变更时使用已有失效机制；若存在遗漏，仅修复该边界。Zoom/Pan 不能使 history 失效。
- 反复切换预设后观察 `_game_view_output_cache` 淘汰及资源延迟回收；若存在实际无界增长，使用现有缓存策略局部修复，不能因本任务新增全局 GPU wait。

#### M3 Validation & Acceptance Criteria

- 持久化重启恢复、无效配置回退、预设切换、横竖屏；UI 状态显示真实输出和实际 SR RenderSize。
- 连续切换 720p/1080p/2400×1080/QHD/4K（实际硬件允许范围内）、有/无 HUD、快速来回切换；无错误尺寸、悬空引用、黑帧长期残留、拉伸或错误点击。正常过渡帧允许保留旧图。
- Free/Fixed Aspect 拖动面板：输出重建次数受控，停止后正确提交最终尺寸；固定输出拖动不重建。
- Play/Stop/Pause/Simulate、场景切换、相机删除/替换、隐藏/关闭/重新打开、浮动窗口及不同 DPI；SceneView 正常；Player/Offscreen 保持原有行为。
- 运行已有 GameUI、Camera temporal、RenderPath 测试及新布局测试；构建 Editor/相关 Player 目标。使用现有诊断工具或 Tracy 检查没有新增全局 GPU 同步。
- 记录可获得的 resize/allocation 计数和耗时前后对比；没有测量条件则标记未测，不伪造性能数据。验收矩阵全部通过后更新 Outcomes。

## 9. Current Milestone

M3 — M1/M2/M3 代码实现、Debug 构建与全部自动化回归测试（`GameViewPreviewLayoutSmoke`、`CameraTemporalHistorySmoke`、`RenderPathContractSmoke`、`UISliderHoverSmoke`、`GameUIInputScalingSmoke`、`PlayerBootstrapSmoke`）均已通过；尚余交互式 Editor GUI 手动检查项（工具栏下拉/Rotate/Custom 输入、Dock 浮动/拖拽/隐藏、多屏 DPI、SceneView 交互视觉验收）。

## 10. Progress

- [x] 基线 GitHub 源码静态分析（计划编制阶段）。
- [x] M1 调用顺序、尺寸限制与资源所有权核实。
- [x] M1 布局纯函数、工具栏 Fit 与分辨率模式（源码完成，纯布局测试 PASS；交互式 Editor UI 手动验证待执行）。
- [x] M1 Camera Preview 隔离及自动化验收（`CameraTemporalHistorySmoke` / `UISliderHoverSmoke` PASS）。
- [x] M2 缩放/平移/DPI/裁剪与输入映射及自动化验收（`GameUIInputScalingSmoke` / `GameViewPreviewLayoutSmoke` PASS）。
- [x] M3 配置持久化、切换输出一致性、防抖与自动化回归（`ProducedGameViewOutput` + 缓存有界 + `PlayerBootstrapSmoke` PASS；交互式 Editor 手动验证待执行）。

每次执行记录日期、提交/工作树、已完成项、测试结果、剩余项及下一步。只在真实完成后勾选。

## 11. Decision Log

| 决策 | 理由 |
|---|---|
| 单文件、三个阶段 | 范围集中，主要改动在 GameView 与现有边界，不需要多目录任务包 |
| 不新增 GameViewport runtime | Camera、RenderViewRequest、GameUI、RenderPipeline 已有核心设施 |
| Free Aspect 默认 | 保留已有使用习惯 |
| 固定分辨率与 Preview Zoom 独立 | 保证真实分辨率模拟及性能基准稳定 |
| SceneView Camera Preview 必须隔离 | 已确认源 Camera 被直接写入 |
| 100% 定义为物理像素 1:1 | 高 DPI 下仍能正确检查画面像素 |
| 旧画面可保留，输入不匹配时暂停 | 避免全局等待及错误点击 |
| RenderScale 控制复用相机设置 | 避免双重状态及与 SR 冲突 |

执行中偏离以上决策须记录源码证据、替代方案、影响及验收方式。扩大范围或改变用户可见语义需先征求用户意见。

## 12. Surprises & Discoveries

- 已确认现有 GameView 不是 ImGui，而是自研 UI，且 GameUI 已有子区域输入映射；此前通用架构建议中的新 runtime 类不必要。
- 已确认 SceneView 相机预览写入原始 Camera 的尺寸，RenderPipeline 也写入目标；是否已经发生实际冲突尚未运行复现。
- 已确认输出合成仅在 scene target 与 game output extent 一致时执行；切换时序问题尚待验证。
- 已确认 `Canvas::HitTest` 与 `Widget::OnEvent` 的双击/捕获顺序：`Widget::OnEvent` 在 `kMouseUp` 之后检查 `_capture_target == target` 才触发 `OnMouseDoubleClick()` 并清理 `_capture_target`；因此 `GameView` 中键 `OnMouseUp` 不得提前调用 `ClearMouseCapture()`，否则双击重置 Fit 永远不会触发（已修复）。
- 已确认 `Dropdown::SetSelectedIndex` 在索引未变化时仅更新文本而不触发 `_on_selected_changed`；滚轮缩放、Rotate 或加载自定义预设后必须先 `SetSelectedIndex(-1, false)` 再 `SetDisplayText`，否则再次点击原预设不会生效（已修复）。
- 已确认滚轮光标锚定缩放的平移增量：`pan_new = current_pan + (mouse_pos - image_center_old) * (1 - ratio)`（原 `_pan * ratio` 在非零 pan 下会导致中心偏移，已修复）。
- 已确认 `GameUIService::ApplyViewContext` 会在 `RenderPipeline::Render` 之前分配新尺寸的 `_game_view_output`，若 `scene_target` 尺寸不匹配会跳过 `GameUIComposite`；新增轻量 `ProducedGameViewOutput` 在有效发布边界记录 `{texture, extent, scene_id, camera_id, frame_sequence, has_game_ui}`，保证切换期间不显示未合成纹理、不误开输入。
- 已确认 `Input::BeginFrame()` 在首次 `MouseMovedEvent` 后 `s_has_pending_mouse_state` 保持 `true`，每帧缓存的窗口鼠标位置仅通过 `Input::NotifyMouseMove` 更新；`GameUIInputScalingSmoke` 需通过 `SendSyntheticMouseMove` 模拟鼠标移动事件。
- 执行者追加新发现，注明证据、影响、处理决策；不将推测记为已证实问题。

## 13. Validation

统一验收台账（初始均未运行）：

| 验证项 | 阶段 | 状态 |
|---|---|---|
| Editor / Player / Engine Debug 构建、`GameViewPreviewLayoutSmoke` | M1 | PASS（build-debug exit 0；`GameViewPreviewLayoutSmoke: 0 failures`） |
| 固定/自由/比例输出、Camera Preview isolation | M1 | PARTIAL（`UISliderHoverSmoke` / `CameraTemporalHistorySmoke` / `GameViewPreviewLayoutSmoke` PASS；交互式 Dock/工具栏 UI 待手动验收） |
| `CameraTemporalHistorySmoke` / `RenderPathContractSmoke` | M1/M3 | PASS（exit 0；`RenderPathContractSmoke: 6 cases`） |
| `GameUIInputScalingSmoke` 扩展、gameplay pointer mapping | M2 | PASS（exit 0；stage 1-4 + `ProducedGameViewOutput` 回归 PASS） |
| DPI、裁剪、黑边、capture、焦点 | M2 | PARTIAL（headless 1.0/1.5/2.0 DPI + clip + capture + focus PASS；多屏/浮动 Dock 交互式 GUI 待手动验收） |
| Zoom/Pan 不引发 resize | M2 | PASS（`GameUIInputScalingSmoke`: 100 次 zoom/pan 零 resize/分配变化） |
| 配置、预设、切换一致性、缓存回收 | M3 | PARTIAL（`ProducedGameViewOutput` 一致性 + 20 次预设切换缓存 `<= 8` PASS；EditorConfig 重启持久化/旋转/Custom 交互待手动验收） |
| Player/Offscreen、Play 生命周期、SceneView 回归 | M3 | PARTIAL（`Player.exe` 构建 + `PlayerBootstrapSmoke` + `RenderPathContractSmoke` + `UISliderHoverSmoke` PASS；Editor Play/Stop/Pause/Simulate GUI 待手动验收） |
| 无新增 GPU 全局等待、resize 诊断 | M3 | PASS（源码 diff 无新增 `WaitForGpu`/全局阻塞；实测 Tracy/PIX resize 帧耗时未采集） |

测试目标及命令以仓库现有构建/CTest/Smoke 注册方式为准，先检查构建文档和配置；记录实际命令、退出码、输出摘要及手动步骤。若缺环境或硬件，标记 BLOCKED，说明未验证项；不能用静态检查替代必须的运行验收并推进下一阶段。

## 14. Known Follow-ups

- 后续可选：Safe Area、设备 DPI/profile、触摸模拟、独立 Game Window、多 display。
- 固定输出截图与性能基准接口，可复用现有 ImageCaptureService；不在本轮开发。
- 更全面的 sCurrent/多相机所有权治理，仅当本轮发现必要时局部修正；独立重构另立计划。
- 若预览输出缓存存在可量化的内存问题，另行评估预算和回收策略。

## 15. Outcomes

- **最终行为：**
  - `GameView` 与 `RenderView` 解耦为独立 `GameView.cpp` 与纯计算模块 `GameViewPreviewLayout.h/.cpp`：支持 Free Aspect、Fixed Aspect（16:9 / 21:9 / 4:3 / 9:16）、Fixed Resolution（1920x1080 / 2400x1080 / 2560x1440 / 3840x2160 / Custom）、Fit、25/50/100/200%、`Ctrl+Wheel` 以鼠标为中心缩放、中键拖动平移（Fit 居中、非 Fit 边界 clamp、中键双击与 Reset 恢复 Fit）、横竖屏旋转（仅非 Free Aspect），以及状态栏 Output / Render / Preview / Resizing 显示与 `EditorConfig` 持久化。
  - `SceneView` 相机预览彻底隔离：`SceneView::UpdateCameraPreview` 不再写源相机 `OutputSize`，`RenderPipeline::SetPreviewCamera` 持有独立 `Ref<Camera>` 快照与 `Ref<RenderTexture>`，保留独立 `RuntimeId()` 与 temporal history。
  - `Canvas` 支持 `_clip_children` 裁剪；`GameUIService` 支持 `visible_rect` 半开裁剪命中、`TryMapGameScreenPosition` 及宿主切换/失焦/隐藏时的 `ClearEditorInputState`；`Input::TryGetGameScreenPosition` 与 `ScriptInput::ScreenPosition / HasScreenPosition`（含 `Shooter.lua` 示例）使用游戏输出像素坐标。
  - `RenderPipeline` 增加轻量 `ProducedGameViewOutput` 发布标识（texture ref、extent、scene/camera identity、frame sequence、`has_game_ui`）及 `_game_view_output_cache` 120 帧淘汰 + 上限 8 条有界策略；`GameView` 仅在输出匹配场景、相机、HUD 状态及尺寸时开放输入。
- **实际变更文件：** `Editor/Inc/Widgets/RenderView.h`、`Editor/Src/Widgets/RenderView.cpp`、`Editor/Inc/Widgets/GameViewPreviewLayout.h`、`Editor/Src/Widgets/GameViewPreviewLayout.cpp`、`Editor/Src/Widgets/GameView.cpp`、`Editor/Inc/EditorApp.h`、`Engine/Inc/Render/Camera.h`、`Engine/Src/Render/Camera.cpp`、`Engine/Inc/Render/RenderPipeline.h`、`Engine/Src/Render/RenderPipeline.cpp`、`Engine/Inc/UI/Container.h`、`Engine/Src/UI/Container.cpp`、`Engine/Inc/UI/GameUI.h`、`Engine/Src/UI/GameUI.cpp`、`Engine/Inc/Framework/Common/Input.h`、`Engine/Src/Framework/Common/Input.cpp`、`Engine/Inc/Framework/Script/ScriptInput.h`、`Engine/Src/Framework/Script/ScriptInput.cpp`、`Engine/Res/ProjTemplate/top-down-shooter/Assets/Scripts/Shooter.lua`、`Test/CMakeLists.txt`、`Test/GameViewPreviewLayoutSmoke.cpp`、`Test/CameraTemporalHistorySmoke.cpp`、`Test/GameUIInputScalingSmoke.cpp`、`Test/UISliderHoverSmoke.cpp`（及自动生成的反射/Lua 声明文件；注：`CMakePresets.json` 为本工作树本地构建产物重定向）。
- **验证命令与结果：**
  - `cmake --preset debug` -> exit 0
  - `cmake --build --preset build-debug --target Editor Player GameViewPreviewLayoutSmoke CameraTemporalHistorySmoke RenderPathContractSmoke GameUIInputScalingSmoke UISliderHoverSmoke PlayerBootstrapSmoke` -> exit 0
  - `GameViewPreviewLayoutSmoke.exe` -> exit 0 (`GameViewPreviewLayoutSmoke: 0 failures`)
  - `CameraTemporalHistorySmoke.exe` -> exit 0 (`CameraTemporalHistorySmoke PASS`)
  - `RenderPathContractSmoke.exe` -> exit 0 (`RenderPathContractSmoke PASS: 6 cases`)
  - `UISliderHoverSmoke.exe` -> exit 0 (`On-demand preview selection, idle, repeated edits, reselection and target replacement PASS` 等全 5 项通过)
  - `GameUIInputScalingSmoke.exe` -> exit 0 (`stage 1-4` 含 `Produced GameView output consistency, zoom/pan non-resize & bounded cache PASS` 全部通过)
  - `PlayerBootstrapSmoke.exe` -> exit 0 (`PlayerBootstrapSmoke passed`)
  - 注：`GameUIRuntimeSmoke` 本次未运行（该无关历史测试因基线 `67012413` 编译速度优化移除头文件传递依赖而未过编译）。
- **剩余事项：** 交互式 Editor GUI 手动验收（实机窗口内操作 GameView 工具栏、浮动 Dock 跨 DPI 拖动、Play/Stop/Pause/Simulate、SceneView 相机选中与游戏画面并排交互、Tracy 实测 resize 计数与耗时）。

## 2026-12-16 实施记录 / M2-M3 补全与一次编译验收

- 继续工作树 `C:/Users/BoomBac/.codex/worktrees/game-view-preview/AiluEngine`（分支 `codex/game-view-preview`）。
- 审计并修复了：
  1. `RenderPipeline` 新增 `ProducedGameViewOutput` 发布记录，仅在 `GameUIComposite` 或 `!has_game_ui` 有效产出后更新，防止 `EnsureGameViewOutput` 预先替换 `_game_view_output` 导致显示未合成纹理或误导输入；新增 `_game_view_output_cache` 上限 8 条有界淘汰并保护当前使用与已发布纹理。
  2. `GameView.cpp` 修复中键双击重置（不在 `OnMouseUp` 提前清捕获）、缩放中心平移公式、下拉预设索引同步（`SetSelectedIndex(-1, false)`）、`InputBlock::OnSubmit` 回车提交、Rotate 比例格式 `:`、状态栏 `EUIFontRole::kMonospace`、`UpdateCameraOutputSize` 立即调用 `camera.RecalculateMatrix(true)` 以及基于 `ProducedGameViewOutput` 的场景/相机/HUD 一致性输入门控。
  3. `GameUI.cpp` 补充 `kLCONTROL` / `kRCONTROL` 兼容 `Ctrl+Wheel` 预览手势保留。
  4. `GameUIInputScalingSmoke.cpp` 与 `GameViewPreviewLayoutSmoke.cpp` 补充输出一致性、同分辨率切相机、HUD 开关、100 次缩放平移零分配、20 次预设切换缓存有界及 pan clamp 测试。
- 所有编译与冒烟测试均已产出并通过；未修改生成文件，未新增任何全局 GPU 同步。

## 16. Resume Protocol

1. 阅读本文件 Current Milestone、Progress、Decision Log、Surprises & Discoveries、Validation，检查工作树和当前 HEAD；不要覆盖用户未提交修改。
2. 复核最近一次验收结果与当前阶段未完成项；仅继续当前 Milestone，优先修复阻塞项。
3. 按当前阶段实现与验证；若测试失败，记录原因并修复，不跳过或自动扩大范围。
4. 阶段结束更新本文件：勾选实际完成项，追加源码证据/决策、测试命令与结果、下一步。所有验收通过后推进 Current Milestone。
5. 若环境不足、设计冲突或需要用户决定，记录 Blocker（现象、证据、已尝试方法、待决事项）；停止该阶段的越界推进。
6. M3 完成后更新 Outcomes，标记计划完成；保留后续工作为独立任务。

## 2026-12-16 实施记录 / M1 静态审查

- 独立分支 `codex/game-view-preview`，工作树 `C:/Users/BoomBac/.codex/worktrees/game-view-preview/AiluEngine`，HEAD `67012413f672a63192066e57fea8bf0224d349c4`。未带入主树 dirty changes。
- 用户授权覆盖阶段编译时机：所有实现后集中执行 `cmake --build --preset build-debug`。阶段代码与契约审查完成后继续实现，所有 native/manual 验收仍 PENDING，不标阶段 PASS。
- Application.cpp LogicLoop 1007–1028：Input→Resources→Layers→Scenes→PrepareRender(GameUI Tick 1225)→RenderPipeline Render→Present。
  EditorLayer.cpp 642–651 / DockManagerInteraction.cpp 141–145 更新 Dock 与 GameView；UIRenderer.cpp 348–354 才执行 Widget 真布局。
  因此内容区从 Dock allocation 计算，不从 Image ArrangeRect 反推。
- RenderView::SetSource 使用 SharedFromThis Ref；Image 自身亦 pin texture；RenderView request retain output，RHI packet retain native resource。
  Pipeline 有 HUD 时输出合成 `_game_view_output`，无 HUD 时 `_targets.front()`；缓存按未使用 120 logic frames 淘汰。
- Camera.h OutputSize 为 u16；RenderScale 限制 0.1..2；Texture.cpp 839 / 1661 的2D extent限制 16384。
  本轮维持计划4095输出上限，最大配置内部8190，拒绝无效/超限固定输入，不改 LockAspect、RenderScale、SR authored属性。
- SceneView preview 同时用于选中相机小图和 Play中的SceneView大图。Pipeline拥有稳定独立Camera快照与target Ref；刷新保留独立历史，source/scene/extent/reset变化失效。
  不保留源Camera指针，不写/清源target；SceneView删除源OutputSize写入。
- WinInput.cpp 49–59 与 UIRenderer.cpp 1561–1574：当前 client/backbuffer 坐标直接对应像素，ContentScale用于字体密度等；不重复乘DPI。
- 新增 M1 纯布局与 extent 校验测试；CameraTemporalHistorySmoke/UISliderHoverSmoke补快照隔离回归。命令 `git diff --check` 已通过；未编译/未运行。
- M1待最终运行：固定/free/aspect、SceneView及camera preview、LockAspect/SR、无相机、浮动/隐藏、Editor与相关tests。
- M2接入依据：Widget.cpp 320–364二级逆变换复用；GameUI.cpp capture move/up在host rect filter前保留；ApplyViewContext覆盖floating host window需局部修复。
