# M3 — DX12 GPU Physical Heap Allocator

**目标**：实现可独立验证的 Device-scoped Heap Allocator，通过兼容 Heap 上的 Placed Resource 子分配管理真实 GPU 内存；生产 Factory 此阶段仍走旧 Committed 路径。

**依赖**：M2 PASS。使用 M1 `FreeRangeAllocator`，不复制 Free List，不引用 RenderGraph/Renderer/Asset/descriptor pool。

## Implementation

### T3.1 Native requirements / heap compatibility

使用已有 `BuildBufferResourceDesc`、`BuildTextureResourceDesc` 和 `GetResourceAllocationInfo`。不能由 Texture 宽高、像素尺寸或 upload footprint 推导 Heap requirements；后者由 adapter/driver 决定。保留格式、sample、usage、typeless、optimized clear、native Width 等原有验证，禁止为便于分配而隐式扩展权限或更改描述。

第一版默认只管理单设备、DEFAULT memory。采用兼容 Tier 1 的保守分类，在 Tier 2 上亦可使用；不做 mixed heap 优化。

| Heap Class | 兼容 native resource | DX12 Heap Flags |
|---|---|---|
| Buffer | DEFAULT 普通 buffer | `ALLOW_ONLY_BUFFERS` |
| Texture | 无 ALLOW_RENDER_TARGET / ALLOW_DEPTH_STENCIL 的普通 texture | `ALLOW_ONLY_NON_RT_DS_TEXTURES` |
| RTDS | ALLOW_RENDER_TARGET 或 ALLOW_DEPTH_STENCIL | `ALLOW_ONLY_RT_DS_TEXTURES` |

分类根据最终 native desc/flags，不根据逻辑名称、是否来自 RG 或 owner tag。Heap key 至少覆盖实际 heap properties、compatibility flags、device identity/node masks、heap alignment（MSAA 需要不同 heap alignment）；首版单 node、MSAA 不进入生产 placed 策略。独立 native RTDS fixture 只要求单 sample，MSAA 可以作为明确 unsupported/follow-up。普通类使用满足 API 的 heap alignment（通常 64 KiB），不得用 64 KiB 常量替代每资源的 `info.Alignment`。小资源对齐优化不在首版范围内。

`GetResourceAllocationInfo` 返回 `UINT64_MAX`、0 size、0/非法 alignment、overflow 或 unsupported desc 时返回明确错误，不分配。所有 size/offset/count 为 u64，native desc/heap alignment/offset 合法性使用安全算术，满足 `offset % alignment == 0` 与 `size <= heap_size - offset`。

### T3.2 最小对象模型

建议文件 `D3DGpuMemoryAllocator.h/.cpp`。下面只是契约，不要求逐字实现；不要创建通用 IHeap/IAllocator/IGpuResourceMemory 等层级。

```cpp
enum class EGpuHeapClass : u8 { kBuffer, kTexture, kRTDS };
enum class EGpuAllocationKind : u8 { kPlaced, kCommitted };

struct GpuAllocationInfo
{
    u64 _allocation_id = 0u; // 唯一且不复用的 native allocation identity
    u64 _heap_id = 0u;       // heap 级 identity; committed 可用独立 backing identity
    u64 _offset = 0u;
    u64 _size = 0u;          // 由 GetResourceAllocationInfo 获得的 range size
    u64 _alignment = 0u;
    EGpuAllocationKind _kind = EGpuAllocationKind::kCommitted;
};

struct GpuHeapBlock
{
    ComPtr<ID3D12Heap> _heap;
    u64 _heap_id = 0u;
    u64 _capacity = 0u;
    EGpuHeapClass _class = EGpuHeapClass::kBuffer;
    FreeRangeAllocator _ranges;
    // 其他必要 compatible key / 统计 / idle 信息
};
```

Backend 提供少量入口：`QueryRequirements(native_desc, heap_properties)`、`CreateResource(request, out)`、`Collect(completed_fence, submitted_fence)`、`Trim(...)`、`CaptureStats(...)`。`request` 携带 validated native desc、合法 initial state、可选 clear、明确策略；`out` 返回一个 Native Resource 及可诊断的 allocation identity，不返回失去 ownership 的裸 range。可使用现有 `BufferCreationResult`/`TextureCreationResult` 错误约定。公开 `RHIDevice` API 不增加 Heap 参数。

