# M3 — Unified Asset Load Pipeline & Single-flight

> 前置：M2 PASS。只引入满足现有资产加载需求的调度，不实现通用任务系统。

## Purpose / Scope / Non-goals

首次、同步、异步、热重载、重导入统一请求/候选/提交。按 canonical owner GUID 去重；实际 IO/CPU prepare 在后台；CPU/GPU integrate 和发布遵循已确认 owner/RHI 协议。首版不创建专用 upload queue、无 Future/通用 DAG、无多变体同 GUID 缓存。

## Baseline / Relevant Files

M0 handler/thread 矩阵、M2 commit；AssetCommon/Handlers、AssetRegistry、ResourceMgr/AssetSystem、TaskGroup、Application resource tick、BuildAssetGraph、GraphicsContext/FrameSlot/上传、EngineRuntime shutdown。必要时读现有 RHI/threading 文档。

## Architecture Constraints / Target Outcome

M2 ownership/metadata/commit/GUID/alias/serialization contracts remain authoritative. One ResourceMgr-owned coordinator, immutable worker inputs, owner integration/publication and existing GPU queue/fence protocol. No new global service/current cache/pins/eviction. The outcome is the six independently checked criteria below; concrete current interfaces are in m3-interface-contract.md.

## Design / Implementation

### 1. 最小请求结构与 API

```cpp
enum class EAssetLoadState : u8 { kUnloaded, kQueued, kLoading, kReady, kReloading, kFailed };
struct AssetLoadOptions
{
    i32 _priority = 0;
};
struct AssetLoadTicket
{
    Guid _guid;
    u64 _request_id = 0u;
};
```

目标 public runtime API（M4 后 Load/Acquire 返回 AssetRef）：`Find`/`Query` metadata、`GetHandle<T>` non-owning、`Acquire<T>(guid, options)` nonblocking request+pin、`Load<T>(guid)` owner-only blocking startup/明确调用、`LoadAsync<T>` 若保留只作 Acquire+完成通知的薄入口（不引入 Future）。本阶段先用明确 `AssetLoadTicket` 与查询/完成队列表示加载请求；临时同步返回 Ref 由 M4 迁移。Request id 标识等待者；group load generation 标识本次候选；mount epoch 与 slot generation 单独记录。URI overload 只解析 canonical GUID 后转发。不要通过 `Load` 传不同 ImportSetting 暗中切换同 GUID 的含义；使用 document settings，修改 settings 属于 authoring reimport。

### 2. Single-flight owner coordinator

owner thread 维护 `{canonical owner guid -> InFlightLoad}`，内容：记录 snapshot、request generation/slot generation/mount epoch、reason、priority、waiter IDs、依赖计划、状态、candidate/错误。相同 GUID/alias/child 请求合并到一个 owner task，优先级取最高需求（同级稳定 FIFO/request id）；已 Ready 且不要求 reload 立即返回当前版本，类型不匹配即失败（包括 cache hit）。

- 任一等待者 cancel 不取消其他等待者；所有等待者和 M4 pin 均消失才可以取消待运行任务。正在执行的 CPU IO 可完成，但过期结果丢弃，不 publish；取消不是强杀线程。新请求可 join 仍有效 task，否则产生新 generation。
- Reload/Reimport 时保留已发布旧版本，明确新的 requested generation；同一 owner 最多一个物理候选任务同时执行，新更新 coalesce 为下一次，旧任务结束校验失败后才发新任务。过期结果不得覆盖新版本，不能让旧 completion 复活已卸载/删除/重挂载的资产。
- Ready/Reloading 均可 Resolve last-known-good；首次失败为 Failed；reload 失败恢复 Ready，保留旧 revision 并记录 error；普通 Acquire 不无限每帧 retry，重试需明确调用或新的源文件事件。

### 3. Required 依赖与调度

M1 typed reference extraction 扩展到全部实际 handler，沿用 BuildGraph origin 诊断。对每个资产文档得到实际准备所需的 `Required` 边（例如 Material shader 与已绑定纹理、Mesh 所需 embedded 数据）；`OnDemand` 仍可进入 package closure，但不加入当前准备计划（例如未使用的动画 state）。build-only 边不要求 runtime payload。不要从 header 推断所有 deps 完整，也不要把 entity GUID 当 asset。

