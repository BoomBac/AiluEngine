# Threading Architecture

## Purpose

本文档描述 AiluEngine 当前 CPU/GPU 并发模型中需要区分的几个层次。

主要入口：

- `Application`
- `MainThreadDispatcher`
- `JobSystem`
- `Core::ThreadPool`
- `RenderPipeline`
- `GraphicsContext`
- DX12 queue/fence implementation

## Temporary CPU allocation

`Framework/Common/LinearAllocator` owns lazy, stable pages backed by `AL_ALLOC_TAG` / `AL_FREE`; it has no mutex and never constructs or destroys objects.
Its owner serializes access. `Reset` retains pages and invalidates all markers; `Mark`/`Rewind` are strictly LIFO, single-use checkpoints.
Requested bytes exclude padding, consumed bytes include padding, reserved bytes sum retained page capacities, and `PeakUsage` is lifetime peak requested bytes.
Consumed is derived from requested bytes plus live alignment padding. The inline current-page path retains all request checks and statistics;
cached-page scanning and page growth remain in the out-of-line slow path.
`Trim` refuses live markers and frees only empty pages; callers first retire all users of the reclaimed storage. No automatic shrink policy is applied.

`Render::FrameAllocator` composes the same allocator with a mutex and 4 MiB pages. Allocate, Reset, NewFrame and statistics use the same lock;
immutable page size needs no lock. FrameResourceManager still owns frame-slot/fence/CPU-worker retirement; the allocator mutex does not retire consumers.
Pool telemetry exposes requested/reserved plus consumed/peak in its notes. Page backing is already counted by the general Allocator;
linear suballocations create no separate general-allocation records, and logical pool figures must not be added to backing allocations.

`GetThreadScratchAllocator()` borrows a per-thread instance with lazy 256 KiB pages. First access registers an instance owned by the scratch registry;
`InitializeThreadScratchAllocator()` can pre-create it explicitly. Ordinary lookup, allocation and `ScratchScope` rewind do not acquire a mutex.
TLS contains only a pointer/generation, with no destructor that frees memory. `ShutdownThreadScratchAllocator()` optionally releases a thread's instance;
otherwise the registry retains it, including after thread exit, until `Allocator::Shutdown()` releases all instances before leak reporting and allocator destruction.
Hosts must stop and join all scratch users before shutdown. Teardown refuses active markers/scopes. `Allocator::Init` reopens the registry after shutdown;
generation checks prevent old TLS pointers from being reused. Custom LinearAllocator instances remain their explicit owner's responsibility.

`ScratchScope(LinearAllocator&)` allows nested LIFO scopes and explicit task-owned allocators. Scope instances cannot be copied or moved;
scopes and borrowed allocators stay on their owner thread. Scratch memory cannot escape into asynchronous tasks or cross-frame data.
After warm-up with sufficient page capacity, allocation/rewind does not allocate general heap storage. Only cold registration, page growth and explicit
teardown/Trim touch backing storage or registry synchronization.

Explicit STL/PMR adapters are documented in [memory-allocation.md](memory-allocation.md). `ScratchScope::Resource()` borrows the scope-owned
LinearMemoryResource; containers must be destroyed before scope rewind. FrameMemoryResource delegates to the locked FrameAllocator, while
FrameResourceManager retains CPU-worker/fence retirement ownership. HeapAllocator uses the existing general allocator mutex and does not change threading policy.

## Thread categories

不要把所有“异步”工作视为同一种线程模型。

当前至少存在：

```text
Main thread
Render thread / render synchronization
JobSystem workers
Core::ThreadPool workers
Native PSO compiler workers
Physics3DRuntime SDK jobs (calling thread; zero workers)
GPU queues
```

每种线程的 ownership、可访问对象和同步方式不同。

## Main thread

典型 main-thread-owned 工作包括：

- application/window event orchestration；
- 大部分 Editor UI；
- 需要稳定 Scene mutation point 的操作；
- 一部分 resource publish/reload；
- subsystem lifecycle。

`Application::IsMainThread()` 可用于明确主线程语义。

`MainThreadDispatcher` 提供将 callable 排队并在主线程 pump 的方式。

如果 worker 需要修改 main-thread-owned state，优先考虑 queue/dispatcher，而不是直接加锁后修改任意对象。

