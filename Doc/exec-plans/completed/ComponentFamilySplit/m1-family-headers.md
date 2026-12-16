### M1 — 基线审计、组件族迁移和兼容聚合头

**目标：** 形成完整且唯一的组件定义归属，保持上一轮依赖隔离成果。

实施步骤：

1. 检查当前 git status、第三轮完成记录及静态边界规则；定位 ComponentTypes/EntityTypes、Scene 与 Component 解耦、Mesh/Buffer 前向声明现状。若部分约束未达成，先记录与本任务直接相关的阻塞；仅修复必要迁移依赖，不重新执行前置计划。保留迁移前快照（可临时输出至仓库外）并记录 hash。
2. 枚举全部组件 stable name、类型全名、辅助定义、反射标注、导出宏及现有函数定义；扫描 include 的绝对/相对路径、条件分支、宏、PCH、生成文件、CMake 清单和现有脚本中的 `Component.h` 引用。保存迁移前聚合头直接消费者、第一方静态可达消费者及每个组件名称的使用点。文本匹配只是候选，不能当作完整 C++ 语义分析。
3. 按 Target Outcome 表逐个剪切完整定义至对应头。保留原 namespace、字段与函数体；必要时将旧全局 `using Ailu::Render::...` 改为目标命名空间内的等价限定名，逐个确认解析的仍为同一类型。旧全局 using 如属于兼容合同，可留在 `Component.h`，但内部消费者不得依赖它；不复制全局别名到 13 个头。禁止为按族组织而重排单个 struct 内字段。
4. 每个新头包含自身所需的窄合同。示例（路径以当前源码为准）：
   - Core：ComponentTypes、EntityTypes、Guid、String、Transform、矩阵及断言定义；保留 Transform 所有 hot inline 方法与版本/插值字段。
   - Mesh：Guid、Vector、Ref、Geometry/AABB、矩阵/向量；Mesh、SkeletonMesh、Material 优先合法前向声明，不恢复 Mesh.h/Buffer.h 重依赖；EMotionVectorType 连同反射声明迁移。
   - Camera：Camera 按值持有，必须包含 Camera.h，不能用前向声明代替。
   - Light：Color、Vector 等数学值定义，保持 LightData、ShadowData 和所有光照枚举的完整声明；不要依赖 Camera 或 Mesh。
   - Environment：PostprocessSettings 按值持有，必须包含真实设置头；Guid、Color、Vector、反射注解直接引入。
   - GI：Ref<RenderTexture>、Ref<CubeMapGenPass>、Material* 评估前向声明；CLightProbe 构造函数继续在 CPP，保留既有静态/动态探针相关值合同，仅按真实使用包含 StaticDiffuseProbeData 等头。
   - Animation：AnimationInstanceHandle、kInvalidAnimationInstanceHandle、ERootMotionMode、Guid 使用当前最窄合同；不把 Animator 和骨骼网格强行放到同一头。
   - Physics3D：Physics3DTypes、Vector 等；CCollider 的 Sphere/OBB/Capsule 返回类型按真实声明需求处理，CPP 显式包含几何定义；不引入 PhysicsSystem、Jolt 实现头。
   - Script：ScriptPropertyData 按值存在 Vector 内，保持其完整定义与反射；包含 Guid、String、Vector、Vector4f 等实际需求，不引入 Lua/sol。
   - Audio：AudioHandle、Guid、基础数值定义；不包含 AudioSystem 实现。
   - Terrain：AssetRef<TerrainAsset> 必须检查 AssetRef 的模板/类型约束，若前向声明合法则使用，否则保留 TerrainAsset 完整定义；不把资源所有权改成裸指针。
   - Vfx：Guid、基础类型、反射合同；不引入 VfxRuntime。
   - Sprite：AssetRef、AssetHandle、Ref、Guid、Color、ESpriteBlendMode 的窄定义；核对模板实例化，必要时保留完整类型，不恢复无关 Mesh/Material 图。
5. 反射族预留符合当前 AHT 规则的生成头 include；无反射定义的族不无故引入 generated。AHT 注解原样迁移，正常生成统一在 M3 执行；此阶段允许真实生成文件待刷新并在 Progress 标明，不允许手工替代。
6. 将 `Component.h` 改为 `#pragma once`、兼容说明及按表包含 13 个族（保留原 guard 兼容性如有实际依赖）。聚合头可显式包含 ComponentTypes；不得再保留组件定义、旧 `Component.gen.h` 或业务 inline 实现。原文件末尾 `Ailu::DebugDrawer::DebugWireframe(const ECS::CCollider&, ...)`、`DebugWireframe(const ECS::CVXGI&, ...)` 两个重载迁至合适的窄声明头/所属组件头（必须保持默认颜色参数、签名及唯一声明）；兼容入口应继续暴露它们。不新增 DebugDrawer 实现，保持现有 CPP 定义。
7. `Component.cpp` 中 RegisterComponentType、GetComponentStableName 及组件方法、DebugWireframe 的实现与注册状态保持原归属；若上一轮已经外移注册实现，保持现状，不创建第二套注册表。

**Acceptance Criteria（局部静态）：**

- 迁移前后组件及辅助类型身份集合完全一致，无遗漏/重复，stable name 与所有反射注解逐项匹配；排除必要 include、行号、命名空间限定调整后，原定义语义不变。
- 所有新头具有独立保护指令；无族间循环，不存在族头→聚合头路径；Mesh 不重新包含重资源定义，Physics2D 保持窄合同。
- `Component.h` 已成为兼容聚合入口，保留原公开符号可达性；旧生成 include 不再存在。所有未刷新生成产物明确标记，留给 M3，不把当前状态称为可编译。
- M1 记录迁移清单、差异和静态结果后自动进入 M2；任何定义缺失或语义漂移先修复。

