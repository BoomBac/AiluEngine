# M4 — Capture / TaskPass / Cubemap / Game HUD / 输出提交收口

## Purpose

把 Scene Renderer 之外仍在提交 GPU 工作的入口整合成可追踪、生命周期正确的调用协议；尤其解决 Probe 直接重入 Renderer、静态 TaskPass 绕过 Graph、Cubemap 多次 DoRender、UI 与 Capture 同帧提交顺序等问题。

## Scope

- 新的 `RenderViewRequest` + 明确的 CaptureJob/Completion 协议，覆盖 Camera、EditorPreview、ReflectionProbe、StaticDiffuseProbe、CubemapFace、Offscreen。
- 替换 `RenderSystem` 对 `renderer->Render()` 和 `SubmitTaskPass` 的直接调用；保证 SH Projection/Readback 与 Cubemap 渲染之间 GPU 顺序可验证。
- 去除静态 `_p_task_render_passes`；所有 Scene 相关 TaskPass 走 Graph，完成后删除旧绘制语义 `RenderPass::Execute/BeginPass/EndPass`。
- 移除 `Vector<Scope<Renderer>> _renderers` 和 `_renderers[0]` 结构；统一唯一 Renderer 的所有权/访问方式，并直接更新 Engine/Editor/Automation 调用点。
- Scene 输出、GameHUD、Window/Offscreen、Native Editor Overlay 的生产与消费顺序明确；控制显示纹理缓存和调试 API。

## Non-goals

- 不将所有原生 Window UI、ImGui 或 OS 级 Present 强行放入同一个 RG Graph。
- 不改变静态漫反射探针的 SH 算法、增加烘焙 Bounce 次数或修改输出资产格式。
- 不重写 ImageCaptureService 的文件格式/图片编码，仅接管 GPU 源、时序与可用性。
- 不实现多 Renderer、多设备、异步 Compute 或多队列 GPU 调度。

## Architecture Constraints

### Request 和渲染时序

- 所有 View Request 有明确 ViewId、Purpose、Camera/View **值快照**、输出 `Ref<RenderTexture>`、目标 Subresource、FeatureFlags、SceneIdentity、提交序号。
- 绝对不把 `RenderSystem` 中临时 `Camera camera;` 或 `Camera::GetCubemapGenCamera` 的地址放进延迟队列；若 Camera 资源无法复制，构造专用 `CameraRenderSnapshot`（矩阵、ViewPos、Projection、Jitter、View Flags、Target Ref）。
- 同帧 Scene 主相机、Preview 与 Capture 的顺序必须显式；Capture 结果和后继工作以 GPU 资源依赖连接，不能依赖 CPU `renderer->Render()` 返回便认定 GPU 已执行。
- 允许每 View 有独立 RenderGraph，但多个 Graph/CommandBuffer 的提交顺序和 Fence 依赖必须明确保证：Cubemap Face0..5 完成 → SH Project → Readback；同一资源跨 Graph 切换状态须有显式同步/状态跟踪。
- Probe Shadow 更新共享资源时，必须确保 6 个 Face 所需的 Shadow 数据一致、只安排一次必要的 ShadowSet 录制；若选择共享 ShadowSet，必须覆盖整个 Cubemap Capture 生命周期。
- Scene、Camera 和 Output 的生存期都覆盖其 GPU 工作提交；取消的 Bake 不能向新 Scene/新 Probe 写入旧 Readback。

### 非 Scene 命令的边界

- 场景效果、Scene Debug 绘制、GPU 计算后处理、Probe Project/Readback等一切可声明 GPU 资源读写的工作，**优先统一进入 RenderGraph**。
- Swapchain Present、平台窗口 UI、ImGui 等可保留显式后 Graph 提交；必须有单一调度点确保 `GameOutput → Native UI/Present` 顺序和资源转换，不允许暗中让另一个线程在消费尚未提交的输出。
- `GameViewOutput`/`Presentation` 缓存必须按稳定 ViewId + 规格复用或有限期淘汰；禁止依尺寸组合无限增长。

## Baseline

