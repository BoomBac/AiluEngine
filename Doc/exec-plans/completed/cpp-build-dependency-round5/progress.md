## Current Milestone

M1–M6、最终静态审计及后续用户要求的 build-debug 默认目标编译链接已完成。Engine与Editor成功；未启动程序/运行测试，未做性能复测；未额外构建默认目标之外的目标。

## Progress

| 阶段 | 状态 | 静态验收证据 / 涉及文件 / 下一步 |
|---|---|---|
| M1 | Passed (Static) | Log/Utils/Serialize/Object/Type 窄契约与普通实现迁出；旧 Archive 全删。AHT debug 正常生成，仅 Object/Camera 生成宏行号变化，生成 CPP schema 不变；引用断言与局部 diff --check 通过。 |
| M2 | Passed (Static + codegen) | 65类型/12头分族；字段原文与注册对照，无重复；AHT scope缺陷修复，工具单独构建和5类型/19字段隔离生成回归通过。五领域闭包禁边通过；CMake已在工具构建必要自动更新中发现新生成源。 |
| M3 | Passed (Static + codegen) | SkinningTypes/JobGroup/CullingTypes原值契约唯一；Animation owner/clone/move在CPP，Skinning函数体原样；头闭包无Shader/JobSystem/RenderingData；AHT正常生成通过。 |
| M4 | Passed (Static + codegen) | EditorApp四服务前声明，Renderer完整闭包无CommonPasses/TerrainRenderer/Texture；Billboard/Status/State原块相等，setter原行为移CPP；消费者、局部diff、AHT通过。 |
| M5 | Passed (Static + codegen) | Shader 6/Builder 13函数体对照；BVH布局/算法原样、public导出；DrawRegistry四map分离，值头闭包无Registry，CPP行为不变；8独立BVH目标已具源清单，diff/AHT通过。 |
| M6 | Passed (Static) | Factory只IParser契约，唯一导出CPP原三分支；Texture函数体不变；真实Gltf消费者保留；新源被既有Engine glob覆盖，后续Engine Debug链接已通过。 |
| Final static audit | Passed (Static + AHT generation) | 24项禁边闭包检查通过；65文档注册唯一、旧聚合无注册；277行号宏匹配；全工作区git diff --check通过。 |

状态：Pending / In Progress / Passed (Static) / Blocked。每项通过后在该行记录变更文件和静态检查结论，更新 Current Milestone，继续下一项；不要填写虚假的编译/运行结果。六项通过后统一检查并写 Outcomes，用户不需要逐阶段确认。

## Decision Log

| 决策 | 理由 |
|---|---|
| 按规模拆分记录 | 按当前 AGENTS.md 拆为 README/progress/mX，保持原里程碑顺序。 |
| 实现与静态验收，不构建 | 延续上一轮的执行方式；用户自行统一编译/测量 |
| 先基础设施，再资产文档 | 高传播范围优先，先得到轻量公共契约便于后续消费者收窄 |
| 文档分族保留聚合入口及持久化格式 | 降低迁移风险；非场景消费者才是关键收益 |
| Skinning 保留 Ref<WaitHandle> | 源码确有该成员；不为了避免包含而改任务协议 |
| 非模板迁出保持类型及生命周期 | 避免因编译速度牺牲运行时性能、DLL 接口和并发安全 |
| 构建参数/重 TU 生成拆分独立后续任务 | 实际收益需隔离对照；不混入本轮静态工作 |
| 双机交叉诊断补充 | 7950X 同样前端主导、同范围 919 编译实例；补充明确源码切口而非重做已完成工作 |
| 旧 Archive 首选删除而非迁 CPP | 已有现代 SerializerWrapper<Transform>/FArchive 的生成调用，旧文本接口疑似废弃；以全仓库引用和兼容审计为删除前提 |
| Object 前向声明 + DrawSubmission 分离 | 只切完整实现传播，不改资产驻留控制/Registry owner 或值布局 |
| Renderer 明确拆两个窄值契约 | 必须同时处理 BillboardMaterials、TerrainRenderStatus 和 MotionVectorPass 内联访问；不能仅删包含 |
| 保持现有六个里程碑 | 新切口融入原阶段及独立静态验收，不追加大规模重构和构建配置实验 |

