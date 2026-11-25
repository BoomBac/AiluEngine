# M1 — 清理旧 Pipeline / 修复确定性缺陷 / RenderGraph 单一路径

## Purpose

先拆掉已经退出主流程的历史对象系统与传统 Render 路径，让后续阶段只面对一套有效架构；在不引入新大规模数据抽象的前提下，修复与新路径相关的确定性错误。

## Scope

- 删除 `RenderPipeline` 内旧 FramePacket / RenderObject / VisibilityObject / ViewEntity 路径及全部残留调用。
- 移除正常 Camera Rendering 的非 RenderGraph 模式；其所有受影响调用者直接迁移。
- 补齐 Primitive LayerMask；修复视锥剔除、ShadowCull 与 ViewMask 过滤的一致语义。
- 为仍在使用的所有 `RenderingData` 数值/指针字段建立确定性初始化（临时方案，M3 替换）。
- 在 Graph Pass 收集时遵循 Active 状态；检查 Graph 资源构建错误是否正确报告。
- 建立不可跳过的最小画面、日志和构建基线。

## Non-goals

- 不在 M1 切换全部 Feature/Pass 的参数类型；不引入全新的 Frame/View Context（属于 M3）。
- 不在 M1 改写 Probe 的 Render 时序与 static TaskPass（属于 M4）；不能为了清除旧 Execute API 提前改变 Probe 工作链。
- 不更改最终输出色彩空间、GI 算法或无关 Shader。

## Architecture Constraints

- M1 完成后，不再存在完整可运行的 Old Pipeline；禁止 `#if`、deprecated wrapper 或新增替代旧队列。
- 严格保持 RenderGraph 主路径行为，旧非 Graph 模式直接从 UI/配置/Renderer 删除，修改对应调用方。
- LayerMask 来源使用现有 `ECS::TagComponent::_layer_mask`，不是 Collider 的 `_layer/_mask`；确保缺少 Tag 时采取明确、可验证的默认规则（建议 default 1u，与现有 Tag 默认一致），且不能隐式读取不存在的 Tag。
- LayerMask 语义为 `(primitive_layer_mask & camera_layer_mask) != 0`；自定义 VP 只绕开 Frustum 而不能绕开 LayerMask。
- Shadow View 的 Layer 规则应明确：阴影剔除是否按 light/shadow-caster layer 或原始 Camera mask，需和现有阴影语义核对并写测试；不得直接复制主 Camera Cull 导致合理阴影消失。

## Baseline

- `Engine/Inc/Render/RenderPipeline.h`：旧 4 类、`_frame_packets`、`_render_objs/_visiblity_objs` 等仍在。
- `Engine/Src/Render/RenderPipeline.cpp`：`ProcessPendingRenderObjects()` 在 `Setup()` 中注释；`OnAddRenderObject()` 还往旧队列添加。
- `Engine/Src/Scene/Scene.cpp` 第 118–120 行附近注册旧 AddRenderObject 回调。
- `Engine/Inc/Scene/Component.h`：`ECS::TagComponent::_layer_mask = 1u` 是现存实体层字段。
- `Engine/Inc/Render/RenderingData.h`：`ScenePrimitive` 当前没有 layer 字段；`RenderingData` 部分成员未初始化。
- `Engine/Src/Render/Renderer.cpp`：`Cull()` 只按 bounds/material 过滤；`RecordViewGraph()` 不检查 Active；旧 `DoRender/PrepareViewTargets` 双渲染分支仍在。

## Target Outcome

`RenderPipeline` 不再维护额外的 RenderObject 缓存；一个 Camera 的 Scene GPU Pass 必走 RenderGraph；不同 Layer 的 Primitive 可被 View 正确过滤；主视图首次执行分辨率状态稳定。

## Relevant Files

- `Engine/Inc/Render/RenderPipeline.h`, `Engine/Src/Render/RenderPipeline.cpp`
- `Engine/Src/Scene/Scene.cpp`, `Engine/Inc/Scene/Component.h`
- `Engine/Inc/Render/RenderingData.h`, `Engine/Src/Render/SceneRenderPreparation.cpp`
- `Engine/Src/Render/Renderer.cpp`, `Engine/Inc/Render/Renderer.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`; `Editor/Src/Widgets/EditorLayer.cpp` 等 Graph 模式调用点

## Milestones

M1 是总计划的第一个可独立验收阶段；内部顺序如下，不再细分跨阶段任务。

### 实施顺序

