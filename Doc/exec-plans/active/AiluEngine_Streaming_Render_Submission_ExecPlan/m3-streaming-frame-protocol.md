# M3 — Streaming CommandGroup & Frame Protocol

> 前置：M2 PASSED。首次正式启用同帧流式生产消费。不得提前进入跨帧前端并行。
> 最新状态（2026-12-06）：功能证据保留；同机冻结M1整版对照确认Debug性能REGRESSION，M3性能未放行、M4未开始。内部消费开关NO_CLEAR_CHANGE不代表相对旧版无回退，见本文末尾历史对照。

> 2026-12-07 最新：用户授权后的 Gizmo UI式动态几何复用完成，Debug/Develop 构建及 normal/GBV 原生回归 PASS。Develop 修复前/后 4K P50 -28.51%、Empty -66.06%、16K NO_CLEAR_CHANGE；native allocation 稳定、屏幕轴图像 PASS_WITH_TEMPORAL_BASELINE。限定证据见 progress 最新记录与 `F:/AiluEngine/TestArtifacts/GizmoDynamicGeometry_20261207_01/RESULT.md`；M3 整体仍 PARTIAL，M4 未开始。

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

- 2026-12-05 修复契约：显式 `Application::SetMultiThreadRendering(false)` 同步 drain sealed generation 或取消未 Seal 帧并 join，供 Dock/teardown 使用；配置请求经 `RequestMultiThreadRendering` 在帧末应用。Pause 作用域内再次 Flush 不扩大已排空的 sequence 前缀；单线程 owner 在活动帧 admission 达 256 groups 时锁外排空前缀，terminal 仍等 Seal。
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

- [x] M3-01～06 在 2026-12-05 下述受测功能/正确性范围通过；未发现未解决的资源并发、安全发布、顺序或生命周期问题；冷启动失败另列。
- [x] 同帧实际录制重叠、Seal 前真实提交已证明；2026-12-06 同采样强度 Debug A/B 可对照，三组均无明确整帧变化。此为限定条件的诊断，不是 Release 收益认证。
- [x] WaitForRender 和 FrameSlot Fence 保留；没有引入第二 CPU 渲染帧并行、额外 RHIThread 或默认强制 WaitForGpu。
- [x] 更新 progress、frame protocol 架构文档与测试证据。尚无实测收益结论，性能门禁仍保留，M4 NOT STARTED。

## 2026-12-04 implementation record — verification pending

实现先位于隔离 worktree `F:\AiluEngine\Worktrees\streaming-render-m3`（基线 `c1d7e972`），现已集中三方合入含 VFX 的主干 `974fa4a2` 工作区，未提交。此前一次 build-debug 因 F 盘空间不足失败；用户随后要求“合并完先不编译”，后续构建与运行验证停止。本记录只说明当前源码，不代表运行通过。

当前源码包含：

- `GraphicsContext` / `GpuCommandWorker` 显式 Begin、Seal、Wait 和 frame-generation Complete 协议。`RenderPipeline` 在上一帧安全点、retirement/resize、FrameResource 新槽及 Setup 后 Begin；UI-only 路径具备对应 Begin。Application 在 `_after_update` 后 Seal。
- 异步 Worker 从 Begin 后持续消费；terminal 可让之前缀先提交，但 terminal 操作停驻在 Seal 之后。完成通知按 generation 等待。直接 context 测试保留旧 terminal/notification 生命周期兼容。
- Immediate pause 以 sequence 为界推进 Worker，join 录制并释放 pump/Registry `ReadScope` 后确认暂停，再交 Main 独占操作；terminal 已入队时 pause 不越过 terminal。active frame 的 Registry retire 延后至安全帧边界，native 资源仍按真实提交 fence 退休。
- admission credits 覆盖 ingress、本地待处理组、合批和 ready-but-blocked 录制批次。活动帧 high/low watermark 为 256/128 groups；prelude capacity 为 4096 groups。Main 安全点可背压，后台/Job producer 超限明确失败/重试，不静默丢命令。terminal、Seal、Stop 和 failure 通知绕过普通容量限制。
- native command-list outstanding 有界为 128；容量耗尽时根据实际 GPU fence throttle，在队列/资源锁外等待。GPU fence 完成仍独立于 CPU frame Complete。
- Editor submission-profile capture 暂存 Main 样本，并按 `GraphicsContext` frame id 与 `RenderingStates::DisplayData()` 的 CPU-complete snapshot 配对；实际归属来自发布快照，不以 Main id 偏移推算。

