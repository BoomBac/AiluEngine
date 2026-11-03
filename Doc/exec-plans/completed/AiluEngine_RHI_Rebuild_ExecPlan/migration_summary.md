# RHI Rebuild migration summary

2026-11-03，M15 当前源码汇总。此文件描述实际迁移与兼容边界，不单独宣布 M15/整个计划 COMPLETE。验收结论与历史例外见 [progress.md](progress.md)；全库删除审查见 [legacy-audit.md](evidence/M15/legacy-audit.md)。本轮仅执行 M15。

## 旧 → 新职责与 API

| 旧入口 / 类型 | 当前入口 / 类型 | 现实边界 |
| --- | --- | --- |
| `EALGFormat` / DXGI 格式转换 | `RHI::EPixelFormat/FormatInfo/FormatCapabilities`；`RHI::ToPixelFormat/FromPixelFormat`；backend `D3DFormat` | 公共 typed 格式与旧资产整数分离；native-only legacy 格式不成为公共 typed identity |
| `GetPixelByteSize/GetFormatChannel` | `LegacyFormat.cpp` 转 typed metadata | 保留旧 sentinel/native-only 例外；不会把 BC 的 block bytes 冒充 pixel bytes |
| Texture asset / RT preset formats | `Texture.h::ConvertTextureFormatToPixelFormat/ResolveRenderTexturePixelFormat` → `RHI::ToPixelFormat` | 旧枚举和资产表示不变，linear/sRGB/random-access 规则仍显式解析 |
| `Render::SamplerDesc` / sampler index | `RHI::SamplerDesc/SamplerHandle`；`ToRhiSamplerDesc`；`RHIDevice::CreateSampler` / context sampler cache | 完整 filter/compare/reduction/LOD 语义由 RHI 描述；Material reflected authoring DTO 与 Shader index bridge 保留 |
| `Render::TextureDesc` | `RHI::TextureDesc/Extent3D`；`ToRhiTextureDesc/RequireRhiTextureDesc` | 物理 desc 仅绝对尺寸/format/usage/mip/array/sample；旧 wrapper DTO 仍提供作者/attachment/readability 政策 |
| relative-size / clear/load/store 混在 TextureDesc | RG `RelativeExtentDesc`、高层 attachment policy、`RHI::RenderPassAttachmentDesc` | relative 尺寸在 RG 解析；Clear/Load/Store 不进入物理 key；旧 DTO 的有调用字段继续适配 |
| `Render::BufferDesc/EGPUBufferTarget` | `RHI::BufferDesc/EMemoryUsage/EBufferUsage`；`LegacyBuffer.h` | memory 与 usage 分离，新物理创建不隐式分配 view/counter；旧 wrapper 的默认 view 政策仍有效 |
| view overload / subresource integer | `TextureViewDesc/BufferViewDesc/ViewHandle`；wrapper `GetOrCreateTextureView/GetOrCreateBufferView`；`RHIDevice::CreateView` | ViewHandle 携带设备、resource generation/version、view generation；旧 selector 仍有活跃调用，见下文 |
| Shader SetTexture/SetBuffer / bind parameter | `BindingLayoutDesc/BindingSetDesc/BindingValue/BindlessTableHandle`，实际头 `RHI/Types/Binding.h` | Shader reflection/root mapping 及 typed ownership 校验已接入；并未删除业务 setter/全部旧 packet 字段 |
| Render pipeline states / PSO initializer | `RHI/Types/PipelineDesc.h`；`AdaptLegacyGraphicsPipelineDesc/AdaptCanonicalGraphicsPsoState/ConvertGraphicsPipelineDesc` | legacy reflected states 和 owned shader snapshot/bytecode/root signature 继续存在；Graphics PSO device 创建仍接收 immutable `GraphicsPsoRequest` |
| legacy resource usage/state | `ResourceAccessDesc/EAccessType/EPipelineStage/ResourceBarrierDesc` → `D3DCommandAccess.h` | 创建许可、某次执行 access 与 native/tracked state 分层；保留原 tracker、command packet、SDK handoff |
| GraphicsContext create/query | `GraphicsContext::Device()` → `RHIDevice`、`DeviceCaps` | D3DContext 拥有 native device；service 借用它；返回现有 Render wrapper，不是全新值句柄资源体系 |
| GraphicsContext submit/fence/wait | `GraphicsContext::Queue()` → `RHIQueue` | 生产只暴露 Graphics/DIRECT queue；Submit 返回真实 submission fence；`Wait` 拒绝未提交 future value，与旧 WaitForFence 不能机械互换 |
| GraphicsContext window/present | `GraphicsContext::Swapchains()` → `RHISwapchain` | Register/Unregister 为 owner-thread/quiescent frontend 操作；backbuffer 引用在 resize/unregister 前释放；resize 在 frame boundary 应用 |
| Shader compile / capture / timer | `GraphicsContext::Services()` → `Render::GraphicsServices` | Render/tool 服务不进入 Device；旧 FileWatcher/Editor/context facade 调用保留 |
| RenderGraph / Material / Editor / SDK consumers | 物理 desc、typed view/binding、explicit access 与 native interop 的局部接缝 | 保持 DAG、registry、queue/fence 与 SDK 状态交接；未启动新调度算法、第二后端或资产 schema 重写 |

