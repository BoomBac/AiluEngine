# Contract A — 通用类型清单与层级归属

更新：2026-11-03，M15 源码清单。物理 RHI 的语义 owner 与资产/业务兼容 DTO 分开登记，不以同名推断重复实现。阶段状态见 `../progress.md`；本清单不新增运行通过声明。

## Purpose / Scope / Non-goals

建立可查的唯一物理类型所有权表，保留确有调用的高层适配。不强制全局替换 Render 类型，不为未来第二后端创建额外虚继承体系。

## Historical baseline（M5 实施前）

`Render/AlgFormat.h` 混合格式与 DXGI；`Texture.h` 混合 authoring sampler/format/desc/view；`Buffer.h` 混合 target/view/default permission；`PipelineState.h` 定义 states；`CoreType.h` 定义 legacy usage/state。以下是当前源码归属，不覆盖该历史基线。

## 当前公共物理类型归属（M5–M14 已实施）

路径相对 `Engine/Inc`，命名空间为 `Ailu::RHI`，除表内明确标出的 Render/tool 层。

| 文件 | 实际声明 / 职责 | 与早期草案的区别 |
| --- | --- | --- |
| `RHI/Types/Flags.h` | opt-in enum bitwise、`HasAnyFlags/HasAllFlags` | Create Usage 与 Access 分开 |
| `RHI/Types/CoreTypes.h` | `ETextureDimension/ETextureUsage/EBufferUsage` | 用途仅是创建许可，不是执行状态 |
| `RHI/Types/Format.h` | 69 typed `EPixelFormat` + Unknown；Aspect/Class/Family/ComponentKind、`FormatInfo/FormatFootprint/FormatCapabilities/EFormatStatus` | metadata 与设备查询独立；无 public typeless/plane-only identity |
| `RHI/Types/Sampler.h` | `SamplerDesc`、filter/mipmap/address/compare/reduction 枚举、`SamplerCapabilities/SamplerHandle`、Normalize/Validate/Canonical hash/equal | 不包含 Material Asset；旧 authoring DTO 在 Render |
| `RHI/Types/Texture.h` | `Extent3D/TextureDesc/TextureLimits`、mip helper、Normalize/Validate/Canonical hash/equal | 实际拆为 Texture.h，未采用草案统一 ResourceDesc.h；不含 relative viewport、Load/Store/Clear |
| `RHI/Types/Buffer.h` | `EMemoryUsage/BufferDesc/BufferLimits`、Normalize/Validate/Canonical hash/equal | 无默认 view/counter；内存用途不等于 buffer usage |
| `RHI/Types/ResourceView.h` | `EViewType/ViewHandle` | 与资源 owner/generation 绑定的 typed identity；无 DX12 descriptor handle |
| `RHI/Types/TextureView.h` | `ETextureViewDimension/TextureSubresourceRange/TextureViewDesc` 及验证/规范化 | aspect 用 `EFormatAspect`；未增加草案 ESubresourceAspect |
| `RHI/Types/BufferView.h` | `EBufferViewType/EBufferViewMode/BufferCounterBinding/BufferViewDesc/BufferViewLimits` | typed/raw/structured/AS 与 counter 解释分离 |
| `RHI/Types/Binding.h` | `EShaderStage/EBindingType/EBindingFlags/BindingDesc/BindingLayoutDesc/PushConstantRange/BindingValue/BindingSetDesc/BindlessTableHandle` | 实际为 Binding.h；native root 参数和 heap 位置由后端拥有 |
| `RHI/Types/PipelineDesc.h` | Raster/DepthStencil/Blend/VertexInput/Multisample/RenderTargetFormats、`GraphicsPipelineDesc/ComputePipelineDesc`、topology 与验证/identity | Shader semantic identity 与 native bytecode/root snapshot owner 分开；Compute desc 不意味着独立新 Compute factory 已完成 |
| `RHI/Types/CommandTypes.h` | `EQueueType/EAccessType/EPipelineStage/BufferRange/ResourceAccessDesc/ResourceBarrierDesc`、Load/Store/Clear 和 `RenderPassAttachmentDesc` | 不采用 D3D12 state 数值；不虚构草案中的 Viewport/Rect2D 公共类型 |
| `RHI/Types/DeviceCaps.h` | `EDeviceFeature/DeviceCaps` 与显式 feature/sample-count 校验 | 实际为 DeviceCaps，避开 Win32 DeviceCapabilities 宏；无草案 DeviceLimits/DeviceFeatures/DeviceInfo |
| `RHI/Device.h` | context-borrowed `RHIDevice`，能力/格式查询和 Texture/Buffer/Sampler/View/Graphics PSO 创建 | concrete non-virtual service；仍返回既有 Render wrappers，PSO 输入仍为 owned GraphicsPsoRequest |
| `RHI/Queue.h` | context-borrowed `RHIQueue`，Submit/SubmittedValue/CompletedValue/IsComplete/Wait/WaitIdle | 只暴露生产 Graphics/DIRECT queue；enum 中 Compute/Copy 不代表生产多队列已实施 |
| `RHI/Swapchain.h` | context-borrowed `RHISwapchain`，窗口登记/resize/backbuffer/present 边界 | 保留现有多窗口 owner 与 frame boundary |
| `Render/GraphicsServices.h` | `Render::GraphicsServices`：Shader compile/capture/timer | 属于 Render/tool 服务，不进入 Device 公共语义 |

