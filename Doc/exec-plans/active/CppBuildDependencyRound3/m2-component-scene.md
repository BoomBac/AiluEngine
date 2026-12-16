### M2 — 组件声明合同与 Scene 边界（任务 3、4）

#### M2.1 提取 ComponentTypes.h

将当前 Component.h 约 62–108 行原样迁移到 `Scene/ComponentTypes.h`：`StableComponentTypeId`、`ComponentTypeInfo`、`RegisterComponentType`、`GetComponentStableName`、`GetComponentTypeId<T>`、`HashString`、`DECLARE_COMPONENT`。沿用 `Scene/EntityTypes.h` 中已有 `ComponentTypeId`，不要重复定义。

- 最小依赖为 EntityTypes、Api/Types、String/StringView、FnvHash 与必要标准头；不引入默认组件、Camera、Mesh、Terrain、Type 或完整 Registry。
- 原 `HashString` 的 FNV 偏移常量、按 byte 处理、`StaticStableTypeId()`、`StaticTypeName()`、`GetComponentTypeId<T>()` 的局部静态缓存全部保持。现有 RegisterComponentType 的定义和唯一注册中心不改变。
- Component.h 显式 include 新合同；Physics2DComponents.h 用新合同替换 `Scene/Component.h`，补反射宏及自身值类型头。其他只需要声明合同的用户一并替换。
- AssetDocument.h 仍可能真实需要默认组件；不为追求图表删除其合法 include。不要把所有组件整体搬到新合同。

#### M2.2 Scene.h 脱离 Component.h（优先保留 API）

当前唯一显著 inline 完整组件需求为：

```cpp
auto GetAllStaticRenderable() const { return _register.View<ECS::StaticMeshComponent>(); }
```

源码核对：Register::View<T>() const 返回 `const auto&`，ComponentManager<T>::View() 返回 `_comps`（`Vector<T> = std::vector<T>`）；Scene 的 `auto` 按值推导，原接口返回一个 Vector 副本，而不是引用。此前源码包中未发现外部调用，但不据此删除 API。

推荐实现：

```cpp
// Scene.h: 在 Ailu::ECS 声明 struct StaticMeshComponent;
Vector<ECS::StaticMeshComponent> GetAllStaticRenderable() const;

// Scene.cpp: 显式 include Scene/Component.h
Vector<ECS::StaticMeshComponent> Scene::GetAllStaticRenderable() const
{
    return _register.View<ECS::StaticMeshComponent>();
}
```

返回类型声明可借助 std::vector 不完整元素支持；不得在头内构造、析构或触发其成员实例化。调用该接口的 SDK 消费者在实际使用返回值时需要完整组件定义，记录这一 include 迁移要求。确认 AHT 是否处理此签名及 Scene 导出；若无法静态证明成立，不得改成 span/ref、删 API 或改成不同查询语义；保持该边并记录最小 blocker。

其余迁移：显式声明 `Render::Mesh/Material/GPUBuffer`；检查 `ECS::CHierarchy` 已有声明；原本依赖 Component 全局 using 的 `Mesh/Material` 名称改为明确限定名（同类型，不改变 ABI）。直接包含 Object.h（Scene 继承 Object）、Transform、BVHBuilder（Vector<BVHNode>）及 Physics3DCollisionConfig、PrefabInstance 等真实值合同；只保留必要头。Scene.cpp 和操作具体组件的系统/Editor 端补 Component.h 或已存在的窄组件头。

**静态 Acceptance Criteria：** ComponentTypes 不可达默认组件聚合；Physics2DComponents 不再直接/间接因声明宏进入 Component；比较所有迁移 DECLARE_COMPONENT 宏参数、stable 字符串和注册定义；Scene 不再 include Component（或记录上述明确 blocker）；原 View 的复制语义及 API 不变；generated 和 AHT 路径已核对。通过后进入 M3；若单项因外部约束无法完成，撤回该单项不安全改动并登记 deferred，不能声称该项已通过。

