# AiluEngine — Inter-frame Render Pipeline ExecPlan

Status: M1–M5 PASSED within documented scopes; default inter-frame opt-in false · Baseline: master058eebf9 plus authorized streaming prerequisites · Local isolated branch codex/inter-frame-render-pipeline

## Purpose

让渲染前端（Main/Logic owner）在后端仍消费 Frame N 时构建并发布 Frame N+1，延续当前 CommandGroup 同帧 streaming、Graphics Jobs 并行录制与有序 GPU 提交。此任务是帧身份、所有权、资源生命周期与提交协议解耦，不是另写一套渲染器。

用户可观察结果：在 CPU 提交/录制压力场景中，原生时间线出现真实的 `Frontend N+1` / `Backend N` 重叠；常规 `RenderPipeline::Render` 不再强制等上一帧 CPU 完成；编辑器、Player、offscreen、UI-only 保持正确。GPU-bound 场景不承诺 FPS 增长。

## Scope

- 显式渲染 Frame ID 与帧上下文；统一场景与 UI-only 的帧准入。
- Slot 占用及后端实际提交 Fence 发布；资源、描述符、命令 payload 的生命周期。
- Registry 退休、临时 RT/Buffer、ImGui、Native Callback、统计、Scene/窗口/捕获等共享状态的安全边界。
- Worker 有界多帧协议、精确等待、前缀 drain、暂停/恢复/失败/退出。
- 在最后一个里程碑打开两个 CPU outstanding frame，做正确性和性能对照。

## Non-goals

- 不新增 RHI Thread、RenderThread 层级、第二 GPU queue、跨帧后端并行录制、任意深度帧队列。
- 不重写 RG、Renderer、Scene、Registry、CommandPool、GPU allocator 或资源/资产系统；不整体双缓冲 Scene/RG/Renderer。
- 不顺带实现 Persistent GPU Scene、材质持久化、异步资源系统大重构、通用 RCU/epoch GC。
- 不修改 `RenderConstants::kFrameCount = 2` 与现有 3 个 `FrameResource` slot；不把 SwapChain index 当作 slot 或 frame ID。
- 不强求特殊模式全程流水化；不以删除断言、永久关闭功能、每帧 GPU idle 或双倍复制全部资源掩盖问题。

## Architecture Constraints

### 目标模型

```text
Main             [Logic N][Frontend N][Logic N+1][Frontend N+1][Logic N+2] ...
Render / Jobs             [------ Consume / Record / Submit N ------][-- N+1 --]
GPU                             [----------- Execute N ----------][-- N+1 --]
                                                   ^ real overlap ^
```

- 单 Main 生产渲染帧，单 Worker 消费队首帧，保留现有 JobSystem。GPU 仍单一 ordered queue。
- Frame credit 包含 Producing + Sealed + Consuming 且尚未 CPU complete 的所有已准入帧；容量 M1–M4=1，M5=2。单线程模式始终=1。三个 GPU-lifetime slot 独立于 CPU credit。
- 每帧单调唯一 ID（0 有效），唯一 slot 占用代次，单 terminal，单 Seal，单 CPU completion。不得通过全局 backend count、frame%2、最近一次提交或当前 slot 猜测归属。
- `CPU Complete` = 本帧所有录制 job 已 join、terminal 已成功执行、实际 final queue fence 已知、后端不再访问 CPU 帧数据、读作用域退出；`GPU Complete` = 该 fence 已真实完成。仅两者同时成立才可复用 slot。Fence=0 不代表失败/未提交已安全。
- N 的 terminal 之前不能录制 N+1，且 N+1 的 GPU 提交不越过 N 的 terminal；每帧仍允许 Seal 前的合法 prefix 提交。
- CPU owner 可变字段只由 Main 写/读（含已 join 的前端 job）；后端读取 move-owned 或不可变 payload。GPU 资源强引用、native revision、descriptor recording token 必须随实际消费者延续至正确 Fence。
- 锁顺序：Worker protocol lock 只保护队列与帧元数据；不持锁调用 recording、外部 callback、析构、等待 GPU/Job、Registry 或 pool。Slot mutex 不跨 GPU wait；锁顺序在 M2/M4 明确记录，不增加逐 draw 全局锁。

### 固定运行策略

复用现有多线程布尔配置与 deferred-until-seal 诊断，新增一个跨帧开关/容量（初始默认 off，M5 验收后再决定默认 on）。对外模式语义：SingleThread、IntraFrameStreaming、InterFrameStreaming。不要维护三套 Pump。

Capture、Resize、scene destructive switch、热重载与不安全外部 SDK 操作按明确 CPU drain / prefix drain / 必要 GPU fence 处理。不得把每帧普通操作当作特殊路径强制 drain；每次降级记录原因。现有多线程禁用 ImGui secondary platform windows 的行为保留。

## Baseline

已静态复核压缩包内以下实现（未编译运行）：

