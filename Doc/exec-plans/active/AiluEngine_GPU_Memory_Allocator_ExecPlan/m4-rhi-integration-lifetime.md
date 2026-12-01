# M4 — RHI Integration, Native Lifetime & First-use Activation

**目标**：接入生产 Factory，使普通 GPU-only Buffer 与非 RT/DS Texture 在安全条件下使用新 allocator，保留所有原有 RHI 语义。此阶段的核心是 correctness，不是分配器速度。

**依赖**：M3 PASS；加载 M0 `creation-coverage.md`、`lifetime-audit.md`，以及当前 `D3DResource`、`D3DQueue.cpp`、`D3DQueueResourceStateTracker.cpp`、`D3DCommandBuffer`、factory、view/descriptor、registry 生命周期路径。

## Outcome — 2026-12-01

**Gate: PASS_WITH_CAPABILITY_EXCLUSIONS** for the ordinary Buffer/Texture production and lifetime scope. Debug only under D017; no M5 work/default policy switch.
See [m4-validation-report.md](m4-validation-report.md), [native-ownership-and-activation.md](native-ownership-and-activation.md), and external M4/acceptance.json.
49 current-host runtime cohorts reconcile47 raw PASS and2 strict DXR-capability exits; each latter has21 independently checked supported state cases/38 traces.
LIFE-A–F, all activation cases, both production normal modes, placed production GBV, both-mode supported regressions and standalone Native/UPLOAD regressions pass.
Actual DXR/interop execution remains NOT RUN; raw STATE-CORRECTNESS failures are not rewritten as PASS. No performance, residency or whole-Editor visual claim.

## T4.1 — 首先完成 Native backing 的所有权，不启用生产 placed

### 不允许的设计

```text
wrapper = { ComPtr<NativeResource>, Ref<AllocationLease> }
old_native copied into a command as raw ComPtr
wrapper destroyed -> AllocationLease freed -> range reused
old_native still referenced by recorded / submitted commands
```

当前 `_barrier_resources`、`RetainResource(ID3D12Resource*)`、`D3DTextureViewInfo::_resource` 等存在独立 COM 保活路径。只在 `D3DResource` 添加 Ref 不满足契约。也不能简单地在 CPU wrapper 的 destructor 中读取 submitted fence 然后延迟释放，因为已经录制但未提交的命令仍可能合法持有旧 native。

### 推荐机制（复用现有销毁通知模式）

`D3DQueueResourceStateTracker::RegisterResource` 目前使用 `ID3DDestructionNotifier`，以 shared inbox + 预分配 event 解决最终 native 销毁。复用这个模式（必要时提取极小公共 helper，不重写 tracker）；allocation 的 identity 独立于 `ResourceStateId` 和逻辑 resource handle，注册必须发生在 **Native 创建后、向任何 owner 发布前**，不能等首次 `RequireState`，否则从未使用即销毁的资源将漏回收。

```text
CreatePlacedResource + AllocationRecord (block/range owned)
    -> attach/register one destruction event for native allocation
    -> publish native to wrappers / descriptor views / raw COM holders
    -> existing recording/command ownership protects all pending work
    -> final native destruction posts { allocation_id } to shared inbox
    -> collector under submission serialization assigns safe_fence
    -> completed_fence >= safe_fence (normal device)
    -> remove exact allocation metadata / return range / possibly trim heap
```

实现要求：

- Native identity 使用唯一 u64 ID，指针到 allocation 的查找只用于 live native 元数据/诊断/首次使用，防止指针 ABA；native 对象可被多 wrapper 重包，不能重复注册或错误复用 StateId。Allocation record 不强持有 resource；回调 event 不持有 context/device/native。Heap 由 active/pending allocation record 与 allocator 保活。
- 既有提交语义：在 `_command_submit_mtx` 管辖的安全点 drain inbox，读取真正 `_fence_value` 和 completed fence；以 first-collection submitted value 为保守 `safe_fence`，不能用 frame counter。若新命令仍可能引用 native，最终 destruction 事件本身不应发生；M0 所有合法 raw GPU VA/native callback 必须遵守明确保活契约。
- 成功 submit 的真实 fence、early cancellation、pre-execute failure、post-execute/Signal failure、device loss 必须区分；旧 command/descriptor/state keep-alive 不能因新 allocator 被删除。执行后未成功 signal 时将 allocator 停止复用，与现有 submission fail-stop 一致；不得将 `UINT64_MAX` completed 值当作通过。
- 不在 callback 获取 submit/allocator mutex，不在潜在回调下持锁释放 COM；shared inbox 生命周期覆盖 late callback；线程安全与锁顺序记录。正常 shutdown 先停止 producer、cancel/drain recording、wait existing submitted work、释放池引用及资源、collect retire，再销毁 allocator/device。失败 teardown 不声称 GPU 完成，不继续分配复用；不发生 UAF、callback 泄漏或循环引用。
- 外部 SDK 与其他 queue 若能合法持有新 placed native：只有 M0 已证明明确 completion/retention 的路径才纳入；否则保持 committed 并列 reason。不能用 DIRECT fence 覆盖任意外部 queue。