`CpuDiagnosticCollector` in `Framework/Common/Profiler.h` is an explicitly owned, optional scope aggregate. Its active
borrow and activation epoch are thread-local; activation does not publish context to JobSystem, background or render
workers. The owner restores the previous collector before destroying it. Scope destructors check both the current borrow
and activation epoch, so scopes spanning deactivation, replacement or unload are omitted instead of accessing a retired
collector or charging a successor run. With no active collector, diagnostic scopes avoid clocks, string copies and maps.
Recorded durations are inclusive wall time on that thread; nested durations and worker/GPU intervals cannot be added.
Blender Live Link owns one collector on Main across its active Full Sync and the separately reported next-Tick maintenance
boundary. This diagnostic ownership does not grant additional Scene, asset, renderer or GPU mutation rights.

## Asset owner thread

`AssetDatabase` restricts every query/mutation to its constructing owner thread. Runtime uses the AssetSystem owner; CPU Build may construct a local
Catalog/Storage on its own calling thread. Workers consume immutable record copies and prepared values, never Catalog URI/alias queries.
`AssetStorage` owns path/DDC/manifest locations; access does not grant mutation permission on metadata or runtime payloads.

`AssetSystem` owns one concrete `AssetLoader`. Runtime `Load`/`LoadAsync`/`RequestLoad` and reload/reimport share its canonical-owner single-flight pipeline.
Owner code alone creates requests, resolves Catalog/alias/child metadata, schedules Required dependencies, integrates candidates, commits and dispatches callbacks.
Runtime URI discovery uses owner-only `ResolveLoadRecord`: read/validate an existing document, then install the metadata-only Catalog/Registry batch.
It does not invoke authoring or write the asset/database, including readonly domains; unknown-URI discovery requires a stable point outside notification/shutdown.
Worker `TaskGroup` tasks use the existing `Core::ThreadPool`, not JobSystem/render jobs or a new pool. They own copied metadata/mount paths and prepared values;
completion is transferred through a mutex-protected queue. Workers do not call blocking Load, mutate Catalog/Registry/Scene/Editor or submit GPU creation.

Discovery reads exact document bytes and extracts typed references; Script additionally reads its current source for static declarations.
Mesh/Texture payload preparation runs as a second worker phase after Required dependencies are ready, using those same discovery bytes.
Actual source fingerprint/read, DDC/cooked hydration and native Texture/FBX/glTF decode occur there. The FBX parser shares the existing authoring parser mutex.
Owner integration still performs runtime constructors, skeleton remap/remapped artifact serialization, material/default binding and GPU Apply. Scene document integration creates no ECS; instance restoration is an explicit owner boundary.
Embedded material construction receives an explicit `dependencies_prepared=true` from the loader even when its snapshot span is empty;
this forbids recursive blocking Load. Authoring uses the explicit false/default contract and retains its owner blocking behavior.
Unregistered embedded source textures still use owner `LoadExternalTexture`; that native fallback is part of the nonpreemptible integration cost,
with generated texture ownership retained by the actual Material rather than a registered-current cache.
Widget Image textures and active ProgressBar background/fill brush textures are Required before owner PostDeserialize;
color/none/default-color brushes and unrelated style fields do not trigger preparation.
Missing OnDemand/build GUID edges remain metadata without waiting/preloading. Script source declarations keep their stricter existing validation.
Only the documented transient fallback edges permit unresolved snapshots; Scene mesh-material fallback must find a real embedded child for nonempty authored GUIDs.
CPU-only graphics rejection runs for both direct requests and dependency flights before worker preparation/integration, so a CPU parent cannot bypass the guard.
Those operations are not preemptible; the default owner soft budget is 1 ms / maximum 8 integrates, with at most 8 concurrent preparation tasks and overrun diagnostics.
Authoring `ImportAsync` remains copied-setting synchronous authoring work/callback queued on AssetSystem `_sync_tasks`; it is distinct from runtime `LoadAsync`.

Before domain integration, Application joins previous CPU render readers. Uploaded candidates remain unpublished until their Texture/VB/IB `IsReady()` checks succeed.
Owner `FlushPendingCommands` submits the captured upload prefix; it is not GPU completion. Async ticks poll readiness; synchronous Load waits for CPU completions
or the resource's exact submitted `CreationFence`, never an unsubmitted current-frame fence or a per-asset full-device idle.
Blocking Load/drain rejects callbacks/integration/tick reentry. Request generations, slot/requested/published revisions and mount epoch have separate roles;
late cancelled/replaced/unmounted completions cannot authorize publication. Mount drains before replacing borrowed DDC inputs; project unmount cancels/drains
before removing project storage, and shutdown stops requests/notifications before worker drain and the existing render/fence release sequence.

