# AiluEngine — AI Native VFX System ExecPlan


## Final user release — 2026-12-09

**USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED.** The user explicitly said “性能检测可以跳过”.
M1–M4 and M5 B1–B5 retain their recorded functional acceptance; the remaining optimized performance check is **USER_SKIPPED_NOT_VALIDATED**, not PASS.
No Release configure/build, new performance native run, GPU simulation or new milestone was started. The actual local CMakePresets.json is unchanged.
This final decision supersedes older NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, NOT_STARTED and active-coordination wording retained below as history.
Original thresholds, failed attempts and experiment/physical-input/art/platform/allocator limitations remain in the existing evidence.
See [final outcome](m5-outcome.md) and [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json). The plan is archived under `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan`.
Do not automatically resume skipped tests or infer authorization for optimized builds. No commit/push/merge.

基线：`AiluEngine_Source(7).zip`（2026-12-02）。本计划面向 Codex 等实现 Agent。当前版本只实现 CPU 粒子模拟；GPU 粒子模拟是明确的后续任务。GPU 上的常规绘制、材质着色与实例数据上传仍属于本期范围。

## Purpose

交付可供游戏实际使用、可由人类和 AI 共同创作的轻量特效系统。Agent 不必操作 GUI、不必改写引擎源码，就能发现能力、创建/修改/组合特效、控制预览、读取画面和统计、迭代效果、保存资产并在游戏中播放。CPU 粒子是第一种模拟后端，不成为资产、播放接口或渲染层的永久约束。

## Scope

- VfxAsset → 多 Emitter → CPU 粒子模拟 → RenderGraph 绘制；统一资产与实例语义。
- 固定阶段 Spawn / Initialize / Update / Output，常量/随机范围/曲线/颜色渐变、形状、力、局部/世界空间、基础预热与播放控制。
- Billboard、Stretched Billboard、Flipbook、Soft Particle、HDR/Blend；后续阶段加入 Mesh、Trail、公开参数及受控子特效事件。
- 从 M1 起提供结构化资产创作接口、完整 Schema、原子 Patch；M3 提供独立预览、时间序列截图、统计和采样；M4 人类编辑器复用同一接口。
- 复用现有材质/Shader、资产、ECS、脚本、自动化、撤销、渲染图、内存和图像捕获设施；通过真实 Agent 任务验收能力覆盖。

## Non-goals

不实现 GPU Compute 粒子模拟、Alive/Dead List、GPU Sort/Indirect Dispatch、粒子 GPU 资源池、Async Compute、CPU/GPU 双端自动代码生成、任意 HLSL 模拟模块或 VFX Graph/表达式 VM。保留 Shader 材质的可编程输出能力；CPU 自定义模拟算法以后可以按阶段以原生代码扩展，本期不向 Agent 开放任意 C++/Lua 逐粒子执行、JIT 或任意 GPU 模拟脚本。

不重构整个 Renderer/RenderGraph/AssetRegistry，不实现新的通用反射、事务、内存、MCP 或建模系统。不实现粒子物理刚体、场景碰撞、流体、粒子光照、全局透明排序、GPU 驱动批处理、复杂依赖图、引擎级特效时间轴系统。Distortion、程序化网格/纹理的通用创作设施可作为独立任务；本期可引用已有资源和合法材质，不复制相关功能。非必要性能优化以 Profile 决定。

## Architecture Constraints

### 1. 依赖方向与所有权

```text
Human VfxAssetEditor          Automation Registry / MCP
           └──────────┬──────────────┘
               VfxAuthoring + IEditorCommand (Editor)
                      │ validated document / asset publish
                 VfxAsset (Engine, shared immutable description)
                      │ resolve snapshot
VfxComponent ──> VfxSystem ──> VfxInstance / EmitterInstance
                      │        CPU simulator (only implemented backend)
                      │ completed simulation snapshot
                      ▼
                VfxRenderFeature / VfxRenderPass ──> RenderGraph/RHI
                      ▲
              VfxPreview (Editor, separate instance/scene, same runtime)
                      │
               ImageCaptureService / stats / samples
```

