# M12 — Command / Resource Access / Barriers / Queue Semantics

> 状态：PASSED（USER_RELEASED，D090） | 前置门禁：M11 PASSED（USER_RELEASED，D084） | 原失败/未验证项保留 | 实测见 progress.md

## Purpose

将 DX12 形式的公共 ResourceState 值替换为后端无关的使用/访问/阶段描述，使现有正确性已验收的 State Tracker 能通过显式后端映射继续工作。

## Scope

- 定义 `EQueueType`、`EAccessType`、`EPipelineStage`、`ResourceAccessDesc`、`SubresourceRange`、`ResourceBarrierDesc`、`RenderPassAttachmentDesc`。
- 保留 M2/M3 已验证的 resource tracker 和 M4 Command Packet。
- DX12 Native legacy state/barrier 转换及 submit/fence、copy/resolve/indirect/draw/dispatch 集成。
- 跨 Queue 和 Backbuffer Present/Import 的所有权协议。

## Non-goals

本阶段不切换 D3D12 Enhanced Barrier，也不重新实现 RenderGraph DAG 或 Command Packet 体系；Queue Device 对象归属到 M13。

## Architecture Constraints

- 不允许公共 `EResourceState` 直接 `static_cast` 到 D3D12 state。
- 避免一次更改 Tracker 算法与状态表示；先加映射 adapter + oracle 双轨比较。
- Usage 仅承诺资源能否如此使用；Access 确定每次使用是否读/写，含 Subresource。
- UAV ordering、Resolve、Copy、Indirect、ASBuild 必须独立于“只看状态相同不需要 barrier”的旧假设。
- Fence 以 GPU 实际完成值判断，跨 Queue 显式 Wait，CPU FrameCount 不作为同步判据。

## Baseline

`Render/CoreType.h::EResourceState` 与 DX12 flags 同值；`RHI/DX12/D3DResource.h::FromALResState` 直接 `static_cast`；已有 D3DResourceStateTracker / D3DQueueResourceStateTracker。详见 `contracts/pipeline-binding-contract.md`。

## Target Outcome

公共 access/stage 不表达 native numeric state；DX12 mapping 可记录精确 Barrier 期望；M2/M3 正确性不回退；主/副 command、跨帧、跨 queue、Present 状态都可验证。

## Relevant Files

`Render/{CoreType.h,CommandBuffer.h,GfxCommand.h,RenderGraph/RenderGraph.h}`、`RHI/DX12/{D3DResource.h,D3DResourceStateTracker.h,D3DQueueResourceStateTracker.h,D3DCommandBuffer.h,D3DContext.h}`及 `.cpp`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M12**；M11 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T12.1 访问语义审计
1. 清点全部 `EResourceUsage/EResourceState` 使用，建立旧状态→Access+Stage+Queue 映射表，区分 Present/Common 的重值/歧义。
2. 对 M2 的 Barrier Oracle 加双轨比较工具：旧 Native expected vs 新 Access-to-DX12 computed。
3. 冻结 `ResourceAccessDesc` 不变量：读写 exclusivity、可合并只读状态、子资源范围、操作前后状态。

### T12.2 定义公共 Command/Access Types
1. 建 `CommandTypes.h` 与 `ResourceAccessDesc`；维护 `TextureSubresourceRange`、`BufferRange`，且支持显式 UAV ordering。
2. 附件 `LoadOp/StoreOp/ClearValue` 归入 `RenderPassAttachmentDesc`，ClearValue 不再是 Texture 资源本体行为。
3. `ValidateAccess(desc,resource_desc,view_desc)`：usage 不支持、写读冲突、subresource out-of-range 必须失败。

### T12.3 DX12 转换与提交
1. 将访问请求显式映射到 DX12 ResourceState、UAVBarrier、AliasBarrier（仅现有需要）；Tracker 的初始化和 retirement 沿用 M2/M3。
2. 逐条迁移 Copy、Resolve、Draw、Dispatch、Indirect、RayTrace/ASBuild 的实际 Command；测试多 Command List 合并。
3. Multi Queue wait/signal 协议冻结；Import/Swapchain present 进入/退出状态明确。

