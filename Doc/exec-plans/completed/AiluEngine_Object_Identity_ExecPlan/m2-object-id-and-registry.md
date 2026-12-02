# M2 — ObjectId / ObjectRegister / 全仓库迁移

## Purpose / Scope

将 Object 实例身份一次性升级为不可变的 64-bit ID，完成所有真实消费者的迁移。此阶段是一个原子代码改动边界：不先留下 `ID(u32)` / `HashCode()` 兼容层，再逐步适配。M1 已清除 shader 特殊 ID 与打包 hash。

## Implementation

### T2.1 — Core ObjectId 与唯一生成器

优先在现有 `Engine/Inc/Framework/Core/Types.h` 定义，无需创建 Identity subsystem：

```cpp
using ObjectId = u64;
inline constexpr ObjectId kInvalidObjectId = 0u;
```

在 `Object.cpp` 的 Engine 唯一实现位置生成 ID（下为参考实现，命名遵循仓库）：

```cpp
namespace
{
    ObjectId AllocateObjectId()
    {
        static std::atomic<ObjectId> s_next_id{1u};
        auto next_id = s_next_id.load(std::memory_order_relaxed);
        for (;;)
        {
            if (next_id == std::numeric_limits<ObjectId>::max())
                throw std::overflow_error("ObjectId exhausted");
            if (s_next_id.compare_exchange_weak(next_id, next_id + 1u, std::memory_order_relaxed, std::memory_order_relaxed))
                return next_id;
        }
    }
}
```

- 示例保留 `UINT64_MAX` 为耗尽状态，实际有效区间 `[1, UINT64_MAX-1]`；不需要再增加公开 sentinel。
- 不用 `fetch_add` 后检查溢出来实现（并发边界可能已经回绕）。失败时不注册对象；构造失败消耗一个 ID 是允许的。
- 生成器不受 `ObjectRegister::Initialize/Shutdown`、Project 切换或 EngineRuntime 重启影响。单一 Engine 定义，禁止 header 内跨 DLL 独立 counter。
- `memory_order_relaxed` 仅用于唯一数值分配，不承担对象发布或 Registry 可见性同步。

### T2.2 — Object 的实例身份与 special members

参考最终接口（保留真实 reflection 宏、friend、Name、OnPropertyChanged 等现有行为）：

```cpp
class Object : public std::enable_shared_from_this<Object>
{
public:
    Object();
    explicit Object(const String &name);
    Object(const Object &other);
    Object(Object &&other);
    Object &operator=(const Object &other);
    Object &operator=(Object &&other);
    virtual ~Object();

    [[nodiscard]] ObjectId ID() const noexcept { return _id; }
    bool operator==(const Object &other) const noexcept { return _id == other._id; }
    bool operator<(const Object &other) const noexcept { return _id < other._id; }

private:
    const ObjectId _id;

protected:
    String _name;
};
```

- `_id` 为 private const，删除 setter 和 `_hash`，删除 Object `HashCode()` 而不是替换成返回 ID 的兼容函数。`_id`、旧 `_hash` 不再 `APROPERTY()`；保留 `_name` 的既有 reflection 与编辑行为。
- 建议将 `_id` 声明顺序置于 `_name` 之前，使默认名字基于实际 ID，而不是再读取全局 counter。构造先成功初始化必要数据，再注册一次。注册失败时 rollback；派生类构造抛出时基类析构正确注销。
- Copy construction：新 ID，新注册，复制名称/业务数据，不复制 `enable_shared_from_this` 的绑定或 Registry reference edges。
- Move construction：同样新 ID；源对象的 ID 和注册不变，仅移动数据，源对象可合法析构；若 M0 确认无移动用途，可删除相应派生类 move，而不是承诺地址/身份转移。新对象的注册可能分配内存，因此不可标记 `noexcept`。
- Copy/Move assignment：目标 `_id`、地址、Registry、owning relationship 不变，只更新可复制/移动的业务状态。自赋值安全，不将 source `shared_from_this` 状态复制给 destination。允许 source name 变为 moved-from 状态。
- `Object::~Object` 注销时不分配内存、不持锁调用任意 Object 业务虚函数。失败采用项目断言/明确错误策略，不抛出异常穿过析构。