加载计划：owner 从元数据/typed document 获取 direct references；在 owner coordinator 用显式 DFS visiting/done 或迭代等价方式解析 canonical group Required closure，去重，检测循环并输出 GUID/origin 链；忽略同一 owner group 的内部合法关联但不能忽略真正依赖循环。先发叶节点，再由完成事件推进等待依赖的父节点。只需 dependency counter / queue，不做通用 DAG。没有准备完成的 Required 依赖不允许发布父对象；OnDemand 不等待、不预加载。缺失 Required 失败明确；只有当前资产语义已有默认 fallback 才能走该 fallback，并记录诊断，不擅自改变视觉结果。

Handler 接收已解析的 `AssetLoadContext`（记录快照、准备数据、read-only dependency snapshots、storage/artifact path）；严禁在 worker 中递归调用阻塞 `AssetSystem::Load` 或等待同线程池中的任务。必要的依赖发现通过 prepare 结果返回 owner 扩展计划，而非 handler mutate registry。旧依赖加载调用必须迁移。

### 4. Prepare / Integrate / Commit

```
Owner Request -> queue (bounded concurrency)
  -> worker: read file / decode / DDC read or allowed CPU import -> prepared data / error
  -> owner: validate ticket + resolve required snapshots -> integrate/create runtime object
  -> existing graphics upload/submission protocol -> usable readiness
  -> M2 CommitCandidate -> notify owner waiters
```

复用 TaskGroup/ThreadPool 与完成队列，worker 输入值类型、无 Scene/Editor/Registry write、无长持全局锁。对 Mesh 和 Texture 至少将真实磁盘读取、解码/artifact hydration 的 CPU 部分移到 worker；不能把同步 Load 放进 owner queue 后宣称完成 async。Shader/其他无法安全拆分的工作先由 owner integrate，并将超预算及实际原因可观测；M0 无法确认的路径报告 blocker，不自行造 GPU scheduler。GPU owner/上传协议按已有 GraphicsContext；发布前保证后续 render read 与 copy 已有正确排序/等待；CPU-ready 不等于 GPU-usable。不要每资产 WaitForGPU；不得等待尚未提交的本帧 fence。

每帧 owner tick 消费完成队列，限制 `_max_concurrent_loads`（默认 8）、integration 时间软预算（默认 1 ms，允许单件不可抢占超限记录）、最大 integrate count（默认 8）。同步 Load 仅在 owner 明确允许阻塞的 startup/authoring/旧调用点，走相同 pipeline 和去重；在安全点 pump 自己的完成队列及已验证 GPU 进度，不 spin、不持锁等待，不在 commit listener、render worker、ECS parallel job 或普通 streaming tick 调用；不能 pump 时明确错误。已 Ready Load 不发 IO。仅已审计调用点可阻塞；普通加载行为保持。

### 5. 事件、shutdown 与 mount

完成事件只在 owner 稳定点派发；回调记录请求 ID/状态，不能捕获裸 Scene* 或 Editor widget* 跨生命周期。shutdown：BeginShutdown 拒新请求→标记 epoch/generation 失效→cancel queued→drain CPU task group→消费/丢弃 completion→停止事件→release dependency/candidate→现有 render join/fence→清 Registry/Storage。UnmountProject 同样对 project 任务 drain/cancel，不能清 engine/editor；read-only strict package 不调用 importer 写源。文件 watcher 只 enqueue，非 resident asset 的源变更更新 metadata/失效 artifact，不隐式加载全工程。

## Validation / Acceptance Criteria

- [x] 1000 个同 GUID 请求（含 URI/alias/child）只有 1 次实际 handler 构建/owner group commit，所有有效等待者同版本；不同 GUID 并发上限不超预算。
- [x] 冷缓存并发加载 A→B→C，Required ready 顺序正确；共享依赖只构建一次；循环 A→B→A 和缺失 Required 快速结构化失败，无阻塞死锁；OnDemand 不误加载。
- [x] cancel 单 waiter 不影响其他；cancel all、reload newer generation、delete、unmount/remount、shutdown 的迟到 completion 无 publish/UAF；等待者状态终止。
- [x] 首次失败与 reload 失败状态/revision/错误正确，事件仅 owner thread、lock-free callback、无中间态；重复 reload 合并。
- [x] Mesh/Texture 实际 IO/CPU decode worker 证据；GPU 上传后首帧使用无 debug-layer error、无缺失内容，未新增长全局 GPU wait；strict packaged Player/CPU-only smoke 通过。
- [x] M0 所有 handler 列表已迁移，没有 worker recursive blocking Load、旧 `_async_tasks` 平行调度；build-debug PASS。