### 保持原状态跟踪不变量

StateId 对应 native 资源/版本，原状态 retire 仍走现有队列协议。不要让 queue state map 强持有所有 native allocations；它是轻量历史状态表。`ReleaseRecordedResources` 对 swapchain resize 重要，不能为了 allocator 一直保留 native COM。不要把 destruction callback 依附于某个 wrapper destructor，或扩大为重写 Registry。

先用专门 native fixture 证明上述机制，再启用生产路径。新增 `GPU-HEAP-LIFETIME` case，至少：

| Case | 测试设计 |
|---|---|
| LIFE-A | 仅 raw COM 额外持有，释放 wrapper；同 heap 不复用其 range；释放 COM + collector/Fence 后准确复用 |
| LIFE-B | 录制 A，先释放/替换 wrapper，再录制 B，B 先提交或 A 延迟提交；两者仍得到独立正确数据 |
| LIFE-C | QueueGate：实际 submitted > completed，释放 CPU owner/资源池 lease 并制造分配压力；不可复用 pending range；gate 解除后可复用 |
| LIFE-D | 仅 UAV/Aliasing barrier、descriptor/view、native callback 持有等路径覆盖；检查真实 native allocation ID、旧版本保活及最终 retire |
| LIFE-E | 完全未使用即销毁、未提交取消、pre-execute failure 可回收；post-execute signal failure fail-stop；device removed 不复用 |
| LIFE-F | 同 pointer 重包装/allocator ID 不复用、并发回调、多个 retirement 乱序、shutdown/reinit；无 UAF/deadlock/双释放 |

## T4.2 — 生产 Placed Resource 首次使用激活

**不是 RenderGraph Alias Planner**。即使 allocation A 已经退役，allocation B 使用同一物理 range，DX12 simple model 仍要求正确激活新资源。每一个新 Placed Native（含从未使用过的 heap range）必须在实际首次 GPU access 前执行 `D3D12_RESOURCE_ALIASING_BARRIER { nullptr, native }`。本期禁止跨 live allocation overlap 与 data inheritance。

推荐复用现有 `D3DContext::SubmitCommandBuffersImpl` 中每个列表的 queue-state prelude：

1. 在 recording 侧收集准确的 placed native use；利用已有 `LocalResourceState`、native retain/descriptor recording，补齐必要的 raw callback 显式 use/retain 契约。不能假设所有 access 都调用 `RequireState`。对合法不使用状态跟踪的路径提供最小接缝；无法证明的路径明确保持 committed。
2. 在提交序列化边界按 **实际 native list 顺序**去重，将每个尚未激活的 allocation ID 的 barrier 放在该列表的第一次合法资源使用和资源状态 transition 之前。对 A/B 逆序录制与多 list batch 不依赖 CPU recording 顺序；同一 native 多个 view/state ID 只激活一次。
3. 利用现有 `BeginResourceBarrierBatch` / `AliasingBarrier` / prelude list 保活，不允许 barrier 合并越过 activation 边界。先做必要 activation，再按真实 initial state / first state 执行现有 transition；activation 本身不改变逻辑资源状态。
4. Activation state 必须与 existing queue overlay 一样按 submission plan 暂存，成功 Signal 后 commit；不能在 command recording、创建成功或 pre-execute failure 时永久标记 activated。前置错误回滚，执行后 Signal 失败禁止后续使用/回收，沿现有 fail-stop 保活。
5. 已激活资源后续 frame 不重复发 activation，不按 logical wrapper 的每次绑定重新激活。提交只处理本次 touched allocations；不得扫描所有 GPU resources/heap 或每 Draw 获取全局 allocator mutex。统计 activation count 与实际 barrier count，作为性能/正确性依据。

特殊资源：RT/DS 需要 activation 后进一步完成合法初始化，例如覆盖所需 subresources 的 clear/full copy，或规范允许且已证明语义等价的 discard。当前 RenderGraph 合同不能假设所有 attachment 首次使用都已执行完整 clear/load/store；本期保持 RT/DS 和 MSAA 生产 Committed，不在普通 Factory 内偷偷 clear 或改变画面。M3 的独立 Native RTDS fixture 已验证物理分配机制。

测试 `GPU-HEAP-ACTIVATION`：首次 copy/compute/raster 读取普通 texture/buffer、零 transition 的首次 use、只 retain 的使用路径、多个列表同 batch、逆序提交、取消重录、pre-execute failure 重试、同一 range 不同资源、已经激活的重复 use。检查捕获到的 prelude order、allocation ID、barrier 数量及真实 readback，不只看 Debug Layer。验证 committed resource 不被误发带端点的 AliasingBarrier。

## T4.3 — 生产 Factory 逐步切换