待完成项：

- 源码 diff 审查、合入，以及至少一次 `cmake --build --preset build-debug`。
- M3-01 真实 GPU submit gate、terminal-before-Seal 和 A/B readback oracle；M3-02 sequence/producer/帧归属；M3-04 restart/resize/Dock/UI-only/offscreen/单双线程/Jobs；M3-05 shader/resource/capture/readback/preview；M3-06 背压、长尾 job、慢 GPU、stop/exception。
- M3-03 实际 Editor 稳定帧的同 frame id frontend/backend 有效录制重叠、Seal 前真实提交及 Tracy/PIX 原始证据。
- 完成关键画面/数值检查，更新本文件及 `progress.md` 的逐项结果。

当前静态头边界、命令包覆盖、diff whitespace 检查 PASS；历史两次构建失败（磁盘空间不足、profiling 误取上下文）保留。profiling 已修正为 `data._frame._frame_index`，最新 `build-debug-incremental-02.log` **PASS / Exit0**。本轮仅修复和编译；M3-01～06、CPU/RHI/GBV、真实 Editor/PIX/Tracy 和图像/数值分析全部 **NOT RUN**；M3 **未通过验收**。

## 2026-12-05 repair and acceptance record

本节取代上节历史“未运行”的当前状态；原记录保留。结论：**功能/正确性 PASS；M3 整体 PARTIAL，正式性能 A/B USER-DEFERRED；M4 NOT STARTED**。
证据根目录 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_M3_20261205_fix01/`，索引 `acceptance-summary.json` / `RESULT.md`。
最终 Engine SHA256 `9d4c76b7648c09b5f3b9d89435609d33996c1e6b73b8082571de48c2f8c92d39`，Debug 构建 `build-debug-final` Exit0；cpu04 五项、restart-final 200轮、14组真实RHI全部PASS。

| ID | 最终结果与范围 | 原始证据（相对根目录） |
|---|---|---|
| M3-01 | PASS：normal/GBV 中受控 gate 证明 A 在 B 生成及 Seal 前真实提交；A/B fence69/70、terminal71，readback正确，CPU Complete 与GPU完成独立 | `rhi-CMD-STREAMING/streaming-frame.json`、对应GBV目录、`rhi-results.json` |
| M3-02 | PASS：乱序录制只提交连续前缀；terminal后资源prelude下一Begin才录制，真实fence73/读回正确；Pause作用域内nested Immediate没有消费deferred，Immediate75/deferred76 | cpu04 Worker日志、`rhi-CMD-STREAMING*/`、`rhi-CMD-FLUSH*/` |
| M3-03 | PASS（重叠/流式行为）：4k Editor async frame180～479连续300样本，同frame有效重叠300/300、中位38.6452ms，Seal前提交300/300；同步负对照0，Jobs-off异步300/300。WaitForRender中位26.21975ms；保留Tracy/Profiler/PIX原始数据。正式收益A/B未通过 | `editor-async/editor.tracy`、`profile.csv`、`profile.submission.csv`、`overlap-analysis.json`、`editor-sync/`、`editor-jobs-off/`、`editor-async/timing/queue-analysis.json` |
| M3-04 | PASS（受测生命周期）：真实Editor三模式各300样本、Dock创建/resize/关闭后继续帧并正常退出；24项offscreen；Dark/Light UI-only各90帧原生抓帧；restart200轮及sealed stop/unsealed cancel/config request断言，无phantom/double terminal。RHI Debug/GBV errors0 | `editor-async/native-lifecycle-*.json`、三模式`run.json`、`batch02-results.json`前三项、`ui-only-results.json`、`restart-final.log` |
| M3-05 | PASS（受测资源/捕获）：production ShaderUpdate queue async/sync × Jobs on/off四种红→蓝像素；动态VB/IB/RT、descriptor owner、readback/preview/capture pending/scene/graph capture通过。实际Editor GPU与双窗口GPU捕获均真实replay Exit0 | `reload03-results.json`、对应PNG/report；`rhi-BUFFER-DYNAMIC/`、`rhi-GEOMETRY-VERSIONS-gbv/`、offscreen reports、`editor-async/gpu-replay/`、`rhi-PIX-MULTIWINDOW/replay/` |
| M3-06 | PASS：1025-group同步Jobs on/off不丢/不重/顺序不变；256/128 admission、4096 prelude、长尾gate、stop/exception、stopped waiter及恢复；真实GPU gate下128 native lists封顶、容量拒绝，fence完成后正常推进 | `cpu04-GpuCommandWorkerSmoke.log`、`rhi-FRAME-POOL/`、`rhi-CMD-STREAMING*/` |

修复落点：Application 显式 Set 保证同步 stop，配置 Request 才延迟；Flush 在 Pause 内保持已确认的固定前缀；同步 owner 满256 groups时锁外推进前缀。完整 smoke 另暴露 Stop 后 producer rejection 和旧failure阻断恢复，已修复并由最终CPU/RHI/Editor cohort覆盖；取消的 generation 不伪装完成。

重叠分析保守排除包含 native pump/submit/record/shader compile 的整个 frontend pass，扣除 Wait/Join/Sleep/Backpressure 后按同frame、异线程求交。同步负对照最初被GizmoPass代跑native污染的分析文件保留为initial，最终同步0。三模式draws8064/entity4003/SceneView768×384一致，但采样强度不同，不作正式性能A/B，也不以Debug时长判断收益。

PIX timing原始窗口5040.9734ms、目标Direct queue372 execution，区间并集74.69596ms/覆盖1.48178%、最大gap157.6776ms、73.7953 execution/s。此为所选队列执行区间，不是物理GPU利用率。ETW lost event/buffer=0；DroppedData Type3=8503含义未确定，GpuExecutionRange/CpuGpuExecutionMap为空，不声称完整逐draw硬件occupancy。GUI显示摘要后NullReferenceException、CLI不支持timing replay的原错误保留；数值来自只读原SQLite。

一次全新reload fixture在Begin/测试报告前超时，根因未确定；预热隔离fixture四模式PASS不覆盖冷启动稳定性。UI-only空Launcher.json产生recent-data警告，原生图像人工可读，仅覆盖渲染/生命周期。独立Player、可选DXR/OIDN/Streamline/FSR业务和完整Editor/Launcher输入矩阵未新增认证。初次错误scene fixture、CPU故障和build-fix-04测试占用DLL的copy失败全部保留；最终构建与修复后运行单独计PASS。

## 2026-12-06 Debug A/B diagnosis

用户恢复一次A/B性能诊断；本节取代先前“本轮诊断仍USER-DEFERRED”的状态。Debug诊断已完成；既有M3总状态不自动提升为无条件性能PASSED，M4未启动。
目录 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_AB_20261206_01/`；汇总 `RESULT.md`、`ab-report.json`、`ab-report.md`，原始证据 `manifest.json` / `runs/` / `diagnostic-*/`。