- `Engine` 不依赖 `Editor`、Automation、JSON RPC 或 UI；运行时不解析 Agent JSON。Agent 与 GUI 使用同一个 Authoring 操作和同一份参数定义，不允许分别修改资产内部字段。
- 每个 Effect 一个组件；每个 Emitter 一份运行时状态；粒子不是 ECS Entity / Object。资产只保存描述，实例拥有时间、随机状态和粒子数据。Scene clone/PIE 不复制正在运行的粒子状态。
- 模拟由 Scene/Preview 的模拟时钟驱动，渲染按 View 消费已完成状态。SceneView/GameView/Probe/多相机不得重复推进模拟；没有相机也能正常推进、完成或停止。编辑器预览与真实场景实例严格隔离。
- 资产引用持有 GUID/AssetHandle，逻辑/渲染跨异步边界持有正确的快照和资源引用；不得写入已被渲染线程借用的状态。RenderGraph lambda 不捕获随后会被其他 View/帧覆盖的临时容器。

### 2. GPU 后端预留契约（必须落实，禁止做空壳）

| 边界 | 本期 CPU 实现 | 后续 GPU 接入方式 |
|---|---|---|
| 资产语义 | Emitter 描述与属性不含 CPU 容器；明确 backend=cpu（默认） | 增加 GPU capability / backend 选择；不改变创作路径 |
| 模拟输入 | Step 输入由时间步、发射请求、Transform、Seed、参数快照组成 | 将同一语义转为 Compute 常量、Spawn Budget |
| 模拟状态 | EmitterInstance 持有 CPU 粒子容器，访问局限在 Simulator | GPU Simulator 拥有跨帧状态缓冲；其他模块不要求 CPU 读回 |
| 渲染数据 | CPU 提取只读 render packet，逐 View 生成排序和上传 | 新增 GPU buffer + alive/sort indices + indirect args 的 packet 路径 |
| 时间调度 | VfxSystem 的 Scene tick 与 per-View render 分开 | 在 View 遍历之前消费 GPU step requests；无 View 也执行 |
| 诊断 | 统一统计结果包含 source/tick/revision/available | GPU 按需异步回读或 unknown/pending，禁止同步等待 |

不要求本期创建 `IVfxSimulator`、空 `VfxGpuSimulator`、GPUBuffer 字段或多态工厂。先用明确的调用边界、简单的值类型与 CPU 实现；真正增加第二后端时再提取公共接口或使用 tagged variant。`backend=gpu` 的请求/资产应明确报告 unsupported_backend，不静默回落；不将 GPU 标成可用。不要要求所有后端共享 C++ `Particle` 的二进制布局或把粒子指针公开给外部。未来 GPU 绘制仍需正确导入持久化 buffer、声明 UAV/SRV/Indirect 依赖、处理跨 Graph fence/barrier；本期不实现这些。

### 3. 简洁性 / 性能 / 安全

- 使用现有 Ailu 容器、MemoryTag、Frame/Scratch Allocator、GPUBuffer/CommandBuffer。持久化粒子数组预留容量，热路径无逐粒子分配、虚函数、字符串查找、日志和反射；没有必要引入模块类层级/Registry/Factory。模块按确定顺序运行；使用函数和固定描述结构，遇到真实需求再拓展。
- 新代码命名：类型/函数 PascalCase，普通变量 snake_case，成员 `_snake_case`，静态变量 `s_...`，常量 `kCamelCase`；160 列格式化。按当前仓库生成反射代码的正规流程更新，不手写 generated 输出以绕开生成器。
- Agent 输入不可信。路径、权限、参数范围、资源类型、预算、revision 全部验证；错误返回结构化 code/path/message/expected，禁止静默忽略未知字段、自动截断非法值或访问任意文件。
- 每个 GUI 创作能力必须有等价的结构化入口；新增 Agent 工具尽量少，领域操作可组合。引擎保存格式与 Agent schema 可有薄映射，但只有一个 canonical 资产语义，不维护两套数据。
- M1～M5 按顺序推进；当前 milestone 未验收不能进入下一个。一个 milestone 内集中修改，最后执行必要编译和测试；不因每个小改动频繁全量编译。失败必须修复并保留失败证据，不得用占位实现宣告完成。

## Baseline（静态源码核对）

