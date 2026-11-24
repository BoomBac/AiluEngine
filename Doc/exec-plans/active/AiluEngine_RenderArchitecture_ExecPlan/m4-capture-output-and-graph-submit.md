# M4 — Capture / TaskPass / Cubemap / Game HUD / 输出提交收口

## Purpose

把 Scene Renderer 之外仍在提交 GPU 工作的入口整合成可追踪、生命周期正确的调用协议；尤其解决 Probe 直接重入 Renderer、静态 TaskPass 绕过 Graph、Cubemap 多次 DoRender、UI 与 Capture 同帧提交顺序等问题。

## Scope

- 新的 `RenderViewRequest` + 明确的 CaptureJob/Completion 协议，覆盖 Camera、EditorPreview、ReflectionProbe、StaticDiffuseProbe、CubemapFace、Offscreen。
- 替换 `RenderSystem` 对 `renderer->Render()` 和 `SubmitTaskPass` 的直接调用；保证 SH Projection/Readback 与 Cubemap 渲染之间 GPU 顺序可验证。
- 去除静态 `_p_task_render_passes`；所有 Scene 相关 TaskPass 走 Graph，完成后删除旧绘制语义 `RenderPass::Execute/BeginPass/EndPass`。
- 移除 `Vector<Scope<Renderer>> _renderers` 和 `_renderers[0]` 结构；统一唯一 Renderer 的所有权/访问方式，并直接更新 Engine/Editor/Automation 调用点。
- Scene 输出、GameHUD、Window/Offscreen、Native Editor Overlay 的生产与消费顺序明确；控制显示纹理缓存和调试 API。

## Non-goals

- 不将所有原生 Window UI、ImGui 或 OS 级 Present 强行放入同一个 RG Graph。
- 不改变静态漫反射探针的 SH 算法、增加烘焙 Bounce 次数或修改输出资产格式。
- 不重写 ImageCaptureService 的文件格式/图片编码，仅接管 GPU 源、时序与可用性。
- 不实现多 Renderer、多设备、异步 Compute 或多队列 GPU 调度。

## Architecture Constraints

### Request 和渲染时序

- 所有 View Request 有明确 ViewId、Purpose、Camera/View **值快照**、输出 `Ref<RenderTexture>`、目标 Subresource、FeatureFlags、SceneIdentity、提交序号。
- 绝对不把 `RenderSystem` 中临时 `Camera camera;` 或 `Camera::GetCubemapGenCamera` 的地址放进延迟队列；若 Camera 资源无法复制，构造专用 `CameraRenderSnapshot`（矩阵、ViewPos、Projection、Jitter、View Flags、Target Ref）。
- 同帧 Scene 主相机、Preview 与 Capture 的顺序必须显式；Capture 结果和后继工作以 GPU 资源依赖连接，不能依赖 CPU `renderer->Render()` 返回便认定 GPU 已执行。
- 允许每 View 有独立 RenderGraph，但多个 Graph/CommandBuffer 的提交顺序和 Fence 依赖必须明确保证：Cubemap Face0..5 完成 → SH Project → Readback；同一资源跨 Graph 切换状态须有显式同步/状态跟踪。
- Probe Shadow 更新共享资源时，必须确保 6 个 Face 所需的 Shadow 数据一致、只安排一次必要的 ShadowSet 录制；若选择共享 ShadowSet，必须覆盖整个 Cubemap Capture 生命周期。
- Scene、Camera 和 Output 的生存期都覆盖其 GPU 工作提交；取消的 Bake 不能向新 Scene/新 Probe 写入旧 Readback。

### 非 Scene 命令的边界

- 场景效果、Scene Debug 绘制、GPU 计算后处理、Probe Project/Readback等一切可声明 GPU 资源读写的工作，**优先统一进入 RenderGraph**。
- Swapchain Present、平台窗口 UI、ImGui 等可保留显式后 Graph 提交；必须有单一调度点确保 `GameOutput → Native UI/Present` 顺序和资源转换，不允许暗中让另一个线程在消费尚未提交的输出。
- `GameViewOutput`/`Presentation` 缓存必须按稳定 ViewId + 规格复用或有限期淘汰；禁止依尺寸组合无限增长。

## Baseline

