# AiluEngine C++ 编译依赖治理：基础设施、资产文档与剩余模块边界

> 执行计划 | 2026-12-15 | 修订版 v2（双机器诊断与旧 Archive 清理） | 分目录执行 | 面向实现 Agent | 仅实现 + 静态检查
>
> 输入：2026-12-15-cpp-build-diagnosis-fresh.md（i7-8700）、2026-12-15-cpp-compilation-diagnosis.md（7950X）、AiluEngine_Source(6).zip；以执行时仓库实际代码为准。当前文档不是新的性能测量报告。

## Purpose

延续此前 AssetSystem 实现隔离、组件分族、渲染/UI 头依赖收窄等工作。在 i7-8700 已成功将 Editor Debug Rebuild 降到 432.926 秒、同版本在 7950X 观测到 141.729 秒的基础上，优先消除剩余公共入口中无关的实现依赖、重复模板实例化与跨领域聚合成本，同时缩小日常修改的增量失效范围。

本轮不是追求最少头文件数量，也不是继续全面重构引擎。采用明确的值契约、前向声明、非模板实现外移与文档分族，尽量不改变运行时成本和架构。完成六项任务后仅做静态验收；真实构建和性能复测由用户另行安排。

## Scope

- M1：旧 Archive 废弃接口清理、Log / Utils / Serialize 基础设施依赖隔离、Object 与 AssetResidency 解耦、Type 普通实现收口。
- M2：AssetDocument 资产文档分族，优先独立 AssetDocumentHeader。
- M3：AnimationSystem / SkinningSystem / JobSystem 依赖隔离。
- M4：EditorApp / Renderer 公共入口收窄，明确切出 CommonPasses 与 Terrain 状态值契约。
- M5：Shader / RenderGraph / BVH 普通实现及值契约收口，DrawSubmission 值契约和 Registry 存储分离。
- M6：AssetParser 工厂迁出公共头、Texture.cpp 无用工厂 include 清理。

包括所有直接受影响的 Engine、Editor、Player、测试/工具、反射/脚本生成输入，以及实际需要的 CMake source 登记。完整仓库可能包含 ZIP 未提供的其他目录；不要只修复报告中的示例调用点。

## Non-goals

- 不运行 CMake configure/build、MSBuild、devenv、cl/clang/gcc 编译、链接、Editor、Player、测试程序、ETL 采集或性能基准；不以语法编译代替这里规定的静态检查。
- 不修改 /MP、/m、PCH 内容、Unity Build、Modules、MSVC 版本、编译优化等级、第三方库构建策略、Debug harness 配置。需要登记新增 CPP/反射输入时，只做必要的源码清单修改，不改变构建策略。
- 不重做已完成的 AssetSystem PImpl、组件分族、Buffer/Shader/Material/CommandBuffer/UI 解耦、Vector/Quaternion 格式化、现有 span 收窄。允许 M5.4 中 Material.h 对 DrawSubmission 窄值契约的必要 include 调整，不是重新拆分 Material。
- 不修改反射标识、资产版本、活跃序列化 schema、Lua API、GPU 资源协议、RenderGraph 调度规则、Job 系统并发协议和资源所有权。仅允许 M1.0 经完整仓库审计确认已废弃的旧 Archive 体系删除；禁止把仍受支持的旧资产迁移或 SDK 接口误判为死代码。
- 不拆分 ScriptUI.gen.cpp，不重构 Meta 和 AssetResidency 控制块，不引入新全局服务、通用依赖注入层或大规模 PImpl。
- 不为了降低编译指标增加每对象堆分配、复制/引用计数、每帧锁、虚函数调用或热路径字符串分配。
- 不承诺 6 分钟或 5 分钟的 Rebuild。它们是后续复测的工程目标，不是本轮验收门槛。

## Architecture Constraints

