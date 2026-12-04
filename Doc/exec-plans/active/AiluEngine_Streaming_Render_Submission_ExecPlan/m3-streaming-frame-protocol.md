# M3 — Streaming CommandGroup & Frame Protocol

> 前置：M2 PASSED。首次正式启用同帧流式生产消费。不得提前进入跨帧前端并行。

## Purpose / Scope

使 Main 在生成后续 CommandGroup 时，通用 GpuCommandWorker 已消费、派发并行录制并提交合法前缀。保留下一帧 RenderPipeline 开头的 WaitForRender、现有 FrameSlot/Fence、资源安全退休点以及单 GPU queue。主要改动通用 GraphicsContext / Worker / Application / RenderPipeline 的交接时机，不再增加调度层级。

## Baseline / Relevant Files

阅读 M1/M2 的实际实现及 progress。重点检查 `Application::LogicLoop/PresentFrame/EndFrame/WaitForRender/WaitForPendingRenderFrame/SetMultiThreadRendering`、`RenderPipeline::Render/FrameCleanup`、UI-only 路径、GraphicsContext frame API、通用 Worker、新 Registry publication、DX12 Present/EndFrame/resize、FrameResourceManager、EngineRuntime 初始化和退出、ImageCapture/FrameDebugger。不要依赖旧 D3DContext worker 入口。

## T3.1 — 明确帧语义与生产边界

以下是必须满足的协议语义，不强制引入新枚举、独立 FrameContext 或新命令类型。建议用单一 owner 管理 frame id + 状态，复用现有 Present/EndFrame packet 及 completion 通知。

```text
Idle / Prelude → Begin → Producing → TerminalQueued → Sealed → Completing → Completed
                           │                         │
                           └─ ordered groups        └─ drain recording / terminal / cleanup
```

| 事件 | 谁执行 | 前置 / 效果 |
|---|---|---|
| Prelude | Main/已允许的后台 producer | 帧前资源命令进入 ingress，保留顺序；未 Begin 不能任意开启新的 native frame |
| Begin(frame_id) | Main owner | 上一帧 CPU Complete；帧槽安全复用、resize 安全点、retirement 与 capture frame 决策已完成；开始消费本帧 ingress |
| PushGroup | 已注册 producer | 发布资源及 owned packet 后，在 admission lock 下确定 sequence 与帧归属；普通组可立即被消费 |
| TerminalQueued | Main | 将本帧 Present 或 offscreen EndFrame marker 放入顺序流，冻结该 marker 所需 native preparation owner；禁止再次加入本帧普通绘制 |
| Seal(frame_id) | Main | 帧末生产协议结束；明确前后归属；唤醒 worker；允许执行 terminal 和完成步骤 |
| Complete(frame_id) | 唯一 backend owner | 本帧全部有效组 CPU 录制/提交，terminal 执行一次，cleanup/shader update/stats/capture 完成；发布完成通知 |

`FrameComplete` 不等于 GPU fence complete。用 frame id/sequence 的完成条件避免布尔通知跨帧错配；若沿用 `_main_finished/_render_finished`，必须有等价的 generation 防护。失败/退出另有显式状态，不把失败标为正常完成。不能仅因为 worker 被唤醒而 Sync/Present 或增加帧计数。

### Begin 的实际放置

正常路径的最小改动：保持 Main 逻辑更新与上一帧 backend 重叠；`RenderPipeline::Render()` 开头仍 WaitForRender，释放 retired Scene、执行安全退休；完成 pending resize 的帧间同步（确认无录制/正在使用旧 backbuffer 的前端），然后 `FrameResourceManager::NewFrame()`、必要的 Setup，准备好新帧全局 owner 后发出 Begin。若 Setup 会产生 group，作为本帧 prelude 保留，不丢弃。Begin 应早于主要 RenderGraph pass 的命令生成。不得在 slot/resize/preparation 尚未安全时启动本帧 reader。实际点由源码依赖核对，不强行把整段 Setup 移到 worker。