- `Engine/Src/Scene/RenderSystem.cpp`：反射探针第 140 行附近 `SubmitTaskPass` → `renderer->Render`；静态探针第 346 行附近 `renderer->Render` 后立即 `StaticDiffuseProbeProjector::Execute/ReadbackBuffer`。
- `Engine/Src/Render/Renderer.cpp`：Cubemap `for face=1..6` 内生成临时 Camera；`Render()` 末尾遍历静态 `_p_task_render_passes` 且直接调用 BeginPass + Execute；`DoRender` 为 Scene Graph 添加 FinalBlit/PreparePresentation。
- `Engine/Src/Render/RenderPipeline.cpp`：每帧主 Camera + Preview 准备；`Render()` 先渲染 Camera，再手动 Composite GameUI，再录制窗口 UI/窗口捕获；存在 UI 并行录制分支。
- `Engine/Inc/Render/RenderPipeline.h`：`Vector<Scope<Renderer>> _renderers`；`EnsureGameViewOutput` 管理的缓存按尺寸累计。
- `Editor/Src/Widgets/RenderView.cpp` 使用 `SubmitTaskPass`；RenderGraphTextureWindow/EditorLayer 直接查 Renderer Graph/Debug API。
- `Engine/Src/RHI/DX12/D3DContext.cpp` 调用 Pipeline FrameCleanup，原有线程/FrameResource Slot 时机需保留。

## Target Outcome

- Pipeline 统一收集/调度正式 View + Probe/Capture + Editor View；Renderer 只提供 `RenderView` 与输出结果，不对外暴露可重入直接 `Render()`。
- Capture 六面 → 各自 FinalBlit → 必要的滤波/SH Projection → GPU Readback 的顺序可从调度与 Graph Debug 追踪。
- 没有静态 TaskPass 队列，也没有只调用 `BeginPass/Execute` 的遗漏路径。
- GameView/Player 输出组合依赖明确，Editor Preview/Pick、Window Capture 与 Offscreen 输出正确。

## Relevant Files

- `Engine/Src/Scene/RenderSystem.cpp`, `Engine/Src/Render/Renderer.cpp/.h`
- `Engine/Src/Render/RenderPipeline.cpp`, `Engine/Inc/Render/RenderPipeline.h`
- `Engine/Inc/Render/Features/RenderFeature.h`, `Engine/Src/Render/Features/CommonPasses.cpp` 等 TaskPass 实现
- `Engine/Src/Render/ImageCapture/*`, `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Editor/Src/Widgets/RenderView.cpp`, `Editor/Src/Widgets/EditorLayer.cpp`, `Editor/Src/Widgets/RenderGraphTextureWindow.cpp`
- `Editor/Src/Automation/AutomationCaptureService.cpp`, `Editor/Src/Automation/ViewCaptureService.cpp`
- `Engine/Src/Framework/Common/Application.cpp`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Engine/Src/UI/UIRenderer.cpp`

## Milestones

### 实施顺序

1. **列出所有 GPU 提交入口**：搜索 `ExecuteCommandBuffer`、`SubmitTaskPass`、`GetRenderGraph()`、Renderer `Render()`、`BeginPass/Execute/EndPass`，按 Scene Graph / Capture Work / UI Present / Resource Upload 分类。列明 CPU 线程、GPU Queue、资源读写/提交顺序。未列清前不要直接大规模重排。
2. **引入稳定请求**：定义 `RenderViewRequest`，由 Pipeline 唯一收集并处理。Camera/Preview/Offscreen/Probe/Cubemap 使用统一字段；临时 Camera 立即转换为值快照，输出资源持有强引用。对同帧请求的 SceneId/FrameId/ViewId 做日志，可在 Debug Snapshot 中查看。
3. **收敛主 View 调度**：`RenderPipeline::Render()` 负责 ViewRequest 收集、SceneFrame Prepare、View 顺序/依赖、输出结果集合。唯一 Renderer 使用 `Scope<Renderer>`；`GetRenderer(index)` 等假多实例 API 直接删除并迁移。
4. **Cubemap 捕获正式建模**：由 CaptureRequest 产生 6 个 `CubemapFaceView`；每 Face 使用独立 ViewConstants、合法目标 Subresource、Depth/Color，复用允许共享的 Scene/Shadow 前置结果。不要直接让旧 `DoRender` 被循环重入；改为显式多 View 调用。
5. **ReflectionProbe / TaskPass**：将原 `comp._pass` 的 Filter/Prefilter 逻辑接在 6 面完成之后，注册入 Graph 或显式依赖任务。删除 `_p_task_render_passes/SubmitTaskPass/RemoveTaskPass`，同步迁移 Editor `RenderView.cpp` 相关入口。
6. **StaticDiffuseProbe**：将 Cubemap 六面与 `SH Project/Readback` 合并在一个 CaptureJob 的 GPU 依赖链或受控的跨 Graph sequence 中；确保 Projection 执行不会早于六面最后一次写入。Readback callback 的 bake_data/scene/probe 版本标识必须校验，以防 Scene 切换和重启烘焙后的迟到回调写旧数据。当前多遍烘焙的 readback/下一遍推进逻辑仍要成功。
7. **输出与 HUD**：将 GameHUD 合成作为输出目标的显式 Pass/Stage，明确 HDR/Linear → LDR/sRGB 编码策略与 LoadAction。Native UI/Window Present 可以保持 Graph 外提交，但 Frame 调度必须等待先前 GameOutput 录制/提交完成，并使用显式 State/Barrier 合约。维护 Preview Dirty、Offscreen、WindowCapture 的特殊要求。
8. **Debug 封装**：Editor 不再写 `GetRenderGraph()._is_debug`，改为 `SetRenderGraphDebugEnabled` 等有界 API；Snapshot/TexturePreview 使用稳定 ViewId；尽量复用现有 Renderer Debug 方法与 FrameDebugger，不增加第二份 Snapshot 管理器。
9. **删除旧 Pass 执行语义**：仅当全仓不存在依赖时删除传统 `RenderPass::Execute/BeginPass/EndPass`（或将极少数非 Scene 任务改为独立名义清晰的 GPU Command，而非隐藏在 RenderPass 中）。更新所有 Build/Editor/Automation。

### 需要特别守住的顺序

```text
SceneFrame Prepared
  -> Cubemap Face 0,1,2,3,4,5 写目标子资源
  -> Probe Prefilter / StaticDiffuse SH Project 读取完整 Cubemap
  -> Readback 任务提交 / GPU Fence
  -> CPU Readback Callback（校验 bake token 与 scene identity）
