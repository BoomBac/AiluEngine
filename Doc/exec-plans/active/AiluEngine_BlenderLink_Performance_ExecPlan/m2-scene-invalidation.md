# M2 — 精确 Scene 失效与有界集成

## Purpose / Scope
将编辑文档变化与几何相关派生数据变化分离；避免普通 Material/Light/Camera 更新引发软件 TLAS/BLAS packing 重建。根据 M0/M1 计时决定是否需要在单个 Tick 进行实体修改批处理。

## Non-goals / Architecture Constraints
不重写 Scene GPU 数据布局、DXR、渲染管线、ECS 调度；不抑制真实 geometry/visibility 更新，不冻结渲染，不绕过 owner/safe boundary；不假定 EntityMutation 自动 rollback。

## Baseline / Relevant Files
`Engine/Inc/Scene/Scene.h` MarkEdited 106；`Engine/Src/Scene/Scene.cpp` MarkDirty 313、TouchStructure、BeginEntityMutation 413、EndEntityMutation 658、UpdateBounds 1835、PrepareForRender/LateUpdate 2016/2029、RebuildBVHTree 2049、UpdateGpuScene 2110；`TransformSystem.*`, `Application.cpp`, 当前 RenderPipeline/GraphicsContext、`LiveLinkSession.*`, `BlenderLiveLinkPlugin.cpp`。上述行号来自 Source(10)，以本地代码为准。`UpdateBounds` 已检测 active renderable set、mesh pointer/submesh、render matrix version、AABB；`UpdateGpuScene` 重建的是软件 RT triangles/BLAS 与 entity/submesh range，不是所有 GPU Scene 渲染数据。

## Target Outcome
纯文档和材质编辑正确保存、传播但不再无效重建软件结构；真实几何、可见性、变换仍及时维护。实际 scene-maintenance wall/重建次数可解释。可选 Tick 批处理只在必要且证实有收益时做。

## Implementation / Milestones

### M2.1 — 脏标记职责分离

- 在 Scene 内将 `MarkDocumentEdited`（或与现有命名一致的 helper）、TLAS invalidation、software geometry invalidation 区分。文档编辑保持现有 `_edit_revision`、`_has_document_edits` 和 `Authoring().MarkModified` 的契约；只有明确 owned editing instance 才 dirty asset。不要让 runtime/preview/streaming integration 误 dirty 文档。保持旧 MarkDirty()/MarkEdited() 兼容且保守，以免其他系统未迁移即失效。
- 先审计 MarkEdited/MarkDirty/TouchStructure/SetEntityEnabled/Transform setters/mesh publication/asset update handlers 与 `_dirty` / `_tlas_dirty` 所有读写。只迁移本阶段证明语义的调用；不将同名旧调用一律替换。若旧路径内部已 MarkDirty，外层去掉一次 MarkEdited 并不足够，定位并谨慎缩小实际无效标记。
- Mutation-active 路径需要分别累计 document/structure/TLAS/software dirty；EndEntityMutation(false) 仅在调用方实际恢复 ECS 之后才能丢弃累计标记；true 保留成功修改，分别合并标记及修订。保留 streaming integration 不 dirty 文档规则、结构 delta/range/notification。对旧调用保守地同时标记，逐渐迁移。
- 最小变化映射（以实际消费者为准）：

| 修改 | Document | TLAS | software packing |
|---|---|---|---|
| Material、Texture、Light、Camera、World、名称 | 是 | 否 | 否 |
| 仅 Transform | 是 | bounds 变化时是 | 否 |
| Mesh pointer/derived data/submesh layout 变化 | 是 | 是 | 是 |
| renderable/mesh component 增删、enabled/visibility 导致 active set 变化 | 是 | 是 | 是 |
| Reparent | 是 | 变换/有效性影响时 | 仅 active membership 或 geometry mapping 改变 |
| Begin/End 控制包、stale/no-op | 不因控制包本身增加 | 否 | 否 |

- Scene::UpdateBounds 的检测仍执行：有效集合/mesh/submesh 改变应触发两类；只变矩阵或 AABB 时 TLAS，保留 inverse transform 缓存更新。same pointer 但 geometry revision 变化不能漏掉，继续保留已有明确 geometry dirty 或增加最小 revision 校验。骨骼、实例和 DXR/render system 的其他变化通路不被本次跳过；注意材质 alpha/visibility 在其他加速结构中的语义，不能依据软件 packing 表跳过 DXR/材质上传。
- `LiveLinkSession::Apply` 不再对所有成功 packet 统一 `MarkEdited()`。由实际 Upsert* 修改点或小型 effect result 分类记录 mutation；不把 success 等价为 changed。Begin/End 的真实新增、重挂、删除、settings 修改仍会 dirty；same revision skip 不 dirty。已有资产发布可能引起 scene observer 更新，核对并保留正确性。对于无法精确判断的路径继续保守 dirty，并记录原因。

