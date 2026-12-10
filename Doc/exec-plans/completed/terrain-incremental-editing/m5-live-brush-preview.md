# M5 — 实时画刷、私有预览与笔划生命周期

> 前置：M4 PASSED。此阶段才开启拖动实时反馈。CPU 局部核、Recipe、Delta Undo、正式 GPU 增量路径均应已独立通过验证。不要通过每 dab Commit 来实现实时效果。

## Purpose / Scope / Non-goals

鼠标按下建立私有会话，移动时按距离生成并立即应用局部 dab，按帧交付 GPU preview，松开只提交最终数据和一条 Undo，Esc/异常取消恢复已发布显示。保留 CPU/AI 正式发布语义和既有 Brush 算法；不增加 GPU brush、不重写 Picking（首尾时序完善见 M6）。

## Baseline / Relevant Files

`TerrainAssetEditor.{h,cpp}::BeginStroke/ContinueStroke/FinishStroke/CancelStroke/CheckSessionBoundary`；`TerrainEditSession.{h,cpp}`；`RenderView.cpp::TerrainBrushHit/RequestTerrainBrushSample/UpdateTerrainBrush/CancelTerrainPress`；M3 的 delta 与 change set；M4 的 frame-owned texture update、LOD、versioned cache；`SceneRenderPreparation.cpp`、`RenderingData.h`、`Renderer.cpp`、帧资源 retention。

## Implementation Design

### 1. 唯一笔划状态机

状态不由多个彼此独立的 bool 随意组合。尽量复用 `_stroke_active`/session 状态，必要时增加小型 enum，不做通用状态机框架：

```text
Idle -> Begin -> Active -> Finishing -> Committed -> Idle
                   |          |
                   +----------+--> Cancelling -> Idle
```

M6 可增加 AwaitFirstPick / FinishPending 输入子状态；M5 的核心事务不依赖 GPU callback 内部状态。每个 stroke 绑定 asset GUID、base snapshot identity、asset/edit revisions、scene/entity、session generation、preview sequence、画刷冻结参数。统一 owner-thread 生命周期。开始时复用 `TerrainEditSession::Begin`，只复制一次 baked working，引用 immutable base/recipe，初始化 block tracker；冻结 Brush kind、radius、strength、layer、smooth params、spacing（避免中途参数修改使 replay 不确定），保留现有 distance resampling 语义。首 dab 不再只 append 到 `_stroke_operations`：立即应用。

建议最小 session API（最终名字服从实际 M1/M3 接口）：

```cpp
bool BeginStroke(const Guid &guid, String *error);
bool ApplyStrokeSamples(std::span<const TerrainOperation> operations, String *error);
bool CollectPreviewUpdate(TerrainRenderUpdate &update, String *error);
EditorCommandResult CommitStroke();
void CancelStroke();
```

这些可以是 `TerrainEditSession` 的专用方法，不创建新的独立编辑体系。原 `Begin/Apply/Replay/ResetBase/Commit` 保留自动化和低频预览语义，底层复用相同 kernel/delta builder。按帧批量 `ApplyStrokeSamples`，只处理本帧新增 dab；保持严格采样顺序，不重复执行。每个 dab 前 preflight/保护校验与局部 rollback 由 M1/M3 负责。对于整个 stroke 失败（invalid/protected/revision conflict/预算），默认取消完整笔划；可提供明确的“提交已接受部分”交互，但不得自动静默截断。

### 2. CPU 热路径与帧预算

`ContinueStroke` 保持路径插值和 `_stroke_distance` 余量；首 dab、Break 后新起点、连续采样均走 `ApplyStrokeSamples`。仅移动产生采样（不改变现有长按静止不继续加高的行为）；不要为了视觉平滑而重排 dab、改变 spacing 或采用 frame-dependent strength。使用固定大小局部 Scratch（Smooth ROI+halo），复用容量。每次应用更新 cumulative touched blocks、frame dirty blocks、ordered op list。每帧采样处理量用实际 footprint/scratch budget，长拖动产生太多 dab 时以小型有界 pending queue 保留顺序，连续跨帧消化；队列满明确反馈/取消，不无限积压也不悄悄跳点。预估新 block delta cost 和 recipe record cost，提前拒绝不可完成笔划，避免松手后才发现普通 stroke 不能提交。默认4096 的单请求防护不能变成全 asset 累计上限；单超长 stroke 的实际资源上限清晰显示。