- `Application::LogicLoop` 在逻辑后执行 `RenderFrame` 或 `RenderUIOnly`，再 `RenderEditor`、`PresentFrame`、`EndFrame`。`EndFrame` 在 `_after_update_delegate` 后 Seal；Present 已提前 enqueue terminal。逻辑 N+1 可与 backend N 重叠，RenderPipeline/UI-only 开头仍有上一帧 CPU wait。
- `GpuCommandWorker::WakeState` 是单活动帧；`BeginFrame` 拒绝未完成上一帧；`Push` 有 terminal 之后 resource Prelude 和容量保护；`PumpFrame` 支持流式 prefix、动态 batch、边界 group；`RunAsync`/`RunSync` 共用 Pump；Pause/FlushPending 有 prefix 语义。
- `GraphicsContext::GetFrameCount` 在 DX12 读取 backend `_frame_count`，`PresentImpl` / `EndFrameImpl` 递增；前端 `RenderFrameContext` 目前只有 `_frame_index` 和 `_frame_resource`，前端若干模块读 backend count。
- `FrameResourceManager::NewFrame` 把上一 active slot 的 pending free 移至 retired 数组并采样全局 CPU fence；随后等目标 slot fence、reset upload/allocator/CB。`RenderPipeline::_frame_res` 同样按 3 slot 分配。
- `D3DContext` terminal 在 `ProcessGpuCommand` 内部调用 `PresentImpl` / `EndFrameImpl` 并实际提交 command list，后续 Worker boundary 仍调用 Execute；不能把后一次可能 no-op 的提交当 terminal fence。`D3DQueue.cpp` 已有真实 `submitted_fence` 和 PostSubmitCallback。
- `RenderTexturePool` 的 `ReleaseRT` / `RelesaeUnusedRT` 通过 `_released_frame` + `_pending_fence` 延后推断全局 Fence；`FrameResourceManager` 的 RG texture/buffer pool 是另一套设施，不混为一谈。Worker cleanup 还会触碰全局 pool。
- `GpuResourceRegistry::ReadScope` 和 `QuiescentMutation` 在门控冲突时抛出；`RetireAndCollect` 立即撤销 handle generation，native owner 按 fence 销毁。仅移除外层等待会破坏这些前提。
- `ImGuiRenderer::BeginFrame` 清理旧 `_descriptor_recording`，`Render` 从全局 ImGui draw data/IO 读并 adopt descriptor token。`ImGUILayer::ApplyViewportConfig` 已在多线程模式禁用 secondary platform windows。
- `RenderPipeline::FrameCleanup` 在 Worker 上运行；`Renderer::FrameCleanup` 当前为空。现有 command snapshot、resource owner vector、descriptor payload 和 RHI command buffer tracked resources 是复用基础。

## Target Outcome

1. 主路径无 unconditional previous-frame CPU drain；只等 frame credit、目标 slot、必要特殊操作或有界 group credit。
2. CPU outstanding 不超过 2，slot=3，GPU queue 顺序与 barrier tracker 不变；任何 N+1 frontend 写入不能覆盖 N 的 immutable payload。
3. 所有渲染帧有完整 FrameId/Slot/Terminal/Seal/CPUComplete/FinalFence 对照；无二次完成、跨帧 batch、提前 reset、silent drop。
4. SingleThread、IntraFrame、InterFrame 共享 Worker 实现；切换时排空正确前缀并重置协议状态；可回退用于 A/B。
5. 证明真实跨帧重叠，量化等待转移、CPU throughput、GPU time、内存和输入延迟风险；没有正确性回归才允许提交阶段完成。

## Relevant Files

路径均相对 AiluEngine 根；`Engine/Inc` 与 `Engine/Src` 下同名文件通常成对检查。

| Area | Primary files |
| --- | --- |
| App / lifecycle | `Engine/{Inc,Src}/Framework/Common/Application.*`, `Engine/{Inc,Src}/Render/RenderPipeline.*` |
| Submission | `Engine/{Inc,Src}/Render/GpuCommandWorker.*`, `GraphicsContext.*`, `CommandBuffer.*`, `Engine/Inc/Render/GfxCommand.h` |
| Frame ownership | `Engine/{Inc,Src}/Render/FrameResource.*`, `FrameAllocator.*`, `Buffer.*`, `Material.*`, `Engine/Inc/Render/RenderingData.h`, `Engine/{Inc,Src}/Render/Renderer.*` |
| Registry / pools | `Engine/{Inc,Src}/Render/GpuResource.*`, `Texture.*`, `ResourcePool.*`, `RenderGraph/RenderGraph.*` |
| DX12 | `Engine/{Inc,Src}/RHI/DX12/D3DContext.*`, `Engine/Src/RHI/DX12/D3DQueue.cpp`, `D3DSwapchain.cpp`, `D3DSwapchainService.cpp`, `D3DCommandBuffer.cpp`, `DescriptorManager.cpp`, `D3DQueueResourceStateTracker.cpp` |
| Deferred execution | `Engine/Src/Render/Features/StreamlineSrPass.cpp`, `Render/Denoiser/OIDN/OidnGpuDenoiser.cpp`, `RHI/DX12/D3DTexture.cpp` |
| UI | `Engine/{Inc,Src}/Render/ImGuiRenderer.*`, `Engine/Src/Framework/ImGui/ImGUILayer.cpp`, `Engine/Src/UI/UIRenderer.cpp` |
| Diagnostics | `Engine/{Inc,Src}/Render/RenderingStates.*`, `Render/FrameDebugger/`, `Render/ImageCapture/`, `Framework/Common/MemoryDebugService.cpp`, `Profiler.cpp`, `Editor/Src/Automation/AutomationCaptureService.cpp`, `Editor/Inc/Automation/EditorTestHarness.h`, `BenchmarkFrameCapture.h` |

