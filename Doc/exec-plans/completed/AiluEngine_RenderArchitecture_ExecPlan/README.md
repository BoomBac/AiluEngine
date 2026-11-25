# AiluEngine Render Pipeline / Renderer 破坏性重构 ExecPlan

> 基线：`AiluEngine_Source(20261120-102258).zip`（2026-11-20 上传）。
> 策略：**允许破坏 API、直接删除旧路径，不构造兼容层**。每个 Milestone 单独编译、验证、验收；当前 Milestone 未通过，不进入下一个。
> **2026-11-25 经用户放行归档。** M1、M3、M5 为 USER_RELEASED，M2、M4 为 Accepted。

## Purpose

将现有 `RenderPipeline / Renderer / SceneRenderPreparation / RenderFeature / RenderPass / RenderGraph` 从“部分新旧并存、Renderer 持有大量隐式当前状态”的架构，收敛成**清晰的 Frame → Scene → View → Graph → RHI 数据流**。优先提升正确性、可追踪性、可维护性和第二种图形 API 的可承载性，而不是追求更多类型或一次性加入新渲染特性。

## Scope

- 移除已经停用的 `RenderObject / VisibilityObject / ViewEntity / FramePacket` 全套实现和旧 ECS 注册事件。
- 删除非 RenderGraph 的传统相机渲染分支；统一常规 Scene Pass 的工作提交模式。
- 明确 Frame / Scene / View / Graph 级数据所有权与生命周期，消除共享 `RenderingData` 的跨视图状态污染。
- 保留 `RenderPipeline` 与 `Renderer` 两层，但更明确地分配职责；不再以 `Vector<Renderer>` 假装多 Renderer。
- 将基础渲染路径（Deferred / PathTracing，预留 Forward）与可插拔 RenderFeature 分开。
- 重写 Feature 的 View 适用条件、Pass 注入入口与 Pass 状态处理；Event 负责注入阶段，RenderGraph 资源依赖负责执行顺序。
- 将反射探针、静态漫反射探针、Cubemap、编辑器 Preview/Picking/Debug、Game HUD、窗口 Present、离屏捕获纳入新调度体系。
- 更新所有 Engine、Editor、Automation 的直接调用者；更改函数签名时**直接迁移调用点**，而非保留旧版重载。
- 修复已定位的 Camera LayerMask、首次分辨率状态、共享 per-scene FeatureFlags 等问题。

## Non-goals

- **不**重写 DX12/RHI 抽象，不新增 Vulkan/Metal 实现；仅要求 RenderGraph 之外不再暗中承担 Scene 渲染依赖。
- **不**重写全部 Shader/HLSL、PBR/光照算法、阴影滤波、DDGI、Surfel、RTXDI、TAA、FSR 算法。
- **不**将所有 Pass 变为数据驱动/脚本驱动，不实现大型注册表或多层 Manager/Service 层级。
- **不**在本计划中实现完整 Forward+/移动端路径，仅留下非硬编码扩展点。
- **不**把全帧/所有 Camera 强制合成一个超级 RenderGraph：初期仍允许每 View 独立构图、执行。
- **不**承诺并行录制、异步 Compute、多线程 Renderer 带来的性能提升；以正确性和明确线程边界为先。
- **不**修改无关资产序列化或对外文件格式；若必要，明确一次性转换，不维持双格式读写。

## Architecture Constraints

### 目标职责

| 层 | 唯一职责 | 不得承担 |
|---|---|---|
| `RenderPipeline` | Frame 开始/结束、RenderViewRequest 收集排序、FrameResource、输出与 Present 阶段调度 | Primitive 遍历、Pass 内部资源绑定、特定光照算法 |
| `SceneRenderPreparation` | 一帧一次的 Scene 快照、Primitive/Material/Light 基础数据上传与版本管理 | 读取某个 View 的 `_feature_flags`、修改独立 Camera 的资源 |
| `Renderer` | 解析 View 配置、Cull/Shadow 准备、选择 RenderPath、注入 Feature、构建执行单 View Graph | 全局长期持有“当前 Camera 的可变临时字段”、跨帧资源缓存无界增长 |
| RenderPath（轻量策略/函数） | 组织 Deferred、PathTracing 等**基础** Pass | 承担可选的 TAA、Fog、SSAO、UI 等 Feature |
| `RenderFeature` | 自声明适用条件、在指定阶段注册 Pass、管理自身长寿命历史资源 | 直接更改 Renderer 的私有当前状态、依赖未声明的 Pass 顺序 |
| `RenderGraph` | 资源声明、依赖验证、版本、同步、Pass 执行、调试快照 | 业务层 View/Scene 选择决策 |
| RHI / `GraphicsContext` | 设备能力、GPU 资源、编码/提交/Present | 推断 RenderFeature 调度语义 |

