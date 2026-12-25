# AiluEngine GPU VFX 扩展 — ExecPlan

> Baseline: 2026-12-25（同日经源码二次核对修订）。BoomBac OneDrive AiluEngine 本地 master HEAD `cc73183d`（含未提交工作树）。  
> 状态：待执行方案（所有里程碑初始状态为 Pending）；不表示已修改源码、编译或完成 GPU 测量。  
> 原始整合设计稿来源：`D:\Downloads\AiluEngine_GPU_VFX_ExecPlan_20261225.md`。  
> 测试产物目录约定：`F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\`。

## Purpose

**扩展现有 VFX，不另造一套 GPU 粒子编辑器；通用 GPU simulation 和无状态世界格 emitter 作为两个合法 producer，共用绘制能力。**

两者的生命周期不同，不应为了“复用”强行给雪的每个世界格维护粒子池。先用现有 VFX 资产的一种 GPU Billboard 喷发作为基础验收，再按需要增加世界格雪发射器复用 GPU drawable contract。

## Scope

- Scene/ECS 继续持有时钟、资产、播放控制、参数、实体生命周期；CPU backend 原行为不变。
- GPU 后端按粒子并行运算并持有粒子状态；相机不驱动模拟。不做 CPU 全粒子上传/回读。
- 绘制 consumer 以 renderer 描述 + GPU buffer + 索引 + 间接绘制参数为契约；CPU packet 原路径保留，共享材质和 billboard 几何函数。
- 首版固定模块（已有 typed descriptor：Emission/Initialize/Update/Renderer）及可选 `bounds` 字段；M0～M4 完成基础闭环、同资产行为、绘制扩展与性能优化，M5 为按需可选高级能力。
- 复用现有 `.alasset`、GUID、Cook 依赖、`VfxAuthoring`、`CommandManager`、Automation、RenderGraph 与 `DrawIndexedIndirect`。
- 现有后端 CPU 可供复杂小规模事件；GPU 适合大量相同核、更新与渲染都驻 GPU 的效果。天气的雪/雨及未来花粉、落叶可共享绘制接口，是否使用 persistent simulation 由物理/交互需求决定。

## Non-goals

- 暂不上 Niagara 式 GPU 节点图 JIT、GPU 事件图、通用 GPU 数据接口、动态自由脚本、粒子 Mesh/Trail renderer 新体系、全局流体。
- 不修改现有 CPU `vfx_particle.hlsl`（避免触发所有 CPU VFX shader artifact / hash 失效），不批量迁移现有 CPU 资产。
- 不另造第二套资产格式、独立 GPU 粒子编辑器或全局单例。
- 不提前引入异步 compute queue（仅在 M4 由 Nsight 证明可重叠后再评估）、bindless/mesh shader/wave-size/DXR 硬依赖。
- M1 不包含 GPU/CPU 同 Effect 混用、排序、参数绑定、Trail、Child Events、Prewarm 与 Preview Seek（均由 M1 validation 显式拒绝）。
- 不将理论收益描述为已证实性能数据；未运行测试与 GPU 验收前不得标为 PASS。

## Architecture Constraints

### 1. 数据流与分层边界

```text
 .alasset / VfxAuthoring & Undo / codec / typed VfxEffectDesc
                  |
 Scene::VfxSystem（owner thread，每 Scene，fixed step planner）
                  |                                  |
      CPU VfxInstance 原路径                GPU VfxInstanceState（逻辑）
                  |                     immutable tick plan + resource pins
       VfxCpuRenderSnapshot                       |
                  |                   frame prepare / scene compute graph
                  |                  [Persistent Particle Pool/Alive/Free]
                  |                                |
                  +------- RendererDesc + Shared Render Contract ------+
                            |                 |                       |
                       View A visible/sort  View B visible/sort  world-cell producer
                            |                 |               (seed/time/cell)
                   SRV + indexed args          |               （无粒子池）
                            +-- VfxRenderPass HDR transparent -----+