Use actual `git status`, repository build docs, tests and automation commands in the implementation checkout; snapshot has source but is not proof of complete build/test environment. Do not invent command names or test results.

## Milestones

| Milestone | Design file | Gate |
| --- | --- | --- |
| M1 | [Frame Identity](m1-frame-identity.md) | No implicit backend frame ID in frontend frame semantics; capacity 1 |
| M2 | [FrameSlot & Fence Ownership](m2-frame-slot-fence.md) | Every reused slot has matching CPU complete and actual GPU fence; capacity 1 |
| M3 | [Shared State & Retirement](m3-shared-state-retirement.md) | Shared-state audit and fixes; special boundaries explicit; capacity 1 |
| M4 | [Bounded Submission Protocol](m4-bounded-submission.md) | Unified multi-frame-capable protocol, capacity 1, prefix/abort tested |
| M5 | [Enable Inter-frame Pipeline](m5-enable-cross-frame.md) | Capacity 2, actual overlap, runtime/perf/memory evidence |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation

See [progress.md](progress.md), the single mutable source of execution state. Each milestone file is authoritative only for that milestone. M1–M5 PASSED within recorded scopes. Real capacity2 is opt-in; default capacity remains1. Final correctness, performance/costs and limits are indexed in m5-validation.md and m5-performance.md.

## Global implementation rules

- Follow repository naming conventions: lower_snake_case locals, `_lower_snake_case` fields, `s` prefix statics, `kPascalCase` constants, PascalCase types/functions; format at 160 columns where practical.
- Prefer extending existing objects and APIs. Proposed declarations are semantic contracts, not permission to introduce duplicate wrappers/classes; reuse names that already have exactly the required semantics.
- First inventory affected callsites and write ownership changes, then implement minimal end-to-end path. Do not leave old ambiguous wait or frame-global path silently reachable.
- Do not weaken validation; assertions for illegal state, generation mismatch, unsealed terminal, invalid fence and unsafe reuse remain in debug. Release failures must also be safe, not rely on asserts.
- Keep data-plane hot path allocation-free where current architecture permits. No new per-command heap allocation solely for frame metadata; bounded frame records (at most two plus pending Prelude metadata). Add instrumentation once, reuse the native timeline/automation; do not enable a Tracy toolchain.
- No uncontrolled changes across other subsystems; changes to vendor code must be narrow, isolated, and justified. Use existing test framework; if missing, add minimal focused regression checks without creating large harness.
- Build/test once per completed milestone (and targeted builds where needed), then record exact command/result. Do not skip compile or runtime gates merely to save time. If gate cannot run, status BLOCKED, do not advance. Fix failures in current milestone first.

## Known Follow-ups

After M5 only: profile whether more than three slots ever useful, whether UI backend snapshot can be further optimized, whether special capture/SDK paths need full overlap, and compare with Persistent GPU Scene. No independent RHI thread work in this plan.

## Outcomes

Completed opt-in inter-frame rendering, exact lifetimes/bounded protocol, native/SDK/image/stress gates and matched Release evidence. The default remains false because benefits vary and GPU-bound CPU-return proxy worsens. Read progress.md, m5-validation.md and m5-performance.md for precise scopes, preserved failures and local checkpoint. Main-workspace updates were not imported; no merge/push.

## Resume Protocol

1. Read this README and `progress.md` first; inspect `git status` and previous validation artifacts.
2. Read only the current milestone file (plus referenced completed decisions/files if needed). Revalidate source drift before editing.
3. Implement within the current milestone. If source contradicts design, document concrete contradiction and smallest safe adjustment; do not silently expand scope or unlock capacity 2.
4. Update progress, decisions, surprises, validation and next action before compaction/hand-off. Mark PASSED only when all acceptance criteria pass with evidence.
5. Advance to next milestone only after previous PASSED. If failed/blocked, remain on current milestone; for unsafe concurrency stop and restore capacity 1, keep evidence.
