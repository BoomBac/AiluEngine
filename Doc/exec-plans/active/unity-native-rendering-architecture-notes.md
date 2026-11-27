# Unity 原生渲染架构对 AiluEngine 的启发

设计参考 · 2026-11-27 · 基于两个本地工作区的源码静态分析

Unity 对 AiluEngine 最有参考价值的两个设计，是让稳定的场景数据跨帧复用，以及把绘制选择和排序交给使用它们的 Pass。Ailu 已有按场景准备数据、按视图剔除、通过 RenderFeature 组织 Pass、由 RenderGraph 管理资源依赖的主线。在现有结构里，最值得观察的是三个问题。静态场景每帧重复准备了多少数据？同一批对象经历了几次排序？相邻 Draw 为什么无法合批？

## 一帧中的职责划分

Unity 源码取自本地 `F:\2022.3.61f1_2D_name_UE\SourceCode`。以下沿 Built-in 和 SRP 的 native 入口分析。该分支在 `RenderManager::RenderCameras` 中另有 UECompat 接管分支。下表列出的是 Unity 原生路径，文末给出 Unity 源码位置。

| 职责 | Unity 2022.3 原生实现 | AiluEngine 当前实现 |
| --- | --- | --- |
| 场景准备 | `RendererScene` 管理注册的 Renderer，以对应下标维护节点、AABB 和可见性标志。`RendererUpdateManager` 按 Renderer 类型消费 Transform 变化，调度包围盒更新。 | `SceneRenderPreparation` 从 ECS 提取材质、几何、灯光等数据。`Renderer` 按场景与帧号复用准备结果，同一场景的多个相机可以共享。 |
| 视图剔除 | Built-in 的 `Camera::CustomCull` 与 SRP 的 native culling 都会更新 Renderer 数据并进入 `CullScene`。普通可见对象、灯光、探针和阴影投射体有各自的数据与依赖。 | `Renderer::Cull` 检查层掩码、视锥和材质，按 render queue 生成视图结果。阴影视图使用自己的相机和可见性结果。 |
| 绘制选择与排序 | Built-in Forward 分别处理不透明与透明对象。SRP 的 native 侧把剔除结果、绘制设置与过滤设置组合为 `RendererList`，随后准备列表并按记录顺序执行。 | Pass 消费视图剔除结果。Deferred Geometry 会重新生成按绘制状态排序的列表，Forward 透明 mesh 则直接沿用剔除阶段给出的顺序。 |
| 设备执行与资源生命周期 | `GfxDevice` 创建阶段依据线程模式选择直接使用真实设备，或通过 client/worker 转发。上层绘制语义可以共用。 | RenderGraph 编译资源使用关系并执行命令，DX12 侧已有 command worker、GPU fence 和资源回收。帧资源有多个轮换槽位。 |

