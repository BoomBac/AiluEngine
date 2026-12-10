# M6 — 输入时序、碰撞增量与最终回归

> 前置：M5 PASSED。实时预览已经工作；本阶段处理原 GPU Picking 的采样时序、遮挡可靠性、正式碰撞派生以及全链路性能验收。不新增通用 mesh raytracer 或复杂异步任务系统。

## Purpose / Scope / Non-goals

修复快速点击丢笔、鼠标释放导致 pending pick 丢失、已变形地形的 CPU hit 与 GPU 可见性不一致；降低 GPU readback 对输入节奏的阻塞，保留遮挡语义。正式 commit/undo/redo 仅重建 dirty collision tile，weight-only/recipe-only 不重建 shape。完成可复现性能对比和最终测试。

## Baseline / Relevant Files

`Editor/Src/Widgets/RenderView.cpp:347–450,620–760`、其 header；项目既有 `PickFeature::GetPickID` 实际声明/实现与 GPU readback dispatcher（执行时全仓检索确认文件和线程）；`TerrainAssetEditor` M5；`TerrainQuery.cpp`、`TerrainInstanceQuery.cpp`；`TerrainPhysicsShape.{h,cpp}`、`Physics3DWorld.cpp:546–`、`TerrainRuntime.h`、M3 revision change sets。当前 `BuildTerrainPhysicsShape` 每 tile 从所有高度拷贝129²样本，比较后复用旧 Jolt shape；compound 仍需更新。当前 pick 每次只允许一个 pending，并在鼠标释放后拒绝 callback；同步 fallback 需要在 Trace 中验证触发条件。

## Implementation Design

### 1. 输入 token 与首尾采样

将 SceneView 输入状态与 M5 session 生命周期明确分开。建议小型状态：Idle、AwaitFirstPick、Dragging、FinishPending、Cancelled。每次 MouseDown 记录 scene/entity、GUID、snapshot/edit revision、camera/view generation、press screen position 和唯一 input generation，捕获 mouse；使用固定 request token（request ID、screen position、camera/view/scene identity、expected render version、local hit、时间）而不是回调时重新读当前 mouse position。首 dab 必须来自有效的按下 hit；MouseUp 即使在第一次 GPU 回调前到达，也可进入 FinishPending 等待该已发请求完成，若命中且上下文仍有效，Begin→Apply 首 dab→Finish，生成一笔短操作。MouseUp 不再无条件立即取消 pending；有界超时/窗口失效/scene switch 则取消并提示，不永久等待。

Dragging：记录最新鼠标位置以及受限的有序采样路径。先 CPU Raycast 当前 Working（owner thread）或已发布 data，再以 GPU ID depth test 进行可见性确认。现有单 pending 可先保留，但不能静默丢所有 move；pending 时合并最新尚未处理的 position（保留必要的路径断点，禁止无界积压）。收到有效 callback 立即消费它对应的位置，并安排下一个已缓存样本；不要读当前 mouse pos 代替回调的 hit。释放时冻结输入范围，只处理 release 之前已排队/已接受样本，处理完成才 Finish；release 后 move 不入当前笔，新的 press 不复活旧 generation。对 Esc/capture lost/context conflict，Cancel 立即无效化 token 和 M5 preview，晚回调只丢弃。

### 2. 遮挡策略与性能取舍

保留现有 GPU Pick ID 对普通 mesh 遮挡的判断。不能因为 CPU Raycast 能命中地形就认为前方无其他物体。当前 GPU ID 可能对应上一帧的 terrain preview，尤其快速变形；从现有 picking pass/Readback callback 携带实际 scene/view/frame/terrain version 或在提交时捕获等效 token，拒绝不匹配 generation/无效 camera transform 的结果。若只是同一有效 preview lineage 的轻微版本落后，是否允许以该屏幕位置重新 raycast 当前 Working 必须明确验证遮挡；无法证明则重新请求，不能假装精确。处理选中 entity 变化、普通遮挡、视口移动、camera transform、无命中、terrain disabled。每次无效/遮挡点调用 `BreakStrokePath`，防止跨不可见区域连线。

距离插值不能把两个可见端点直接当作中间全可见。如果采样跨越可能遮挡区域，至少对中间路径做有界可见性确认（优先利用现有同一 ID attachment 的多点读取/批量 query；没有支持时仅在有效连续 sample 范围内插值，长间隔主动 break）。不可通过删除所有 GPU 读回来“优化”。先做 Trace：request 到回调 p95、pending frames、sync fallback count、accepted vs dropped samples、click-to-visible。若连续拖动已满足目标，停止扩展；若 GPU latency 是实测瓶颈，优先复用一帧已有 ID pass，一次 request 批量读取多个位置，避免为每点重新提交/同步；或使用项目已有可靠 CPU scene picking/空间加速结构（若有且支持实际遮挡）替代普通 mesh 判断。没有可靠设施则保留异步 GPU gate，把高级 CPU occlusion 作为 follow-up。禁止新增每 dab `ExecuteCommandBufferSync`；无 active render frame 时延后到下一合法帧或明确返回 unavailable，不阻塞 UI。

### 3. Collision 只消费正式 height change set

M3 change set 仅由成功 publication 产生。`Physics3DWorld` 在既有同步/派生安全点读取目标 immutable snapshot 与 `from/to_revision`；若上一次 collision ready revision 能与 change chain 对齐、layout/spacings 相同，合并 height dirty rectangles→tile 集（使用 TerrainDirtyTiles，height vertex 影响共享边界两侧）。没有 height dirty 的 weight/mask/recipe-only publication，复用完整 collision shape 并推进逻辑 revision，保持状态 ready 语义（不能错误报告 geometry stale）；transform/enable/scale 等既有场景状态独立处理。切换 layout、外部 reload、丢失 change chain、首次构建采用全量 fallback。

