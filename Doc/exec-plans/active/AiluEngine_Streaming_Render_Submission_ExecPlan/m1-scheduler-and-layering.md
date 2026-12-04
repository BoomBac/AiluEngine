# M1 — Recording Batch Scheduler & Layering

> 前置：README 中的 Preflight；本阶段仍保留帧末 `WaitForMain()` 启动限制。通过后才进入 M2。

## Purpose / Scope

把通用 CPU 调度从 DX12 后端移出，构建一套可由同步驱动或独立 worker 驱动的批次调度核心。此阶段不允许前端仍在录制时后端消费同一帧，借此将调度错误与并发资源错误分离。

## Baseline / Relevant Files

重点阅读 `D3DContext.h/.cpp` 中 GpuCommandWorker、CommandGroup、SubmitParams、RecordingBatchGuard、RecordCommandGroup、RunAsync、RunSync、EndFrame、CreateResource、PresentFrameImpl、EndFrame、ProcessGpuCommand，以及 `D3DGraphicsServices.cpp`、`GraphicsContext.h/.cpp`、`CommandBuffer.h/.cpp`、`JobSystem.h/.cpp`、`D3DQueue.cpp` 和现有测试。先核对实际 checkout，不根据行号盲改。

## T1.1 — 分层及唯一 owner 迁移

按 README 的层次迁移，先保持原有行为，确保所有入口都迁移完再重构批次算法。

| 迁移至 Render / GraphicsContext 通用层 | 仍归 DX12 |
|---|---|
| CommandGroup/SubmitParams、命令所有权转移、排队与序号、CPU batching、JobSystem 派发、Wait/stop/complete、统计聚合 | Native command decoding (`ProcessGpuCommand`)、DX12 command-list/allocator 创建与记录、D3DQueue 状态 overlay/barrier/fence |
| `ExecuteCommandBuffer` 获取 frontend packet、普通资源创建命令提交入口（创建策略仍可由 backend 决定）、frame terminal 的通用顺序、shader update 队列与 frame cleanup 的调度 | `DescriptorRecording` 的建立、adopt/cancel/collect、D3D12 PIX/命名、native Present / resize / offscreen finalization、设备移除处理 |
| FrameDebugger writer/元数据解析中的通用逻辑（M2 处理元数据所有权） | native GPU marker / DRED breadcrumb、后端专属统计与验证 |

实现规则：

- `Render::GpuCommandWorker` 由 GraphicsContext 通用层唯一持有；初始化时确保 context、JobSystem、CommandPool、RHICommandBufferPool、descriptor manager 等依赖已经可用才消费。必要时提前构造空 worker 但延后启动；检查 bootstrap 中 CreateResource/Sync、ImGui、Asset 初始化。CPU-only 不创建图形 worker。
- 结束时先停止入口及 producer，按原有语义 drain 或 cancel 队列、join 所有录制任务，之后等待已提交 native work，再析构池、Descriptor、GraphicsContext；不可让 base 析构在 derived backend 销毁后才取消队列。重复关闭和失败初始化同样安全。
- 将 `_cmd_worker` 从 D3DContext 移除；不保留同名 DX12 proxy scheduler。`D3DGraphicsServices::CompileShaderAsync` 改走通用 shader 更新入口，原 frame-end 更新时机、对象 lifetime 与 PSO worker 独立性不变。若当前服务类型仍 backend-specific，使用最窄转发，不扩大整个 GraphicsServices 重构范围。
- `CommandGroup` 是 move-only RAII；沿用 `CommandPool::DeAlloc`、RT lease 转移、`CommandBuffer::TakeCommands/TakeRenderingStatesData`，不重新设计包格式。取消未录制/录制中/已录制未提交的组，必须分别释放正确 owner。已提交 descriptor/资源不能随组析构立即回收。
- **不能直接搬运现有 SubmitParams**：`Ref<DescriptorRecording>` 和 `CancelDescriptorPreparation()` 属于 DX12。将生产期 descriptor owner 的移交、adopt、cancel 放回 backend terminal/recording owner；通用 group 仅持有中立元数据。如果需要跨层 transport，使用单一窄的 move-only RAII terminal payload（可附着在已有 CommandPresent/CommandEndFrame，具体实现由 backend 私有持有并销毁），不在公共头暴露 DX12 类型，不引入每条命令的通用 any/visitor/回调系统。必须测试取消、移动、异步/同步两路径以及 descriptor 在 terminal 前后正确 pin 到实际 fence。不要用 `void*` + 无所有权回调解决问题。
- 复用 `GraphicsContext::ProcessGpuCommand`、`ExecuteRHICommandBuffers`、`RHICommandBufferPool`、`RecordingContext()` 等现有接口。若 `BeginRecordingGroup`、RT lease adopt、后端异常或 terminal 操作确实缺少通用契约，可在 GraphicsContext/RHICommandBuffer 增加极少量语义明确的 hook；统计新接口的用途，避免为了第二后端提前抽象所有 native 操作。Group 级 hook 优于每 GfxCommand 增加派发层。
- Present/EndFrame 当前在 `ProcessGpuCommand` 内触发提交/Present；显式区分普通录制批次与 terminal 路径，不依靠重复调用 Submit 后被 IsExecuted 吞掉来保证正确。terminal 只执行一次；保留多窗口 Present、offscreen、frame_count、retire callback、GPU timer、capture finalize、FrameCleanup 与 shader update 的时序；M3 才调整 seal 边界。
- `RecordCommandGroup()` 进入通用层后只进行 group 准备、capture writer、统计和逐 packet 调用现有 decoder。`D3DCommandBuffer::BeginRecordingGroup` 等 native 细节通过窄 hook 承接；不让 Render 层读取 native list。