Ailu 源码入口见 [RenderPipeline](../../../Engine/Src/Render/RenderPipeline.cpp#L138)、[Renderer](../../../Engine/Src/Render/Renderer.cpp#L528)、[RenderGraph](../../../Engine/Src/Render/RenderGraph/RenderGraph.cpp#L786) 和 [DX12 command worker](../../../Engine/Src/RHI/DX12/D3DContext.cpp#L518)。

## 场景数据的有效期

Unity 的 `RendererScene` 使相机可以直接读取已登记的节点和包围盒。`RendererUpdateManager::UpdateAll` 先按类型检查是否可能有变化，有更新需求才准备对应的 bounds job。这个设计值得借鉴的地方在于，场景数据可以按自身的变化频率更新。相机每帧剔除，并不要求每帧重新生产它读取的全部数据。

Ailu 已经共享同一帧的场景提取结果。进入新一帧后，`BuildScenePrimitives` 会清空数组，重新遍历静态和骨骼组件，计算逆矩阵、按 submesh 展开记录、解析几何绑定，再把整份 primitive 数组交给 `SetData`。`PrepareMaterial` 也会遍历两类组件，在本轮按材质去重后调用 `FillMaterialData`，最后把整张材质表交给 `SetData`。因此即使只有相机移动，这两条路径仍有工作量随场景规模增长。[Primitive 构建](../../../Engine/Src/Render/SceneRenderPreparation.cpp#L74) · [材质表准备](../../../Engine/Src/Render/SceneRenderPreparation.cpp#L604)

**材质表是较小的切入点。** 现有 LUT 已把材质映射到 CPU 缓存中的槽位，材质也有属性和绘制状态版本。缓存的失效条件需要覆盖打包函数实际读取的输入，例如透明模式、纹理重载后的 bindless 索引和 sampler 变化。CPU 条目是否需要重算，与当前帧槽的 GPU 缓冲是否收到最新内容，是两个独立判断。即使 CPU 条目没有变化，刚创建或尚未同步的帧槽也需要取得最新数据。[材质版本](../../../Engine/Inc/Render/Material.h#L279) · [打包读取项](../../../Engine/Src/Render/SceneRenderPreparation.cpp#L515) · [每个帧槽的材质缓冲](../../../Engine/Src/Render/FrameResource.cpp#L115)

固定场景、只移动相机，是区分这两类成本的简单样本。可以分别观察预热后每帧的 `FillMaterialData` 调用数、传给材质表 `SetData` 的字节数，以及 `RenderPrepare.Material` 的 CPU 时间。其中字节数描述上层提交的数据量，实际 GPU 传输量还取决于后端实现。

## 可见性与绘制顺序

Unity 原生 SRP 的 `RendererList` 展示了一个适合 Ailu 的接口边界。同一份剔除结果可以供多个绘制步骤使用，各步骤独立决定过滤条件、Shader Pass 和排序规则。阴影仍需保留光源视图自己的投射体集合，例如屏幕外的物体也可能向屏幕内投影。[Unity 2022.3 DrawRenderers 文档](https://docs.unity3d.com/2022.3/Documentation/ScriptReference/Rendering.ScriptableRenderContext.DrawRenderers.html)

Ailu 的 `CullResult` 以队列为键，每条可见记录携带 primitive 索引、距离、mesh、材质、顶点缓冲和索引缓冲等数据。`Renderer::Cull` 已按距离排序，Deferred Geometry 随后从同一批不透明对象生成 `QueuedDrawItem`，再按深度桶和绘制状态排序。这里可以直接定位到两次排序。Forward 透明 mesh 则按原队列顺序逐项绘制，对第一次排序有真实依赖。[可见记录结构](../../../Engine/Inc/Render/RenderingData.h#L101) · [剔除排序](../../../Engine/Src/Render/Renderer.cpp#L909) · [Deferred Geometry 收集](../../../Engine/Src/Render/Features/CommonPasses.cpp#L829) · [提交排序](../../../Engine/Src/Render/Features/CommonPasses.cpp#L143) · [Forward 透明绘制](../../../Engine/Src/Render/Features/CommonPasses.cpp#L515)

可以从 Deferred Geometry 考察“轻量可见索引 + Pass 自有排序”。视图提供可访问本帧 primitive 数据的索引，Pass 生成最终排序键。这样既有机会减少每视图复制，也能消除这条不透明路径对预排序的依赖。透明路径应显式保留从远到近的绘制语义，合批也要服从该顺序。

正交相机提供了一个可观察的例子。Ailu 的通用 mesh 路径使用物体中心到相机的欧氏距离。Unity native SRP 支持按投影选择距离度量，正交视图使用沿观察方向的深度。对于投影重叠、中心横向错开的两个透明面，相机横移可能交换欧氏距离的先后，沿观察方向的前后关系却保持稳定。这个场景适合判断透明排序策略是否符合预期。

## 解释相邻 Draw 的断批原因

Unity Built-in Forward 在比较相邻绘制时保留 `BatchBreakCause`。附加灯光 Pass、渲染状态变化、对象不满足组批条件等情况，可以追溯到结束当前批次的判断。对内容开发者来说，“相同网格因为材质状态不同而拆批”比单独看到批次数更容易定位问题。

Ailu 已有排序项、比较次数、材质提交缓存命中和实例批次等统计。当 state bucket 不同、禁止实例化或要求保序时，当前组批循环会结束这一批。在 profiling 或帧捕获模式下记录第一个断批原因，并在 bucket 不同时继续区分 pipeline、材质、几何或 stencil，即可复用现有统计面板，使异常批次数能够回溯到具体条件。这个设计可以独立于场景缓存和绘制列表变化使用。[Ailu 组批循环](../../../Engine/Src/Render/Features/CommonPasses.cpp#L207) · [Render Submission Stats 面板](../../../Editor/Src/Widgets/EditorLayer.cpp#L2702)

## 任务依赖与等待位置

Ailu 的普通视图和阴影视图已经可以分发剔除 job。`DispatchViewCulls` 等待本组 job 后，蒙皮准备会消费可见对象，随后刷新顶点缓冲引用。Unity 的 `CullResults` 分别表达场景剔除、灯光、探针与节点准备的就绪状态，展示了更细的依赖表达方式。是否值得细分，取决于多相机场景中这个等待点的实测耗时，以及等待期间还有多少互不依赖的工作。这里涉及 CPU job 的完成时机，GPU 资源退休仍由相应 fence 约束。[Ailu 视图剔除与消费者](../../../Engine/Src/Render/Renderer.cpp#L605) · [阴影视图剔除](../../../Engine/Src/Render/Renderer.cpp#L888)

## Unity 源码索引

下列路径均相对于前述 Unity `SourceCode`。行号对应本次读取的工作区版本，后续可用符号名重新定位。

| 主题 | 文件与符号 |
| --- | --- |
| 相机与管线分派 | `Runtime/Camera/RenderManager.cpp:406`，`RenderManager::RenderCameras` |
| 场景注册与增量更新 | `Runtime/Camera/RendererScene.h:45`，`AddRenderer` 等注册接口，`Runtime/Graphics/RendererUpdateManager.cpp:106`，`RendererUpdateManager::UpdateAll` |
| Built-in 与 SRP 剔除 | `Runtime/Camera/Camera.cpp:1618` 和 `Runtime/Graphics/ScriptableRenderLoop/ScriptableCulling.cpp:399`，两条路径更新 Renderer 数据后进入 `CullScene` |
| 阴影投射体与任务依赖 | `Runtime/Camera/CullResults.h:92`，`visibleShadowCasters`，同文件第 191 行起为场景、灯光等任务的 fence |
| Built-in 绘制排序与断批 | `Runtime/Camera/RenderLoops/ForwardShaderRenderLoop.cpp:274`，`RenderObjectSorter`，同文件第 640 行起判断 `BatchBreakCause` |
| SRP 绘制列表与排序 | `Runtime/Graphics/ScriptableRenderLoop/ScriptableRenderContext.cpp:1828`，`CreateRendererList`，`Runtime/Graphics/ScriptableRenderLoop/ScriptableDrawRenderers.cpp:1022`，按投影选择排序距离 |
| 设备线程模式 | `Runtime/GfxDevice/threaded/GfxDeviceClient.cpp:100`，`CreateClientGfxDevice` |

以上结构、字段和调用关系来自源码静态对照。性能收益、等待占比及正交透明场景的实际画面均未进行运行时测量。
