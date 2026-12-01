# M5 — Memory Diagnostics, Budget, Stress & Final Acceptance

**目标**：将 GPU Physical Memory Allocator 接入既有诊断系统，证明统计口径准确、生命周期和缓存有界、生产路径可对照，并交付维护所需文档。此阶段不扩大生产资源覆盖范围，不实现 RG Aliasing/Defrag/Residency。

**依赖**：M4 PASS，读取 M0 基线与 M4 `native-ownership-and-activation.md`。涉及 `MemoryTelemetryTypes.h`、`D3DContext::QueryNativeResourceBackingInfo` / `QueryBackendPoolStats` / `QueryDxgiVideoMemoryStats`、`GpuResourceRegistry` inventory、`MemoryDebugService`、已有 editor/automation 设施。

## T5.1 — 统一统计口径

allocator ledger 是其所管理 Heap 与 allocation 的权威数据源；`GpuResourceRegistry` 是逻辑资源 inventory，两者不能互相替代（一个 wrapper 可能包含多个 native；旧版本可能只由 recording 保活；一个 native 也可能被多个 wrapper 引用）。DXGI 是系统/进程的 budget 与 usage 信号，不等于 allocator ledger。

| 指标 | 定义 |
|---|---|
| Logical bytes | 资源逻辑 payload/desc；不等于 native allocation size；不含重复 wrapper 归属推断 |
| Placed reserved bytes | 所有活跃 Heap Block 的 capacity 之和，按 heap ID 去重，包含 cached empty block |
| Placed live bytes | 已分配且尚未进入明确退役状态的 range size 之和 |
| Placed retiring bytes | 等待已明确的 native destruction/安全回收条件的 range size；尚未回归 free list |
| Placed free bytes | 各 block 的已可复用 free range bytes 之和，不包含 pending retirement |
| Committed managed bytes | allocator 管理的独立资源的 native requirements size，按 backing identity 去重；不是 API 能报告的精确实际 residency |
| Legacy upload/readback/external | 已有独立域；明确所有权和覆盖率，不重复加到 placed heap ledger |
| Largest free range | 每个 Heap Block 最大连续空闲区间；全局可报告 max 但不能跨 block 合并 |
| Fragmentation | 单 block: free>0 时 `1 - largest_free / free`；free=0 时显示 N/A；按 class 如需聚合须注明公式 |
| DXGI local/non-local usage / budget | OS/driver 预算观测值；独立呈现，不与 allocator heap bytes 相加 |

守恒（同一个原子/一致性快照）：

```text
placed_reserved = placed_live + placed_retiring + placed_free
placed_allocated = placed_live + placed_retiring
heap_count = nonempty_heaps + cached_empty_heaps
```

Live/retiring 的划分必须与可观测事件一致；如果 wrapper 已释放但仍有 raw COM 引用且尚未发生 destruction event，则它仍属于 held/live，而不是已可回收。不得伪造 precise last-use fence。确实不可知的值明确 unavailable，绝不能默默算成 0。

按 class 和全局采集：heap/block count、reserved/live/retiring/free bytes、largest free、allocation count、free range count、empty cache count、peak、committed count/bytes（按 fallback reason）、native create calls、retirement events、activation count、trim count、失败计数；如有实际 retired fence 则记录，不把 frame index 填成 Fence。

## T5.2 — MemoryTelemetry & 现有诊断入口

扩展现有 `EGpuBackingOwnership::kPlaced` / `GpuResourceInventoryEntry` / `MemoryPoolStats`（尽量 additive、向后兼容）。推荐字段：`allocation_id`, `heap_id`, `heap_offset`, `allocation_size`, `heap_capacity`（后者只用于关联；不要在每条 resource 上求和），allocation kind/class、retire state/fence、fallback reason。对 committed、swapchain、imported、external 保持原语义并显示覆盖范围。

- `D3DContext::QueryNativeResourceBackingInfo` 应优先用 allocator 的真实 native allocation metadata，而不是通过 `GetHeapProperties` 或 COM pointer 推断 placed / committed ownership。若旧 API 只能返回 size/backing ID/是否 dedicated，按最小必要扩展，使 resource range size 与 heap backing capacity 可区分。
- 现有 `_unique_native_backing_bytes` 的算法若以同一 `shared_backing_id` 去重然后只取一个 resource size，placed 后会严重少计。明确修复：heap capacity 从权威 block inventory 汇总一次；placed allocated bytes 按 allocation ID/区间一次。已被记录但未出现在高层 Registry 的 allocation 仍计入 allocator ledger。不能简单将每条 `_native_allocation_bytes` 设置为 heap capacity 导致 resource 大小失真。
- 对旧 `GpuResourceRegistry` 单 native 指针覆盖不了的 counter、多 vertex stream、旧 native version 等，用 allocator ledger 实际记录所有 allocations；owner/tag 无法可靠关联时显示 unknown。不得为了 inventory 强行重写高层 Registry 或遍历 native 原始地址猜 owner。
- 复用 `memory.stats` / `memory.snapshot`、inventory export、Editor 现有 Allocator/Memory Debug 面板。默认只展示 aggregate；详细 heap/range 列表按需查询、分页或现有 export。不要新建独立的大型 UI 工具或让每帧诊断扫描所有资源。
- 提供简明的 Heap layout（有现成展示组件时使用）：每个 heap 显示 live / retiring / free 的 bytes、offset 与最大空闲区间；无现成图形组件时先用表格/可导出的 JSON，不新增节点编辑器或大规模可视化框架。
- 对 fallback reason、异常、budget pressure 用有界聚合统计和必要日志；不逐资源打印。Snapshot 保持一致性，锁序与 M4 一致，无额外 `WaitForGpu`；详细统计不能成为热路径开销。