执行时新增决策必须写清原因、影响、选择的最小替代方案，超出 Scope 的架构变化先向用户确认。

## Surprises & Discoveries

计划阶段已核对：

- SkinningSystem 的 _tasks 是 Vector<Ref<WaitHandle>>，而非纯 CPP 使用；前向声明是切口，不能删除类型语义。
- JobGroup 是 EditorApp 的值成员，必须提供完整窄契约。
- AssetDocument.gen.h 宏包含原头名和行号；文档拆分不能直接复制或手写旧宏。
- Engine/Editor PCH 已缓存 <format>，不把移除此 include 等同于消除日志格式化实例。
- Mesh.h、CpuTraceScene.h 和 Scene.h 同样包含 BVHBuilder.h，节点契约应系统性迁移。
- 提供的源码 ZIP 不含完整构建工程/生成工具源码，具体 CMake 与生成发现机制需由实现 Agent 在真实仓库验证。

- 第二台机器报告：Transform 351、Object 521、AssetResidency 531、SerializeSpecializations 129、Type 286 TU；DrawSubmission 的 3 个 map 特化均涉及 162 TU；这些交叉证据已用于补充 M1、M4、M5、M6。
- 旧 Archive 与现代 FArchive 并非同一体系。当前 ZIP 中未找到旧 Archive 创建/派生者，仅有 Transform、Camera、Skeleton、Joint 的遗留定义及其相互调用；AssetDocument.gen.cpp 对 Transform 使用 SerializePrimitive<Transform>/DeserializePrimitive<Transform>，已确认现代路径。须完整仓库审计后才删除，不能将 ZIP 无引用声明为全仓库证明。
- Object 的 Ref<AssetVersionResidency> 仅通过 shared_ptr 持有，Copy/MoveAssetResidency 不访问完整定义；前向声明候选不等同于 PImpl。
- Renderer 还有 CommonPasses 的按值 BillboardMaterials 与 inline MotionVector setter、TerrainRenderStatus 返回值约束，必须一起处理。
- 7950X 低并行收尾最值得关注的是 ScriptUI.gen.cpp（而非最慢累计的 AssetSystem.cpp）；本轮仅记录，单独评估生成器分片与项目并行。

执行时追加真实发现，记录现存冲突、遗漏消费者和处理理由；不要以猜测代替源码事实。

## Validation

### 局部验收

每个 Milestone 的复选框均为静态检查，**通过后才进入下一个 Milestone**。可以用文本检索、git diff、源码结构对照、只读 include 关系分析与小型静态脚本进行检查，不需要运行编译器或测试项目。已有静态脚本符合该范围时可复用。

### 最终静态审计（六项全部通过后一次完成）

