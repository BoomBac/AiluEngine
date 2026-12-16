# ExecPlan — C++ 公共依赖收敛（五项编译优化）

> 2026-12-15 编译跟进：用户已授权执行 `cmake --build --preset build-debug` 并修复拆分引入的编译/链接错误，覆盖下文原阶段的仅静态检查限制。
> 当前状态：追加编译修复完成；第三轮 `cmake --build --preset build-debug` 退出码 0，当前 preset 默认目标编译/链接通过。未运行 Editor/测试程序或性能采集。
> 跟进证据：`F:/AiluEngine/TestArtifacts/CppBuildDependency-20261215-01/build-debug-01.log`、`build-followup-baseline.json`。

> 状态：IMPLEMENTED / PASS (static + Debug build/link)，2026-12-15 完成；运行与性能复测 NOT RUN | 基线：输入报告 + 执行前真实工作区字节快照
>
> 执行方式：单文件、连续推进、仅实现与静态检查。每个 Milestone 完成局部静态验收后立即进入下一项，不需要人工确认；最后统一执行全局静态检查。不执行编译、链接、运行、测试程序或性能采集。

## Purpose

降低 AiluEngine 公共头文件中的非必要传递依赖，减少无关类型的重复解析和模板实例化，并缩小日常增量编译失效范围。优先以值契约独立、前向声明、非模板实现外移及管理器定义隔离解决问题，不改变引擎运行时设计。

## Scope

仅实现以下五项，按本文顺序推进：

1. `IParser / ImportSettings / SamplerTypes` 隔离。
2. `SceneStreamingTypes` 独立及 `AssetDocument` 非模板序列化实现外移。
3. `EntityTypes` 独立及 `SystemView` 消除 `<ranges>` 依赖。
4. `GpuHandle / GpuResource / GpuResourceRegistry` 与 `ShaderBindingLayout` 隔离。
5. `RenderFrameContext` 独立，解除 `GraphicsContext.h` 对 `RenderingData.h` 的直接依赖。

包含 Engine、Editor 及仓库内其他消费者的必要 include 修复，以及相关反射生成、导出和构建源文件登记契约的静态审查。允许为实现这五项修改必要文件，不允许顺带重构其他 subsystem。

## Non-goals

- 不调整 PCH、Unity Build、C++ Modules、编译器参数、项目并行策略或链接策略；不处理其余报告中的 CpuPayload、AnimationEvent、Vector 格式化、TexturePool、VertexBufferLayout 等候选项。
- 不拆分 Component 家族、AssetDocument 家族或 AssetSystem orchestration；不新增通用 facade 或 PImpl 框架。
- 不改变导入行为、资产格式、ECS 存储、GPU 资源生命周期、Shader 绑定、RenderGraph、帧调度或线程模型。
- 不运行 CMake configure/build、MSBuild、CL、链接、Editor、Smoke/Harness、单元测试、ETW/vcperf；不以编译通过或速度提升作为本次验收条件。
- 不修改第三方库，不提交/回滚用户原有工作区修改；不伪造生成代码或验证结果。

## Architecture Constraints

1. 保持现有 namespace、公开类型名、字段名/顺序/类型、默认值、枚举数值、导出标记、所有权与生命周期。除明确批准的 `SystemView` 返回类型替换外，保持 API 签名和调用语义；需要改变外部 include 时显式修复调用者。
2. 值类型独立头应直接包含定义所需的最小头；优先使用 `Types.h`、必要容器、反射宏和具体数学类型，不能用 PCH、兼容聚合头或更大的 umbrella header 掩盖缺失依赖。指针/引用和允许不完整类型的智能指针仅前向声明；值成员、继承、访问成员、模板实例化等必须包含完整定义。
3. 允许旧高层头向新窄头单向包含，以保留合理的 include 兼容性；禁止新窄头反向包含旧高层头，也禁止由其他普遍包含头重新引入被切断的依赖。不要为兼容传递 include 而把完整 Registry 或 BindingLayout 塞回基础头。
4. 原样迁移反射声明 `ACLASS/ASTRUCT/AENUM/APROPERTY/GENERATED_BODY`，保持属性元数据、序列化 key、类型身份和注册行为。检查 AHT 扫描目录、文件名及生成入口、导出特化和 CMake 源登记；生成文件不可手工修补。若已有可直接运行的 AHT/codegen 工具，且执行仅涉及代码生成、不触发构建，可执行正常生成并静态核对产物。否则记录生成步骤待办及阻塞，绝不创建假的 `.gen.h/.gen.cpp` 或宣称完整可编译。
5. 不引入额外资源对象堆分配、锁、原子操作、引用计数变化或虚函数。GPU 热路径不为了编译速度增加通用分派层；原有 Resolve 与 Shader 查找算法保持不变。
6. 遵循现有工程 C++20 及命名风格：变量 snake_case、成员 `_snake_case`、静态变量 `s_` 前缀、常量 `kCamelCase`、类型/函数 PascalCase，160 列左右，避免全文件无关格式化。移动既有声明时保留原符号名，即使其历史命名不完全符合新规范。
7. 每项先检查真实调用与依赖，再迁移定义，然后修复消费者并静态验收；发现基线与本文不一致时以实际源码为准，只允许最小兼容调整，在 Decision Log 记录。不满足本项静态验收不得进入下一项；无法修复的阻塞如实记录。

## Baseline

来源：`2026-12-15-cpp-build-diagnosis.md` 第 3、5、7、8 节及 `AiluEngine_Source(3).zip`。报告基线为 x64 Debug、MSVC v145、Engine/Editor 私有 PCH，903 TU，完整 Editor Rebuild 714.102s，FE 累计 elapsed 5638.086s，模板事件 8,647,606。

| 关注点 | 报告实测数据（累计解析/依赖边，非可节省墙钟） |
|---|---|
| IParser | 227.192s / 194 TU；AssetDocument → IParser 95.942s / 115 TU |
| Scene streaming | Scene → AssetDocument 123.780s / 113 TU；AssetDocument inclusive 314.655s / 167 TU |
| ECS | Entity.h inclusive 138.570s / 285 TU；Entity → ranges 60.915s / 285 TU |
| GPU resource / binding | GpuResource.h inclusive 210.165s / 388 TU；CoreType.h 112.415s / 397 TU；ShaderPropertyBinding map 模板 11.322s / 397 TU |
| Frame context | GraphicsContext → RenderingData 58.290s / 75 TU |

已完成的 AssetSystem facade、PCH 扩充、Lua 隔离等不重复实施。各 inclusive 及父子链数据互相重叠，不允许相加预测收益。本任务不产生新的实测数据。