1. 优先修复实际依赖边，不按文件 inclusive 排名机械拆分。指针、引用和适用的智能指针允许不完整类型；值成员、基类、variant、需要实际布局的模板、inline new/delete 与反射生成代码保留必要定义。
2. 模板保留类型相关部分，普通实现移入现有 CPP；小值类型、constexpr、必须在编译期求值的逻辑、性能关键访问器继续合理内联。不得修改数据布局换取更容易前向声明。
3. 保持符号名、命名空间、公开签名、const/noexcept、默认参数、虚函数及导出属性、智能指针类型与所有权。默认参数只在头中保留一次，定义不重复；迁出的 DLL 公共调用必须可导出。M1.0 的废弃 API 删除是唯一有条件的接口清理例外：须完成完整引用及兼容契约核对，不得删仍有消费者的接口。
4. 文件尽量保持自包含。使用者直接包含所需契约，禁止依赖 PCH、兼容聚合头或偶然 include 顺序掩盖缺失声明。不把一个重头改名后重新引入同样的依赖。
5. 不直接手改生成文件、伪造 GENERATED_BODY 行号宏、让同一个反射类型同时处于两个生成单元。涉及反射头移动时按仓库既有 AiluHeadTool 流程处理；保持生成注册唯一且顺序要求不变。
6. 生成代码属于本轮实现而非测试：如仓库要求已提交的生成产物同步更新，允许使用仓库现有、已可用的生成工具做必要的源码生成（不允许为此编译工具或引擎）。若工具不可用且无法满足已提交产物一致性，停止当前 Milestone，记录阻塞并请求用户提供可用生成工具/授权；不得写假产物。若仓库明确在正常构建时自动生成且产物本来不受版本控制，则静态验收生成输入、发现规则及不存在旧产物冲突的设计即可，记录生成未运行。
7. 保持工作区已有改动、文件编码、行尾和现有代码语义；禁止 reset/checkout/revert 用户修改。新变量 snake_case，成员变量 _snake_case，静态变量 s 前缀，常量 k + 驼峰，类/结构体/函数驼峰；按 160 列组织代码。既有名称不因风格调整而破坏 API（M1.0 经审计的废弃 API 删除除外）。
8. 每个 Milestone 实现完即进行其局部静态验收；通过后直接进入下一项，无需每阶段等待用户确认。不得在未通过时跳过阶段；最终进行统一静态审计。未运行的构建/测试不得声称通过。

## Baseline

来源：fresh 报告及上一轮 optimized 报告。相同机器 i7-8700（6C/12T）、约 31.79 GiB RAM，VS 2026 BuildTools、MSVC 14.50.35717，Editor x64 Debug、C++20、PCH 开启、Unity OFF、Engine/Editor /MP。报告为 Level3 插桩单次观测；并非可归因的严格 A/B 实验。

| 指标 | 上一轮 | 当前 |
|---|---:|---:|
| Editor Rebuild 墙钟 | 525.331 s | 432.926 s |
| FE 累计 elapsed | 4397.457 s | 3548.266 s |
| BE 累计 elapsed | 693.074 s | 568.033 s |
| FE+BE | 5090.531 s | 4116.299 s |
| 模板活动 | 6,369,387 | 5,765,659 |
| 唯一源码路径 / 编译实例 | 917 / 918 | 918 / 919 |
| Engine 自有 CL task union | 306.795 s | 253.680 s |
| Editor 自有 CL task union | 136.253 s | 106.252 s |
| Shader.h inclusive / TU | 138.399 s / 151 | 69.333 s / 92 |

本轮重点：Log.h 63.117s/520 TU、Utils.h 57.525s/535 TU、Serialize.h 55.316s/415 TU；AssetDocument.h 78.605s/70 TU、Scene.h 78.791s/139 TU；future 51.286s/152 TU；Shader.h 69.333s/92 TU、RenderGraph.h 27.882s/47 TU；FBX SDK 11.985s/5 TU。BVHBuilder.h 5.783s/176 TU。这些是有重叠的解析活动，不可相加作为节省时间。FE 占累计工作量 86.2%；本轮不是链接器优化任务。

已知源码：SkinningSystem.h 持有 Vector<Ref<WaitHandle>>（可检查不完整类型，而非“完全没有任务类型”）；ComputeShaderKernelId 及无效值已在 Render/CoreType.h；AssetDocumentHeader 使用 AssetCommon.h 的 AssetDependency/版本常量；JobGroup 在 EditorApp.h 按值持有；多个引擎公开接口已使用 forward declarations。

### 同版本第二台机器的交叉证据（新增）

7950X：16C/32T、约 31.14 GiB RAM、VS 2026、MSVC 14.52.37025（cl 文件版本 19.52.37035.0）、CMake 4.3.2、Windows 11；i7 的 MSVC/CMake/OS 不同。两次 Debug Rebuild 均为 Level3 插桩单次测量，实际工程范围与 918 源码路径/919 编译实例相同；同版本依据用户说明及相同观测范围，不能以此假定逐文件/第三方 hash 已跨机器验证。数字用于交叉定位源码依赖，不是 CPU 单项 A/B 或本轮优化效果。