`BuildTerrainPhysicsShape(data, previous, candidate, dirty_tiles)` 的增量分支：对未变化 tile 直接复用旧 Jolt HeightFieldShape 和不可变 source payload（可使用 shared tile source refs，避免复制129² samples 来比较）；对 dirty tile 重新提取准确129²样本、Build shape，并执行现有 finite/no collision/quantization error ≤9.5mm 检查。不能通过改变采样精度绕过该限制。保留旧 shape 直到所有候选 tile 成功，最后按现有 static compound contract 构造完整 compound 并在 physics 安全点替换；不要求 Jolt compound 原位部分更新。若任何 tile/compound 创建失败，保持旧有效碰撞并报告 stale/failed 及 target revision，不把半成品挂入 world。复用未变 tile 时保留 max height error 统计；记录 reused/rebuilt/source copied bytes/compound rebuild count。对于多个共享 GUID instance，优先使用既有资产/shape共享设施（若有），不扩大到完整 physics cache 重构。

预览期间 collision stays at published revision；SceneView Brush 使用 CPU Working raycast，不靠 stale collision。进入 Play/Simulate 前取消 preview，并遵循现有 derived readiness 策略，不能让未提交地形参与游戏物理。Undo/Redo 和快速多次 Commit 的 collision revision chain 要正确，允许 coalesce 到最新正式目标，但不得使用过期 delta。

### 4. 最终性能目标与验收矩阵

以下为目标，不是已实测结果。以用户实际 Windows 开发机、相同编译模式/场景/帧模式做对照；默认采用有 VSync/无 VSync 两种记录，p95 依据相同 workload 重复≥3次。使用最小 1025² 与2049²场景：radius 8/32/64m（换算到实际 sample spacing）、连续128 dab、短 click、跨多 tile 长笔、protected mask、Smooth radius/iterations、Paint。额外真实项目场景确认材质/阴影/多实例。

| 指标 | 初始目标 / Gate |
|---|---|
| 视觉反馈 | accepted dab 后下一可见渲染帧显示；按下至可见 p95 不超过正常流水线+2帧的目标，记录 GPU readback 占比；若硬件/引擎固有限制超出，说明真实测量及改进计划，不能声称达标 |
| CPU brush | 默认小/中局部 brush 每帧 apply+patch packing p95 ≤4 ms 的初始目标（60fps预算），无逐 dab 全量 scan；大 ROI 按实际 footprint 有界 |
| MouseUp | 不重放 stroke；默认短/中笔提交 CPU p95 ≤16.7 ms 初始目标，边界全量 hash/资产封存开销分别报告；不得出现秒级 stall |
| 历史 | 1025²、2049²各连续200笔、累计 >4096 dabs；常规 delta 随实际块数增长、预算满继续编辑；真正 recipe 上限有显式 checkpoint 路径 |
| GPU | 稳态局部高度/权重只上传改变通道的 dirty blocks，copy bytes + padding 可解释；无 per-dab texture recreation / sync GPU wait；LOD error/bounds 正确 |
| Collision | brush drag 期间0次 rebuild；weight/recipe-only 0次 rebuild；局部 height commit rebuild tiles 等于或保守覆盖正确 dirty tiles，其他 tile reuse |

性能目标未达到时先给出 Trace 与瓶颈（如剩余发布全量 hash、资产克隆、首建 preview、GPU pipeline 延迟），在本 milestone 做最小必要优化；若须更大重构，保持 BLOCKED 并交由用户决定是否接受新的阈值。正确性 Gate 不可豁免。实际延迟应以测量帧序列而非 UI 宣称实时判定。

### 5. 最终测试列表

- CPU：原算法/新核、局部 Smooth halo、protected mask 4顶点、Undo exact bytes、no-op、预算边界、失败原子性；随机固定 seed property test 对照 full reference。
- Storage/AI：旧 v1、V3、有 mask/无 mask、base/recipe hash、显式 checkpoint、保存失败、外部 revision 冲突、UI/AI 交错；headless 无 GPU。
- Input：单击（GPU callback 晚于 MouseUp）、快速多击、连续拖动/转折、短暂停顿、release pending、遮挡物与重新进入、camera move、viewport resize、focus/capture lost、Esc、切场景/Play、外部 reload；记录接收样本与实际 record。
- Renderer：多 view、多 instance/GUID、多 scene 同 GUID、Depth/Color/Shadow/ID/Selection、TAA、cancel/promotion、跨 frame slot、GPU debug layer、旧包/缺失包、资源释放；通过 readback/测试 hash 或采样对照 CPU。
- Physics：跨128-cell tile 边界、四 tile 交点、峰值变化、weight-only、Undo/Redo/Play；与 full rebuild shape 查询结果/原误差门槛一致；失败保留旧碰撞。
- 构建：项目实际支持的 Debug/Development 或 Release 配置，至少完成受影响目标完整构建；在完整仓库现有 harness 中执行所有新增/旧 Terrain 测试。若没有已有自动测试，记录可重复的最小场景和步骤。

## Acceptance Criteria (Gate M6)

所有正确性测试通过，性能数据与预算目标及真实 Trace 一起记录；不再出现用户报告的普通笔划第二笔预算锁死/松开后才显示。输入首尾不丢失，遮挡规则不回归；碰撞仅在正式变化后更新，dirty tile 策略通过。将关键修改的源码路径、构建/测试命令、环境、Trace、before/after 数据、commit IDs、尚未解决限制写进 progress.Outcomes。未运行测试或无法确认帧安全不得标为 PASSED。最终交付后再将 GPU brush、streaming 等列入 Known Follow-ups，而不是本次悄悄扩范围。