## T5.3 — Budget 与 Trim 行为验收

复用已存在 DXGI local/non-local budget 查询，检验 M3 的软预算策略与实际 `D3DContext` 生命周期；高压下先复用可用 compatible heap、trim empty heaps、避免新建过大的块，必要时进行明确的受控独立分配或报告分配失败。正常空缓存上限按实际配置执行，显式 Trim 能归还所有已空 Heap。

- 以确定性注入模拟 budget 变化、Unavailable、过预算，检查不会释放 active/retiring block、不重复计数、不无限重试；不要求为了制造真实 OOM 强行耗尽整块显卡。
- 保持真正 OOM/device removed 原因、错误日志与失败行为；不能通过 silently committed fallback 把缺陷伪装成功。
- 记录实际 GPU/驱动及 UMA/离散 GPU 属性；不声称 allocator 控制精确物理驻留；没有实施 Residency Manager。

## T5.4 — 压力测试与真实回归

运行 M0–M4 的所有新增 case，另增加 `GPU-HEAP-STRESS` / `GPU-HEAP-TELEMETRY`（名字依现有 runner 约定）。

| Case | 测试内容 / 验收 |
|---|---|
| STAT-01 | 用已知 range 序列核对 reserved/live/retire/free、count、largest、fragmentation；随机 churn 每次采样守恒 |
| STAT-02 | 同 heap 多 resources、同 native 多 wrappers、多个 native per wrapper、retired native、未使用即销毁；heap capacity 仅记一次，range size/逻辑大小语义不混淆 |
| STAT-03 | 对照 committed/placed/fallback、legacy UPLOAD slices、external 与 swapchain；统计可解释、无重复计量 |
| STAT-04 | 真实 GPU gate 时 retiring/held 不出现在 free，释放后统计正确；snapshot 与 concurrent allocate/collect 一致 |
| STRESS-01 | 固定 seed，10k 以上混合大小 Buffer/Texture create/use/release；每批数值读回、保留小部分长期资源，制造碎片并重新利用 |
| STRESS-02 | 多 frame-in-flight，先录后销毁/重建、逆序提交、cancel、资源池租约回收；真实 fence gating；Debug Layer + 适当规模 GBV |
| STRESS-03 | 多次 scene load/unload、尺寸重建、Editor 正常退出/reinit；观察 live/pending/heap counts 在同工作负载下回落并有界；显式 Trim 后只剩真实长期 owner |
| STRESS-04 | 预算变化、OOM/注册失败、提交失败故障注入；无 silent fallback、无错误复用、无 deadlock 或泄漏 |

长跑建议分层：CPU range oracle 100k+ 操作/seed；真实 GPU churn 至少 10k 次创建/销毁（分批提交，保留长期资源），适用 Debug Layer 完整运行；GBV 用相同关键分支与较短压力规模，不能替代长跑普通 Debug。硬件或仪器限制按 README 处理。确保所有已提交工作完成并释放实际 owner 后，再比较 cache / leak；不要把活跃资源池保留量当泄漏，也不能以缓存名义解释无限增长。

## T5.5 — A/B Benchmark

同一 build 配置、adapter、driver、场景、分辨率、frame slots、seed、工作负载、采样规则，仅切换 M4 的启动时 allocator strategy（committed-only 与 placed-enabled）。重复至少 3 次，报告 median/p50/p95 和波动；Release 性能对比与 Debug/GBV correctness 分开。M0 固定的场景及 workload 不得为了结果好看而替换。

