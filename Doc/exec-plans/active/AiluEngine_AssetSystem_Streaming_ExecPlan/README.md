# AiluEngine — Asset System Convergence & Entity Streaming ExecPlan

> Status: ACTIVE; milestone state is maintained in progress.md
> Scope: 大型基础设施重构，顺序执行，不进行多工作树并行合并。
> Baseline: GitHub `BoomBac/AiluEngine`，2026-12-04 审阅；可定位的代码搜索索引提交 `34fc58931e60c8319943f78ff38a4d0e016ff35b`。核心文件另经 master 读取；执行者必须记录实际 checkout SHA。
> Delivery: Windows x64 / 现有 RHI；Editor、Player、CPU-only Build Tool。
> 本文是设计契约。示例 API 与结构是目标，不代表仓库已实现。

当前状态：**M8 IN PROGRESS（2026-12-09）**。用户明确授权在当前 master 放行 M7 并实现 M8；集中编译，仅执行必要后台测试，禁止前台测试。
M6/M7 为 **USER RELEASED WITH GAPS**，不等同全部 PASS。M6 原 GBV device hung、B1 Light/Dark 交互及完整交付缺口，M7 渲染/capture/GPU/固定距离路径性能缺口均保留。
本轮 M8 authoring 调整：场景默认策略、实体继承、集中命名配置组、批量编辑与 Scene Settings 窗口；用户明确授权，仍不做自动空间分区。
当前恢复入口为 progress.md 和 [M8](m8-streaming-delivery.md)。历史 STOP AT M5/M6/M7 已由本次用户指令解除；不擅自提交、推送或将未测项记为 PASS。
本轮实现与必要后台验证已完成：Debug产品/测试构建、核心352 checks、Automation74 checks、BuildGraph PASS。源/binary drift为0，四处Engine DLL一致；完整M8验收仍开放，详见 [authoring refinement](m8-authoring-refinement.md)。
后续Editor流送与通用进度接入也已实现并通过必要后台验证（编辑态36 checks、共五项CPU smoke PASS）；LongRun测试场景已保留原距离并注册。当前身份与限制见 [Editor streaming](m8-editor-streaming.md) 和progress末节。
M5 本地代码 checkpoint：`1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8`；合入主干的身份与限制见 main-merge-20261206.md。

## Purpose

借实体流式加载之机收敛长期迭代形成的资产/资源双重生命周期系统，建立唯一资产身份、唯一当前版本缓存、统一加载发布、明确驻留需求及版本级安全退休。在此基础上将 Scene Asset 描述与 ECS 实例分离，实现以实体（及不可拆分层级组）和依赖资源为最小单位的流式加载。避免以新的 Streaming Resource Manager 叠加第三套缓存。

## Scope

- A 阶段 M0–M6：审计、元数据/路径/子资产、单一 Registry、统一加载管线、RAII 驻留与驱逐、Scene Asset 分离、资产诊断及交付。
- B 阶段 M7–M8：实体级手动/距离流式加载、预算与取消、Editor/Agent 可配置可观测、自动化回归。
- 现有 GUID/URI、AssetDocument、Importer、Artifact/DDC、Cooked Manifest、稳定子资产 ID、热重载语义、ECS、RHI retirement 保持有效；仅迁移与目标直接相关的消费者。
- 明确允许破坏并全面迁移内部旧 C++ API；不允许破坏现有持久资产、工程、Prefab、场景的身份和可读性。

## Non-goals

不做 World Partition、Cell/Chunk 磁盘分片、HLOD、Texture Mip/Mesh LOD Streaming、跨平台 RHI 重构、通用 IO/VFS、远程 DDC、资源压缩新格式、全局事件总线、通用任务 DAG、插件化 AssetSystem、运行时存档/动态状态恢复、GPU residency API（D3D12 MakeResident 等）、新线程池、跨帧渲染协议重构。首版保持完整 SceneAssetDocument 在内存中，只自动流式化明确标记的安全静态实体/组；编辑模式保持全量实例。不得为完成任务而关闭正常热重载、物理、Prefab、Build 或 Player 路径。