UI-only/offscreen/Player/验证工具均提供等价 Begin / Seal / Complete；不能假定存在 RenderPipeline、主窗口或 Game UI。CPU-only 不调用图形协议。保证单线程 RunSync 的 Begin/Seal 不会等待不存在的异步 worker，仍用同一调度核心；测试直接调用 context->Present/EndFrame 的现有入口，明确其 frame lifecycle 适配方式。

### Present 与 Seal 不能混为一谈

原路径 `PresentFrame()` 在 `_after_update_delegate.Invoke()` 之前，随后 `NotifyRender()`；当前 worker 到帧末才消费 terminal，terminal 之后入队的命令可能留到下一帧。新协议不能直接把 Present packet 当作本帧生产结束。

建议保持现有逻辑顺序：

1. `PresentFrame()` 将 terminal 入队/封存 descriptor preparation；它是当前帧绘制流的末尾。
2. terminal 到达队首但尚未 Seal 时，worker 可以完成、提交所有前序普通批次，**不得提前执行 native Present/EndFrame、TakePendingReleases、FrameCleanup 或递增 FrameCount**。
3. `_after_update_delegate` 执行完成后，`Application::EndFrame()` 发出 Seal；terminal 之后的允许的资源/后台命令显式归入下一帧 prelude（保持原相对顺序），而不是悄悄混入当前帧。禁止 terminal 后普通 frame draw（若已有合法调用点，先审计并明确放到其应属帧）；后台 producer 的归帧以 admission lock 的线性化时刻为准。
4. worker drain 当前帧前序、处理 terminal、shader update、回收安全点、发布 stats 与 Complete。Main 开始下一帧逻辑时允许下一帧 prelude 入队，但直到下一次 Begin 才录制其 frame-dependent 内容。

现有 `TakePendingReleases()` 从全局 pending 中取资源，必须在新协议下界定 release 所属帧/epoch，或证明终端退休集合仅包含当前帧 CPU 序列已不可能引用且未来未 admission 的资源；禁止把未来帧引用的资源绑定到更早的 fence。若资源在 terminal queued 与 Seal 之间释放，保守延后退休；正常下一帧仍能回收，shutdown 能彻底 drain。不能仅靠 frame counter 的时间推断 handle 最后使用。

若 `_after_update_delegate` 当前存在需要本帧立即提交的调用，不能等待 worker 完成仍未 Seal 的帧。使用 M2 sequence-based flush 或将有副作用操作按已审计契约安排在明确阶段；保持用户功能，记录偏离。

## T3.2 — 使用 M1 调度器持续消费

Async worker 改为 frame admission + event loop：

```text
wait until Begin or stop
while current frame active:
    receive newly admitted groups (do not consume next-frame prelude)
    form and dispatch batches within limits
    submit continuous ready prefix
    if terminal at head:
        drain previous jobs/submits
        if not sealed: wait for Seal or stop, without busy spin
        else: execute terminal once, finish/notify frame
    if no progress: wait for ingress/job completion/Seal/stop/deadline
```

- M1 的 RunSync/RunAsync 共用核心；仅 frame admission policy 区别。旧模式用于临时 A/B：封帧后开始消费，不保留复制版 scheduler。正常 streaming 在 Begin 后消费普通组；不要为每个 pass 触发一个 GPU 提交。
- 每个待派发 group 必须满足 M2 publication 和快照契约；遇到 upload/特殊边界仍先 drain 前序录制提交，再按其 CPU/native 语义执行。必要的 publication 不能回退为全 registry Sync（有 reader）。
- 确保 queue 暂空只代表 Main 还在生产，并非完成帧；只有已 Seal + 终端到达且所有当前帧工作已 drain 才能 Complete。
- 对 worker、job、queue、completion 使用统一事件世代/锁与条件变量，不依靠 sleep。Main frame slot 不得在 worker 仍使用时切换；FrameResourceManager 仍记录真实上帧提交 fence 后再安全复用。