- `Engine/Src/Scene/RenderSystem.cpp`：反射探针第 140 行附近 `SubmitTaskPass` → `renderer->Render`；静态探针第 346 行附近 `renderer->Render` 后立即 `StaticDiffuseProbeProjector::Execute/ReadbackBuffer`。
- `Engine/Src/Render/Renderer.cpp`：Cubemap `for face=1..6` 内生成临时 Camera；`Render()` 末尾遍历静态 `_p_task_render_passes` 且直接调用 BeginPass + Execute；`DoRender` 为 Scene Graph 添加 FinalBlit/PreparePresentation。
- `Engine/Src/Render/RenderPipeline.cpp`：每帧主 Camera + Preview 准备；`Render()` 先渲染 Camera，再手动 Composite GameUI，再录制窗口 UI/窗口捕获；存在 UI 并行录制分支。
- `Engine/Inc/Render/RenderPipeline.h`：`Vector<Scope<Renderer>> _renderers`；`EnsureGameViewOutput` 管理的缓存按尺寸累计。
- `Editor/Src/Widgets/RenderView.cpp` 使用 `SubmitTaskPass`；RenderGraphTextureWindow/EditorLayer 直接查 Renderer Graph/Debug API。
- `Engine/Src/RHI/DX12/D3DContext.cpp` 调用 Pipeline FrameCleanup，原有线程/FrameResource Slot 时机需保留。

## Target Outcome

- Pipeline 统一收集/调度正式 View + Probe/Capture + Editor View；Renderer 只提供 `RenderView` 与输出结果，不对外暴露可重入直接 `Render()`。
- Capture 六面 → 各自 FinalBlit → 必要的滤波/SH Projection → GPU Readback 的顺序可从调度与 Graph Debug 追踪。
- 没有静态 TaskPass 队列，也没有只调用 `BeginPass/Execute` 的遗漏路径。
- GameView/Player 输出组合依赖明确，Editor Preview/Pick、Window Capture 与 Offscreen 输出正确。

## Relevant Files

- `Engine/Src/Scene/RenderSystem.cpp`, `Engine/Src/Render/Renderer.cpp/.h`
- `Engine/Src/Render/RenderPipeline.cpp`, `Engine/Inc/Render/RenderPipeline.h`
- `Engine/Inc/Render/Features/RenderFeature.h`, `Engine/Src/Render/Features/CommonPasses.cpp` 等 TaskPass 实现
- `Engine/Src/Render/ImageCapture/*`, `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Editor/Src/Widgets/RenderView.cpp`, `Editor/Src/Widgets/EditorLayer.cpp`, `Editor/Src/Widgets/RenderGraphTextureWindow.cpp`
- `Editor/Src/Automation/AutomationCaptureService.cpp`, `Editor/Src/Automation/ViewCaptureService.cpp`
- `Engine/Src/Framework/Common/Application.cpp`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Engine/Src/UI/UIRenderer.cpp`

## Milestones

### 实施顺序

1. **列出所有 GPU 提交入口**：搜索 `ExecuteCommandBuffer`、`SubmitTaskPass`、`GetRenderGraph()`、Renderer `Render()`、`BeginPass/Execute/EndPass`，按 Scene Graph / Capture Work / UI Present / Resource Upload 分类。列明 CPU 线程、GPU Queue、资源读写/提交顺序。未列清前不要直接大规模重排。
2. **引入稳定请求**：定义 `RenderViewRequest`，由 Pipeline 唯一收集并处理。Camera/Preview/Offscreen/Probe/Cubemap 使用统一字段；临时 Camera 立即转换为值快照，输出资源持有强引用。对同帧请求的 SceneId/FrameId/ViewId 做日志，可在 Debug Snapshot 中查看。
3. **收敛主 View 调度**：`RenderPipeline::Render()` 负责 ViewRequest 收集、SceneFrame Prepare、View 顺序/依赖、输出结果集合。唯一 Renderer 使用 `Scope<Renderer>`；`GetRenderer(index)` 等假多实例 API 直接删除并迁移。
4. **Cubemap 捕获正式建模**：由 CaptureRequest 产生 6 个 `CubemapFaceView`；每 Face 使用独立 ViewConstants、合法目标 Subresource、Depth/Color，复用允许共享的 Scene/Shadow 前置结果。不要直接让旧 `DoRender` 被循环重入；改为显式多 View 调用。
5. **ReflectionProbe / TaskPass**：将原 `comp._pass` 的 Filter/Prefilter 逻辑接在 6 面完成之后，注册入 Graph 或显式依赖任务。删除 `_p_task_render_passes/SubmitTaskPass/RemoveTaskPass`，同步迁移 Editor `RenderView.cpp` 相关入口。
6. **StaticDiffuseProbe**：将 Cubemap 六面与 `SH Project/Readback` 合并在一个 CaptureJob 的 GPU 依赖链或受控的跨 Graph sequence 中；确保 Projection 执行不会早于六面最后一次写入。Readback callback 的 bake_data/scene/probe 版本标识必须校验，以防 Scene 切换和重启烘焙后的迟到回调写旧数据。当前多遍烘焙的 readback/下一遍推进逻辑仍要成功。
7. **输出与 HUD**：将 GameHUD 合成作为输出目标的显式 Pass/Stage，明确 HDR/Linear → LDR/sRGB 编码策略与 LoadAction。Native UI/Window Present 可以保持 Graph 外提交，但 Frame 调度必须等待先前 GameOutput 录制/提交完成，并使用显式 State/Barrier 合约。维护 Preview Dirty、Offscreen、WindowCapture 的特殊要求。
8. **Debug 封装**：Editor 不再写 `GetRenderGraph()._is_debug`，改为 `SetRenderGraphDebugEnabled` 等有界 API；Snapshot/TexturePreview 使用稳定 ViewId；尽量复用现有 Renderer Debug 方法与 FrameDebugger，不增加第二份 Snapshot 管理器。
9. **删除旧 Pass 执行语义**：仅当全仓不存在依赖时删除传统 `RenderPass::Execute/BeginPass/EndPass`（或将极少数非 Scene 任务改为独立名义清晰的 GPU Command，而非隐藏在 RenderPass 中）。更新所有 Build/Editor/Automation。

### 需要特别守住的顺序

```text
SceneFrame Prepared
  -> Cubemap Face 0,1,2,3,4,5 写目标子资源
  -> Probe Prefilter / StaticDiffuse SH Project 读取完整 Cubemap
  -> Readback 任务提交 / GPU Fence
  -> CPU Readback Callback（校验 bake token 与 scene identity）