## Target Outcome

- 只需要导入设置的消费者不必解析 Mesh、Clip、Texture 或 Allocator；Legacy Render sampler 值类型可单独使用。
- Scene 运行时持有 streaming 配置不再要求全资产文档；普通文档声明不再因为非模板序列化函数体依赖 JSON/序列化特化。
- 仅使用 ECS 实体句柄的消费者不必解析 Register、ComponentManager 或 Entity.inl；SystemView 仅使用 span。
- 仅使用 GPU 句柄或资源基类不必解析 Registry 私有容器；CoreType 不再定义完整 ShaderBindingLayout。
- GraphicsContext 使用轻量 FrameContext，不再因当前生产帧状态引入上层 RenderingData。
- 每个目标有可审计的 include 迁移清单及静态检查记录；没有运行时行为变更或无关修改。

## Relevant Files

下列路径相对于仓库根；新文件名为本计划建议，除实际工程约束外不另起命名体系。

| Milestone | 现有核心文件 | 新文件 |
|---|---|---|
| M1 | `Engine/Inc/Framework/Interface/IParser.h`, `Engine/Inc/Render/Texture.h`, `Engine/Inc/Assets/AssetDocument.h`, `Engine/Inc/Assets/AssetEditor.h` | `Engine/Inc/Framework/Interface/ImportSettings.h`, `Engine/Inc/Render/SamplerTypes.h` |
| M2 | `Engine/Inc/Assets/AssetDocument.h`, `Engine/Src/Assets/AssetDocument.cpp`, `Engine/Inc/Scene/Scene.h`, `Engine/Src/Scene/Scene.cpp`, `Objects/JsonArchive.h`, `Objects/SerializeSpecializations.h` | `Engine/Inc/Scene/SceneStreamingTypes.h`, `Engine/Src/Scene/SceneStreamingTypes.cpp` |
| M3 | `Engine/Inc/Scene/Entity.h`, 同目录 `Entity.inl`, `ComponentManager.h` | `Engine/Inc/Scene/EntityTypes.h` |
| M4 | `Engine/Inc/Render/GpuResource.h`, `Engine/Src/Render/GpuResource.cpp`, `Engine/Inc/Render/CoreType.h`, Shader、Material、RHI/DX12、Registry 测试与诊断消费者 | `Engine/Inc/Render/GpuHandle.h`, `Engine/Inc/Render/GpuResourceRegistry.h`, `Engine/Inc/Render/ShaderBindingLayout.h` |
| M5 | `Engine/Inc/Render/GraphicsContext.h`, `Engine/Inc/Render/RenderingData.h`, `Engine/Src/Render/GraphicsContext.cpp` | `Engine/Inc/Render/RenderFrameContext.h` |

源码快照未包含完整 CMake/AHT 工具目录；执行时在真实仓库定位实际构建及生成规则。本文不假设源文件是 glob 自动收集还是显式列举。

## Milestones

### M1 — SamplerTypes / ImportSettings / IParser 隔离

**当前问题**：`IParser.h` 同时承载资源导入设置与 IMeshParser，并包含 `Allocator.hpp`、`Animation/Clip.h`、`Render/Mesh.h`、`Render/Texture.h`。`TextureImportSetting` 按值持有 `Render::SamplerDesc`，仅将导入设置移出 IParser 而保留 Texture 依赖不能达到目标。

**实现**：

1. 从 `Render/Texture.h` 迁移 `Ailu::Render::EFilterMode`、`EWrapMode`、`SamplerDesc`、`TextureSamplingSettings` 至 `Render/SamplerTypes.h`。保留现有反射属性、枚举底层类型（原声明无显式底层类型时仍保持）、Vector4f border color、anisotropy、LOD、mip bias 和默认值。只使用实际需要的数学、类型、反射声明；不包含 Texture/GpuResource。此处是 Render legacy sampler，不是 `RHI/Types/Sampler.h` 中的 RHI SamplerDesc，禁止合并或改写两者。
2. `Texture.h` 显式 include `SamplerTypes.h`；检查其他只使用 sampler 的消费者可直接包含新头。Texture 本身其他反射类型保留原位置。
3. 从 `IParser.h` 迁移 `ImportSetting`、`TextureImportSetting`、`MeshImportSetting`、`ShaderImportSetting`，以及 `EResourceType`、`EMeshLoader`、`ETextureContent`、`ETextureCompression`、`ETextureCompressionQuality`、`ETextureMaxSize` 至 `ImportSettings.h`。保持 Default() 静态对象、虚析构、构造函数、导入 flag 和 Guid 默认值的语义；按实际定义直接包含 String、Guid、SamplerTypes、反射宏等。
4. IParser 保留 IMeshParser 与 `ImportSettings.h`，显式包含 List 与 Ref 等必要声明；`Ailu::AnimationClip`、`Ailu::SkeletonAsset`、`Ailu::Render::Mesh` 前向声明。原文件全局 `using Ailu::Render::Mesh/Texture2D/CubeMap` 不应成为继续引入完整资源头的理由；逐项审查依赖，必要时保留相应前向声明及兼容别名，或在消费者显式限定 namespace。禁止因拆头随意删除既有公开名称。
5. `AssetDocument.h` 改用 ImportSettings；检查 AssetEditor.h 中的导入请求、工厂声明及完整类型用途，仅在真实需要 parser 接口处使用 IParser。全仓搜索 `IParser.h`、`SamplerDesc`、导入设置和 parser 派生类；只用配置者迁移窄头，实现资源操作处补齐实际资源头。保持既有解析器接口、返回类型、参数、默认返回值不变。
6. 核对迁移后的反射源所属文件：Texture 原生成单元仍承担未迁移类型，SamplerTypes/ImportSettings 由 AHT 正常生成对应文件，原 IParser 若无反射类型则按真实生成规则移除旧生成 include。检查生成注册单元无重复类型或遗漏；不假定旧 `GENERATED_BODY()` 行号宏可跨文件直接复用。

**Acceptance Criteria（静态）**

- Sampler 与 ImportSettings 类型各只有一个真实定义；与基线对照反射属性、字段默认值和所有方法无语义差异。
- ImportSettings/SamplerTypes 不直接或经新增链包含 IParser、Mesh、Clip、Texture、Allocator、GpuResource；若发现已有基础头本身有这些路径，记录具体链并在本项最小处理或列为阻塞，不扩大重构。
- IParser 接口不包含上述完整资源头；AssetDocument 不直接包含 IParser；所有资源完整类型使用处有明确 include。
- AHT 生成契约及构建登记完成静态核对，生成状态如实记录。