Registry `_current` remains the sole system-level asset cache. Loader candidates/waiter results are exact temporary versions, not another current pool.
`Ref` remains a concrete-version strong snapshot. `AssetRef` adds owner-group RAII residency demand, with standard-heap atomic controls independent of Registry lifetime.
Only the owner creates a new identity pin or requests IO; workers may copy/release an existing pin without calling Registry. Required pins and exact snapshots follow
concrete Object versions through cancellation/publication/reload/retirement. Owner stable-point trim observes demand and clears groups atomically outside notifications;
it joins old CPU render readers but never equates that join, upload submission or cache eviction with GPU fence completion.
BeginShutdown rejects new pins and inactivates controls before draining/clearing; escaped late destructors touch only their still-owned control record.
M3 retains normal multithread rendering, Graphics Jobs and async native PSO compilation; background asset tasks do not change their ownership or disable them.
Registry handle/group reads use a shared lifetime read gate. `CommitGroup` and metadata-only batches install their complete changes under that gate; retired
Refs and notifications leave the gate before callbacks/destructors run. AssetSystem stages affected Catalog nodes on the owner before Registry installation,
restoring them if Registry rejects/fails. Load/reload/unregister defer listener-triggered calls to the owner queue. AssetEditor Create/Save/Publish/Move/Delete reject notification-time calls;
callers can explicitly queue authoring operations through `SubmitTaskSync`. Completed-state queries are permitted; commit reentry is forbidden.

`GetHandle` on workers only calls noncreating `FindHandle` by prepared GUID. Owner lookup may canonicalize a Catalog alias; URI overloads remain owner-only.
Shader factories retain the owner's exact document URI for compiler/PSO Recipe workers, including distinct documents sharing one source. RenderDefaults also
prepares GraphicsContext's typed mipmap ComputeShader handle on the owner; DX12 upload/recording resolves that handle without consulting Catalog.
A mutable snapshot accessor changes the C++ view, not the payload's thread/mutation contract. Consumers retain exact Refs across borrows; existing CPU joins
and GPU fence retirement remain separate requirements.

## JobSystem

`EngineRuntime::InitializeBase` owns the process JobSystem. Standalone hosts can call `JobSystem::Init(count)` before using `Get()`.
If a Runtime starts afterwards it takes ownership of that same pool, including its worker count and pending jobs. Repeated `Init` leaves an active pool alone.
`Get()` borrows the published instance and throws `std::logic_error` outside its lifetime. Direct construction creates an independent pool for its caller.

The host serializes startup, ownership transfer and teardown. Stop external submissions and release borrowed references before the owner shuts down.
Static `Shutdown()` releases a standalone owner; after handoff, Runtime drains and destroys the workers. Jobs already draining can still use the service.
Jobs can also be submitted before the application starts its clock. Built-in CPU scope timing begins once the global `TimeMgr` is initialized.

`JobSystem` 提供：

- worker threads；
- `Job`；
- dependency / continuation；
- `JobGroup`；
- `Dispatch`；
- `Wait`；
- `ParallelFor`；
- work stealing。

`JobGroup` 适合“一组并行工作 + 一个明确 join point”。

`Framework/Common/JobGroup.h` 是独立的计数与等待值契约，只依赖基础类型、atomic、mutex 和 condition_variable，
不包含 JobSystem 调度器、JobPool 或 future。只持有 JobGroup 的 owner（例如 EditorApp）包含该窄头；实际派发或等待任务的实现包含 JobSystem.h。
JobGroup 的非复制/非移动约束、原子计数、锁与条件变量布局不变；析构、Add、Done 和 IsDone 的实现仍归 JobSystem.cpp。

`JobGroup::Done()` 在 `_wait_mutex` 锁内递减计数并完成通知；`IsDone()` 和 `Wait(group)` 的完成判断通过同一把锁同步。
因此 `Wait(group)` 返回后可销毁 group，不会与最后一个 worker 的条件变量通知并发。等待线程在锁外执行 `WorkOnce()`。
调用方仍须保证 dispatch 已结束、没有其他线程继续等待或访问 group，且不能在未完成时销毁 group。

`WaitHandle` 的 future 在任务 callable 的捕获对象释放后才发布完成。`JobSystem::Wait(handle)` 只等待；需要观察任务成功或失败的调用方在等待后调用
`handle.Get()`（一次性消费 future 结果）。GPU Worker 先 join 整批录制任务，再读取各任务结果；任何录制异常都会取消尚未提交的整批 native lists。
这项捕获释放保证针对 WaitHandle；JobGroup 的计数完成不等于所有 callable 捕获对象已经析构。