### M2.2 — 仅在测量支持时引入 Tick 级 Mutation

先完成 M2.1，再看 `SceneStructureDelta`、hierarchy 更新、RenderBoundary wait。若大量逐包结构通知/等待仍占主成本，尝试现有 `BeginEntityMutation(false)`/`EndEntityMutation(true)`；若未成为热点，则保留现状、记录跳过理由，M2 gate 不要求引入。

- 仅在一个 Tick 的有限连续命令前缀、合法编辑 Scene/safe boundary 内进入。若 Begin 失败，保留未消费命令/从现有队列 peek/owned pending 恢复，不丢包、不重新排序，不强制全局 render wait。不能从 FullSyncBegin 跨帧保持，也不在 per packet 调用。Begin/End/Disconnect/overflow/scene switch 单独处理；在异常/失败/预算退出时 RAII 保证关闭。
- 部分 Apply 已改变 ECS 时，按实际成功/已发生修改提交真实 dirty/structure delta，即使后续命令失败也不能 `EndEntityMutation(false)` 假装恢复 ECS；保留 resync 标记与失败进度。禁止依赖现有 streaming rollback 去恢复一般修改。
- Tick budget 保留 32ms 默认（增量 4ms，实际以源码为准）；它是命令间 yield，单个重操作仍可能超出。记录 owner safe-boundary wait、mutation 次数、delta 数、Apply 数、budget overshoot、预览帧 latency，A/B 后才默认启用。禁止为合批改变协议顺序、无限吞包、阻塞 UI。

## Validation / Acceptance Criteria
2026-12-12状态：IMPLEMENTED / BOUNDED VALIDATION PASS / FULL ACCEPTANCE OPEN。以下完整gate不因部分scope通过而全部勾选。详见progress与`Doc/performance/2026/2026-12-12-blender-link-m2-scene-invalidation.md`。
- [ ] 小 fixture 建立初始稳定帧；逐项 Material factor、texture replacement、Light、Camera、rename、world 改动：文档 dirty/save/reopen 正确，软件 TLAS/packing rebuild count 不因这些操作增加（若确有其它实际变化单独归因）；渲染效果可见。
- [ ] transform、reparent、geometry replacement、同指针几何更新、enabled/visibility、add/delete、shared mesh instances：正确刷新 bounds、TLAS/triangle ranges，路径追踪/软件 tracing 和 raster 既有结果不失效；无遗漏结构 delta。
- [ ] edit/play/preview/streaming mutation 行为测试，错误/断连/Begin fail/partial apply 不造成 false success、stale data、丢失合法 delta。若做 Tick batch，验证不增加不合理的 main/render wait 与 UI 饥饿，禁止跨帧 mutation。
- [x] 一次整合 Debug build；同一The Shed真实来源双对象完整录制流before/after replay、相同纹理路径/hash与renderer，40项独立完整性/绑定/像素检查通过。软件packing/BVH均5→1、累计triangle/BLAS bytes减半；单次Apply1.014→1.045s不宣称速度提升。不是原全景/失败大前缀。
- [x] 不以降低渲染质量或关闭维护换取收益；2048/AUTO/完整持久化/Trim保留。progress/性能笔记更新，停留M2未进入M3。

已完成的部分：SceneInvalidation CPU139项、SceneAssetSeparation156项、SceneStreaming351项、EditorSceneStreaming36项、实际Scene CPU射线/StandardSurface13项回归；native22步/66counter断言、初始155项binding、Material factor三帧GBuffer ROI PASS。doc-only更新TLAS/packing0，transform仅TLAS，geometry/visibility正确更新，keep-world reparent保留delta，noop/stale edit及rebuild全0。Material consumer/durable GUID正确性异常已仅在Session补修并原生复验，未禁用Trim。

尚未覆盖的完整gate：production GPU软件/路径追踪图像与same-pointer真实GPU tracing、Light/Camera/World逐项最终光照/相机图像及native save/reopen、全部错误/断连/partialApply负向native。CPU rollback/streaming/所有权与native状态/counter/raster证据分别保留，不将其互相替代。M2.2测量不支持新增Tick batch，明确跳过；没有跨帧scope或新同步等待。

## Known Follow-ups / Outcomes / Resume Protocol
全局 GPU Scene 增量更新、UI 节流、复杂 dirty bit framework 不在本阶段。记录已验证的调用点与未迁移的保守路径。失败时先恢复正确性，再看性能。
