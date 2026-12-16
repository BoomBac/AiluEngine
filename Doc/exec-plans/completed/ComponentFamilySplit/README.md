# AiluEngine ECS 组件按领域拆分 — ExecPlan

> 独立任务；以第三轮已实现的当前源码为基线。任务起始时其 Debug 编译曾被用户停止；本任务静态验收及后续授权的默认 Debug 构建均已通过，详见 progress.md。  
> 执行模式：集中实现 + 静态检查；每个 Milestone 通过局部静态验收后自动推进，无需人工确认。禁止编译、链接、运行 Editor、运行测试或性能复测。  
> 设计来自外部计划；实际实现、静态证据和未验证项以 progress.md 为准。

## Purpose

将 `Engine/Inc/Scene/Component.h` 从默认 ECS 组件的集中定义文件转变为兼容聚合入口。按照实际子系统划分组件定义，迁移 Engine、Editor、Player 等真实消费者，使单一领域的修改不再天然传播至所有默认组件使用者。保留 ECS、反射、序列化和运行时契约，提升增量编译可控性、代码定位效率及 AI Agent 的局部修改能力。

## Scope

- 在 `Engine/Inc/Scene/Components/` 下按领域拆分现有内置组件与关联辅助类型；原 `Component.h` 保留为纯聚合头。
- 复用上一轮已提取的 `ComponentTypes.h`、`EntityTypes.h` 和前向声明等窄合同；不重复实现已完成任务。
- 迁移第一方所有实际消费者（公共头、CPP、模板/inl、脚本绑定源、反射输入、测试及 SDK 示例等），补齐真实依赖。
- 保持现有 `Component.cpp` 作为实现承载文件；只按需调整 include，不强制拆 CPP。
- 正常更新 AHT 生成产物及必要的构建源清单；若已有 codegen 工具可用，允许单独运行生成，不得为此触发编译。
- 增加或扩展已有静态 include 边界契约；记录拆分前后的静态可达范围和聚合入口消费者。

## Non-goals

- 不重做第三轮 ExecPlan 的十项任务，不再次修改 Mesh/Buffer、Scene 解耦、GPU Registry、RenderTexturePool、反射注册表、Vector 等实现；只处理本次迁移必要的依赖适配。
- 不改变 ECS 存储、查询、SystemView、实体生命周期、组件 ID 算法及注册策略；不引入组件基类、虚接口、新容器、PImpl 或子系统插件机制。
- 不重新设计组件字段，不统一历史命名，不移动既有 Physics2D 组件目录，不开展 AssetDocument 按族拆分。
- 不改变序列化格式、版本、反射属性、Lua API、Inspector 行为、GPU/物理/音频资源所有权或运行时性能热路径。
- 不调整 PCH、Unity Build、CMake preset、编译器选项、项目并行度或链接参数。
- 不执行 full/incremental build、编译器语法检查（包括 `-fsyntax-only`）、链接、测试程序、Editor、资产迁移和性能测量；不将静态检查声称为编译成功。

## Architecture Constraints

1. **只移动定义与收敛依赖。** 保持 namespace `Ailu::ECS`、类型名、导出宏、字段顺序、访问控制、默认值、对齐、枚举底层类型/数值、构造函数及 inline 函数体、注释中的语义约束。禁止顺便整理业务逻辑、移除废弃字段或重命名历史组件。
2. **身份不变。** `DECLARE_COMPONENT` 的类型实参与 stable name 字符串逐字保留，StableComponentTypeId 算法不变；动态 ComponentTypeId 仍按现有注册协议分配，不新增显式注册或强制初始化。保持现有 ECS 注册调用及顺序，不把运行时 ID 的数值跨构建稳定性当成已有保证。
3. **依赖最小且自包含。** 值成员、继承、inline 方法、模板、反射实例化需要完整类型时显式包含真正所属头；仅在合法情况下使用前向声明。不能通过聚合头、PCH 或其他组件族的传递 include 获取普通数学、资源和容器定义。
4. **禁止反向聚合。** 任何新组件族、ComponentTypes、EntityTypes、Scene.h、Entity.h、ComponentManager.h、Physics2DComponents.h 均不得依赖聚合 `Component.h`（直接或经其他第一方头间接）。组件族之间默认无依赖；确有值合同依赖时记录原因，禁止循环，优先直接引用既有窄值类型而不是新建万能头。
5. **保留 API 与 DLL 边界。** 保持已有 `AILU_API` 和实现的唯一符号定义、调用约定、生命周期及 Ref/AssetRef/AssetHandle 语义；不得为拆分增加运行时分配、拷贝、锁或间接访问。原聚合头作为 SDK 兼容入口继续有效。
6. **反射生成真实可信。** `GENERATED_BODY()` 使用 `CURRENT_FILE_ID` 与 `__LINE__`，每个反射头的生成 include 必须在其他依赖 include 之后、反射定义之前，避免嵌套生成头覆盖 ID。沿用 AHT 现有命名及目录规则，不手工修改 `.gen.h/.gen.cpp`、不伪造反射宏；核实生成翻译单元归属和旧生成单元清理。不得新增静态初始化依赖。
7. 组件原有职责约束不变：仅维护自身数据，不访问 Registry/World、其他组件、实体层级或触发子系统行为；不借迁移新增业务方法。
8. 遵循项目代码规范：局部变量 snake_case，成员 `_snake_case`，静态变量 s 前缀，常量 kCamelCase，类型和函数 PascalCase，尽量 160 列。迁移原有定义时优先保留内容，不做全文件无关格式化。
9. 尊重 dirty workspace：仅修改本任务相关文件，禁止 reset/checkout 覆盖用户修改，禁止清理无关生成文件或第三方文件。

