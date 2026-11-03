# M9 — TextureView / BufferView / Subresource Identity

> 状态：PASSED（D074/D036）| 前置门禁：M8 PASSED（bad91cb5）| 实现：33ae30b9 | 2026-11-01，真实验证见 progress.md

## Purpose

建立资源与访问视图分离的统一模型，去除 Texture View 魔法编号和重复重载，明确 View Format、维度、Subresource Range、缓存与 Fence 生命周期。

## Scope

- `TextureViewDesc`、`BufferViewDesc`、`TextureSubresourceRange`、`Aspect`、`ViewHandle` 的创建、校验、缓存。
- 后端转换 SRV/UAV/RTV/DSV/CBV；Depth/Stencil、Cube、3D Slice。
- Resource Generation 变化时 ViewCache 失效；Descriptor Deallocation Fence 安全。
- 老 `GetView(type,mip,array)` 适配。

## Non-goals

不重写完整 Bindless 表（M10）；不重做 ResourceRegistry Handle 系统（沿用）；不在 ViewDesc 中加入 Pass Load/Store。

## Architecture Constraints

- 只允许资源创建 Usage 包含目标 View 所需能力；ViewAspect 不能假定 color/depth/stencil 同一种 native format。
- 3D W-slice 在 DX12 RTV/UAV 可选择子范围，但不是独立 Subresource。
- BufferView offset/size/stride/typed format 需要正确对齐及范围。
- Cache key 必须包含 Resource Generation + normalized ViewDesc；Hash collision 还需完整比较。
- View 保存 Resource/Descriptor 的所有权与稳定 identity，不暴露 `TextureHandle=size_t` 为长期 public API。

## Baseline

旧 `Texture` View 重载依赖 Mip/Slice/Face 且后端 `D3DTexture` 内存有 CPU/GPU Descriptor handle。资源格式与视图格式兼容规则需要 M5 的 Format 契约。见 `contracts/resource-view-contract.md`。

## Target Outcome

View 决定访问方式/格式/范围，不依赖魔法编号；资源重建后旧视图确定失效；描述符不提前释放；Texture/Buffer 皆可多种合法 View；旧材质与 Bindless 通过桥接继续工作。

## Relevant Files

`Render/Texture.h`、`Render/Buffer.h`、`Render/GpuResource.h`、`RHI/DX12/{D3DTexture.h,D3DBuffer.h,DescriptorManager.h}`及 `.cpp`，`contracts/{format-contract.md,resource-view-contract.md}`。

本轮调用关系和 ownership 审计见 `view-callsite-audit.md`；新增公共 `RHI/Types/{ResourceView,TextureView,BufferView}.h`，DX12 转换/cache 继续位于 backend。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M9**；M8 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T9.1 定义 View 类型及可变 format 规则
1. 确认 texture SRV/UAV/RTV/DSV 维度；每一种 ViewDim 列合法 ResourceDimension/Array/Mip/MSAA 条件表。
2. 明确 DefaultView（完整 mip/array）与特定 mip/slice 的区别；不允许 `9999` 或 `-1` 表示默认范围。
3. Buffer SRV/UAV/CBV、Raw/Structured/Typed、CounterBinding 分开；先按真实用例冻结字段集。

### T9.2 View 创建与 Cache
1. `NormalizeViewDesc`/`ValidateViewDesc(desc,resource_desc,caps)`；把 FormatInfo 的 Aspects/兼容族串起来。
2. `GetOrCreateTextureView`、`GetOrCreateBufferView`；缓存 key `(device,resource index+generation,normalized desc)`。
3. DescriptorManager 以 M1 Fence 模型 Retire；Reference/Lease 从 View 到 Resource 的拥有权要明确；并发同视图创建需线程安全或专用创建线程。

### T9.3 兼容桥接与 Render 迁移
1. 将旧 `GetView(type,mip,array)` 只做 ViewDesc 构造并调用新入口；保留反射/Material 等调用方，不批量替换。
2. Draw RTV/DSV/SRV/UAV、Mip Gen、Depth read、Cube 贴图和 Compute UAV 各通过新 View。
3. 旧的 `CalculateViewIndex` 与 magic index 路径只在验证通过后逐步废弃。

