# M4 Command ownership audit

2026-11-01。本文是 M4 的源码审计附件，不替代 `progress.md` 的阶段状态或运行证据；不提前声明验收通过。

## Purpose / Scope

核对 frontend packet、录制任务、native command list 与 GPU Fence 的不同存活范围，记录 M4 必要修复。
保留现有双层录制与 CommandPool，不引入新的资源生命周期系统或公共 GraphicsContext 接口。

## Relevant Files / Architecture Constraints

- `Engine/Inc/Render/GfxCommand.h`、`Engine/Src/Render/GfxCommand.cpp`：payload placement new、具体类型析构与回池。
- `Engine/Inc/Render/CommandBuffer.h`、`Engine/Src/Render/CommandBuffer.cpp`：frontend packet 容器、临时 RT leases、frontend/native pools。
- `Engine/Inc/RHI/DX12/D3DContext.h`、`Engine/Src/RHI/DX12/D3DContext.cpp`：CommandGroup、Worker、提交与 readback。
- `Engine/Inc/RHI/DX12/D3DCommandBuffer.h`、`Engine/Src/RHI/DX12/D3DCommandBuffer.cpp`：native list、allocator、资源引用与 Fence。
- `Engine/Inc/Framework/Common/JobSystem.h`、`Engine/Src/Framework/Common/JobSystem.cpp`：WaitHandle 完成与任务捕获释放。
- `Engine/Inc/Render/MaterialDrawState.h`、`Engine/Src/Render/FrameResource.cpp`、`Engine/Src/Render/RenderPipeline.cpp`：借用 snapshot 数据及帧槽复用边界。
- `Engine/Src/Render/GraphicsContext.cpp`：全局 shutdown 顺序。
- `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`：录制失败后丢弃 session 与 writer 的取消边界。

## Baseline / Surprises & Discoveries

1. `CommandBuffer::Impl` 原为默认析构，独立 frontend 未提交即析构时不会归还 `_commands` 中的 packets。
2. `JobSystem::Wait(handle)` 只轮询 ready，不读取 promise 中保存的异常；Worker 原可能把失败录制当成完成并提交。
3. 原 `CompleteJob` 先由 `OnComplete` 发布 promise，再由 JobPool 归还时清理 `_function`。
   等待方可先看到 ready，而 `_function` 捕获的 CommandGroup 尚未析构。这是一条可以导致 shutdown 时 group 晚释放的实际竞态；
   不能据此认定历史 OIDN 崩溃一定来自同一条竞态，也不能只在 late destructor 检查 pool 指针来掩盖它。旧 OIDN 入口的实际复测范围以 progress 为准。
4. 原 `ReleaseTrackedResources` 只有 descriptor 部分检查 IsReady，state tracker、barrier 与 pipeline 引用仍可提前释放。
5. 临时 RT lease 原在提交回调归还，group/native 取消路径缺少对应归还。

## Ownership / Target Outcome

| 阶段 | 当前 owner 与交接 | 释放边界 |
| --- | --- | --- |
| frontend 录制 | CommandPool 构造具体 packet，`Impl::_commands` 持有 pointer 容器 | frontend Clear/析构归还尚未移出的 packets |
| 异步提交入口 | `ExecuteCommandBuffer` 提取值类型参数；`TakeCommands` 移出整个容器给 CommandGroup | 移出后 frontend 不再拥有旧 packets，可继续录制新 packets |
| queued group | Worker 队列持有 move-only CommandGroup | 队列取消或 group 析构调用具体 packet 析构并回池；未移交 leases 同时归还 |
| 并行录制 | job 的值捕获强持有 group 和 native command buffer；批次按原容器顺序提交 | 等待全部 jobs 后读取完成结果；任一错误使该未提交批次取消 |
| native 录制 | `ProcessGpuCommand` 消费 packet，native list 登记 descriptor、native resource、pipeline、upload 等引用 | packet 可在 CPU 录制完成后销毁；GPU 使用的引用继续由 native owner 保持 |
| queue 提交 | `MarkSubmissionStarted` 标记执行开始；成功 signal 后对全部 lists 执行 `MarkSubmitted(fence)`、`Finalize` | Frame/Pool 可归还 CPU 租借，但 IsReady 未通过时不得重置 allocator 或释放 GPU 引用 |
| GPU 完成 | `IsReady` 比较该 list 的 Fence；pool Get 只重用 ready list | 完成后才 Clear/allocator Reset/upload Reset，或释放 tracked resources |

`ExecuteCommandBufferSync` 同步借用 frontend 的 packet 列表，不移走其容器；frontend 仍负责后续 Clear/析构。
此入口现由 scope guard 在正常及异常路径归还 native list，不把“同步 CPU 录制/提交”解释为 GPU 已完成。
其私有 `ProcessCommandsForImmediateRecording` 在整个 packet 遍历期间持有 frontend MutationScope，
防止另一线程 Clear 或修改正在被同步 recorder 借用的 packets；公开 GetCommands 仍是由调用方维护有效期的借用接口。

## Decision Log / Implemented Changes

- 不禁止移出旧 packets 后继续录制。`TakeCommands` 同时清除 frontend 的 last-draw 缓存，防止继续修改移交出去的 packet。
- 所有 frontend mutation wrappers 使用 Debug RAII atomic_flag 检测重叠操作，包括 Clear、Take、viewport 与 FrameDebugger metadata。
  不绑定固定线程 ID，允许无重叠的线程移交；Release guard 不执行原子操作。
