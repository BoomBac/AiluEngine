# Contract G — 原计划、旧 API、目标 API 迁移对照（M0–M15）

## 原计划合并规则

| 2026-10-19 旧 Milestone | 新执行阶段 | 处理策略 |
|---|---|---|
| M0 tests | 新 M0 | 原文保留，增加 P0 hash/pool gate |
| M1 descriptors | 新 M1 | 原文完整保留 |
| M2 state correctness | 新 M2 | 原文完整保留；公共状态去 DX12 迁至 M12 |
| M3 retire/submit | 新 M3 | 原文完整保留 |
| M4 packet | 新 M4 | 原文完整保留 |
| M5 boundaries | 新 M13 | 历史原文在 `archive/m5-rhi-boundaries.md`，其 `BND-*` Gate 必须完成 |
| M6 RG integration | 新 M14/M15 | 历史原文在 `archive/m6-rendergraph-integration.md`，`RG*` Gate 和最终回归须全覆盖 |

## 旧→新 API 位置（M5 格式接缝已落实，其余仍为后续规划）

| 旧接口 | 新类型/组件 | 迁移阶段 | Adapter 删除阶段 |
|---|---|---|---|
| `Ailu::EALGFormat` + `ConvertToDXGIFormat` | `Render/LegacyFormat` 的 `RHI::ToPixelFormat` / `FromPixelFormat`；native 转换仅在 `RHI/DX12/D3DFormat` 文件 | M5 已实现 | M15；存储兼容函数保留 |
| `GetPixelByteSize` / `GetFormatChannel` | `AlgFormat.h` 导出声明、`LegacyFormat.cpp` 查询统一 typed metadata；保留 BC/unsupported sentinel 与 native-only 例外 | M5 已实现 | 存储/CPU 兼容 helper 保留 |
| `Render::ETextureFormat` / `ERenderTargetFormat` | `Texture.h::ToRhiPixelFormat` 复用旧 asset/preset resolver；资源 Desc 迁移仍待 M7 | M5 接缝已实现 / M7 | M15 视序列化约束 |
| `Render::SamplerDesc` / `GetSamplerIndex` | `RHI::SamplerDesc` + `Device::GetOrCreateSampler` | M6/M10 | M15 |
| `Render::TextureDesc` | `RHI::TextureDesc` + RG 的 RelativeExtent/Attachment | M7/M14 | M15 |
| `Render::BufferDesc` / `EGPUBufferTarget` | `RHI::BufferDesc` / `EBufferUsage` / `BufferViewDesc` | M8/M9 | M15 |
| `GetView(type,mip,slice)` | `GetOrCreateTextureView(TextureHandle,TextureViewDesc)` | M9 | M15 |
| Shader `SetTexture/SetBuffer` | `RHI::BindingLayout/BindingSet`，Render 层兼容包装 | M10 | M15 |
| `PipelineState.h` 聚合 states | `RHI::PipelineDesc.h`，Render PSO 请求 Adapter | M11 | M15 |
| `EResourceUsage` / `EResourceState` | `RHI::ResourceAccess/Stage/Barrier` → DX12 native states | M12 | M15；必要 RG 兼容保留 |
| `GraphicsContext` 大接口 | `Device/Queue/Swapchain/Services` + Facade | M13 | M15 |

## Generated / Serialized 兼容

- M5 保留全部 162 个旧枚举名称与整数（`EALGFormat` 100、`ETextureFormat` 50、`ERenderTargetFormat` 12），公共 `EPixelFormat` 不作为新的磁盘表示。
- `EALGFormat` 的 69 个 typed 值显式双向桥接；typeless、plane-only 及特殊 legacy 值不提升为公共 typed 格式，后端 native 兼容映射单独保留。
- 旧资产读取与 importer 输出不改变；不能以旧枚举整数直接 `static_cast` 到 `EPixelFormat`。完整审计及实际创建结果分别见 M5 inventory 和运行证据。
- `Texture.h` 的 `SamplerDesc` 已有 `ASTRUCT/APROPERTY/GENERATED_BODY`；重新定位可能修改生成器输入/路径和类型名：M6 必须跑生成器并复核旧 Asset。
- `.gen.*` 由项目工具生成，严禁把手工编辑生成文件作为最终实现。
- PSO Artifact 已有缓存格式；M11 字段变化必须升级 Key/Version 并对旧 Artifact 执行识别→失效→重建，不可错配静默复用。

M5 只移动格式转换与增加创建边界校验，不迁移 PSO Key schema、不改资源 registry/Fence 所有权，也不提前实施 Sampler/Texture/Buffer/View Desc。
固定 byte/channel helper 随 M5 接入统一 metadata；可写 `Texture::sRGB` authoring flag 及其 artifact `_is_linear` 含义暂不变，M7 再协调 resolved format。

## Resume Protocol

不同里程碑只加载对应行和该阶段源文件，不要因为迁移表而在 M5 提前批量重命名所有业务接口。
