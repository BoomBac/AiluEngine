# M0 — Baseline Freeze, Telemetry Probes & Boundary Audit

> 状态：PASSED（2026-12-03） · 基线 Commit：`0737b9e2`
> 范围调整：按用户要求，本阶段**不执行重型基线量化（跳过 `build-benchmark` / `RunBenchmark.py` / `CompareBenchmark.py freeze` / PIX 基线抓帧）**；但**保留并实装最小流式性能/水位观测字段填充**、静态与既有回归基线验证，以及进入 M1 前的 5 项架构契约审计。

## Purpose / Scope

在不迁移 `GpuCommandWorker`、不改变现有 CPU/GPU 调度行为的前提下，完成三件事：
1. **主干与计划落库冻结**：基于 `0737b9e2` 校准原计划的 Baseline 事实偏差，确保当前主干静态边界与现有 RHI 回归全绿。
2. **流式性能数据填充**：在 `RenderingStatesData`、`GpuCommandWorker` 和自动化 `render.submission_stats` 中补齐帧内调度时间线与队列/批次水位计数，确保 M1/M3/M4 的帧统计字段完整可读。
3. **M1 前 5 项架构契约审计**：逐一核对源码后定稿 `SubmitParams` 窄 payload、生命周期/关闭顺序矩阵、19 种 `EGpuCommandType` 边界分类、`JobSystem` post-promise 唤醒签名及 CPU-only 调度测试脚手架方案。

## T0.1 — 主干校验与 Baseline 偏差修正

已核对实际 checkout（`0737b9e2`）与原方案预审笔记的差异：
- `CapturePassMetadata`（`Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`）已持有 `Ref<const RDG::RenderGraphDebugSnapshot> _graph_snapshot`，不再依赖跨越 `RenderGraph::EndFrame()` 的借用裸指针。
- `D3DContext.cpp` 中 `TracyD3D12Context` / `TracyD3D12NewFrame` / `TracyD3D12Collect` 当前处于注释关闭状态；Tracy 仅激活 CPU zone（`PROFILE_BLOCK_CPU`），GPU 队列重叠加/空窗证据后续依赖 PIX 与 `D3DGPUTimer` / `BenchmarkGpuQueries`。
- `RenderWorkerRestartRegression.py` 通过文本抽取 `D3DContext.cpp` 的 `GpuCommandWorker::RunAsync` 与 `Application.cpp` 方法；M1 上移时必须同步更新或由真实线程测试替代。

## T0.2 — 静态边界与既有回归基线验证