### 推荐逻辑结构（控制新增文件数量）

```text
RenderPipeline
  ├─ FrameResource / FrameCoordinator
  ├─ RenderViewRequest[]  (Camera, Preview, CubemapFace, Probe, Offscreen)
  └─ SceneRenderPreparation
        └─ SceneRenderData（单次 SceneFrame 快照）
            ↓
Renderer::RenderView(RenderViewContext)
  ├─ CullResult / ShadowSet / ViewConstants
  ├─ RenderPath::BuildBasePasses（Deferred / PathTracing；Forward 预留）
  ├─ RenderFeature::SupportsView + AddRenderPasses
  └─ RenderGraph（每 View 构建、编译、执行、EndFrame）
            ↓
        RHI / DX12
```

优先使用现有 `RenderPipeline.h/.cpp`、`Renderer.h/.cpp`、`RenderingData.h`、`SceneRenderPreparation.h/.cpp`。建议新增**少量**公共头（例如 `RenderViewContext.h`、`RenderPath.h`），不要每新增一个数据结构就开一套 `.h/.cpp`。源码可按需要拆 `Renderer` 内部辅助实现，但不得先大拆文件再设计数据所有权。

### 明确的破坏性变更

1. 删除 `RenderPipeline` 中的旧对象/可见性/FramePacket 类型和成员，删除 `Scene.cpp` 的旧 AddRenderObject 回调。
2. 删除 `_is_use_render_graph` 运行时开关与旧相机渲染分支（含 TempRT 回退）；正式渲染必须通过 RenderGraph。
3. 允许替换 `RenderFeature::AddRenderPasses(Renderer&, const RenderingData&)`，并一次性更新 Built-in + Editor Feature。
4. 允许删除 `RenderPass::BeginPass/Execute/EndPass` 的**传统绘制语义**；所有 Scene GPU 工作迁移后再做最终删除。
5. 允许移除 `Renderer::SubmitTaskPass()` 和旧的 `Renderer::Render(Camera, Scene, Request)` 直接入口，替换为明确的 RenderPipeline Capture / RenderView 请求协议。
6. 允许删除 `Renderer::GetRenderGraph()` 对 Editor 的可变直接暴露；用 Renderer/Pipeline 的调试请求接口代替。
7. 允许更改 `RenderGraph::Execute` 数据参数签名，**但必须**同步迁移 Pass Record Callback、Frame Debugger 和自动化测试调用方。

### 不可破坏的系统行为

- 主相机 GameView、SceneView、编辑器 Preview/选取/Gizmo、Window Present、Game HUD 合成、离屏目标有效。
- 普通 Camera / Cubemap 六面 / ReflectionProbe / StaticDiffuseProbe 不互相覆盖资源或状态；烘焙 SH Projection 与 Readback 顺序正确。
- PostProcess 线性 HDR→最终输出、Exposure/TAA 历史、Forward 透明、Motion Vector、Shadow、各 GI Feature 的既有效果仍可运作。
- 显式维护 ImageCapture / RenderGraph Debug Snapshot / Texture Preview 功能与稳定的 camera/view identity。
- RHI 层不得新增对 Editor、ECS Scene 或 Feature 头文件的依赖。

## Baseline（源码核对过的事实）