A为同一M3 scheduler延迟正常异步消费直到Seal；B为Begin后流式消费。两侧async/Jobs均on；不是M1/M2旧二进制比较。进程启动环境变量 `AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL=1` 启用A，默认关闭且不热切；ordered Pause和满容量前缀排空仍允许推进，保持Immediate与有界队列可完成性。对应diff与源码hash单独封存在 `diagnostic-control.diff` / `source-sha256.json`，后续M4收敛时复核临时开关。

Engine `c3eced66bf1e7421d6ba9ecfe7457dd5b73bc8e229ef28a9fc07842ca5781bf7`，Editor `f6d513b65937997ce4b3162d662177ea0a999fb0acfdc595a0d4030e3e8b2b01`。
`build-debug --target Editor GpuCommandWorkerSmoke RhiValidation` Exit0；两模式Worker smoke和两模式各8项真实offscreen/readback PASS。
三负载各A/B/B/A/A/B六进程，180warmup/300samples，共18进程/5400样本；固定scene/GUID/camera/config/Dock/hash、SceneView768×384、VSync off、隐藏窗口，关闭Debug layer/PIX/RDC/Tracy连接及重型Profiler。CPU idle与GPU mutex门禁有效，全部样本连续、PSO miss/skip0、退出0、前台观察0。一次启动前CPU门禁拒绝保留，恢复后只继续未启动项。

