# M1A — Paged Sparse Storage & Register Fast Access

> M1 的实现子步骤，不单独编译和采样。完成下述源码检查后进入 M1B；真正的运行时验收统一在 `m1-implementation.md`。

## Purpose / Baseline / Relevant Files

`Engine/Inc/Scene/ComponentManager.h` 当前使用 `_comps`、`_entities` 与 `std::unordered_map<Entity,u64> _lut`；GetComponent/GetIndex 命中时有重复哈希查询。`Entity.h/.inl/.cpp` 已有 64-bit Index/Generation、按 TypeId 定位 `_mgrs`、实体 Signature 与 free index queue，但禁用组件仍用哈希，`IsAlive` 没有 occupancy 判断。

不增加新 Entity ID。保留现有公共 typed/type-erased 查询、Dense 遍历和回调顺序。

## 1. SparseIndex（固定设计）

推荐新增内部小型 `Engine/Inc/Scene/SparseIndex.h`。每页 1024 个 u32、4 KiB；Page Table 按最大使用 Page 增长，页按需分配，初始化为 UINT32_MAX。不在普通 Erase 时释放页，避免频繁抖动；整个 manager 销毁释放。项目实际最大 Entity Slot 数为 `kMaxEntityCapacity = 1'000'000`，校验 `0 < index < kMaxEntityCapacity`（保留 index 0 invalid）。不预分配百万项/每组件，也不选 flat/paged 双策略。

接口示意（采用实际项目的 RAII、Vector/Array 和分配器，非要求逐行复制）：

```cpp
class SparseIndex
{
public:
    static constexpr u32 kPageShift = 10u;
    static constexpr u32 kPageSize = 1u << kPageShift;
    static constexpr u32 kPageMask = kPageSize - 1u;
    static constexpr u32 kInvalidIndex = UINT32_MAX;

    u32 Find(u32 entity_index) const noexcept;
    void EnsurePage(u32 entity_index);                  // 唯一可能增长/分配的路径
    void SetExisting(u32 entity_index, u32 dense_index) noexcept;
    void EraseExisting(u32 entity_index) noexcept;
    SparseIndex Clone() const;                         // deep copy，不能共享可写页
    CpuPayloadUsage GetCpuPayloadUsage() const;

private:
    using Page = std::array<u32, kPageSize>;
    Vector<std::unique_ptr<Page>> _pages;
};
```

`Find` 检查 index、page table 长度、page 是否存在；miss 直接返回 sentinel。`SetExisting` 只操作已存在页，不分配；用于 Create 的最终发布、Remove/Move 更新。不要将非法 key 自动变成正常 key；结构写入遇到不变量违反应使用项目已有错误机制安全失败。

内存统计包含 page table 的已用/预留容量、各页实际 4096 B payload，避免与已有 allocator accounting 重复合计。说明实际 allocator overhead 若不可得；不要继续使用 `_lut` 的 hash entries 口径。

## 2. ComponentManager 数据结构与查询

```cpp
private:
    Vector<T> _comps;
    Vector<Entity> _entities;
    SparseIndex _sparse;
    u64 _structural_revision = 1u;
```

索引及 generation 校验：

```cpp
u32 FindDenseIndex(Entity entity) const noexcept
{
    const u32 dense_index = _sparse.Find(EntityIndex(entity));
    if (dense_index >= _entities.size() || _entities[dense_index] != entity)
        return SparseIndex::kInvalidIndex;
    return dense_index;
}

T *GetComponent(Entity entity) noexcept
{
    const u32 index = FindDenseIndex(entity);
    return index != SparseIndex::kInvalidIndex ? &_comps[index] : nullptr;
}

const T *GetComponent(Entity entity) const noexcept
{
    const u32 index = FindDenseIndex(entity);
    return index != SparseIndex::kInvalidIndex ? &_comps[index] : nullptr;
}
```

`FindDenseIndex` 必须比较完整 Entity，而非仅 EntityIndex。`GetIndex` 保留原 `i64`/`-1` miss 契约，显式 signed cast（避免 sentinel 经 unsigned 三元转换）。`GetComponentPtr` 统一复用该查询，不绕开 generation 校验。Register const 模板查询必须选择 const manager/getter，不在查询中修改容器；保留现有 type-erased mutable pointer 公共接口，不为本轮引入大范围 const API breaking change。`GetEntity`、operator[]、Count、View 保持既有语义。