- `Engine/Src/Render/RenderPipeline.cpp`：`Initialize()` 仅创建一个 Renderer；`Setup()` 的旧 RenderObject 处理已注释，但 `Engine/Src/Scene/Scene.cpp` 中仍注册 `OnAddRenderObject` 回调，队列仍被追加。
- `Engine/Inc/Render/RenderPipeline.h`：旧 `RenderObject / VisibilityObject / ViewEntity / FramePacket`、`_frame_packets`、`_pending_add_render_objs` 仍在；新帧调度已使用 `FrameResource`。
- `Engine/Src/Render/Renderer.cpp`：`Render()` 兼顾 Camera/Probe/Cubemap、Shadow、直接 TaskPass、Graph；`CollectViewPasses()` 同时包含基础渲染路径与 Feature 适用条件；`RecordViewGraph()` 未在循环中检查 `pass->IsActive()`。
- `Engine/Inc/Render/RenderingData.h`：`RenderingData` 同时存储 Scene、View、Graph Handle、历史/后处理与可变指针；`_pre_width/_pre_height` 在构造时没有默认值；`ScenePrimitive` 未包含与 View LayerMask 对应的字段。
- `Engine/Src/Render/Renderer.cpp`：`Cull()` 接受 `ViewCullInput::_layer_mask`，但当前没有据此过滤 `ScenePrimitive`。
- `Engine/Src/Render/SceneRenderPreparation.cpp`：`PrepareScene()` 根据 `request._feature_flags` 写 `CBufferPerSceneData::g_EnvironmentEnabled`；Scene 每帧只准备一次时，这个值会随首次请求不同而改变。
- `Engine/Inc/Render/Features/RenderFeature.h`：同时存在 `OnRecordRenderGraph` 与传统 `Execute/BeginPass/EndPass` 接口，`ERenderPassEvent` 作为注入顺序使用。
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`：RenderGraph 构建 Resource DAG 并编译执行；多个无资源依赖 Pass 的执行顺序不能仅依靠 `ERenderPassEvent` 推断。
- `Engine/Src/Scene/RenderSystem.cpp`：反射探针/静态漫反射探针直接调用 `renderer->Render()`；静态探针紧接渲染记录 SH Project + Readback，不能简单改为延迟排队而丢失顺序。
- `Editor/Src/Widgets/EditorLayer.cpp`、`Editor/Src/Widgets/RenderGraphTextureWindow.cpp`、`Editor/Src/Automation/AutomationCaptureService.cpp`：直接持有/读取 Renderer 的 Feature、Graph 和 Debug 接口；需同步更新。

以上是静态源码检查，**没有运行原项目、GPU 捕获或性能测试**。所有性能、图像一致性和启动能力均由执行阶段建立基线并验证。

## Target Outcome

1. 正常帧的主要调用链：`RenderPipeline::RenderFrame -> PrepareSceneFrame -> RenderView -> RenderGraph::Execute -> Present/Output`。
2. Scene 的共享数据不随某个 View 或 Probe Request 改变；所有需要不同 FeatureFlags 的常量位于 View/Pass 层。
3. Renderer 不保留跨 Camera 指向临时 Stack `ShadowSet` / `Camera` / `CullResult` 的全局当前状态；每 View 资源可追踪并按生命周期释放。
4. 基础渲染路径决策集中且仅有一份，Feature 自主声明适用条件；不再保留重复的 `EFeatureViewPolicy` 与特殊分支。
5. Scene 相关 GPU 工作必须入 RenderGraph；不可纳入的 Swapchain/Platform UI 使用显式的后 Graph/Present 同步边界。
6. 移除全部被淘汰 API 与死代码，无 `#if OLD_RENDERER`、无转发旧接口、无永久双路径。
7. 至少完成 Deferred 主路径、PathTracing 开关路径、Probe/Cubemap、Editor 与 Offscreen 的可重复验证。图像基线与图像验收按 progress.md 的 D007 只使用 Editor；Player 可保留编译和非图像功能验证。

## Relevant Files

> 均相对于 `AiluEngine/`。执行时必须再检查源码现状，不得假定工作树与 2026-11-20 压缩包完全一致。