## Baseline

第三轮优化的实现已存在当前工作区，其 Debug 编译被用户停止，未取得构建通过证据。本次以实际源码和任务开始快照为权威基线；外部计划编写时参考的是第三轮之前的 `AiluEngine_Source(4).zip`，仅用于动机与迁移建议。现存文件和类型已核对，不以旧行号替代现状，不回退前置优化。

历史证据（12 月 15 日午间复采，仅供动机参考）：Editor Debug Rebuild 549.900s；`Scene/Component.h` inclusive 265.550s、exclusive 1.394s、233 TU；tlog 预测修改该头影响 233 个 TU。上述数值不是第三轮完成后的测量，更不是本任务预计收益。

旧源码静态核查：`Component.h` 含 26 个 `DECLARE_COMPONENT` 组件、10 个 ASTRUCT（包括辅助类型）、9 个 AENUM、10 个 GENERATED_BODY；含 `Scene/generated/Component.gen.h`，旧 `.gen.cpp` 直接包含 `../Component.h`。`Component.cpp` 内有唯一组件注册表实现以及部分组件非 inline 方法、DebugDrawer 实现。实际组件列表以当前工作区重新枚举为准；如新增组件，只按最接近的既有领域安置并记录，不擅自删除。

第三轮前的旧公共消费者包括 `AssetDocument.h`、`AudioSystem.h`、`PhysicsSystem.h`、`Physics3DAuthoring.h`、`Environment.h`、`LightUnits.h`、`SceneCommand.h`、`AutomationReadModel.h`、`Undo.h`、各组件 Inspector 头等。上一轮可能已迁移其中部分，禁止机械使用旧清单替代全仓库审计。

## Target Outcome

```text
Engine/Inc/Scene/
├── EntityTypes.h                  # 已有
├── ComponentTypes.h               # 上一轮已提取，实际命名以仓库为准
├── Component.h                    # 兼容聚合入口，只有保护指令、注释和 include
├── Components/
│   ├── CoreComponents.h
│   ├── MeshComponents.h
│   ├── CameraComponents.h
│   ├── LightComponents.h
│   ├── EnvironmentComponents.h
│   ├── GIComponents.h
│   ├── AnimationComponents.h
│   ├── Physics3DComponents.h
│   ├── ScriptComponents.h
│   ├── AudioComponents.h
│   ├── TerrainComponents.h
│   ├── VfxComponents.h
│   ├── SpriteComponents.h
│   └── generated/                # 示意：实际输出以 AHT 现有规则为准
├── Entity.h
└── ComponentManager.h
Engine/Inc/Physics/2D/Physics2DComponents.h  # 保持原位
```

领域集中放在 Scene/Components，保留现有 Physics2D 例外；不将其他组件移动至子系统目录。本次选用 13 个组件族，不采用每组件一文件的粒度。普通消费者直接 include 所需族；只需组件 ID/宏的消费者 include ComponentTypes；只需 Entity 的消费者 include EntityTypes。兼容入口不成为任何内部公共头的传递依赖。

### 精确迁移表（旧快照）