## 3. 结构写入不变量与顺序

所有公开结构操作结束时：

- `_comps.size() == _entities.size()`；每个 dense entry 的 Entity 非 invalid，Sparse[EntityIndex(entity)] 指向其唯一 dense index。
- 单一 EntityIndex 不能同时存在两代组件。Create 即使收到 stale generation/重复 Entity，不能覆盖已存在 index 的映射。仅检查 `FindDenseIndex(entity)==invalid` 不充分；还要判断 raw sparse slot 未被占用。有效结构操作由 Register Alive 校验及合法结构变更边界保护；Release 下也不得出现重复发布。
- 成功插入、删除或重新排列后推进 `_structural_revision`（一次操作一次，no-op 不推进）。容量变化本身不改变 dense index，但任何存储指针可能失效。清空、替换等若本地存在也必须覆盖。

### Create

1. 检查 index、合法 Entity/容量、raw sparse slot 未占用。合法 Register 创建必须通过 `IsAlive`。用项目现有断言/错误契约在 Release 安全处理违反不变量；不得在失败后仍插入。
2. 提前 EnsurePage，并保证 `_entities` 有 append 容量；不要将 `reserve(size+1)` 用于每次插入，保持摊销增长（现有 Vector 语义）。
3. 构造 component；失败不发布 sparse/dense entity。之后 append Entity 与 SetExisting（无需分配），推进 revision。
4. 若新分配了空 Page 后 component 构造失败，允许空页保留，但逻辑映射不得变化。审查 Create forwarding 是否存在容器内引用 alias（特别是 CopyComponent）；确需复制时先生成独立副本或使用已证明安全的 vector 语义，不要在扩容后解引用失效指针。

### Remove / EntityDestroyed

使用 `FindDenseIndex(entity)`。miss 不修改任何数据（包括 stale generation 不能擦除新代 slot）。Swap-and-Pop：将末尾组件移动到删除位置，同步 Dense Entity 与被移动实体的 Sparse Index，清除被删除 Entity 的 Sparse Index，再 pop 两个 dense 数组。更新 existing page 不得分配。移除末尾是特例，不重复移动自己。

保留现有组件移动/析构契约，审查实际 T 的 move/assignment 是否可能 throw；不要引入跨映射半发布。不要为了泛化到任意用户类型而新增大型事务框架，也不要无依据强制全部组件 `noexcept`。至少确保成功操作的映射不变量，非法参数/分配失败路径不产生脏映射；现有组件若有真实异常安全风险，记录并进行最小修复。

### Move / MoveToFirst / MoveToLast

保留原「移动并平移中间元素」语义，不用 swap 代替。每个被移动的 Entity 的 sparse value 都应同步更新；处理 src == dst、正向/反向、空集合和越界契约。只有成功的重排推进 revision。查明现有调用者是否依赖顺序。

### Clone / CopyComponent

Clone 深拷贝所有页与 dense 数组；不共享可写索引页，不共享组件容器，保留原组件成员自身的 copy 语义（不要把资源引用错误地深拷贝成新资产）。`CopyComponent` 保留「新建返回 true，覆盖已有组件返回 false」的既有契约；source == target 按现有含义作为不改变结构的操作安全处理。创建目标时防止源指针在 Vector 扩容中失效。不得漏掉 generic `GetComponentPtr`、`RemoveComponent`、`EntityDestroyed` 等虚函数。

### Mutable View / Structural Revision

增加只读 `StructuralRevision()`。审查所有可写 `View()` 的调用者：允许修改组件内容，不允许直接 resize、erase、sort、swap 或破坏 Dense Entity 对齐。真正重排/增删经 ComponentManager/Registry 的结构 API，避免版本漏报。若个别现有调用必须迁移，只做最小调用点改造；不引入通用借用系统或重写所有 View 类型。`EntityView()` 保持只读身份视图。

## 4. Register：Entity Slot 元数据

保留现有 `_entity_signatures`、`_entity_generations` 与 `_free_indices`，改造：

```cpp
Vector<Signature> _disabled_components;   // 与 entity slot 对齐；仅存组件 disabled mask
Vector<u8> _entity_alive;                 // 0 = free/unallocated; 1 = allocated
```