## Architecture Constraints — 不得自行改变的设计决策

### 1. Ownership 与术语

```
EngineRuntime owns AssetSystem (原 ResourceMgr 的迁移结果)
  ├─ AssetDatabase   : GUID / URI / type / dependency / subasset owner locator
  ├─ AssetRegistry   : stable slot / current published version / runtime state
  ├─ AssetLoader     : in-flight requests / prepare / integrate / commit
  └─ AssetStorage    : mount / URI resolver / manifest / artifact location
Editor & build tools -> AssetSystem; editor workflows -> AssetEditor (非新单例)
SceneMgr -> SceneAssetDocument -> Runtime Scene -> ECS
Runtime systems -> AssetRef (pin) / Ref (exact object snapshot)
```

上述四个内部模块是职责划分，不是必须创建四个多态 Service。`AssetDatabase` 和现有 `AssetRegistry` 必须有独立明确的数据所有权；Loader/Storage 可作为非公开具体类或实现文件。`AssetEditor` 是资产写入/导入/保存的明确入口，放在不依赖 Editor UI 的 Engine authoring 层，以便现有 CLI/automation 使用；Editor UI 只调用它。由 EngineRuntime 继续拥有唯一资产系统实例；不得增加独立全局 singleton、locator、第二个 Registry。最终 `ResourceMgr` / `ResourceSystem` 历史接口与别名退出，统一 `AssetSystem`。不要求批量重命名所有领域无关的 Resource 类型。

- AssetRecord 是轻量元数据，不继承 Object，不持有 Runtime Object。GUID 是唯一持久身份，URI 为二级索引。AssetDatabase 为元数据和依赖边的权威源；Registry 只保存运行时状态/版本，反向依赖索引由同一元数据变更维护，不能形成第二套权威数据。
- AssetRegistry 的 `_current` 是已注册资产唯一的系统级当前版本强缓存。具体消费者和已发布旧版本可以持有 `Ref`；这不是重复缓存。禁止 `Asset::_p_obj`、`_global_resources`、`_sub_assets` 平行强缓存长期存在。
- AssetRef 为注册资产的 RAII 驻留引用（pin）；Handle 为非 owning 稳定索引；SoftAssetRef 为纯 GUID；Ref 为具体版本强引用。非资产资源归创建者（RenderGraph/feature/Editor defaults/组件等），不注册假资产、不建替代 GlobalResources。Debug 索引非 owning。
- `Evict` 释放驻留缓存但保留身份；`Unregister` 注销身份；`Delete` 是 authoring 的磁盘删除，三者严格分开。Evict 保留 slot generation，失效当前 snapshot 的版本标记；旧 `Ref` 自然退出；原生 GPU 资源只由既有 RHI fence retirement 回收。
- Asset state `Unloaded/Queued/Loading/Ready/Reloading/Failed`；Reloading 保留 last-known-good。`Evictable` 是 Ready 且无驻留需求的诊断属性，不再添加状态。`slot_generation`、请求代数、发布 revision、编辑 revision 分离。失败的 reload 不推进 published revision。成功 publish 或 evict 推进 revision，以便派生缓存识别失效；禁止用 revision 作为持久 GUID。

### 2. Thread & commit protocol