| 负载 | P50 A/B ms | B/A | P95 A/B ms | 结论 |
|---|---:|---:|---:|---|
| 4K mixed，8064 draws/4003 entities | 93.9115 / 93.7900 | -0.13% | 98.3798 / 104.0513 | NO_CLEAR_CHANGE |
| Baseline3D（原误标idle，并非EmptyEditor） | 13.5181 / 13.0430 | -3.51% | 14.5535 / 14.3274 | NO_CLEAR_CHANGE |
| 16K preparation，16003 entities/0 visible | 160.5421 / 160.8901 | +0.22% | 181.5454 / 181.3087 | NO_CLEAR_CHANGE |

取三次独立分位数的中位数，不混合900帧。沿用比较器的区间分离、delta超过重复range以及P50 5%/P95/P99 10%规则；保留全部慢帧（含4K B末轮P95 121.47753ms）。不是“相同性能”的等价性证明，而是当前噪声与阈值下未证明稳定变化。

机制变化明确：4K首提交33.6157→0.63645ms；recording sum约34.84→34.80ms，未减少主要原生工作。record batches5→19、native lists11→36、submits4→8、submit CPU wall1.4741→2.5127ms，碎化成本增加；ingress高水位19→5属于排队变化，不单独视为帧率收益。
独立diagnostic blocks（不混入性能矩阵）显示4K GizmoPass包含时间22.4299→18.912ms，B DynamicMotion/PickBuffer frontend约20.007/7.578ms、native约15.427/14.561ms；Gizmo VB非独占SetData路径可经PrepareLegacyMutation→FlushPendingCommands形成即时排空边界，限制后续前端与长组录制重叠。BatchedExecute包含时间1.941→4.538ms，同样支持碎化成本上升。
16K B的Application::Scenes约77.9778ms、RenderPrepare.Scene约51.833ms（含BuildPrimitives47.876ms），Worker WaitForMain79.9407ms、WaitForCommand64.333ms；主要时间在CPU侧更新/准备和首批命令可用之前，单纯提前消费队列不足以解决。包含作用域、worker工作和wait不可相加推导整帧CPU busy；本轮不是VS函数Self CPU采样或成对GPU hardware timing。

建议后续依次验证Gizmo动态backing按现有安全帧槽复用以减少Legacy flush、队列暂空时的批次形成/提交碎化、以及独立的Scene/BuildPrimitives CPU路径。需保留实际fence/ownership、序列及画面语义；本轮未实施这些优化。
Profiler raw保留301个frame_index（含末尾drain），每次300完成快照；原300断言分析失败日志保留，复用捕获重算，无重采或行过滤。当前HEAD已有两处未登记D3DShaderCompiler.h include导致公共边界检查FAIL，非本轮diff；19命令coverage和本轮diff-check PASS。Release/前台Player/GPU busy收益未验证，不能以本轮数字替代。

## 2026-12-06 historical M1/current comparison — REGRESSION

此前仅比较当前M3内的消费时机，无法回答相对M1是否退化。用户提出历史记录后，已复查本机原始CSV并用冻结旧程序重新执行同机对照，结论为**明确整版性能退化**；不唯一归因M3，M3性能不放行，M4未启动。