### M2 — Scene streaming 值契约与文档序列化外移

**当前问题**：Scene.h 因 `_streaming_budget`、`_streaming_groups`、`_streaming_settings` 的值语义，必须解析 AssetDocument；文档内联序列化函数体直接使用 JsonArchive 和 SerializerWrapper 特化。

**实现**：

1. 新建 `Scene/SceneStreamingTypes.h`，从 AssetDocument 迁移 `Ailu::EEntityStreamingPolicy`、`SceneStreamingBudget`、`EntityStreamingSettings`、`SceneStreamingConfigurationGroup`。保持字段顺序、属性、Guid、Vector3f、Vector<Guid>、String、枚举值和所有默认值。轻量查询/策略函数如 `Policy()` 保持原实现及 inline 属性。`Ailu::FArchive` 前向声明即可用于引用签名。
2. 在新头仅声明三个 struct 的 `Serialize(FArchive&)`、`Deserialize(FArchive&)`，在 `Engine/Src/Scene/SceneStreamingTypes.cpp` 定义六个函数；CPP 显式包含 JsonArchive、SerializeSpecializations 等真实依赖。按原函数体逐句迁移，尤其保持字段存在性判断、默认值保留、`_use_scene_distances` 的条件写入、旧文档缺字段分支。禁止重写序列化协议或改变 key。
3. 对 `AssetDocument.h` 其余非模板 `Serialize/Deserialize` 函数体外移至已有 `AssetDocument.cpp`，优先使用既有组织，不额外拆多个资产 CPP。源码快照中确认的对象如下：

   | 类型 | 待移动的定义 |
   |---|---|
   | SceneHierarchyComponentDocument | Serialize、Deserialize |
   | SceneAnimatorComponentDocument | Deserialize |
   | SceneEntityDocument | Serialize、Deserialize |
   | ScenePhysics3DCollisionDocument | Serialize、Deserialize |
   | SceneAssetDocument | Serialize、Deserialize |

   `AnimationEventDocument::Deserialize` 已为声明，不重复实现。以当前源码全量搜索补齐其他符合条件的非模板函数体；保留真正模板、值合同和必要的内联轻量方法。迁移前检查现有 CPP 是否已存在定义，避免重复符号。
4. AssetDocument 显式 include 新 streaming 头。审查剩余成员与函数体，移除不再需要的 `Objects/JsonArchive.h` 和 `Objects/SerializeSpecializations.h`，用 FArchive 前向声明或必要基础声明替代。若仍有真实完整类型/模板需求，最小外移相关非模板实现；不可盲删。若依赖由 Object/Serialize 等其他真实路径进入，只记录剩余链，不进行 Type/JsonArchive 的全局重构。
5. Scene.h 删除 `Assets/AssetDocument.h`，直接包含 `Scene/SceneStreamingTypes.h`。保留既有 `class SceneAssetDocument;`；检查 `Ref<const SceneAssetDocument>`、函数返回和参数、析构位置、内联成员等完整类型条件。Scene.cpp、SceneMgr 实现及实际访问文档字段的调用者补显式 AssetDocument include；不得把文档 include 塞回 Component.h 等公共头。
6. 检查 AHT 对新头内三个反射 struct 的发现、注册、generated include、原有 type identity 与字段元数据；检查新 CPP 是否纳入 Engine 源清单。若源登记不透明，按真实工程规则审查，不新增无关 build 配置。

**Acceptance Criteria（静态）**

- 四个迁移类型保留原 namespace、唯一真实定义及反射/字段合同；六个 streaming 序列化实现和其余九个已识别文档方法均只有一个非 inline 定义。
- 对照 baseline 函数体及字符串 key，除函数限定名、文件位置及必要 include 外无序列化逻辑差异。
- Scene.h 不直接包含 AssetDocument，且新 streaming 头不经新引入依赖进入 AssetDocument、JsonArchive、SerializeSpecializations；检查 Scene 的实际静态依赖链是否仍有旧文档入口并如实记录。
- AssetDocument 删除仅因原内联函数体引入的具体序列化依赖；若有剩余必须给出具体符号和原因。
- 反射与构建源清单静态检查完成；不宣称旧资产运行时兼容性已测试。

### M3 — EntityTypes 与 SystemView

**当前问题**：`Scene/Entity.h` 不只是句柄定义，还包含整个 Register、ComponentManager.h、Entity.inl；`<ranges>` 主要用于两个 SystemView 重载。

**实现**：

1. 创建 `Scene/EntityTypes.h`，迁移 `Ailu::ECS::Entity`、`ComponentTypeId`、`kInvalidEntity`、`kMaxEntityCapacity`、`EntityIndex`、`EntityGeneration`、`MakeEntity`。保持现有常量定义的 linkage、取值、64 位布局与位运算，不把 Entity 改为强类型句柄。`CHierarchy` 依实际使用前向声明；SystemTypeId、SystemPhase、系统 ID 分配模板与 Register 管理职责保留原处（不额外拆系统类型）。新头仅依赖必要基础整数类型。
2. `Entity.h` 直接包含 EntityTypes，保留原 Register 及其模板实现。检查 `AudioTypes.h`、`AnimationEvent.h`、`AnimationRuntimeSnapshot.h`、`Physics2DTypes.h`、`DDGITypes.h`、`EntityReference.h`、`ScriptEntity.h` 等，以及全部直接 include Entity.h 的实际消费者：只使用句柄、ID、常量者改 include 新头；使用 Register 成员、系统类型、组件管理器或模板定义者保留完整头。仅使用 Register 指针/引用时可在正确 namespace 前向声明。
3. 在 Entity.h 直接 include `<span>`，替换两个重载，保持 `_systems` 原容器与可变性：

   ```cpp
   std::span<Ref<System>> SystemView() { return {_systems.data(), _systems.size()}; }
   std::span<const Ref<System>> SystemView() const { return {_systems.data(), _systems.size()}; }
   ```

   若实际容器或命名与快照不一致，依据真实 element type 适配，不改变所有权。显式 data/size 构造避免 range concept 路径。
4. 扫描 Entity.h、Entity.inl、ComponentManager.h 的 `std::views`、`std::ranges` 和其他 ranges 特性；只有确认无必要使用后才删除 Entity.h 的 `<ranges>`。对依赖其传递提供 ranges 的消费者补直接 include。
5. 检查现有五个 SystemView 调用位置（AutomationAnimationService.cpp、VfxRenderPass.cpp、GameplayRunSession.cpp 两处、Renderer.cpp），以及执行时新出现的全部调用。当前都是 range-for；确认无 `ref_view` 特有接口依赖、无延长临时容器生命周期、无遍历期间使 `_systems` 存储失效的变化。返回 span 借用原有存储，不复制 Ref。