- `Job::OnComplete` 在发布 promise 前清理 `_function`，使 WaitHandle ready 包含该任务捕获的释放。
  Worker 先等全批 jobs，再调用新增 `WaitHandle::Get()` 传播录制异常；清理 guard 只等待，不消费异常结果。
- `RecordingBatchGuard` 先 join jobs，再归还 native lists；同步即时录制复用该 guard。
- native `ReleaseTrackedResources` 整体检查 IsReady；CancelRecording 只清理未进入提交的录制。
- native `AdoptTempRTLeases` 显式接手 leases，首组 swap，不新增分配；批次 append 失败保留源 group 的 leases 供取消。
  提交后及未提交取消时归还 pool lease；归还 lease 不等于释放尚被 GPU 使用的 native 引用。
- 全部 native lists 先登记已知 Fence，再运行 postsubmit callbacks。单个回调抛异常时仍执行其余 callbacks，最后重抛首异常；
  这种已知 Fence 的 callback 错误不伪装成执行后未能 signal 的 queue 故障。
- BufferReadback 后台任务捕获 Fence COM 强引用，避免任务执行时再解引用 Context 的 `this`。
- FrameDebugger 失败录制不再依赖 fixture 手工 Finalize。批次 guard 在异常展开时先 join jobs、清理相关 native writer 指针，
  再取消 session；RunAsync catch 和 Stop 的 join 后清理覆盖其余退出路径。
  使用原有 `CancelCapture` 接口 exchange 并析构 session，明确 active 取消前必须 join recorders；不增加平行 Abort 接口。
  自动取消仅针对 armed/active capture，保留无关错误或空闲 Stop 之前已经 Ready 的 capture；失败 metadata 不发布为 Ready。

## Cancellation / Stop / Shutdown

`GpuCommandWorker::Stop` 请求停止、唤醒并 join render worker，随后清空 queued groups。
运行中的 record jobs 必须先完成，再取消它们对应的 native recording；未提交取消不调用 MarkSubmitted。
Worker 析构及 Context Destroy 均调用 Stop，单线程模式也清理未消费的队列。

RunAsync 捕获录制/提交异常后记录错误、设置停止、`Application::RequestExit` 并 `NotifyMain`。
`NotifyMain` 设置 `_render_finished`，解除主线程的 WaitForRender；退出路径再 Stop/join，不让异常逃出 std::thread。

`GraphicsContext::FinalizeGlobalContext` 的实际顺序为：

```text
Stop/join Worker → WaitForGpu → frontend pool ReleaseAll
→ ImGui/constant/PSO 清理 → native pool Shutdown → frontend pool Shutdown
→ FrameResourceManager Shutdown → CommandPool Shutdown → RT pool / Context 销毁
```

独立 frontend、job group 和回调 owner 必须在依赖池关闭前归还其内容；不支持携带旧 packet 指针跨 CommandPool Shutdown/Init。
CommandPool 的 shutdown fallback 销毁不替代正确 owner 顺序；活跃 packet 诊断应作为检查输入，而不是正常依赖。

## Capture / Frame-slot Constraints / Non-goals

- `RecordNativeCallback` 仅值拥有 std::function；捕获裸指针或引用不会自动延长被引用对象生命期。
  禁止捕获会在录制前失效的栈引用；任意 lambda 的捕获安全无法通过通用静态检查证明。
- `RunPostSubmitCallbacks(fence)` 表示已经提交，不表示 GPU 完成。需要读回或释放 GPU 使用数据的任务必须继续等待该 Fence。
  texture readback 已值捕获 Fence、readback buffer 与布局；buffer readback 本阶段按相同方式保留 Fence。
- `MaterialDrawState::_bindings` 保存 frame allocator 中 entries 的借用指针，非独立堆副本；
  `DispatchBindingSnapshot` 自身使用固定数组值存储，但其中 BufferDataVersion 的上传地址仍属于 frame slot。
  packet 析构正确，不等于这些借用数据可以跨任意帧槽复用。
- `RenderPipeline::Render` 在需要时先 WaitForRender，再 `FrameResourceManager::NewFrame`；后者记录旧槽最后提交 Fence，
  等待目标槽 Fence 完成后才重置 frame allocator 与上传缓冲区。
  调用方必须在这个帧协议内完成 packet 消费与提交，不能无限期保存或重放借用旧 frame slot 的 packets/snapshots。
- `JobGroup::Done` 仍先于 OnComplete；本阶段没有改变 JobGroup::Wait 的保证。
  不将 WaitHandle 的“捕获释放后 ready”扩大宣称为所有 JobGroup、continuation 或通用 background 工作都已结束。
- 不加入第二后端、全新调度器、lambda 捕获分析或平行资源 owner 系统。

## Validation / Current Milestone / Progress

当前仅 M4。构建、CMD 生命周期/Worker/Fence/异常/lease/并发检测、单线程与并行结果、Resize 和运行回归的实际命令及结果统一写入
`progress.md` 与 F 盘任务证据；本附件只记录源码事实与实现决策，不预写测试 PASS 或阶段 PASSED。

## Known Follow-ups / Outcomes / Resume Protocol

性能比较遵循 README D036，保留实测失败和环境限制；正确性问题不因性能延期而自动接受。
旧 OIDN shutdown、FrameDebugger 与真实运行路径须以对应运行证据判断，不以本附件代替验收。
恢复时读取 README → progress → 当前 M4 文件；需要核对所有权时再读取本附件及上述源码，不进入 M5。
