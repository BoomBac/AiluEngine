# AiluEngine Architecture Index

本文档是 AiluEngine 长期架构文档的入口。

这里不保存具体任务状态，也不描述尚未实现的目标架构。当前实现以源码为最终依据。

UI 设计语言文档保存当前采纳的设计约束；其中明确区分规范与现有实现差距，不代表所有控件均已实现或验收通过。

## Architecture map

| Area | Document | Primary code |
| --- | --- | --- |
| Runtime lifecycle | `runtime-lifecycle.md` | `Application`, `EngineRuntime` |
| Object instance identity | [object-identity.md](object-identity.md) | ObjectId, Object, ObjectRegister |
| Object instance identity | [object-identity.md](object-identity.md) | ObjectId, Object, ObjectRegister |
| Native SDK consumption | `native-sdk.md` | external consumer, AssetSystem runtime resources, LayerStack, diagnostics |
| Product/build identity | `build-identity.md` | CMake component resources, `BuildIdentity`, project provenance |
| C++ compilation boundaries | [cpp-build-boundaries.md](cpp-build-boundaries.md) | RHI implementation ownership, public includes, Lua implementation, PCH and module scanning |
| Math library | `math-library.md` | `AiluMath`, `Engine/*/Framework/Math` |
| Physics3D | `physics3d.md` | `Physics3DRuntime`, `Physics3DWorld`, `Physics3DSystem` |
| Plugin foundation | `plugin-system.md` | `DynamicLibrary`, `PluginApi`, standalone plugin smoke tests |
| Threading | `threading.md` | `JobSystem`, `ThreadPool`, Application render sync |
| Memory allocation | [memory-allocation.md](memory-allocation.md) | HeapAllocator, Linear/Frame PMR resources, tagged shared ownership |
| Scene / ECS | `scene-ecs.md` | `Engine/Inc/Scene`, ECS components/register |
| Assets | `asset-system.md` | `AssetSystem`, `AssetRegistry`, asset documents/artifacts |
| Scene streaming Automation | `scene-streaming-automation.md` | `scene.streaming.*` authoring and runtime commands |
| Terrain | [terrain.md](terrain.md) | TerrainAsset, TerrainQuery, TerrainAuthoring, TerrainComponent, Editor sessions and native payload |
| Content authoring | `content-authoring.md` | `AutomationContentService`, GameRecipe, script/sprite/prefab creation |
| End-to-end game acceptance | `e2e-game-acceptance.md` | `E2EGameAcceptance`, `GameplayRunSession`, external fixtures (`AILU_E2E_FIXTURES`) |
| Rendering | `rendering.md` | `RenderPipeline`, `Renderer`, `RenderPassContext` |
| Weather runtime | [weather.md](weather.md) | WeatherPreset, WeatherController, WeatherRuntimeSnapshot, WeatherEditor |
| VFX CPU foundation | [vfx.md](vfx.md) | VfxAsset, VfxInstance, VfxAuthoring, AutomationVfxService |
| Light transport | `light-transport.md` | shared transport math, CPU reference boundaries |
| RenderGraph | `render-graph.md` | `Engine/Inc/Render/RenderGraph` |
| RHI / DX12 | `rhi-dx12.md` | `GraphicsContext`, `Engine/*/RHI/DX12` |
| GPU physical memory | [gpu-memory-allocation.md](gpu-memory-allocation.md) | `FreeRangeAllocator`, `D3DGpuMemoryAllocator`, memory telemetry |
| Texture sampling | `texture-sampling.md` | `SamplerDesc`, `Texture`, `Material`, `D3DDescriptorMgr` |
| Reflection/codegen | `reflection-codegen.md` | `AiluHeadTool`, reflection macros, generated files |
| Editor/runtime boundary | `editor-runtime-boundary.md` | `EditorApp`, Editor modules, Engine public APIs |
| UI layout | `ui-layout.md` | `UIElement`, `UISlot`, UI containers, `Widget` |
| Game UI runtime | `game-ui.md` | `GameUIService`, `GameUIHandle`, `WidgetAsset` instances, Lua `ui` API |
| Editor UI design language | [ui-design-system.md](ui-design-system.md) | B1 Light/Dark 设计契约、主题语义、控件规格与生成规则 |

## High-level dependency direction

```text
Editor / Player
      ↓
    Engine
      ↓
Framework / Scene / Assets / Render
      ↓
GraphicsContext
      ↓
RHI / DX12
```

这是设计约束而不是“所有 include 都已完全遵守的形式化模块图”。

原则：

- Engine 不应依赖 Editor。
- Editor 可以通过 Engine 的公开/内部接口驱动 Scene、Asset、Render 等功能。
- Render 上层代码优先依赖 `GraphicsContext`、`GpuResource`、RenderGraph 等抽象，而不是直接散布 DX12 API。
- DX12 backend 实现放在 `RHI/DX12`。
- 长期 subsystem 的 owner 和 shutdown 顺序由 runtime lifecycle 决定。

## Source-of-truth policy

文档分为三类：

### Architecture

`Doc/architecture/`

描述当前长期有效的事实：

- ownership；
- data flow；
- dependency direction；
- threading；
- lifetime；
- extensibility point；
- 当前已知的 transitional/legacy 边界。

### ExecPlan

`Doc/exec-plans/active/`

描述当前任务：

- 为什么做；
- 准备怎么改；
- 当前做到哪里；
- 做过哪些决定；
- 发现了什么；
- 如何验证。

### Historical design/task documents

当前 `Doc/` 根目录仍存在大量历史设计稿和任务包。

这些文档可作为设计背景，但除非已被 architecture 文档明确引用，否则不能自动视为当前实现。

## Reading strategy for agents

不要启动任务就扫描整个仓库和全部 `Doc/`。

推荐顺序：

```text
AGENTS.md
   ↓
architecture/index.md
   ↓
1~2 个相关 architecture 文档
   ↓
对应源码入口
   ↓
active ExecPlan（若存在）
   ↓
实际修改
```

上下文压缩后恢复任务时：

```text
AGENTS.md
→ active ExecPlan
→ 相关 architecture 文档
→ git diff / 当前源码
```

不需要重新读取全部历史聊天。

## Known architectural pressure points

这些是当前实现中需要知道的事实，不表示必须立即重构。

### AssetSystem is broad

`AssetSystem` 当前同时涉及：

- asset path/mount；
- asset database；
- import；
- reload；
- file watch integration；
- runtime resource loading；
- sub-assets；
- async/sync resource tasks；
- `AssetRegistry` facade。

新增逻辑前应先判断它是否真的属于 `AssetSystem`。

### Scene is broad

`Scene` 当前同时涉及：

- entity ownership；
- ECS register；
- hierarchy；
- persistent GUID；
- prefab；
- script/update hooks；
- render transform/bounds；
- GPU scene；
- BVH/BLAS/TLAS data。

不要继续无条件扩大 `Scene`。

### Renderer is broad

`Renderer` 当前同时负责：

- orchestrating `SceneRenderPreparation` for scene extraction and material/light data；
- view/culling；
- RenderFeature ownership；
- concrete render passes；
- shadow and environment systems；
- RenderGraph recording。

新增可选能力优先寻找 `RenderFeature`/pass registration 边界。

### RenderPipeline and scene extraction

`RenderObject`、`VisibilityObject`、`ViewEntity` 和旧 `FramePacket` 路径已移除。

当前主要 scene preparation/culling 已由 `Renderer` 的 `ScenePrimitive` / `ViewRenderData` 路径承担。

Pass 使用显式 Frame/Scene/View/Graph 上下文；新的功能通过 RenderFeature 注册接入。