画刷中禁止：TerrainData 整图拷贝 per dab、全图 hash/JSON serialize per frame、构造 TerrainAsset per dab、Publish per dab、全量碰撞、WaitForGPU。`Working()` 只允许 owner-thread 读取；owner-side `TerrainBrushHit` 在活动 session 与 GUID/revision 匹配时使用 Working data（M6 完善输入和遮挡），未开始用已发布 snapshot。不能让 AI/普通运行时查询读到未提交数据。

### 3. Preview 数据协议：独立 scope 与版本

`TerrainRenderUpdate` 在 M4 基础上增加 preview tag（`scene_identity`, `base_revision`, `session_generation`, `preview_sequence`, `from_sequence`, `kind: update/cancel/promote`）；正式 asset revision 与 preview sequence 是两个命名空间。首次 preview 从精确已发布 base 建立 renderer-owned view/mirror；每帧末尾提取本帧 dirty block 的 final bytes，一次性交付独立 owning packet。不可借 `Working()._heights.data()`；frame prepare 冻结 packet，Worker/RenderGraph 使用 frame-owned refs，生命周期到 fence。

消费在固定的 frame preparation 入口（`SceneRenderPreparation` 或 M4 实际已证明的同等安全点），所有 terrain draw pass 使用同一版本。帧包采用有界 mailbox/queue，必须支持连续 chain 合并：保留最后已消费 sequence、合并 dirty blocks 的最新完整 block bytes，包含跳过中间帧时仍需要更新的全部 dirty。不能仅保留最后一帧 dirty 而丢前帧。乱序/stale generation 丢弃；缺失必要 delta 时请求/生成一次明确的 resync full preview（仅 fallback）。旧 callback/旧帧 packet 不能复活已经取消的 stroke；Cancel/Promote 是有序终止事件，不可被普通 update 覆盖。用 debug counters 显示 queued/consumed/recorded/completed preview sequence。

### 4. Renderer 选择、资源复用与 bounds

预览资产级编辑语义：编辑场景中引用同一 GUID 的所有可见实例同步显示预览（不是仅选中 entity），各自 transform 保持独立；其他场景、Play、AI/physics 只读已发布状态。颜色/深度/阴影/Picking/Selection 在编辑场景使用相同 preview generation；不能只替换主视图 color pass。仍需遵守 M4 多 scene/同一帧不同 revision 条件。

资源策略：优先复用稳定 texture generation；仅当能证明该 generation 当前及后续所有消费者都使用相同预览（旧帧读→新 copy 的顺序也成立）时，才允许原地更新，并标记 published base 的 GPU 表示暂不可独立复用。若另一个场景/旧版本 fallback 仍需要已发布资源，使用独立 preview generation（可通过已发布 GPU texture copy 或首次完整 upload 建立），在同一 GUID/layout 连续笔划间复用，不能每 dab 新建整张 texture；对未更新通道尽量复用只读资源。禁止 `_completed` 返回已被 preview 覆盖的纹理假装是原 baked 版本。以 correctness 优先的双 generation 作为无法证明原地更新安全时的默认 fallback。每笔初建成本应可观测，稳态无全量 upload。

Renderer 的 height mirror 只需要足够 LOD 更新的 CPU heights，初建一次，以 frame packets 局部更新。M4 residual cache 更新 height bounds/LOD；weight-only 无 LOD。`TerrainRenderInstance::_world_bounds`、LOD node bounds、picking bounds、阴影 culling 要使用实际 preview bounds 或保守覆盖 published+preview bounds；不能仍以旧平地 bounds 裁掉抬升的新山峰。实例 history/epoch 需要区分 preview transition 与正式 asset revision；避免每个 dab 重置全 scene TAA 或无关 instance history；按既有 temporal 机制对实际变化 terrain 做必要 invalidation，不能保留明显错位的 previous positions。检查 motion vector/TAA/selection，若已有 shader 不支持 terrain deformation motion vector，可使用已有 reject/reset 策略并记录限制，不新造完整 temporal subsystem。