**Acceptance Criteria（静态）**

- EntityTypes 无 Register、ComponentManager、Entity.inl、ranges 依赖；句柄 packing 和常量原样保留。
- 只需要基础实体类型的直接消费者不再包含 Entity.h，并记录迁移文件清单；真正 ECS 消费者有完整依赖。
- 两个 SystemView 返回值的 const 语义正确，全部调用方式静态兼容；无直接不必要的 `<ranges>` 依赖。
- 不修改 Register、组件存储、系统执行顺序和实体生命周期。

### M4 — GPU Resource Registry 与 Shader Binding Layout 隔离

本项包含两个相互独立的小切口，按 M4a → M4b 完成后统一通过本 Milestone 静态验收。

#### M4a — GpuHandle / GpuResource / GpuResourceRegistry

**当前问题**：GpuResource.h 中存在句柄类型、资源对象、完整 Registry 与私有容器；Adopt/Publish 模板直接依赖 Registry。

**实现**：

1. 新建 `Render/GpuHandle.h`，迁移 `kInvalidGpuHandleIndex`、`GpuResourceTag`、`BufferTag`、`TextureTag`、`ShaderTag`、`GpuHandle<tag_t>`、`GpuResourceHandle`、`BufferHandle`、`GpuTextureHandle`、`ShaderHandle`，保留 `static_assert`、generation 默认值、有效性判断与 equality。只包含必要整数定义、type_traits 与 UINT32_MAX 来源，保持 trivially copyable。
2. 新建 `Render/GpuResourceRegistry.h`，迁移 `GpuResourceRegistry` 完整定义以及 Registry 专用 slot/pending/retired 辅助类型与统计类型。保持原有 nested ReadScope、QuiescentMutation、SlotPage、friend test access、常量、所有 private 状态、字段布局、Resolve 重载与实现逻辑；统计值类型若确实被不需要 Registry 的公共头按值使用，可独立放窄统计头，但不凭空新增抽象。Registry 头需要完整 GpuResource 时允许单向包含 `GpuResource.h`。
3. `GpuResource.h` 保留 GpuResource 自身、相关真实资源合同及 Adopt/Publish 模板，直接包含 GpuHandle；不得反向 include Registry。保留资源自身确实需要的 mutex/atomic 等，不为追求头数量改变资源布局。
4. 解除两个模板中的 Registry 直接调用。推荐在 `Ailu::Render::Detail` 声明并导出三个类型无关函数，在现有 `GpuResource.cpp` 定义；实际名称可按现有命名规则调整：

   ```cpp
   namespace Detail
   {
       AILU_API GpuResourceHandle AddGpuResource(std::unique_ptr<GpuResource> resource);
       AILU_API void ReleaseGpuResource(GpuResourceHandle handle);
       AILU_API bool PublishGpuResourceHandle(GpuResourceHandle handle);
   }
   ```

   实现只转发 `GpuResourceRegistry::Get().Add(std::move(resource))`、`Release(handle)`、`Publish(handle)`。保留原模板的 `is_base_of_v`、nullptr early return、unique_ptr 转移、shared_ptr 自定义 deleter 捕获 handle、Publish 失败时原 `std::logic_error` 及文本；不得将 deleter 改为直接 delete、改为立即回收、增加额外 Ref 或捕获原 resource。保持原异常传播及失败路径。模板实例可能位于 Editor/DLL 外部，因此审查 AILU_API 导出和定义匹配。
5. `GpuResource.cpp` 显式包含 Registry 新头，优先保留全部原 Registry 方法实现于当前 CPP（本任务无需额外拆 GpuResourceRegistry.cpp，避免源登记与职责迁移扩大范围）。若确需移动 CPP，实现原样搬迁并登记，禁止算法重写。
6. 全仓搜索 Registry、ReadScope、slot/stat types、Adopt/Publish、handle aliases：仅句柄消费者迁移 GpuHandle；真正使用 Registry（包括 D3DContext、GpuCommandWorker、MemoryDebugService、AssetSystem 诊断及测试）直接 include Registry。检查头内 nested type 无法仅靠前向声明的场景；避免在广泛公共头中补 Registry 造成等价传播，必要时外移与 Registry 相关的非模板函数体。
7. 重点逐项审计 `Add/Publish/Resolve/Retire/Release/Sync/TryCollect/Clear`、pending 队列、ReadScope、quiescent mutation、fence 与 slot generation 的原有行为。除模板转发调用与文件位置外，不修改这些实现。Registry 单例仍唯一，初始化/销毁位置不变。

#### M4b — ShaderBindingLayout

**当前问题**：`CoreType.h` 中包含完整 shader binding layout 与 map，使只需要基础 Render 类型的消费者也解析完整绑定容器。

**实现**：

1. 新建 `Render/ShaderBindingLayout.h`，迁移 `Ailu::Render::ShaderPropertyBinding`、`EShaderNativeBindingKind`、`ShaderNativeBinding`、`ShaderBindingLayout`（具体 namespace 以源定义为准）。保留字段、RHI::BindingDesc/BindingLayoutDesc、native binding vector、map、版本号、Add/Find/FindConstant/Bindings 完整实现。
2. 新头直接包含 `CoreType.h`、`RHI/Types/Binding.h` 和实际需要的容器、异常、utility 等。`CoreType.h` 保留必要的 ShaderPropertyId、EBindResDescType、ShaderReflectionResourceMap 等基础定义及 ShaderBindingLayout 前向声明。现有 `BuildShaderBindingLayout` 声明若仅返回 `Ref<const ShaderBindingLayout>`，可保留原处，以最小化 API 改动；实际定义所在 CPP 显式包含新头。
3. 保持查找、capacity 校验、无效 property id 处理、异常类型及文本，保持 Ref 共享布局和 `Bindings()` 返回原容器引用。不为避免 map 引入 PImpl、复制布局或修改 shader/material 绑定策略。
4. 全仓检查 `ShaderPropertyBinding`、`ShaderNativeBinding`、`EShaderNativeBindingKind`、`ShaderBindingLayout` 及其 `Find/Bindings/NativeBindings` 使用。使用具体成员或按值类型的头/CPP 直接包含新头；仅指针/引用/Ref 声明的头使用前向声明。CoreType 本身还有其他 map 使用，不盲删 `<unordered_map>`；只删除已确认无用途的 include。