每类声明与源码位置见 [type-inventory.md](contracts/type-inventory.md)，原/新阶段对照见 [migration-map.md](contracts/migration-map.md)。

## M15 本轮实际删除

全库 no-ignore 搜索及实现检查后，仅删除以下五组无调用接口（两重载作为一组）。具体 pre-removal 位置与搜索命令保存在 audit：

1. `IsShadowMapFormat`：无调用分类 helper；保留格式 enum、CPU byte/channel adapter。
2. 两个 `ToRhiPixelFormat` 重载：无调用纯转发；保留底层 Texture/RT preset resolver 与 `RHI::ToPixelFormat`。
3. `DepthTexture`：RenderTexture 基类 stub、D3DRenderTexture 声明及实现一起删除。其 ImGui 资源保留只在调用时触发，无启动/销毁副作用；`ColorTexture` 的记录与 reservation 保留。
4. `TotalGPUMemeryUsage`：GraphicsContext/D3DContext 声明及查询实现删除。adapter 初始化仍使用的 memory-info 字段保留。
5. `D3DTexture2D::GetMainGPUSRVHandle`：无调用 raw handle getter；typed view 和已使用的 preview 接口保留。

涉及七个生产文件；未改 reflected declaration、资产序数或手工编辑生成文件。删除公共 virtual 改变 C++ ABI，必须统一重建 Engine/Editor/Player，不可将新 DLL 当作旧客户端的热兼容替换。post-edit source `rg` 五组零匹配与相关 `git diff --check` 通过；编译/运行结果由主验收记录，不由静态审查替代。

## 保留的资产与业务 adapter

- 旧格式的 162 个名称/序数（100 EALGFormat、50 ETextureFormat、12 ERenderTargetFormat）与 legacy dimension 继续读取；`TextureArtifact.cpp` 仍存取这些整数。禁止用旧整数直接 cast 为新 EPixelFormat。
- SamplerDesc/TextureSamplingSettings、Texture/Pipeline 的反射枚举/states 仍被 generated registration、Material、importer/authoring 和资产读取使用。新 RHI 类型不等同于旧 serialized DTO。
- `Render::TextureDesc/BufferDesc` 不是第二套 native contract。旧 factory、RG/FrameResource pool 等仍调用它们，经 LegacyTexture/LegacyBuffer 归一到 canonical physical desc。它们的默认 view、counter、readability、attachment 政策不能靠改名省略。
- `Render::ETextureUsage` 表达 Material texture semantic，`RHI::ETextureUsage` 表达创建许可；保留两者且显式 namespace。
- Render PSO authoring state、canonical recipe DTO、immutable shader/request owner 保留。当前 `kPsoKeySchemaVersion`、`kPsoRecipeSchemaVersion`、`kPsoRecipeStateSchemaVersion` 均为 2；旧版本需识别/失效/重建，不静默复用。
- GraphicsContext facade 仍承担 App frame/resource/worker orchestration；FileWatcher compile、Editor capture/window、GPU timer、RT capability、Material sampler 仍有调用。此次只删已证明无调用的 memory query。
- native SDK interop 继续需要 device/list/resource 与状态/fence 交接；是否允许某个 include 属于单独静态 boundary 检查，不能因保留 native 调用就宣称边界全洁净。

## 仍在使用的精确 view selector

旧 `Texture::CalculateViewIndex` 仍采用 `10000 * view_type + mip/layer`，主 SRV 为 9999；越界范围显式抛错，使用者须改 structured ViewHandle。当前保留以下生产调用链：

| Producer / consumer | 用途 |
| --- | --- |
| `Render/Renderer.cpp` 的 `CalculateViewIndex` | camera cubemap RTV |
| `Render/Features/CommonPasses.cpp` 的 shadow/cubemap/environment paths | shadow array/cube DSV、radiance/prefilter RTV |
| `Render/Shader.cpp`、`Render/RayTracing/RayTracingShader.cpp` | 旧 binding packet view selector |
| `Render/CoreType.h` 的 bind view-index 默认值 | 主 SRV 9999 compatibility |
| `RHI/DX12/D3DContext.cpp` attachment decode → `TargetCPUHandle(cmd,u16)` | 执行旧 color/depth attachment packet |
| `RHI/DX12/D3DTexture.cpp` legacy view wrappers | selector 到 typed cache/native descriptor 的桥接 |

因此旧 Get/Create/ReleaseView、CalculateViewIndex、selector constants、u16 TargetCPUHandle 与 packet 字段未整体删除。`ColorTexture` 另有 `Test/RhiDescriptorImguiValidation.h` 生命周期测试调用。迁移这些链路须同时更新 producers/consumers，保留 shadow/cube/mipmap、binding 和 ImGui reservations 的正确性。

## 验收与交接边界

此次文档消除草案文件名/待实施表与当前源码不一致，不抹去历史证据。M11/M12 的用户放行仍是放行，M14 Cloud 完整质量 FAIL、旧阶段原始 FAIL、SDK OFF/环境限制和 D036 性能延期仍按 progress/evidence 原样保留；没有把它们改写为实测 PASS。

当前代码有唯一公共物理类型 owner，也有明确保留的资产/业务/native adapters。最终是否满足 FINAL-01..10，须由 M15 的实际 build、gate、legacy asset、stress、静态脚本和恢复证据判定；此文件不声称所有旧 API 或 magic selectors 已清除，也不将历史性能延期写成性能测量通过。
