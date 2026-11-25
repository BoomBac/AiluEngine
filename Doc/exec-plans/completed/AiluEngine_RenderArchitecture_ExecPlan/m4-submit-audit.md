# M4 GPU 提交入口审计（2026-11-24）

## 当前边界

CPU 的 Scene RenderData phase 在 Pipeline::Render/Setup 之前执行。旧 Probe 在该阶段直接使用 Renderer，因而借用上一帧 FrameResource；
不能仅把现有 Render 函数改名。必须先收集值快照，再在新 FrameResource 建立后处理 Capture。

| 入口 | CPU owner / GPU queue | 资源与顺序 | M4 处理 |
|---|---|---|---|
| Renderer::DoRender / RenderGraph::Execute | main thread 构图；GPU worker 并行录制；DIRECT queue 有序提交 | Scene/View CB、Shadow、颜色/深度、FinalBlit、SRV preparation | 单 View request；Cubemap 写准确面子资源 |
| LightingSystem ReflectionProbe | Scene RenderData/main；旧直接 Render + TaskPass | 六面写 cubemap → radiance/prefilter | Pipeline CaptureJob；后处理 Graph 显式 import/read |
| LightingSystem StaticDiffuseProbe | Scene RenderData/main；旧独立 command buffer | 六面 → SH Project/Reduce → Readback | CaptureJob 的尾 Graph；主线程校验 Scene/bake generation 后发布 |
| Texture3DView | main UI Update；旧静态借用 pass 队列 | volume SRV → preview color/depth → UI sample | 独立 Graph pass；owner 覆盖录制，不保留裸 pass 延迟任务 |
| Pipeline GameUI | main thread；DIRECT | display-linear scene → sRGB GameViewOutput → HUD load/blend → native UI | 显式输出 Graph；保留既有色彩语义 |
| Pipeline native UI/window capture | main/JobSystem 录制；DIRECT 有序提交 | 读取已提交的 GameOutput；窗口写入 → capture restore RTV | 单一后 Graph stage；Present 保留 Application/RHI |
| PickFeature::GetPickID | main 提交；GPU readback worker → dispatcher | 已渲染 PickBuffer → 4-byte result | M3 已独立修复，不混入捕获调度；结果在主线程解析 |
| AssetPreviewGenerator / AssetPreviewViewport3D | main，即时资源同步/独立 preview command | 独立 preview target，非 Scene Renderer 路径 | 保持独立有名命令；不纳入 Camera/Probe Scene 捕获 |
| ViewCaptureService / AutomationBatchRunner | main automation；DIRECT | 已发布 texture copy/readback | 保留 ImageCapture transport；核对源与恢复状态 |
| Resource upload / GPU resource create | 资源线程入队，GPU worker 发布 | immutable upload packets，资源 readiness/fence | RHI 所有，不上移至 Pipeline |
| Application ImGui / Present / EndFrame | main 构造，render worker 提交；DIRECT | Pipeline Graph/UI packets 在前；平台 overlay/present 在后 | 保留单一 frame boundary 与 FrameCleanup |

`D3DContext::ExecuteCommandBuffer` 将 commands 和 rendering-state snapshot 送入同一 GpuCommandWorker FIFO。
该 worker 可以并行录制 native list，但按入队顺序提交；跨 Graph 的 RequireState 由 queue-state overlay 在提交处串接。
因此 CaptureJob 的 6 个 View Graph → 尾 Graph 可以使用同一 DIRECT queue 的有序提交，不需要 CPU WaitForGpu；
完成 CPU readback 则必须等待实际提交 fence（既有 ReadbackBuffer post-submit callback）。

## 本轮必须验证的风险

- 旧 FinalBlit 全纹理 Write 与实际单面 RTV 写不一致；修为 WriteRange，避免误描述六面 producer。
- CubeMapGenPass 的外部 cubemap 输入未声明 Read；prefilter mip 范围必须覆盖全部实际写入。
- 旧 static bake callback 捕获 this 并从 worker 修改资产与 Scene，且未核对 Scene/bake token；需删除该行为。
- GameViewOutput 缓存按尺寸永久累积；需有限期回收，同时保证 UI 原始纹理引用的刷新窗口与 GPU 延迟释放。
- 旧 RenderPass 三回调含无调用的传统实现，也有 TAA smoke 仍主动调用；先迁移活跃消费者，再删除实现和声明。

## 实现后的边界

Pipeline 持有唯一 Renderer。RenderData 只提交 CaptureJob（独立 Camera 值快照、强 Output Ref、Scene identity、sequence、predicate、尾 Graph recorder）；
本帧 Setup 后按序处理 Capture，再处理主 Camera/Preview。六面复用一个 ShadowSet，只在首面录制阴影；准确单面 WriteRange 后，末面尾 Graph 连接 Filter/SH/Readback。
CPU 的 on_recorded 表示 Graph 命令成功排队；GPU readback worker 只复制字节，dispatcher 主线程核对 Scene、完整 entity、persistent GUID、bake state 后发布。
资产按 Probe persistent GUID 命名并只保存本次资产，避免不同 Scene 的相同 entity handle 复用同一路径。

Scene/View/primitive-index FrameResource buffer 在首次/扩容时通过 CreateSync 建立物理资源；无 initial-data/Counter 的新工厂分配没有 GPU 初始化工作，可发布 CPU readiness。
Counter 的实际 GPU 初始化 fence 保留；SetData 的 immutable upload version 和 DIRECT queue 状态/提交协议不变。没有新增 GPU 全局等待。
原异步新 View area buffer 会让一次性捕获的 Lighting draw 被安全跳过，实际数值回归已复现全黑，修复后六面/SH 通过。

GameOutputScene Graph 连接场景拷贝；原生 GameHUD stage load/blend 后显式准备 SRV，再由单一 native UI/window capture/Present stage 消费。
Volume Preview 使用 Pipeline 实例所有的 Ref OutputPass Graph，取消注册后不再回调；不再存在静态 TaskPass 队列或传统 RenderPass 三回调。

## 证据

改动前 dirty diff：`F:/AiluEngine/TestArtifacts/RenderArchitecture_M4_20261124/pre-m4.patch`。
源码核对不等于 GPU 顺序验收；实际验证在 progress.md / M4 Validation 中逐项记录。