1. 记录 git status --short、git diff --stat、git diff --check；保留用户既有 dirty changes，区分 pre-existing 与本轮新增问题。不要使用 git 自动清理。
2. 逐项审计禁止边：Transform -> 旧 Archive/Serialize/Utils（去除旧操作造成的边）、Object -> 完整 AssetResidency、Log -> Utils/具体文件输出器、仅文档头消费者 -> 资产文档全集、AnimationSystem -> SkinningSystem、SkinningSystem -> JobSystem/Shader、JobGroup -> JobSystem/future、EditorApp -> 仅指针/Scope 服务、Renderer -> TerrainRenderer/CommonPasses、节点消费者 -> BVHBuilder、DrawSubmission 窄值契约 -> Registry 存储、AssetParser -> 具体 SDK、无工厂使用的 Texture.cpp -> AssetParser。检查新窄契约也不逆向引入原聚合头。必要间接路径若来自其他真实值契约，逐条记录原因、不能谎称全断。
3. 以 rg -n 扫描被移动的类型/方法/宏、旧 include 与潜在调用者；检查 namespace、完整类型使用、虚析构、Scope/Ref/AssetRef、模板定义/约束、标准头（不向 std 添加声明）、直接 include、返回引用、默认参数、重载、inline 与单一定义。
4. 检查公共 API 的 AILU_API / MSVC 导入导出策略，特别是从 inline 迁到 CPP 的 Log/Utils、Serializer error helper、Shader registry 和 BVHBuilder、AssetParser。检查所有新增 CPP/反射输入的实际 CMake 发现与条件目标；构建器未执行，不能声称链接通过。
5. 对照 M2 反射类型、字段、版本、持久化 key、生成输入与产物（如有）清单；无减少或重复注册，不出现旧导出与新导出冲突。检查 Engine/Editor/Player/测试及 native/script 使用者。M1.0 单独保存旧 Archive 全仓库引用审计，包括外部 SDK 合同与现代 SerializerWrapper<Transform>/SerializePrimitive 注册不变的对照；如不能证明无使用，不强行删除或虚报通过。
6. 对日志错误分支、UTF 编码、现代序列化/Type observer/Enum、Object residency 保活、任务生命周期、AssetRef pin、RG 版本/访问记录、Shader snapshot、DrawSubmission intern/ID/hash/排序、Terrain 状态/BillboardMaterials、BVH 节点及 factory 行为进行代码级前后对照，确保没有把行为改变混入依赖重排。
7. 静态检查有未解决问题则修复后再标记通过；条件编译、代码生成、实际编译及 DLL ABI/link 正确性仍是未实测项目。不要伪造 AST/ETL 或以 include 文本图冒充完整预处理图。

参考检索（按仓库平台调整 PowerShell/rg；不调用编译器）：

```text
git status --short
git diff --stat
git diff --check
rg -n 'AssetDocument\.h|AssetDocumentHeader\.h' Engine Editor
rg -n 'SkinningSystem\.h|JobSystem\.h|JobGroup\.h|Shader\.h' Engine/Inc/Animation Editor/Inc
rg -n 'BVHBuilder\.h|BVHNode\.h|AssetParser\.h|CreateMeshParser' Engine Editor
rg -n 'LogAppender\.h|FileAppender|LogMsgModule|SerializerWrapper' Engine Editor
rg -n '\bArchive\b|SerializePrimitive<Transform>|DeserializePrimitive<Transform>' Engine Editor
rg -n 'AssetVersionResidency|AssetResidency\.h|AddObserver|RemoveObserver|GetNameByIndex' Engine/Inc/Objects Engine/Src/Objects
rg -n 'DrawSubmissionRegistry|DrawSubmission\.h|CommonPasses\.h|BillboardMaterials|TerrainRenderStatus' Engine Editor
```

上述只是起点，不是全部检查；实际目录包含 Player、工具及测试时一并扫描。使用静态脚本输出：新增/移除 include 边、仍依赖旧聚合入口的合理消费者、迁移函数声明与定义、反射对照和未验证项。不用现有诊断报告的 TU 数据冒充修改后的实测值。

### 后续复测（明确 Deferred，不在本轮执行）

用户自行用同一 Editor Debug Rebuild、工具链、harness/PCH/Unity 配置进行编译、必要运行时验收和新报告采集；对比墙钟、FE/BE 工作量、模板事件、头解析 TU 数、Engine/Editor 阶段、最重 TU 和尾部。同时可以独立触碰头文件验证增量失效范围（先选日志、AssetDocumentHeader/SceneDocuments、Animation/Shader）。不以累计 inclusive 之和推导收益。

## Known Follow-ups

