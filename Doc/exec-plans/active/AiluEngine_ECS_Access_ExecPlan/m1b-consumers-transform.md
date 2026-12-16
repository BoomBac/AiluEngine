# M1B — Multi-component Access & Transform Fast Path

> 前置：M1A 已完成源码检查。仍不进行阶段性编译或性能测试。结束后按 `m1-implementation.md` 进入唯一常规 Debug 集成门禁。

## Purpose / Baseline / Relevant Files

现有 `Register::GetComponent<SrcT,DstT>(dense_index)` 每次先获取 Entity，再定位目标 manager 与组件；TransformSystem 已有 `_ordered_entities`，但每帧对自身 Transform、CHierarchy、父 Transform 重复查询。目标是减少 manager 定位和 sparse lookup，不改变数学、场景更新和可见性算法。

关键文件：`Entity.h/.inl`、`TransformSystem.h/.cpp`、`Scene.cpp`、`SceneRenderPreparation.cpp`。

## 1. Minimal Join

只增加轻量 typed 双组件 `ForEach`，或者符合项目命名且等价的最小接口。第一模板参数显式决定 dense 驱动顺序。不引入泛型 query 编译器、运行时 Query cache、自动挑选驱动、filter DSL、临时 entity 集合。

```cpp
template<typename SrcT, typename DstT, typename Func>
void Register::ForEach(Func &&func)
{
    auto *src_mgr = GetComponentMgr<SrcT>();
    auto *dst_mgr = GetComponentMgr<DstT>();
    if (!src_mgr || !dst_mgr) return;
    auto &src_components = src_mgr->View();
    const auto &entities = src_mgr->ViewEntity();
    for (size_t index = 0u; index < src_components.size(); ++index)
    {
        const Entity entity = entities[index];
        if (auto *dst_component = dst_mgr->GetComponent(entity))
            func(entity, src_components[index], *dst_component);
    }
}
```

提供 const Register 版本，传入 const component 引用，明确读写边界。Join 语义：组件存在的交集，以 Src dense order 遍历；不自动按 Enabled、Hierarchy、PendingDelete、Visibility 过滤。回调禁止结构变更导致正在遍历的 manager 失效（沿用现有 deferred/结构修改边界）；Debug 可用 structural revision 做低成本不变量检查，不引入每元素 release 开销。

使用 `ForEach` 的前提是原调用点确实需要组件交集且允许缺失时跳过。对于旧代码要求组件必然存在、需要原 dense_index、或按范围分片并行处理的场景，不要为统一 API 强行迁移；直接在外层缓存 manager、ViewEntity 和 dense storage，再按原规则进行 sparse lookup，通常更合适。只在借用有效范围内使用这些引用。

## 2. 热路径迁移范围

| 函数 | 实施 |
|---|---|
| `Scene::UpdateBounds` | 缓存 StaticMesh/CSkeletonMesh、Transform manager 与 EntityView；保留 enabled 检查、旧 index/order、全部 AABB 计算与 TLAS dirty 比较；不做增量更新 |
| `SceneRenderPreparation::BuildScenePrimitives` | 缓存需要的 manager、driver entity view；GI 收集、Renderable chunk 并行记录可复用外层只读引用；保留全部清空、inverse、GI、Primitive 生成、合并及上传逻辑 |
| `TransformSystem::UpdateTransforms` | 通过下面的 Update Plan 实现无需每帧实体查询的路径 |

只有 M0 发现同一明确热点里存在直接重复定位时才增加极少量调用点。不要扫描全项目批量替换所有 GetComponent；不改 `_pending_delete_entities`、Hierarchy Enable 的递归更新、资源 hash 或其他系统算法。

### 并行读取约束

`BuildScenePrimitives` 当前按固定 chunk 派发 jobs，capture manager/view 引用前确认其生命周期覆盖到所有 job 完成。保持已有 `Wait/Join` 和 Scene mutation/publication 协议；不能把局部引用交给超出其有效范围的异步任务。并行读取 `Find` 不会创建页、修改 vector 或 hash。若实际并发路径允许结构写入，先报告并修复最小既有边界问题，不用全局锁或 per-component atomic 掩盖。

## 3. Transform Update Plan

### 3.1 数据与生成方式

继续使用现有父节点优先的拓扑算法、`_entities` membership、`_ordered_entities` 和 hierarchy 校验；不重写层级结构或将 `std::set` 全部替换。

```cpp
struct TransformUpdateEntry
{
    u32 _transform_index = UINT32_MAX;
    u32 _parent_transform_index = UINT32_MAX;
};

Vector<TransformUpdateEntry> _update_plan;
u64 _observed_transform_storage_revision = 0u;
u64 _observed_hierarchy_storage_revision = 0u;
// 另保留现有 _observed_hierarchy_revision、_order_dirty 等。
```

