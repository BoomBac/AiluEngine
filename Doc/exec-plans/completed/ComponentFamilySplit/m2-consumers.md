### M2 — 全仓库消费者迁移与依赖收敛

**目标：** 让组件拆分真正缩小依赖域，而不是换一个聚合头继续传播。

1. 重新枚举全仓库第一方 `Component.h` include（包括相对路径、引号/尖括号、不同大小写路径和条件分支）。以类型定义及使用点为依据逐个替换，按完整类型、引用/指针、模板实例化、反射/枚举、inline 函数和仅 ID/宏六类判断依赖需求。
2. 优先公共头，再 CPP/inl；检查没有直接 include 却通过其他头隐式获得组件、Camera、Mesh、Type、Serialize、Terrain、Audio、Math 等定义的文件。只补真实所有者头，不把兼容聚合作为兜底。
3. 典型目标映射（不是机械替换规则）：

| 消费者 | 迁移方向 |
|---|---|
| TransformSystem / TransformGizmo | Core；其他实际需要族单独 include |
| ScriptAnimator / AnimationSystem | Animation；实际操作骨骼时加 Mesh/Core |
| ShadowSystem / LightUnits.h | Light；实际 Camera/Transform 消费者补对应族 |
| Render/Environment.h | Environment；其他值类型直接引用所有者头 |
| ScriptVfx / Vfx Inspector | Vfx；必要时 Core |
| AudioSystem | Audio；如果使用空间变换则 Core |
| Physics3DAuthoring / PhysicsSystem | Physics3D、Core、必要的现有 Physics2D 头 |
| Physics2DComponents.h | ComponentTypes；保持上一轮成果 |
| DDGI / Surfel / Probe Inspector | GI；按需 Core |
| SceneCommand.h / Undo.h | 按实际模板及值成员引入；仅 Entity 或组件 ID 用窄合同 |
| 单组件 Inspector、脚本绑定源 | 对应组件族；不继续获取全部组件 |
| AssetDocument.h | 直接包含真正需要的 Light、Script、Environment、GI 等族；仅引用/指针的组件用合法前向声明；检查现有 Camera/Physics3D/Mesh 签名 |
| Component.cpp | 具体实现需要的族及资源定义；不必机械拆 CPP |

4. AssetDocument 必须专门审查：旧版本存在 `Vector<ScriptPropertyData>`、`LocalFogVolumeComponent` 值成员、GI/Environment 枚举默认值、Light 内联 Capture/Apply 和多种 ApplyTo/Restore 引用签名。第三轮后实现位置可能改变；按当前真实完整类型要求处理，不重做序列化迁移，不将值字段改指针。保证旧资产迁移、字段、枚举语义不变。
5. 检查 Scene.h、Entity.h、ComponentManager.h 及其他基础公共头无聚合传播。上一轮已完成 Scene 解耦，若 `GetAllStaticRenderable` 返回类型需要 MeshComponents，应保持已有实现方案及签名；不得直接删除 API 或恢复聚合 include。
6. 允许兼容聚合头的内部使用仅限确实需要近乎所有组件的实现文件，例如 EntitySerializer.cpp、ComponentEditorRegistration.cpp、PlaceActorRegistration.cpp（逐个核实实际需要后列入白名单，不是自动允许）。普通公共头禁止使用聚合；外部 SDK 仍可主动包含兼容入口。生成文件按正常生成规则，不为绕过限制手改。
7. 处理旧 `using` 引出的隐式类型解析；保持原类型，必要时使用 `Render::Mesh`、`Render::Material` 等明确限定，并引入正确头。检查 `StaticEnum<T>`、`StaticClass<T>`、`View<T>`、`GetComponent<T>`、`AddComponent<T>`、`sizeof/alignof`、默认构造、类型 traits、Ref/AssetRef 等完整类型需求。
8. 记录迁移后每族直接 include 消费者和第一方静态可达范围、聚合白名单与剩余消费者。比较基线，不人为设置不具证据的 TU 减少百分比；静态可达不等于实际编译单元数。

**Acceptance Criteria（局部静态）：**

- 每个原聚合消费者已迁移或有明确且必要的白名单理由；未迁移清单为空（合法白名单除外）。Engine、Editor、Player、测试、SDK 示例按实际存在范围核对。
- 无公共头到聚合入口的直接或间接路径（除聚合自身对外兼容用途）；组件族无循环且只依赖必要值合同；上一轮边界检查不回退。
- 每个受影响文件的真实类型来源已核对；AssetDocument 值成员、模板实例化与 inline 实现依赖不缺失；没有通过新公共 include 恢复重依赖。
- 不要求此阶段编译；发现的未解决完整类型/生成问题分类记录，生成问题转 M3，其他静态缺陷先修复。