- 独立测量无插桩 Rebuild 和多轮波动；真实 header-touch 增量编译基准。
- 仅稳定 STL 的 future/set PCH 候选；项目级 /m 与 /MP 配合（两台机器均单 MSBuild node，高核机器满 32 并行仅 66.593s；考虑 AiluMath/第三方前置串行及 32 GiB RAM，不盲目同时 /m32 与 /MP32）；第三方预构建；局部 Unity。分别实验，不混入本轮。
- 生成 Lua 绑定粒度（提高后续实验优先级：7950X 的 ScriptUI.gen.cpp 是 Engine 主批次尾部，WCTR 4.407s）、ScriptUI/Vfx 等较重 TU、AssetSystem.cpp 职责拆分，基于新基线再评估；只允许由 AiluHeadTool generator/metadata 驱动分片，禁止手改生成 CPP 或改 Lua API/注册顺序。
- Meta、AssetResidency 布局/生命周期修改必须另外论证运行时收益与成本，不在本轮。
- 若完整仓库的 codegen 无预构建工具，依全局约束处理任何涉及 M1/M2 等反射源头变化的阶段；不得为继续工作擅自运行构建。
- 若特定重型头仍存在不可消除的真实值依赖，记录留存原因及下一步候选，不强求零 include。

## Outcomes

六个里程碑实现及静态验收完成；实际编译性能尚未验证。

| 项 | 结果 |
|---|---|
| 实现完成的 Milestones | M1–M6；另按用户新增范围修复AHT访问作用域。 |
| 静态验收 | 各阶段局部审计、24条禁止边闭包、导出/唯一实现/字段/生命周期对照、全局diff --check通过。 |
| 代码/实际生成产物及 CMake 索引变化 | 新增窄头、12个文档头及正常生成对；原AssetDocument生成CPP清空；新增AssetParser.cpp由Engine glob覆盖。3个standalone目标登记Utils/StringEncoding。AHT构建曾自动刷新M2新生成源；后续完整Debug构建已正常发现并编译新AssetParser.cpp，Engine链接通过。 |
| 移除的关键依赖边、保留依赖及理由 | 24条禁边通过；只AssetHandlers仍真需全族聚合；Handlers/Cook保留真实Gltf静态依赖；Renderer/EditorApp真实值、RG模板/pool/variant依赖保留。 |
| 反射/序列化高风险变更的静态核对 | 65类型字段默认值不变，注册除AHT纠正原6个struct访问flags外逐块一致；其余42旧genCPP仅访问flags纠正；Lua注册/字段key/version不变，277宏行号匹配。 |
| 旧 Archive 审计结果、删除清单或合法兼容保留原因 | 经真实Scene/Skeleton/Camera链追踪删除Archive类与Transform/Camera/Joint/Skeleton旧运算符；现代JsonArchive/FArchive及缺字段兼容保留；Math同名模板形参保留。 |
| Object / DrawSubmission 依赖隔离与行为等价证据 | Object shared_ptr字段/复制移动/保活不变；DrawRegistry原4map原样移头，8值结构/断言/hash/intern/owner/ID/CPP函数体不变。 |
| 实际构建/链接/运行/新性能数据 | 用户后续授权完整build-debug，第三轮exit0；Engine/Editor/插件与默认目标编译链接通过。AHT生成回归已通过；未运行应用或测试、未测性能。 |
| Blockers、已知风险、后续复测入口 | 无实现/默认构建阻塞。AHT访问权限纠正的运行行为、资产回读及视觉/性能尚未验证；默认构建之外的目标未额外验证。 |

最终汇报应简明说明问题、解决思路、源码位置和验证证据，让用户能从优化记录中理解背后的编译机制。真实效果没有测量就写未测，不编造耗时对比。

## Resume Protocol