证据目录 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_Historical_20261206_01/`，索引 `RESULT.md` / `comparison.json` / `manifest.json`。
旧M1（M2/M3前dirty工作区）：Editor `8aca3d1e5c3a3fa0360f81088dead47a8ab677e9af6ba3e18fa628e5e66b10bb`、Engine `dbe31cd39a7562168660f4e6453eabfbe36e020441fbce50354e792467454092`，与2026-12-03原归档hash一致；当前为f6d513b6/c3eced66，无重编或binary patch。
同一旧scene/GUID、Engine/Editor输入、Dock、原shader ABI头及Engine资源，仅共同补入当前启动必需的两份VFX shader。测试scene无VFX组件。两侧因新插件/旧引擎加载兼容性失败统一关闭autoload，GPU独占保护下运行，finally已恢复原manifest字节/时间与SHA；不更换DLL。
每场景old/current/current/old/old/current六独立进程，180warmup/300samples，合计18进程5400有效样本。输入哈希、实际draw/entity、768×384、async/Jobs/VSync及PSO条件一致，前台观察0、退出0、runtime errors0；样本完整连续。

| 负载 | 旧M1 P50 ms | 当前P50 ms | 帧耗时变化 | 旧/当前P95 ms | 判定 |
|---|---:|---:|---:|---:|---|
| 4K，4003 entities/8064 scene draws/8155 total draws | 64.3838 | 94.4111 | +46.64% | 68.4073 / 100.1375 | P50/P95明确退化 |
| EmptyEditor，2 entities/0 scene draws/89 total draws | 6.6058 | 12.0279 | +82.08% | 7.2539 / 13.1037 | P50/P95明确退化 |
| 16K preparation，16003 entities/0 visible | 140.9821 | 159.3025 | +12.99% | 163.8872 / 179.0889 | P50明确退化，P95无明确变化 |

三独立分位数取中位数，不混池；判定沿用区间分离、delta超过重复range、P50>5%/P95/P99>10%规则。旧原始2700帧已重算；4K原记录64.0879ms与本次旧版64.3838ms接近。旧/当前包包含M2/M3和同期其他改动，不作纯M3因果归因，也不外推Release/GPU busy。

六份独立Profiler block采集各300完成快照、301个raw frame_index（含边界/drain），均正常退出。关键包含作用域：

| 负载 / block | 旧 / 当前 ms | 说明 |
|---|---:|---|
| 4K RenderGraph::Execute | 26.1948 / 53.1320 | Main前端执行/等待窗口明显扩大 |
| 4K Application::Render | 44.5154 / 73.0860 | RenderPrepare.Scene为11.0992/12.8010，Scenes为17.7798/18.3816，主要差距不是Scene更新 |
| Empty RenderGraph::Execute | 1.2960 / 6.1570 | 固定开销同样明显回退 |
| 16K RenderGraph::Execute | 1.4164 / 7.3051 | 即时排空/固定开销值得优先查 |
| 16K BuildPrimitives | 42.1315 / 47.9369 | CPU准备也有增量，Scenes为77.0923/77.8360 |

4K时间线中，异线程RecordCommandBatch与Main Application::Scenes阶段交集中位数15.7334→0ms，旧301/301有交集、新0/301；这是包含wait/help的阶段重叠，不是有效CPU busy、GPU利用率或可直接相加的净损失。结合M1在Seal后开始后端、当前Gizmo SetData慢路径可在Main里FlushPendingCommands，支持部分原有跨帧重叠被当前即时边界拉回Main前端的判断。当前GizmoPass包含时间约19.599ms；具体函数Self CPU与因果份额未测量。

应先查公共路径的即时排空、动态backing复用/owner与快照构造成本，再看批次碎化；提交CPU约1ms增加不能单独解释4K约30ms回退。修复不得直接取消必要的fence/ownership同步。本轮只诊断，不改生产性能实现。
前一轮误标idle的Baseline3D内部开关结果保留原数据与更正说明，不能用作EmptyEditor对照。本轮插件兼容性、缺VFX shader、资源副本漏Engine/Inc所致DXC/跳绘失败均拒收并保留；后续watchdog遇错误即停。最终只引用`runs-frozen/`，临时plugin manifest已恢复原SHA `5e75c5dfa9e57a30016569927f1d5971f8ae146444a0c79b8cf32cf7d1511204`。

## 2026-12-07 Develop baseline and VS CPU diagnosis — REGRESSION

依用户指定使用12月3日Develop基线：Engine /Od、Editor /O1、RelWithDebInfo/release CRT、Profiler OFF；不与Debug混比。当前Editor target重编Exit0，编译器/SDK/flags/优化级别与旧基线匹配，双方exe/dll/PDB冻结。旧09d9c9dd/09cc2b4c，当前cb40f5af/c0d8d5d8；tracked源码diff构建前后不变，本轮未改性能实现。
证据 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_Develop_VS_20261207_01/RESULT.md`。