## T3.3 — 背压与生产者安全

目标是有界待处理工作，而非不加区分地给整个 CommandGroup queue 上硬容量。

- M1 recording window 保留（默认 6 未提交/取消 batches，包括 ready-but-blocked），M3 对当前活动帧 ingress/pending 增加 high/low watermark，以 group 数或 packet bytes 为界。建议从可测峰值和原有 CommandPool 容量出发设默认值，记录具体参数。不得拆破完整 group；单个超大组允许独占超限并记录，而不是等待不可能满足的容量。
- Main 只在 active frame 已可被消费且无关键锁、不会被 worker 反向依赖的安全 push 点阻塞。前端 JobSystem worker、后台资源生产者不得在持资源锁、Main join 或后端必须依赖的情况下阻塞等待队列；对它们用明确的 deferred admission / 有界 staging / 返回可重试的提交结果等最小机制。禁止悄悄 drop 资源命令；若不支持某 producer 阻塞，明确能力、容量及失败传播。prelude 在 Begin 前不允许等待只能由 Begin 解锁的容量；必要时为 bootstrap/prelude 保留专用有界 staging 和受控 drain。
- 区分 CPU outstanding、已提交 GPU work、池 cached capacity 三种量。不得因 GPU fence 未完成不断新建 command list；沿用池 IsReady/FrameSlot 与 Swapchain backpressure，必要时设置明确的 recording resource 上界和安全 throttle（只等待可完成的实际 fence，绝不持 ingress lock/阻塞 producer 必需的资源锁）。按场景记录稳定高水位，避免人为限制导致死锁。
- terminal、Seal、Stop 与错误通知必须能突破普通 admission 背压，不得被满队列挡住。停止时唤醒全部生产/消费/Flush waiters。压力测试重点包括小 queue + 慢 Job + 延迟 GPU + async producer 的组合。

## T3.4 — Immediate、resize、restart、failure 生命周期

- 采用 M2 的 ordered flush，在 active frame 内不调用等待本帧 Complete 的 WaitForRender；保留必要的 main-thread affinity 和原生提交 fence 语义。验证资产预览、截图/readback、脚本/Editor 资源生成等实际路径。
- pending resize 只在已完成上一帧 CPU recording 后、前端捕获本帧 BackBuffer 前执行；不在消费中的半帧改变 swapchain。native resize 允许现有必要的 GPU wait；本任务不优化它。多窗口 Dock create/destroy、UI-only、offscreen 同样遵守。
- `SetMultiThreadRendering` 和 A/B config 只允许在 quiescent point 应用；stop 即使 worker 在 WaitBegin / WaitGroup / WaitJob / WaitSeal / Present wait，也要正确停止（GPU wait 本身不可随意中断，遵循 device failure/timeout 既有协议）。禁止 stop wake 形成 phantom frame，清理 stale flags/generation 后才 restart。
- 当前帧未 Seal 的 stop：禁止继续将半帧标完成或正常 Present；取消尚未提交的 groups，join recording，已提交 prefix 按真实 fence retire。已 Seal 的正常 shutdown 根据现有语义 drain，明确 abort 失败路径。所有 waiter 收到 stopped/failed；不能假 completion。尽量复用 M1 failure handling，不另写新错误系统。
- CPU/GPU frame stats、Capture Begin/Finalize 和 frame_count 绑定实际 frame id；避免首次 Begin 发生两次 capture 或 OffscreenEndFrame 与 worker 重复 Sync。捕获启用/暂停只能在安全帧界，使用 M2 owned metadata。

## T3.5 — Tracy/PIX 指标（只补缺少部分）

必须能以相同 `frame_id` 关联以下事件，不仅凭 zone 名和横向截图猜测：

