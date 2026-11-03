# Contract E — Binding / Pipeline / Command（M10–M12）

> M15 contract review / 2026-11-03 (D107): 当前源码归属与兼容边界见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；旧阶段的验收数字/失败保留，本次动态验收尚以progress和ValidationReport为准。

## Purpose

统一现代 GPU API 的 ShaderStage、Binding Layout、Pipeline State、Command Recording 和 ResourceAccess，保持现有 PSO Cache、Shader Reflection、CommandBuffer 双层模型。

## Binding

- `EShaderStage` (Vertex/Pixel/Compute/Geometry/Hull/Domain/Mesh/Amplification/RayGen/Hit/Miss/Callable) 是 shader 阶段可见性，DX12 root visibility / Vulkan stages 由后端转换。
- `BindingLayoutDesc` 记录 `(set, binding, binding_type, stage_flags, count, flags)` + `PushConstantRange`；与 HLSL register/t/space 的映射只在 Shader Reflection/Compiler 约定与 Backend 层。
- `BindingSetDesc` 记录资源 View、Sampler、Dynamic Uniform 等绑定；建议 immutable layout / immutable set 或“版本化 snapshot”以保证 in-flight 不变；不设计每 draw 额外堆分配。
- `BindlessTable` 保留现有稳定索引约定；分配/回收必须 Fence 安全、避免同帧重用覆盖正在执行的任务。不要在 M10 重做 Descriptor heap 算法（已 M1 完成）。
- Shader 反射映射与手写布局要比较并可输出诊断；跨阶段资源绑定不使用裸 DX12 根参数编号作为公共键。

## Pipeline

- `EPrimitiveTopology`, `ECullMode`, `EFrontFace`, `EFillMode`, `ECompareFunc`, `EStencilOp`, `EBlendFactor`, `EBlendOp`, `EColorWriteMask` 及对应 state desc。
- `RasterizerDesc`（Cull/FrontFace/Fill/DepthBias/Conservative/Multisample）、`DepthStencilDesc`（Depth test/write/function、front/back stencil/read/write mask）、`BlendAttachmentDesc`（每 MRT、Alpha/Color 各自 Factor/Op）、`VertexInputDesc`（stream/binding/offset/stride/rate/format）、`MultisampleDesc`（sample count/mask/alpha to coverage）及 `RenderTargetFormatsDesc`。
- GraphicsPipelineDesc 汇合 Shader handles / layouts / attachment formats / states；ComputePipelineDesc 汇合 compute shader / layout；RayTracingPipeline 可暂保留旧结构并提供明确的 adapter，不能削弱已有 DXR。
- PSO Key = version + canonical desc + shader fingerprint + target format/sample count + 后端/设备/driver/SDK 可用的兼容标识；禁用 RAM 指针和 padding 参与 persistent key；旧 Artifact 必须显式版本失效而不是重用错误。
- 动态状态（Viewport/Scissor/BlendConstants/StencilRef）明确由命令录制，而非污染 pipeline key；具体支持边界由 caps 约束。

## Commands and synchronization

- Device 拥有 native 创建、能力查询；Queue 负责 submit/fence；CommandList 录制；legacy `CommandBuffer` 继续进行前端 Packet→Backend translation。
- Access 可表述读写、阶段、SubresourceRange；转换成 D3D12 Legacy Barrier 的状态映射显式而非强制 `static_cast`；先兼容原 M2/M3 tracker，不引入全新 tracker。
- Cross queue 明确 Release/Acquire 或 Wait/Signal Fence，按 Backend 实际规则；禁止仅靠 CPU frame index 判断 GPU 完成。
- Pass Attachment 的 Load/Store/Clear 与 TextureDesc 分离；UAV 写→UAV 读写的 ordering 检查仍需 Barrier；同资源多子资源状态独立。
- Import/export 外部 SDK Native Resource 保留 Escape Hatch，标注 owner、期望初态/终态和 Fence 协议。

## Validation

BIND-01..10、PSO-01..10、SYNC-01..12 每个阶段独立实现具体样例；包含错误反射、布局冲突、in-flight Descriptor、DX12 DebugLayer、多个命令列表与队列、RenderPass Load/Clear/Store 组合。

## Non-goals / Relevant Files / Resume Protocol

不强制新的 Shader 编译语言、自动合批算法或 GPU scheduler。涉及 `Render/{Shader.h,Material.h,PipelineState.h,PsoKey.h,GraphicsPipelineStateObject.h,GfxCommand.h,CommandBuffer.h,CoreType.h}`、`RHI/DX12/{D3DGraphicsPipelineState.*,D3DCommandBuffer.*,D3DResourceStateTracker.*,D3DQueueResourceStateTracker.*,DescriptorManager.*}`。各阶段只处理本里程碑。