`Wait(handle, stats)` uses the same help/yield policy and reports caller-owned help-job count, help execution wall time and yield count.
The async GPU recording owner and serialized `RunSync` graphics-job drain publish join wall time and these observations through the existing frame statistics snapshot.
Help time includes callable execution and completion; remaining join time includes queue search, yields and OS scheduling, rather than measuring pure CPU spin.
Per-command recording statistics also retain parallel batch wall-time/queue-delay sums and individual maxima. Their sum is not a frame critical-path duration.

当前内部名为 `LockFreeJobQueue` 的队列实现实际上仍使用 mutex；不要根据类型名假设它是 lock-free。

### Light Transport jobs

`Render/LightTransport/CpuTransportJobs.h` is an explicit adapter over a borrowed `JobSystem`; callers do not create a hidden global pool.
Synchronous path-radiance and receiver-irradiance helpers use bounded waves of sample chunks (default 256 samples, at most 2×worker-count
in flight, capped at 128). Every submitted handle is waited and `Get()` is observed before the wrapper returns, so its borrowed immutable
scene access and input references remain alive through callable-capture release. Partial results are reduced in stable chunk order.

Surfel reference fill uses a different lifetime because the owner returns immediately. The owner thread validates/copies point data, settings,
and the immutable `CpuTraceScene`; CPU scene access owns its copied emitter/environment tables and borrows only that shared scene snapshot.
The async job stores no Feature, ECS Scene, Editor widget or render pointer. Its continuation lanes process at most 256 samples for one Surfel
per queued job and resubmit the next bounded leaf; no job waits for a group or runs a whole bake on one worker. This bounds work stealing too:
`JobSystem::Wait` may help by running one of these leaves, but cannot be captured by one unbounded bake job.

Each leaf writes a distinct result slot. When the active lanes drain, finalization aggregates points and chunks in fixed order and marks the
polling handle ready. Progress callbacks are serialized and report a monotonic completed-sample count; completion/progress callbacks run on
workers and may only touch thread-safe sinks or enqueue owner-thread work. They must not call UI or mutate the feature.
The Feature's main-thread dispatcher callback polls the request and checks its generation/request ID, point revision/geometry, weak scene
lifetime/edit revision before applying the whole candidate transactionally; the worker validates the immutable snapshot revision. Stale, failed and cancelled requests do not
publish partial values. Reset/replacement requests cancellation without waiting; current leaves finish and do not schedule more work.

Runtime teardown drains JobSystem jobs before destroying the pool; Feature/Scene owners may retire earlier because jobs own their inputs.
A standalone host must keep the borrowed JobSystem alive
until all submitted Surfel handles are ready and released. This path does not join from the main thread just to post completion.

### JobSystem usage principles

适合：

- frame-local parallel work；
- 有明确等待点的批量 CPU 工作；
- culling/preparation 等可并行阶段。

不适合默认用于：

- 无生命周期管理的无限后台任务；
- 持续持有 Scene/Editor raw pointer 的长期任务；
- DLL/plugin 卸载后仍可能执行的 callback。

捕获对象到 job 前确认：

- 对象在 job 完成前一定存活；
- 是否允许 worker thread 读取/写入；
- 是否需要 snapshot；
- 是否必须在 frame boundary apply result。

## Core::ThreadPool

`Core::ThreadPool` 是另一套通用 background task pool。

它提供：

- `Enqueue`；
- future；
- task queue；
- worker thread lifecycle。

它与 `JobSystem` 不是同一个抽象。

新增代码不要随意在二者中挑一个；先判断任务属于：

```text
frame job / parallel compute
```

还是：

```text
background/longer-lived task
```

如果现有 subsystem 已经有明确模式，优先跟随该模式。

Texture capture keeps GPU fence completion and mapped-byte copying on its existing readback path, then moves the owned CPU snapshot to
`Core::ThreadPool` for image encoding and filesystem writes. Frame `JobSystem::Wait` helpers therefore cannot steal those blocking encoder tasks.
Each capture session tracks encoder futures; its existing in-flight byte accounting remains charged until completion. Registration and shutdown
share a separate mutex so a full background queue never blocks while holding the session status mutex. After EngineRuntime drains GPU/frame jobs,
`ImageCaptureService::Shutdown` cancels pending sessions and waits for encoders outside the status lock before clearing them; the background pool is still alive.

## Render thread synchronization

`Application` 和 `RenderPipeline` 具有显式 render synchronization。

修改 Scene lifetime、FrameResource、render command、camera、runtime scene retirement 等时，需要检查：

```text
main frame N
render frame N or N-1
resource lifetime
frame slot reuse
```

“CPU 逻辑已经不再使用”不等于“render thread/GPU 已经不再使用”。