Native resource 创建和其 allocation metadata 注册视为原子事务。Heap Block 地址稳定，allocation identity 不依赖指针地址/容器索引；地址复用不能让旧事件错误回收新分配。Heap 被 allocation record 保活，record 不反向强持有 Native Resource（避免循环、永不触发销毁通知）。

### T3.3 Heap growth / free range placement

默认配置是初始调参建议，不是硬件标准：每 compatible class 按需创建 64 MiB heap；普通资源的 allocation size 超过 block size 的一半（初始 32 MiB）时使用 Committed 独立分配。可在 M0 基线之后记录并调整配置，但最终说明必须给出实际值与原因。

1. 从 compatible blocks（优先已存在、避免无意义空堆增长）中寻找 `CanAllocate(size, alignment)`；通过 M1 `Allocate` 获取独立 range。Page 选择先简单遍历，可在测量后优化；不以 total free bytes 替代连续空间检查。
2. 没有可用 range 才申请新 Heap；`D3D12_HEAP_DESC` 使用正确 flags/properties/alignment，size 为有效对齐倍数，且满足当前 budget 策略。
3. `CreatePlacedResource(heap, offset, native_desc, initial_state, clear, ...)`；在 publication 前注册 allocation metadata 和 Native destruction 事件（M4 的正式退役契约，M3 fixture 即可使用）。同一 heap offset 同时只允许一个 active/retiring 普通 allocation；没有 overlap alias group API。
4. Native 创建、回调注册、metadata allocation、heap 申请失败时：释放未发布 native，回滚 reserved range/计数；如果回调已经注册，以明确单 owner 状态处理，不 double-free。不保留无意义失败 heap，或按统一缓存规则可解释保留。已发布资源禁止直接 rollback。
5. 真正可回收后，归还 range 并合并。Heap 全空且没有 live/pending allocations 才可 Trim；正常情况下每 compatible class 保留至多 1 个空 block（初值），内存压力时可归还全部空 block。不得释放有 in-flight 或 late recording 的 Heap。

策略区分：`placed` 正常；`committed_large` 大资源；`committed_unsupported` 明确不在 scope；`committed_disabled` 对照模式；`committed_budget`（仅在预算不足以分配整块、但单资源可合法分配时）；`failure` 非可恢复错误。对预算/OOM，可先 trim 空 block，再选择受控独立分配或返回失败；不得以无条件 committed fallback 掩盖 allocator bug、无效 desc、state error、OOM/device removed。记录 reason/counter/HRESULT，不做 per-allocation 高频日志。禁止 retry loop 和无界 cache。

Budget：复用 `QueryDxgiVideoMemoryStats`，local/non-local 与 UMA 语义分开；只作为软提示，不把 CurrentUsage 与本 allocator reserved 重复相加、也不假定它就是全部 Heap 大小。新 block growth 前检查最新可用采样，压力下 trim empty blocks，优先复用 existing block；如大块增长不合理，尝试受控独立 allocation。预算采样不可每次 draw/dispatch 查询，Unavailable 时明确标识并维持有界缓存；不得因预算波动阻止可安全释放。M5 完整接入现有 telemetry。

### T3.4 退役、线程及失败策略

- Allocator metadata 保护：简单 mutex；锁内只做必要 metadata 更新。Native device calls、潜在触发 destruction callback 的 COM Release、budget callback 等不得导致锁反转/重入死锁。记录实际锁顺序。
- 新 Placed Native 的 destruction event 注册在成功创建后、可见前；参考既有 `StateRetirementQueue` callback 模式，事件携带唯一 allocation ID，不持有 Native、不访问 Context、预分配。独立 fixture 与生产可复用同一 allocator 内部 retire protocol。
- Native destruction 只发事件，不立即释放 region；在 submit 序列化安全边界采集已提交 fence 作为保守 safe fence，completed >= safe fence 才归还。所有合法使用必须遵守 existing native keep-alive contract。M4 将该 collector 接到生产 queue / shutdown。
- Callback 在异步任意线程、异常和 shutdown 均须安全；回调 queue/context 解耦，不能访问销毁中的 Native，不抛出异常；若生产设备不支持 notifier，明确拒绝/保留 committed，不能返回未受保护的 placed resource。M3 必须测试注入失败。
- `ExecuteCommandLists` 已执行但 Signal 失败或 device removed 时，不依据过期 fence 回收，标记 allocator/queue failure 并沿现有 fail-stop，保持 backing 至受控 teardown。`UINT64_MAX` completed 值不是正常完成。
- `FreeRangeAllocator::Free` 可能需要 metadata；callback 不直接 Free，collector 必须保证错误时 event/range 仍保留、可重试或明确 fail-stop，不能半回收。