### 接口草图（不是强制签名）

```cpp
namespace Ailu::Render
{
    struct SubmitParams
    {
        String _name;
        bool _is_end_frame = false;
        bool _is_render_graph_pass = false;
        Vector<RTHandle> _released_temp_rts;
        CommandRenderingStatesData _rendering_states_data;
        // Capture metadata: preserve behavior in M1; convert to owned snapshot in M2.
    };

    class GpuCommandWorker
    {
    public:
        explicit GpuCommandWorker(GraphicsContext &context);
        ~GpuCommandWorker();
        void Push(Vector<GfxCommand *> &&commands, SubmitParams &&params);
        void Start();
        void Stop();
        void RunSync();
    private:
        bool ConsumeGroups();
        bool DispatchRecording();
        bool SubmitReadyBatches();
        void DrainRecording();
        void WaitForWork();
    };
}
```

保留原 `GraphicsContext` 业务入口；该草图不完整，禁止直接复制后让后端 token/临时 RT/capture 丢失。新增 cpp 纳入 CMake 正常源文件列表；更新依赖与 include，检查 `AILU_ENABLE_FRAME_DEBUGGER` on/off 分支。`RenderWorkerRestartRegression.py` 当前通过源码提取 D3DContext.cpp 的 RunAsync；迁移后应更新定位或改用真实公共调度测试，不删除测试以绕过门禁。

## T1.2 — 唤醒、队列与序号

当前 `Push()` 先 atomic fetch_add 再队列 Push，多 producer 下顺序可能反转；`ParallelQueue` 自带 mutex/CV，而 worker 另有 CV 与 mutex，谓词和入队不在同一同步协议下。

最简方案：直接让 worker 使用一个 mutex + CV 保护 ingress deque、stop/事件世代及序号分配；或复用 `ParallelQueue` 并扩展其等待/close 协议，使队列发布和等待原子化。不要继续维护两个不关联的等待谓词。统一 admission lock 为序号分配与 push 的线性化点；记录 push 失败时所有权处置，不能留下无法越过的 sequence hole。

Job 完成通知也必须可唤醒调度器。现有 `WaitHandle::IsReady()` 适合非阻塞检查，`Get()` 一次性读取成功/异常；不能把 callable 内部最后一句的通知当作 ready，因为 `Job::OnComplete()` 在清除 callable captures 后才 set promise。优先利用现有 continuation/completion 机制；若需新增 JobSystem 可选完成通知，仅在 promise 发布后触发、捕获独立的 wake state 而非已释放 batch/worker raw pointer，并验证 stop 后无晚到 callback。等待条件为新 ingress、完成事件、stop、到期的有界提交期限；事件世代在同一 mutex 下更新，禁止 busy polling。不要为每个 Job 创建额外线程或定时器。