| 子系统 | 入口与主要文件 |
|---|---|
| Pipeline | `Engine/Inc/Render/RenderPipeline.h`；`Engine/Src/Render/RenderPipeline.cpp` |
| Renderer | `Engine/Inc/Render/Renderer.h`；`Engine/Src/Render/Renderer.cpp` |
| View / Scene data | `Engine/Inc/Render/RenderingData.h`；`Engine/Src/Render/SceneRenderPreparation.h/.cpp` |
| Pass / Feature | `Engine/Inc/Render/Features/RenderFeature.h`；`Engine/Inc/Render/Features/CommonPasses.h`；`Engine/Src/Render/Features/*.cpp`；`Engine/Src/Render/2D/SpriteRenderFeature.cpp` |
| Graph | `Engine/Inc/Render/RenderGraph/RenderGraph.h`；`Engine/Src/Render/RenderGraph/RenderGraph.cpp`；`Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp` |
| Camera / resources | `Engine/Inc/Render/Camera.h`；`Engine/Src/Render/Camera.cpp`；`Engine/Inc/Render/FrameResource.h`；`Engine/Inc/Render/ShadowSystem.h` |
| Scene callers | `Engine/Src/Scene/Scene.cpp`；`Engine/Src/Scene/RenderSystem.cpp` |
| Frame / backend | `Engine/Src/Framework/Common/Application.cpp`；`Engine/Src/RHI/DX12/D3DContext.cpp` |
| Editor / debug | `Editor/Src/Widgets/EditorLayer.cpp`；`Editor/Src/Widgets/RenderView.cpp`；`Editor/Src/Widgets/RenderGraphTextureWindow.cpp`；`Editor/Src/Render/PickPass.cpp`；`Editor/Src/Render/EditorDebugFeature.cpp` |
| Automation / capture | `Editor/Src/Automation/AutomationCaptureService.cpp`；`Editor/Src/Automation/ViewCaptureService.cpp`；`Engine/Src/Render/ImageCapture/*` |
| UI | `Engine/Src/UI/UIRenderer.cpp`；`Engine/Src/Render/RenderPipeline.cpp`；GameUIService 相关定义与调用点 |

## Milestone Overview

| 顺序 | 文件 | 阶段目标 | 核心验收 |
|---|---|---|---|
| M1 | `m1-legacy-removal-and-correctness.md` | 删除旧 Pipeline / 传统相机路径，修复立即可确定的正确性问题 | Engine+Editor 编译；Layer/多相机/缩放/Graph 基线可用 |
| M2 | `m2-render-path-and-feature-contract.md` | 基础 RenderPath 与 Feature/Pass 合约重整 | Deferred/PathTracing/Probe 选路明确；Feature 过滤无隐式 Renderer policy |
| M3 | `m3-scene-view-contexts.md` | 场景与视图上下文、数据与资源生命周期改造 | Scene 共享上传与 View 参数隔离；不同相机/Probe 顺序不影响图像 |
| M4 | `m4-capture-output-and-graph-submit.md` | 收敛 Capture、TaskPass、Cubemap、HUD 与输出路径 | Probe→SH readback 正确；Scene GPU 工作统一入 Graph；Editor 图像验收与 Player 非图像回归 |
| M5 | `m5-validation-and-hard-cut.md` | 全调用方收口、调试/自动化/性能基线与硬切完成 | 零旧接口、验证矩阵通过、无重大内存/状态回归 |

## Milestones / Execution Rules（全局规则）

- **只执行当前 Milestone**；完成 Validation、填写 `progress.md` 的 Outcomes 并记录证据后才开始下一阶段。
- 不做“以防万一”的兼容模式、fallback、多套配置。每次接口变更**同一个 Milestone 更新所有调用方**并确保编译。
- 改动遵守工程风格：局部变量小写下划线；成员 `_lower_snake_case`；静态 `s_`；常量 `kCamelCase`；类型/函数 CamelCase；代码尽量 160 列内。
- 遇到 Graph 资源依赖时先声明 Read/Write，禁止依靠 `ERenderPassEvent` 或函数调用顺序代替依赖；副作用顺序须显式表示或由输出资源连接。
- 不将 `RDG::RGHandle`、短期 `ShadowSet*`、Camera Stack 指针跨 Graph/Frame 保存；历史纹理由 Owner 持有，临时 Graph Handle 每次构图重新生成。
- 更新头文件依赖时优先前置声明，渲染共享数据只放少量公共头。不要把所有 Feature 头引到 `Renderer.h` 或 `RenderPipeline.h`。
- **主动删除**多余 `RenderGraph off` / Legacy 类 / wrapper / deprecated API。若有尚未迁移的使用者，不应悄悄回退，直接让构建失败并完成迁移。
- 允许修复旧行为中的明显 bug（Layer、尺寸历史、Scene Request 污染）；其余画质变化需要记录差异、原因与回归策略。
- 验收必须覆盖 Engine 和 Editor 的实际构建配置；有 CI/测试框架就复用，没有则创建最小可重复 Smoke Case。禁止声称未经运行的测试已通过。

## Current Milestone

`M5 — 全调用方验证与硬切收尾` 已获用户放行并归档。M3 交由用户验证的事项与 M5 剩余验收项见 `progress.md` 和 `m5-validation-and-hard-cut.md`。