```

只有 CPU 调用次序，不等于完成 GPU 依赖；测试必须观察 GPU 资源顺序、Barriers/Fences。

## Current Milestone

**M4 Accepted（2026-11-24）**。最终默认 Debug/Player/PNG/Editor 显示 capture 修复构建与本阶段验收已通过，完整证据见 Validation。M1/M3 USER_RELEASED 保持；下一阶段 **M5 Not started**，本轮不启动。

## Progress

- [x] GPU 提交点完整清单（源码；运行验收见 Validation）
- [x] 稳定 RenderViewRequest + CaptureJob（源码；运行验收见 Validation）
- [x] Cubemap/ReflectionProbe/StaticDiffuseProbe 迁移（源码；运行验收见 Validation）
- [x] TaskPass 和 Renderer 直接重入路径移除（源码；运行验收见 Validation）
- [x] GameHUD/Window/Offscreen 资源依赖与输出一致（源码；运行验收见 Validation）
- [x] Editor/Automation/Debug 全部调用方迁移（源码；运行验收见 Validation）
- [x] Feature 160 帧、Layer 10、Resolution 6、TAA RG 原 analyzer、Capture GBV、Buffer/RG/Sky 与 GameUI 非图像回归已有 PASS 证据
- [x] 最新默认/验收目标构建与 8-capture 生产回归（含 first Clear、保存失败、DB/handle 发布）
- [x] 当前 Editor Final/Lighting/ToneMapping 对照与 Window/Scene/GameView PNG transport
- [x] Shader 实例集合注册/销毁/keyword 遍历同步修复、默认/目标构建及 Picking 63 帧自然退出复验
- [x] Editor Offscreen 61 帧、无 window/swapchain/present 的实际 FinalBlit PNG 与目视验收
- [x] Editor Play HUD source 强引用修复与长帧 Play/Stop、800×450 原生尺寸 HUD 图像路径；PNG transfer CPU 40 checks
- [x] 最终 clean / Player-PNG / display capture 构建，真实几何背景 HUD 5000 帧自然退出、Offscreen 最终 73 帧与 VolumePreview 数值/生命周期验收

## Decision Log

- Capture 在 Scene RenderData phase 收集，在 Pipeline 本帧 Setup 后执行；旧入口会借用上一帧 FrameResource。
- Camera 快照有独立 Object 注册身份，但保留逻辑 RuntimeId；临时 Probe Camera 由输出 texture identity 提供稳定源身份。
- `on_recorded` 只表示所有 CPU Graph 命令成功排队；实际完成由 fence/readback 驱动，失败取消 bake token。
- GameOutput 场景拷贝通过 Graph；原生 HUD/UI 作为命名输出 stage，在同一 DIRECT FIFO 串行提交并显式准备状态。
- 本次 GPU 顺序验收采用 Native Debug/GBV、Graph snapshots 与独立数值/readback oracle，替代 PIX 交互检查；未建立或声称 PIX 会话。六面/SH 与生产 VolumePreview 对应验收使用 GPU 数值，不外推为独立 PNG 或 M3 鼠标交互验收。
- D007 维持 Editor-only 图像；Player 仅构建和非图像测试，共用 GetGameViewTarget/transfer 路径由 Editor 图像与 CPU 精确 oracle 覆盖，不声称 Player 图像验收。
- Terrain/Voxel 的旧原型未接入当前 Graph-only Renderer；保留类型/反射属性，明确 SupportsView=false，不在 M4 新增算法实现。

- RenderSystem 不应再直接调用 Renderer 的低层执行入口；需要明确 Submit/Complete 协议。
- 允许 Graph 外保留平台层命令，但必须纳入 Frame 提交管理，而不能以 TaskPass 的名义绕过依赖。
- `RenderViewRequest` 应持有拷贝或强引用，不能借用 Stack Camera。

## Surprises & Discoveries

- 首轮夹具在初始化后切换 multi-thread=false，worker Stop 丢弃 pending uploads；改为初始化前配置 false。随后首次 per-face RasterAreaLights 未 ready 仍使 Lighting 跳过，FrameResource 首次同步分配与 allocation-only readiness 修复后才得到有效六面/SH；不取消 readiness 或放宽阈值。
- 单线程 after_render 不等于 Present/RunSync 已提交；生产 Bake 夹具改在下一帧观察实际 fence/worker 回调。晚切目标 Scene 后需通过公开 SceneMgr::Tick 完成场景状态再验证捕获。
- Const 快照上传曾触发 MiscPasses.cpp C2665；Editor PDB LNK1201、Camera::sSelected DLL 缺失、测试残留 Execute override C3668 和并发 DLL 拷贝失败均保留原日志，不能与成功构建混记。
- 最新 Clear/保存失败/候选 index 修复扩大生产回归至 8 captures。首次 `production-bake-final-review` 在 first Clear 失败，发现 LightingSystem inline System ID 跨 Engine/Editor/Test DLL 不一致，GetSystem 返回 null；改为 Engine 唯一导出的 StaticSystemTypeId 后，`production-bake-exported-system` 46 帧 / 8 captures / 48 faces PASS，旧失败保留。
- 较早 exit-after=6000 的 Editor startup/RPC timeout 不记 PASS；有效图像来自后续 current 与 baseline-valid 会话。该图像组之后仅变更 LightingSystem DLL ID 导出，渲染代码保持一致。
- Picking 销毁挂起的旧主线程栈定位实例集合并发修改；Shader 构造/析构与全局 keyword 遍历加锁，bool 记录实际注册后，构建与新的自然退出回归 PASS。
- Editor Play 的 stale default_ui / _MainTex 来自 SceneView 继续显示旧图，Renderer 120 帧淘汰后 UI raw source 无 owner；RenderView 新增 source Ref 并在 SetSource acquire，避免将缓存帧龄当作 UI 消费结束。旧三轮失败保留；新 hud-final 跨 394 帧捕获/PlayStop 成功；其强制 1280×720 缺字由字号 atlas pending 瞬态解释，后续原生 800×450 文字完整，旧单帧限制保留。
- Camera 隐式复制同时复制 Object ID，会使快照销毁注销源对象；改为显式只复制 Camera 状态。TAA/Exposure 原始地址判断也会让值快照每帧失效，现依 RuntimeId/ViewId。
- Cubemap 快照必须强制 Perspective/对称无镜像投影，不能继承原 Camera 的 Orthographic/偏轴/镜像设置。
- CubeMapGen 的外部输入缺少 Read；Environment 预先导入的 diffuse/specular handle 需刷新到滤波 producer 版本；SH/SSAO Handle 不再跨 Graph 保存。

- `RenderSystem` 既有实时 ReflectionProbe，又有分帧多遍 StaticDiffuseProbe；简单延迟 Render 并让原函数继续立刻 Record SH 会产生顺序错乱。迁移时优先保持一条 CaptureJob 的完整依赖链。
- Editor TexturePreview 和截图可能把临时 RenderTexture 指针留到下一次 UI 更新；调整资源 Cache 时要在 GPU/CPU 双方完成后再淘汰。

## Validation

证据根：`F:/AiluEngine/TestArtifacts/RenderArchitecture_M4_20261124`；完整路径、退出码及历史失败见 `progress.md` 的 M4 表。

| 范围 | 已运行证据 | 限制与续做 |
|---|---|---|
| 构建 | exported-system 默认及 final-acceptance-targets PASS；`build-m4-shader-lifetime.log` 默认与 `build-m4-shader-lifetime-targets.log` 目标构建 PASS | `build-m4-final-clean.log` 默认、`build-m4-final-player-png.log` Player/PNG 与 `build-m4-display-capture-final.log` 默认 PASS；旧失败保留 |
| Capture/Volume + native GBV | `capture-jobs-gbv` PASS：36 帧、2 有效请求、36 面像素、54 SH 分量，prefilter mip0 palette/方向与 Volume color/depth/owner 回收通过 | native errors=0 / warnings=220；`warning-ids.json` 为 677×4、679×16、971×191、974×8、1361×1；无已记录的状态/生存期警告，仍保留全部 warning。Diffuse irradiance 仅有限/非黑 smoke |
| Capture 最终 GBV 复验 | `capture-jobs-final-gbv` PASS / exit 0，36 帧，同范围像素/SH/Volume 通过；errors=0 / warnings=219 | messages.log ID 677×4、679×16、971×190、974×8、1361×1，无已记录的状态/生存期警告；旧 220 条记录完整保留 |
| 生产 Bake 旧范围 | `production-bake-scene-tick/production-bake.json` 历史 PASS：42 帧、6 captures、36 faces，两遍 revision、restart/Scene alias stale、独立资产与源 revision 保留 | 只描述当时范围，不覆盖旧 first Clear 失败 |
| 生产 Bake 最新范围 | `production-bake-exported-system/production-bake.json` PASS / exit 0：46 帧、8 captures、48 faces；first Clear、restart、Scene stale、save failure、DB 和 handle publication 等均 true；seed=1000 / restart=1005 | candidate 文档先保存；新 URI 先持久化 pending index 再注册；旧 Asset 指针/GUID 在成功后才换数据并显式 Publish。旧失败仍保留 |
| CPU / Feature / Layer / Resize | Camera smoke、RenderPath 6 cases、Feature 160 帧、Layer 10 项、Resolution 6 项 PASS，运行组 D3D12 errors=0 | 已交由用户的 M3 原生未验收项保持 USER_RELEASED |
| Motion / TAA | Motion `rg_first` Graph 捕获完成且 errors=0；`taa-rg/analysis.json` 原 analyzer PASS：85 pairs、64 jitters、连续帧/current-only/factor0/flat/jitter 方向门不变 | 数值与 capture transport 不替代 Editor 视觉验收；非全 Motion 阶段覆盖 |
| Native RHI | BUFFER-READBACK 76 checks；RG-CONTRACT 29 checks / 12 GPU subresources；Sky 77 checks / 3 Graph routes / 18 faces / 90 pixels PASS | 含 buffer 创建 queue gate；Sky 不声明 filter 像素数值验收 |
| GameUI 非图像 | 旧 `game-ui` 和新 `game-ui-editor-only` 均 exit 0；新运行含 `--preserve-editor-fixture`，原 source 删除断言保留并另存 EditorSourceFixture | PNG 明确跳过；原生尺寸 HUD 有独立图像证据，非图像运行本身不作视觉结论；不采集 Player 图像（D007） |
| 当前 Editor 图像 | `current/image-comparison.json` 对 M3 有效基线，三组各 3 帧连续 896×512；Final RMS 0.0991295 / max 1 / p99 0，Lighting 完全相同，ToneMapping RMS 0.102474 / max 2 / p99 1（8-bit 像素单位） | 图像抓取后仅 LightingSystem DLL ID 导出改变；该主路径图像不代替 HUD 验收；Offscreen 有下述独立证据 |
| Window / Scene / GameView | Window PNG 1491×902，SceneView 896×512 / GameView 800×450 PNG 有效 | `current/window/session_6/capture.json`、`current/scene-status.json`、`current/game-status.json` 为 transport 证据 |
| Editor Picking 整体失败 | `picking/report.json` 用例报告 PASS / 63 engine/GPU/present frames，但进程销毁时挂起；owner 抓栈后强制终止 exit -1，整体不可记 PASS | `picking/hang-main-stack.json` 定位 GpuResourceRegistry::Clear → D3DShader/Shader 析构 → 实例集合 set erase/distance 忙循环；`hang-cleanup.txt` 保留；旧整体 FAIL 保留，修复后新运行见下行 |
| Editor Picking 修复复验 | `picking-fixed/report.json` PASS，63 engine/GPU/present frames，`exit-code.txt`=0，自然退出 | Shader 构造/析构/keyword 遍历共用锁，以 bool 跟踪注册；旧挂起不改记 PASS |
| Editor Offscreen | `offscreen/report.json` PASS / exit 0，61 engine/GPU frames；无 window/swapchain/present；实际 FinalBlit PNG 1600×900 | `offscreen/graph_capture/session_1/capture.json` 及 PNG；父代理目视红地/白墙/天空 PASS |
| Editor Play HUD 旧失败 / 后续修复通过 | `hud-editor`、`hud-diagnostic`、`hud-no-resize` Play 后 default_ui slot 3 Texture2D handle 414/415 stale，继发 live packet/RTTI 异常、exit 1 | SceneView 旧 source 裸指针在 120 帧 presentation 淘汰后悬空；RenderView source Ref 修复落地，后续长帧/原生尺寸 HUD 路径通过；旧 resize 单帧限制保留 |
| Editor Play HUD 旧 resize 单帧限制 | `hud-final` Play/Stop/capture 跨 394 帧（超过 120 帧），Stop 恢复 revision 7；Game PNG 1280×720；exit-code.txt=0，旧会话仅保留 exit 0 事实，最终退出见后续独立会话 | 按钮文字、75% HealthBar 可见，HealthText/AmmoText 在强制 resize 后首帧缺失；后续确认是新字号 atlas pending 瞬态，不代表长期缺字；见 play-hud-status/stop/observe JSON 与 `project/Saved/Automation/ViewCapture/session_2/view_2_0000.png` |
| Editor HUD 原生尺寸路径 | `hud-native-size/play-hud-status.json` 800×450 PNG：父代理目视 75/100、42/120、75% HealthBar、四按钮；Stop 后 HUD 移除，架构路径 PASS | 早期会话 exit-code.txt=0；最终自然退出/几何背景由下述独立会话覆盖；见 session_1/view_1_0000.png |
| 字体 resize 瞬态诊断 | `hud-text-diagnostic/bin/FileAppender_log.txt`：6 glyph 与 content rect 正确，强制 resize 后 metrics 改变、atlas true→false→true | 原生尺寸正常，非持久缺字；临时 Basic trace 已删除，未修改字体/UI 业务实现 |
| PNG transfer | `png-transfer.log` PngCaptureEncoderSmoke 实编译运行 PASS，40 checks / 0 failures | sRGB8 passthrough、linear UNORM 仅 sRGB transfer、float/half 可 Reinhard；含 BGRA/alpha/row pitch |
| Offscreen 最终复验 | `offscreen-final/report.json` PASS，73 engine/GPU frames、自然 exit 0；无 window/swapchain/present，1600×900 PNG 有效 | UNORM PNG transfer 修正后复验且父代理目视红地/白墙/天空 PASS；旧 61 帧证据保留 |
| HUD 最终真实场景 | `hud-transfer-final` 5000 帧自然 exit 0，完整 75/100、42/120、75% 血条和四按钮叠加红地/白墙/天空，目视 PASS；Stop 移除 HUD、恢复 edit / revision 13 | Native Debug errors=0 / warnings=244（GBV=false），ID 677×4、679×16、971×215、974×8、1361×1；HealthFill=(236,124,124)，不声称零 warning/全局无泄漏 |
| HUD 同 PlayScene 色彩测量 | `hud-source-final/same-scene-color-analysis.json`：FinalBlit DDS R11G11B10_FLOAT 与 GameOutput sRGB PNG，HUD 外 324096 像素 RMS=0.333763 / p99=1 / max=2 | 非同帧，1-byte equality=false 保留，不声明逐像素一致；额外 Reinhard 错误 oracle RMS=12.7131。Play/Stop 跨状态 RMS=23.8704 不作色彩 oracle |
| PNG 最终精确 oracle | `png-transfer-final.log` 40 checks / 0 failures；Editor ViewCapture 显式 tone_map_hdr=false，匹配显示线性输出 | sRGB8 passthrough / linear UNORM 仅 gamma / float&half 按选项 Reinhard，独立 CPU oracle 精确覆盖 transfer |

这些源码、构建、GPU/数值、capture transport 和实际视觉验收层级分别记录。Acceptance 逐项维护，不把局部 PASS 外推为尚未完成的整体范围：

- [x] M1–M3 已运行的相关必测回归继续通过；用户放行项保持 USER_RELEASED。Engine/Editor、Player 与 Offscreen 最终构建/运行按对应范围通过。
- [x] ReflectionProbe Cubemap 六面方向/颜色由 36 个 GPU 像素、54 个 SH 分量与 Graph slice snapshot 验证；Capture GBV 无状态/生存期警告；Shadow 共享由 source 单 ShadowSet 与 feature-policy 160 帧检查，不声明独立六面 PNG 验收。
- [x] StaticDiffuseProbe 完整/多遍烘焙与有限非零 SH；8-capture 回归覆盖 Clear、restart/Scene stale、保存失败保留及 index/handle 发布。
- [x] 多 View/Probe 顺序、Feature flags、Scene/尺寸与历史隔离通过 feature-policy 160 帧及 Camera/View smoke；Preview 请求与共享 ShadowSet 的源代码边界已核对。
- [x] Editor GameView HUD 在真实场景背景上正确叠加/移除；CPU 40 checks 精确验证 transfer，共用 GetGameViewTarget 路径。Player 仅 build/非图像，不声明 Player 图像验收；同 PlayScene 非同帧测量保留 1-byte equality=false。
- [x] Window/View/ImageCapture 与 Offscreen 各有实际 Editor 输出，Picking 63 帧自然退出；TexturePreview 由生产 VolumePass GPU color/depth 25/64 samples、UI target callback/remove 冻结/weak release 验证，不外推 M3 鼠标交互。
- [x] 源码搜索确认 SubmitTaskPass/RemoveTaskPass/_p_task_render_passes/GetRenderer(index) 无活跃旧路径，传统 RenderPass 三类绘制回调无业务调用；git diff --check PASS。
- [x] 关键 Capture→Filter/SH→Readback 顺序与跨 Graph 状态通过 Native Debug/GBV、Graph snapshots 及独立 readback oracle 验证，未记录 D3D12 状态/生存期警告；非零 metadata warnings 全部保留，无 PIX 会话声明。

## Known Follow-ups

`capture_view` 指定新尺寸首帧不等待新字号 atlas ready；旧 1280×720 缺字截图保留为瞬态限制，不能据单帧判定 HUD 长期缺字。
原生尺寸 800×450 的完整文字与诊断 true→false→true 已解释该现象；本轮不改 capture 等待或字体策略。

Native PSO metadata warnings 与静态 Type allocator 警告保留，不声明全局无泄漏。M5 再建立完整性能/Debug 矩阵与最终硬切收尾，当前 Not started；本轮不增加 Forward+ 或异步 Compute。

## Outcomes

**M4 Accepted（2026-11-24）**。最终构建、8-capture 生产 Bake、Capture/Volume 数值与 GBV、Picking/Offscreen/HUD 自然退出、真实几何背景 HUD 及 PNG 精确 transfer oracle 已完成本阶段验收；同 PlayScene 非同帧色彩差异与旧 1-byte equality=false 原值保留。

D007/D020 的图像与数值方法边界保持，旧失败和全部 warnings 不覆盖，不声明 Player 图像、独立六面 PNG、PIX 交互或全局无泄漏 PASS。M1/M3 USER_RELEASED 不变；下一阶段 **M5 Not started**，源码未提交，整个 active plan 不移动。最终审查 `review-final/files.json` 共 83 个 M4 delta 文件；owned 进程均已结束，Dock 自动保存漂移已恢复至原 dirty/hash，不含额外布局变动。

## Resume Protocol

M4 已 Accepted；后续推进时读取 README、progress 和 `m5-validation-and-hard-cut.md`，确认下一阶段范围后再开始。当前 **M5 Not started**，本轮不执行 M5。M1/M3 USER_RELEASED 与用户接手项保持，不重跑或恢复其原生交互；保留全部旧失败、非零 warnings 和 capture 新尺寸 atlas 瞬态。