可保留 `_ordered_entities` 作为生成拓扑的临时/现有缓存；不建立第二个长期权威 hierarchy。仅在计划失效时，将每个拓扑 Entity 转成 Transform dense index；父索引依据旧逻辑：hierarchy 存在、parent valid/alive、parent Transform 存在才使用。父 Transform 即使不在系统 membership 里，也不能擅自忽略原有访问语义。缺失自身 Transform 的条目按旧逻辑安全跳过或保持同等 invariant；循环层级按现有错误处理，不把异常拓扑变成越界索引。

### 3.2 失效条件（强制）

每次 UpdateTransforms 开头只做 O(1) 快速检查，至少覆盖：

| 失效来源 | 处理 |
|---|---|
| 现有 `_order_dirty`、HierarchyRevision、membership 改变 | 重建拓扑与 plan；保留旧 hierarchy_changed 数学语义 |
| Transform ComponentManager 的 structural revision 改变 | 重建 dense mapping（必要时拓扑）；包括 Create/Remove/Swap-and-Pop/Move |
| Hierarchy ComponentManager 的 structural revision 改变 | 重新确认父映射、拓扑；不得读失效的 parent 信息 |
| Reparent、CHierarchy 内容替换（包括 generic Copy） | 通过现有 TouchHierarchy/明确失效路径维护 |
| System membership 同数量替换 | 确保不是只比较 size；新增/删除或 membership 变化可触发显式 dirty/revision |
| Register/manager 被 Clone、替换、移动或新建 | 使计划失效；不能仅依赖 revision 数字相同。可直接让 Clone/assign 生成空 plan 并标记 dirty，必要时使用轻量 storage identity/version，不引入全局框架 |

M0 已审查的父关系写入路径、type-erased Copy/Remove、Scene/Prefab 操作必须在这里闭合。若发现直接改 `_parent` 却未 TouchHierarchy，最小修复该调用点；不要把任意组件内容写入都算作 structural revision。

**区别两种变化**：旧代码的 `hierarchy_changed` 可能强制 Transform 数学更新；新加入的 storage index invalidation 只是缓存失效。不要因为 dense storage 重排就无条件重新计算所有 Transform、推进 world_version 或重置插值。保留旧应强制更新的条件；仅重建索引计划时，继续让原 Dirty/parent world version 判定生效。真正的 hierarchy/membership 变化仍采用原语义。

### 3.3 热循环

```cpp
auto &transforms = transform_mgr->View();
for (const auto &entry : _update_plan)
{
    auto &transform = transforms[entry._transform_index];
    const auto *parent = entry._parent_transform_index != UINT32_MAX ? &transforms[entry._parent_transform_index] : nullptr;
    // 迁移现有 parent_world_changed、ResetRenderInterpolation、Dirty 判定与矩阵更新逻辑。
}
```

- 每帧只定位一次 Transform manager；热循环不再查询 Entity/CHierarchy/parent manager，也不做 Hash Lookup。没有 stale dense index 的兜底慢查询；发现版本失效应在循环外重建。
- 仅缓存 u32 dense index；不缓存跨帧 Transform* 或 dense vector element address。即使 reserve 未改变 index，指针也可能失效。只在本次合法 Update 的范围内获取 storage 引用。
- 保留现有 `Transform::ToMatrix`、`Transform::Combine`、父子乘法顺序、local/world dirty、`_world_version`、`_cached_parent_world_version`、`_prev_*`、`_render_*`、`_reset_render_interpolation`、fixed_update 语义。不要在本轮将全量扫描改成 Dirty Subtree，也不要重新计算之前未变化的历史状态。
- 如果原循环有异常路径（缺少组件、无效/循环层级），保持其有效保护；Debug 可检查索引与 Entity 一致、parent-before-child，不增加 Release 每项验证负担。

## 4. 源码检查点 / Validation

- [ ] ForEach/Join 的 const、交集、顺序、enabled 语义及无分配得到审查。
- [ ] Scene/Renderer 热路径只改查询，AABB/Primitive/GI/Draw/可见性/TLAS 等原有工作不被跳过；并行读取借用生命周期正确。
- [ ] Transform Update Plan 对结构变更、重排、membership、层级与 Registry 替换全部有失效路径；Clone 没有复制可失效裸指针/旧 plan。
- [ ] Transform 数学与 Dirty/插值语义和旧实现逐段对照，未引入场景增量算法。
- [ ] 补齐 T1 Join 与 T2/T3 必需正确性断言；检查整个 M1 diff、命名/格式、CMake test target 接入后，标记 SOURCE_REVIEWED。

随后按 `m1-implementation.md` 执行集成 Debug 构建及实际 T1/T2/T3 验收。M1 未通过，不进入 M2。