| 指标 | i7-8700 | 7950X |
|---|---:|---:|
| Rebuild wall | 432.926 s | 141.729 s |
| FE / BE 累计 elapsed | 3548.266 / 568.033 s | 2194.723 / 348.028 s |
| FE+BE / FE 占比 | 4116.299 s / 86.2% | 2542.751 s / 86.3% |
| 模板活动 | 5,765,659 | 5,874,720 |
| Engine / Editor CL task union | 253.680 / 106.252 s | 67.322 / 30.145 s |
| 平均活跃 FE/BE 进程 | 9.508 | 17.941 |

第二台机器同样确认 Log/Utils/Serialize、Shader/AssetDocument/Scene 等热点传播，并提供本次新增切入点：

| 热点 | 7950X cumulative inclusive / TU | 计划切口 |
|---|---:|---|
| Transform.h | 30.579 s / 351 | M1.0 旧 Archive 审计并删除废弃运算符；不把残留实现迁出作为默认方案 |
| Object.h / AssetResidency.h | 30.062 s / 521；23.824 s / 531 | M1.4 仅切断 Object 的无关完整类型依赖 |
| SerializeSpecializations.h | 23.684 s / 129 | M1.3 特化头的日志错误路径 |
| Type.h | 47.655 s / 286 | M1.5 普通 observer / enum 查找集中实现 |
| EditorApp.h / EditorLayer.h | 42.455 s / 42；21.991 s / 42 | 已有 M4.1 前声明措施进一步得到确认 |
| DrawSubmission 中三类 map 特化 | 3.058 / 2.879 / 2.861 s，各 162 TU | M5.4 分离 Registry 存储与值契约 |

这些是互有重叠的累计活动，不是节省墙钟，也不能相加；实际传播数量可能仍来自其他必要依赖。

7950X 的 ScriptUI.gen.cpp 为 17.625s/WCTR 4.407s，是 Engine 主批次末尾；AssetSystem.cpp 虽为 22.637s，WCTR 仅 0.723s。单 MSBuild node、32 路 /MP 满状态仅持续 66.593s，表明生成 TU 分片与工程级并行值得后续独立实验；不能将 3.562s 的观测尾部差当作可直接节省的秒数。本轮继续排除编译配置和 generator 分片优化。

## Target Outcome

- 普通日志/序列化使用者不依赖全部 Utils、文件输出器和重型非模板错误路径；实际格式化模板仍具备正确类型语义。Transform 作为数学值类型不依赖旧 Archive、Log/Utils；静态确认废弃后删除旧 Archive 及其遗留运算符，现有 FArchive/JsonArchive 序列化完全保留。
- Object 不直接包含完整 AssetResidency.h；Ref<AssetVersionResidency> 的布局/拥有权及保活协议不变；PropertyInfo observer 与 Enum 查询的普通实现集中到 CPP。
- 音频、Terrain、Widget、Vfx 文档不再因公共文档头而加载 Scene/动画/物理文档全集；各资产文档只依赖实际值契约。
- AnimationSystem 不通过 SkinningSystem 传播 Shader/JobSystem；SkinningSystem 的任务等待和 ComputeShader 引用保持原逻辑；JobGroup 契约可独立使用。
- Renderer 和 EditorApp 仅因真实值成员/接口引入必要实现头；CommonPasses 和 TerrainRenderer 的完整实现不再由 Renderer 公共头传播。
- Shader registry 与 RG Builder 的非模板复杂实现集中到 CPP；只持有 BVHNode 的公共头不引入 BVHBuilder；DrawSubmission 普通值类型不传播 Registry 的四个 map；FBX/GLTF 的具体类不再由 AssetParser.h 传播。
- 兼容入口保留必要的旧接口，但真正的生产使用者迁移至窄头；无新增不合理反向依赖，静态验收记录完整，源码级风险和待复测事项明确。

## Relevant Files

以下均相对仓库根目录，文件名可随现有组织规范调整，但职责和依赖边不得变化。执行前用 git ls-files/rg 确认最新路径，新增文件须按实际 CMake/生成发现机制登记。