1. `D3DContext` 按既有 device ownership 创建/销毁 allocator，初始化后早于普通资源创建；旧 `GpuResourceManager` 仍是兼容 UPLOAD slice manager，不与新 Device-owned allocator 混淆。
2. 保留原 `BuildBufferResourceDesc` / `BuildTextureResourceDesc` 验证、错误信息、native initial states / clear hint；将经过验证的创建需求交给 allocator。原 `CreateCommittedBuffer/Texture` 保留给明确 committed 对照/特殊调用者；生产普通路径使用新创建入口。不要通过 native pointer out-param 丢失 metadata 注册/ownership，不新增 public RHI API；不要复制 desc validation 逻辑。
3. 先切普通 GPU-only Buffer，覆盖 `D3DGPUBuffer`、vertex/index buffer、counter 等实际 M0 中已分类的调用点；保留 CPU upload/readback/AS committed。保证 logical requested size、native alignment、GPU VA、view range、counter state 不变。
4. 再切 `D3DDeviceTexture`、`D3DTexture2D/CubeMap/Texture3D` 等普通非 attachment、非 MSAA DEFAULT texture；保持数组/mip/dimension/format/usage、typed views、bindless publishing、upload footprints、初始化状态。任何资源 replacement 先成功完成新 native + allocation 注册，之后才替换旧 wrapper/view；失败保留旧版本有效。
5. 逐一核对 `FrameResourceManager`/RenderGraph 中普通 transient 资源 factory，确认 lease 规则原样保留。不改变 Import/Export、版本语义、pool eviction、物理资源 identity、COMMON lease boundary。不能以避免 fragment 为由把 RG lifetime 与 allocator 混在一起。
6. 统一配置/启动时固定 `committed-only` 与 `placed-enabled` 两种策略，用于同 workload A/B 和回归；不允许运行中切换已创建资源、不引入全局复杂配置系统。新 allocator 默认启用时普通 eligible resource 应实际 placed；测试必须断言 placed count/heap IDs 非零，而非只测 fallback。特殊资源及 fallback 计数按原因区分。

## T4.4 — 验证矩阵

- `GPU-HEAP-LIFETIME`、`GPU-HEAP-ACTIVATION` 必须先全 PASS；实际生产路径新 fixture 至少验证 RHI Device + legacy buffers/textures + RG 资源池，每项均断言 allocation kind、identity、offset、真实读回值。
- 生产 buffer：storage/vertex/index/indirect/counter，多个 buffer 同 Heap，copy、UAV、root/typed view、bindless、重建、CPU-upload 版本保持 committed。用 guard/sentinel 证明不会发生邻居覆盖或旧版本破坏。
- 普通 texture：2D、cube、array、3D、mips（支持范围以 capability 为准），真实 upload → sample/compute → readback；不同 format/usage 的 compatible resource 同 Heap，desc/view/format 精确回归。
- 特殊 committed 路径：RT/DS、MSAA、swapchain resize、readback、upload、AS/interop，断言未意外迁移，现有 fixture PASS；没有支持的硬件能力需明确记录，不能把未运行当通过。
- 复用已确认存在的 `BUFFER-DYNAMIC`, `BUFFER-POOL`, `BUFFER-READBACK`, `TEXTURE-INTEGRATION`, `TEXTURE-POOL`, `VIEW-INTEGRATION`, `VIEW-MIPMAP`, `BIND-INTEGRATION`, `DESC-BINDLESS`, `DESC-IMGUI`, `STATE-CORRECTNESS`, `STATE-LIFETIME`, `STATE-SUBMIT-FAILURE`, `CMD-WORKER`, `CMD-RESIZE-STOP`, `RG-CONTRACT`, `RG-STATIC` 等相关回归；核对 case 名与 runner 参数，不盲用不存在命令。对两种模式运行相同 oracle，至少关键生命周期 case 启用 Debug Layer/GBV。
- 真实 QueueGate 测试必须检查 `completed < submitted`，持有引用、释放/重建、制造同 size allocation，最后解除 gate、等待实际 completion、收集后再检查回收；不以 sleep/N 帧代替。
- 状态/descriptor retain 路径若发生改动，执行相应既有 RHI rebuild regression；不减弱任何 Debug 检查。若存在现有环境异常，以独立原生对照和完整日志确认；未证明不得声称通过。

## Acceptance Criteria (Gate M4)

- [x] LIFE-A–F 与所有 activation cases 实际 GPU PASS，能证明 raw COM、late recording、gated GPU、failure/device loss 路径不提前释放；顺序、exact ID 和数值 oracle 正确。
- [x] 普通 GPU-only Buffer 与普通非 RT/DS Texture 生产路径真正 placed，同 class 多资源共享 Heap、不同 live range 不重叠，且 committed-only A/B 数值一致。
- [x] Factory validation、Native state、view/descriptor/generation、Import/Export、RG lease、swapchain resize、CPU upload/readback 不发生语义回归。
- [x] 生产 RTDS/MSAA/DXR/external 明确 committed 且统计可区分；没有跨活跃资源 aliasing 或隐式清除；普通热路径无新全局扫描/锁、无新增逐资源 GPU wait。
- [x] 完整 Debug 构建（D017 覆盖原 Release 要求），当前硬件实际可执行回归、GBV、Debug Layer/teardown 日志、锁序审计通过；T4.4 硬件能力排除保留 NOT RUN。输出 `native-ownership-and-activation.md`（对象关系、事件、Fence、失败流程、调用点矩阵）和 checkpoint，才进入 M5。
