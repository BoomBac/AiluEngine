# M2 — Runtime PSO Cache, Single-flight & Lifetime

> 前置条件：`progress.md` 中 **M1=PASSED** 且 KEY-01..KEY-09 有真实证据；否则不得开始。

## Purpose

保持现有 `GraphicsPipelineStateMgr` 对外职责，新增明确状态机、并发同 Key 请求合并、可选择同步等待的接口，以及跨 Shader Hot Reload/命令录制/GPU 提交的 PSO 安全所有权。避免把同步驱动创建隐藏在无意的 Draw hot path 里。

## Scope / Non-goals

- 仅 Graphics Runtime Manager 路径：`FindReadyPSO`、`CreatePSO`、`ProcessCompiledShader`、`UpdateAllPSOObject`、`CommandRecordingContext::FindMatchPSO` 与 Preview 行为；接入现有 JobSystem 和 Fence KeepAlive。
- 不实施 Driver Library（M3），不实施 Recipe（M4），不重写 Compute Shader Runtime Manager / RenderGraph / Task Scheduler。
- 尽量保持现有同步创建语义作为 **关键 draw fallback**，异步仅在调用方明确选择可延迟时使用；避免本阶段让画面变差。

## Architecture Constraints / Baseline

- M1 已实现不可变 `PsoKey` / snapshot；不得重新通过 `ExtractPSOHash` 复原缺失状态。
- 旧 `FindReadyPSO()` 返回 `GraphicsPipelineStateObject*`，而 Manager 的 `_pso_library` / `_update_pso` 可替换 Ref，存在潜在竞态与寿命风险，需本阶段消除。
- `CreateResourceSync()` 的 native 工作时间可能不可预测，必须将 driver 调用移出 Manager 全局锁；`UploadImpl` 所用 Shader/RootSignature/input element 数据要在任务生命周期内有效。
- 当前 `AssetPreviewGenerator` 因 PSO miss 重做预览；绝不能默默删除这一补救机制。

## Target Outcome

- 所有请求经统一 `PsoKey → Entry` 路径；单 Key 只有一个创建 Producer 和一个 Ready PSO；失败有明确信息和可控重试。
- Shader 热重载/卸载在任务进行时，不会 publish 旧代 PSO 或访问悬挂 Shader / bindings。
- 录制中/提交后的 native PSO 存活期可由强引用 + GPU Fence 证明；无 UAF 或破坏中的 CommandList。
- 一次性任务要么 EnsureReady、要么等待完成后显式重试；允许跳过的重复 Draw 在下一帧恢复。

## Relevant Files

