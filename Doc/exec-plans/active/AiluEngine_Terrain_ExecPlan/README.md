# AiluEngine Terrain — ExecPlan

> 状态：M1/M2/M3/M4/M5 PASS · STOP M5 · M6 NOT_STARTED · 工作分支：`codex/terrain-m1`（检查点见HANDOFF） · 设计日期：2026-12-03
>
> 本文件描述跨阶段不变量；实现 Agent 每次只加载 README、progress 和当前 milestone，不默认读取后续文件。2026-12-06 M4验收、文档与本地检查点已完成并STOP；本次仅整理交接，不进入M5/M6、不push。

## Purpose

建立轻量、现代且 AI Native 的地形内容模块。目标不是恢复旧 GPU Terrain Demo，而是让一个场景中的地形成为可创建、可编辑、可观察、可持久化、可碰撞和可渲染的普通内容资产。人类编辑器、外部脚本与 Agent 使用同一套操作和数据模型。AI 不需要写 C++、HLSL 或模拟鼠标，即可生成及调整一片自然环境并用结构化结果验证。

## Scope

- CPU 权威 HeightField、地表材质层、权重图、语义 Mask；地形资产、ECS 实例、可靠保存/加载/打包、基本采样。
- Graph-only raster rendering：共享 Grid、CPU Patch Selection、LOD 接缝、PBR 混合、各支持视图阴影、深度、运动向量/拾取契约；Jolt 静态高度场。
- 区域化地形编辑、可重复 Recipe、Undo/Redo、Editor 工具；可观测的派生版本。
- 扩展现有 Automation/MCP、资产创建、结构化查询、预览、批量应用、分析图与验证。
- Spline 雕刻/地基、语义区域、独立的轻量 Scatter、可游玩自然环境验收。
- 最后以测量驱动 GPU Patch Selection；若无可证明收益，不强制启用 GPU 路线，保留可靠 CPU 实现。

## Non-goals

本计划不做开放世界 World Partition、无限地形、VT/SVT、流式 Tile IO、Voxel/Cave/Overhang、地表洞、运行时实时雕刻、GPU 侵蚀、天气/水流模拟、通用程序化图或完整道路系统；不自建导航、植被 ECS/物理、光追或 RHI 子系统。道路和河流在 M5 仅指地形整形、语义走廊及可选已有 Mesh/Prefab 装饰，不承诺水面/道路网格自动生成。Path Tracing、DXR、Surfel、DDGI trace 的 terrain geometry 完整参与不在本计划内；支持状态明确，不静默声称有 GI/RT。M6 不要求接入所有 GPU Driven 特性或实现第二套渲染器。不为预想中的 streaming 引入复杂 tile resource manager。

## Architecture Constraints

### 依赖与所有权

```text
Editor Terrain UI / AutomationTerrainService / existing MCP
                      ↓
TerrainAuthoring (纯算法；不依赖 Editor 或 AI)
                      ↓
TerrainAsset (immutable published CPU snapshot)
                      ↑ AssetRef
ECS TerrainComponent + translation-only world transform
                      ↓
 SceneRenderPreparation → per-view patch list → geometry RG passes → RHI
 Physics3DSystem        → static collision shape at safe point
 TerrainQuery           → CPU sample / analyze / raycast
```

