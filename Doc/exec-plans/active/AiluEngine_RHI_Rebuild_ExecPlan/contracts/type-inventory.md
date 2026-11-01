# Contract A — 通用类型清单与层级归属（M5 主契约）

## Purpose / Scope / Non-goals

建立唯一类型所有权表；不是直接要求全局替换 `Render::*`。所有高层 API 可先通过适配保持。禁止为每个 GPU 枚举创建无必要的类。

## Baseline（M5 实施前）

- `Render/AlgFormat.h`：`EALGFormat`+DXGI 解析混合。
- `Render/Texture.h`：`SamplerDesc`、`EFilterMode`、`EWrapMode`、Texture/RT format、TextureDesc、GetView。
- `Render/Buffer.h`：`EGPUBufferTarget`/BufferDesc、Render 层 Buffer 对象。
- `Render/PipelineState.h`：Compare/Stencil/Blend/Cull/Fill/Topology/Raster/Depth/RenderTargetState。
- `Render/CoreType.h`：EResourceUsage 与 DX12 式 EResourceState。
- `Render/Material.h`：`Render::ETextureUsage` 为材质语义，注意命名冲突。

## M5 已实现的类型归属

| 文件（相对 `Engine/Inc`） | 当前声明/职责 |
|---|---|
| `RHI/Types/Flags.h` | 显式启用的 enum bitwise 运算及 `HasAnyFlags` / `HasAllFlags` |
| `RHI/Types/CoreTypes.h` | `ETextureDimension`、创建用途 `ETextureUsage` / `EBufferUsage`；尚未迁移 Desc |
| `RHI/Types/Format.h` | 69 个 typed `EPixelFormat`、Aspect/Class/Family/ComponentKind、`FormatInfo`、`FormatFootprint`、`FormatCapabilities`、`EFormatStatus` |
| `Render/LegacyFormat.h` / `.cpp` | `Ailu::EALGFormat` 与公共 typed 格式的显式双向桥接；实现 `AlgFormat.h` 声明的 byte/channel metadata adapter；不 include DXGI |
| `RHI/DX12/D3DFormat.h` | native typed/resource/view 映射、设备 capability 查询及 context-owned 固定缓存 |

固定 metadata 与设备能力分离，格式可映射不代表设备支持。公共头无 Windows 图形 SDK 依赖；162 个旧格式枚举名称及序数保持不变。
`Render::ETextureUsage` 保留材质语义。`RHI::ETextureUsage` 仅表达创建许可，不能作为当前执行 Access 或 Native State 使用。
`GetPixelByteSize` / `GetFormatChannel` 复用 typed metadata，分别保留 BC0、unsupported0/-1 以及 RGB10A2 typeless4 的 legacy 行为。

## 后续类型目录（尚未实施）

| 目标文件（相对 `Engine/Inc/RHI/Types`） | 公共类型 | 不应包含 |
|---|---|---|
| `ResourceDesc.h` | `TextureDesc`, `BufferDesc`, `EMemoryUsage`, `Extent3D`；复用现有 `CoreTypes.h` 用途声明 | viewport 相对尺寸、Load/Store、Clear、CPU Image |
| `Sampler.h` | `SamplerDesc`, `EFilter`, `EMipmapFilter`, `EAddressMode`, `ESamplerReduction`, Compare, BorderMode | Material Asset 类型 |
| `ResourceView.h` | `TextureViewDesc`, `BufferViewDesc`, `ESubresourceAspect`, `TextureSubresourceRange`, View Type | DX12 Descriptor Handle、编号魔法常量 |
| `PipelineDesc.h` | `VertexInputDesc`, `EPrimitiveTopology`, `RasterizerDesc`, `DepthStencilDesc`, `BlendAttachmentDesc`, `GraphicsPipelineDesc`, `ComputePipelineDesc` | Shader Asset 对象直接作为 RHI Contract |
| `BindingDesc.h` | `EShaderStage`, `EBindingType`, `BindingLayoutDesc`, `BindingSetDesc`, `PushConstantRange`, `EBindlessIndexType` | Root parameter/Descriptor heap 实现 |
| `CommandTypes.h` | `EQueueType`, `EAccessType`, `EPipelineStage`, `ResourceBarrierDesc`, `RenderPassAttachmentDesc`, `ClearValue`, `Viewport`, `Rect2D` | D3D12_RESOURCE_STATES |
| `DeviceCaps.h` | `DeviceLimits`, `DeviceFeatures`, `ETextureFeature`, `DeviceInfo`；复用 `Format.h` 的 `FormatCapabilities` | 各种无条件“支持”猜测 |

命名空间已固定为 `Ailu::RHI`；新旧同名类型的实际调用须限定命名空间。后续迁移复用上述声明，不建立第二套等价枚举。

## 职责不变量

1. Create Usage = 有哪些创建期用法被允许；View = 看到哪些字节/层/格式；Access = 当前命令如何读写；Native State = 后端物理屏障；Pass Attachment = Load/Store/Clear 与 Layout 语义。
2. `TextureDesc` 存真实绝对尺寸；RG 的 `RelativeExtentDesc` 计算后再传 RHI；`Material/TextureAsset` 可以持有 SamplingSettings，但物理纹理与采样器分离。
3. 单一物理 Texture/Buffer 类型，Render 层 2D/3D/Cube/RT 等是业务包装；不要对每个 Texture 维度强制新增虚继承层级。
4. `EFormat` 元数据优先定义 canonical 布局/类别；设备支持与性能不属于纯格式表，由 DeviceCapabilities 查询。
5. 设备能力差异通过 `Result/Status` 返回可诊断错误；不能 silent fallback 到其它格式、filter、usage。
6. `D3D12_*` 只允许出现 DX12 适配文件或必需平台 interop，公共头 `rg`/编译测试禁止。

## 类型与所有权流程

`Desc + name` → `Normalize` → `Validate(desc, caps)` → `CreateTexture/Buffer/Sampler` → `ViewDesc` → `GetOrCreateView` → `Bind` → `Submit(fence)` → `Retire(fence)`；所有 Cache Key 都使用规范化 Desc + 必要的设备标识，View 使用资源 `Handle+Generation` 与 `ViewDesc`。

## Validation / Acceptance Criteria

- M5 已实现表有明确声明位置、旧→新映射及必要的 Backend/high-level 兼容函数；后续目录中的类型在所属 Milestone 单独验收。
- 纯 C++ 测试可独立包含公共类型头，不需要 Windows D3D12 SDK。
- 负向测试：传入创建用途/格式冲突，得到稳定诊断，不因枚举不匹配而偷偷转成默认类型。
- 本契约可随 M5 冻结后微调，但任何更改必须更新 Decision Log 与相关阶段验收。

## Known Follow-ups / Resume Protocol

M5 负责类型表冻结；M6–M13 只在对应里程碑修改本契约涉及的 API，避免一次改完所有文件。
`Texture::sRGB` 的可写 authoring 状态及其 artifact/Editor 用法保持原样；与物理格式的 sRGB 一致性属于 M7，不能靠替换成 metadata 偷改资产语义。
