# Contract G — 原计划、旧 API、当前 API 迁移对照（M0–M15）

> M15 contract review / 2026-11-03 (D107): 当前源码归属与兼容边界见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；旧阶段的验收数字/失败保留，本次动态验收尚以progress和ValidationReport为准。

更新：2026-11-03，M15 源码审查。此表记录实际接缝，不代表 M15 已验收；运行结果以 `../progress.md` 为准。拆除清单及剩余边界见 `../migration_summary.md` 和 `../evidence/M15/legacy-audit.md`。

## 原计划合并规则

| 2026-10-19 旧 Milestone | 新执行阶段 | 处理策略 |
| --- | --- | --- |
| M0 tests | 新 M0 | 保留原测试，增加 P0 hash/pool gate |
| M1 descriptors | 新 M1 | 保留 descriptor 生命周期验证 |
| M2 state correctness | 新 M2 | 保留状态正确性；公共状态契约迁至 M12 |
| M3 retire/submit | 新 M3 | 保留退役/提交验证 |
| M4 packet | 新 M4 | 保留 command packet 验证 |
| M5 boundaries | 新 M13 | 历史原文 `../archive/m5-rhi-boundaries.md`；BND 证据见 M13 |
| M6 RG integration | 新 M14/M15 | 历史原文 `../archive/m6-rendergraph-integration.md`；RG 运行证据见 M14，最终汇总属 M15 |

## 旧 → 当前 API 与兼容状态

路径相对 `Engine/Inc`，实现位于对应 `Engine/Src`。