- `Engine/Inc/Assets/Asset.h` 已有 `GetRevision/MarkModified/MarkSaved/RestoreRevision`；`AssetRef.h` 通过 GUID/AssetHandle 获取快照。**复用现有 asset revision，不新建 VFX revision 系统**。区分编辑 revision、已发布 snapshot generation、preview tick。
- `WidgetAsset.h`、`AssetHandlers.cpp` 中的 WidgetAssetHandler、`ResourceMgr.cpp` handler 注册、`Editor/Src/Assets/WidgetAuthoring.cpp` 提供现有资产创建/验证/登记模式。注意 WidgetAuthoring 当前并不是通用 patch 实现，只参考其路径与创建流程。
- `EditorAutomationRegistry` 通过 `Invoke` 做权限/schema 校验；`AutomationContentService.cpp` 的 `asset.create` kind enum 目前不含 vfx；`AutomationAssetService.cpp` 的 inspect 已返回 revision 但属性读取依赖 adapter。`AutomationTransaction` 当前含 expected_scene_revision，不等同资产事务版本保护；`IEditorCommand` + `EditorCommandManager` 提供 undo/redo。
- `Scene.cpp::LateUpdate` 顺序为 Transform、PostAnimation、物理编辑同步、UpdateRenderTransforms/Bounds/Cameras、RenderData。`SpriteRenderPass.cpp` 使用 RenderGraph 与 snapshot 引用；`Renderer.cpp` 注册 SpriteRenderFeature，按 View 收集 Pass。`RenderPipeline.cpp` 包含多 View 渲染入口。
- `CommandBuffer.h` 已有 `DrawProcedural` 和 `DrawProceduralIndirect`；本期使用普通 DrawProcedural/现有实例化路径，不能为 CPU 粒子专门改 RHI。`ERenderPassEvent`：Sprite=460，透明 Pass=475，CopyColor=500（还存在其他 pass，如 495 的 RTXDI；新增顺序需检查实际配置）。
- `AssetPreviewViewport3D` 当前偏 Mesh 预览、支持 OverlayCallback 和异步资源就绪；不能假定已能直接绘制 VFX。`ImageCaptureService` 支持 PNG、HDR、序列、异步回读与 memory sink；`ViewCaptureService` 针对 Scene/Game/Camera，不直接支持独立 VFX 预览。
- `Curve.hpp` 包含 Hermite/Bezier 数学；`TimelineView`、`AssetEditorRegistry`、现有资产编辑器可复用；`MemoryTag.h` 当前无 kVfx。按需加单个 tag 或采用现有合适 tag，不重建内存追踪系统。
- 以上为上传源码的静态确认，不是构建/运行测试。压缩包不是完整可运行工程；执行 Agent 必须在实际 checkout 核对构建文件、测试入口、生成器、Shader 资源路径和任何基线变化。

## Target Outcome

最终用户可以只说“制作一个蓝色魔法爆炸，持续约 2 秒，火星有拖尾，放到场景中”，Agent 能通过工具发现能力、检索素材、创建多 Emitter 资产、预览多个时间点、查看数值、修正后保存，添加 VfxComponent，并通过游戏脚本播放。人类打开同一资产可继续编辑。CPU 版本在明确预算下无逐粒子分配、无帧间悬挂引用、无额外 View 模拟。GPU 后续接入不需要改变资产格式的核心语义、Authoring、播放或预览协议。

## Relevant Files

| 区域 | 源码入口（均为基线已有文件，除明确建议新增） |
|---|---|
| Asset | `Engine/Inc/Assets/{Asset.h,AssetRef.h,AssetRegistry.h,AssetDocument.h,WidgetAsset.h,AssetHandlers.h}`；`Engine/Src/Assets/AssetHandlers.cpp`；`Engine/{Inc,Src}/Framework/Common/ResourceMgr.*` |
| ECS | `Engine/Inc/Scene/{Component.h,Entity.h,Scene.h,EntitySerializer.h,TransformSystem.h}`；`Engine/Src/Scene/Scene.cpp`；`Engine/Inc/Animation/AnimationSystem.h` |
| Render | `Engine/{Inc,Src}/Render/{Renderer.*,RenderPipeline.*}`；`Engine/{Inc,Src}/Render/2D/Sprite{Batcher,RenderFeature,RenderPass}.*`；`Engine/Inc/Render/2D/SpriteRenderData.h`；`Engine/Inc/Render/{CommandBuffer.h,Features/RenderFeature.h,RenderGraph/RenderGraph.h}`；`Engine/Src/Render/Features/CommonPasses.cpp` |
| Memory | `Engine/Inc/Framework/Common/{MemoryTag.h,ScratchAllocator.h,CpuPayload.h}`；`Engine/Inc/Render/FrameAllocator.h`；沿用 GPUBuffer 现有路径 |
| Automation | `Editor/{Inc,Src}/Automation/Automation{Registry,AssetService,ContentService,WriteService,Command,Transaction,Adapter,Service,Types,Json}.*`；`AutomationBatchRunner.cpp`、`E2EGameAcceptance.cpp`（Src） |
| Preview/UI | `Editor/{Inc,Src}/Assets/WidgetAuthoring.*`；`Editor/{Inc,Src}/Animation/AssetPreviewViewport3D.*`；`Editor/{Inc,Src}/Timeline/TimelineView.*`；`Editor/{Inc,Src}/Widgets/AssetEditorRegistry.*`；`Engine/Inc/Render/ImageCapture/{ImageCaptureService.h,ImageCaptureTypes.h}`；`Editor/{Inc,Src}/Automation/ViewCaptureService.*` |
| Script | `Engine/Inc/Framework/Script/ScriptSpriteRenderer.h`、`Engine/Src/Framework/Script/ScriptScene.cpp` 及实际脚本导出生成设施 |