| 负载 | 旧Develop复测P50 ms | 当前P50 ms | 变化 | 判定 |
|---|---:|---:|---:|---|
| 4K / 8064 scene draws | 17.7970 | 28.4977 | +60.13% | REGRESSION |
| EmptyEditor | 1.5479 | 4.4402 | +186.85% | REGRESSION |
| 16K / 0 visible | 59.8526 | 68.7503 | +14.87% | REGRESSION |

每场景old/current/current/old/old/current，三独立进程/侧，180预热+300采样；有效18进程5400帧。原scene/GUID、camera/config/Dock、768×384、async/Jobs/VSync及draw/entity匹配，PSO miss/skip0、正常退出0、runtime errors0、前台观察0；全部分位数和连续性独立重算。三P50均超过区间/range/5%门槛；4K/Empty P95退化、16K P95 NO_CLEAR_CHANGE。12月3日原基线只作单独参照，不混池。
LastWar 00:44:07启动使原16K末两轮及首份旧VS受干扰，当前VS首次准备被CPUidle拒绝未启动。用户退出后完整六次16K及两侧VS重采；最终用combined-manifest，不筛原组的有利子集。拒收证据和原矩阵保留；插件manifest原字节/mtime/SHA恢复，DLL未更换。

VS CPU：D:/VS2026 VSDiagnostics18.12.37801.2，两个GUID确认Running后各30秒采样，实际10ms、丢事件/缓冲0；两侧各3000完整轻量快照、退出0/error0。原始timestamp+TID栈覆盖5731/5760、4474/4500；Windows EXACT_SYMBOLS确认双方Engine/Editor私有PDB、GUID/DBI age匹配、SymPdb=3。旧Info age与DBI age差异保留，不强制改PE/PDB。仓库相邻行Stack关联误差在产物内校正，通用parser修复作为独立follow-up。

新工作证据：当前Gizmo::Submit→VertexBuffer::SetData→GpuResource::ApplySync→D3DContext::CreateResourceSync触发native backing/driver allocation和Immediate/descriptor清理；Gizmo inclusive1/5760→76/4500，SetData旧0/当前72个采样。Gizmo VB已是dynamic；源码非独占路径PrepareLegacyMutation会FlushPendingCommands并replacement/ApplySync。具体保活owner与精确等待份额尚未实测，不能取消必要同步或把CPU样本当墙钟。
4K native recording work sum8.5611→10.6615ms、submit CPU0.5252→0.8384ms、batches5→15、lists11→28、submits3→7；首提交7.0159→0.2817ms提前但整帧变慢。约0.313ms提交增量不足以单独解释10.701ms回退，工作和包含作用域不可相加。
Develop平均活跃CPU1.783→1.377核，受帧率与等待/并发共同影响；没有CSwitch/ReadyThread，不宣称精确wait原因。ECS hash、Material capture是共有热点，Develop不复现Debug STL锁主热点。首个隔离实验应验证Gizmo安全frame-slot/fence backing复用与创建/等待次数，其次查碎化重复状态工作；所有优化仍须同配置复测与必要正确性验证。

本轮只完成Develop构建、CPU帧时间、VS采样/私有符号/栈校正及配置恢复；没有重做本Develop完整RHI/GBV、图像/视觉、GPU hardware timing或Release收益验收，不唯一归因M3。M3性能未放行，M4 NOT STARTED。