### T3.5 Native activation fixture

采用 DX12 simple model：新 Placed Resource 初始 inactive。即使尚无其他同 offset resource，也在第一次 GPU 访问之前发 `AliasingBarrier(nullptr, resource)`，不能把新建成功等同于可读写。若资源为 RT/DS，激活后执行规范允许的全必要 subresource 初始化（fixture 使用完整 clear / full copy），再正常访问。普通 Buffer/Texture 不继承旧资源内容，读前由现有 upload/写入初始化。

M3 仅通过独立 fixture 显式录制 barrier/clear；M4 才接入生产首次使用 prelude。不要在 M3 偷改生产 Queue 或 RG。

## Validation

增加 `GPU-HEAP-NATIVE` 独立 fixture（或仓库现有 native smoke target），使用真实设备、Debug Layer，适用处 GBV。输出 heap/offset/size/alignment、resource IDs、activation/barrier、submit/completed、数值 oracle。

| Case | 硬性验收 |
|---|---|
| HEAP-01 | 创建至少 3 个小 DEFAULT buffer，2 个普通 texture；同 class 确实共享 Heap ID，不同 live range；跨 class 不混放 |
| HEAP-02 | 真实要求/对齐/边界、同 desc 的大量资源、不同格式/mip/array；所有 offset 与 API requirements 匹配 |
| HEAP-03 | 真实 copy/write/readback；两个同 heap buffer/texture 写不同 sentinel/像素，验证彼此不干扰及 guard 数据 |
| HEAP-04 | 释放中间区间后再利用；回收后 `AliasingBarrier(nullptr, new)` 激活新资源，旧/新数据正确且无 debug errors；检查故意的多种生命周期 |
| HEAP-05 | 单 sample RT/DS 各自放置、激活、完整 clear/copy 初始化，读回可验证颜色/深度；不接入生产 RT/DS |
| HEAP-06 | 大资源走独立策略；非法 desc、overflow、注入 CreateHeap/Placed/注册/metadata failure，原有资源仍有效、统计/可用空间一致 |
| HEAP-07 | 真实 QueueGate、native COM 额外持有；析构事件和 actual completed fence 双条件，证明不能过早复用，解除后可复用 |
| HEAP-08 | 反复创建销毁/乱序释放，全部安全完成后每 class 仅有设定空缓存，Trim 后返回 0（外部引用除外）；多线程分配验证无重叠 |
| HEAP-09 | budget unavailable/pressure 的受控策略、错误 reason、注入设备移除/提交失败不回收正在使用的 region；不可默默成功 |

不能以 `GetResourceAllocationInfo` 数字或创建成功代替真实 GPU 数据测试。所有故障注入留在 test seam，生产不强制失败。

## Acceptance Criteria (Gate M3)

- [x] M1 range allocator 被实际 Heap Block 复用；Heap compatibility、alignment、dedicated 策略与真实 GPU oracle PASS。
- [x] 同 Heap 多资源真实使用、区间重用、RTDS 初始化、OOM/回滚、Native destruction/Fence gate、Trim 等 HEAP case PASS。
- [x] Native callback 不直接释放区间、不持有 native；生命周期和 lock order 已审计；无 global singleton、无生产每次 WaitIdle。
- [x] 普通生产资源仍走原 Committed Factory；无 RG、Renderer、Descriptor 系统修改。
- [x] 保存 allocator interface、统计、失败策略、代码 checkpoint 和实测结果；进入 M4。

## Outcomes — 2026-12-01

Gate M3 PASS. Current GTX1050 is real HeapTier1; fresh normal+GBV processes each passed3065 checks,39120 independently recomputed payload values,74 simultaneous live allocations across3 compatible heaps/classes, full Trim0 and complete teardown error0.
Current Debug range oracle and Upload Page regression also pass. Independent native committed/placed RT control validates byte-centered strict clear oracle without widening tolerances.
All failures, binary/source hashes and commands are indexed by current M3/acceptance.json and m3-validation-report.md. Production factories/queue remain Committed and unchanged; M4 NOT STARTED.