- AssetSystem owner thread = 当前 Application resource tick 的主/逻辑线程；Catalog mutation、Registry commit、事件、Editor 操作、ECS mutation 仅由 owner 执行。CPU worker 仅接收不可变任务数据、读/解码/生成候选；通过完成队列返回，不直接写 Registry、Scene、Editor。图形创建/上传按仓库实际 RHI owner 规则执行，首次实现只使用已验证的路径。
- Registry 的非 owning Handle 查询/Resolve 允许现有线程安全读；一个 resolve 返回具体版本强引用。不得返回临时 shared_ptr 的裸指针；不得在每 draw/每对象热路径新增锁、pin/解 pin；渲染快照按帧/现有提取阶段保留强引用或既有等价命令 ownership。
- 所有首次加载/同步/异步/reload/reimport 走同一 candidate → validate → commit。以 canonical GUID（subasset 映射 owner）合并请求；不持锁做 IO、等待、回调或销毁对象。提交前校验 request generation / mount epoch / slot generation。所有依赖/子资产/索引提交完成之后再通知。通知不在锁内，不得重入 commit。
- 不能把 CPU 解码结束、资源创建结束、GPU 提交完成混为同一事件；Ready 表示资源已可按现有 GPU 提交/依赖协议正确消费，不要求全设备 idle。不得用每次加载 `WaitForGPU` 掩盖缺陷。
- 场景 mutation 只在 ECS jobs 不在运行、旧 render reader 已退出或具有明确独立快照的稳定点进行。CPU join 不是 GPU fence。复用现有 FrameSlot、GraphicsContext retirement、SceneLifetimeReference，不改全局 frame protocol。

### 3. Compatibility & simplicity

- 无新外部依赖；优先函数/具体类，复用现有容器、反射生成、TaskGroup、队列。严禁为此造通用 Future、通用资源图、复杂策略插件、service locator、独立 GPU upload 调度器。
- M1/M2 允许**仅在指定阶段**存在旧接口迁移壳，不得成为永久双轨；M6 必须清理所有旧资产入口及新增临时桥接。旧资产文件格式、GUID、嵌入材质 local ID/alias、路径语义、导入设置和 Cooked manifest 兼容性必须保持。新增 Streaming 字段默认不改变旧场景行为；必要时按现有 schema version 机制迁移。
- 不改通用 Object ID 语义、不改 allocator/RHI/RenderGraph 的结构；若需小型安全退休修复仅在原 ownership 边界修复，记录理由。GPU Memory Debug 复用现有 payload/allocator 统计，不造第二套计费。
- 所有权判断基于明确 pin 与实际强引用，不用 `use_count()` 推断业务使用者；不得以弱引用替代需要保持存活的消费者；不得让 Debug UI 持有永久强快照。
- 普通变量 lower_snake_case，成员 `_lower_snake_case`，静态 s 前缀，常量 kCamelCase，类型/函数 CamelCase，160 列；遵循 AGENTS.md，不做无关格式化。反射源头修改走正常生成链，不手改 generated。

## Baseline — 已验证的源码观察（静态，未运行）

| 位置 | 当前观察 | 本计划处理 |
|---|---|---|
| Asset.h | Asset : Object；`_p_obj`、dirty revision、依赖 raw Asset* | M1–M2 拆元数据/编辑与候选 |
| ResourceMgr.h/.cpp | `_asset_db`、URI map、`_global_resources`、object/type LUT | M1–M2 唯一 Catalog 与 Registry |
| RegisterResource / RebuildResourceLookups | 每次注册重建所有 LUT，累计遍历 O(N²) | M2 增量索引、区分已注册和驻留查询 |
| Load / LoadAsync | 查询旧池；worker 执行 Load 并直接 callback；无明确 single-flight | M3 统一 owner commit |
| ReloadAsset / RegisterAsset | 初次与 reload 发布顺序不同；reload 通知先于旧缓存/子资产更新；RegisterAsset 下调用 Publish | M2–M3 统一事务，锁外通知 |
| AssetRegistry | `_current`、slot generation、revision、state、deps/dependents；Unregister 后至重用前 generation 检查需核对 | M2/M4 保证 stale handle 不可用、Evict 保留身份 |
| AssetRef.h | 通过 Handle resolve；未注册对象 Weak；`get()` 从临时 Ref 取指针 | M4 约束拥有权、删除不安全裸指针 API |
| SubAsset | `_sub_asset_locations` + `_sub_assets` + `_sub_asset_guids`；UnregisterSubAssets 同时删除 locator | M1/M2/M4 子资产统一 catalog/slot，owner group |
| BuildAssetGraph | `CollectSceneEntityReferences` 等 CPU-only 字段扫描，header deps 不能假定完整 | M1/M3 共享 typed reference extraction |
| SceneAssetHandler / EntitySerializer | Scene load 整体创建实体→添加组件同步 Load→恢复层级；已有 BuildEntityDocument | M5 分离 document、统一实例化 |
| Scene::RemoveObject | pending delete，递归子树，script teardown、GUID 注销 | M7 group 原子、实际删除完成才释放 pin |
| SceneMgr / RenderPipeline | 已有 retired runtime scenes 与 render recording join；Scene GPU/TLAS 更新 | M5/M7 复用同步；合并结构更新 |