验证命令（产物写入 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_<run_id>\m0\`）：
1. `python Test/CheckRhiPublicHeaders.py`（及条件允许时 `--compile`）
2. `cmake --build --preset build-debug`
3. `RhiValidation.exe`：`CMD-WORKER`、`CMD-POSTSUBMIT`、`STATE-OVERLAY`、`DESC-WORKER`、`STATE-SUBMIT-FAILURE`
4. `python Test/RenderWorkerRestartRegression.py`
5. 最小运行探针确认新增 `RenderingStatesData` 性能字段在正常帧/测试帧中正确填充并随 `RenderingStates::Reset()` 归零。

## T0.3 — 流式性能与水位观测字段设计

在 `Engine/Inc/Render/RenderingStates.h` 的 `RenderingStatesData` 中（**位于 `_flag` 之前**，保证 `RenderingStates::Reset()` 的 `memset(..., offsetof(RenderingStatesData, _flag))` 正常清零）新增 8 个只读观测字段：

| 字段 | 类型 | 含义 | M0 预期行为 |
|---|---|---|---|
| `_first_record_begin_ms` | `f32` | 本帧首个 `CommandGroup` 开始原生录制相对本帧首次 `Push` 的耗时（ms） | RunAsync 含生产+WaitForMain 延迟；RunSync 含主线程累积耗时 |
| `_first_submit_ms` | `f32` | 本帧首次 `ExecuteRHICommandBuffers` 提交相对本帧首次 `Push` 的耗时（ms） | 反映首提交延迟（M1/M3 核心对比指标） |
| `_seal_ms` | `f32` | 本帧 terminal（`CommandPresent`/`CommandEndFrame`）入队相对本帧首次 `Push` 的耗时（ms） | 在 M3 细化为精确 `SealFrame` 时刻 |
| `_end_frame_ms` | `f32` | 本帧 `GpuCommandWorker::EndFrame()` 完成相对首次 `Push` 的耗时（ms） | 整帧 CPU 生产+录制+提交总跨度 |
| `_submit_before_seal_count` | `u32` | 在 terminal/Seal 之前已经发生的队列提交次数 | M0 为 `0`；M1（WaitForMain 后）仍为 `0`；M3 目标 `> 0` |
| `_peak_ingress_queue_depth` | `u32` | 本帧 `_cmd_queue` 并发积压的峰值深度 | 观测生产/消费积压 |
| `_peak_in_flight_batches` | `u32` | 本帧已派发但尚未提交的 `RecordingBatch` / Job 峰值数 | M0 等于单段最大 `record_jobs.size()`；M1+ 受 `kMaxRecordingBatches` 约束 |
| `_head_of_line_wait_count` | `u32` | 队首未就绪导致的 join / 队首等待次数 | M0 统计 `wait_record_jobs` 实际 join 次数；M1+ 统计队首阻塞次数 |

同步在 `Editor/Src/Automation/AutomationCaptureService.cpp` 的 `render.submission_stats` 返回对象中导出上述 8 个字段，并更新 `Test/E2eFrameCapture.h`（若需要无需改动结构定义即可自动随 `_stats` 拷贝）。

**线程安全约束**：
- 时间戳以 `std::chrono::steady_clock::now().time_since_epoch().count()`（`i64` 纳秒）存入 `GpuCommandWorker` 的原子锚点（`_frame_first_enqueue_ns`、`_frame_first_record_ns`、`_frame_first_submit_ns`、`_frame_seal_ns`），通过 `compare_exchange_strong` 仅记录首达时刻，零锁开销。
- `_current_queue_depth` 使用原子计数在 `Push` 递增、`Pop` 递减，更新 `_peak_ingress_queue_depth`。
- `EndFrame()` 在 `RenderingStates::Reset()` 之前将上述字段写入 `RenderingStates::RenderData()`，并仅在队列为空时将 `_frame_first_enqueue_ns` 清零；若已存在下一帧预入队命令，则将其重置为当前时间点而非抹零。

## T0.4 — 基线量化（按用户指令跳过）

- 跳过 `build-benchmark`、`RunBenchmark.py`、4 场景 3-repeat 采集、`CompareBenchmark.py freeze` 与 PIX 基线抓帧。
- 若后续需要补做正式 A/B 对照，可随时基于本基线 commit `0737b9e2` 回溯采集。

## T0.5 — M1 前架构边界审计契约

### 1. `SubmitParams` / `CommandGroup` 去 DX12 化接口契约
- **现状问题**：`D3DContext.h` 中 `SubmitParams` 持有 `Ref<DescriptorRecording> _descriptor_preparation`；`CommandGroup` 析构/移动直接调用 `D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(...)`；`RecordCommandGroup` 直接调用 `D3DDescriptorMgr`、`D3DCommandBuffer::BeginRecordingGroup`、`NativeCmdList()->SetName` 和 `PIXBeginEvent`。
- **M1 定稿边界**：
  - 通用 `Render::SubmitParams` 仅保留后端无关成员：`_name`、`_is_end_frame`、`_is_render_graph_pass`、`_released_temp_rts`、`_rendering_states_data`、`_capture_pass_metadata`（`AILU_ENABLE_FRAME_DEBUGGER` 下）以及一个 move-only 不透明 RAII 成员 `Scope<IBackendGroupPayload> _backend_payload`（用于封装 `DescriptorRecording` 等生产期 token 的 cancel/adopt，不暴露任何 DX12 类型，不用 `void*`）。
  - `GraphicsContext` 新增极窄 group/worker hooks（不引入每 `GfxCommand` 虚派发）：
    1. `PrepareBackendGroupPayload()`（在 `Present`/`EndFrame` 切分 `_descriptor_preparation` 时由 backend 打包，普通组为空）。
    2. `BeginCommandGroupRecording(RHICommandBuffer*, const SubmitParams&, u64 submission_index)`（backend 内执行 `AdoptRecording`、`AdoptTempRTLeases`、`BeginRecordingGroup`、DRED 命名、PIX marker）。
    3. `EndCommandGroupRecording(RHICommandBuffer*, const SubmitParams&)`（关闭组级 PIX marker 等）。
    4. `OnCommandWorkerFrameEnd()`（执行 `D3DDescriptorMgr::CollectCompleted()`、pipeline cache 统计日志等 backend 帧末维护）。
    5. `OnCommandWorkerFailure(const char* reason)`（执行 `ReportDeviceRemoved` 等故障处理）。
    6. `ProcessPendingShaderUpdates(...)` 或通过 `GraphicsServices` 路由至 `GpuCommandWorker::SubmitUpdateShader`。

### 2. 帧边界与生命周期矩阵
| 路径 | 当前行为（源码核对） | M1 迁移约束 |
|---|---|---|
| 窗口模式 `PresentFrameImpl()` | 交换 `_descriptor_preparation`，推入 `CommandPresent`（`_is_end_frame = true`）；单线程调用 `RunSync()`；主线程随后执行 `DrainD3DDebugLayerMessages()` | `Present()` 调用通用 worker `Push`；`RunAsync` 在 `WaitForMain()` 后执行 `GpuResourceRegistry::Sync` |
| 离屏模式 `D3DContext::EndFrame()` | **主线程**先调 `Sync` + `CollectRetiredResourceStates` + `TakeResolveStats` + `ImageCaptureService::Tick`，再推入 `CommandEndFrame`；单线程调 `RunSync()` | M1 保持既有调用时机，防止 `RunAsync` 重复或漏掉离屏 `Tick`/`Sync` |
| `GpuCommandWorker::EndFrame()` | `CollectCompleted()` → 编译 `_pending_update_shaders` → `GraphicsPipelineStateMgr::ProcessPendingShaderCompiles()` → `Application::CleanupSubmittedRenderFrame()` → `[PsoValidation]` 日志 → `RenderingStates::Reset()` → `_next_submission_index` 归零 → `FrameCaptureService::FinalizeFrame()` → `NotifyMain()` | 拆分为通用收尾顺序 + backend `OnCommandWorkerFrameEnd()`；M1 仍保留 `_next_submission_index` 重置（在全队清空之后） |
| 关闭顺序 `FinalizeGlobalContext()` & `D3DContext::Destroy()` | `FinalizeGlobalContext` 先 `SetMultiThreadRendering(false)` + `WaitForGpu()`，再释放各 Pool，最后 `AL_DELETE(g_pGfxContext)` 进入 `D3DContext::Destroy()` | 若 `GraphicsContext` 持有 `Scope<GpuCommandWorker>`，必须显式提供 `ShutdownCommandWorker()` 在 `D3DContext::Destroy()` **最顶部**停止并清空队列（早于 `_pso_compiler`、`D3DDescriptorMgr`、`m_device` 释放），严禁拖到 `~GraphicsContext()` |

### 3. 全量 `EGpuCommandType`（19 项）批处理与屏障审计
| 分类 | 命令类型 | 约束与原因 |
|---|---|---|
| **普通可合批命令（10 项）** | `kSetTarget`, `kClearTarget`, `kDraw`, `kDispatch`, `kRequireResourceState`, `kUavBarrier`, `kAllocConstBuffer`, `kScissorRect`, `kDispatchRays`, `kCommandProfiler` | 均仅在当前 `RHICommandBuffer` 内录制原生指令。**注意 `kCommandProfiler`**：`D3DContext.cpp:3394, 3417` 使用每 command-list 的 `_profiler_stack` 配对 `Begin`/`End`；由于 M1 不拆分单个 `CommandGroup`，组内配对天然安全，若出现跨 `CommandGroup` 的 profiler scope（目前未发现，仅 `VolumetricFog` 与 `ProfilerScope` 在同组内），需禁跨批或做配对检查。 |
| **强制刷空前序 + 串行隔离（3 项）** | `kResourceUpload`, `kPresent`, `kEndFrame` | `kResourceUpload` 需等前序录制与提交完成并在独立列表上执行 `GpuResource::Upload` + `SetCreatedFence`；`kPresent` 与 `kEndFrame` 为帧 terminal，必须恰好执行一次，不可吞掉或与其他普通组并行录制。 |
| **需保留序或加挂 Post-Submit（5 项）** | `kCopyCounter`, `kReadBack`, `kReadBackTexture`, `kBuildAS`, `kDestroyGpuResource` | 不含跨列表全局副作用，可在对应 `RHICommandBuffer` 录制；其中 `kReadBack`/`kReadBackTexture`/`kDestroyGpuResource` 会向 `d3dcmd` 挂接 `AddPostSubmitCallback`，必须在真实 `ExecuteRHICommandBuffers` 成功后按队首顺序触发。 |
| **需显式标记边界风险的逃生舱（1 项）** | `kCustom`（`RecordNativeCallback`） | 源码核对发现：`StreamlineSrPass.cpp` 在此直接调 DLSS/FSR `Evaluate`；`OidnGpuDenoiser.cpp` 在此调 `AddExternalGpuSignal` / `AddCompletedExternalGpuWait` 及 `AddPostSubmitCallback` 启动 `ThreadPool` 后台任务。默认可随所在组串行/同列表执行，但外部 fence wait/signal 绝对**禁止被重排**，且不得与前序未提交组乱序；若后续引入细粒度并行，含 `kCustom` 的组默认视作不可拆/保守边界。 |

### 4. `JobSystem` Post-Promise 唤醒契约
- `JobSystem.cpp:45-60` 中 `Job::OnComplete` 严格按 `_function = {}`（释放 `CommandGroup` 与 `RHICommandBuffer` 引用计数）→ `_promise->set_value/set_exception` → `_continuations` 顺序执行。
- M1 若要消除 `WaitForMain` 与多 CV 丢唤醒并支持“Job 完成即唤醒调度器”，应在 `Job` 上增加可选的轻量 completion wake hook（在 `_promise->set_value/exception` **之后**执行），捕获独立 `Ref<WorkerWakeState>`（`std::mutex` + `std::condition_variable` + `u64 _event_epoch`），禁止捕获 `GpuCommandWorker*` 或 `RecordingBatch*` 裸指针。

### 5. CPU-only 调度验证脚手架与 `RenderWorkerRestartRegression.py` 解耦
- 在 M1 同步新增 `GpuCommandWorkerSmoke`（仿照 `SurfelPlacementSmoke` 不依赖 D3D12 设备），使用 mock `GraphicsContext` / `RHICommandBuffer` 直接驱动真实 `Render::GpuCommandWorker`：
  - 验证 MPSC `Push` 序号严格单调无空洞；
  - 用可控 latch 验证 `Batch A ready / B blocked / C ready` 时 A 提前提交、C 不越过 B；
  - 验证异常注入、部分提交失败保留前缀 fence、200 轮 `Stop()` / `Start()` 重启无死锁/无虚假帧。
- 将 `Test/RenderWorkerRestartRegression.py` 从解析 `D3DContext.cpp` 文本升级为定位 `GpuCommandWorker.cpp`（并由 `GpuCommandWorkerSmoke` 承担真实二进制行为验证）。

## Acceptance Criteria

- [x] ExecPlan 已落库至 `Doc/exec-plans/active/AiluEngine_Streaming_Render_Submission_ExecPlan/`，基线 commit `0737b9e2` 与偏差修正已记录。
- [x] `RenderingStatesData` 新增 8 个流式观测字段并在 `GpuCommandWorker` 与 `render.submission_stats` 中正确填充、随 `Reset()` 归零（已覆盖 `RunSync` 与 `RunAsync`）。
- [x] `CheckRhiPublicHeaders.py`（含 `--compile` 17/17）、`cmake --build --preset build-debug`、`RhiValidation.exe`（`CMD-WORKER`、`CMD-POSTSUBMIT`、`STATE-OVERLAY`、`STATE-SUBMIT-FAILURE`、`DESC-WORKER` 全部 `errors=0` PASS）与 `RenderWorkerRestartRegression.py`（200 轮 PASS）全部通过；产物位于 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m0\`。
- [x] 以上 5 项 M1 前边界审计结论已在本文档与 `progress.md` 中定稿，无未决结构模糊点。