`RunSync` 不启动 worker，只由调用线程驱动同一个 pump，并可在无进展时使用现有 JobSystem wait/help；`RunAsync` 是线程/等待薄壳。二者不可同时消费同一 stream。M1 保留当前 Application 的帧末通知，测试单线程 + jobs on/off、异步 + jobs on/off。

## T1.3 — 动态批次形成

复用现有 EstimateRecordCost 权重，不引入自适应预测器。默认初值（待 M4 实测调整，不是硬性验收数值）：

```cpp
constexpr u32 kTargetBatchCost = 1024u;
constexpr u32 kMaxGroupsPerBatch = 8u;
constexpr u32 kMaxRecordingBatches = 6u;
```

顺序消费普通 CommandGroup，连续组累积至阈值、数量上限、临时队列空且有 recording capacity、显式 flush、特殊边界或 frame end 时封批。单个重组允许超过 target，不拆 `CommandGroup` 内有状态的命令序列。对 pending cost 使用足够宽的类型，避免大场景溢出；成本/命令数统计尽量一次扫描，后端保留 per-list 内部 state 的原有 reset/继承语义。

- 每批持有其顺序范围、独立 RHICommandBuffer 与 WaitHandle。限制**已派发且尚未提交/取消**的 batch 数（包括已录制但被前序阻塞的批次），不能只限制 active jobs；无容量时停止 dequeue/push recording，先推进队首。
- 保留 upload 边界：先完成并提交前序 batch，再串行录制和提交 upload 组；后续组才可读取其 CPU/native 发布状态。不加全 GPU idle。
- 审计 `CommandCustom`/`RecordNativeCallback`、SDK interop wait/signal、Destroy、BuildAS/update、GPU timer、readback、native submit callback：默认保持原顺序；只有确有 CPU 副作用/独立 submission 需求才增加专属边界分类。外部 fence wait/signal 不得被合批移动到不正确的列表前后。不能仅靠 enum 名称判断安全。
- 关闭 Graphics Jobs 时由唯一 owner 顺序录制与提交，保持原语义；仍复用相同 ingress 和特殊边界。不要强制全部 workload 多线程。

M1 生产者在整帧结束前 worker 不消费，故**禁止在 M1 直接加会阻塞 producer 的硬 ingress 上限**（会死锁）。本阶段约束派发窗口、已录制未提交窗口及 list 创建策略；记录 ingress 峰值，由 M3 安全启用背压。

## T1.4 — 有序就绪前缀提交、异常与回收

```cpp
struct RecordingBatch
{
    u64 _first_sequence = 0u;
    u64 _last_sequence = 0u;
    Ref<RHICommandBuffer> _command_buffer;
    WaitHandle _record_job; // construct with actual handle; no fake default future
    u64 _estimated_cost = 0u;
};
```

维护按 ingress 顺序的 deque（或等价有界容器）。只有队首连续 ready 的 batch 可提交。先通过 `Get()` 检查结果、标记一次性消费，再合并该连续前缀提交到现有 RHIQueue；记录 actual fence，并向池归还已提交的 recording owner；GPU 完成前不能 Reset CommandAllocator 或释放资源。后继 ready 但前序未 ready 时只等待/继续受限派发，不越序。避免每个 list 都强制 Signal：合并已连续 ready 的 lists；在无进展、容量压力、边界或有界 coalescing deadline 时及时提交，具体参数 M4 调优。不要无限等待更多 ready batch。

M1 就会出现新的故障语义：旧模式等全部录制 Job 成功后提交整段；新模式可能已提交成功前缀，后续 job 才失败。**不承诺事务式整帧回滚**。发现任一录制失败应停止该帧及后续正常提交，停止 producer，join 所有 dispatched jobs（捕获对象释放之后），取消尚未提交 owners；保留已提交 prefix 的真实 fence 和 pins；禁止错误帧 Present/Complete 成功。若 native Execute 后 Signal 失败，复用 D3DQueue 的 unfenced execution pin/stop 机制，不伪造 fence、不得释放 in-flight owners。不要在 error path 持 queue mutex 等任务。通知主线程明确失败/退出，使 waiters 解除阻塞。

建议调度核心：

```text
while active:
    consume until next boundary or bounded window
    dispatch sealed batches while capacity
    harvest completion / exceptions
    submit contiguous successful prefix when eligible
    if boundary at head and previous work fully submitted: execute boundary once
    if terminal: finalize frame and return
    if no progress: wait for ingress/completion/stop/deadline
```