`GraphicsContext` owns one `GpuCommandWorker`; async and owner-thread synchronous drains share one ordered ingress and PumpFrame. Worker owns its
CV predicates and frame outcomes; Application no longer counts normal completions with finished booleans. Two stable CPU records are separate from
the three GPU lifetime slots. Default CPU capacity is one. The opt-in inter-frame setting admits two only with a running, nondeferred async Worker;
SingleThread, IntraFrameStreaming and InterFrameStreaming share this pump, sequence order and retirement path. Graphics Jobs remains independent.
The Application logic tick is atomic for native retirement readers; it remains a different identity domain from the submission ID.

Main reserves CPU credit before NewFrame/setup. Reservation is not consumable; Begin binds the exact source ID/ticket and adopts only owned unbound
resource-upload packets. Worker consumes the oldest admitted frame only. Ordinary work streams before Seal; one Present/EndFrame terminal waits for
that frame's Seal. CPU credit returns after terminal processing, jobs/readers/owners, actual-fence retirement and M2 CPU publication finish.

WaitForSubmissionFrame(id) is thread-safe and checks that exact admitted outcome. Old success survives a later failure; skipped, canceled and failed
IDs never become success through a completed watermark. Sparse POD outcome ranges preserve gaps caused by standalone allocation epochs.
DrainSubmissionFrames captures a finite begun set, excludes unbegun reservations and rejects unsealed targets. Neither operation implies GPU completion.
Direct context users retain a separate legacy terminal lifecycle; compatibility no-argument waits prioritize that selected lifecycle over old normal success.

`GraphicsContext::ExecuteCommandBuffer` keeps normal frame submission asynchronous. An unbound non-upload buffer submitted by the Main owner
between producing frames uses the backend's ordered `ExecuteCommandBufferSync` boundary instead of entering the resource-only Prelude.
That boundary drains earlier CPU submission work, records/submits immediately and does not wait for GPU completion. Successful automatic immediate
submission consumes its command packets while preserving frontend binding authoring state. Unbound resource uploads retain their existing Prelude
path; tagged, reserved and terminal-following frame packets retain Worker admission validation. Sticky Worker failure, in-progress Stop and foreign-thread
restrictions are not bypassed; completed explicit Stop/reset retains the existing synchronous recovery contract. Frequent standalone preview submissions
can introduce additional CPU drain waits.

FlushPendingCommands and scoped pauses require the nonreentrant Main owner. They capture a fixed admitted sequence, complete older sealed heads,
join recording, and release pump/Registry readers before acknowledging ownership. An unsealed current terminal is left untouched; a requested future
suffix beyond it is rejected until Seal. Nested pause does not expand the cutoff. Main may perform approved immediate work while paused; foreign
queued producers defer/retry and Resume releases later sequences. Owner-only terminal callbacks obtain this boundary before Seal and execute on Main.

Ingress credits include queued, Worker-local, accumulating and ready-but-blocked groups. Ordinary credit is bounded per frame at 256 with low-watermark
128; total Prelude credit is 4096 including adopted packets. A frame has one bypass terminal. Main blocks only where Worker can progress; synchronous,
deferred and paused cases use the existing owner prefix pump or reject rather than waiting on their own Seal. Recording still uses at most six batches,
eight groups per batch, target cost 1024 and a 200 us coalescing deadline. Native command lists retain their separate 128-list actual-fence throttle.

Stop advances cancellation epoch, wakes all waiter kinds, joins recording/consumer completion, detaches queued work and destroys owners outside the
protocol mutex. Errors are sticky until an explicit lifecycle reset. Error delivery can precede cancellation cleanup; it is not a resource-release join.
Requested mode and effective capacity are Main-owned. Capacity changes close foreign admission and retire a fixed prefix at a legal pre-reservation
boundary; no unchanged-mode drain is added to the normal frame. FrameDebugger and native PIX/RenderDoc requests hold explicit serialization latches;
pre-reservation admission drains older sealed frames, temporarily applies capacity one, then authorizes the native consumer to start capture. The
requested setting survives this override and restores on a later admission. Resize and scene mutation retain their explicit destructive boundaries.
Normal mode changes drain sealed frames and legal resource Prelude before Stop. If that boundary fails, Application disables the mode, Stop/joins and
rethrows; it never reports successful recovery by clearing an error in Begin. Stop restores synchronous capacity one. Shutdown completes its normal
Application teardown before rethrowing a captured boundary failure. Gate evidence remains in the inter-frame-render-pipeline ExecPlan.