**Acceptance Criteria（静态）**

- 句柄类型与 Registry 类、slot 类型均唯一真实定义；GpuHandle.h 不引入资源/Registry；GpuResource.h 不直接或通过新增路径引入完整 Registry。
- Adopt/Publish 的模板调用、DLL 导出、单例路径和 deleter 与原语义逐项对照一致；Registry 算法、锁、原子、fence、generation 和测试友元没有行为改动。
- CoreType.h 中没有 ShaderBindingLayout 的完整类体或绑定 map，且不反向 include 新布局头；真正访问布局的消费者具备完整定义。
- 保持 GPU resource 与 binding layout 对象布局、引用语义及热路径算法；没有额外 per-resource 分配、同步或动态分派。
- 检查所有相关构建源登记、生成入口和调用者；记录仍然存在的合法传递链，而非宣称全部 388/397 TU 不再包含目标头。

### M5 — RenderFrameContext 独立

**当前问题**：GraphicsContext.h 通过 `_producing_frame` 值成员依赖整个 RenderingData.h，而真正需要的帧上下文仅有五个字段。

**实现**：

1. 新建 `Engine/Inc/Render/RenderFrameContext.h`，保持 `Ailu::Render` namespace，使用必要的基础整数定义，前向声明 `FrameResource`、`FrameAllocator`，原样迁移：

   ```cpp
   struct RenderFrameContext
   {
       u64 _frame_index = 0u;
       FrameResource *_frame_resource = nullptr;
       u32 _frame_slot = 0u;
       FrameAllocator *_frame_allocator = nullptr;
       u64 _slot_epoch = 0u;
   };
   ```

2. `RenderingData.h` 直接 include 新头，移除原定义及仅用于该定义的重复前向声明（若其他内容仍需声明则保留）。`GraphicsContext.h` 改 include RenderFrameContext，不再直接 include RenderingData。检查其他方法签名及默认参数依赖，补具体窄头或前向声明；不要为解决一个缺失符号重新 include RenderingData。
3. 全仓扫描 `RenderFrameContext`、`GetProducingFrameContext`、`_producing_frame` 及 GraphicsContext 直接消费者。只使用帧上下文的代码直接 include 新头；访问 FrameResource/FrameAllocator 成员的代码 include 其真实定义；实际消费 RenderViewContext、RenderingData 等内容的实现显式包含 RenderingData。检查 DX12 后端、Renderer、GpuCommandWorker 等关键调用处。
4. 保持 BeginFrame、SealFrame、FrameSlot、epoch、allocator、FrameTicket、Fence 及生产消费调用关系不变，禁止改帧协议或把借用指针改成智能指针。

**Acceptance Criteria（静态）**

- RenderFrameContext 唯一定义，字段、顺序、类型和默认值与基线一致。
- GraphicsContext.h 不直接包含 RenderingData；新 FrameContext 头不包含 FrameResource/FrameAllocator 完整头、RenderingData、DrawSubmission、Terrain、Postprocess 或 RenderGraph。
- 所有真实 RenderingData 使用者明确补齐 include；检查 GraphicsContext 的静态传递链并报告仍存在的合法依赖。
- 帧协议、渲染任务调度与资源生命周期逻辑无修改。

## Current Milestone

全部五项实现、静态 gate、正常 AHT 和追加 build-debug 编译/链接验证完成。第三轮构建退出码 0，修复已关闭；运行时与性能验证尚未执行。

## Progress

- [x] 基于诊断报告确定五项范围；在源码快照核对主要定义、序列化方法及 SystemView 调用。
- [x] M1：Sampler / ImportSettings / Parser 依赖收敛；局部静态验收。
- [x] M2：Streaming 类型与非模板序列化外移；局部静态验收。
- [x] M3：EntityTypes / SystemView；局部静态验收。
- [x] M4：GPU Registry / ShaderBindingLayout；局部静态验收。
- [x] M5：RenderFrameContext；局部静态验收。
- [x] 全局静态审查、差异清单、优化记录和最终交付。

## Decision Log

| 决策 | 原因 |
|---|---|
| 单文件五 Milestone，局部静态 gate 自动推进 | 用户指定单文件、仅实现和静态检查；不安排阶段性 build 或人工审批 |
| M1 同时拆 legacy sampler 类型 | TextureImportSetting 按值持有 SamplerDesc，否则无法切断 Texture 完整依赖 |
| M2 streaming 序列化放新 CPP，其他文档方法放原 AssetDocument.cpp | 值契约独立，同时尽量少引入新编译单元 |
| M3 使用显式 data/size span | 当前 SystemView 调用均为 range-for；无需 ranges 的泛化能力 |
| M4 Registry 实现优先保留 GpuResource.cpp，使用窄非模板转发 | 只隔离头依赖，保持原发布/回收语义；避免 per-resource PImpl 与无必要 CPP 拆分 |
| M5 单独值合同头 | 不改变 frame protocol，仅移动五字段结构 |
| 生成代码仅由现有正常生成器更新 | 文件迁移涉及反射宏和注册；不允许手工伪造生成文件或触发编译 |
| 使用原输入单文件 ExecPlan | 用户明确指定，覆盖仓库大任务默认拆分策略 |
| streaming 源声明显式 public | 保持 AHT 文件级访问状态变化前的原属性可见性；不改 C++ 字段/布局/行为 |
| PendingResourceReleases 两方法外移原 CPP | 防止 GfxCommand 内联方法重新引入完整 Registry；方法分别导出 |

执行者将新决策逐条追加；记录具体理由、影响文件、是否超出原计划，不在事后隐去偏离。

## Surprises & Discoveries

计划制定时已确认：

- `Ref<T>` 是 `std::shared_ptr<T>` 别名，但具体 inline 成员和模板使用仍须检查完整类型，不能一概前向声明。
- SamplerDesc 与 TextureSamplingSettings 都带反射宏，不能只移动裸 struct 后忽略 AHT。原 IParser、Texture、AssetDocument 的 generated 文件按源文件组织。
- `Scene.h` 已有 SceneAssetDocument 前向声明，真正阻碍之一是 streaming 值成员；已识别三个 streaming struct 的六个内联序列化方法与其余九个文档方法。
- GpuResource 本身仍有 mutex/atomic 成员；Registry 隔离不等于可移除所有标准库同步头。
- CoreType 另有其他名称注册 map，因此拆除 ShaderBindingLayout 后不一定能删除 unordered_map include。
- 源码快照不包含完整构建和 AHT 工具，不能在制定计划时确认新增 CPP 的登记方式或正常生成命令。执行者在完整仓库内核对。