## Progress

见 `progress.md` 和 M5 记录。按 D007，图像基线及验收来自 Editor。

2026-11-24 本机续做已修复 Picking 主线程完成与 batch GPU 销毁顺序，新增真实 GPU 回归和 Debug 构建通过；
原生 Picking/Preview、Scene 切换、两主题 Graph 选择/冻结已有本机证据，剩余 Graph 搜索/清除和来源切换未验收。
用户停止 Computer Use 后明确放行 M3 并承担后续验证。M4 已 Accepted，M5 据 D022 放行归档。

## Decision Log

- D001：保留 Pipeline/Renderer 层次，删除伪多 Renderer 容器，Renderer 聚焦 View。
- D002：RenderGraph 为常规场景渲染唯一执行路径；不保留传统 fallback。
- D003：基础 RenderPath 采用小规模枚举与函数组织，不引入继承层级；后续真实需要多 backend 时再扩展。
- D004：允许每 View 独立 Graph，不强制全帧 Graph；优先处理状态隔离。
- D005：保留应用层 Native UI/Present 分离的可能性，但必须显式声明 Graph 输出→后续提交的同步顺序。
- D006：Probe 捕获涉及后续 SH/Readback，不接受仅排队而破坏原有时序的简单替换。
- D020：M4 GPU 顺序验收采用 Native Debug/GBV、Graph snapshots 与独立数值/readback oracle，未建立 PIX 交互会话；Cubemap/SH 和 VolumePreview 使用数值而非独立 PNG 作为对应检查依据。D007 的 Editor 图像门与 Player 非图像边界保持。
- D022 用户授权归档 M5。重构前性能基线、历史内存归因及原生工具交互的证据缺口见 M5 记录。

## Surprises & Discoveries

- 旧 FramePacket 并非仅头文件残留：Scene 中仍绑定旧 RenderObject 创建事件，存在不消费队列。
- `SceneRenderPreparation` 存在 Scene CB 与 Request 相关的混写，与多 View 数据复用理念冲突。
- `StaticDiffuseProbe` 当前在 `renderer->Render()` 返回后立即安排 SH Project 和 Readback；其重构必须将 GPU 依赖显式连起来。
- Editor 已直接操作 `GetRenderGraph()._is_debug`；需要 Debug Facade/Request 入口，而非让 Graph 再次泄露给编辑器。

## Validation（全局）

基线用 Debug/Release 或项目已有代表性配置（记录工具链和 Build Target）；图像基线和图像验收只通过后台启动的 Editor 与抓帧 skill 完成，不使用 Player 图像。至少抓取启动、主相机、第二相机、Editor Preview、Cubemap 六面、ReflectionProbe、StaticDiffuseProbe 多遍、透明物体、影子、TAA/Exposure/Bloom、Game HUD、窗口与 Offscreen、RenderGraph debug、Pick、纹理预览。记录**画面、日志、GPU 错误、帧时间/显存、Graph Pass/Resource 数**。质量差异判据在每阶段文档中定义；不能以截图看上去差不多替代类型/依赖/生命周期验证。

## Known Follow-ups

- Forward+ / Mobile RenderPath 实现；ViewFamily 跨眼/跨相机共享优化；GPU Driven / indirect draw；RenderGraph 并行录制；异步 Compute；资源内存预算；多后端支持。**均不作为本计划的隐藏任务。**
- `capture_view` 临时指定新尺寸首帧可能遇到新字号 atlas pending；现有诊断与原生尺寸完整文字证据保留。
- 已记录的 Native PSO metadata warnings 和静态 Type allocator 警告，以及 M5 尚未验收的性能基线和原生工具交互，见 M5 记录。

## Outcomes

**M1 USER_RELEASED，M2 Accepted，M3 USER_RELEASED，M4 Accepted，M5 USER_RELEASED。计划已归档。**

M5 完成旧接口收口。Debug 构建、主要 GPU 回归、Editor 抓帧和 Player 非图像测试均有通过记录。历史私有内存差值四组均未重现，分配来源仍未确定。

## Resume Protocol

1. 先读 `README.md` 的 Architecture Constraints、Milestone Overview 和全局规则。
2. 读 `progress.md` 确认归档决策和各阶段验收状态。
3. 后续处理单个遗留项时，读取对应阶段文件及原始工件，并核对当前源码和环境。