### T9.4 生命周期压力
1. Texture/Buffer destroy、resize、recreate、Import swapchain backbuffer 与 Descriptor recycling。
2. 同资源多个 View、跨帧使用同一缓存项、多线程请求测试；强制 Hash Collisions。
3. 为删除旧 index 记录所有调用点，交给 M15。

## Tests / Validation

| ID | 验证 | 预期 |
|---|---|---|
| VIEW-01 | 全 Mip 与单 Mip/连续 Mip | View 读取范围正确 |
| VIEW-02 | 2D array + cube/cube array | face/layer 正确，不越界 |
| VIEW-03 | Depth/Stencil 不同 aspect | 后端视图格式正确 |
| VIEW-04 | Texture3D 及 W-slice RTV/UAV | 正确解析，不当作 array layer |
| VIEW-05 | MSAA Texture View 维度 | 合法组合支持，非法拒绝 |
| VIEW-06 | SRGB/Typeless family reinterpret | 只允许资源创建时声明的兼容格式 |
| VIEW-07 | Buffer Raw/Structured/Typed | stride/offset/format 校验有效 |
| VIEW-08 | Buffer CBV 与 UAV counter | 对齐/Counter lifetime 正确 |
| VIEW-09 | 缓存重复请求 | 相同 key 命中，不新增 descriptor |
| VIEW-10 | hash collision / 描述不同 | Equal 选择正确 view |
| VIEW-11 | Resource Recreate/Generation | 旧 View 不会指向新资源 |
| VIEW-12 | Fence 压力与多线程 | descriptor 不提前回收、无泄漏 |

## Acceptance Criteria

- [x] 12 个 VIEW 用例通过：CPU254、最终native Debug/GBV各69/19GPU、完整View integration266/4GPU/3真实Fence；counter32轮有界与8线程重复请求验证。
- [x] View API 结构化并缓存，旧CreateView/GetView/selector只保留兼容alias，binding与attachment状态按cached ViewDesc精确范围处理；旧ABI越界明确拒绝。
- [x] RenderGraph/Material/Compute/ImGui关键回归通过；11项生产GBV的F992 DLL与最终54577 DLL增量分版本记录。最终mipgen81检查、单次实际Editor/严格M0黄金图与恢复通过，不把旧失败或性能延期重标为PASS。

## Progress

执行者在 `progress.md` 记录 T9.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

M9 不要求单独创建每一个“逻辑 View 对象”都走 C++ 虚类，统一 handle+缓存可更简洁。

## Surprises & Discoveries

需要确认 SDK/ImGui 使用 native descriptor 的场景，不应无条件删除 escape hatch。

## Known Follow-ups

M10 统一 Layout/Set/Bindless，M15 才删除旧 View index。

旧mipgen的floor dispatch存在10个未派发尾mip，本阶段仅修未活跃槽的非法View绑定；未声称尾链生成算法通过。
性能完整矩阵未跑，D036原门限/FAIL/环境限制保留；SDK专用集成和Player独立运行未额外验收。初始化抛异常后的资产清理崩溃另记progress。

## Outcomes

M9按关键正确性验收关闭，实现与回退边界`33ae30b9`；最终Engine54577AEB。证据根为
`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M9/2026-11-01/`，以validation-summary.json与delivery-manifest.json为准。
其中11项矩阵F992D48E与最终mipgen修复增量分开记录；旧DLL RED、最终native/完整View/Fence/mipgen GBV、实际Editor/M0黄金与9文件恢复通过。
本轮停止，没有实施M10，整个计划继续保留active。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T9.x。所有 Acceptance Criteria 满足后将 M9 标记 PASSED，才允许进入 M10。

本轮上述门禁已通过，M9无未完成T9.x；无新增代码/失败不重跑。下一次明确实施指令才读取M10，优先遵循progress.md最新Next Step。
