# Contract D — Texture / Buffer / View 的资源契约（M7–M9）

> M15 contract review / 2026-11-03 (D107): 当前源码归属与兼容边界见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；旧阶段的验收数字/失败保留，本次动态验收以progress和ValidationReport为准。

## Purpose

统一 GPU 资源描述、格式兼容、访问范围与缓存身份，RenderGraph 与普通渲染走相同 RHI 规则。

## TextureDesc（Resource 创建时的信息）

| 字段 | 规则 |
|---|---|
| `dimension` | 1D/2D/3D（资源维度），Cube 通过 2D array + cube-compatible + 6 面 View，或将 cube-compatible 明确做 create flag；不把 Cube 当 API 资源维度混用 |
| `format` | `EPixelFormat`，设备校验；Depth 资源与 SRV view 的后端 typeless 必须由适配层处理 |
| `width`, `height`, `depth_or_layers` | 推荐 `Extent3D` 与 `array_layers` 分字段；3D depth 与 2D array layers 必须区分 |
| `mip_levels` | 明确值为 `>=1`；是否支持 0=Auto 由高层 explicit helper 计算，RHI Desc 不用 0/UINT_MAX sentinel |
| `sample_count` | 必须由 DeviceCaps 支持；MSAA 与 mip/storage/compressed 等组合显式校验 |
| `usage` | `Sampled/Storage/ColorAttachment/DepthStencilAttachment/CopySrc/CopyDst/ResolveSrc/ResolveDst`（Resolve 可作为 access 而非创建位，根据后端映射审计冻结） |
| `allow_view_reinterpretation` | 显式允许的 View Format 集；不默认允许 RGBA8 sRGB/reinterpretation；需要对应 caps 检查 |

RenderGraph `RelativeExtentDesc`、Clear/Load/Store 从 `TextureDesc` 移除，迁到 RG/Attachment。用于 Window Swapchain 的外部 Image 用 Import 资源模板，必须明确 owner/initial/final/access/fence。

## BufferDesc

- `_size: u64`，`EBufferUsage`（Vertex/Index/Uniform/Storage/Indirect/CopySrc/CopyDst/AccelerationStructure/ASBuildScratch 等按真实需求添加），`EMemoryUsage`（GpuOnly/CpuUpload/CpuReadback），`alignment` 在 DeviceCaps/映射处校验。
- `Structured/Raw/Typed` 是 BufferView 的解释方式，不是无条件独占的 Buffer 创建目标；某些后端约束由兼容验证补足。
- `Append/Consume` counter 是独立 native resource，CounterHandle 与主资源一同退役；不要把 counter 隐式塞进 `_size` 或静默修改公共 BufferDesc。使用它的 View/Binding 显式标注 counter。
- Upload buffer 映射、GPULocal update 通过 Copy queue/DynamicUploadAllocator；Readback buffer 显式 GPU→CPU Copy + Fence 完成后 Map，不能仅靠 Readable bool。

## TextureViewDesc / BufferViewDesc

- ViewIdentity = `(resource_handle.index, resource_handle.generation, normalized_view_desc)`；缓存键额外包含 device identity（如跨 Device）。
- `TextureViewDesc`：ViewType (Sampled/Storage/ColorAttachment/DepthStencil), ViewDimension (2D/2DArray/Cube/CubeArray/3D...), aspect (Color/Depth/Stencil), format, baseMip/mipCount/baseLayer/layerCount；仅 3D RTV/UAV 支持必要的 w-slice window（不是 subresource index）。
- `BufferViewDesc`：SRV/UAV/CBV 或 Vertex/Index 解释，`offset_bytes`/`size_bytes`、Typed format / Structured stride / Raw，UAV 可关联 Counter 及其 offset；有整数溢出、对齐、范围测试。
- 一个 Texture 的 Subresource Range 使用 aspect+mip+layer；D3D12 subresource 索引转换写在后端，不能假设 3D W-slice 是 mip/array layer。
- 资源销毁/重建/Handle generation 变化时旧 View 失效；Descriptor 分配由 M1 的 Fence 退役机制控制；不依赖地址重用判定。

M9 实施冻结：`ViewHandle` 是 resource-owned cache 的借用 identity，保存 device、registry index/generation、native resource version、view index/generation。
命令引用持有精确 native 主资源/counter，M1 recording 持有 immutable descriptor copy；不是 ViewHandle 自身持有另一套 registry owner。
外部 counter 同一逻辑 View 的 native 版本变化时，在下一次请求原位刷新 entry 并递增 view generation，旧 handle 失效；已录制旧版本继续受 Fence 保护。
新 Texture View 绑定以 description 的 mip/layer/aspect 决定状态；legacy selector 仅作 alias，跨旧 10000 分区或 reserved main SRV 9999 明确拒绝，不能静默覆盖。
CpuUpload 的显式 View 绑定创建期 native snapshot；与命令已选 immutable 版本不一致时拒绝，legacy current-data binding 使用同一 converter 的临时 staging descriptor。

## Copy / upload Footprint

- BC/Depth 的 row pitch、block extent、subresource offset 由 FormatInfo + 后端 copy footprint 计算；涉及 D3D12 对齐必须只存在 DX12 文件；负向测试覆盖非整块尺寸、最后一个 mip、数组、MSAA copy/resolve。

## Acceptance Criteria

TEX-01..TEX-10、BUF-01..BUF-10、VIEW-01..VIEW-12 在对应里程碑详列；共同约束为合法 Desc 映射与 API 生成一致，非法 Desc 明确返回错误，资源池 Hash+Equal 不碰撞误复用，GPU in-flight 不回收。

## Baseline / Relevant Files / Non-goals / Resume Protocol

`Render/{Texture.h,Buffer.h,ResourcePool.h,GpuResource.h}`、`RHI/DX12/{D3DTexture.h,D3DBuffer.h,D3DResource.h,DescriptorManager.h}` 及 `.cpp`；不要在 M7–M9 重写 RenderGraph DAG 或 Vertex/Index 高层对象。单阶段只读自己的里程碑，按 Gate 先后推进。