Frame cleanup 与 shader update 保持 terminal 完成后才发生；每帧序号/统计复位不触及下一帧已经入队的命令。

## T1.5 — Validation

优先构建最小 CPU 调度测试（用可控完成事件/fake recording callbacks，直接覆盖真实 scheduler 策略，不另写一套算法）。通过 latch/gate 控制乱序，禁止仅用 sleep 推测顺序。

| ID | 验收场景 | 判定 |
|---|---|---|
| M1-01 | Header/模块分层、正常启动/退出 | 通用 Worker/Group 无 DX12 类型、唯一 owner；DX12 不再拥有 scheduler；Editor/Player/CPU-only 生命周期不回退 |
| M1-02 | MPSC push、空队列等待、job completion、stop/restart | 序号与实际消费顺序一致；无丢唤醒、无 phantom frame；多轮重复通过 |
| M1-03 | Batch A ready/B blocked/C ready | A 能在 B 被释放前 submit，C 不越过 B；释放 B 后按序；记录真实执行序列 |
| M1-04 | 小/大 group、upload、terminal、jobs on/off | 无丢包/重复/顺序反转；窗口上限生效；terminal 恰执行一次 |
| M1-05 | 注入录制异常、submit 前/后失败、stop 中在途 job | join/cancel/retire 正确；已提交 prefix 保留，不继续 Present；无伪完成 |
| M1-06 | 实际 DX12 numeric GPU oracle | 运行 CMD-WORKER、CMD-POSTSUBMIT、STATE-OVERLAY、DESC-WORKER、STATE-SUBMIT-FAILURE；可用时对关键项加 GBV，零新 error/corruption、GPU 结果正确 |
| M1-07 | A/B performance | 保持 WaitForMain，同配置对高 DrawCall 或受控长尾场景，首 submit latency 降低；总 frame time/submit/list/memory 记录；小场景无明显回退 |

现有 RhiValidation 调用形式（实际目标路径按构建产物查找，每个输出目录必须 fresh）：

```text
cmake --build --preset build-debug
RhiValidation.exe --case CMD-WORKER --output <fresh_dir> --iterations 12
RhiValidation.exe --case STATE-OVERLAY --output <fresh_dir> --iterations 12
```

其余 case 同理，以 checkout 的参数和验证要求为准。更新 `RenderWorkerRestartRegression.py` 对迁移后实现的测试。性能 A/B 至少保留 baseline、M1 同配置结果与调度 zone；受控 M1-03 证明顺序/提前提交，不能拿它当真实场景 FPS 收益。

## Acceptance Criteria

- [x] 所有 M1-01～06 验证通过（`GpuCommandWorkerSmoke`、`GfxCommandLifetimeSmoke`、`RenderWorkerRestartRegression` 200 cycles、`CheckRhiPublicHeaders --compile` 17/17、`RhiValidation` 6 项常规 + 3 项 GBV 均 `errors=0`）；M1-07 完整重型场景 benchmark 按前序“无需基线量化”指示跳过，已记录受控 `CMD-WORKER` 12-iter 指标（`parallel p50=1.3408ms / p95=2.293ms` vs `serial p50=1.1826ms / p95=2.8012ms`）。
- [x] Worker 和 Group 上移为真正的通用设施，RunSync/RunAsync 共用调度核心；无第二 owner、无 DX12 依赖泄漏。
- [x] 队首完成可提前提交（`RunAsync` 流式前缀提交 + `GpuCommandWorkerSmoke` M1-03 已验证）；实际 GPU 顺序/descriptor/临时 RT/retire 语义不变。
- [x] 已派发未提交批次数有明确上限（`kMaxRecordingBatches=6`、`kMaxGroupsPerBatch=8`、`kTargetBatchCost=1024`）；`CMD-RESIZE-STOP`/`DESC-WORKER`/`GpuCommandWorkerSmoke` 压力测试均通过且未新增 GPU idle。
- [x] 仍保留现有帧末启动、下一帧等待（`WaitForWorkerFrameStart`）；未开启前后端同帧并发。
- [x] 更新 progress、架构文档的当前事实、测试证据与 M2 下一步。