```

- **设备无关隔离**：`Engine/{Inc,Src}/Vfx/` 保持设备无关（不引入 `GraphicsContext`、`GPUBuffer`、`RenderGraph` 或 `Editor` 依赖），仅放置纯 CPU 契约（`VfxGpuTickPlan`、epoch/generation、能力矩阵）。
- **GPU 实现归属**：持久 GPU 池、`GPUBuffer`、compute dispatch 和 GPU render packet 统一放在 `Engine/{Inc,Src}/Render/Vfx/`，与 `VfxRenderData` / `VfxRenderPass` 同层。
- **不过度抽象**：初版用 backend tagged state（variant 或单独 owning Scope）；只抽出 CPU/GPU 都确实需要的逻辑（`PlaybackCommand`、emitter scheduling、seed、参数解析、asset/version pinning、renderer desc）。避免把 CPU `CopySamples`/`Observe`/`Trail` 的同步内存接口强迫 GPU 实现。
  - `ApplyAsset`/`ApplyParameters`/`Play`/`Pause`/`StopEmitting`/`StopAndClear`/`Restart` 生成下一 tick command；
  - `AdvanceScheduling(dt, current/previous transform)` 生成有界 TickPlan，CPU 分支仍调用原 `VfxInstance`；
  - `PublishRenderPackets`：CPU value packet 或 GPU resource packet（不暴露 borrowed mutable pointers）；
  - `Diagnostics`：requested/scheduled/submitted/completed tick、pending/known/stale 的 alive、budget/failure。无完成 fence 就不能把请求 tick 当完成。
- **Runtime capability gate**：Loader 可识别语法和模块；运行时再看设备/队列能力（`RHI::DeviceCaps` SM 字段）。CPU-only headless 可创建/验证 GPU 资产但不分配资源；GPU 不支持时按显式 policy 选择报错、禁用 emitter 或 CPU fallback（仅限可映射模块，UI/日志明确实际后端）。

### 2. Simulation Tick 只走一次与所有权

- 标识键：`key = (Scene ID + scene generation, entity full identity, composition/root serial, emitter GUID, asset generation)`；每 tick serial 单增。
- **`RenderPipeline::Render()` 确切插入点**：必须在 `UIRenderer::Prepare()`（line 319）之后、`capture_jobs` 循环（line 378）之前（`PrepareFrameViews` 在 line 276，早于 `VfxPreview::SubmitRender` 向 `_capture_jobs` 入队，且 cubemap probe camera 会跳过 `PrepareFrameViews`）。在该处收集去重的 `ActiveScene()` ∪ 所有有效 `capture_jobs` 的 `job._scene_owner`，先录 scene compute graph，再执行 `capture_jobs` 和 `_cameras`（`is_parallel_ui_record` 并行 UI 录制不碰 VFX GPU 资源）。
- **单次模拟 & 独立视图**：同一 Scene 两相机、另开 capture 只共享同一已提交/完成版本；Preview 独立 Scene 和时钟。无 view 时逻辑可继续有界调度，渲染线程无机会消费时有明确暂停/积压上限策略。camera-only render / `PrepareForRender(0)` 不步进模拟，编辑与 PIE clone 独立。
- **`zero_burst` 去重**：`VfxPreview.cpp` 有 8 处调用 `PrepareForRender()`，GPU runtime 必须维护独立的 `_initial_boundary_pending`（仅在转入 `kPlaying` 时置位、实际入队初始 GPU tick 后清零），防止 `PrepareForRender(0)` 漏发或双发 `time == 0` 的 burst。
- **Pool 生命周期与显式释放**：每个 View 自有 visible/sort/args scratch。持久 GPU particle pool 由 `Renderer`（或 `RenderPipeline`）的 `VfxGpuRuntime` 按 `(scene_id, entity_id, emitter_id, epoch)` 托管，不是 RGHandle，不是输出 texture，也不能仅依赖 120 帧 idle 淘汰：PIE 退出、`VfxPreview` 关闭或 Scene 销毁时必须调用显式 `ReleaseSceneGpuVfx(scene_id)` 及时归还逻辑预算；底层 `GPUBuffer` 的在途生命期仍由 `CommandBuffer` 既有的 `SharedFromThis()` + submission fence 退休保证。
- **Queue 同步**：M1 单 graphics/direct queue 执行时，所有本帧读取排在下一帧写之前；多队列或延迟提交必须显式 fence 或多版本输出。时间戳和 generation 用于忽略旧计划/旧 readback；scene 删除、asset 热更、容量变化、StopAndClear、Restart、device lost 都产生新的逻辑 epoch。

### 3. 前期架构约束衔接

本计划是 [m5-future-gpu-integration.md](../../completed/AiluEngine_VFX_ExecPlan/m5-future-gpu-integration.md) 的具体执行，不绕过 [vfx.md](../../architecture/vfx.md)、[render-graph.md](../../architecture/render-graph.md)、[rendering.md](../../architecture/rendering.md)、[rhi-dx12.md](../../architecture/rhi-dx12.md) 和 [threading.md](../../architecture/threading.md) 确立的生命周期契约。

### 4. 代码与构建纪律

- 遵循 `AGENTS.md`：变量 `snake_case`，成员 `_snake_case`，静态变量 `s...`，常量 `kCamelCase`，类型/函数 `PascalCase`，行宽 160 列。
- 默认构建验证只能使用 `cmake --build --preset build-debug`；测试产物统一写入 `F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\`。
- 涉及公共 RHI 头文件变更后运行 `python Test/CheckRhiPublicHeaders.py`。
- 涉及性能结论或优化时按 `AGENTS.md` 第 13 节记录性能工程笔记至 `Doc/performance/<year>/YYYY-MM-DD-<topic>.md`。

## Main-Trunk Evidence (Verified Baseline)

| 边界 | 当前实现（源码路径、行号/符号） | GPU 扩展策略 |
|---|---|---|
| 类型 | `Engine/Inc/Vfx/VfxTypes.h`: `EVfxBackend` 已有 `kCpu`/`kGpu`；`VfxEmitterDesc` 默认 `kCpu`、Local/World、capacity、start_delay、duration、loop（当前**无 `bounds` 字段**）；Emission/Initialize/Update/Renderer；Effect 参数/child events | typed desc 是唯一权威 schema；M1 在 `VfxEmitterDesc` 新增可选 `bounds` 字段（CPU 缺省不变），不反射运行时 buffer，不增加另一套资产 |
| 编解码 | `Engine/Src/Vfx/VfxCodec.cpp`:562–573 JSON backend 默认 `cpu`，`gpu` 被拒绝；776–777 typed validate 拒绝；1206 encoder 硬编码写 `"cpu"`；1386+ schema v1（1399–1401 `supported_backends: ["cpu"]`，1573–1580 `backend` 描述）；`Object()` 严格拒绝未知字段 | 解码、typed validation、encoder 和 schema 四处同时开放经验收的 kernel/module/backend 矩阵及可选 `bounds` 字段；保存 GPU 时真实写 `gpu` |
| 资产 | `Engine/Inc/Vfx/VfxAsset.h`: `VfxAssetDocument`；`Engine/Src/Assets/AssetHandlers.cpp`:3095–3150 `VfxAssetHandler` Load/Save，`DecodeVfxAssetDocument` | 继续 `.alasset`、GUID、Cook 依赖和 Editor CommandManager；shader 从内置 engine asset/artifact 走 |
| 编辑 | `Editor/Src/Editors/VfxAssetEditor.cpp`:584 显示 CPU backend，644 `ReadDescription`，711 `CommitPatch`，726 `Undo`，1438 硬编码字段列表（含 backend，不含 bounds），1723 `Validate`；`VfxAuthoring.cpp`、`AutomationVfxService.cpp` | GPU 模块支持表驱动现有编辑器/Automation，unsupported 显式提示；新增 `bounds` 需同步更新 `VfxAssetEditor` 字段列表与 `VfxAuthoring` |
| CPU simulation | `Engine/Inc/Vfx/VfxSimulator.h`:25–39 固定 1/60s、每 advance≤8 step、max_delta=.25、单 emitter≤65536、effect≤262144、单步 spawn≤4096；`Engine/Src/Vfx/VfxSimulator.cpp`:37–46 `EmitterSeedBase`；650 Step、748 update、801–822 rate/burst 受 `4096` 截断、842 `UpdateParticle`、855–862 仅未丢弃粒子递增 `_spawn_serial`、864 seed、950 出生余步 | 共用时钟及 emission planner；CPU 原 dense/SwapRemove、f64 age、事件不改行为；GPU 自有显存布局 |
| runtime & Scene | `Engine/Src/Vfx/VfxSystem.cpp`:126 Update、143 Reconcile、714/790 `AdvanceEntry`、944 `BuildEntryRenderSnapshots`、977 Reconcile、1082–1087 advance/publish、1225/1230 atomic snapshot；`Scene.cpp`:2238（`PrepareForRender`）与 2261（`LateUpdate`）均执行 `kPostAnimation`；`VfxPreview.cpp` 8 处调用 `PrepareForRender()`；`RenderPipeline.cpp`:319 `UIRenderer::Prepare()` 提交独立 `_scene_owner` 的 `capture_jobs`，378 消费 `capture_jobs`，389 消费 `_cameras` | `Engine/Inc/Vfx/` 保持设备无关；GPU 资源与调度放 `Engine/Inc/Render/Vfx/`；`RenderPipeline` 在 319 后、378 前对 `ActiveScene()` ∪ `capture_jobs._scene_owner` 去重执行 pre-view compute |
| render packet | `Engine/Inc/Render/Vfx/VfxRenderData.h`: `VfxCpuEmitterPacket`；`VfxGpuInstance` 固定 64B（仅 CPU 输出上传 ABI） | 新增 GPU emitter packet（GPU handle、generation、tick、renderer refs、conservative bounds），不伪造 CPU samples |
| drawing | `Engine/Src/Render/Vfx/VfxRenderPass.cpp`:35 `kMaxViewParticles=1'000'000u`（CPU upload 上限）、140–154/525–535 `HasVfxMaterialContract` 强制要求 `g_vfx_instances`(`t10`)/`_VfxBaseInstance` 且拒绝额外 `BoundBuffers()`、279–318 按 view 组实例/可排序、325 构造时急加载 `vfx_particle.alasset`、695–721 merge、760/768 buffer/upload、865/878 Draw；`VfxRenderPass.h`:8 pass order 485；`vfx_particle.hlsl`:273–294 soft depth/pre-exposure；`VfxRenderFeature.cpp`:7–14 camera/非 Forward | 保留 CPU pass 且**不修改 `vfx_particle.hlsl`**；新增独立 lazy 加载的 `vfx_gpu_particle.hlsl` 与 `vfx_gpu_*` pass 名；按 backend 放行 `pool + visible_indices`；GPU indirect 预算独立于 CPU `kMaxViewParticles` |
| RHI & RG | `Engine/Inc/Render/Buffer.h`:52 `kIndirectArguments`（`Buffer.cpp`:85 会自动 OR `kCounter`）；`Buffer.cpp`:356–372 已有 `GPUBuffer::CreateSync(const BufferCreateDesc &, ...)` 且 `!HasCounter()` 可直接无 counter 使用；`CommandBuffer.h`:184–193 `DrawIndexedIndirect` 20B；`FoliageRenderer.cpp`:412–434 indirect UAV、610 显式 `cmd->UavBarrier()`；`RenderGraph.cpp`:129–132 映射状态但 1343/1364 **不自动插 UAV barrier**；`DeviceCaps.h` **当前无 Shader Model 字段**；`Shader.h`:413 `ComputeShader::kCBufferSize=1024u`；`CommandBuffer.cpp`:1318+`Shader.cpp`:2096 每次 `Dispatch` 自动分配独立 upload 切片；`D3DContext.cpp`:3306–3313 `!_bindings._is_ready` 时仅打 WARNING 并跳过 | 优先复用 `BufferCreateDesc`（`EBufferUsage::kIndirect \| kStorage`，`_create_counter=false`，element_size=4）；pass 内显式调 `cmd->UavBarrier()`；M0/M1 补齐 `RHI::DeviceCaps` SM 字段（按 `D3DDeviceCaps.cpp`:25 兼容 `E_INVALIDARG`）；大参数表走 structured buffer 而非 1024B CB；验收必须看 dispatch 计数/capture，不能只看 `Execute()==true` |

## Milestone Index

按顺序推进；当前 milestone 未通过 Gate 不进入下一个。每次会话恢复只需读取 `README.md`、`progress.md` 和当前 milestone 文件。

| Milestone | 文件 | 核心目标 | 当前状态 |
|---|---|---|---|
| M0 | [m0-contract-baseline.md](m0-contract-baseline.md) | 契约、基线、`DeviceCaps` SM 字段、`bounds` 与拒绝矩阵、`VfxGpuAbiSmoke` | Pending |
| M1 | [m1-minimal-gpu-emitter.md](m1-minimal-gpu-emitter.md) | 最小闭环 GPU emitter（Pool、显式计数、`SpawnCompact`、`DrawIndexedIndirect`、双视口与独立 Preview） | Pending |
| M2 | [m2-parity-lifecycle.md](m2-parity-lifecycle.md) | 同资产行为（Local/World、Shape/Curve/Flipbook/Stretch/参数）与完整生命周期/热更/异步统计 | Pending |
| M3 | [m3-rendering-modules.md](m3-rendering-modules.md) | 绘制与模块扩展（Sort、Mesh、Wind、碰撞、Fog opt-in、world-cell 雪原型） | Pending |
| M4 | [m4-optimization-portable.md](m4-optimization-portable.md) | Nsight 驱动优化与 Backend 可移植性（DX12/Vulkan） | Pending |
| M5 | [m5-optional-advanced.md](m5-optional-advanced.md) | 可选高级能力（GPU 事件/Child、Seek/Prewarm、Trail/Data Interface/图编译） | Pending |

进度与决策记录见 [progress.md](progress.md)。

## References

- [Epic Niagara scalability & best practices](https://dev.epicgames.com/documentation/unreal-engine/scalability-and-best-practices-for-niagara)
- [Epic Niagara GPU Sprite Effect](https://dev.epicgames.com/documentation/en-us/unreal-engine/how-to-create-a-gpu-sprite-effect-in-niagara-for-unreal-engine)
- [Microsoft Indirect Drawing](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing) / [ExecuteIndirect](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-executeindirect)
- [Khronos vkCmdDrawIndexedIndirect](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdDrawIndexedIndirect.html) / [Synchronization Examples](https://docs.vulkan.org/guide/latest/synchronization_examples.html)
- [Epic distance-field particle collision](https://dev.epicgames.com/documentation/en-us/unreal-engine/using-particle-collision-mode-for-distance-fields?application_version=4.27)
