# M5 Future GPU Integration Note

2026-12-07；M5 的未来集成说明，不是 GPU 实现计划的启动授权，也不是 GPU/性能验收。当前 CPU 行为以源码及本计划既有验收为准。

## 当前事实与真实耦合

- [VfxTypes.h](../../../../Engine/Inc/Vfx/VfxTypes.h) 虽有 `EVfxBackend::kGpu`，
  [VfxCodec.cpp](../../../../Engine/Src/Vfx/VfxCodec.cpp) 与 `VfxInstance::Validate` 仍明确拒绝 GPU backend；不能将 GPU 渲染称为 GPU simulation。
- [VfxSimulator](../../../../Engine/Src/Vfx/VfxSimulator.cpp) 的私有 dense `HeapVector<Particle>`、SwapRemove、double age、Trail ring、
  参数提交及 birth/death/completion collector 都依赖 CPU storage。`CopySamples/Observe/CopyTrailSamples` 是 CPU 同步观测，不是 backend 抽象。
- [VfxSystem](../../../../Engine/Src/Vfx/VfxSystem.cpp) 的 root/child 均直接持有 `Scope<VfxInstance>`；预算、完成/释放、事件分发及
  `BuildEntryRenderSnapshots` 查询 CPU 状态。其固定步、稳定实例序号、图 pin 和有界 owner 队列值得保留，但尚未解耦 GPU 状态。
- [VfxRenderData](../../../../Engine/Src/Render/Vfx/VfxRenderData.cpp) 的 packet 拥有 CPU 粒子/Trail 值及资源快照；
  `VfxGpuInstance` 的 64-byte 布局只是绘制消费格式，不是完整模拟状态 ABI。
  [VfxRenderPass.cpp](../../../../Engine/Src/Render/Vfx/VfxRenderPass.cpp) 每 View 在 CPU 排序、构造 instance upload/Trail 几何，按 output 独立 draw。

## 未来提案：先固定调度与所有权

1. **Scene 级模拟，一次固定步，多 View 消费。** 保留 Scene/ECS owner 的时钟、完整 Entity、root/child serial、参数与命令序列；业务 Update
   仅排队。前端获得合法 frame slot 后，将有界固定步请求转为 compute 工作，在任何 View 消费前完成调度。主 View、Preview/capture 和第二 View
   不得各自模拟一次；以 Scene lifetime、实例 generation、固定 tick 标识已调度结果，独立 Preview 保持自己的 Scene/时钟。
   优先先验证既有提交队列中的 compute→draw 顺序；异步 compute queue 的跨队列 signal/wait 是另一个验收项，不假定 RenderGraph 已自动提供。
2. **独立 GPU packet，不伪装 CPU samples。** 未来应让 render owner 持有明确版本的模拟 buffers、alive/count/必要 draw arguments、bounds、
   renderer resource snapshots、node 本地时间及稳定身份，发布不可变 GPU 消费 packet。不要为了适配现有 `Vector<VfxRenderParticle>` 每帧全量回读。
   root/child 可混合 backend，但必须先改造 System 的 CPU instance/统计/完成依赖；本 note 不新增虚接口、空实现或 GPU 工厂。
3. **GPU lifetime 与 graph access 分开证明。** 持久 ping-pong 模拟状态属于明确的 Scene/render owner，不属于某个 View 或 widget；每 View 排序/
   Trail 输出和每次提交的 buffer 版本独立持有。RenderGraph 的 Import/Read/Write 只描述本图访问，`RGHandle` 不是长期 owner；compute UAV 写、
   后续 SRV/vertex/indirect 读及跨图状态转换均须显式声明并验证。CPU producer 释放、Scene 重建或取消不能释放仍被 native draw/dispatch 引用的版本。
   [FrameResource.cpp](../../../../Engine/Src/Render/FrameResource.cpp) 的 slot fence 与 RHI 实际提交 fence 决定复用/退休，不以 CPU 帧龄代替完成。
4. **View 工作不改变模拟。** 透明排序为每 View 的 index/compaction 结果，等深 tie 保持完整 Entity→instance serial→emitter GUID→粒子 stable serial 的可重复次序。
   Trail 中心线的采样、过期、Teleport break、累计世界距离只做一次；camera-facing 几何/排序可逐 View 生成，不能覆盖第二 View 正在读取的资源。
   多 output 共享一次模拟，零粒子 Trail 保持有效；不引入 dummy instance/draw、每粒 Entity 或共享 Material 写入。

## 必须显式定义的异步语义

- 诊断区分 requested/scheduled/submitted/completed tick、readback 对应 tick/generation 与数据可用性；GPU 未知 alive/bounds/事件数应报告 unknown/pending，
  不填 0、不沿用旧值冒充当前，也不在普通 Inspector/Lua/Update 为精确数字阻塞 GPU。Readback 有独立预算与 fence；Sample/Observe 返回其实际来源与时点。
- CPU 当前固定步后的事件在下一 owner 固定步分发。GPU 事件需有界 GPU queue/readback，携带 source tick、node/particle serial、稳定 binding 与 world origin；
  仍由 CPU owner 做 child 图/预算/环检测及生命周期管理。若回读晚于下一步，必须选择并公开延迟/丢弃/暂停推进策略；不可声称保持 CPU next-step 等价，
  更不能每个事件强制 GPU wait。要求严格 CPU 时序的资产在支持前继续明确使用 CPU backend。
- Seek/Restart/Stop/Scene 销毁以 generation 废弃旧工作；迟到 GPU 结果不得复活已取消节点。GPU Seek 可从可验证 checkpoint 或有界重模拟恢复，但必须明确
  seed、参数提交、Trigger replay plan 和 child 事件的重放语义及精度范围。Capture 等到请求 tick 的模拟输出与读回 fence 均完成后才标图像就绪，
  submission/transport 完成不等于数值或像素通过；不以墙钟时间或 root 时间替代 node 本地时间。

## 资产兼容与进入条件

保持现有 GUID/JSON/Header 依赖、Asset revision、CommandManager、typed 参数及完整 child graph SESSION pins；GPU buffers、状态与 readback 不序列化进资产。
旧 CPU 文档默认值、CPU backend 和现有 shared Authoring 路径继续有效。未来启用 GPU 必须同步 codec/schema、能力发现、Player/build closure 与版本迁移；
不静默接受不支持模块、改写 backend 或将 CPU fallback 标为 GPU。性能、精度/确定性、跨 backend child 延迟与平台支持须另设可独立验收批次，未测项保持未验证。

相关长期边界：[VFX](../../../architecture/vfx.md)、[RenderGraph](../../../architecture/render-graph.md)、
[Rendering](../../../architecture/rendering.md)、[Threading](../../../architecture/threading.md)。本页只完成 M5 要求的 future note，不改变当前 GPU 不支持的事实。