派生类审计必须具体落实：

- `Mesh` 当前默认 noexcept move。根据实际使用删除，或改为可抛出的新实例 move；不为保留 noexcept 而让新对象继承旧 ID。检查 `SkeletonMesh` 等派生类。
- `Camera` 现有自定义 copy/assignment 保持其既有语义；snapshot 的新 Object ID 与保留的逻辑 RuntimeId 分离。
- 检查真正按值存放的 `Vector<Object>` / value-owned 派生类。容器重新分配会构造新实例，不能假定 ObjectId/地址保持；若业务要求稳定身份，改用现有 `Ref` / `Scope` 或已有稳定 owner，不能通过转移 ID 绕过规则。无需全面重构不相关 value types。
- 若有 `std::is_nothrow_move_constructible`、reflection constructor 或排序逻辑依赖此前行为，按 M0 表调整或删除不合适的 move，不隐藏异常。

### T2.3 — ObjectRegister

目标不是新建 ObjectHandle registry，而是让已有非 owning 索引真正满足 identity 契约。

建议内部保留最小两类索引：`ObjectId -> Object*` 与 `Object*` 的地址集合（`Alive` 可用于判断一个未经类型确认的地址是否属于 Object，因此不能先解引用）。使用现有 map/set 或等价 STL 容器；使用统一 mutex，不以 lock-free、shared_mutex 等优化为目标。

- `Register`：验证非空、非零 ID，`try_emplace` 不覆盖其他实例；检测重复地址/ID；两个索引与必要的引用表更新必须是事务性的。如果后续插入因 OOM/异常失败，撤销本次成功插入。不得把另一个对象的旧记录擦除。
- `Unregister`：使用 `_id` + pointer 精确匹配；移除所有自身索引及对应关系。若保留 reference edges，必须从入边与出边的对应端清除，避免悬空引用。无隐藏强引用、无对象析构回调、无重入 allocator 查询。
- `Find(ObjectId id)` / `Alive(...)` 与写操作使用相同同步；无效/不存在 ID 返回 null，`Alive` 不解引用未知指针。查找成功不等于返回指针在解锁后仍安全；调用者须已持有合法 owner 或在明确静止期。不得给 allocator 暴露通过 ID 获取/延长对象生命周期的依赖。
- 构造注册/基类析构注销不构成派生类 ready 证明。保留现有资源发布机制；不能在 background thread 遍历裸指针然后读取任意 Object 字段作为诊断。
- 如 M0 证明引用关系 API 无实际调用，删除 `_global_references/_global_references_by` 和对应接口，减少每 Object 注册开销。如确有使用，优先存 `ObjectId` 集合，接口返回独立值快照或明确的受限访问，不继续返回解锁后可失效的内部容器引用；不新增引用追踪/图查询系统。删除 `ObjectPtrCompare` 等只在确认无其他用途时进行。

#### Registry 初始化/关闭

现有 `ObjectRegister::Get()` 未同步懒分配，且 `Type : Object`、generated function-static Type owner 等可能跨显式 shutdown 生命周期。按 M0 已确定策略实现：

