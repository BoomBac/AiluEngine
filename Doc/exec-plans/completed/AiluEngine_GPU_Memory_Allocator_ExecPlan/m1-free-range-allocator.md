# M1 — Extract FreeRangeAllocator

**目标**：从已有 `Page` 提取纯区间分配算法。M1 单独通过后才允许接入旧 Page 或 GPU Heap。

**依赖**：M0 PASS。阅读 `Page.h/.cpp` 与 `DescriptorPage` 中的重复算法，保留原有双索引思想；不修改旧生产 Page 的调用路径。

## Implementation

### T1.1 接口与状态

建议一个 header + cpp，位置 `Framework/Common/FreeRangeAllocator.*` 或已有 Core Memory 目录。不依赖 DX12、线程、GPU 状态、Fence、具体物理内存、Page ID 或 Render 模块。

```cpp
struct AllocationRange
{
    u64 _offset = 0u;
    u64 _size = 0u;
};

class FreeRangeAllocator
{
public:
    explicit FreeRangeAllocator(u64 capacity);
    bool Allocate(u64 size, u64 alignment, AllocationRange &out);
    bool CanAllocate(u64 size, u64 alignment = 1u) const;
    bool Free(u64 offset, u64 size);
    u64 Capacity() const;
    u64 AvailableSize() const;
    u64 LargestFreeRange() const;
    u64 AllocationCount() const;
    u64 FreeRangeCount() const;
};
```

接口可按仓库风格微调；不引入策略模板、virtual、跨 allocator 的统一 IAllocator。返回 bool 语义：无法满足、非法输入返回 false，失败不修改已有状态或 `out`；metadata OOM 允许明确上抛/错误返回，但也必须不破坏状态。`capacity==0` 应明确拒绝构造或支持固定 empty allocator（选择一种并测试）。Offset 0 合法，不使用 signed -1 哨兵。

- `u64` 统一 capacity/offset/size/统计；alignment 是正的 2 的幂，默认 1。使用 checked arithmetic，禁止 `offset + size` 未检查溢出。
- 双索引：`FreeListByOffset = map<u64, FreeBlockInfo>`；`FreeListBySize = multimap<u64, offset_iterator>`；保留反向 iterator 供删除。使用经过验证的 iterator stability；若使用项目 `Map` 包装，先确认与现有 std::map 等价。不得让 metadata 通过自身分配造成递归。
- 记录 live allocation 精确 range（例如按 offset 索引）；`Free` 必须拒绝非原始 allocation、部分释放、重复释放、越界、零大小、与空闲范围相交。裸 offset/size 无法抵御同 offset 旧 handle 的 ABA，上层 owner 使用 generation/唯一 allocation ID，不能把裸 range 当长期句柄。
- 不使用内存块自身存储链表节点；被管理的 range 可能是 GPU 不可 CPU 访问的物理内存或 descriptor index。
- 禁止复制；如保留 move，双索引 iterator 跨容器移动必须经过验证；不需要 move 时优先稳定对象地址/禁止 move，避免不必要复杂性。
- 无内部锁，明确由上层保护。Debug 可提供 invariant check 与 snapshot；统计不要每次全表扫描。

### T1.2 Alignment-aware Best Fit

从 size 索引 `lower_bound(size)` 开始，按空闲区间 size 递增检查；一个 raw size 足够不等于 alignment 后仍可容纳。扫描候选直到第一个可用范围（相同 size 任选稳定规则，若要确定性选 lowest offset）。`CanAllocate` 与实际 Allocate 的可行性规则完全相同。

```text
for range in free_by_size.lower_bound(size) .. end:
    aligned = CheckedAlignUp(range.offset, alignment)
    if overflow or aligned < range.offset: continue
    prefix = aligned - range.offset
    if prefix > range.size or size > range.size - prefix: continue
    suffix = range.size - prefix - size
    remove original range from both indexes
    if prefix > 0: insert [range.offset, prefix]
    if suffix > 0: insert [aligned + size, suffix]
    register live allocation [aligned, size]
    available -= size
    out = {aligned, size}; return true
return false
```