1. **记录基线**：使用当前可成功构建的项目配置（记录编译器、宏、启动场景），后台启动 Editor 并用 `ailu-render-frame-validation` 抓取默认 Scene、2 摄像机、不同分辨率、ScenePreview、Probe、Debug Snapshot。按 progress.md 的 D007 不采集 Player 图像基线或验收。标注哪些场景当前不存在，临时搭建最小 Case。
2. **删除旧模型**：从 `RenderPipeline.h/.cpp` 移除 `RenderObject/VisibilityObject/RenderNode/ViewEntity/FramePacket`，以及它们的相关成员、`UpdateRenderObject`、`UpdateVisibilityObject`、`OnRenderObjectSubmeshCountChanged`、`ProcessPendingRenderObjects`、`CollectViews/CullView`、`GetRenderObject`、`OnAddRenderObject`。移除 `Setup()/FrameCleanup` 中 `_cur_frame_packet` 的操作。
3. **删除旧事件注册**：从 `Scene.cpp` 移除 2 处已无消费者的 `RegisterOnComponentAdd<StaticMeshComponent/CSkeletonMesh>`；保持当前 `SceneRenderPreparation` 从 ECS 构造 Primitive 的唯一有效路径。
4. **RenderGraph-only**：删除 `_is_use_render_graph`，删除 `PrepareViewTargets` 中 TempRT 分支、`DoRender` 的旧 `Execute/BeginPass/EndPass` 链、2D/Cubemap 回退 Blit。保留真正有消费者的 RHI/外部 UI 命令，但不把它伪装成 Camera fallback；同步移除 Editor 对该开关的注释/可访问性。保证每次构图 → Execute → EndFrame 成对发生，失败路径同样清理。
5. **统一剔除 Layer**：从 `TagComponent` 填充 `ScenePrimitive::_layer_mask`，在 `Renderer::Cull` 先判断 Layer，再判断 bounds/material。调整 Primitive 聚合构造初始化；增补 Camera/ShadowCull 与 CustomVP 用例，验证默认层与任意位组合。
6. **初始化/重置**：将 `RenderingData` 的 scalar/指针/Handle 字段全部设置显式初值；首次尺寸变更改用有意义的前一尺寸状态，并避免“上一个 Camera 的尺寸”决定当前 Camera 的 `_is_res_changed`（短期按 Camera RuntimeId 维护尺寸状态，M3 收口为 ViewState）。不要仅 `memset` 整个非平凡类型。
7. **Pass 启用状态**：在 `RecordViewGraph()` 之前筛掉非活动 RenderPass（当前 Vector 内既有固有 Pass，又有 Feature 插入）；注意 Feature 在构图前后动态变更的线程约束。不要用空 Pass 冒充禁用。
8. **清理引用**：全仓检索历史符号、Graph Off 分支，直接修复编译引用，禁止添加兼容 API。运行基本场景和 Regression。

## Current Milestone

M1：实现、编译、合成 GPU 验收和 Editor-only 部分图像验收已完成；透明材质场景与 RenderGraph Debug 面板图像仍未验收。用户于 2026-11-24 明确放行进入 M2；M1 阶段结论记为 USER_RELEASED，不把缺项改成 PASS。

## Progress

- [x] 改动后 Editor 输出与 RenderGraph 抓帧（2026-11-24）；改动前图像基线缺失，按 D007 不补 Player 图像
- [x] Old Pipeline 类型和回调全部删除
- [x] RenderGraph-only，旧 Camera 回退删除
- [x] LayerMask、RenderingData 默认值与按 Camera RuntimeId 的分辨率状态修复
- [x] Engine + Editor + Player 编译；TAA 与 Motion Vector acceptance targets 编译
- [x] 合成 GPU fixture：Deferred/Probe Graph、Feature Active、LayerMask、ShadowCaster、Custom VP、异分辨率相机验收
- [ ] Editor-only 视觉门完整：透明材质场景与 RenderGraph Debug 面板画面仍缺；Player 图像不属于验收范围

## Decision Log

- 不把旧数据迁移到新容器：新 ScenePrimitive 已是有效路径。
- 不保留“无 Graph”实验选项：后续接口只维护一个正常路径。
- 普通 View 按 `(primitive_layer_mask & camera_layer_mask) != 0` 过滤；Shadow View 使用 `ShadowSystem` 已设置的 `ShadowCaster` layer mask。实际场景需确认需要投影的实体被放到该层。

## Surprises & Discoveries