- 推荐：Engine `.cpp` 内 function-local static Registry，容器明确使用独立于引擎 Allocator shutdown 的普通存储；线程安全首次初始化。若采用此策略，清理原 AL_NEW/AL_DELETE 管理和仅为旧生命周期存在的无效 Init/Shutdown 调用；可保留实际有诊断/cleanup 职责的生命周期入口，但不能留兼容 no-op 接口。
- 必须确认 Engine DLL/Editor/插件与静态 Type 对象析构顺序。如果无法保证，采用现有显式生命周期边界，定义 shutdown 后迟到析构的安全规则与存活 metadata 清理策略；不让 `Get()` 在退出阶段重新构建 Registry，不对已销毁容器加锁。不要创建永久泄漏的 singleton 作为 workaround。
- 只统计/修复新增的身份、索引与生命周期回归；既有 process-lifetime Type metadata 留存须明确区分，不宣称所有 Type 已被释放。禁止提前清理仍有真实 live owner 的 metadata、误删 generated static owner、或改变 type identity。
- 如果参考 `Vector/Map` alias 后续会接入自研 Allocator，应确保 Registry 自身元数据不会被 owner tracker 递归追踪，也不晚于底层 allocator 被释放。

### T2.4 — 全面迁移真实 ObjectId 消费者

按 M0 表执行，不保留旧 API 或 u32 narrowing。重点：

| 区域 | 具体修改 |
|---|---|
| ResourceMgr | `ResourcePoolLut` / `_object_to_asset` / `Get<T>(object_id)` / unload/reload 临时集合 / 所有 lookup 和 iterator key 改 `ObjectId`；原 Guid/AssetHandle 不变 |
| ObjectRegister | Find、map key、引用关系、临时变量、返回值全部匹配 `ObjectId` |
| PSO / Shader | `GraphicsPsoRequest::_shader_id/_pixel_shader_id`、compute variant update map、draw/material shadow variant cache、M1 recording identity 字段等真实 shader ObjectId 全宽；snapshot `_runtime_id`、revision、canonical content key 不改 |
| Render cache | SceneRenderPreparation、Renderer、RenderPipeline、FrameResource 等身份型 `scene.HashCode()`/`material->HashCode()` 改为 `ID()`；检查 cache key 生命周期、scene reload 和 camera view 区分 |
| Editor / Automation | ResourceBrowser、Inspector、FrameDebugger、PickPass、脚本与日志等真实 ObjectId 变量/序列化传输全宽；`std::format` 或与 u64 匹配的格式化，不用 `%u`；UI widget ID 不得截断实际业务 key |
| Tests / plugins | 真实 ObjectId 调用、临时变量、DLL ABI 使用者全部重建；不修改无关类型 ID |

`HashCode()` 迁移要求逐个分类：

- 纯实例 key → `ID()`。
- 内容 hash / 修改检测 → 保留原有内容 hash/revision 机制或使用当前已有正确的专用版本字段。不可仅改为 `ID()` 让内容变更失去 invalidation；若查明是真实缺口，最小修复或记录可验证的后续任务，不能隐瞒。
- Camera logical/temporal key → `RuntimeId()` / 已有 `RenderViewId`，不改用 ObjectId；保留 camera copy assignment 的现有 temporal generation 规则。
- 资产跨进程/文件持久化 → `Guid` / 已有资产身份；不写入运行时 ObjectId。UI/automation 需要显示 runtime ID 时可输出，标明 scope。
- HLSL `CBufferPerObjectData::_ObjectID` 实为 picking/ECS 编码等非 ObjectId 路径，保持 GPU ABI；ECS ID、descriptor index、capture-local id 不迁移。

### T2.5 — Reflection / 序列化 / 构建

- 只修改 reflection 输入 header，使用正常 AiluHeadTool/CMake codegen，不手改 `.gen.h/.gen.cpp`。
- 审核生成后的 Object properties 不再含 `_id/_hash`；其它 Object/derived properties 正常生成，`_name` 仍可使用。不要新增 editor editable runtime ID property。
- 当前版本保存/加载、复制/实例化资产/对象获得新运行时 ID，不从旧字段、Asset GUID 或 hash 恢复它。历史文件不要求旧 schema 兼容；若实际存在旧 runtime 字段，按 README 范围处理、记录影响。不可因此修改 Asset GUID/实体 GUID 或其它持久业务内容。
- 所有改动聚合后执行一次 `cmake --build --preset build-debug`，包括 codegen 与 Engine/Editor、已启用的目标。必要测试目标按实际 CMake 补充；不要连续重复完整构建，不执行 clean build 或 build-develop。编译错误集中修复后做增量构建。