```

只有 CPU 调用次序，不等于完成 GPU 依赖；测试必须观察 GPU 资源顺序、Barriers/Fences。

## Current Milestone

M3 Accepted 后进入，先审计 GPU 提交入口、资源状态与线程边界。

## Progress

- [ ] GPU 提交点完整清单
- [ ] 稳定 RenderViewRequest + CaptureJob
- [ ] Cubemap/ReflectionProbe/StaticDiffuseProbe 迁移
- [ ] TaskPass 和 Renderer 直接重入路径移除
- [ ] GameHUD/Window/Offscreen 资源依赖与输出一致
- [ ] Editor/Automation/Debug 全部调用方迁移

## Decision Log

- RenderSystem 不应再直接调用 Renderer 的低层执行入口；需要明确 Submit/Complete 协议。
- 允许 Graph 外保留平台层命令，但必须纳入 Frame 提交管理，而不能以 TaskPass 的名义绕过依赖。
- `RenderViewRequest` 应持有拷贝或强引用，不能借用 Stack Camera。

## Surprises & Discoveries

- `RenderSystem` 既有实时 ReflectionProbe，又有分帧多遍 StaticDiffuseProbe；简单延迟 Render 并让原函数继续立刻 Record SH 会产生顺序错乱。迁移时优先保持一条 CaptureJob 的完整依赖链。
- Editor TexturePreview 和截图可能把临时 RenderTexture 指针留到下一次 UI 更新；调整资源 Cache 时要在 GPU/CPU 双方完成后再淘汰。

## Validation

- [ ] M1–M3 全部必测用例继续通过；Engine、Editor、Player/Offscreen 目标构建完成。
- [ ] ReflectionProbe Cubemap 六面图像对应正确方向，无错面、黑面、读写同一 Subresource 冲突或重复 Shadow 更新。
- [ ] StaticDiffuseProbe 至少完成一次完整烘焙及**多遍**烘焙，SH 值有限且非全零；重启 Bake/切换场景时迟到 Readback 不写入新结果。
- [ ] 反射探针与主相机交换顺序、同帧包含 Preview 时，输出/Feature Flags/Shadow 不互串。
- [ ] Game HUD 叠加时 Editor GameView 与 Player 输出的线性色彩→sRGB 结果一致；窗口背景与 UI 不被错误清空。
- [ ] WindowCapture/Offscreen/ImageCapture 各至少一个实际输出；Editor Pick 与 TexturePreview 有效。
- [ ] 搜索 `SubmitTaskPass|RemoveTaskPass|_p_task_render_passes|GetRenderer\(index\)` 无活跃旧路径；旧 `RenderPass` 三类绘制回调无业务调用。
- [ ] 图形调试器检查关键 Capture→SH→Readback 顺序与跨 Graph 状态转换正确；无 D3D12 状态/生存期警告。

## Known Follow-ups

M5 再建立全覆盖的性能/Debug 验证和最终去旧硬切；避免在 M4 中顺带做新的 Forward+ 或异步 Compute。

## Outcomes

待执行。记录资源序列图、GPU 调试证据、SH Bake 结果与 commit 于 `progress.md`。

## Resume Protocol

确认 M3 Accepted；先复查 CaptureJob 调度及 Callback 生命周期，再推进未完成的依赖迁移，M4 验收前不开始 M5。