建议新增：`Engine/Inc/Vfx/{VfxAsset.h,VfxTypes.h,VfxSystem.h,VfxSimulator.h}`（按需合并/拆分）、`Engine/Src/Vfx/`，`Engine/{Inc,Src}/Render/Vfx/`，`Engine/Res/Shaders/hlsl/Vfx/`，`Editor/{Inc,Src}/Assets/VfxAuthoring.*`、`Editor/{Inc,Src}/Automation/AutomationVfxService.*`、`Editor/{Inc,Src}/Editors/VfxAssetEditor.*` 与少量 Preview 文件。名称是设计建议，不应为匹配文件树而机械造文件。

## Milestones / Milestone Overview

| 阶段 | 实现内容 | 独立验收 |
|---|---|---|
| [M1](m1-asset-cpu-authoring.md) | Asset/Schema/CPU simulation/基础 Authoring | 通过真实 automation 创建、inspect、patch、undo、保存；CPU 粒子计数/数学测试通过 |
| [M2](m2-scene-render.md) | ECS 生命周期、播放 API、Billboard/Stretch/Flipbook/Soft Particle | 场景渲染与多 View 正确、游戏播放完成、资源和排序验证 |
| [M3](m3-agent-preview.md) | 独立预览、时间采样、视觉/数值反馈 | Agent 无 GUI 地完成 create → preview → patch → recapture，证据可读取 |
| [M4](m4-editor.md) | 人类编辑器、曲线/渐变、时间轴、模板 | GUI 和 Agent 双向交替修改、同一 undo/schema、预览一致 |
| [M5](m5-composition-acceptance.md) | Mesh/Trail/子特效/公开参数/Lua、最终创作与性能验收 | 独立 Agent 完成多种真实特效，审计功能缺口与质量 |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Known Follow-ups / Outcomes

动态状态统一记录在 [progress.md](progress.md)。截至 2026-12-07，M1–M4 已按各自报告范围验收，M5 正按 [独立批次](m5-batches.md) 推进，尚未验收。各 milestone 文档中的 Acceptance Criteria 是硬门槛，不是建议项；遇到实际源码差异时记录具体决策，不允许悄悄缩减范围。

## Resume Protocol

交接入口：[HANDOFF.md](HANDOFF.md)；下次可直接使用 [RESUME_PROMPT.md](RESUME_PROMPT.md)。M4 交接为历史基线；当前 M5 批次和下一步见 progress.md / m5-batches.md。

1. 只读取本 README、`progress.md`、当前 `mX-*.md` 和其中指向的真实源码；无需把全部 milestone 读进上下文。
2. 确认实际 checkout、当前 branch/diff、已通过验收、当前 blockers；保留用户或其他 Agent 的修改。
3. 以当前 milestone 的 Next Step 实施。优先复用已有设施；若必须改全局接口，记录原因和最小范围。
4. 集中构建、执行该阶段测试；记录精确命令、输出、artifact 路径和失败。无运行环境则明确 blocked，不得假报通过。
5. 通过全部 acceptance 后更新 Progress/Decision Log/Surprises/Validation/Outcomes，写下下一阶段第一步，再进入下一个阶段。Context compaction 前必须落盘。