`GpuResourceRegistry` uses stable 256-slot pages behind a fixed 4096-entry atomic directory; new pages/initialized slots publish with release/acquire,
and Resolve takes no global lock. Add is staged; a producer explicitly publishes its completed wrapper before admitting dependent commands.
`ReadScope` spans each complete raw-resource borrow. The async worker releases its scope when it acknowledges a sequence pause or completes a frame;
immediate Main recording takes its own scope only while it owns the pump boundary. Concurrent publication is allowed. Strict RetireAndCollect/Clear
reject active readers; normal Main Try collection skips a busy reader population and lets new admissions wait through its short collection gate.
Main's bounded backlog maintenance joins/drains CPU work before retrying generation invalidation and slot reuse. The old GPU owner remains separately retained until
its actual fence completes; CPU quiescence alone cannot destroy it. Bulk PublishPendingAdds/Sync require finished producers and full quiescence.
Retirement mutation requires a quiescent Registry reader boundary, independently of whether another frontend frame is being produced. Queued command
owners keep their own handle generation alive until recording finishes; native retirement continues to use real submission fences. M3 real-DX12 readback tests cover terminal-following prelude ownership and frame-boundary behavior.

Draw/dispatch packets select owned VB/IB/Buffer data versions on Main. POD binding/version payloads use packet/group owner sidecars for persistent
upload wrappers, and native recording retains exact native versions. TLAS build and scene-binding snapshots likewise pin their native resources
instead of querying mutable scene data during replay. Frame upload storage is available only while the frontend upload phase is open between
safe NewFrame reset and terminal admission; prelude/after-terminal updates use persistent owned storage. This does not authorize concurrent Scene mutation.

Rendering statistics have separate frontend, group/batch and backend owners. Main seals frontend counters with a frame id; CPU completion publishes
the merged display copy under a snapshot mutex. `RenderingStates::DisplayData()` returns an immutable value to each reader, not a mutable shared
reference. Failed/stopped frames discard unpublished counters. Resolve-stat snapshots and capture ticks stay at their designated async or sync boundary.
The recorder merges sealed group counters before ProcessGpuCommand, because a terminal may submit its native list inside that call.

### Destructive Main operations and configuration

TryWaitForDestructiveRenderBoundary rejects reserved/open-unsealed production without mutation. For sealed work it joins the exact CPU completion,
then drains the queued prefix outside Scene/window/pool locks; it does not wait for GPU idle. Scene mode/switch operations and asset replacement,
unregister/trim use their existing deferred queues when production is open. Add-only first asset publication and Scene document saving remain Main
snapshot operations under their existing contracts; an unavailable blocking replacement fails explicitly rather than spinning.

Application queues runtime render configuration writes and applies a moved batch only after Seal/CPU quiescence under a scoped submission pause.
The empty queue adds no drain. EngineConfig reload requests a later mode switch after leaving that pause; Graphics Jobs and State Batching controls
use the same queue. Swapchain Present index publication and inventory NativeResource reads share the resource metadata lock; frontend logical views
select the physical image only during native recording. Rare resize/unregister still require their existing actual GPU completion.

### Producing and consuming frame identities

GraphicsContext owns the Main-only submission sequence and producing context. Its accessors reject foreign threads; backend recording and jobs
use captured group/pass/CommandBuffer metadata rather than reading that mutable context. Background resource-only buffers remain standalone.
The context remains valid through RenderEditor, terminal enqueue and the after-update delegates, then clears on Seal or owner Stop. Only the sequence
persists across render-mode changes. Worker failure never writes Main's context from the backend; the existing owner shutdown/Stop boundary clears it.

FrameResourceManager's allocator epoch is explicitly supplied to NewFrame. Maintenance pools and GPU-resource usage ages retain their documented
backend-progress domain; Surfel authoring/debug ages use logic ticks. These counters are not substitutes for CPU reader joins or actual GPU fences.

## Native PSO compilation

`D3DContext` owns a bounded `PsoCompiler` worker set for graphics, compute and DXR native creation. It has no global
singleton and never runs work on a JobSystem waiter or the shared background resource-loading pool. Requests retain
immutable native inputs; workers do not mutate live Shader containers. Normal prewarm ticks poll futures instead of
joining. Required rendering may wait for its specific pipeline. Shutdown cancels queued work and joins active calls
before releasing device/cache state; running driver compilation is not interruptible. See `rhi-dx12.md` for the
configuration switch, pending/ready/error publication and recorded-command native lifetime rules.

当前 AssetSystem handler 路径在 asset owner 线程创建 Shader，在 registry retirement/shutdown 时销毁。实例集合的注册、注销与两处全局关键字遍历使用同一把锁；
未注册的 cooked/default 临时 Shader 不参与注销。集合锁不替代完整 resource borrow、构造/销毁顺序或 Material/Scene 的 owner 契约。