| Milestone | 重点文件 |
|---|---|
| M1 | Engine/Inc/Framework/Common/{Log.h,Utils.h}；Engine/Src/Framework/Common/{Log.cpp,Utils.cpp}；Engine/Inc/Framework/Core/StringEncoding.h；Engine/{Inc,Src}/Objects/{Serialize.*,SerializeSpecializations.*,Object.*,Type.*}；Engine/Inc/Framework/Math/Transform.h；Engine/{Inc,Src}/{Animation/Skeleton.*,Render/Camera.*}；Engine/Inc/Assets/AssetResidency.h；Application.cpp、Assert.cpp、EditorMain.cpp、EditorLogService；完整仓库旧 Archive 消费者 |
| M2 | Engine/Inc/Assets/{AssetDocument.h,AssetCommon.h,WidgetAsset.h,TerrainAssetDocument.h,PrefabAsset.h}；Engine/Src/Assets/{AssetDocument.cpp,AssetDocumentHelpers.h,AssetDatabase.cpp,AssetHandlers.cpp,AssetLoader.cpp}；Engine/Inc/Audio/{AudioClipDocument.h,AudioEventDocument.h}；Engine/Inc/Vfx/VfxAsset.h；SceneStreamingSystem、EntitySerializer、CookPipeline、Editor Asset/Scene/Automation consumer；AiluHeadTool/生成配置 |
| M3 | Engine/{Inc,Src}/Animation/{AnimationSystem,SkinningSystem}.*；Engine/{Inc,Src}/Framework/Common/JobSystem.*；Engine/Inc/Render/CoreType.h；Editor/Inc/EditorApp.h；AssetRef.h、RenderGraphFwd.h |
| M4 | Editor/Inc/EditorApp.h、Editor/Src/EditorApp.cpp 及 Launcher 相关 CPP；Editor/Inc/Common 下的服务头；Engine/{Inc,Src}/Render/Renderer.*；Engine/Inc/Render/{Features/CommonPasses.h,Terrain/TerrainRenderer.h}；Engine/Inc/Terrain/TerrainRuntime.h；Editor 中 BillboardMaterials / TerrainRenderStatus 消费者 |
| M5 | Engine/{Inc,Src}/Render/Shader.*；Engine/{Inc,Src}/Render/RenderGraph/RenderGraph.*；Engine/{Inc,Src}/Framework/Math/BVHBuilder.*；Engine/Inc/{Scene/Scene.h,Render/Mesh.h,Render/LightTransport/CpuTraceScene.h}；Engine/{Inc,Src}/Render/DrawSubmission.*；Engine/Inc/Render/{RenderingData.h,Material.h,SceneDrawSubmission.h}；Material.cpp、SceneRenderPreparation.cpp |
| M6 | Engine/Inc/Framework/Parser/{AssetParser.h,FbxParser.h,GltfParser.h}；Engine/Inc/Framework/Interface/{IParser.h,ImportSettings.h}；其实现 CPP、AssetHandlers.cpp、CookPipeline.cpp、AssetSystem.cpp、Engine/Src/Render/Texture.cpp |

## Milestones / Milestone Overview

| 阶段 | 范围 | 详细验收 |
| --- | --- | --- |
| M1 | 基础设施、旧Archive、Object/Type | [m1.md](m1.md) |
| M2 | 资产文档分族、AHT访问作用域修复 | [m2.md](m2.md) |
| M3 | Animation/Skinning/JobGroup | [m3.md](m3.md) |
| M4 | EditorApp/Renderer入口与值契约 | [m4.md](m4.md) |
| M5 | Shader/RG/BVH/DrawRegistry | [m5.md](m5.md) |
| M6 | Parser工厂与Texture依赖 | [m6.md](m6.md) |



按当前 AGENTS.md 规模规则拆分执行记录。原始输入：`I:/Downloads/2026-12-15-cpp-build-dependency-round5-execplan.md`；状态、验证与恢复见 [progress.md](progress.md)，当前细节见 mX.md。

### 用户后续范围调整

2026-12-15用户授权修复AHT默认/嵌套可见性状态，并明确允许只重建AiluHeadTool和生成回归（含必要CMake自动更新）。此项为原禁止构建/修改generator的明确例外；Engine/Editor/Player构建及性能采样仍不执行。旧Archive经进一步真实调用链审计后全部删除，现代JSON缺字段兼容保持。

## Known Follow-ups

后续用户授权的build-debug默认目标编译链接已通过；运行验收、相同条件性能复测及默认目标之外的构建尚未额外执行；详见progress.md的Validation和Known Follow-ups。ShaderCommand静态String保持原合同，Script生成粒度/构建策略另行评估。

## Resume Protocol

先读本README与progress.md；若仅复测，不重做已经完成的里程碑。实现细节按需要读取对应mX.md，结合当前真实git状态保留其他dirty改动。AHT工具构建是本次明确例外，不能将其当作引擎构建证据。所有后续测试产物放任务专属F:/AiluEngine/TestArtifacts目录。

后续授权更新：用户要求实际编译后，已执行完整 `cmake --build --preset build-debug`，修复暴露的直接依赖遗漏，最终exit0。Engine/Editor通过；详细日志与边界见progress.md末尾。