执行时追加新发现，特别是意外依赖链、不可直接前向声明的类型、生成器路径限制或必须保留的兼容 include。

## Validation

### 执行前静态基线

保存 `git status --short` 与相关文件当前 diff（包括 staged/unstaged），不清理用户变更。记录每个目标头的直接 include 消费者及重点符号引用；对修改前的关键函数体、字段、反射属性、序列化 key 留下可对照的基线。可使用 `rg`、`git grep`、Python 静态扫描；无需运行 C++ 编译器或生成编译数据库。

### 每个 Milestone 静态 gate

按对应 Acceptance Criteria 逐项标记 `PASS (static)` / `BLOCKED` / `NOT VERIFIED`；不以全文搜索零结果代替完整类型检查。确认定义唯一、声明/实现签名一致、命名空间/导出、模板可见性、直接 include、传递链、反射与源登记。发现不一致先修复本项；无编译/运行条件造成的未验证项如实保留，不把它标成通过。

### 全局静态检查（完成 M5 后一次集中执行）

1. **依赖扫描**：全仓搜索新旧头名和迁移符号，包括 Engine、Editor、Player、SDK、测试、工具等实际存在目录。用 Python 或现有静态 include 图工具解析项目内 include，按真实 include root 归一化路径；记录未解析或条件编译边。对照 baseline 输出各目标头直接 fan-out/fan-in 及目标链变化；静态图不等于实际预处理后的 TU 数量。
2. **目标边界复查**：检查 `ImportSettings → Texture/IParser`、`Scene → AssetDocument`、`EntityTypes → Entity/ComponentManager`、`GpuResource → Registry`、`CoreType → ShaderBindingLayout`、`GraphicsContext → RenderingData` 是否存在直接或新增绕行路径。因其他合法既有消费者而存在间接边时，列明具体链和原因，不盲目拆其他 subsystem。
3. **完整类型与符号**：逐一审查值成员、继承、sizeof、delete/unique_ptr、模板实例化、成员调用、nested type、inline/default 参数、智能指针和标准容器。所有非 inline 实现与声明匹配、导出标记正确，不存在重复定义、遗漏函数或新增循环 include。检查新增头不依赖 PCH 才能获得关键类型；本项仅静态审查，不运行 header standalone 编译。
4. **语义差异审查**：比较被移动的定义与函数体；记录允许变化（文件归属、include、非模板 out-of-line、SystemView span、GPU 无类型转发）。重点确认反射字段、序列化 key/default/条件分支、Registry 锁/fence/deleter/generation、Shader 查找、FrameContext 字段无意外改变。
5. **生成与构建登记**：检查反射源文件发现、generated include 与新/旧类型唯一注册、DLL 导出、新 CPP 纳入目标、既有源移除（如有）。若无需编译的现有生成工具可用，检查生成产物一致性；否则标记 `NOT VERIFIED / codegen pending` 并注明后续真实构建动作。绝不手改生成宏骗过检查。
6. **Diff 检查**：执行 `git diff --check`，同时审阅 staged、unstaged 和新文件；新文件需显式读取或使用安全的 `git diff --no-index` 检查，不以普通 git diff 的缺失输出忽略 untracked 文件。检查无无关格式化、PCH/构建参数修改、第三方变更或覆盖既有用户修改。

最终记录格式：

| 检查项 | 状态 | 证据/命令或具体路径 | 剩余问题 |
|---|---|---|---|
| M1–M5 局部静态验收 | PASS (static) | 各阶段执行记录、build-followup-semantic.txt | 运行未验证 |
| 全局 include/完整类型/唯一符号 | PASS (static) | static-include-audit.json / consumer-review.json，12 项边界、0 新循环、0 新未解析 include | 图包含条件分支，不展开外部/STL，不等价于编译 |
| 语义差异审查 | PASS (static) | 15 个 archive 方法、GPU/帧原实现、8 struct + 6 enum 注册块基线对照 | 无运行时证据 |
| AHT 与源登记 | PASS / codegen + Debug build completed | 正常 build 流程更新生成宏；新 CPP/生成单元实际编译链接通过 | 不证明旧资产运行兼容性 |
| git diff --check / 新文件检查 | PASS（手写源码） | 全工作区 diff --check exit 0；15 个新文件显式检查 | 3 个新 gen.h 有正常 AHT 输出的尾随空格，保留未手改 |
| 编译/链接 | PASS (Debug) | build-debug-03.log，最终退出码 0；Engine/Editor/插件及当前 preset 默认目标 | 非运行时验收 |
| 运行、性能复测 | NOT RUN | 无 | 后续按用户要求独立安排 |

## Known Follow-ups

- 正常 AHT 与当前 build-debug preset 已完成；必要的运行时回归仍待用户另行安排。
- 未来可重新采集 FE、BE、TU 传播、模板事件及 header-touch 增量编译，验证真实收益。本次不承诺秒数或百分比。
- 未纳入的其他优化点继续保留原诊断报告，不在本任务自动推进。
- 若仓库已有编译优化记录规范，交付时按既有位置追加本轮记录；包含问题、方案、背后原理、静态依赖变化、未实测声明。若没有既有规范，将记录直接写入本 ExecPlan 的 Outcomes，避免创建额外任务文档。

## Outcomes

IMPLEMENTED / PASS (static + Debug build/link)：M1–M5 已实现，追加依赖修复后 build-debug 最终退出码 0。初轮仅静态阶段的历史记录保留如下；本次正常构建完成 AHT/configure/compile/link，未手改生成文件、未运行测试程序或采集性能。未提交或清理工作区。

新增手写源码：

- `Engine/Inc/Framework/Interface/ImportSettings.h`
- `Engine/Inc/Render/SamplerTypes.h`
- `Engine/Inc/Scene/SceneStreamingTypes.h`、`Engine/Src/Scene/SceneStreamingTypes.cpp`
- `Engine/Inc/Scene/EntityTypes.h`
- `Engine/Inc/Render/GpuHandle.h`、`Engine/Inc/Render/GpuResourceRegistry.h`、`Engine/Inc/Render/ShaderBindingLayout.h`
- `Engine/Inc/Render/RenderFrameContext.h`

正常 AHT 新增三组 gen.h/gen.cpp，旧 IParser 生成单元正常置空；Texture/AssetDocument 保留其余反射类型。所有迁移注册唯一，8 个 struct、6 个 enum 和剩余 AssetDocument 类型/属性注册与执行前生成基线一致。