## Backend 与高层 owner

| 位置 | 当前职责 |
| --- | --- |
| `Render/LegacyFormat.h`、`Engine/Src/Render/LegacyFormat.cpp` | `EALGFormat` ↔ typed format、byte/channel metadata adapter；无 DXGI include |
| `RHI/DX12/D3DFormat` | typed/resource/view DXGI 映射与 format capability cache；映射成功不能替代设备支持 |
| `RHI/DX12/D3DSampler`、`DescriptorManager` | sampler native conversion/cache/opaque handle 解析与 fence descriptor 生命周期 |
| `RHI/DX12/D3DTextureFactory`、`D3DDeviceTexture` | validated physical allocation、direct device texture wrapper；现有 registry/fence owner 不变 |
| `RHI/DX12/D3DTextureView`、`D3DBufferView` | typed view cache、完整 desc equality、resource generation 与 native descriptor/resource retention |
| `RHI/DX12/D3DPipelineDesc` | legacy/canonical DTO → physical pipeline desc → native descriptor；shader snapshot/bytecode 不由 desc 凭空取得 |
| `RHI/DX12/D3DCommandAccess` | access/stage → native/tracked state、ordering barrier；既有 tracker 负责状态合并和提交 |
| `Render/RenderGraph/RelativeExtent.h`、RG/FrameResource | relative viewport 解析、logical/physical lifetime 与 attachment policy；不进入物理 texture key |

## 必须保留的同名 / legacy 类型

- `Render::TextureDesc/BufferDesc` 是活跃 wrapper/authoring DTO，经 `LegacyTexture.h/LegacyBuffer.h` 导出唯一物理 desc。RG/FrameResource pool 仍实例化 legacy texture adapter，并以 canonical physical equality/hash 匹配。
- `Render::SamplerDesc` 及 Texture/Pipeline reflected enums/states 保留资产 schema；`Texture.gen.cpp`、`TextureArtifact.cpp` 与 Material 的真实调用证明不是纯死代码。生成文件必须由工具更新。
- `Render::ETextureUsage` 是 Material 语义，`RHI::ETextureUsage` 是创建许可，不应合并。
- 旧 `EResourceState/EResourceUsage`、binding packet selector、GraphicsContext facade 有真实业务/backend consumer；公共 access/service 就绪不等于所有调用者已迁移。
- M15 仅删除已证明无调用的 `IsShadowMapFormat`、两个 `ToRhiPixelFormat`、`DepthTexture`、`TotalGPUMemeryUsage`、`GetMainGPUSRVHandle`。全库证据见 `../evidence/M15/legacy-audit.md`。

## 职责与生命周期不变量

1. Create Usage 表达创建许可；View 表达字节/子资源/格式范围；Access 表达命令读写；Native State 属于后端；Pass Attachment 表达 Load/Store/Clear。
2. 物理 TextureDesc 为绝对尺寸；RelativeExtent 由 RG 解析。作者 sRGB/sampling 设置与物理格式/不可变 sampler 分别保存。
3. D3DContext 仍是 native device/queue/window/worker/compiler 的 composition owner。Device/Queue/Swapchain/Services 借用它，不引入新 registry、scheduler 或第二套寿命。
4. 规范化/验证在创建和 typed view 边界执行；cache 比较完整 key，提交/取消/退役使用现有 registry、descriptor claims、真实 queue fence。
5. DX12 SDK 属于后端与明确 native interop。公共类型头独立包含和静态禁止 SDK 引用须通过可重复脚本验证，不能凭清单宣称通过。

## Validation / Resume

M5 冻结了初始格式表；M6–M14 已在各自阶段实施其余表项，原“尚未实施”目录不再代表现状。各阶段证据与限制由 progress/evidence 保留，M11/M12 用户放行不改写为全部 GPU/视觉测试通过。M15 source audit、Debug build、自动测试、capture transport、图像分析、实际视觉验收分别记账；本清单不单独关闭 FINAL-01..10。