- 若 `TagComponent` LayerMask 在其他渲染子系统被解释为**层编号**而不是 bitmask，需在本阶段统一转换并记录迁移语义；不得半数调用方使用 layer index。
- 若 `ERenderLayer::kSkyBox` 仍承担天空盒可见性开关，明确天空盒不属于普通 ScenePrimitive 的模型层过滤，它由 `Camera::_is_render_sky_box` 等 View Flag 控制。
- Tag 编辑器将 `_layer_mask` 保存为单个 layer bit；M1 从 Tag 读取该值，缺少 Tag 时按默认值 `1u` 处理。
- Graph 编译/资源准备失败会写入 Debug Snapshot 的 `_execution_status` 并有对应错误日志；尚未运行错误注入或实际 Editor Graph 验证。
- checkout 没有用户的实际 Editor 项目；通过工程空模板建立了隔离 GPU fixture 并完成合成场景运行。
- 2026-11-24 后台 Editor 图像验收：使用 `F:\AiluEngine\AiluTestProj\rg_acceptance.ailuproject`。`02_RedFloor_WhiteWall` 的 `FinalBlit`（832x448，4 帧，engine frame 830–833）、`DeferredLightingPass`（3 帧，2394–2396）、`ToneMapping`（3 帧，3453–3455）和 MainWindowUI（1396x856，1 帧）捕获完成；随后 `03_Shadow_Blocker` 的 `FinalBlit`（3 帧，1175–1177）与主窗口截图完成。最终图像能看到天空和 blocker 投影；ToneMapping 输出可正常捕获。
- 限制：两个场景都没有透明绘制，`TransparentPass` 未出现（300 帧超时）；`ShadowCastPass` 深度纹理无法由当前 PNG 抓帧路径读取（`GetCopyableFootprints failed`），阴影由最终颜色图确认；主窗口没有打开 RenderGraph Debug 面板。AiluTestProj 是 GPU fixture，不等同用户实际工程。没有改动前画面，按用户要求不做 Player 图像验收。

## Validation

### 必须通过

- [x] 现有 Engine、Editor 和 Player 目标编译通过；无旧接口导致的编译错误。
- [x] 在合成 GPU fixture 启动并渲染 `Deferred`、Probe 与 Path Tracing；Graph 执行和 EndFrame 无 D3D12 错误。
- [x] 合成 Mesh：Camera Mask=0 隐藏；Mask=1/2 匹配；位组合正确；对应 ShadowCaster layer 进入 shadow cull。
- [x] CustomVP 下仍应用 LayerMask。
- [x] 连续交替 320x180/640x360 Camera；首用与后续尺寸变更标记符合各自 Camera 历史，1280x720 重置只影响对应 Camera。
- [x] Editor 正常输出的天空与阴影可见；ToneMapping 和 DeferredLightingPass 图像完成抓帧，帧号连续；禁用 Feature 的 Pass 过滤由既有 M1 runtime case 覆盖。
- [ ] Editor-only 图像门的透明材质场景与 RenderGraph Debug 面板视觉检查尚缺。不得把缺失 Pass 或未打开的面板报告成通过。
- [x] `rg 'RenderObject|VisibilityObject|ViewEntity|FramePacket|_is_use_render_graph|OnAddRenderObject'` 不再找到活跃旧 Pipeline 模型或 Graph 开关引用（ECS 泛型 `ViewEntity` 等同名符号除外）。

构建与运行记录（2026-11-20）：源码改动前后的 `build-debug` 通过；Player、TaaGpuAcceptance、MotionVectorGpuAcceptance targets 编译通过。`TaaGpuAcceptance --feature-policy` exit 0 / D3D12 errors 0；Motion Vector `rg_first` capture 完成（320x180，engine frame 89）；LayerMask/Shadow/CustomVP 10 cases 与按 Camera RuntimeId 的分辨率 6 cases 均 exit 0 / D3D12 errors 0。产物位于 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M1_20261120`。此记录不含 Player 图像验收。

Editor 图像证据（2026-11-24）：`F:\AiluEngine\TestArtifacts\RenderArchitecture_M1_20261124`，包含 Editor 后台进程与日志、每组 `capture.json`、PNG 和主窗口截图；`shadow_scene_state.json` 保存 `03_Shadow_Blocker` 的场景/相机/Feature 状态。`TransparentPass` 抓帧失败是场景没有该 Pass；`ShadowCastPass` 深度 PNG 抓帧因 DX12 footprint 读取失败，但 `03_Shadow_Blocker` 的 FinalBlit 可见投影。AssetBrowser 对该 fixture 中若干无关 `.alasset` 产生加载错误；所捕获的场景与 RenderGraph Pass 正常完成。

### 失败处理

只有复现并修复后才能勾选通过；不要通过保留旧路径临时降级。允许调整当前 Milestone 内实现，但不得跳到 M2。

## Known Follow-ups

此阶段仍暂时沿用大 `RenderingData` 和 `SubmitTaskPass`，都必须在后续阶段删除；这不是长期兼容承诺。

## Outcomes

实现、编译、合成 GPU 验收和 Editor-only 天空/阴影/后处理图像检查完成；透明场景与 RenderGraph Debug 面板图像仍未验收。用户明确放行 M2；本阶段结论为 USER_RELEASED，验收证据仍为 Partial。

## Resume Protocol

按 `README.md → progress.md → 本文 → 当前实际源码` 恢复。若 M1 未验收，不读取 M2 实施细节。
