# AiluEngine Codebase Hygiene Audit

审查日期：2026-12-02。交付范围：静态审查与清理建议，未修改源码、接口、生成文件或资产。

## 1. Executive Summary

当前最主要的膨胀来源是**迁移尚未收尾、同一基础操作散落多份实现，以及公共 Helper 的职责和依赖过宽**。没有证据支持一次全仓库抽象重构，也不应把单一调用者、单一后端或带有 Legacy/Fallback 名称作为删除依据。

优先处理：JSON 手工转义的重复与行为差异、`Utils.h` 的 Win32 依赖扩散、文件摘要重复、Mesh 文档装配重复，以及 VolumetricFog 已停用却仍加载资源的 MaxZ 路径。长期收益较大的工作是结束 Render/RHI 资源描述的过渡，但必须先迁移 view/attachment/authoring 语义，不能直接删适配器。

可以较直接清理的范围很小且明确：纯注释的旧 Memory 实现、两个匿名命名空间内无引用函数、ThreadPool 无读取状态、无效 MaxZ 加载及持有，以及部分多余转发。旧场景、材质绑定、Dock 布局和 SDK 注册接口仍存在真实依赖，应区别处理。

### 基线、范围与证据口径

- 分支 `master`；HEAD `b4f09f65af4571fefa3fd5502ea5b9673e08d3e9`。开始时 `git status --porcelain` 有 **265 个修改、2 个删除、31 个未跟踪条目**；未跟踪目录算一个状态条目，不是文件总数。结论以包含这些改动的工作树为准，不归因于某次提交。
- 全仓库发现与关键词/引用扫描覆盖下表；对报告候选逐项阅读定义、调用者及相关持久化入口。**这不是全程序 AST 调用图、每行人工审查或死代码证明**。调用数指当前源码中明确的调用表达式，不是运行次数；虚调用、模板实例化和反射入口另行说明。
- 排除 `Engine/Ext`、工具的 `node_modules`/DXC 随附代码、构建/打包输出（`.artifacts`、`build`、`bin`、`obj`、`dist` 等）、日志和缓存；不把第三方示例/移植代码认作项目自研重复。`generated` 不作为清理对象，但对重要删除候选额外搜索生成注册。资产及 HLSL 用于兼容性和消费关系核实。
- 已按架构索引阅读相关边界并与源码核对。旧 `RenderObject`/`VisibilityObject`/`ViewEntity`/`FramePacket` 在当前 Render 源码中已无命中，不再列为待清理项；`AGENTS.md` 的旧路径描述落后于当前实现。
- 本次未运行构建、测试、Editor 或 GPU capture。审查没有代码变更，且正常构建会运行反射生成、可能改写源码树；此处静态证据足以建立候选清单。下文“验收”均为**后续实施要求，尚未执行**，不代表编译、运行或视觉通过。
- 交付检查：报告 8 个章节与 86 个源码/文档链接均有效；对比审查中建立的 2,154 个源码/脚本文件 SHA-256，无内容变化；Git 状态相对该基线只新增本报告。

| 范围 | 核查重点与深度 |
| --- | --- |
| Engine Framework/Common/Core/Math、AiluMath | 公共工具、字符串/路径、容器与分配器、线程设施；追踪候选调用及安装边界 |
| Engine Render/RHI/RenderGraph、Shader | descriptor 迁移、资源持有、辅助转发、pass 消费及 CPU/HLSL 边界 |
| Engine Assets/Scene/Objects/Project/BuildPipeline | 保存/读取、反射字段、旧格式、摘要及文档工具；抽查实际模板资产 |
| Animation/Input/Audio/Physics/Graph | 接口派生、状态克隆、fallback、序列化入口的静态筛查；未逐一执行资产组合 |
| Editor、Engine UI | 搜索/校验 helper、公共头、原生 UI/ImGui、持久化布局与调试面板 |
| Player、Plugins、AiluHeadTool、Tools、Scripts、Test、CMake | 构建入口、独立工具边界、SDK consumer、shader 工具兼容与 benchmark 活动入口 |