1. 读取本文件的 Scope、Architecture Constraints、Current Milestone、Progress、Decision Log、Surprises & Discoveries、Validation；结合实际 git status/diff 确认工作树，不重做 Passed 的项。
2. 仅加载当前 Milestone 对应文件与必要消费者；基于现有代码推进，不依赖 ZIP 的旧行号。若前置已通过但后续发现相关真实错误，只修当前相关边界并补记录。
3. 每完成一个 Milestone，执行其静态验收、更新状态与证据，然后进入下一个；中断时把未完成步骤、涉及文件及风险写入 Progress。
4. 如存在生成器、真实完整类型约束、公开 ABI 或用户改动冲突而无法安全完成，记录阻塞与最小决策请求，不做无关任务、不虚报通过。
5. 全部完成后统一静态审计并填 Outcomes；明确本轮没有运行构建/链接/测试/性能采集。将实际的构建和运行正确性验证留给用户。

## Blockers

无实现阻塞。普通 git status 受第三方 submodule 权限限制，主体使用 --ignore-submodules=all；不修改第三方。

## Next Step

build-debug默认目标已通过；后续如需继续验收，按范围进行资产回读/必要行为验证及独立性能复测。

### M1 追加决策与证据

用户要求继续追踪 Camera 文本兼容，确认文档提到的旧 Archive 只是孤立死接口。Scene handler/EntitySerializer 与 Skeleton handler 实际均经 AssetDocumentHelpers→JsonArchive/FArchive；legacy Camera 测试是缺字段 JSON。故删除旧类及 Transform/Camera/Skeleton/Joint 运算符，保留现代 schema 和数学 Archive 模板。四日志模板保留 try 内按值参数适配、禁用日志惰性求值与同步格式化；序列化 helper 在原调用点传来源。未运行构建/链接/测试。

### M2 生成器可见性问题（用户新增范围）

源文件65个类型与字段已原文对照；初次正常AHT生成发现40个struct属性_is_public受文件级状态影响。临时显式public方案已证明65个注册块可与旧输出完全一致，但用户要求修复AHT本身，故M2仍In Progress，不进入M3。正修复类型默认可见性与作用域隔离，随后移除临时标签。原Header与5个Material helper struct既有元数据为false，C++实际为public；修复后应明确记录这6个类型的元数据纠正。原计划禁止为此编译工具，因此完成修复源码后需明确工具编译/生成回归授权，或记录新binary不可用阻塞。

### AHT 修复与用户授权（2026-12-15）

用户明确允许仅 `cmake --build --preset build-debug --target AiluHeadTool`（含必要CMake自动更新）及生成回归；仍不构建Engine/Editor等。该目标exit0，普通AHT全量生成exit0；日志在 F:/AiluEngine/TestArtifacts/cpp-build-dependency-round5-20261215/。新contract为script-binding-complete-types-v4-reflection-access-v5。65资产类型源码移除临时public标签后与原文仅空白差异；生成注册除原Header+5 Material helper structs的_is_public由false纠正为true外完全一致。全仓另外42个旧生成CPP仅_is_public修正；无其他CPP代码变化，原聚合AssetDocument.gen.cpp正常清空。隔离生成回归及源码访问标志复审进行中。

M2最终：AHT隔离回归证据 `F:/AiluEngine/TestArtifacts/cpp-build-dependency-round5-20261215/aht-access-20261215T123134890Z-d5b048ef/result.json`，5类型19字段全符合预期。第一次fixture缺class_ns_map初始化退出3，正常CMake同等touch修正后新目录通过，失败证据保留。可见性纠正会影响Inspector/Automation按_is_public过滤的可观察行为；字段/schema/Lua注册不变，未做引擎运行验证。

M3发现CullResult为容器alias而非struct，新增最小CullingTypes而不伪造前声明；原RenderableObjectData布局未动。AnimationSystem原可移动，显式dtor会抑制隐式move，故CPP default move保留原潜在抛异常规格（System基类copy可能分配）。JobGroup实现CPP未变，任务协议/AssetRef pin未变。局部diff检查与AHT exit0，无引擎编译/运行。