不再使用 `std::unordered_map<Entity, Signature>`。按现有 128-bit Signature 估算 1M slot 的 mask 约 15.26 MiB、alive 约 0.95 MiB（按实际 sizeof/capacity 统计，不在初始化时预分配最大容量）。

生命周期规则：

- `GrowPool`：同步增长 generations、signatures、disabled、alive；新 slot Alive=0/Signature empty/Disabled empty，index 0 保留无效；不要在数组准备完成之前发布新的 free index。分配失败不让各数组对齐关系或 free queue 失效；采用最小局部处理并沿用既有容量增长规则。
- `Create`：成功取到合法 free slot 后，清除 signature/disabled，标记 alive，再返回当前 generation 的 handle；计数一致。
- `IsAlive`：index 合法、alive!=0、generation 完整匹配且非零。已分配但没有 component 的实体也是 alive；free slot 即使 generation 匹配也不是 alive。
- `GetAliveEntityByIndex`：直接按 occupancy 返回当前 generation handle 或 invalid；审查此前依赖 Signature.any() 过滤的工具/序列化/自动化调用者，若需要“有组件”语义在调用端显式过滤，不无意改变扫描结果。
- `Destroy/Destory`：保留旧入口及 deferred destruction 语义，先按现有顺序处理组件/系统/层级及回调（如果原有通知仍需读实体，不提前破坏契约），最终清除 disabled/signature、alive=0、推进 generation（0 保留 invalid）、计数、发布到 free queue；重复/过期 destroy 不增加 free slot，不误删新代对象。generation wrap 处理保持既有策略，说明其理论限制。
- `CreateBatch/DestroyBatch/FlushDestroy` 保持行为，使用同一生命周期路径。
- 全部 Register copy/move ctor、copy/move assignment、`operator==`、内存统计更新；禁止漏掉新数组。克隆的 Scene/Registry 独立，移动后的源对象保留项目规定的可析构/可重新初始化状态。不要在本任务顺便重新定义 callbacks 或 pending destroy clone 的全部语义。

## 5. Register：组件 Enable 与查询

```cpp
template<typename T>
bool Register::IsComponentEnabled(Entity entity) const
{
    if (!IsAlive(entity)) return false;
    const u32 index = EntityIndex(entity);
    const ComponentTypeId type_id = T::StaticComponentTypeId();
    return _entity_signatures[index].test(type_id) && !_disabled_components[index].test(type_id);
}
```

实际代码保留 ComponentTypeId 合法范围约束（128 bit）；不把非法 type_id 交给 bitset.test。`SetComponentEnabled` 不对缺失组件或旧 handle 写入；只改对应位。不要将 Entity Hierarchy Enable 和 Component Enable 合并，它们是不同语义。

`RemoveComponent<T>` / `RemoveComponentType` 清除对应 disabled 位，destroy/重用清空整个 mask；`CopyComponent` 复制源组件 disabled bit（源没有 disabled 时清除目标位），与原有 generic copy 的 added/updated、signature、callbacks、system membership 顺序一致。`GetComponent` 对 disabled 组件仍返回组件；HasComponent 不等同于 IsComponentEnabled。`HasComponentType`、`GetComponentInstance`、`GetEntityComponentTypes` 维持现有 contract；不强制一刀切把所有 type-erased 工具改成另一套机制。

正常 typed 查询优先保留 `_mgrs[type_id]` 的现有向量查找，通过新 manager 完整 handle 校验；不要无意义地叠加多次 signature、alive、sparse 校验。公共访问必须安全，内部快路径也不能漏 generation/合法读边界。保留现有 `_sys_signatures`、`System::_entities` 和系统调度顺序。

## 6. 源码检查点（不运行测试）

- [ ] grep 确认 ComponentManager 不再使用 Hash LUT，Register disabled 无 map API 残留；不清理 unrelated hash 容器。
- [ ] 每个 Create/Remove/Move/Clone/type-erased 路径保持 dense/sparse、generation、signature 和版本一致。
- [ ] 所有 Slot 数组生命周期同步；free slot 与空实体语义有明确断言。
- [ ] 内存统计与项目容器/分配器约定一致，Clone 无可写共享；无额外 per-lookup 锁和分配。
- [ ] 新增/补齐 M1 集成 smoke 中 T1 的必要断言。只更新 progress 为 SOURCE_REVIEWED，不声称已编译/运行通过；继续 M1B。