## Validation — Object identity 最小测试

优先新增一个轻量 `ObjectIdentitySmoke`（或扩展适当已有测试），复用 `Test/CMakeLists.txt` 的现有测试配置；纯 CPU，不初始化 Graphics。以下断言是最低覆盖，不需要庞大 benchmark 或测试框架。

| Case | 必须验证 |
|---|---|
| OBJ-01 Type / uniqueness | `decltype(Object::ID())` 为 `ObjectId`；创建、销毁、重复创建非零且不同；不同实例的 `operator==` 不等；同名对象仍有独立身份 |
| OBJ-02 Copy/Move | copy ctor 新 ID；copy assignment 保持目标 ID；若支持 move，move ctor 新 ID 且源 ID/注册不变，move assignment 保持目标 ID；自赋值；scope 结束只注销自身 |
| OBJ-03 Registry | Find/Alive 正确；删除后旧 ID 查找为空；重复注册被拒绝/幂等策略不覆盖其他实例；引用边若保留则删除一端后反向关系正确；无 `Ref` 保活副作用 |
| OBJ-04 Concurrent | 例如 4 个 worker 各 256 次构造/查找/析构，在 owner 存活范围内检查，汇总 ID 无重复。线程与 Registry lock、init/shutdown 约束真实，不能以只测试原子计数替代 Object 注册路径 |
| OBJ-05 64-bit | 通过 `ObjectId` 类型与负向查询验证真实 lookup 不截断：已知 live ID 的高 32 bit 改变后，查找必须不命中旧对象；覆盖 Registry 和 ResourceMgr lookup（后者也可留 M3 集成验证）；生成器耗尽可使用独立纯数据 counter 测试，不在生产中恢复 setter/seed 接口 |
| OBJ-06 Reflection | 运行时 `Type` 元数据无 `_id/_hash`，名字等业务字段仍存在；反射无法写 ID；当前版本序列化往返时业务值保留、对象身份不同 |
| OBJ-07 Lifecycle | 创建/销毁派生实例、构造失败、正常 init/shutdown（以及现有 static Type 晚析构路径）不产生重复/悬空索引，不在 allocator shutdown 后访问已销毁存储；仅当真实存在可重启流程时验证重启，不为测试虚构新生命周期 |

`CameraTemporalHistorySmoke` 必须继续通过。更新其中的 `const u32 object_id` 等为 ObjectId；删除对旧 HashCode 的断言，保留 ObjectId / Registry / RuntimeId 的语义断言，不能降低原测试强度。若存在 Mesh move 真实调用，增加对应最小 move/数据不丢失验证。

## Acceptance Criteria

- [x] ObjectId 为唯一不可变运行时身份，无可写/反射/兼容 API；基类 special members、派生类策略和 Registry 生命周期有明确实现。
- [x] 全仓库真实 ObjectId 消费者已完成迁移；M0 表逐项关闭，所有同名异义 ID 按域保留，不存在已知的隐式窄化/旧 hash 有效调用。
- [x] Codegen 结果正确，`git diff --check` 通过，`build-debug` 编译/链接通过；未使用旧 DLL 或跳过代码生成。
- [x] OBJ-01～07 对适用实际路径通过；集成验证中 ResourceMgr 高位 lookup 若未运行，记录待 M3 确认项，不能将其提前标 PASS。
- [x] CameraTemporalHistorySmoke 通过；正常退出无新增生命周期错误。记录 M0 已知静态 metadata 留存与本次新问题的区别。
- [x] progress 更新后进入 M3；不得因为 build 成功而跳过身份行为测试。