## Target Outcome

1. 原有工程/场景/资源加载及 Editor/Player/Build 流程可用；资产浏览/依赖查询不必加载 GPU 对象。
2. 每个注册资产只有一个系统级当前版本；1000 个相同加载请求只产生一次有效构建；并发取消/热重载/失败/卸载不会产生陈旧发布。
3. 最后驻留需求解除后可驱逐，原 Handle/子资产 GUID/文件仍可用；实际 CPU/GPU payload 在使用者释放与 fence 后收敛。
4. SceneAssetDocument 无 ECS、无 GPU side effect；从同一描述可创建多个独立实例；普通加载和流式加载共享实体恢复路径。
5. 旧场景仍全量加载；启用 streaming 后只实例化目标组，依赖共享，手动/距离调度、预算和统计可自动化验证；没有脚本/物理状态丢失的隐式自动卸载。

## Relevant Files

执行前按当前 checkout 定位实际路径，不凭聊天猜测创建同名文件。
- `AGENTS.md`, `Doc/architecture/{index,asset-system,runtime-lifecycle,threading,scene-ecs,rendering,rhi-dx12,reflection-codegen}.md`
- `Engine/Inc/Framework/Common/{ResourceMgr,EngineRuntime,Application,TaskGroup}.h`, `Engine/Src/Framework/Common/{ResourceMgr,Application,FileWatcher}.cpp`；EngineRuntime 实现位置以搜索为准。
- `Engine/{Inc,Src}/Assets/`：Asset、AssetCommon、AssetRegistry、AssetRef、AssetHandlers、AssetDocument、AssetArtifact、DerivedDataCache、PrefabAsset、子资产/embedded manifest。
- `Engine/Src/BuildPipeline/BuildAssetGraph.cpp`、PackageManifest、Cook/Player startup；`Engine/Inc/Render/{Mesh,Material,Shader,Texture}.h` 和对应实现。
- `Engine/{Inc,Src}/Scene/`：Scene、EntitySerializer、EntityReference、SceneLifetimeReference、PrefabSystem、Component、RenderSystem；脚本、物理、动画、音频、UI 的 asset refs。
- `Editor/Src/Widgets/AssetBrowserOperations.cpp`, `Editor/Src/Inspector/ComponentEditors/ScriptComponentEditor.cpp`, Asset 编辑器、FileWatcher、AutomationContentService/AutomationSceneService、Memory Debug 与纹理查看器。
- `Engine/Src/Render/RenderPipeline.cpp`、GraphicsContext/FrameSlot/RHI retirement，`Test/`、CMake presets，`.agents/skills/ailu-render-frame-validation/SKILL.md`。

## Milestones — 顺序与硬门槛

| ID | File | 阶段结果与独立验收 |
|---|---|---|
| M0 | `m0-baseline-audit.md` | 调用点、持有权、线程、基准、测试路径审计；没有功能改动 |
| M1 | `m1-asset-database.md` | 纯元数据 catalog、路径/依赖/子资产身份，不加载 GPU 即可查询 |
| M2 | `m2-single-registry.md` | 唯一 current cache、增量索引、统一提交事务、移除旧池 |
| M3 | `m3-load-pipeline.md` | 首次/同步/异步/reload 共用 single-flight、CPU prepare 和 owner commit |
| M4 | `m4-residency-eviction.md` | RAII pin、依赖驻留、owner group 驱逐、旧版本安全退休 |
| M5 | `m5-scene-asset.md` | Scene 文档与实例解耦，原功能回归，独立实体/组实例化 |
| M6 | `m6-asset-delivery.md` | A 阶段交付：Asset Debugger/Agent API/构建回归/遗留清理 |
| M7 | `m7-entity-streaming.md` | B 阶段核心：确定性手动/距离/取消/预算/层级加载与卸载 |
| M8 | `m8-streaming-delivery.md` | 场景流式配置、Editor/Agent/Player/自动化性能与生命周期交付 |