### T12.4 反向 Z 与 RG 检查
1. 保留所有现有 RenderGraph 中为 Depth、Compute UAV、RTV、AS 资源声明的 usage；建立阶段映射表供 M14 使用。
2. GPU Debug Layer 全开，比较 barrier dump 和结果图；定位任何多余/缺失 barrier 的 CPU cost。
3. 原 M2 ST01..ST10 和 M3 LIFE-* 复跑。

## Tests / Validation

| ID | 用例 | 预期 |
|---|---|---|
| SYNC-01 | CopyDst→ShaderRead | 正确 Native transition |
| SYNC-02 | UAV write→UAV read/write 同 State | 有必要的 ordering barrier |
| SYNC-03 | DSV write→SRV read（不同 aspect） | 物理子资源状态正确 |
| SYNC-04 | 多 mip/array 交错访问 | 只转换必要范围 |
| SYNC-05 | Multiple CommandLists 合并 | Queue 状态 Merge 正确 |
| SYNC-06 | Copy→Compute→Graphics 跨 Queue | Wait/Signal/Fence 正确 |
| SYNC-07 | Present/Backbuffer Import/Export | 初末态明确、无 Validation 错 |
| SYNC-08 | Indirect/ASBuild/RayTrace 访问 | GPU 读取/写入同步正确 |
| SYNC-09 | Attachment Load/Clear/Store/Discard | 语义等同旧 RenderPass |
| SYNC-10 | 错误 usage/access/queue range | 失败先于 Native 提交 |
| SYNC-11 | Resource retire 期间 in-flight | 不提前释放，不死锁 |
| SYNC-12 | M2/M3 全量原测试复跑 | 全部 Gate 保持通过 |

## Acceptance Criteria

- [x] 阶段关闭：用户明确放行（D090）；以下测试条目保持实测状态，未勾选不代表已通过。
- [ ] SYNC-01..12 全通过且原 ST/LIFE 不回退。
- [x] Public Header 不暴露 native State 数值；DX12 Backend 显式转换。
- [ ] DX12 Debug Layer/GPU Validation 无新增错误，Barrier 数/CPU 时间可度量。

## Progress

执行者在 `progress.md` 记录 T12.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

2026-11-02 D090：用户在确认剩余阻塞为光追验证后明确指示“放行”，据此关闭M12为PASSED（USER_RELEASED）。ST-AS与真实ASBuild/DispatchRays保留为后续验证，不改写D089原始BLOCKED/FAIL证据；不自动启动M13。

DX12 COMMON/PRESENT 同为 0，但在 Public API 不应视为两个相同的用户状态；具体呈现通过 swapchain ownership/access 描述。

## Surprises & Discoveries

不为了跨 API 抽象一次性模拟 Vulkan 的 image layout/queue ownership 所有细节；接口必须足以正确适配。

## Known Follow-ups

ST-AS、真实ASBuild/DispatchRays同步（含selected Upload顶点地址、AS更新）在支持DXR的设备上补验；当前硬件RaytracingTier=0，未宣称实测通过。M13提升Device/Queue/Swapchain边界；M14 RenderGraph migration。

## Outcomes

2026-11-02：已实现公共Access/Stage/Queue/Barrier/Attachment及显式DX12 adapter，保留Tracker/Packet/Registry ownership。
完整Debug、CPU165/映射57520、native Debug/GBV各13、Access各19、可运行ST21、100k LIFE两轮及必要生产GBV通过；严格ST仍因ST-AS失败。
实际设备RaytracingTier=0，真实ASBuild/DispatchRays同步未验证；用户按D090明确放行，M12关闭为PASSED（USER_RELEASED），本轮不进入M13。最终版本、早期失败、LIFE与最后增量的版本边界、恢复步骤见 `progress.md` D089/D090。

## Resume Protocol

M12已按D090用户放行关闭，未验证光追项保留，原测试结果不变。收到新的实施指令后按`README.md → progress.md → 当前阶段文件`恢复；本次不启动M13。