| 旧接口 / 职责 | 当前类型 / 组件 | 实施阶段 | 当前保留 / 删除状态 |
| --- | --- | --- | --- |
| `Ailu::EALGFormat`、`ConvertToDXGIFormat` | `RHI/Types/Format.h::EPixelFormat`；`Render/LegacyFormat.h` 的 `RHI::ToPixelFormat/FromPixelFormat`；native 映射在 `RHI/DX12/D3DFormat` | M5 | 保留资产整数 ABI 和 native-only 格式桥接；不将旧 enum 整数 cast 到新 enum |
| `GetPixelByteSize/GetFormatChannel` | `LegacyFormat.cpp` 查询统一 typed metadata | M5 | 保留 BC/unsupported sentinel 和 native-only RGB10A2 例外；M15 删除无调用 `IsShadowMapFormat` |
| `ETextureFormat/ERenderTargetFormat` | `Texture.h::ConvertTextureFormatToPixelFormat/ResolveRenderTexturePixelFormat` → `RHI::ToPixelFormat` | M5/M7 | 保留资产/预设解析；M15 删除两个无调用的 `ToRhiPixelFormat` 纯转发重载 |
| `Render::SamplerDesc`、sampler index | `RHI/Types/Sampler.h::SamplerDesc/SamplerHandle`；`LegacySampler.h::ToRhiSamplerDesc`；`RHIDevice::CreateSampler` 与 context sampler API | M6/M10/M13 | reflected authoring DTO、Shader index bridge 仍有调用；单一后端 sampler cache |
| `Render::TextureDesc` | `RHI/Types/Texture.h::TextureDesc`；`LegacyTexture.h::ToRhiTextureDesc/RequireRhiTextureDesc`；RG `RelativeExtentDesc` 与 attachment policy | M7/M14 | 物理 key 使用 canonical RHI desc；业务 DTO、pool adapter 和旧构造工厂仍有调用 |
| `Render::BufferDesc/EGPUBufferTarget` | `RHI/Types/Buffer.h::BufferDesc/EMemoryUsage`、`CoreTypes.h::EBufferUsage`；`LegacyBuffer.h` | M8 | 保留旧 wrapper 的 flags/default views/counter 解释；新物理创建无隐式 SRV/UAV/counter |
| Texture/Buffer `GetView`、默认 view | `TextureView.h/BufferView.h`、`ResourceView.h::ViewHandle`；wrapper `GetOrCreateTextureView/GetOrCreateBufferView`；`RHIDevice::CreateView` | M9/M13 | typed view cache/owner-generation 已实施；旧 selector/Get/Create/ReleaseView 仍被使用；M15 删除 `DepthTexture/GetMainGPUSRVHandle` |
| Shader `SetTexture/SetBuffer`、旧 bind 参数 | `RHI/Types/Binding.h::BindingLayoutDesc/BindingSetDesc/BindingValue/BindlessTableHandle` | M10 | Shader 反射、native root mapping 和 typed view 验证接入；业务 setter/索引/packet 继续适配 |
| `PipelineState.h` states、PSO initializer | `RHI/Types/PipelineDesc.h`；backend `AdaptLegacyGraphicsPipelineDesc/AdaptCanonicalGraphicsPsoState/ConvertGraphicsPipelineDesc` | M11 | 保留 reflected Shader authoring states、immutable shader/request owner 和 recipe DTO |
| `EResourceUsage/EResourceState` | `RHI/Types/CommandTypes.h::ResourceAccessDesc/ResourceBarrierDesc/EAccessType/EPipelineStage`；backend `D3DCommandAccess.h` | M12/M14 | 公共 access 不取 native 值；既有 tracker/packet/SDK state bridge 保留，Create Usage/Access/Native State 不合并 |
| `GraphicsContext` device/create/query 职责 | `RHI/Device.h::RHIDevice`、`Types/DeviceCaps.h::DeviceCaps` | M13 | context 独占 native lifetime；device 为 borrowed concrete service，创建返回既有 Render wrapper，graphics pipeline 仍需要 `GraphicsPsoRequest` |
| queue submit/wait/fence | `RHI/Queue.h::RHIQueue` | M13 | 生产仅 Graphics/DIRECT queue；保留既有 submit/state/fence/descriptor owners；新 `Wait` 拒绝未提交 future value |
| register/resize/present/backbuffer | `RHI/Swapchain.h::RHISwapchain` | M13 | 多窗口引用及安全 resize 契约已分离；context facade 仍被 App/Editor 和服务实现使用 |
| Shader compile、capture、timer | `Render/GraphicsServices.h::GraphicsServices` | M13 | Render/tool 职责不进入 Device；旧 facade 仍有 FileWatcher/Editor/测试调用；M15 删除无调用 `TotalGPUMemeryUsage` |
| RG/Material/Asset/Editor/SDK | RG access/relative-size/attachment 与物理 desc 接缝；Material sampler/view adapter；受控 native interop | M14 | 保持 DAG、registry、submission 与 SDK native handoff；没有重写调度、资产 schema 或第二后端 |

## Generated / Serialized 兼容

- 100 个 `EALGFormat`、50 个 `ETextureFormat`、12 个 `ERenderTargetFormat` 的名称/序数不变。公共 `EPixelFormat` 不是新的磁盘表示；69 个 typed legacy 值显式双向映射，其余 native-only 值由后端兼容入口处理。原 M5 inventory 和运行证据保留。
- `Render::SamplerDesc`、`TextureSamplingSettings` 及旧 Texture/Pipeline 枚举仍由反射生成器注册。属性名、类型名及旧读取路径不能因公共 RHI 类型就绪而删除。本次死代码删除未改 reflected declaration 或手工修改 `.gen.*`。
- `TextureArtifact.cpp` 仍读写 `EALGFormat` / legacy dimension 整数；`Texture::sRGB` authoring state 仍参与资产设置，物理 desc 的 resolved format 与其职责不同。
- PSO Key/Artifact 的现有版本和 native recipe DTO 受当前源码及 M10/M11 证据约束；旧版本须识别、失效和重建，不能以名称相似而复用。

## 使用与恢复

M5 初始实现仅完成格式接缝；M6–M14 的源码工作现已实施，不能再将此表当作后续尚未实施列表。各阶段验收范围、用户放行、历史 FAIL 和 D036 性能延期继续以 progress 及原 evidence 为准。当前仅执行 M15，不因表内仍有 adapter 就扩大成新的业务重构。