Shader reload requests retain Ref owners. Main's `ProcessPendingShaderUpdates` checks reload and PSO notifications, drains the CPU prefix only when
pending, then preprocesses/compiles and updates authoring Materials at the joined frame/presentation boundary. Backend EndFrame no longer performs
these mutations. Native PSO compiler workers still consume only immutable inputs.

Graphics compile notifications use a mutex-protected MPSC queue capped at 256 unique handle/pass/variant entries; duplicates coalesce and overflow
is logged and throws, never spins waiting for Main to consume. Payloads hold stable resource handle/ObjectId values, and Main consumes them inside
ReadScope with Resolve/type/identity checks. Constructor-time compilation has no adopted handle and does not enqueue; Shader::Create emits Ready
variants only after full construction, adoption and explicit publication. Queue capacity is a bound, not a measured startup-watermark guarantee.

## Physics3D synchronization

Physics3DRuntime owns a bounded SDK job pool with zero workers (tasks execute on the caller; nonzero configuration is rejected).
Its shared scratch/job resources permit one world operation at a time; overlapping Step calls return kBusy.
Step synchronously joins SDK jobs before returning, BeginShutdown stops new submissions,
and Drain waits for the current Step. SDK workers do not access ECS, scripts, Editor or GPU. Object lifecycle remains caller-synchronized.
Physics3DSystem reads/writes ECS only on the Scene update thread, across the synchronous Step boundary. Runtime Scene stop clears
commands before retirement, while Scene/World destruction stays after the recording join. Simulate's Entity-keyed snapshots and
temporary/runtime retirement vectors belong to SceneMgr; they are not SDK-worker data.
See [physics3d.md](physics3d.md) for world teardown and capacity failures after an advanced Step.

## GPU synchronization

UIRenderer preparation runs on Main. The ordinary Editor overlay can record in one JobSystem job while Main records camera work; game-output/HUD
dependencies keep their existing synchronous branch. Main joins the UI job and consumes its WaitHandle before submitting UI commands or exposing statistics.
The UI command-buffer scope waits for an outstanding job during unwinding, clears unsubmitted packets and returns the pool slot on failure.
UI Record remains a single producer for UI materials, cache bookkeeping and mapped geometry; other threads must not mutate those same objects concurrently.
DrawerBlock geometry and widget-cache quads use the already fenced FrameResource slot; popup geometry is prepared before dispatch, not created inside Record.
Dynamic CPU-upload VB/IB may update their existing mapping when their backing has no captured/native readers. Resource creation, layout/capacity changes,
untracked bindless aliases and conflicting writes retain the resource-mutation boundary; a GPU fence remains distinct from a CPU job's completion.
The completed UI CommandBuffer still enters GpuCommandWorker and backend Graphics Jobs. Waiting only for a JobGroup does not consume stored job exceptions.

`GraphicsContext` 提供：

```text
WaitForGpu
WaitForFence
GetFenceValueGPU
GetFenceValueCPU
ExecuteRHICommandBuffer(s)
```

GPU resource lifetime 应绑定到实际 queue/fence 使用状态，而不是仅绑定 CPU scope。

不要用 CPU mutex 代替 GPU synchronization。

## Preferred mutation pattern

跨线程写共享容器时，优先考虑：

```text
worker:
    produce immutable result / command

synchronization point:
    apply container mutation

read hot path:
    read stable snapshot
```

对于高频读取的数据，这通常比在热路径上到处加 mutex 更符合引擎结构。

## Frame-local data

当数据仅服务于一帧或固定数量的 in-flight frame 时，优先考虑：

- frame resource；
- frame allocator；
- frame packet/snapshot；
- per-frame command list。

不要让 worker 随意长期持有临时帧内存地址。

## Shutdown requirements

`PluginManager` is owner-thread-only: initialization, queries, Load/Unload/Tick/Shutdown and destruction stay
on its constructing thread. Reentrant lifecycle operations during plugin execution are rejected. Plugin-owned
workers/jobs must stop and join/wait before OnUnload returns. The threaded smoke fixture verifies this over
100 repeated load/unload cycles; the manager does not add plugin ownership tracking to JobSystem.
Manifest scan/load and registration mutation have the same affinity/reentrancy checks. Engine-owned
registration scopes close before OnUnload so teardown cannot add new records. The process-wide atomic token
counter supplies identity only; module/registry lifetime remains explicitly owned by the manager.

