### M2 — CommandRecordingContext / PSO / Capture 值合同

现状：`CommandBuffer.h` 因 `RHICommandBuffer::_recording_context` 按值包含 `GraphicsPipelineStateObject.h`，后者还包含 Shader.h 与 PsoRecipeCache。实测边 79.370s / 77 路径。不要拆 RHI 线程或 CommandBuffer 对象模型。

#### M2.1 Runtime PSO 合同及录制 Context

- 新增 `Render/PsoRuntimeTypes.h`，迁移 `RuntimePsoKey` / `RuntimePsoKeyHash`（原头约 134–161 行），保留构造、比较、hash 的全部字段和实现位置。`PsoKey` 复用既有 `PsoKey.h`；不能新定义另一种 key 或改变 process-local identity / canonical native content 区分。
- `ShaderVariantHash` 当前在 Shader.h 内声明，为 `u32`。将其迁入既有稳定基础合同（优先 CoreType 中 shader ID 附近，若实际仓库已有窄 ShaderTypes 则复用），Shader.h 和新 Runtime 头共用唯一别名。避免为了 alias 引回 Shader.h。
- 新增 `Render/CommandRecordingContext.h`，原样迁移 `ResolvedPipelineBinding` 和 `CommandRecordingContext`（原 PSO 头约 323 行至结尾）。保留 `AILU_API`、私有嵌套类型、成员顺序、静态 miss counter、原 inline 函数体；非模板实现暂保留在 GraphicsPipelineStateObject.cpp，不强制新增 CPP。
- Context 直接依赖 RuntimePsoKey、PsoKey、PipelineState 值、RenderingStates 中 `CommandRenderingStatesData`、RHI primitive topology、FrameCaptureReason、CoreType 中 PipelineResource::AddiInfo、容器及 atomic/span。`GraphicsPsoRequest`、`GraphicsPipelineStateObject`、`Shader`、`GpuResource`、`FrameCaptureWriter` 在合法处前向声明；注意 Ref 是 shared_ptr，而不是假定任意模板支持不完整类型。
- **热路径不变：** `_local_runtime_pso_cache` 64 项、`ResolvedBindingBuffer::kInlineCapacity` 64、首次 overflow 的 reserve/assign/count 行为、View/clear、dirty flags、stencil/topology、PSO miss 计数、Shader revision、request/pso 引用生命周期一律原样保留。不得引入堆分配、替换容器或调整 cache 命中策略。
- `GraphicsPipelineStateObject.h` 引入 Runtime 窄头，按兼容需要可保留 Context 的单向 include（Context 不回引 PSO manager）；CommandBuffer、D3DCommandBuffer 以及其消费者只在调用管理器/PSO 实现时包含完整 PSO 头。检查所有 `Configure*`、`FindMatchPSO`、`RecordingContext()`、dirty reason 和捕获调用点。

#### M2.2 Capture / CommandBuffer 收窄

- `Render/ImageCapture/ImageCaptureTypes.h` 当前直接包含 Render/Texture.h；将其改为 TextureTypes/CoreType/AlgFormat 及 String/Vector/SmartPtr 等真实窄合同，保留 EResourceState、ETextureDimension、EALGFormat 的默认枚举值及 CPU 数据所有权，不改任何 capture/readback 回调。
- 新增 `Render/FrameDebugger/CapturePassMetadata.h`，原样迁移 `CapturePassMetadata`（FrameCaptureTypes.h:19），包括 `Ref<const RDG::RenderGraphDebugSnapshot>`、sorted/submission index、parallel recording 标志。保留 RDG snapshot 的 const Ref 及所有权，禁止借用 raw pointer 替代；FrameCaptureTypes.h 继续通过窄头兼容提供该类型。其余 FrameCaptureTypes 不扩拆。
- `CommandBuffer.h` 将完整 GraphicsPipelineStateObject include 替换为 CommandRecordingContext；将 debugger 条件 include 收窄为 CapturePassMetadata 与必要 forward；检查 Texture、RendererAPI 的真实依赖。通过 TextureTypes/CoreType、Object、SmartPtr、容器、RHI command type、数学值等补齐，并为 Texture/RenderTexture/ComputeShader 等提供合法声明。原按值 `RTHandle`、RenderGraph Fwd、所有默认值保留。
- 审计 `#if AILU_ENABLE_FRAME_DEBUGGER` 开启/关闭、DX12、Player/Editor/SDK 模式的类型可见性；保留命令池、录制/取消、提交/回收 fence、capture writer、CapturePassMetadata 的原始语义。

#### M2 Acceptance Criteria

- [x] Runtime key/hash、ResolvedPipelineBinding、Context、CapturePassMetadata 都只有一个定义，原符号/导出/方法唯一；ShaderVariantHash 不通过完整 Shader 引入。
- [x] `CommandRecordingContext.h` 不可达完整 PSO manager 或 Shader 实现头；`CommandBuffer.h` 不再通过 Context/捕获值到达完整 PSO manager，实际必要完整消费者已迁移。
- [x] ImageCaptureTypes 不依赖完整 Texture；CapturePassMetadata 不依赖完整 FrameCaptureTypes；开启/关闭 debugger 分支均有直接依赖审计。
- [x] 对比迁移前后 Context 字段与 inline 方法，确认两个 64 容量、overflow、cache/fence/所有权协议及统计行为无修改。