IParser 的直接消费者从 35 降至 2，Entity.h 从 40 降至 15，均为静态项目文件数而非 TU。Scene → AssetDocument、AssetDocument → JSON/特化、GpuResource/GfxCommand → Registry、CoreType → 完整 Layout、GraphicsContext → RenderingData 的目标链均断开；值合同不反向包含旧高层头。无新增 include 循环和新增未解析 quoted include。CoreType 仍因真实 Binding 值成员包含 RHI Binding，Shader 等仍因真实资源合同包含 GpuResource；不声称全体 TU 都免于这些头。

基线与证据：`F:/AiluEngine/TestArtifacts/CppBuildDependency-20261215-01/`。`changed-files.txt` 为完整源码/生成文件迁移清单，`task-source-diff.patch` 是相对此轮实际工作区的差异；`static-include-audit.json` 含 fan-in/fan-out、路径和条件分支图局限；`consumer-review.json` 解释保留的不完整类型/通用 serializer 和同名方法候选；`semantic-audit.txt` 与各阶段 AHT log 提供语义和生成证据。全仓其他实际源码目录（AiluMath/Tools/Scripts 等）搜索未发现需迁移的相关消费者。

架构更新：`Doc/architecture/cpp-build-boundaries.md`、`asset-system.md`、`scene-ecs.md`、`texture-sampling.md`。
性能工程笔记：`Doc/performance/2026/2026-12-15-cpp-build-dependency.md`，说明机制、代价及证据等级；无新实测速度数据。

NOT VERIFIED：旧资产运行时兼容性、实际渲染/Editor 行为和编译性能改善。真实编译/链接已在追加验证中通过，详见末节。三份新生成头的正常 AHT 尾随空格保留，未扩大范围修改生成器。

## Resume Protocol

1. 每次恢复先读取本文件的 Current Milestone、Progress、Decision Log、Surprises & Discoveries、Validation，再读取当前 Milestone 的实现与验收条件；无需重新分析所有已完成项。
2. 查看真实工作区状态和上次改动；根据静态验收证据确认已完成项，不覆盖用户或其他 Agent 的变化。不因 context compaction 重复迁移定义或重做已完成步骤。
3. 每完成一个 Milestone 的局部静态 gate，立刻更新 Progress、Current Milestone、Decision Log 与发现记录，自动推进下一项；遇到真实静态阻塞则先修复，无法解决时保留当前阶段并记录具体原因，不跳过。
4. 所有实现完成后执行一次全局静态审查并填写 Outcomes。不要自行开启 Build、运行时验收或性能采集；最终报告明确仅实施与静态检查。

### M1 执行记录（2026-12-15）

PASS (static)：Sampler/ImportSettings 原声明逐字对照基线；两个窄头无 IParser/Mesh/Clip/Texture/Allocator.hpp/GpuResource 可达链。配置消费者迁移窄头，具体资源操作补直接 include。保留 IParser 全局兼容别名及空 generated include，AHT 正常将旧生成单元置空。现有 Debug AHT 输出契约为 v4，代码生成退出码 0，新反射全名正确。Engine 源 glob 与根 CMake generated-header 收集覆盖新文件。证据：F:/AiluEngine/TestArtifacts/CppBuildDependency-20261215-01/m1-aht.log。编译/运行 NOT RUN。

### M2 执行记录

PASS (static)：15 个方法的函数体去除空白后与开始时基线完全一致；六个 streaming 方法在 SceneStreamingTypes.cpp，其余九个在原 AssetDocument.cpp，原 AnimationEventDocument 定义保留。Scene、streaming 值头与 AssetDocument 的静态 include 图均无 JsonArchive/SerializeSpecializations 可达路径；Scene 无 AssetDocument 可达路径。所有实际访问文档的 CPP 已有显式文档 include，EntitySerializer.h 仅保留文档前向声明。新 CPP 被 Engine CONFIGURE_DEPENDS glob 覆盖，三个反射 struct 由现有 AHT 正常生成，退出码 0。旧资产运行验证 NOT RUN。

M3 include 迁移清单：

- `Engine/Inc/Animation/AnimationEvent.h`
- `Engine/Inc/Animation/AnimationRuntimeSnapshot.h`
- `Engine/Inc/Audio/AudioTypes.h`
- `Engine/Inc/Scene/Component.h`
- `Engine/Inc/Scene/EntityReference.h`
- `Engine/Inc/Scene/EntitySerializer.h`
- `Engine/Inc/Scene/SceneCommand.h`
- `Engine/Inc/Terrain/TerrainInstanceQuery.h`
- `Engine/Inc/Render/DDGI/DDGITypes.h`
- `Engine/Inc/Physics/2D/Physics2DTypes.h`
- `Engine/Inc/Framework/Script/ScriptAnimator.h`
- `Engine/Inc/Framework/Script/ScriptAudioSource.h`
- `Engine/Inc/Framework/Script/ScriptCamera.h`
- `Engine/Inc/Framework/Script/ScriptCollider2D.h`
- `Engine/Inc/Framework/Script/ScriptEntity.h`
- `Engine/Inc/Framework/Script/ScriptPhysics3D.h`
- `Engine/Inc/Framework/Script/ScriptRigidBody2D.h`
- `Engine/Inc/Framework/Script/ScriptSpriteRenderer.h`
- `Engine/Inc/Framework/Script/ScriptVfx.h`
- `Engine/Src/Render/SceneRenderPreparation.h`
- `Editor/Inc/Common/Selection.h`
- `Editor/Inc/Common/TransformGizmo.h`
- `Editor/Inc/Widgets/AssetBrowser.h`
- `Editor/Inc/Widgets/AssetBrowserOperations.h`
- `Editor/Inc/Widgets/EditorLayer.h`
- `Plugins/BlenderLiveLink/Inc/LiveLinkSession.h`
- `Engine/Inc/Physics/2D/Physics2DWorld.h`

### M3 静态 gate

PASS (static)：EntityTypes 原定义逐字保留，只有 Types.h 依赖；Register/组件存储/系统调度实现未改。两个 span 分别保留可变 Ref 与 const Ref 语义，借用原 _systems.data()/size()，不复制 Ref。全仓找到六个实际 SystemView 调用（比快照增加 Test/VfxSceneSmoke.cpp），均为 range-for，循环未增删 _systems。Entity/Entity.inl/ComponentManager 不再使用 ranges；三个真实 ranges 消费 CPP 显式包含相应标准头。Physics2DWorld 仅借用 Register，改为前向声明并显式包含 set。AHT 正常生成退出码 0。

### M4 执行记录