## Outcomes / Next

M3统一加载与发布已验收，证据与限制见 m3-validation.md。保存本地checkpoint后明确停止；不进入M4，不推送。

## Current Milestone / Progress — 2026-12-05 authorized execution

Status: PASS; M2 PASS at b57273c2, restored HEAD 3fef2485. M3 implementation/acceptance/review complete; code CHECKPOINT_PENDING. No M4+ documents were read.
Preserve local presets/junctions; do not commit environment redirection. New artifacts/TEMP/TMP root:
F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/.

Implementation order used:
1. Confirm concrete worker inputs, prepared results and read-only dependency snapshot interfaces before parallel edits.
2. Extend typed direct-reference discovery across all handlers; separate Required, OnDemand and build-only meanings with field origins.
3. Implement one ResourceMgr-owned coordinator: canonical owner single-flight, bounded worker dispatch, owner integration budgets,
   waiter cancellation/terminal state, generation/slot/mount validation, dependency ordering and coalesced reload.
4. Split Mesh/Texture actual IO/decode/artifact hydration from owner runtime/GPU integration; migrate old recursive handler loads.
   Preserve existing owner-only Shader/Widget/Scene integration where construction is unsafe on workers; expose overruns.
5. Integrate watcher/authoring and drain/unmount/shutdown with the same requests. Audit existing graphics submission readiness without new global GPU waits.
6. Batch related implementation, run focused checks and full build-debug, then native scoped GPU/strict Player/CPU acceptance using actual M3 binaries.
7. Review diff and architecture, record failures/limits and AC evidence, save local checkpoint and STOP at M3.

Parallel ownership: root owns ResourceMgr/coordinator and integration; handlers agent owns AssetCommon/AssetHandlers only;
references agent owns AssetReferences only. Interfaces are confirmed before edits; tests use a separate owner after the API is fixed.

Independent acceptance passed all six checked criteria above; final evidence is in m3-validation.md and the current F aggregate. Evidence must include real 1000-waiter coalescing/alias-child version equality,
bounded distinct loads, dependency/cycle/missing/OnDemand behavior, cancellation and stale completion lifecycle, owner callbacks,
first/reload failure state/revisions, actual Mesh/Texture worker provenance, current Debug and native strict package/Player checks.
Source checks, compile/link, automation, transport, image analysis and scoped visual inspection are reported separately.

## Decision Log

- M3 authorization supersedes the old stop-at-M2 text only for this milestone; M2 remains accepted and is not reimplemented.
- Keep ResourceMgr as existing runtime owner; no new global service/cache, Asset wrapper, pin/eviction implementation or GPU upload scheduler.
- Use existing background ThreadPool/TaskGroup for blocking IO, not JobSystem workers that a render join may help execute.

## Surprises & Discoveries

- Restored worktree contains only local preset dirty changes; subsequent M2 checkpoint commit is documentation-only.
- Actual baseline LoadAsync is owner-queued synchronous Load, and handler Load still performs recursive dependency loads.
- Registry already separates requested and published revisions; Storage already exposes MountEpoch. Reuse these contracts.

## Validation / Known Follow-ups / Outcomes

M3 source/full Debug/automation/actual GPU/Editor/capture/image/strict package/Player and final review PASS; see m3-validation.md.
Earlier failures and scoped limitations remain recorded. M4+ stays held; STOP after local checkpoint.

## Resume Protocol

Read AGENTS.md, README.md, progress.md and this file; inspect current git diff and concrete owning source.
Read m3-interface-contract.md when present. Do not load future milestone documents. Continue only M3 until independent acceptance,
then save the local checkpoint, update progress/report and stop without pushing.