| Zone / counter | 证据 |
|---|---|
| FrameBegin / FrameSeal / CPUComplete | 同帧边界及实际 frame ID，Main/Render 时间对齐 |
| GroupEnqueue / first consume / first record start / first submit | CPU 排队延迟、流式首次提交；真实 `ExecuteCommandLists`/actual fence |
| Frontend pass record / native RecordBatch | 同帧有效工作区间的交集（exclude wait/idle），而非整帧 zone 重叠 |
| Queue depth, pending cost/bytes, inflight record batches | 高水位、背压；ready-but-blocked 单列或可区分 |
| WaitBegin/WaitForWork/RecordJoin/ProducerBackpressure | CPU 调度停顿，保留已有 help job 统计 |
| RHI Submit / Present / WaitGPU / FrameSlotWait | 不把 GPU queue 空洞或 fence 等待算作 CPU recording |

用现有 FrameMark/Tracy、PIX 与 frame statistics 保存 raw trace 或可复查截图和 CSV。不要为了采样对每条 Draw 记录字符串日志、引入锁或强制同步。保留 capture 诊断开关，比较基线和 streaming 时使用相同采样强度。

## Validation / Acceptance Criteria

| ID | 验收 | 判定 |
|---|---|---|
| M3-01 | 受控真实 GPU fixture：Main push group A，然后通过 gate 暂停后续 group B 的生成；worker submit A，收到提交 ack 再释放 Main、push B/terminal/seal | A 在 Seal 前真实提交，A/B 结果符合顺序；不是仅提前唤醒/record；超时失败不假通过 |
| M3-02 | 受控乱序录制、upload、序列 flush、terminal 前后资源 producer | 不越序、帧归属正确、没有未发布 handle；after-update/prelude 不丢失或混到错误帧 |
| M3-03 | Editor 实际 CPU-bound 场景的 Tracy trace + PIX | 至少多个稳定帧有同一 frame_id 的 Frontend 有效 record 与 Backend native record 重叠；至少一合法 submit 发生于 Seal 前；记录 WaitForRender 与 GPU idle/throughput（GPU 证据缺失则明确） |
| M3-04 | Render Worker Restart、window resize/Dock/multiwindow、UI-only、offscreen、单线程/多线程、graphics jobs on/off | 现有功能正常；no phantom frame、no stale flag、no double Present；无 Debug/GBV error |
| M3-05 | 实际 shader/resource hot reload、Capture on/off、RT/Buffer 动态分配和释放、readback、即时预览 | 数值/关键画面正确，无 invalid handle/lifetime/capture 失效 |
| M3-06 | 有界队列压力、长尾 job、GPU 慢、stop while blocked/exception | 完成或明确失败；生产/消费 waiter 不死锁、无 unbounded growth、已提交 prefix 不提前回收 |

建议复用 `CMD-WORKER`、`CMD-RESIZE-STOP`、`CMD-POSTSUBMIT`、`DESC-WORKER`、`STATE-OVERLAY`、`FRAME-POOL`、`PIX-MULTIWINDOW` 与现有 Editor/Player/Offscreen 测试；针对 M3-01 增加真实提交 gate，针对帧归属添加明确 readback oracle，不仅跑 smoke。验证至少一次 build-debug；数值场景用 Debug/GBV，真实性能 trace 用相同低干扰配置。时间相关断言用 gate + bounded watchdog，非固定 sleep。

- [ ] M3-01～06 全部通过；无资源并发、安全发布、顺序或生命周期未解决项。
- [ ] Tracy 有同帧实际录制重叠，真实提交在 Seal 前发生；A/B 数据可对照。
- [ ] WaitForRender 和 FrameSlot Fence 保留；没有引入第二 CPU 渲染帧并行、额外 RHIThread 或默认强制 WaitForGpu。
- [ ] 更新 progress、frame protocol 架构文档与测试证据。若无实测收益但功能正确，记录原因，由 M4 判断是否启用默认方案，不跳过性能门禁。