PASS (static)：句柄、Registry 全部声明（slot/统计/private/friend/ReadScope/QuiescentMutation）、GpuResource 对象声明、ShaderBindingLayout 完整声明原样迁移；GpuResource.cpp 原有全部实现逐字保持。Adopt/Publish 仅替换三个 Registry 调用为 AILU_API 非模板转发，nullptr、unique_ptr 转移、deleter 捕获 handle、异常文本及失败路径保留。GfxCommand 的 PendingResourceReleases 析构和 Retire 原方法体外移原 GfxCommand.cpp，分别导出；这是切断公共 Registry 传播所需的最小调整。Registry 的正常消费者在 CPP/测试定义头显式包含新头，没有 Engine/Editor 公共头重新引入 Registry。DrawSubmission/D3DTextureView 仅用句柄，改 GpuHandle。Shader 布局操作处补显式完整头；Shader/Compute/RayTracing Shader 的 Ref/指针声明保留前向声明。GpuResource/GfxCommand → Registry、CoreType → ShaderBindingLayout 静态可达链均不存在。CoreType 的 RHI Binding 值成员仍需 Binding.h，其他 map 保留。AHT 正常生成退出码 0。

### 全局审查发现与修复

- AHT 的访问修饰记录从文件级初始 false 开始，原 streaming struct 在 AssetDocument.h 中继承前文 public 状态，迁到独立头后生成属性 _is_public 变为 false。仅在新 streaming 源声明显式添加 public:，恢复原 C++ public 语义与原生成元数据，不修改 generator 或生成文件。以生成注册函数块与基线逐项比较验收，不能只看 AHT 退出码。
- 补 AudioSystem 对 Entity/System 的显式依赖；Physics3DAuthoring 借用 Register 用前向声明；Physics2DWorld.cpp 访问 Register 需完整 Entity；ShadowSystem.cpp 操作 RenderTexture 需完整 Texture。具体测试 layout 操作补窄完整头，原先通过文档获取 JsonArchive 的实现和测试补真实 include。
- 仅有 SerializerWrapper 名称不意味着需要 SerializeSpecializations：Ref、基本数值、反射文档与可调用 Serialize/Deserialize 的类型由 Serialize.h 定义的通用适配器处理；保留已有真正特化/容器使用处的显式依赖。
- 原 IParser 全局 Mesh/Texture2D/CubeMap 别名仍保留。切换到 ImportSettings 的具体 CPP 若使用裸资源名，补本文件 using 声明，不把兼容别名污染窄值合同。

### M5 与最终验收记录

PASS (static)：RenderFrameContext 五字段及前向声明逐字保留；GraphicsContext 无 RenderingData 可达链，实际 FrameResource/Allocator 操作已有完整头。
所有新增 RenderingData 实际消费者直接包含其完整头；最终静态扫描未发现断边后遗漏的 render data 消费者。Begin/Seal/slot/epoch/fence、Renderer、RenderPipeline、GpuCommandWorker 与 D3DQueue 的实现去除 include 后与基线相同。

八个新窄头/管理器头、一个新 CPP、六个正常生成文件共 15 个新文件已逐个读取/文本检查；手写源码无新增尾随空白。
源码基线中所有文件仍存在，生成器仅正常更新其输出/缓存，PCH/编译参数/第三方库不变。未手工改任何反射输出。
51 个宽泛符号候选已分类核对：前向声明/Ref、Serialize.h 通用适配、以及与 ECS 无关的 Register 同名方法；具体结果见 consumer-review.json。
最终无实现阻塞；编译、链接、测试与性能复测均为 NOT RUN（按要求），不宣称完整可编译。

### Build-debug 追加验证进度

- 用户追加授权覆盖原仅静态限制；只使用 build-debug preset，未运行 smoke/Editor。
- 首轮 build-debug 退出码 1，失败 target Engine；主要 C3646/C4430/C7568/C3861/C2027 为缺少类型、别名、宏或完整定义，其余为连锁诊断。未进入相关新符号的成功链接验收。
- 9 个手写文件修复与正常 AHT 的 4 个生成头宏行号更新；相对本次跟进开始时的精确差异见 build-followup-diff.patch。
- 原目标边界保持；数学别名用选择性 using，RootMotionSettings 的值定义由 AssetDocument 显式包含 Clip 提供，其余 include 都位于真实消费者。
- 第二轮结果待完成后填写；必要验证仍为 build-debug 编译/链接与静态边界复查，不安排性能复测。

- 第二轮已产出 Engine_d.dll；BlenderLiveLink 的 LiveLinkReuseCache 显式包含 Vector.hpp 并 using Math::Vector4f，Selection 显式包含 List.h/algorithm，ResourceBrowser.cpp 显式包含 Log.h。等待第二轮结束后统一复编，尚未宣称完整 preset 通过。

### Build-debug 最终结果（2026-12-15）

PASS (Debug build/link)：最终执行 `cmake --build --preset build-debug` 退出码 0，日志 `build-debug-03.log` 无编译/链接 error。
Engine_d.dll、AiluBlenderLiveLink.dll、Editor.exe 及当前 preset 默认工具/测试目标成功构建；测试可执行文件仅编译链接，没有运行。
没有额外指定 Player 或非默认 target，不据此声称其已验收。

共修复 14 个手写文件，正常 AHT 更新 4 个生成头的行号宏；没有手工修改生成文件。除上述依赖遗漏外：

- `Test/UIAnimationSmoke.cpp` 在末尾包含 Windows.h 后重新引入 DrawText 宏；在该 include 后显式 undef，使 UIRenderer::DrawText 调用保持原意。
- `Engine/Inc/RHI/DX12/D3DRenderPassAttachment.h` inline 实现按值使用 D3D12 render-pass 结构，补直接 d3d12.h。开始五项拆分前的字节基线已缺此 include，属于构建暴露的既有自包含遗漏，不归因为本次拆分。

最终静态复查仍为 12 项边界通过、0 新 include 循环、0 新未解析 quoted include；所有迁移序列化/实体/句柄/资源/Registry/layout/帧合同及反射注册对照通过。
本跟进开始时的三份相关反射 gen.cpp 内容完全不变；4 个 gen.h 仅正常行号更新。
git diff --check 通过，已有工作区修改保留。

最终证据：`build-followup-result.json`、`build-followup-diff.patch`、`build-followup-changed-files.txt`、`build-followup-static-summary.txt`、
`build-followup-semantic.txt`、`build-followup-diff-check.txt`。完整日志不复制到文档。
运行测试、实际视觉与性能收益仍未验证；无实现或编译/链接阻塞。
