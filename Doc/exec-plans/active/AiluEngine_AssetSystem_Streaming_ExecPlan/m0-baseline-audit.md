# M0 — Baseline & Ownership Audit

> 前置：README。审计、基准、最小测试 fixture；用户于 2026-12-04 明确批准 B01/B02 两项基线前置修复，除此之外不改变生产行为。独立验收后才进入 M1。

## Purpose / Scope / Non-goals

固定实际 checkout 的资产持有、加载、线程及数据路径，建立后续重构可重复的回归对照。不是无边界的代码审查；不提前修复旧 ResourceMgr，不以推测作为验收证据。

## Baseline / Relevant Files

README Baseline 表；`AGENTS.md`、`Doc/architecture/asset-system.md`、`runtime-lifecycle.md`、`threading.md`、`scene-ecs.md`；ResourceMgr、AssetRegistry、AssetRef、AssetHandlers、BuildAssetGraph、Application、SceneMgr、GraphicsContext/RHI retirement、Editor/Player/Test。

## Design / Implementation

### 1. 建立审计表（记录到 progress 或单个 `m0-audit.md` 附件）

使用 ripgrep 或 IDE symbol refs，覆盖源码、测试、反射入口、脚本/automation。至少搜索：

```text
ResourceMgr / ResourceSystem / Asset::_p_obj / AsRef / As<
RegisterAsset / RegisterResource / UnRegisterResource / GetLinkedAsset
_global_resources / _sub_assets / _sub_asset_locations / RebuildResourceLookups
Load / LoadAsync / LoadAssetRef / Get / GetRef / ResourceBegin / IterToRefPtr
AssetRef / SoftAssetRef / AssetHandle / Resolve / SetGuid / Publish / MarkUpdating / Unregister
LoadSubAsset / RegisterSubAsset / IndexSubAssets / GetEmbeddedMaterial
SceneAssetHandler / Load<Scene> / SceneMgr::OpenScene / EnterPlayMode
```

每一类调用者记录：真实文件/函数、使用目的（identity/query/load/snapshot/pin/owner）、线程、是否可见旧版本、强/弱引用、预期迁移方式与阶段。不要只统计 grep 数量。特别标出：默认纹理、内置 Mesh/Shader/Material、字体、云噪声、Editor preview、材质 PSO/descriptor 缓存、静态 probe payload、Lua/动画/UI/音频、BuildTool。判断 `Runtime/...` 注册项到底是持久资产、明确 owner 的程序化对象、还是仅为了 Debug 查询。

### 2. Handler 矩阵

逐类型列出已有 Handler（以本地注册表为准）：输入 document/cooked/source/DDC；是否递归 `Load`；是否有 GPU 创建/Upload/Apply；是否写文件、注册子资产、修改缓存、回调；CPU prepare 与 owner integrate 可分割边界。标记何时算 Ready（native resource created / upload ordered / copy completed）。对至少 Mesh、Texture、Material、Shader、SpriteAtlas、Scene、Prefab 明确具体函数和安全执行线程。其他类型同样列出但不需改动。GPU 线程安全不得由函数名推断；追到 GraphicsContext/command submission/fence 的实际路径。

### 3. 线程与生命周期图

记录 owner thread、worker pool、渲染录制 join、GPU submission fence、runtime Scene 的退出/退役、ResourceMgr tick/start/drain/unmount/shutdown 的现有顺序。确认哪些对象/指针在旧渲染线程中使用，现有 frame snapshot/packet 是否强持有。定位 Scene `BeginUpdate`、`EndUpdate`、`DeletePendingEntities`、`ReleaseRetiredRuntimeScene` 的调用点和实际 ECS jobs join。定位 EngineRuntime 无工程、CPU-only、project mount/unmount、Player strict package 初始化。任何不清楚的 GPU 上传/退休协议必须登记为 M3/M4 阻碍，不凭空补新机制。

### 4. 测试基准 fixture

复用现有 Test/CMake、Automation 和小型工程。准备固定 GUID/路径、内容可复用的独立资产：Texture T + Shader S → Material M → Mesh A/B；两个实体共享 A/M，第三个独享 B；SpriteAtlas 两个 sprite、含两个嵌入材质且可验证 slot reordering 的 mesh；源场景含父子层级、Prefab、HUD/环境、脚本/物理/动画代表组件；简单静态场景用于后续 streaming（至少 2000 实体，可程序生成，使用重复及独享资源）。若已有 fixture 满足直接复用。

记录：
- Metadata-only startup / Editor startup / scene open / Play enter/exit / runtime package boot（CPU-only 单独）。
- 冷/热 DDC 分开；计 handler 调用、缓存命中、发布次数、pool/LUT rebuild、资产数、实体数，加载 CPU 时间及峰值/稳定 CPU/GPU payload。若现有无计数器，M0 允许测试侧轻量观测，不添加新生产架构。
- 同机同 build、相同场景/帧数、固定相机路径、同冷/热状态；至少 3 次记录中位数与最大值。统计 logical payload 与 allocator reserved/committed 区别；不能用进程 RSS 代替真实释放证据。
- 建立最小 smoke：GUID lookup、文件路径 Unicode/rename、首次 load/reload、失效旧 handle、subasset、build closure、scene/prefab round trip、headless/no-project、packaged strict。记录当前通过/已有失败的真实结果。若基线失败定位是否与本任务相关，相关阻塞先修订计划经用户确认；无关失败不能掩盖。