- 复用 `ResourceMgr` / `IAssetHandler` / `AssetRegistry` / `AssetRef` / `AssetDocument`、scene & prefab 序列化、现有 `EditorCommandManager`、`EditorAutomationRegistry`、transaction 与 MCP schema。Asset runtime 类型与 document 类型遵循仓库既有模式，示例类型名只是建议；不新建平行资产注册表、Scene ECS、command/Undo 系统、AI runtime 或通用 service locator。
- TerrainAuthoring 不调用 RHI、Jolt 或 Editor。ECS Component 仅持久化实例配置；CPU snapshot 中没有 GPU resource、Jolt object 或指向 Scene 的指针。Renderer 和 Physics 各自拥有派生对象，Query 可在 CPU-only 环境使用。
- `AssetRegistry` 稳定 identity 与版本发布是资产权威。编辑使用 private candidate/工作副本；验证通过后发布不可变 snapshot。Undo/Redo 也发布新版本，禁止复用旧 revision 数字。Content hash 可相同但 revision 不回退。运行时不得原地改写已被其他线程读取的对象。
- Terrain 实例 identity = scene lifetime identity + full runtime Entity（含 generation），持久化/Automation 使用 scene GUID + entity GUID/asset GUID。禁止用 Entity index、裸地址、全局地形变量或 asset GUID 单独标识实例。
- 不向 Engine 引入 Agent、MCP、JSON RPC 或 Editor 依赖。工具层负责权限、schema、命令与传输，底层算法使用普通参数结构体。
- AssetRegistry 发布是 CPU 可见性边界，不是 GPU upload/physics 完成信号。记录逻辑内容版本、GPU ready/recorded 版本及物理应用版本（实例级）；pending/failed/unsupported/not_required 区分，禁止报告假的同步成功。Instance transform/enabled/asset changes 也需要派生失效，不能只比较 asset revision。
- RenderGraph 显式声明 texture/buffer、indirect args、实际 access/stage。资源 lifetime / fence 走现有机制；不能恢复旧 direct-command 路径，不能在 pass callback 临时读可变 Scene 或捕获短命 CPU 对象。`GpuTerrain` 不承担资产或实体所有权。
- Physics3DWorld/Physics3DSystem 负责 Jolt shape/body 生命周期，SDK 不泄漏到公共 Terrain API。编辑/替换发生在现有 structural sync safe point；不得在 contact callback 或 job 内直接改 world。
- 渲染与碰撞/查询均取相同 canonical 数据；低 LOD 是渲染近似，不改变 CPU height/collision。无效数据应明确失败，不默默 clamp 到合法范围（明确的 brush clipping/normalization 例外）。

### 全局数据契约（不得各阶段自行改变）

| 内容 | 首版决定 |
|---|---|
| 坐标 | terrain-local XZ，原点为最小 XZ 角，`x ∈ [0,size.x]`, `z ∈ [0,size.y]`，Y up；米、坡度度数，索引 `z * width + x` |
| Transform | world translation-only；父链允许纯平移，不允许旋转、非单位缩放、shear；invalid 状态给出原因；原点与 elevation_offset 无隐式中心偏移 |
| Height | float32 米，有限值，支持负高度；轴向分辨率分别为 2^n+1，首版 129/257/513/1025/2049；默认 1025² / 1024m × 1024m；不同轴可不同分辨率、物理尺寸 |
| Cell vs sample | N-1 个 cell，端点包含；逻辑 Tile 128×128 cell，129×129 sample；相邻 tile 共用源采样点，不复制可编辑边界 |
| Triangle | 所有 full-resolution cell 采用 h00—h11 对角线；CPU surface query 使用分片三角形线性插值，不用 bilinear 假装精确；法线分几何/平滑用途；M1 固定 oracle |
| WeightMap | 首版最多 4 层，UNorm8 RGBA，默认 resolution = (Nx-1,Nz-1)，cell-centered；每 texel 活动层权重整数和 = 255，未用通道 0；稳定 layer GUID；Base layer 默认 255 |
| Mask | M5 引入按稳定名字/GUID 的语义 UNorm8 cell-centered 图；非渲染必需；限制数量/总 bytes；`protected` 为显式编辑保护，其他 mask 只作为规则输入 |
| Payload | `.alasset` 元数据/依赖 + 持久二进制数据；非 DDC。版本、尺寸、hash、长度、读入上限和损坏检测；运行时构建 closure 包含最终 payload 与材质依赖 |
| Revision | CPU snapshot 每次 publish 单调；GPU/Physics 以 asset revision + instance epoch（必要时 view/frame）追踪；undo hash 可回到原值但 revision 增加 |
| Determinism | 固定 seed、稳定排序、明确 algorithm version、操作顺序、边界/舍入；同一构建与同一输入可重放；不承诺跨编译器 CPU/GPU 位级一致 |
| Budget | 创建前检查乘法溢出与总分配；建议首版 size 每轴 1–32768m，高度绝对值 ≤ 10000m（还需满足物理精度验收），单 terrain authoritative payload ≤ 128MiB；更低的运行/传输上限按现有 registry 配置公开，不静默截断 |

首版限制可以在当前阶段发现真实约束时经 Decision Log 调整，但必须保持明确定义的错误与兼容性；不能以临时 hack 改变查询含义。不要将上表的 2049 上限解释为支持任意大世界。

### 性能与简洁性