### 5. Finish / Cancel / Conflict：状态闭环

**Finish**：先处理所有已接受的 pending dab（M6 定义 MouseUp pending pick）；不再 `Apply(_stroke_operations)` 重放。基于 Working + touched blocks 生成净 delta、append 一条 grouped Recipe、一次 boundary validation/hash、一次正式 `PublishEditedAsset`、一条 Undo 命令；真正 no-op 则无命令。预算准入/冲突/保护失败走统一 Cancel 并恢复显示，UI 不残留 active session（现有 Finish 在 Commit 失败时可能只 clear operations 而 session 保持 active）。Save 只允许 idle 或完成明确 commit 后。

**Promote**：Publish 成功后发 terminal packet，包含精确 new snapshot revision、最终 preview sequence 与净变化信息。renderer 确认已消费相同最终 bytes、LOD/layout/layer/hash 对应且资源版本可复用时，把 preview generation 提升为正式 generation；若最终 GPU packet 尚未消费，先补齐最后 dirty，再提升；若不同 scene 仍需要旧版按 M4 规则保留旧资源。不能同时把相同 dirty 再全量上传一次；未知/失败 promotion 从新 authoritative snapshot 做 delta 或明确 full fallback。CPU 正式 commit 成功但 GPU 失败时保持 asset 正确，报告 derived pending/failed 并可重试，不偷偷 Undo 用户编辑。

**Cancel**：释放私有 Working、recipe pending、delta tracker、pin（保留正式命令需要的 pin）；发送 terminal cancel。若 base revision 仍当前且 preview 使用独立资源，切回已发布 generation；若原地预览已覆盖 base，从 base immutable snapshot 对累计 preview dirty 区域上传原始数据/恢复 LOD（也包括已经改回 base 的触达区），不是从最后一次 frame dirty 恢复。若外部已发布更高 revision，禁止把旧 base 写回当前 generation，按最新 authoritative snapshot resync。所有 Cancel、Esc、失焦/capture lost、资产/scene/entity switch、关闭 editor/viewport、进入 Play/Simulate、project handoff、外部 revision 变化统一调用；幂等，generation 前进，晚到 packet/pick 失效。

### 6. UI 与反馈

显示 `Editing preview`、实际 stroke dab/touched blocks、history used/limit、estimated delta bytes、derived preview seq / pending，区分“预览未提交”“已提交但渲染/碰撞等待”“冲突/真实预算失败”。不要把预览标成已保存，不要每帧 RefreshHistory 或重建 UI widget；只在状态改变/正式发布时刷新。Undo/Redo/Save 在活动 stroke 时按明确策略先取消（Save 可先提示），AI 并发外部修改触发 revision conflict；不自动合并两个 writer。

## Validation / Acceptance Criteria (Gate M5)

- 按下/拖动 Raise/Lower/Flatten/Smooth/Paint，在下一可见渲染帧（允许既有 pipeline 延迟）持续反馈；release 不重放整条 stroke；Trace 证明无 per-dab full scan/hash/serialize/asset publish/GPU sync；一个 stroke 一条 command 和 recipe record。
- 拖动 200 笔、快速连续多笔、长稀疏笔划、高低分辨率、weight-only，显示与最终 baked 一致；预览无碰撞重建、资产 revision 不变、Save/AI query 不读 working。
- Esc、捕获丢失、切换 scene/asset/selection、Play、关闭窗口、Commit 预算失败、protected 冲突、外部 reload，均正确恢复最新版；preview packet 乱序/延迟/取消后到达不复活；无 pin/staging/texture 泄漏。
- 多 view/共享 GUID 多实例、不同 scene 同 GUID、shadow/depth/pick/selection 均显示正确版本；DX12 debug layer clean，FrameSlot wrap 和多线程开关测试；promote 成功不全量重复上传。
- 当前 M6 尚未修复的 quick click/末尾 pick latency 单列为已知前置，正常稳定拖动必须实时通过；不得用其掩盖 M5 事务失败。编译/测试/Trace 记录后进入 M6。