现有可复用设施包括 `StringUtils`、`StringEncoding`、`PathUtils`、AiluMath、RapidJSON/`JsonArchive`、`AssetRegistry`、内存资源和测试 runner。它们有不同契约，不能仅因“已有工具”就不经核对替换。AiluMath 的 target 实际复用 Engine Math 源文件，而非另一份数学实现（[CMakeLists.txt:7](AiluMath/CMakeLists.txt#L7)）。

## 2. Helper Duplication

分类：**A** 完全重复；**B** 语义重复但实现/边界有差异；**C** 局部相似；**D** 不必要封装；**E** 合理独立。推荐归属是后续清理目标，不要求新建公共模块。

| ID / 功能 | 实现位置、符号及当前使用 | 重复情况 | 推荐归属 | 建议 |
| --- | --- | --- | --- | --- |
| H01 字节小写转换 | 公共 [Utils.h:237](Engine/Inc/Framework/Common/Utils.h#L237) `StringUtils::ToLower`；局部副本：`ObjectDetail.cpp:81`（2 次调用）、`GraphActionMenu.cpp:28`（4）、`GraphCanvas.cpp:70`（2）、`AssetBrowserContent.cpp:83`（1）、`AutomationEditorService.cpp:45`（10）、`BuildAssetGraph.cpp:77`（1） | **A**：6 个局部副本、20 个直接调用，均对 `unsigned char` 使用 `std::tolower`；`ToLowerAscii` 虽名字不同，源码也不是独立 ASCII 算法 | 轻量字符串基础设施；搜索字段/路径策略留在各模块 | 复用转换算法，保留搜索和安全路径判断。先收窄公共头依赖，勿为复用把 Windows.h 引进更多文件；不宣称支持 Unicode case folding。见 R02 |
| H02 JSON 字符串输出 | [CookPipeline.cpp:671](Engine/Src/BuildPipeline/CookPipeline.cpp#L671) `JsonEscape`（1 次调用）；[ImageCaptureService.cpp:73](Engine/Src/Render/ImageCapture/ImageCaptureService.cpp#L73) 同名函数（2）；[AutomationSession.cpp:14](Editor/Src/Automation/AutomationSession.cpp#L14) `EscapeJsonString`（4）；[AutomationJson.cpp:62](Editor/Src/Automation/AutomationJson.cpp#L62) `WriteStringEscaped`（2） | **B**：同为 JSON 转义，但 Cook 只处理引号/反斜杠，Capture/Session 增加换行等，Automation codec 再增加退格/换页，仍未统一处理全部 C0 控制字符 | 各模块现有 JSON writer；数据模型保持各自归属 | 优先使用已有 RapidJSON writer，收敛 Editor 内部输出到同一 codec；不新增全局 JsonHelper，不让 Engine 依赖 Editor。见 R01 |
| H03 FNV-1a 文件摘要 | [CookPipeline.cpp:66](Engine/Src/BuildPipeline/CookPipeline.cpp#L66) `HashFile`（4 个本地调用）；[PackageManifest.cpp:748](Engine/Src/BuildPipeline/PackageManifest.cpp#L748) `PackageManifestReader::HashFile`（本文件 6、`ShaderCook.cpp` 3、测试 2）；另 [AssetArtifact.cpp:76](Engine/Src/Assets/AssetArtifact.cpp#L76) 返回 u64 的私有版本（1） | **B**：相同 FNV-1a/64 KiB 分块；前两者均输出 `fnv1a64:…`，但打开失败时是否清零 `size` 不同；Artifact 的返回/错误契约不同 | 先收敛 BuildPipeline 已有文件摘要入口 | 保持摘要字节与旧 cache/manifest 兼容，统一失败契约；不把 Asset 层反向接到 BuildPipeline。见 R03 |
| H04 Mesh 文档装配 | [AssetHandlers.cpp:1738](Engine/Src/Assets/AssetHandlers.cpp#L1738) `MeshAssetHandler::Save` 与 [:1811](Engine/Src/Assets/AssetHandlers.cpp#L1811) `SkeletonMeshAssetHandler::Save`，由两个已注册 handler 的虚接口使用 | 公共装配段 **A**；整个保存流程 **C**。header/source/import setting/skeleton dependency/material refs 重复；普通 Mesh 另有 `.almesh` 写入及 identity reconcile | `AssetHandlers.cpp` 内部 | 提取小型文档填充过程，保留两种保存 I/O；不用新 Manager/Factory。见 R04 |
| H05 Shader 关键字排列 | [Utils.h:340](Engine/Inc/Framework/Common/Utils.h#L340) `GeneratePermutationsHelper` / `Algorithm::Permutations`；仅 `Shader.cpp:1078,2078` 两个调用 | 归属问题：生成的是字符串列表笛卡尔积，当前只服务 Shader；并非已证实多模块通用设施 | Shader 编译/keyword 模块私有实现 | 可从公共 Utils 收回模块，保留算法与排列顺序；先确认公开 header 消费边界。见 R02 |
| H06 FileWatcher 路径转发 | [FileWatcher.cpp:159](Engine/Src/Framework/Common/FileWatcher.cpp#L159) `FileWatchService::NormalizePath`、[:389](Engine/Src/Framework/Common/FileWatcher.cpp#L389) `FileChangeDispatcher::NormalizePath`；同文件合计 10 个调用 | **D**：分别把 `path.wstring()`/WString 转交 `PathUtils::FormatFilePath`，没有新策略 | 已有 `PathUtils`；事件策略留在 FileWatcher | 可直接调用现有格式化入口；不要顺带换成 absolute/canonical。见 R08 |
| H07 AssetBrowser trim 转发 | [AssetBrowserOperations.cpp:39](Editor/Src/Widgets/AssetBrowserOperations.cpp#L39) `TrimNameCopyInternal`；[:221](Editor/Src/Widgets/AssetBrowserOperations.cpp#L221) 公开 `TrimNameCopy` 只转发；`AssetBrowser.cpp:1573,1601,1799,1819` 有 4 个外部调用 | **D**：重复的是内外两层，不是公开业务入口无用 | AssetBrowserOperations | 将实现放入现有公开函数，内部也调用它；保留 `isspace` 规则。见 R08 |
| H08 UI include umbrella | [EditorUIHelpers.h:1](Editor/Inc/Common/EditorUIHelpers.h#L1) 只 include 两个现有 helper 头；`AnimationControllerEditor.cpp:14`、`PlaceActor.cpp:2`、`OutputWindow.cpp:5` 三处 include，未发现使用其导出的 helper | **D**：无新增业务契约；AnimationControllerEditor 的 `AddPropertyRow` 是自己的成员函数 | 调用方按需包含具体头 | 建议删除 umbrella 和无用 includes；编译检查可能暴露传递 include 依赖。见 R08 |
| H09 RHI identity normalization | [RHI/Types/Buffer.h:33](Engine/Inc/RHI/Types/Buffer.h#L33)、[Texture.h:56](Engine/Inc/RHI/Types/Texture.h#L56) `NormalizeBufferDesc` / `NormalizeTextureDesc` 均直接返回入参；生产分别有 6/7 个调用，另各 3 个测试调用 | **D**：physical descriptor 无 sentinel，验证另有 API；hash/equal 也复制后再读同样字段 | RHI 类型、验证及 hash/equal 原位置 | 可以删 identity 层；保留真正的 legacy normalization、合法性检查和 hash/equal。见 R09 |
| H10 CMake 源文件收集 | `Engine/CMakeLists.txt:21`、`Editor/CMakeLists.txt:17`、`Player/CMakeLists.txt:21`、`Test/CMakeLists.txt:268` 的同名 `add_source_files_recursive`，调用数分别 2/2/2/1 | **A+D**：`GLOB_RECURSE` 已递归且默认不返回目录，包装中的目录递归分支没有输入 | 各 target 的 CMakeLists | 各 root 直接 GLOB 到独立变量，再 APPEND 到 PROJECT_SOURCES，保留累加、扩展名及 CONFIGURE_DEPENDS；无需新通用 helper。见 R12 |
| H11 JSON dotted-path split | [TextParser.cpp:102](Engine/Src/Framework/Parser/TextParser.cpp#L102) `SplitPath`（2 次调用）与 [JsonArchive.cpp:16](Engine/Src/Objects/JsonArchive.cpp#L16)（4） | 算法 **A**，上层消费者分别是 Font JSON 查询与 Archive 保存路径 | 暂留模块私有 | 很短的分隔算法不足以支撑新的共享 JSON 层；未来只在已有轻量 split 契约匹配时复用，不合并 parser/Archive |
| H12 trim / path / UI 行布局 | `StringUtils::Trim`、脚本 tokenizer/Automation trim；Editor 路径 canonicalization；`AssetEditorLayout::AddPropertyRow` 与 `ComponentEditorHelpers` | **C/E**：空白字符集、文件路径/逻辑 URI、布局列宽与裁切不同 | 各语义 owner | 保留差异。参见 §7，不按函数名字批量替换 |

H01 的局部文件均位于对应 `Editor/Src/Widgets`、`Editor/Src/Graph`、`Editor/Src/Automation` 或 `Engine/Src/BuildPipeline`。数量已排除各函数定义；计数不包含其它未纳入合并范围的 comparator、宽字符及独立 AiluHeadTool 实现。

## 3. Compatibility Inventory

| ID / 功能或接口 | 位置 | 当前用途 | 是否仍然必要 | 建议 |
| --- | --- | --- | --- | --- |
| C01 Render/RHI 双 descriptor | [Texture.h:533](Engine/Inc/Render/Texture.h#L533)、[Buffer.h:109](Engine/Inc/Render/Buffer.h#L109)、[LegacyTexture.h:10](Engine/Inc/Render/LegacyTexture.h#L10)、[LegacyBuffer.h:10](Engine/Inc/Render/LegacyBuffer.h#L10) | `Buffer.cpp:18`、`FrameResource.cpp:370`、`RenderGraph.h:340` 和 `RenderGraph.cpp:275` 等仍转换旧描述；DX12 旧 `_desc` 还生成默认 view/counter | **建议合并；当前不能直接删** | 先迁移创建者和 view/attachment 策略，再删重复物理状态与旧入口；authoring 字段不因与 RHI 不同而一并删除。R06 |
| C02 Surfel `_lighting_hysteresis` | [Component.h:703](Engine/Inc/Scene/Component.h#L703)、[AssetDocument.h:1035](Engine/Inc/Assets/AssetDocument.h#L1035) | 源码明确标注 progressive accumulation 不使用；仍有 4 个 Scene/Prefab/document 复制点及两套生成反射注册 | **运行算法不需要；外部依赖待确认** | 可去掉运行态和冗余写回，但先验证反射客户端、旧 scene/prefab 读取与迁移。不能按“无 Renderer 读取”直接删属性。R11 |
| C03 依赖类型旧枚举名 | [AssetCommon.h:32](Engine/Inc/Assets/AssetCommon.h#L32) `kHard/kSoft/kEditorOnly` | 别名映射到现行分类；[StandardPBR.alasset:9](Engine/Res/Materials/StandardPBR.alasset#L9) 及多种 ProjTemplate 仍写 `kSoft` | **必须保留，直到资产迁移** | 先迁移内置模板/资产并确定用户项目支持期限；不是纯 C++ 别名清理 |
| C04 Scene v1/entity 层级转换 | [AssetDocument.h:1575](Engine/Inc/Assets/AssetDocument.h#L1575)、[AssetHandlers.cpp:1960](Engine/Src/Assets/AssetHandlers.cpp#L1960)、[:2325](Engine/Src/Assets/AssetHandlers.cpp#L2325) | 缺版本默认旧格式；加载时做 entity-id remap、旧 child/sibling 链恢复 | **必须保留：仍承担旧数据读取** | 停止支持旧格式前需迁移器与旧 fixture 验收；不能只检查新场景保存 |
| C05 Mesh `_legacy_slots` | [AssetDocument.h:204](Engine/Inc/Assets/AssetDocument.h#L204)、[MeshArtifact.cpp:314](Engine/Src/Assets/MeshArtifact.cpp#L314)、[EmbeddedMaterialIdentity.cpp:79](Engine/Src/Assets/EmbeddedMaterialIdentity.cpp#L79) | artifact 读写、embedded material reconcile、旧 slot 绑定及歧义校验 | **必须保留，直到 identity/artifact 迁移** | 保持材质绑定稳定；不要以字段名 Legacy 判死 |
| C06 ResourceMgr 两种注册 API | [ResourceMgr.h:281](Engine/Inc/Framework/Common/ResourceMgr.h#L281)、[ResourceMgr.cpp:2967](Engine/Src/Framework/Common/ResourceMgr.cpp#L2967)、[:3039](Engine/Src/Framework/Common/ResourceMgr.cpp#L3039) | 新 transient API 管 GUID/ID/registry 生命周期；旧 pool register 仍服务内部 load/replace/delete，独立 [SDK consumer:120](Test/NativeSdkConsumer/Main.cpp#L120) 与 [:227](Test/NativeSdkConsumer/Main.cpp#L227) 覆盖旧用法 | **当前必须保留；不是等价双路径** | 若收敛 API，先设计注册/注销所有权并迁移内部与外部调用；不能只替换名字 |
| C07 GraphicsAnalyzer 旧 Dock ID | [GraphicsAnalyzerLayoutMigration.h:10](Editor/Inc/Dock/GraphicsAnalyzerLayoutMigration.h#L10)、[DockManager.cpp:1244](Editor/Src/Dock/DockManager.cpp#L1244) | 反射恢复前迁移 `Texture3DView`，覆盖 tab/split/window placement；有 `GraphicsAnalyzerLayoutSmoke` | **必须保留：用户持久数据入口** | 确定旧布局支持期限后再移除；不删幂等迁移 |
| C08 Unity build 残留配置 | [CMakeLists.txt:45](CMakeLists.txt#L45)、`Engine/CMakeLists.txt:227`、`Editor/CMakeLists.txt:40` | option/cache 声明被注释，两个 target 仍读取变量；命令行 `-D` 仍可能提供值 | **待确认支持意图** | 正式保留则恢复可见 option/default；停止支持则移除消费端。不能因默认未定义就称分支不可达。R12 |
| C09 Shader 拼写兼容 | [Shader.h:85](Engine/Inc/Render/Shader.h#L85)、[Shader.cpp:108](Engine/Src/Render/Shader.cpp#L108)、[parser.ts:99](Tools/AiluShaderTools/src/parser.ts#L99) | runtime 使用 `Nevel` 常量；工具接受并诊断 `//info bein`；工具测试锁定规范化 | **Nevel 仍是现行语法；旧 marker 外部依赖待确认** | 引擎/工具/资产协调迁移，不能单边删 alias |
| C10 旧 benchmark analyzer/comparator | [RunBenchmark.py:346](Test/RunBenchmark.py#L346)、[SummarizeRhiPipeline.py:202](Test/SummarizeRhiPipeline.py#L202)、[BenchmarkCoreTests.py:13](Test/BenchmarkCoreTests.py#L13) | analyzer 有 runner 调用/动态导入；comparator 仓库内消费者仅冻结兼容测试，另有 CLI 入口 | **analyzer 必须保留至链路迁移；comparator 外部使用待确认** | 分开处理：analyzer 迁移数据格式/golden 后做 parity；comparator 先明确 CLI 支持及保留必要冻结对照，不以测试存在无限期保留旧实现 |
| C11 平台/能力 fallback | [IAudioBackend.h:9](Engine/Inc/Audio/Backend/IAudioBackend.h#L9)、`AudioDevice.cpp`；`Physics3DInternal.h`；[RootMotion.h:36](Engine/Inc/Animation/RootMotion.h#L36) | 无音频后端/初始化失败、Jolt scratch 不足、非法持久枚举分别有当前运行语义 | **必须保留** | 与内部重构兼容分开处理；没有证据支持删除 |

## 4. Abstraction & Encapsulation Issues

1. **公共 Utils 的依赖和归属过宽（R02）。** [Utils.h:10](Engine/Inc/Framework/Common/Utils.h#L10) 引入 `Windows.h`，头内却没有实际 Win32 API 调用；平台调用在 [Utils.cpp:14](Engine/Src/Framework/Common/Utils.cpp#L14)。编码转换、线程命名、字符串算法和 shader 排列堆在同一头，并经 `Log.h:20`、`ResourceMgr.h:13`、`Transform.h:4` 扩散。应收窄依赖与职责，而非新增更大的 Utility facade。
2. **复用前必须厘清已有函数契约（R02）。** [Utils.h:79](Engine/Inc/Framework/Common/Utils.h#L79) `Equal(case_insensitive=true)` 实际走大小写敏感比较，false 才不敏感；`Shader.cpp:108` 等大量调用显式传 false，不能直接反转实现。[:146](Engine/Inc/Framework/Common/Utils.h#L146) 两种 `Split` 都只推进 `end + 1`，不符合任意长度分隔串的声明表面含义。已有公共设施不等于可无条件推广的设施。
3. **双 descriptor 的物理字段局部重叠，旧结构同时混有 view 策略（R06）。** `GPUBuffer` 同时保存旧描述及物理描述；DX12 还消费旧 stride/target/counter/default view 信息（[D3DBuffer.cpp:306](Engine/Src/RHI/DX12/D3DBuffer.cpp#L306)），telemetry 读取 `GetLegacyDesc()`（[GpuResource.cpp:305](Engine/Src/Render/GpuResource.cpp#L305)）。真正需要收敛的是物理身份；view metadata、上传 stride 检查和 telemetry 数据源须迁至明确 owner，attachment/authoring 策略保留各自职责。
4. **无仓库内多态消费的 `ITextParser`（R10，待确认）。** [TextParser.h:12](Engine/Inc/Framework/Parser/TextParser.h#L12) 有 INI/JSON 两个实现，但源码引用未发现基类指针/引用/factory 消费。`JSONParser` 的唯一直接业务创建点为 [Font.cpp:289](Engine/Src/Render/Font.cpp#L289)；`INIParser` 无仓库内活动调用，EditorApp 中仅剩注释掉的旧保存代码。可以评估删除 INIParser 及共同虚接口、保留实际使用的 JSONParser；这些类型均导出于公共头，删除前须确认外部 SDK/插件契约。
5. **不把现有 owner 判作多余 Manager。** `ResourceMgr` 的 pool/document/orchestration 与 `AssetRegistry` 的 handle/generation/publish 不等价；`Renderer`/RenderFeature、RenderGraph/GraphicsContext 也各有资源、线程和阶段边界。本次未找到足够证据支持删除这些主体或再加一个总 Manager 统一它们。

## 5. Dead Code & Legacy

| ID | 证据、直接/间接使用核实 | 判断 |
| --- | --- | --- |
| D01 MaxZ 停用路径仍加载 | [VolumetricFog.cpp:88](Engine/Src/Render/Features/VolumetricFog.cpp#L88) 整个 pass/dispatch 已注释，`:312,330` read/binding 也注释；[volumetric_light.hlsl:104](Engine/Res/Shaders/hlsl/Compute/volumetric_light.hlsl#L104)、`:392` 声明/采样停用。但 C++ `:414,426` 仍 load/赋值；[VolumetricFog.h:142](Engine/Inc/Render/Features/VolumetricFog.h#L142)、`:172` 两个无 APROPERTY 的成员仍持有。含 generated 搜索未发现活动消费 | **建议删除无效 load/持有/注释块**。`assetdb.alasset:220` 仍登记资源，资源文件是否删另行确认，不能与 C++ 清理捆绑。R05 |
| D02 纯注释 Memory 文件 | [Memory.h:1](Engine/Inc/Framework/Common/Memory.h#L1)、[Memory.cpp:1](Engine/Src/Framework/Common/Memory.cpp#L1) 全部是注释，旧 new/delete/leak checker 没有活动声明或调用 | **建议删除两个文件**；不涉及现行 Allocator。R07 |
| D03 匿名命名空间无引用函数 | [BuildAssetGraph.cpp:72](Engine/Src/BuildPipeline/BuildAssetGraph.cpp#L72) `IsZeroGuid`；[CookPipeline.cpp:536](Engine/Src/BuildPipeline/CookPipeline.cpp#L536) `DomainName`。各自 TU 只有定义、无取址/调用；internal linkage，非反射/脚本入口 | **建议直接删除**；其它 TU 的同名 `DomainName` 不属于本项。R07 |
| D04 ThreadPool 只写状态 | [ThreadPool.h:170](Engine/Inc/Framework/Common/ThreadPool.h#L170) 私有 `s_is_inited` 仅在 `:64` 置 true；`:179` `_timers` 只在 `:118,128` clear/resize，无读取。生成代码无相关注册；TimeMgr 实例的成员构造不是 runtime 初始化入口 | **建议删除字段与无效写入**。保留有 UI 消费的 `_thread_status`、`_task_time_records`；仍需用到 TimeMgr 的任务计时不能一起删。R07 |
| D05 无仓库调用的公开 helper | [Hash.hpp:105](Engine/Inc/Framework/Common/Hash.hpp#L105) `CommonRuntimeHasher` 只在 `PipelineState.h:317` 注释中被提及；[Utils.h:63](Engine/Inc/Framework/Common/Utils.h#L63) `GetIndentation` 只有定义 | **删除候选，外部源码兼容待确认**；不删仍被资源池使用的整个 Hash.hpp/Hasher。R10 |
| D06 近似重复的 NonCopyable | [Misc.h:8](Engine/Inc/Framework/Common/Misc.h#L8) `Core::NonCopyble` 唯一活动使用为 [Buffer.h:330](Engine/Inc/Render/Buffer.h#L330) `ConstBufferPool`；与 `Ailu::NonCopyable` 析构虚性不同 | **建议统一前确认布局/ABI**；不是无风险别名替换。R10 |
| D07 旧 EditorConfig 注释块 | [EditorApp.cpp:2770](Editor/Src/EditorApp.cpp#L2770) 注释掉的 INI 保存；`:2764` 已用 JsonArchive 保存 | **可删除注释块**。不扩展到邻近未查明用途的注释/配置。R07 |

“建议直接删除”指已找到足以进入小型清理变更的静态证据，仍需检查 diff 与构建；不意味着已完成删除验证。没有把任意未命中的导出函数、反射属性、模板或 shader 资源判成死代码。

## 6. Recommended Cleanup

### P0：本轮没有证据充分的阻断级卫生问题

未发现必须先做全局架构重写的问题。JSON 输出与公共字符串契约有明确维护风险，按 P1 局部解决；未证明生产环境已出现相应故障，也未测得性能损失。

### P1：优先做有明确收益的简化

**R01 — 收敛 JSON 输出实现（H02）。** 问题是四处转义规则不一致，修改字段时容易生成无效 JSON。方案：Cook/Capture 直接采用已依赖的 JSON writer；Editor 保留 `AutomationValue`/现有 API，将 session 输出交给同一 codec，并补齐控制字符处理。影响报告、capture manifest、automation session/协议输出；风险中等，字段顺序、整数精度、字符串长度及错误语义可能漂移。验收：引号、反斜杠、全部 U+0000–U+001F、中文、u64 ID 的输出经独立 parser round-trip，原有 consumer 可读取；无需统一业务数据模型。

**R02 — 收窄 Utils 并复用确定同义的字符串操作（H01/H05、§4.1–2）。** 先把 Win32 include 留在实现文件，为真实依赖者补显式 include；将现有字符串实现移到轻量职责位置，再迁移六处小写副本；Shader 排列算法按当前两个调用收回 Shader 内部。影响公共头及 Engine/Editor 搜索、解析；风险中等，包含链、locale 和历史参数语义最易变化。验收：公共头/Native SDK consumer 编译、搜索结果与 shader keyword 顺序一致；单独验证 Equal 的 true/false 行为与所有 Shader 调用，Split 的空/单字节/多字节分隔符。**不在抽取 helper 时静默反转 Equal 语义或统一所有 Trim。**

**R03 — 合并 BuildPipeline 文件摘要循环（H03）。** 两份同格式 FNV-1a64 reader 只增加维护点，且失败时 `size` 契约分叉。先复用 `PackageManifestReader::HashFile` 现有入口、明确失败清零行为并迁移 Cook 四处调用；只有出现其它真实 owner 再考虑下移底层读取。影响 Cook cache/Package/ShaderCook；风险中等，持久化摘要变化会失效既有缓存。验收：空文件、64 KiB 边界、大文件和失败路径；成功摘要与旧 manifest/cache 完全一致，`PackageVerificationSmoke` 等既有消费验证通过。AssetArtifact 的 u64 接口暂保持独立。

**R04 — 合并两个 Mesh handler 的文档填充段（H04）。** 当前相同字段装配重复，后续新增字段易漏改其中一条。只抽内部文档填充/依赖收集，不共享整个 Save，不新增 handler 基类。影响两类 Mesh 保存；风险中等，普通 Mesh 的 material identity version/reconcile、native `.almesh` sidecar 和 SkeletonMesh 的外部源路径必须保留。验收：两类保存后重载、依赖集合一致，native sidecar、外部源及 skeleton GUID 分别 round-trip。

**R05 — 删除 VolumetricFog 无效 MaxZ 加载链（D01）。** 移除两处成员、load/赋值及已注释的 pass/read/binding，不改变当前实际执行的 fog pass。影响 feature 初始化及资源持有；风险低，不能承诺具体内存/启动收益。验收：引用检查、确认活跃 pass/shader 代码不变、Debug 构建；若实施触及活跃 pass 或出现画面变化，再按 render-frame-validation 核对 pass/resource 和图像。内置 shader/catalog 文件保留至资产依赖另行确认。

**R06 — 分阶段结束资源物理描述迁移（C01、§4.3）。** 先明确 physical desc、buffer view/counter、texture attachment/authoring 三种 owner；补齐并迁移默认 view 创建、RG transient pool/preview 和 FrameResource 消费，再移除冗余物理字段、旧 Create overload 及适配器。影响 Render/RHI/DX12/RenderGraph/telemetry，风险高，是独立多阶段任务；每阶段单独验收，不能与小型清理一次推进。验收：RHI descriptor/hash/pool、typed/raw/structured/counter view、RG 临时资源和 clear/load/store、旧资产、GPU lifetime/fence、SDK consumer；涉及画面变化须有 capture/图像证据。硬件能力不足时明确留下支持路径验证缺口。

### P2：低风险小清理及需要外部契约确认的事项

**R07 — 清理确凿的无效源码/状态（D02–D04/D07）。** 删除纯注释 Memory 文件、两个私有死函数、ThreadPool 未读字段及旧 INI 注释块。影响限定各 owner；风险低，ThreadPool 的当前计时/UI 诊断仍须保留。验收：包含生成代码的引用检查、源文件收集检查、ThreadPool 初始化/任务/退出最小 smoke，然后统一 `build-debug`；不新建同义 wrapper 留壳。

**R08 — 减少局部转发与空 umbrella（H06–H08）。** FileWatcher 直接调用同语义 PathUtils；TrimNameCopy 保持业务入口但移除内部转发；删除无用 EditorUIHelpers header/includes。影响 FileWatcher/AssetBrowser/三个 Editor TU；风险低到中，传递 include 和路径键不能变化。验收：watcher create/rename/dispatch 匹配、文件名 trim/校验一致、三个 TU 编译；不迁移布局契约不同的 UI helper。

**R09 — 删除 RHI identity Normalize 层（H09）。** 直接传递显式 physical desc；hash/equal 直接读字段，保留非法位检查及真正的 LegacyBuffer normalization。影响少量 RHI/Render 调用与现有 types smoke；风险低，但需确认公开 header 消费者。验收：`RhiBufferTypesSmoke`/`RhiTextureTypesSmoke` 保留非法参数与 hash/equality 实质断言，调整仅验证 identity wrapper 的断言；SDK 头编译及 pool key 结果不变。不宣称优化器本已消除的拷贝有实测性能收益。

**R10 — 确认公开死 helper/基类的删除边界（D05/D06、§4.4）。** 确认外部源码消费者后删除 GetIndentation/CommonRuntimeHasher；评估 NonCopyble 迁移、无内部消费者的 INIParser 及 ITextParser 虚接口去除，保留 Font 使用的 JSONParser。影响公开头和可能的类型布局；风险中等，仓库内零调用不足以排除外部插件。验收：明确源码/ABI 支持范围，完整重建 Engine/consumer，验证 Font atlas 并核对外部 SDK 声明；不为无人承诺支持的旧内部 API 再添加长期兼容包装。

**R11 — 退役无算法消费的持久属性（C02）。** `_lighting_hysteresis` 当前只在反射、文档及运行态间搬运。先确认外部反射/脚本依赖、验证旧数据未知字段策略；再删运行成员、文档字段及四处复制，并经正常 codegen 更新生成结果。影响 Scene/Prefab/SurfelGI 属性面板；风险中等，不能手改生成代码。验收：含旧字段的 scene/prefab 可加载、新保存不再写、反射布局正常、GI 结果不变。外部依赖无法确认时保持“待确认”。

**R12 — 简化 CMake 收集器并明确 Unity 开关（H10/C08）。** 用每个 target 的直接 GLOB_RECURSE 替换无意义递归包装：Src/Inc 各输出到不同临时变量，再 APPEND，不能连续写同一 PROJECT_SOURCES 导致覆盖；保留当前文件类型及 reconfigure 行为。另作明确决定恢复 Unity option 或删除旧属性消费。影响四组 CMake 配置；风险中等，漏源文件、父作用域和 Unity ODR 差异必须可检查。验收：配置后 Src+Inc 最终源清单与原 target 等价、增量收集行为明确、所选 Unity 模式符合配置；修改完成后统一 `cmake --build --preset build-debug`，不使用 build-develop。

各清理项应保持可独立回滚和验收。小项可在完成相关静态检查后集中一次 Debug 构建；R06 这类长迁移另建拆分式 ExecPlan。测试日志、capture 和临时产物按仓库要求放到 `F:\AiluEngine\TestArtifacts\<任务目录>`。

## 7. Keep As Is

| 看似可合并的部分 | 不合并/不删除的理由与证据 |
| --- | --- |
| JobSystem / Core::ThreadPool | job 依赖/等待与后台任务的 owner、调度及退出契约不同；[threading.md](Doc/architecture/threading.md)、`EngineRuntime` 初始化与渲染/后台编码调用均有对应用途。不是重复线程池就应统一 |
| LinearMemoryResource / FrameMemoryResource | [LinearMemoryResource.h:11](Engine/Inc/Framework/Common/LinearMemoryResource.h#L11) 借 Framework allocator；[FrameMemoryResource.h:11](Engine/Inc/Render/FrameMemoryResource.h#L11) 借 Render 帧槽。回收生命周期不同，不能把 Render 依赖引回 Framework |
| FrameHelper 单行转发 | [ResourcePool.h:72](Engine/Inc/Render/ResourcePool.h#L72) 只暴露帧查询；[ResourcePool.cpp:1](Engine/Src/Render/ResourcePool.cpp#L1) 才 include GraphicsContext。模板内直接调用会扩大公共头依赖；本次保留，无需为拼写问题单独重构 |
| Native UI 与 ImGui 反射编辑 | [EditorLayer.cpp:380](Editor/Src/Widgets/EditorLayer.cpp#L380) `DrawMemberProperty` 服务 UI Reflector/feature debug；Native Inspector 负责原生控件主题、裁切与输入。共用反射数据不意味着共用具体 widget |
| 两类属性行 helper | [AssetEditorLayout.h:24](Editor/Inc/Common/AssetEditorLayout.h#L24) 默认 78 列宽；[ComponentEditorHelpers.h:176](Editor/Inc/Inspector/ComponentEditorHelpers.h#L176) 默认 120 并有裁切/对齐契约。合并会把业务布局差异变成更复杂配置 |
| FrameDebuggerWindow / Panel / GraphicsAnalyzer | [FrameDebuggerWindow.cpp:8](Editor/Src/Widgets/FrameDebuggerWindow.cpp#L8) 是 Dock host；[GraphicsAnalyzerWindow.cpp:83](Editor/Src/Widgets/GraphicsAnalyzerWindow.cpp#L83) 复用 panel。standalone 仍有独立 capture/菜单与持久 ID；面板复用已成立，不能只因两处承载就删 host |
| JSONParser / JsonArchive / AutomationValue | Font 路径查询、反射 Archive 与自动化协议不是同一模型。`JsonArchive.cpp:153,217,282` 的可写 variant 树与 RapidJSON 读取树有构建/读取职责差异；可测量后评估内部表示，不把整套 Archive 判成无用 JSON 包装。H02 只收敛编码实现 |
| 路径与 trim 差异 | `Utils.h:114` Trim 仅四类空白；`ScriptDeclarations.cpp:34`/`AutomationTypes.cpp:12` 使用 isspace。FileWatcher 分隔符格式化、`ProjectBrowser.cpp:26` absolute+lexical、`EditorTheme.cpp:24` weakly_canonical+大小写，以及 ResourceMgr 逻辑 URI 不是同一规范化操作 |
| 项目 traversal 校验 | [ProjectManager.cpp:16](Engine/Src/Project/ProjectManager.cpp#L16) 与 [ProjectBrowser.cpp:45](Editor/Src/Launcher/ProjectBrowser.cpp#L45) 的短 `..` 检查位于不同输入边界。直接下沉 Project policy 到通用 PathUtils 收益太小；保留局部实现 |
| CPU/HLSL 共享 transport 与后端适配 | [TransportMath.h:3](Engine/Inc/Render/LightTransport/TransportMath.h#L3) 已复用共享 HLSL；[shared_math.hlsli:4](Engine/Res/Shaders/hlsl/light_transport/shared_math.hlsli#L4) 明确 C++ 分支。保留布局/精度/编译语言边界，不把 DX12 state/barrier/default-view adapter 当纯转发删除 |
| Input/Audio/Graph 接口 | `InputBinding.cpp:19` 克隆带状态 processor/interaction；Audio 有实际 backend/fallback；Graph schema 有 Flow/AnimationController 不同规则及序列化恢复。均有当前多态或状态隔离需求 |
| 独立 AiluHeadTool / 工具脚本基础操作 | 生成器必须先于 Engine/codegen 构建，不能为复用几个 Trim/Split 反向链接 Engine；benchmark 各入口的格式与运行契约也须先核对。测试 fixture 的局部重复不自动提升为引擎 Utility |

## 8. Overall Assessment

1. **主要复杂度来自迁移尾部和职责堆积。** Renderer/ResourceMgr 的大体量是背景，不是直接拆 Manager 的证据；本轮可执行落点是具体重复、未读状态、无效资源加载及 descriptor 过渡。
2. **最值得先清理：** Framework/Common 的 Utils、BuildPipeline 的摘要/JSON、AssetHandlers 的 Mesh 保存段、VolumetricFog 的停用加载。收益主要是减少维护面，不是已测得的帧率或编译速度提升。
3. **可直接进入删除变更：** D02/D03/D04/D07，以及 D01 的 C++ 无效持有链；公开 helper、反射字段、资产文件的删除均需要各自边界确认。
4. **值得统一：** 同契约字节字符串操作、BuildPipeline 文件摘要、模块内部 JSON 输出、Mesh 文档填充；尽量复用现有设施，不新建总 Utility/Manager。
5. **不建议进一步抽象：** 不同生命周期的 allocator/任务池、原生 UI/ImGui、RenderGraph/RHI、authoring/physical/view 数据、不同语义的路径操作和独立工具。
6. **实施顺序：** 先低风险死代码/停用加载 → JSON 与 Utils 契约及重复 → 摘要/Mesh 文档局部复用 → CMake/转发小清理 → 明确外部资产/API 支持范围 → 最后逐阶段结束 descriptor 迁移。旧资产和布局兼容先有迁移证据再退役。

复查时从本报告候选 ID、对应源码与当前 `git diff` 恢复；行号以本次工作树为准，执行前重新核实。未确认项不得自动升级成删除许可，报告也不替代后续 Debug、运行、GPU 或视觉验收。