- 单个连续 HeightField + 逻辑 Tile 足够。编辑时只跟踪 dirty rect/tile；首版允许一次提交复制整份 source snapshot，但不允许每帧复制。Undo 用局部 patch/delta + budget，Recipe 重放只在编辑时，不能每帧执行。
- 初期先全量构建派生数据，再按 dirty region 局部更新；固定 Grid 复用，CPU Patch Selection 是正确性基线。无证据不引入 GPU 复杂性。材质四层优先，8 层等后续再说。
- 遵循 `AGENTS.md`、160 列、变量/成员/静态/常量命名及反射生成规则，不手工修改 `.gen.*`，不无关格式化，不修改第三方源码。
- 默认构建 `cmake --build --preset build-debug`，禁止 `build-develop`。每阶段先静态/局部测试、阶段末一次集中 Debug build（修复必要失败可重建），不要每个小步骤完整编译。渲染验收依照 `.agents/skills/ailu-render-frame-validation/SKILL.md`，Editor UI 遵循 B1 Light/Dark 与原生交互规范。测试产物统一 `F:\AiluEngine\TestArtifacts\Terrain\<milestone>\<run-id>\`。

## Baseline

2026-12-05 执行基准按用户新指令更新：`codex/asset-system-streaming@4f91456a` 加该工作树最新 M5 未提交源码，冻结在 Terrain 独立分支
`codex/terrain-m1` 的 `f96e2ce1`。此 M5 快照未经原阶段验收。M1 已通过并提交 `b75e6844`，M2 从此基准继续；详细身份/隔离配置与证据见 progress.md。

以下列表是 2026-12-03 设计时事实；当时 GitHub `master` 指向 `34fc58931e60c8319943f78ff38a4d0e016ff35b`，尚无本地运行证据。
当前实现以源码和 architecture 为准，执行结果见 progress 与对应 validation。恢复时检查实际 HEAD/dirty 与其他并行任务。

- `GpuTerrain.cpp` 构造/析构仅保留类型，`SupportsView` 明确 false；旧 direct-command prototype 已从 Graph-only renderer 删除。`GpuTerrain.h` 仍有 `_world_size=10240`, `_max_height=1000`, `_debug`, `_enable_cull`。
- `gpu_terrain.hlsl` 仍有 MinMaxHeightGen、QuadTreeProcessor、GenLODMap、GenPatches，固定 6 LOD、中心偏移 -5120、node/sector 尺寸等；`terrain.hlsl` 旧固定采样、PatchList 与边缝逻辑仅作为参考，不直接启用。
- `SceneRenderPreparation`/`SceneRenderData` 提取场景；`Renderer::BuildDeferredPasses`/`RecordViewGraph` 与 `ShadowSystem`、`RenderPassContext` 是当前路径。Graph-only、per-view、frame resource 生命周期已明确。禁止使用 `RenderPipeline` 旧过渡 collection。
- 当前无独立 TerrainAsset/TerrainComponent；AssetRegistry 已提供 stable slot/revision/publish，`IAssetHandler` 要求新 snapshot 而不是 in-place reload；Mesh `.almesh` sidecar 是 durable payload 参考。
- `Physics3DRuntime` 已集成 Jolt 5.6.0；`Physics3DTypes.h` 的 public shape enum 为 Box/Sphere/Capsule；现有 `Physics3DSystem` 基于 full Entity → body，不能随意改成全局 tile body 表。
- `AutomationContentService` 已有 `asset.create`、`game.recipe.preview/apply`；`AutomationTransaction`/`IEditorCommand` 管理 Undo；`EditorAutomationRegistry` 的 descriptors 自动生成 MCP tools (`ToolCatalog.cs`)。已有 `asset.create` 类型并不含 terrain；asset creation 非 Undo、跨文件回滚非绝对原子。必须遵循此边界。

## Target Outcome

M1–M5 后，Agent 能用结构化工具创建 `1024×1024m` 的地形，生成丘陵/山脉/河谷，平整村庄地基，基于坡度和高度自动绘制草/岩/雪，以 mask 保护区域并散布树/岩石；可读取高度、坡度、材质与实例统计，保存、重开、进入 Play，通过实际碰撞测试及截图进行修正。Editor 手动修改与 Agent 修改使用同一底层操作。运行时不依赖 Agent/Editor，必要的 Player build closure 验证通过。

M6 在上述正确性保持不变的前提下，以性能数据决定是否引入/启用 GPU selection；不存在视觉或查询回归。M5 是功能交付节点；M6 是独立性能交付节点，未测量不得声称性能收益。

## Relevant Files

| 子系统 | 已确认入口（相对 repo） |
|---|---|
| 项目规则 | `AGENTS.md`, `Doc/architecture/index.md`, `Doc/exec-plans/TEMPLATE.md` |
| 地形遗留 | `Engine/Inc/Render/Features/GpuTerrain.h`, `Engine/Src/Render/Features/GpuTerrain.cpp`, `Engine/Res/Shaders/hlsl/Compute/gpu_terrain.hlsl`, `Engine/Res/Shaders/hlsl/gpu_terrain_common.hlsli`, `Engine/Res/Shaders/hlsl/terrain.hlsl` |
| Assets | `Engine/Inc/Assets/{Asset,AssetRef,AssetRegistry,AssetCommon,AssetDocument,AssetHandlers,AssetArtifact,MeshArtifact}.h`, `Engine/Src/Assets/{AssetDocument,AssetHandlers,AssetRegistry}.cpp`, `Engine/Inc/Framework/Common/ResourceMgr.h`, `Engine/Src/Framework/Common/ResourceMgr.cpp` |
| Scene | `Engine/Inc/Scene/{Component,Scene,EntitySerializer,EntityReference,TransformSystem,PrefabSystem}.h`, `Engine/Src/Scene/{EntitySerializer,Scene,PrefabSystem}.cpp` |
| Render | `Engine/Src/Render/SceneRenderPreparation.{h,cpp}`, `Engine/Inc/Render/{Renderer,RenderingData,ShadowSystem,DrawSubmission,ShaderInterop}.h`, `Engine/Src/Render/{Renderer,ShadowSystem,DrawSubmission}.cpp`, `Engine/Inc/Render/RenderGraph/RenderGraph.h` |
| Physics | `Engine/Inc/Physics/3D/{Physics3DTypes,Physics3DSystem,Physics3DWorld,Physics3DRuntime}.h`, `Engine/Src/Physics/3D/`, `Engine/Src/Assets/ScenePhysics3D.cpp`, `Scripts/cmake/Jolt.cmake` |
| Automation | `Editor/Inc/Automation/{AutomationRegistry,AutomationTypes,AutomationCommand,AutomationTransaction,AutomationContentService,AutomationReadModel}.h`, `Editor/Src/Automation/{AutomationService,AutomationContentService,AutomationTransaction,AutomationWriteService,AutomationReflectionService,AutomationCaptureService}.cpp`, `Tools/AiluMcpServer/ToolCatalog.cs` |
| 测试 | `Test/CMakeLists.txt`, `Test/Physics3D*Smoke.cpp`, `Test/RenderPathContractSmoke.cpp`, `Test/RunContentAuthoringMcpSmoke.ps1`, `Test/RunE2EGameMcpSmoke.ps1`, `Test/EditorPickingAcceptance.h`, `.agents/skills/ailu-render-frame-validation/SKILL.md`, `.agents/skills/ailu-performance-profiling/SKILL.md` |
| 架构文档 | `asset-system.md`, `scene-ecs.md`, `rendering.md`, `render-graph.md`, `rhi-dx12.md`, `physics3d.md`, `content-authoring.md`, `threading.md`, `ui-design-system.md`, `ui-layout.md`（均在 `Doc/architecture/`） |

建议新增少量 `Engine/Inc/Terrain/`、`Engine/Src/Terrain/` 源文件（TerrainAsset、TerrainQuery、TerrainAuthoring，按实际项目组织合并）、Render/Terrain 的必要实现、Editor Terrain 面板及 `AutomationTerrainService`。不要照文件名逐个造类；相关小类型可共用头文件。检查当前 build/package/asset type mapping 的真实入口，以上路径不是完整修改清单。

## Milestones / Milestone Overview

| 阶段 | 文件 | 独立验收结果 |
|---|---|---|
| M1 | [m1-foundation.md](m1-foundation.md) | CPU 资产、组件、几何查询、持久化、打包/依赖测试 |
| M2 | [m2-rendering-physics.md](m2-rendering-physics.md) | CPU LOD + PBR raster + shadow/picking、静态 Jolt 高度场，同源正确性 |
| M3 | [m3-authoring-editor.md](m3-authoring-editor.md) | 统一地形编辑原语、版本发布、非破坏性操作记录、Undo、原生 UI |
| M4 | [m4-ai-authoring.md](m4-ai-authoring.md) | MCP/Recipe/query/capture/validate 与权限、preview/commit、跨会话持久化 |
| M5 | [m5-scene-integration.md](m5-scene-integration.md) | Spline、语义 Mask、Scatter、Agent 自主搭建可游玩场景 |
| M6 | [m6-gpu-driven.md](m6-gpu-driven.md) | GPU selection 性能基线、正确性比对、受控启用或测量后保留 CPU |

M1→M2→M3→M4→M5→M6 串行验收。阶段内部可按独立工作包并行（例如 M2 的渲染与物理实现），必须先冻结共有坐标/数据契约，合并后统一验证。不允许并行 Agent 改同一公共文件、同一 scene serializer 或同一 asset registry 入口；每个阶段由主 Agent 收敛。

## Current Milestone

M5 — Scene Integration **PASS / STOP M5** (2026-12-06). All A1–A8 evidence is in [m5-validation.md](m5-validation.md) and progress.md.
M1–M4 accepted checkpoints and their binary identities remain unchanged. M6 is NOT_STARTED and unauthorized; no push.

## 全局验收及工作规则

1. 阅读 `AGENTS.md`、相关 architecture、当前 milestone；检查 git diff/HEAD，记录真实入口与约束。先写小型确定性测试和最小 fixture，再实现，不先造大型 demo。
2. 统一复用 CMake/Test 设施，优先 CPU smoke；涉及渲染才启动 Editor/capture；涉及 Player/package、MCP、UI 才跑相应集成测试。阶段末至少一次 Debug build；失败修复后重跑必要验证。
3. 每阶段记录：命令、配置、HEAD、fixture、通过/失败、数值、artifact 路径、未验证项。不能将 capture 成功当成视觉通过，不虚构性能指标，不删失败证据。依赖本机 Windows、DX12、Jolt 或可视化环境缺失则标记 BLOCKED，当前阶段不通过。
4. 所有修改保留用户已有 dirty changes，不执行全仓 reset。检查新增 helper 重复、header 编译依赖、旧路径残留和临时调试功能。确认 build/debug 及至少一个相关 negative case。
5. 通过 Acceptance Criteria 后更新 progress、git diff review 和阶段关联 architecture；只在用户授权范围内进入下一阶段。不要为未实现的功能提前更新长期架构为“已完成”。

## Known Follow-ups

- 8+ material layers、height blending/triplanar/远距纹理、GPU texture compression、tile streaming/VT、terrain holes、rotated/scaled terrains、runtime editing。
- 完整 Water/Road/Spline 工具、通用 Scatter asset/instanced foliage/culling、NavMesh、侵蚀、任意 Mesh 表面 scatter。
- Path Tracing/DXR/Surfel/DDGI 的几何代理与更新；第二 RHI backend 运行验证；不同架构 CPU/GPU deterministic tolerance。
- 若同一资产大量实例共享、4097²+ 大资产或持续编辑复制成本过高，再测量是否采用 COW Tile payload。M6 不能为假想需求先做。

## Resume Protocol

当前 **STOP M5**：M1–M5已PASS，M6 NOT_STARTED。先读[HANDOFF.md](HANDOFF.md)和[RESUME_PROMPT.md](RESUME_PROMPT.md)并只读核对；
只有新用户指令明确授权才启动M6。保留实际HEAD的本地M5 checkpoint、两个隔离preset和各原始binary receipt；M1–M5输出均已封存，
未来首次configure/build/run须迁移新的阶段专属F根并重新核对ownership、plugin canonical runtime布局和GPU/Desktop窗口。

每次恢复仅阅读 README.md、progress.md、当前 milestone；先检查当前工作区和 progress 的 Next Step 与 Blockers。若当前 milestone 状态为 IN_PROGRESS，只做其未完成的子步骤与验收。若 BLOCKED，先复现或解除 blocker，不跨越。若已 PASS、证据齐全且用户已明确授权下一阶段，才可切换下一 milestone 并更新 Current Milestone。Context compaction 前把未决选择、失败日志位置、已修改文件、剩余验收和下一条实际命令写入 progress；不要依赖聊天记录。最终移入 completed，长期设计写入 `Doc/architecture/terrain.md` 并在 index 注册；其他文档只更新实际改变的边界。