### 5. 交付审计结论

把每个已核实的事实和目标方案冲突写入 progress；确认实际生成/构建命令、现有 smoke executable/启动参数、TestArtifacts 路径、每个阶段所需证据。未发现的类型/调用点不能写作已覆盖。记录旧池资源 owner 的完整迁移清单供 M2/M4 使用。

## Validation / Acceptance Criteria

- [x] 当前 HEAD、dirty status、相关 in-progress plans 与冲突已记录。
- [x] 所有资产持有/加载 API 分类及非资产 owner 映射已记录；Handler 矩阵含线程和副作用。
- [x] 明确 GPU 上传 ready、CPU render join、GPU retirement 的证据位置及未确认点；任何未确认项有明确阻塞归属。
- [x] fixture 与真实基准/测试命令可复现，记录原有失败；最小必要 build-debug 通过，若不可用保持 BLOCKED。
- [x] 仅实施用户明确批准的 B01/B02 基线前置修复；其余无生产行为变化；git diff review 完成。

## Outcomes / Next

M0 PASS 后才开始 M1。后续不得将 baseline 中的既有缺陷当作新架构的合法行为。

## M0 execution conflict — baseline repairs awaiting user confirmation (2026-12-04)

Current production source is still baseline HEAD. M0 cannot PASS and M1 must not start.

### B01 — AnimationClip static owner outlives allocator (confirmed runtime failure)

- Real fixture: `M0/fixture-runtime-corrected`; stable runner exercised Main(180), Play/Stop, Streaming(2008), reopen and FinalBlit capture.
- First cold/hot completed normally. Second cold process completed all RPC/capture steps but exited `0xC0000005` after normal Finalize logging.
- Debugger repeat confirmed both first/second chance AV during DLL static teardown:
  `dynamic atexit destructor AnimationClipLibrary::s_clips → map/shared_ptr → AnimationClip::~AnimationClip → HeapVector<AnimationEvent>::~vector → _Orphan_all`.
  Evidence: `M0/editor-debugger-baselines/run-1-cold/debugger/debug_events.jsonl` and debugger-stdout.log.
- Source: `Clip.h:125` strong static map; `AssetHandlers.cpp:2572/2595/2688` AddClip; `FbxParser.cpp:1821` raw imported clip AddClip;
  `ResourceMgr.cpp:1166–1185` release omits library; `Application.cpp:493` shuts allocator before CRT static destruction.
- Conflict: M0 forbids production behavior changes; a known asset-lifetime baseline failure blocks acceptance. This does not justify changing allocator/RHI contracts.
- Minimum proposed prerequisite repair (NOT IMPLEMENTED): add a concrete `AnimationClipLibrary::Clear()` and invoke it at existing drained ResourceMgr resource-release
  boundary while Allocator/Object registry still live. No new cache/service/compatibility layer; M2 still removes/migrates the legacy strong cache completely.
- Required validation after approval: narrow lifecycle regression with loaded clip, rebuild-debug, three cold/hot full-process runs including normal exit, capture and payload.

### B02 — ShaderCook misinterprets supported URI source input (confirmed strict-build failure)

- Fixture S uses `_file = engine://Shaders/hlsl/defered_standard_lit.hlsl`; Editor loads it successfully using existing runtime URI resolver.
- `ShaderCook.cpp:166–176` treats each input as a native relative filename under the node's domain. It constructs `project://engine:/Shaders/...` and unreadable
  `Assets/engine://Shaders/...`. Strict build exits3 SHADER_COOK_FAILED after reaching input81/82; no valid strict package is delivered and Player boot is NOT RUN.
- Runtime source contract evidence: `AssetHandlers.cpp:301–311` ResolveExternalAssetPath recognizes directory/URI form; Shader Load814–817 resolves via ResourceMgr.
- Evidence: `M0/logs/strict-build-project-output.log`, `M0/strict-build-report-project-output.json`.
- Minimum proposed prerequisite repair (NOT IMPLEMENTED): resolve engine:// and project:// source inputs against the existing explicit cook roots, preserving native
  relative filename behavior and traversal checks, and key the cooked source with the resolved domain. Reuse current path validation; no new storage abstraction.
- Required validation after approval: focused cook URI regression + existing CookPipelineSmoke; build-debug; strict package and three actual packaged Player probes.

Approval requested only for these scoped M0 prerequisite repairs. Do not relax acceptance, replace the failing URI with a copied source, remove the animation fixture,
or enter M1 to bypass either failure. Core AssetSystem/Database/Registry/loader/pin/scene decisions remain unchanged.

## M0 outcome — PASS (2026-12-04)

B01/B02 were explicitly approved and implemented; no core AssetSystem decision changed. Targeted regressions, full Debug build, actual Editor cold/hot three-pair lifecycle runs and actual strict packaged Player three-run probes passed. See progress.md for exact evidence, counters and limitations. B02 covers cook, recipe source identity and strict manifest source-link verification; no missing-key or hash check was disabled. M0 permits transition to M1 only after the associated diff/commit review.