所有 worker system 在 shutdown 时都必须满足：

```text
stop accepting work
→ wait/cancel outstanding work
→ prevent new callbacks
→ release captured state
→ destroy workers
```

尤其是 Plugin/DLL、Scene unload、Editor close、resource reload 路径。

## Validation

涉及线程改动时至少检查：

- Debug build；
- normal single-thread path；
- multi-thread rendering path（若相关）；
- shutdown；
- scene/project switch；
- worker exception/error path；
- repeated enter/exit play mode（若相关）。

只验证“正常运行 1 帧”不足以证明线程生命周期正确。


## Render worker pause/restart

Application clears legacy main/render completion flags when starting a new worker and after joining a stopped one. Explicit submission frames use a
generation and a frame-active/sealed distinction. Stop wakeups do not admit a phantom frame; an unsealed frame is aborted and its waiters receive
failure, while a sealed frame drains its terminal and reports CPU completion. Backend recording failures publish an exception and wake Main.
Explicit Application disabling waits for sealed-frame CPU completion or cancels an unsealed frame and joins; configuration requests defer through
RequestMultiThreadRendering instead. A nested Flush during Pause leaves newly admitted groups deferred until Resume. A synchronous active-frame
owner drains its admitted prefix outside the ingress lock when group credits are exhausted, without executing an unsealed terminal.
Pause/restart during native Dock host changes preserves the CPU borrow and frame-completion contract. Registry retirement is performed at Main's
safe frame boundary after active readers have left, never merely because Begin or a terminal enqueue occurred. The M3 ExecPlan records
the corresponding sequence, stop/restart, native Dock, UI-only and offscreen runtime evidence; it does not certify all optional SDK paths.

## Scene entity restoration stable point

SceneMgr eager preparation uses AssetSystem's existing requests/WaitLoad, not a new IO/upload path. A later dependency wait can publish an earlier group's

Application clears the main/render completion flags when starting a new render worker and after joining a stopped one.
The worker checks its stop flag immediately after WaitForMain: the notification used to stop/join it must not begin
another frame or signal completion for a nonexistent frame. Registry retirement belongs to Main's joined/drained safe points, not worker BeginFrame.
Pause/restart during native Dock host changes preserves the same CPU borrow and frame-completion contract.
Backend recording failures publish an exception through Application::NotifyRenderFailure and wake Main; WaitForRender propagates that failure.
Starting a new worker clears the prior completion/failure state, so a previous worker's terminal notification or exception cannot satisfy the new frame.


## Scene entity restoration stable point

SceneMgr eager preparation uses AssetSystem's existing requests/WaitLoad, not a new IO/upload path. A later dependency wait can publish an earlier group's
reload; whole-batch revision/object checks reject that mixture before ECS mutation. The Scene document is rechecked before activation as well.
Scene::BeginEntityMutation joins prior render recording and Scene jobs, batches Scene dirty/edit/structure updates, and allows no system update during restore.
Failure unlinks/destroys only newly created shells, releases failed transaction ownership and restores Scene revision/dirty state; it does not flush unrelated
pending deletions. ComponentManager creation maintains its packed arrays/lookup on allocation failure. Built-in Animator no longer allocates an empty command
entry merely on system membership notification. No generic callback transaction framework or exhaustive allocation/scheduler guarantee is implied.
CPU joins, owner-created resources/upload submission, GPU completion and RHI retirement retain their separate existing meanings.

## Render slot completion publication

FrameResourceManager owns three slot records. Main acquires/resets slots, closes uploads, seals return lists and owns transient pool mutation.
Worker only publishes completion/failure for the exact ticket. Its protocol mutex is released before any slot API; slot mutex never spans GPU waits,
native creation, allocator reset, resource metadata callbacks or pool operations. CPU condition-variable waits release that mutex; GPU waits occur unlocked,
then acquisition revalidates the generation. Pool statistics run on Main, copying completion metadata before inspecting independently locked storage.

An explicit ticket authorizes joined frontend upload allocation while its phase is open. The upload admission counter covers allocation itself; every
caller-owned memcpy and frontend job must still join before close. Background resource-only updates use persistent storage. Command-owned standalone
CPU snapshots last through recording, and native page references/descriptor tokens last through the actual submitted GPU fence.

### Native minimize and no-focus restore

The primary window's minimize event pauses Application. A positive-size resize for that same primary window atomically resumes only Pause to Running
and resets timing; native restore does not require a focus activation event. Exit and shutdown states are preserved. Resizing auxiliary windows does not
resume the primary application. The existing pending swapchain resize applies later at its CPU/GPU resource boundary.
