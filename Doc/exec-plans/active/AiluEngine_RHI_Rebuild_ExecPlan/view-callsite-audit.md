# M9 View ownership and callsite audit

2026-11-01，起点 `bad91cb5`。实现与最终验证状态以 `progress.md` 为准；本文件记录本阶段确认的现有调用关系。

## Resource identity and lifetime

- `GpuResourceRegistry::Add` 分配 index/generation，`AdoptGpuResource` 的 shared owner 仅提交 Release，不直接删除 wrapper。
- Registry 在无 Resolve reader 的同步边界发布/退役；不能因新增 View cache 改为后台线程直接修改 registry。
- `D3DResource::_state_id` 区分 native allocation，`Set/ResetStateId` 在同一 wrapper 重建时产生新身份。View 必须同时检查 registry generation 和 native version。
- View handle 是 resource-owned cache 的借用身份，不引入另一套资源 registry。资源重建后旧 handle 确定失效，不能根据裸地址判断。
- Shader-visible staging descriptor 经 M1 `DescriptorRecording` 复制到 MainHeap，record/cancel/submit/Fence 仍由既有 allocator 管理。
- ImGui `D3DDescriptorMgr::GetImguiHandle` 显式附着 ImGui recording，保存 native resource；不能改为 ownerless GPU handle。
- RTV/DSV CPU descriptor 在 native command recording 时消费，resource 本身仍须由命令保留到 GPU 完成；不要把 CPU descriptor 地址误当资源 owner。
- Buffer CpuUpload 的 immutable native version 由 `D3DCommandBuffer::ResolveBufferResource` 选择。View 不能只按共享 wrapper 缓存并覆盖先前命令使用的 native resource。
- UAV counter 是独立 resource，必须以显式 counter identity/range 区分 key，并与主 native resource 一起保留到录制取消或 GPU Fence 完成。

## Texture legacy adapters retained for M15

| Caller | Current role | M9 constraint |
| --- | --- | --- |
| `Texture::CalculateViewIndex` | 旧 u16 binding selector | 只作为兼容 selector，不作为新 View 的稳定身份 |
| `Shader::CaptureDispatchState` | Compute 默认全 mip/array 与显式 subresource 快照 | 不丢失默认全范围语义，最终后端经结构化 View cache |
| `RayTracingShader` dispatch capture | DXR 材质/资源快照 | 保持 shader ABI 与旧 selector，native descriptor 使用同一 cache |
| `D3DShader` | 旧 texture binding 构造 | 默认与显式 mip/slice 不混用 |
| `Renderer` cube target | Cube face RTV selector | 完整 face/layer 范围校验 |
| `Features/CommonPasses` | Shadow DSV、环境 cube face/mip RTV | 保留 depth 与 cube 流程，不能机械替换为 2D 默认 View |
| `Texture::GetView` / ImGui | Editor 纹理预览 | 返回值仅为旧 ImGui bridge，保留显式 recording owner |
| `D3DTexture` Upload/CreateView/Bind | 实际 native descriptor 创建与绑定 | 各派生类型统一转换/校验/cache，旧入口构造 ViewDesc |

## Buffer boundary

`Render::BufferDesc` 仍保存旧默认 SRV/UAV 的 interpretation，`RHI::BufferDesc` 只保存物理 size/usage/memory。
Raw/Structured/Typed 与 CBV 的 offset/size/stride/format 属于 View；Append/Consume counter 不增加主 buffer 的 size。
Vertex/Index 的现有专用绑定和 AS build owner 不在本阶段重构范围，M10 才处理 binding layout/全局 bindless 接口迁移。

## Verification boundary

本轮只做 M9。关键正确性验证覆盖 VIEW-01..12、生产 descriptor/Fence/Resize/Compute 回归和实际 Editor 黄金图。
不重跑完整性能矩阵，不改变 D036 历史 FAIL、冻结阈值与环境限制。SDK 专用集成不能从普通 Editor 通过推断为已独立验收。