| 目标头 | 组件定义（26 个） | 随迁辅助定义 |
|---|---|---|
| CoreComponents.h | TagComponent, PersistentIdComponent, TransformComponent, CHierarchy | 无 |
| MeshComponents.h | StaticMeshComponent, CSkeletonMesh | EMotionVectorType (AENUM) |
| CameraComponents.h | CCamera | 无 |
| LightComponents.h | LightComponent | LightData, ShadowData, ELightIntensityUnit, EAreaLightShape, ELightType (后三者 AENUM) |
| EnvironmentComponents.h | EnvironmentComponent, LocalFogVolumeComponent, PostprocessVolumeComponent | EEnvironmentSource, ELocalFogVolumeShape (AENUM), ProceduralSkySettings (ASTRUCT) |
| GIComponents.h | CLightProbe, CLightProbeGroup, DDGIVolumeComponent, SurfelGIComponent, CVXGI | EDDGIProbeDebugMode (AENUM) |
| AnimationComponents.h | AnimatorComponent | 无 |
| Physics3DComponents.h | CCharacterController3D, CRigidBody, CCollider | EColliderType (AENUM) |
| ScriptComponents.h | ScriptComponent | EScriptPropertyType (AENUM), ScriptPropertyData (ASTRUCT) |
| AudioComponents.h | AudioSourceComponent, AudioListenerComponent | 无 |
| TerrainComponents.h | TerrainComponent | 无 |
| VfxComponents.h | VfxComponent | 无 |
| SpriteComponents.h | SpriteRendererComponent | 无 |

总数核对：4+2+1+1+3+5+1+3+1+2+1+1+1 = 26。旧快照中 8 个组件带 ASTRUCT（Environment 三个、GI 三个、Terrain、Vfx），另有两个 ASTRUCT 辅助类型。反射枚举共九个。新工作区如有增删，以重新采集的迁移前清单对比迁移后清单。

## Relevant Files

- `Engine/Inc/Scene/Component.h`, `Engine/Src/Scene/Component.cpp`, `Engine/Inc/Scene/generated/Component.gen.{h,cpp}`：原始定义、注册与非 inline 方法、历史生成产物。
- `Engine/Inc/Scene/ComponentTypes.h`, `EntityTypes.h`, `Entity.h`, `Entity.inl`, `ComponentManager.h`, `Scene.h`, `SceneCommand.h`, `Engine/Src/Scene/EntitySerializer.cpp`：ECS 合同与核心消费者；确认第三轮后实际命名、签名与 include。
- `Engine/Inc/Assets/AssetDocument.h`, `Engine/Src/Assets/AssetDocument.cpp`（如实际存在）及相关资产处理器：值成员、序列化和反射依赖。
- `Engine/Inc/Physics/2D/Physics2DComponents.h`, `Physics/3D/Physics3DTypes.h`, `Physics/3D/Physics3DAuthoring.h`；`Scene/LightUnits.h`, `Render/Environment.h`, `Render/PostprocessSettings.h`。
- `Engine/Inc/Framework/Core/ReflectionMacros.h`, `Objects/ReflectTemplate.h`, `Objects/Type.h`：AHT 宏、反射声明与实现合同。
- `Editor/Src/Inspector/ComponentEditorRegistration.cpp`, `Editor/Src/PlaceActor/PlaceActorRegistration.cpp`, Editor 的 Inspector、Undo、Automation 等消费者；Engine Script 绑定、系统实现、Player、测试及 SDK（按实际存在路径）。
- 实际仓库的 AiluHeadTool/codegen 配置、Engine/Editor/Player CMake 源收集、`Tools/BuildDiagnostics`、`Doc/architecture/cpp-build-boundaries.md`（存在时）。旧源码 ZIP 不含完整构建/生成工具配置，执行者必须在仓库查证，不凭假设新增规则。

## Milestones

1. [M1: 组件族及聚合兼容入口](m1-family-headers.md)
2. [M2: 消费者迁移](m2-consumers.md)
3. [M3: 生成器及最终静态审计](m3-codegen-validation.md)

## 全局规则

按当前 AGENTS 大任务规则拆分执行记录。独立于第三轮任务，不改动其完成状态；当前前置源码已实现，但第三轮 Debug 编译被用户停止，未验收。
全程禁止编译、链接、运行测试/Editor和性能复测。只允许现有 AHT 正常生成。所有测试/诊断产物写 F:/AiluEngine/TestArtifacts/ComponentFamilySplit-20261215/。

## Known Follow-ups

编译/链接、运行时序列化、Inspector/Lua及实际增量性能均 deferred。

## Resume Protocol

读 README、progress 及当前 milestone；核对当前源码和 diff，保留 dirty changes。按 M1→M2→M3 静态门推进，不自动编译。