上面是算法，不是异常安全实现顺序：需要先完成可能失败的 metadata 分配，或提供原子回滚；在任何阶段抛出异常均不得导致两个索引不一致、free range 丢失或 live record 半发布。Exact fit 不保留零长度节点，alignment padding 仍是可用 prefix/suffix，不计入本次 used。

复杂度：候选 lower_bound O(log N)，遇到 alignment 不可用可能扫描多个块；insert/erase 为 O(log N) 级别。不要为理论 O(1) 提前实现 TLSF、Buddy 或多级 size bins。

### T1.3 Free + Coalescing

验证 `[offset, offset+size)` 与原 live allocation 一致，再通过 offset 索引查前后邻居。合并左、右或两侧；最终仅插入一个非空范围，同时更新 size 索引和 available。先验证，再变更；对异常进行回滚。所有相邻 free range 必须合并。

关键不变量（Debug fixture 每步检查）：

```text
0 <= offset < capacity
size > 0 && size <= capacity - offset
live ranges disjoint; free ranges disjoint; live/free disjoint
union(live, free) = [0, capacity)
sum(free.size) = available
sum(live.size) + available = capacity
free_by_offset 与 free_by_size 一一对应
largest_free == max(free.size) 或空集合时 0
不存在可合并的相邻 free ranges
```

## Validation

新增独立 CPU smoke/unit test（例如 `FreeRangeAllocatorSmoke`，按现有 CMake 风格注册）。不需要 GPU，CI 可独立运行。

| Case | 核心验收 |
|---|---|
| RANGE-01 | 首次 offset=0、精确占满、剩余 0、分配失败不改状态、释放后恢复 |
| RANGE-02 | prefix-only、suffix-only、prefix+suffix、无剩余；alignment 1/256/4 KiB/64 KiB/4 MiB |
| RANGE-03 | 最小 raw block 不满足 alignment 时继续找；总空闲足够但无法连续分配时正确失败 |
| RANGE-04 | 左合并、右合并、双侧合并、互不相邻；乱序释放最终只有一个完整 free range |
| RANGE-05 | 0 size、0 alignment、非 2 次幂、越界、加法溢出、重复/部分/跨区间释放拒绝 |
| RANGE-06 | capacity >4 GiB 的纯算术用例、`u64` 统计、原 u16 截断场景；不真正分配数 GiB 内存 |
| RANGE-07 | 移动语义（若提供）、稳定 iterator、metadata allocation failure 注入（至少一个 split/free 中途失败） |
| RANGE-08 | 固定 seeds 的随机 allocate/free；小容量 bitmap oracle 检查可行性/覆盖，大容量区间 oracle 检查无重叠及最终容量恢复 |

随机测试建议每种 workload 至少 10 seeds × 10,000 operations，覆盖混合尺寸、对齐、长期碎片、极端 exact fit、清空。参考 oracle 应简单、独立，不能复用被测 FreeRangeAllocator 逻辑。发生失败输出 seed、操作序列、期望/实际区间并支持复现。

## Acceptance Criteria (Gate M1)

- [x] 所有 RANGE case 及随机 oracle PASS（Debug/Release）；错误输入/异常不改变有效状态。
- [x] 两索引同步、无零范围、合并正确、`u64` 大范围测试通过。
- [x] 无 DX12/Render/Fence 依赖；无旧生产 Page 行为变化；无新增全局状态。
- [x] 交付简短 API/invariants 说明、日志/JSON、代码 checkpoint；更新 `progress.md`，进入 M2。

## Actual outcome

**PASS (2026-11-30)**. See [m1-validation-report.md](m1-validation-report.md) and external M1/acceptance.json. Debug/Release independently pass RANGE01–08,200000 random operations/configuration and all split/free metadata OOM sites; Debug Engine build passes. Old Page and all production callers remain unchanged. Stage checkpoint is maintained in progress.md.