`Engine/Inc/Render/GraphicsPipelineStateObject.h`, `Engine/Src/Render/GraphicsPipelineStateObject.cpp`, `Engine/Inc/Render/Shader.h`, `Engine/Src/Render/Shader.cpp`, `Engine/Inc/Render/CommandBuffer.h`, `Engine/Src/Render/CommandBuffer.cpp`, `Engine/Inc/Render/GpuResource.h`, `Engine/Src/Render/GpuResource.cpp`, `Engine/Inc/Render/RenderingStates.h`, `Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp`, `Engine/Inc/RHI/DX12/D3DCommandBuffer.h`, `Engine/Src/RHI/DX12/D3DCommandBuffer.cpp`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Editor/Src/Render/AssetPreviewGenerator.cpp`, `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`；现有 JobSystem/KeepAlive 代码由 T2.1 精确定位。

## Milestones / Current Milestone / Progress

本文件属于 M2；初始任务 `T2.1`，以后执行状态以 `progress.md` 为准。M3/M4 未解锁。

## Implementation Blueprint

### T2.1 — 先定义状态机、绘制契约和线程/资源所有权

1. 在 M1 HEAD 上重新运行 KEY 关键 smoke；审核 Shader Variant Ready/Compiling/Failed 事件如何触发 Manager；找当前 `GpuResource` 和 `D3DCommandBuffer` 在录制、提交、Fence 完成时持有 native 对象的路径。画出所有权图，记录 `TestArtifacts/pso-cache/m2/ownership.md`。
2. 定义 `EPsoStatus = Missing / Pending / Ready / Failed / Stale`。Map 中 Entry 允许 Pending/Ready/Failed；Missing 为查找结果；Stale 意味该 revision 已不接受新请求，但旧对象仍可能活着，**不是立即销毁**。
3. 给出状态转移表：`Missing→Pending→Ready|Failed`；旧 generation 在 `Pending` 完成时若发现 Shader Revision 已变化则丢弃旧 publish（安全销毁任务结果），让新 Key 独立请求；`Failed→Pending` 需显式重试/新 revision，不要每帧自动死循环。
4. 固定 API 职责：`GetOrRequest(desc, policy)` 返回稳定 `PsoHandle`（含 generation）；`TryAcquireReady(handle)` 返回共享寿命的 `Ref<>` 或安全的 recording lease；`EnsureReady(handle)` 显式同步，仅用于合法调用环境；`ProcessCompletedRequests()` 在安全发布点交换 entry。完整设计需和当前 engine 的 `Ref/AdoptGpuResource` 兼容。
5. 决定 `MustComplete / MayDefer / Prewarm` 使用边界：一次性 Draw、Render-to-Texture 预览、关键初始化使用同步或等待/重试；连续更新 Pass 可延迟但必须记 `DrawSkippedDueToPso` 并触发后续重绘。
6. 检查 RHI ExecPlan 的相关变更，确定此阶段 GPU 对象何时放入现有 KeepAlive/Fence。禁止添加“无 Fence 的固定 N 帧释放”。

**输出**：一页状态表、API 返回对象、可等待调用边界与锁顺序约定；给每个入口标 caller thread / may block / ownership。

### T2.2 — Single-flight Registry（最小实现）

1. 用 `HashMap<PsoKey, Entry>`，Entry 包含 `PsoKey`, canonical desc 或验证摘要、`EPsoStatus`, strong Ref 结果、generation、failure code、待完成 job/future（按现有 JobSystem 选择最小机制），必要的统计时间戳。
2. `GetOrRequest` 加锁仅做 `find` / `emplace Pending` 和创建单一 job 意图；创建 Job 前必须明确能提交；若队列/JobSystem 关闭则将 entry 设置 Failed 并唤醒等待者。Producer 执行 native `CreateResourceSync()` 或等效创建**在 Map 锁外**。
3. 多线程命中 Pending 时返回同一 Entry/Handle，不重复排队；单线程创建失败所有等待者收到失败，且可诊断 HRESULT、Shader/Pass/Variant/Key。
4. 锁顺序不允许 `map lock → Shader lock/Job wait → device native create`。等待不得阻塞同一个完成发布线程或工作线程本身（避免自死锁）；`EnsureReady()` 对非法线程需断言/返回错误或走明确的可前进机制。
5. 线程池关闭/设备丢失时 Pending 必须清理/唤醒，不能一直等待；单次失败日志用 rate limit 或原有模块日志策略避免每帧重复刷屏。

**伪代码（接口示意，需按实际 Ref 类型适配）**：

```cpp
PsoHandle GraphicsPipelineStateMgr::GetOrRequest(const GraphicsPsoDesc &desc)
{
    const PsoKey key = BuildPsoKey(desc);
    auto entry = FindOrInsertPending(key, desc);  // 持锁、单生产者；返回所有者对象
    if (entry._was_inserted)
        ScheduleCreate(entry._handle, entry._immutable_snapshot); // 锁外；只一次
    return entry._handle;
}
```

**注意**：`FindOrInsertPending()` 必须保留稳定 Entry 身份；不能返回会因 `HashMap` rehash 失效的裸引用。`ScheduleCreate` 失败要反向提交 Failed。

### T2.3 — Runtime Native PSO 与 Shader snapshot 的寿命

1. 为创建任务捕获完整 immutable build input：Shader Variant stage blob、Root Signature 强引用、input semantic name/vertex layout 拥有者与 native desc builder 使用的数据；不能把 `D3D12_*_DESC` 的指针指向临时 Vector 或可能重载释放的 Shader map。
2. `TryAcquireReady()` 应返回 `Ref<GraphicsPipelineStateObject>` / `PsoLease`，覆盖录制时对象使用；将原 `FindReadyPSO()` 返回 raw pointer 的使用点逐一修改或限定生命周期。`CommandRecordingContext::_current_pso` 如仍为裸指针，必须同时存强引用或保证 Stable Entry 永不提前释放。
3. 录制中的 CmdList 已引用 native PSO 时，要沿用/扩展现有 `GpuResourceManager`、KeepAlive 或 Fence 退役回调，在正确队列 Fence 完成之后释放旧 native PSO；先查清哪些资源由 CmdList/CommandBuffer 自动保活，不重复保留整个对象图。
4. 确保 `D3DGraphicsPipelineState::_p_bind_res_desc_infos` 引用的 map 不会因热重载而失效；首选直接保存 immutable Bind Layout Snapshot / 独立只读 lookup，避免长期保存 `const_cast` 的外部可变 Map 指针。
5. Manager/Context Shutdown 要停止接受请求 → 安全取消/完成在途 CPU 创建 → 完成引用退役 → 清理 Map → 释放 device，不得在 device 析构后回调 Create。

### T2.4 — Hot Reload Generation 与发布协议

1. 每个 Shader Variant 增加或复用明确的 revision；创建请求保存 immutable snapshot + revision。热重载发布新 revision 时只能让新请求使用新 Key；旧创建完成不能覆盖新版本对象。
2. `ProcessCompiledShader()` 由“从旧 Hash 解包推导状态”改为基于原始 Descriptor / Entry 关联查找匹配的 Shader/Pass/Variant；**保持 RT/Blend/Depth 等实际使用态**，避免拿 Shader 默认状态覆盖旧的真实 PSO 组合。
3. `UpdateAllPSOObject()` 仅在安全位置发布，新旧对象可短暂共存；旧 Entry 不再对新请求返回，但已获取 lease 的 CmdList 不失效。任何 `PSOHash`→新 hash map 插入冲突按 canonical identity 处理。
4. 失败新编译不可静默污染缓存；错误有状态、错误码和日志，旧帧允许选择使用旧有效结果还是 fallback，必须明确规则和对用户可见的一致性。
5. 热重载测试：对同一 pass 连续 A→B→C 改动，故意插入延迟使 A job 晚于 C 完成；结果不能倒退到旧 revision。

### T2.5 — 调用方、诊断和压力测试

1. `CommandRecordingContext::FindMatchPSO()` 查找 Ready 后应持有 lease 并在录制边界传递；miss 时按调用方 policy 决定阻塞/延迟，不能默认增加 Draw skipped；`.PsoCacheHitCount/MissCount` 统一以实际查找结果统计。
2. `AssetPreviewGenerator` 至少保留 PSO miss 后重绘功能；若改为等待，要提供不能卡住渲染线程的证明，并验证实际纹理存在正确像素。
3. Frame Debugger 的 PsoMiss/Dirty reason 需准确展示 `Ready Hit / Pending / Failed / New`；不要把 Pending 错算创建失败。
4. 写 CPU 并发测试：50–100 线程同一 Key，同时请求不同 Key，在 Create 回调内注入延迟、失败、shutdown；每 Key native invocation count = 1。
5. GPU 测试：热重载时持续录制/提交 Draw，Resize、场景切换与 Renderer shutdown；确保无 UAF、无 DX12 Debug Layer 错误、无不终止等待。给出 CPU 录制 p50/p95 与基线比较。

## Validation — explicit case IDs

| Case | Action | PASS criterion |
|---|---|---|
| RUN-01 | 有文档的状态机/线程/所有权图 | 明确 Entry 状态、锁顺序、同步等待合法线程与 GPU Fence owner |
| RUN-02 | 100 并发请求同一 Key | 只调一次底层创建；所有 handle 最终共享同一 Ready 或同一失败 |
| RUN-03 | 10+ 不同 Key 并发和注入延迟 | 无全局 create 锁导致长时间串行；无死锁；每 Key 去重 |
| RUN-04 | 创建失败 / Queue 关闭 / Shutdown | Pending 均可终结、错误可诊断、无无限等待/无限重试 |
| RUN-05 | 录制与 Hot Reload A→B→C 交错 | 旧结果不覆盖新 revision；对象引用和 Bind Layout 有效 |
| RUN-06 | 多帧 GPU in-flight + 替换 PSO | GPU Fence 完成前不提前释放，Debug Layer 无新增错误 |
| RUN-07 | 一次性资源预览发生第一次 PSO miss | 最终预览像素正确，能重试/等待，绝不永久空图 |
| RUN-08 | 普通连续 Draw Pending | 可延迟 Draw 能恢复；准确累计 skipped，未伪装成功 |
| RUN-09 | Frame Debugger/计数一致性 | Runtime Ready/Pending/New/Failed 与实际创建次数一致 |
| RUN-10 | Debug/Release + GPU 回归 | 构建/测试 exit 0、所有日志证据记录，原功能无退化 |

## Acceptance Criteria

- [ ] RUN-01..RUN-10 已在可用环境 PASS；GPU 验证不可用时当前阶段不能标 PASSED。
- [ ] Map 中所有公开引用都有清晰寿命；无返回裸对象后 Map 替换导致的悬挂引用。
- [ ] 底层 native 创建不持全局 cache lock；可重复请求没有重建风暴。
- [ ] 热重载多代竞争不污染新缓存；一次性任务不永久缺失画面。
- [ ] `progress.md` 更新 M2 evidence、remaining risk 和 `M3 T3.1` 接续入口。

## Decision Log / Surprises & Discoveries

将具体 Fence owner、Queue/JobSys 死锁预防、Shader Variant snapshot 的实现方式写入 `progress.md`；每个判断必须能指出实际代码。

## Known Follow-ups / Outcomes / Resume Protocol

M2 不含磁盘缓存。下一阶段 M3 只负责 Native Layer 复用，并尽量不触碰已经稳定的 Runtime 状态机。恢复时只读 README Constraints、progress、**本文件**与当前任务源码。