M4保留EditorApp的RecentProjectEntry/optional<ProjectPreflightResult>、AutomationPermissionSet等真实值合同；Renderer的Environment/Shadow/View/Frame真实值保留。Environment只Ref<CubeMapGenPass>，同步前声明以消除间接CommonPasses；RenderViewRequest只shared output，去无用Texture实现依赖。76个Renderer相关消费者及36个EditorApp消费者静态检查，动态cast仍含完整TerrainRenderer。AHT增量exit0，未引擎构建/测试。

M5保留ShaderCommand全部inline String：公开符号从inline改DLL data可能改变跨模块引用和初始化合同，无安全证明不强移。Shader锁/版本/查询异常、RG 13方法完整函数体、BVH节点与BuildRange/Partition、Draw intern/hash/ID与8值结构均静态对照一致。RenderGraph仍保留ResourcePool模板的Log和真实variant/pool/派生资源值依赖，不声称全闭包去重。无引擎build/test。

### 最终回补与统一审计

M1普通函数外移使三个不链接Engine的standalone工具需要实现源，已登记现有Utils.cpp+StringEncoding.cpp/API定义，不改变链接架构。两CPP去显式PCH依赖(不修改PCH配置)，补实际标准/Windows头；numeric_limits::max括号规避Windows宏。最终整体diff --check通过，24个改进后的完整本地include解析检查通过；仍是文本图，不是预处理/编译证明。最终所有受控反射头正常AHT生成，无手工生成产物。

性能工程笔记：`Doc/performance/2026/2026-12-15-cpp-build-dependency-round5.md`。任务产物/日志：`F:/AiluEngine/TestArtifacts/cpp-build-dependency-round5-20261215/`。本工作区有大量既有 staged/unstaged/untracked 变更，最终status/stat包含这些内容，不能视作本任务独立diff；未reset、stage、commit或修改第三方。

## 后续 Debug 构建验证（用户新增授权）

用户在静态交付后要求执行完整 `cmake --build --preset build-debug`。首轮Engine编译失败，集中发现7处传递包含遗漏：EmbeddedMaterialIdentity.h的Path、Scene.h按值AssetResidencyPin、FbxParser.h的Map、UITheme.h的HashMap、Profiler.cpp的GetAllThreadNameMap、FsrRuntime.cpp的Vector和RenderPipeline.cpp的RenderPass完整定义。已补实际契约头，未修改业务函数体；Scene/UITheme生成行号由正常AHT更新，未手改生成产物。

首轮日志：`F:/AiluEngine/TestArtifacts/cpp-build-dependency-round5-20261215/build-debug-20261215T125332512Z.log`。第二轮正在执行，Engine已编译链接成功，插件及后续目标待最终结果。记录与实际性能测量仍分开。

### Debug 构建最终结果

第二轮Engine及插件编译链接通过，Editor/测试目标继续暴露Array、Scene前声明、ComputeShaderKernelId、CubeMapGenPass、GetAllThreadNameMap、Path和RenderFeature完整定义遗漏。集中修复另外6个文件的实际包含/前声明，未改业务函数体。第三轮 `cmake --build --preset build-debug` exit0，Engine_d.dll、Editor.exe及默认目标成功；未运行测试可执行文件或Editor。

第二轮日志：`F:/AiluEngine/TestArtifacts/cpp-build-dependency-round5-20261215/build-debug-20261215T125548107Z.log`。最终成功日志：`F:/AiluEngine/TestArtifacts/cpp-build-dependency-round5-20261215/build-debug-20261215T125826753Z.log`。前两轮中的C4273(DLL linkage)、C4244(wchar_t→char)警告未扩大处理；结果不是无警告Rebuild或性能测量。

经验：文本include闭包不模拟声明先后与头自包含。删去聚合头后，真正使用Path/容器alias/驻留pin/Pass方法等契约的位置需直接包含相应头，不能把重聚合头重新塞回公共入口。