| 指标 | Committed baseline | Placed enabled | 解读 |
|---|---|---|---|
| eligible resources / native create count | 实测 | 实测 | 两组业务创建需求一致；native resource 数量不必下降 |
| implicit committed / explicit heap count | 实测 | 实测 | 判断是否真正合并 backing allocations |
| placed reserved/live/free/retiring bytes | — | 实测 | 显式 heap 容量、利用率、缓存成本 |
| committed requirements bytes / logical bytes | 实测 | 实测 | 明确估算口径，不等同物理 residency |
| DXGI current usage / budget | 实测 | 实测 | 观察整体系统显存行为，非 ledger 总和 |
| native resource create CPU p50/p95 | 实测 | 实测 | 包含 API 调用与 allocator metadata 开销 |
| submit CPU p50/p95、activation barriers | 实测 | 实测 | 关注首次激活与正常帧热路径差别 |
| CPU/GPU frame p50/p95 | 实测 | 实测 | 稳定帧与 churn 分开，保留噪声说明 |
| 数值 oracle / golden output | 实测 | 实测 | 必须等价，允许的浮点容差由 M0 冻结 |

至少有一个小资源密集 fixture 证明多个 eligible resources 实际共享少量 heaps（例如至少 16 个同 class、总 size 可容纳的 live 资源落在同一个 Heap，而不是 16 个 committed）。不要求每个真实场景立即减少总显存：显式 heap 可能增加少量 reserve、对齐成本和 idle cache；报告实际利弊，而非虚构收益。任何明显性能回退定位 create/submit/lock/activation/diagnostics，写 Known Follow-ups；不得通过减少 workload 或退回全 committed 来宣称完成。已确认的无界增长/新热路径全局锁/全量扫描/每次等待属于硬性失败。

## Deliverables & Final Acceptance

最终交付三份短而有用的文档（可放入 `Doc/architecture/` 或当前 task evidence，遵循仓库组织）：

1. `gpu-memory-allocation.md`：2–4 页，含模块关系、Core Range API 与不变量、Heap classification、从 RHI create 到 placed/committed 的流程、所有权/activation/retire 时序、锁顺序、失败行为、配置与实际覆盖范围；注明为什么旧 CB slice 与新 placed native 不能共享回收协议。
2. `validation-report.md`：所有 milestone gate、commit、测试入口、环境、实际 oracle、Debug/GBV、A/B 表格、失败/未验证项与原始证据路径。不能只有“测试通过”文字。
3. `creation-coverage.md`（更新 M0 版本）：逐生产路径标明 placed / committed / external / unsupported、原因、真实测试与已知 follow-ups；包含 RTDS/MSAA/DXR/interop、DescriptorPage/RG aliasing 未实现的明确说明。

## Acceptance Criteria (Gate M5)

- [x] 新 allocator ledger、resource inventory、heap backing identity、DXGI budget 统计口径可核对；STAT-01–04 PASS，无重复或遗漏已管理 allocation 的物理 range。
- [x] STRESS-01–04、M0–M4 回归、D017 Debug-only build 与适用真实 GPU/GBV PASS（D024 能力排除见报告）；完成后活跃/退役/缓存数量有界，Trim 行为正确。
- [x] A/B 数据及场景输出完整；明确说明 CPU/显存收益、代价、测量不确定性。小资源密集 fixture 确认真实 Heap 共享，而非 fallback。
- [x] 普通 eligible Buffer/非 RTDS Texture 生产默认启用 placed（配置允许可重复 committed-only 对照）；特殊资源维持旧路径；无 Non-goals 实现。
- [x] 用户可仅阅读短架构说明与验收报告了解模块边界、所有权、回收协议、实际覆盖、已知风险及如何复现；所有 evidence 可访问。
- [x] 更新 `progress.md` 的 Outcomes / Validation / Known Follow-ups / checkpoint，完成后 Current Milestone 标记 COMPLETE；没有未解决的硬性 blocker。

## Current implementation — 2026-12-01

M5 COMPLETE in the supported scope, based on M4 checkpoint495aa8a7. D017 overrides the original Release requirement: all current builds and A/B remain Debug only,
with optimized production performance explicitly unmeasured. D024 capability exclusions persist; no supported-DXR/vendor-interop execution claim.

Implemented: consistent allocator snapshot, creating reservations included in held/live, per-heap free layout and fragmentation, managed committed native
notifiers/ledger, allocation metadata in existing inventory, complete managed backing plus observed unmanaged summary, existing pool overview rows and
memory.stats/snapshot/inventory JSON, corrected offline native identity deduplication. New entry points: GPU-HEAP-TELEMETRY and GPU-HEAP-STRESS.
The fixed seed17 churn stream extends the frozen32-round workload to64 rounds (12288 natives); GBV uses8 rounds. It copies and independently reads
one deterministic32-bit token per Buffer/Texture, keeps two generations alive and uses one actual monotonically signaled private DIRECT fence.
This validates initialized tokens, not untouched payload bytes. Production wrapper/state/view regressions are separate M4 cases.

Fresh evidence: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M5/`. Supported functional, physical-ledger, stress, Debug A/B and lifecycle gates pass.
Build05 and final default/control normal/GBV/hidden Editor smokes PASS. Default placement is enabled; explicit committed-only remains available. See validation-report.md for actual epochs, results and limits.