M6 是独立的 asset system 交付点；若产品决定暂缓 streaming，可在 M6 停止，不把临时代码带入长期架构。M7 未通过且未经用户明确放行时禁止提前做 M8 UI。禁止并行执行相互依赖的里程碑。

## 全局实施与 Validation 规则

- 按 `AGENTS.md`：阶段先运行最小相关测试，再 `cmake --build --preset build-debug`。不用 build-develop，不为每个小改动重复全量编译；M0 基准若不可运行如实标记，不能假称通过。每个里程碑的验收命令与可重复 fixture 由 M0 在本地确认记录；缺少测试时新建最小测试并接入现有 Test/CMake 流程，而非建立新框架。涉及渲染结果按仓库 render-frame-validation skill。
- 所有测试产物 `F:\AiluEngine\TestArtifacts\AssetSystemStreaming_<run_id>\M#\`；若本地路径不可用，报告阻碍并使用用户确认的非 checkout 目录，不静默改写。测试资产放隔离 fixture；绝不删除用户工程、重建全部 GUID 或污染正式 DDC。
- 每阶段提交前审查 diff，记录实际改动文件/测试命令、运行结果、关键计数、已知问题、决策、失败原因。`PASS` 必须有对应验证证据。任何验收项失败保持该里程碑 BLOCKED/IN PROGRESS；不得修改测试降低要求、跳过、用模拟代替真实 GPU 验证。性能指标先以固定环境同场景对照，硬结构指标不受机器影响；绝不虚构性能数据。
- M0 仅调整文件定位、局部命名和测试命令等适配。影响 ownership、线程、序列化、请求/驱逐规则或本计划范围的变更必须记录具体冲突、最小修正候选和理由；未经用户明确批准不得实施相反方案。可以继续当前阶段其他独立工作，不得进入下一阶段。不要为"顺手改进"添加新 abstraction、功能或兼容层。
- M6/M8 更新相关 `Doc/architecture/`，仅记录真实已落地架构；无关历史方案不要搬运。最终归档到 completed。任何其他在途任务与本计划冲突，先登记，不覆盖其工作树或用户修改。

## Known Follow-ups

磁盘场景描述分块、空间网格、动态状态存档、预测加载、软依赖自动质量降级、mip/LOD、GPU 物理 residency、跨平台多 queue 上传、精细 consumer owner tracing、资产变体 key、动态 prefab/gameplay streaming。它们不是本轮的隐含验收要求。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

唯一可变状态源为 `progress.md`。本 README 仅维护全局目标及约束，不重复抄写阶段日志。

## Resume Protocol

每次启动/compaction/更换 Agent：读本 README、progress.md、唯一当前 `mX-*.md`、对应源码及相关 architecture 文档；检查 git status/HEAD/上次证据。仅在显式依赖时查上一个里程碑文件。不读取全目录其他阶段细节；不得根据聊天记忆猜测已实现内容。若上阶段未 PASS，返回上阶段。当前阶段完成→验证→写 progress→git diff review→标 PASS→更新 Current Milestone/Next Step。最终用户验收前保持可回溯提交与证据。

当前恢复到用户已授权的 M8 current-master 实现；以 progress.md 和 m8-streaming-delivery.md 核对实现、构建与后台验收身份。
本轮禁止前台测试；未运行的 UI 视觉/输入、完整交付及其他独立门槛不能由后台子集代替。M6/M7 缺口由用户放行，不写作 PASS；不擅自提交或推送。
