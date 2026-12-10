# Progress — Incremental Terrain Editing

## Current Milestone

全部 Milestone 完成。M6 — PASSED（非交互 Gate）；用户明确豁免前台/交互测试与性能数据，均未记作已测或性能通过。

## Progress

| ID | 状态 | 证据 |
|---|---|---|
| M1 | PASSED | 见下方 2026-12-10 最终验证记录；受影响源码完整 Debug 构建通过，两个 Terrain smoke 通过 |
| M2 | PASSED | Debug 构建；5 个 Terrain CPU/Automation smoke 全通过；V1 无/有 Mask migration、V3 save/reopen、4097-record replay、2049² binary base、坏 sidecar fail-closed、Checkpoint Automation grant/Undo/Redo；真实 UI 确认/取消及性能 Trace 按用户指示豁免 |
| M3 | PASSED | Full Debug build；五个 Terrain CPU/Automation smoke；1025² 200 笔 + prefix eviction、2049² exact Delta Undo/Redo、change-set revisions、non-Undo rejection/grant/history clear；前台确认/取消按用户指示豁免 |
| M4 | PASSED | TerrainLodSmoke 4734/0；TerrainRenderSmoke GPU 两路径 6579/0 与 4481/0；完整 Debug build 成功；DX12 debug validation errors=0 |
| M5 | PASSED | Session 批次与 200 dab 一笔测试；DX12 offscreen preview/cancel/promote 与共享实例；完整 Debug build；前台与性能验收豁免 |
| M6 | PASSED（用户豁免交互/性能） | exact-chain dirty collision tile、权重-only 零几何重建、缺链 full fallback、反向/正向高度变更；CPU/Jolt 1556 checks；最终完整 Debug build 通过。SceneView 输入只源码审查/编译，不声称实际手势验收 |

## Decision Log

- D01：保留 immutable TerrainAsset / AssetSystem 发布边界，预览是私有候选，不做逐 dab 发布。
- D02：复用现有 EditorCommandManager；按项目统一地形预算与全局历史前缀淘汰，禁止删除中间命令。M1 使用临时仍为快照的最终预算接口；M3 换成 Delta。
- D03：Recipe v2 采用不可变共享 base + 分组 operation 记录，native sidecar 分离 binary base 与有界记录。保存边界序列化；兼容读 v1，不保证旧版本引擎读新格式。算法版本 v1 不随存储升级改变。
- D04：默认不自动 rebase，不默默删除 Recipe。持久化达到真实上限时明确提示并提供显式 Checkpoint（可归档）。单次工作预算和持久化限额分离。
- D05：优先 CPU 局部 Kernel，64×64 非重叠 Undo block 作为首选；地形物理 tile 仍为128 cell，LOD patch 为16 cell，不强行统一粒度。
- D06：GPU stable cache + 单队列有序更新 + 版本缺失全量 fallback；不能凭 GUID 复用就忽略旧帧。共享 GUID 的所有可见实例在编辑场景同步预览，其他场景/Play/AI 只读已发布状态（必要时独立预览纹理资源）。
- D07：保留 GPU 遮挡判定，先修首尾和版本问题，不强行新建 CPU mesh raytracer；用测量决定是否进一步降低 readback。
- D08：按用户指示跳过 M1/M6 的性能采样和 Tracy 对比；不填写推测的耗时数据，完整保留正确性、原子性和 Debug 构建 Gate。
- D09：用户明确豁免 M2 Checkpoint 确认/取消的真实 Editor UI 输入验收；Automation checkpoint 授权与可撤销行为仍按 smoke 实测，UI 确认框只记录源码检查，不声称交互通过。
- D10：M3 将 64×64 block 的半开 clipped rect 列表加到现有 `TerrainEditResult`；ordinary Apply 从单笔操作 footprint 生成候选块，跨 session batch 只比较上一版 net-dirty 块与本批 changed 块。全地形 replay/reset 或 metadata 变更使用原有 snapshot fallback。
- D11：M3 普通 Undo command 保存 packed before/after patch、hash/revision 与 immutable Recipe refs；历史 cost 按本命令 Delta + 新 Recipe version/vector refs + 首次创建的 base 计，不对每条普通笔划重复计完整 snapshot/base。超预算默认拒绝；显式 UI/Automation non-Undo publish 成功后才清空全局命令栈。
- D12：M3 change set 随新不可变 `TerrainAsset` snapshot 持有，不持久化/反射、不新增全局 queue。它记录 from/to snapshot revisions、source/target baked hash、dirty blocks 和 metadata fallback flags；revision pair 与 `AssetPublishedEvent` old/new 字段核对。
- D13：用户明确要求跳过前台验收；M3 non-Undo UI confirmation/cancel 保留实现与 CPU/Automation 证据，但 UI input 未测，不作为 PASS 依据。M3 的 CPU、Automation 和 Debug build Gate 独立通过后允许进入 M4。
- D14：用户再次明确跳过前台验收；本阶段不做 Editor UI 手动操作。TerrainRenderer/DX12 的 GPU correctness smoke、CPU LOD 对照和 Debug build 仍按 M4 Gate 执行。
- D15：M4 只在当前 frame producer 确认所有先前已开始帧均 sealed、目标 change set 严格连续且 renderer 当前 generation 与源 revision/hash 相同时原位更新。否则创建独立完整 generation，避免旧快照或未封帧读取者看到混合数据。
- D16：使用新增 `Texture2D::UpdateRegion` 的最小 mip-zero 非压缩 2D 路径；DX12 staging 经 `D3DCommandBuffer::RetainResource` 保留至实际 command-buffer fence，不使用 frame-age 清理。
- D17：TerrainRenderer 的 `_cpu_hash` 仅在全量建 generation 时计算；连续增量后设为 0（diagnostics unavailable），不以 TerrainContentHash 冒充 serialized payload hash，也不在每次编辑时全量序列化。
- D18：DX12 device 不支持 `ID3D12InfoQueue1` callback，M4 smoke 使用项目既有 InfoQueue polling transport；debug layer 下两项完整 GPU 验收均 errors=0。GBV 未作为 M4 Gate 启用；未做前台/交互操作。
- D19：M5 每个 owner-thread 帧批次更新私有 Working 并导出 owning block packet；Renderer 为编辑场景/同 GUID 实例创建独立 preview generation。Cancel 丢弃，Promote 仅在发布 change set 与最终 sequence 精确匹配后复用 generation。未采集 Tracy/性能数据；按用户豁免前台交互。
- D20：M6 保留单 pending GPU ID readback 及普通几何遮挡语义；输入 token 必须捕获请求位置和 scene/view/revision 身份，释放后只消费释放前已接纳样本。取消通过 generation 作废晚到回调。
- D21：M6 碰撞增量只在 exact collision-applied revision → target change-set revision/hash 连续时采用 dirty tiles；缺链、布局改变或初始化走全量安全 fallback。权重/Recipe-only 更新推进逻辑 applied revision 并复用现有 compound。
- D22：按用户要求不做前台/交互测试；SceneView input 本轮以调用链审查和 Debug 编译作为代码验证，未执行手势、GPU pick 时序或可视验收。用户也豁免性能数据/Tracy，不记录为性能通过。

## Surprises & Discoveries

- 静态：v1 hex 令 2049² 的 base 本身超过 Recipe metadata 限额；并非仅 Undo 64 MiB。
- 静态：命令历史目前按 session context 单独计费，UI/Automation 可能不共享 lineage；Undo 不释放字节，新 Execute 成功前 Redo 不清理。
- 静态：保护 Mask 校验不是简单 ROI 裁剪；它覆盖相邻四顶点和所有 mask/weight 通道，并拒绝 metadata 降级。
- 静态：LOD 父节点存在相对本节点 coarse triangle 的误差；只聚合子节点误差会漏算。
- 静态：MouseUp 会使未完成 GPU Pick 回调无效，快速 click/尾部采样须测试。
- 上述均未进行运行时验证。
- 当前完整 checkout 有可用的 `build-debug` CMake preset、`F:/AiluEngine/build/debug` 缓存和 `TerrainAuthoringSmoke` / `TerrainEditSmoke` targets；旧 Blocker 中“当前执行环境只有源码快照”不再成立。build cache 的 `CMAKE_HOME_DIRECTORY` 指向当前 OneDrive checkout。
- 实际源码与 M1 baseline 的关键行为一致：`ApplyTerrainOperations` 每个普通 operation 都全量 `ValidateTerrainData`，Smooth 每个 iteration 复制整张高度图，batch diff 扫描完整高度/权重/Mask 网格；TerrainEditCommand 在独立 `TerrainHistoryBudget` 中计费，命令管理器仍用 `std::stack` 且不可淘汰前缀。
- 用户明确放行性能数据采集，因此没有记录基线/前后 p50/p95/max，也没有加入 Tracy zone/counters；本次只以算法输出、事务语义、历史上限和构建/Smoke 结果验收。
- M1 实际改动：Smooth 每轮只冻结写 ROI+halo（保留额外 rolling-sum 读取列和边界 clamp），预算改按 ROI/halo 访问和 scratch 估算；普通 operation 不再逐 dab 全量校验，批次末统一验证；净变化 diff 只扫描 operation dirty rect 并集；protected guard 逐 dab 只扫描受影响 cell 及四邻高度 cell，metadata 仍全局检查；source/output candidate 事务与发布边界未变。
- M1 实际改动：EditorCommandManager 的 Undo/Redo 改为双端序列，terrain command 提供保留字节 cost；准入模拟清 Redo 和最短全局 Undo 前缀淘汰，仅成功 Execute 后才生效。Terrain UI 默认 session 与 Automation 注册使用同一个共享 lineage/budget；项目/命令 clear 释放命令和共享 lineage。淘汰命令数通过 commit message 和 Terrain UI 显示。
- 旧预算错误 `terrain_history_budget` 来自修改前 Commit 源码和既有 smoke 断言；没有在本轮变更前重跑旧二进制，故记录为源码/测试合同而非本轮实测复现。新行为已在新版本实际验证。
- M2 实际改动：TerrainAsset 独立持有 `shared_ptr<const TerrainRecipe>`；base 和 record 不可变共享。新 Apply append 一个按笔分组的 record，Begin 不读取/解码 Recipe JSON，Apply 不复制整份历史 operation 列表或序列化；V1 JSON 只留在 document DTO 作为 schema1/2 migration input。V3 baked manifest 引用 `.alterrainrecipe` 内容寻址 sidecar，header/section 长度显式 little-endian；baked payload 与 V1 schema语义不变。
- M2 实际改动：V2 sidecar base metadata、binary baked base payload、record metadata 分开限长；编码前检查 records 估算，record 操作累计上限100万、记录16384、每 record 4096 ops；replay 按4096 op批处理并先估算全 Recipe footprint，失败不替换输出。Replay结果 dirty/count 从 base 到最终 candidate净差异计算；保存/加载的 base、sidecar、manifest hashes 校验。
- M2 实际改动：Terrain UI History 现在按 record 显示；同 record多 dab显示为一笔 stroke并显示 dab数，toggle/重排只替换记录引用，`Use Parameters`仅对单操作 record开放。新增显式 UI Checkpoint/Rebase确认入口；Automation提供 V2 records输入和统计输出，V1 flat recipe仍可读/使用；新增需 destructive_write 的 `terrain.checkpoint`，走现有 TerrainEditCommand，保持可Undo。
- M2 设计约束发现：反射 `_recipe_json` 字段在 V3 manifest 内仍序列化为空字符串，以保留旧 schema 1/2 reader/reflection field compatibility；V3 读取会拒绝非空 inline recipe，Recipe权威内容只可能来自 sidecar。这避免破坏旧 manifest 解析且没有双份 Recipe 数据。
- M2 源码差异：当前完整 checkout 与计划一致地仍使用 `TerrainData::_recipe_json` 单字符串权威；Begin 每次反序列化 V1，Apply 每批复制 flat `_operations` 并完整 Serialize，base 用 `payload_hex`；`TerrainAssetDocument` schema 1/2 分别代表无 mask/有 mask baked payload，没有 recipe sidecar。AssetSaveResult 已支持 `_native_sidecars` 多文件列表，因此暂未发现需要扩展通用 AssetStorage 的证据。
- Recipe 字段经 `TerrainEditSession`、TerrainAssetEditor、AutomationTerrainService/Analysis、AssetHandler、CPU payload accounting 和多项 smoke 直接访问；M2 必须一次迁移这些 owning paths，不能只改 codec 或保留 JSON 与新 Recipe 双权威。
- 当前 `TerrainAsset` 只封存 `TerrainData`，没有独立 authoring Recipe owner；schema mask-version 判断把 `schema_version==2` 与 payload masks 绑定，V3 必须新增显式 recipe descriptor 并按 payload 内容判断 mask 语义。
- 最终 M2 复测发现 `TerrainAuthoringSmoke` 的 record-disable fixture 在 reorder 后仍从旧顺序读取 record，实际禁用了 Flatten 而非 AddHeight；仅修正测试 fixture 引用后重建并复跑通过，Replay 实现未修改。
- M2 最终源码核对：`TerrainEditSession::Begin` 直接取已封存 Recipe ref 或只在首次编辑时从 baked 建 base；普通 `Apply` 追加新 record/ref，不调用 V1 JSON decode 或全量 encode。V1 序列化仍用于显式兼容 replay/hash 检查，持久化 V2 sidecar 编码只发生在保存/显式检查边界。未采集性能 Trace，按用户豁免记录。
- M3 源码差异：M1 实际 `TerrainEditResult` 仅提供单个 bbox rect，不能按计划假设直接记录稀疏 touched blocks；已在 Authoring 净变化对比中增加 64×64 block lists，并覆盖稀疏双点和内部 block seam 测试。
- M3 实际实现进度：普通 Apply 的 Commit 通过 `_last_result` 净 block 集捕获 before/after raw byte patches；`TerrainEditCommand` 的 Delta mode 不持有完整 `TerrainAsset` 快照，Undo/Redo 校验 baked hash、Recipe identity 和 patch expected bytes 后在当前正确 snapshot 上应用反向/正向 bytes，再发布新封存对象。Replay/ResetBase 仍走受限 full snapshot fallback。
- M3 实际实现进度：ChangeSet 写入候选 `TerrainAsset` 的 runtime-only 成员；from/to 使用 `AssetRegistry::CommitCandidate` 当前 `next->_revision = previous->_revision + 1` 事实，并由 smoke 对照 `AssetPublishedEvent` `_old_revision/_new_revision`。Renderer 消费尚未开始（属 M4）。
- M4 源码审计确认 `Texture2D::SetPixelData(offset)` 只是 CPU mip memcpy，后续 `Apply()` 会重建原生纹理；DX12 原生全量 upload 也每次新建纹理，原先无 2D 子矩形传输接口。M4 新增 narrow region API 后，DX12 使用 footprint 对齐 staging + `CopyTextureRegion`，并由 native command buffer fence 保留 staging。
- M4 帧调用链：`Renderer::BeginFrame`/`GraphicsContext::BeginSubmissionFrame` 建立 producer；`Renderer::PrepareSceneRenderData` 在该帧 ScenePreparation 后调用 `TerrainRenderer::PrepareResources`；所有绘制命令之后 `SealSubmissionFrame` 关闭 admission，Worker 按 ingress sequence 录制/提交。原位 copy 的 safety guard 检查 protocol snapshot 中所有更早帧均已 begun+sealed；当前 frame 内若源 generation 已使用则退回新 generation。
- M4 实际实现：增加 mip-zero、单 mip、非压缩、非数组 `Texture2D::UpdateRegion`；DX12 使用 aligned footprint staging、CopyTextureRegion 和 resource-state tracker，并用 `D3DCommandBuffer::RetainResource` 保留 staging 到真实 command-buffer fence。连续 change set 的 height/weight dirty blocks 做区域更新；来源缺失、revision/hash/layout 不连续、metadata/layout 不兼容、此前帧未 seal 或当前帧源 generation 已用时走独立 full generation。成功升级后移除旧 ObjectId aliases，避免 cache 随 revision 数无界增长。
- M4 实际实现：每个非叶 LOD node 缓存 256 个 coarse-cell residual；局部更新重算相交 coarse cells、leaf extrema 和 bottom-up parent error/bounds。ScenePreparation 使用 64×64 height-block extrema 更新可信连续版本 bounds，无法证明来源时 full scan/build。
- M4 验收结果：`TerrainLodSmoke` 4734 checks/0 failures。offscreen `TerrainRenderSmoke --m3-authoring` 6579/0，覆盖共享实例、height-only、weight-only、weight Undo/Redo、generation 复用及异步/同步提交模式；常规 `TerrainRenderSmoke` 4481/0，覆盖缺 change-set 的 full fallback、相机 LOD seam、multi-view/shadow。DX12 NativeValidation 分别完整覆盖 90/63 frames、errors=0；未做 GPU texture 原始字节 readback，使用实际 raster capture 与独立 CPU surface/depth/albedo oracle 验证结果。
- M4 发现与处理：首次定向编译缺少 `GpuCommandWorker.h` 完整类型依赖，已补直接 include。设备不支持 InfoQueue1，切换到既有 InfoQueue polling transport。首次 PaintLayer 选中的 layer 在测试区域原本已占满，未产生权重变化；改为另一稳定 layer GUID 后 weight patch 与 GBuffer 验证通过。GBV 未作为 Gate 启用；性能数据和前台测试按用户指示未执行。
- M5 实际实现：TerrainEditSession 新增 stroke batch、累计稀疏 Delta 与 dirty block 收集；每批不发布，Commit 才追加单一 Recipe record/Undo。Editor 冻结操作参数、首 dab 与距离采样批次即时 Apply；renderer mailbox 合并 owning block bytes，状态携带 queued/consumed/recorded/completed sequence。预览 generation 与正式缓存隔离，按 scene+GUID 仅影响编辑场景；commit 校验 change set 后 Promote，否则 Cancel/fallback。没有把 M6 的 MouseUp pending-pick 修复提前混入 M5。
- M5 源码差异：原计划建议逐 dab 的完整提交明确不采用；代码按每个输入回调/帧批量应用，避免每 dab 发布/记录/Hash。200 dab CPU smoke 分成有序批次并检查连续序号、单 Recipe 记录及最终内容；GPU offscreen smoke 验证共享实例可见、取消与 Promote 无视觉跳变。前台 pick/手势测试按用户明确要求跳过。
- M6 调用链审计：SceneView 每次只发单个 GPU Pick；pending 时仅保存最新 mouse position；MouseUp 立即 Finish 并使 generation 失效，故晚于 release 的首/尾回调被丢。回调走 Application dispatcher，GPU readback worker 不访问 Scene/UI。Physics3DSystem 目前不传 TerrainPublishedChangeSet；shape builder 即使复用相同 Jolt heightfield，也复制/比较每个 129×129 tile 并总是重建 compound。
- M6 验收差异：原 SceneLifecycle smoke 发布未带 change set 的新快照，首次运行正确进入全量 fallback，未验证增量分支；测试随后改用精确 revision/hash/dirty-block change set，并增加 weight-only、缺链 fallback、反向/正向高度链覆盖。扩展后 CPU/Jolt smoke 通过。
- M6 实际实现：Physics3DSystem 以 collision applied revision/content hash 与新 snapshot 的 change set 做 exact chain 校验；连续高度变更将半开脏块映射为共享边界扩张后的 128-cell tile 集。未变 tile 共享 immutable source 与 Jolt shape，weight/recipe-only 只推进逻辑 revision。缺链/布局或 metadata 变化走原全量校验/构建 fallback；增量 tile 仍验证布局和新 tile 样本，compound 只在高度 tile 真变时整体重建。
- M6 实际实现：SceneView pick callback 固定 request id、请求本地点、camera pose、view/output size、scene/entity/revision/generation；pending 输入只保留一个最新位置，跨未采样路径先 BreakStrokePath。MouseUp 进入 finish-pending，处理 release 前最后请求后再提交；Escape、上下文变化或 120 帧 pending 超时会 Cancel 并使晚回调失效。GPU ID 遮挡 gate 保留。用户明确豁免前台/交互测试，因此该路径只做源码调用链审计与 Debug 编译，不声称手势运行时验收。
- M3 初次长回归记录：Authoring 8313/0；Edit PASS 720 checks，1025² 连续200笔、前缀淘汰、64 MiB约束、2049² Delta commit/Undo/Redo；Automation 105、M5 Authoring16713、M5 Automation114 均通过。该轮早于后续 ChangeSet from/to 与 explicit non-Undo 分支新增；必须最终重建/复测，不作为当前源码最终 Gate。
- M3 最终实现：`TerrainPublishedChangeSet` 随新 Terrain snapshot 存储；Edit smoke 验证源/目标 hash 与精确 `AssetPublishedEvent` revision endpoints；Undo/Redo 分别发布反向/正向 dirty blocks。
- M3 最终 non-Undo 语义：普通 over-budget Edit/Automation 默认拒绝且不发布；Automation 需要 `safe_write` 方法权限和额外 `destructive_write` grant；授权后直接走现有 owner-side `PublishEditedAsset`，只有发布成功才清空全局 Undo/Redo。Editor 使用现有确认弹窗，取消关闭私有 candidate。此 UI 输入未实测，用户明确豁免前台验收。
- M3 Automation 用例首次仅给 destructive grant，RPC 被方法级 safe_write policy 拒绝；测试 host policy 修正为 safe_write + destructive_write 后通过，生产权限逻辑未放宽。
- M3 前台尝试：隔离 Editor 在 windowed 模式启动；Computer Use 返回未获准控制该 Editor，随后用户明确要求跳过前台验收。仅关闭本任务启动的隔离进程，没有操作既有用户 Editor 会话。

## Validation

| 日期/Commit | Milestone | 命令/环境 | 结果与证据 |
|---|---|---|---|
| 初始 | Baseline | 源码静态核对：上传 zip SHA-256 见 README | 未运行，未编译 |
| 2026-12-10 | M1 | 源码核对 + 用户豁免性能数据 | 实现中；等待 Debug 构建与 TerrainAuthoringSmoke、TerrainEditSmoke |
| 2026-12-10 | M1 | `cmake --build --preset build-debug`；Debug `TerrainAuthoringSmoke`；`TerrainEditSmoke` (CPU-only) | build-debug exit 0；Authoring 8297 checks / 0 failures；Edit PASS 149 checks；默认 1025² 20 strokes，history bytes first=33,589,694, retained after 20=50,413,495 (≤67,108,864); mixed zero-cost command prefix eviction visible; Undo/Redo/new Execute clears Redo; reports: `F:/AiluEngine/TestArtifacts/TerrainIncrementalM1-20261210-05/`; `git diff --check` clean |
| 2026-12-10 | M2 | Source audit: `TerrainAsset`, `TerrainAuthoring`, `TerrainAssetHandler`, save-sidecar flow, callsite search | 当前行为与计划 V1 baseline 相符；`AssetSaveResult::_native_sidecars` 支持多个 sidecar；未修改 Recipe source yet |
| 2026-12-10 | M2 | `cmake --build --preset build-debug`; targeted build of all five affected Terrain smoke targets; five acceptance smokes; `git diff --check` | Full build exit 0; targeted build exit 0; Authoring 8310/0 (4097 records, reorder/disable, 2049² V2 base, corrupt/truncated codec); Edit PASS 173 (V3 save/reopen, schema1 no-Mask + schema2 Mask migration, sidecar truncation fail-closed, save failure and 1025² bounded history); Automation PASS 105 (V1/V2 schema, base conflict, checkpoint destructive grant/Undo/Redo); M5 Authoring 16713/0; M5 Automation PASS 114 (Mask sidecar Undo/Redo + Scatter); `git diff --check` clean. Artifacts: `F:/AiluEngine/TestArtifacts/Terrain/TerrainIncrementalM2-20261210-final-authoring-rerun/`, `.../TerrainIncrementalM2-20261210-final-edit/`, `.../Terrain/M4/TerrainIncrementalM2-20261210-final-automation/`, `.../Terrain/TerrainIncrementalM2-20261210-final-m5-authoring/`, `.../Terrain/M5/TerrainIncrementalM2-20261210-final-m5-automation/`. Real Editor checkpoint confirmation/cancel and Tracy trace were explicitly waived; not claimed as tested |
| 2026-12-10 | M3 | Targeted five smoke targets + `cmake --build --preset build-debug`; `git diff --check` | Full build exit 0; targeted build exit 0; Authoring 8313/0 (sparse blocks); Edit PASS 732 (change-set commit/Undo/Redo revision pairs; 1025²×200 oldest-prefix eviction, 66,807,468 B ≤67,108,864 B; 2049² exact Delta Undo/Redo; default non-Undo reject/cancel and explicit publish/history clear); Automation PASS 108 (checkpoint; over-budget default reject; safe_write-only deny; dual grant success/clear history); M5 Authoring 16713/0; M5 Automation PASS 114. `git diff --check` clean. Artifacts: `F:/AiluEngine/TestArtifacts/Terrain/TerrainIncrementalM3-final2-authoring/`, `.../TerrainIncrementalM3-final2-edit/`, `.../Terrain/M4/TerrainIncrementalM3-final3-automation/`, `.../Terrain/TerrainIncrementalM3-final3-m5-authoring/`, `.../Terrain/M5/TerrainIncrementalM3-final3-m5-automation/`. Non-Undo UI confirm/cancel explicitly waived; not claimed as tested |
| 2026-12-10 | M4 | `cmake --build --preset build-debug --parallel 8`; `TerrainLodSmoke`; `TerrainRenderSmoke --m3-authoring`; `TerrainRenderSmoke`; `git diff --check` | Full Debug build exit 0; LOD 4734/0; incremental channel selection + Paint Undo/Redo + synchronous mode GPU smoke 6579/0; full-generation fallback + camera LOD seam + multi-view/shadow GPU smoke 4481/0; debug-layer NativeValidation errors=0; diff check clean. Artifacts: `F:/AiluEngine/TestArtifacts/Terrain/M4/TerrainIncrementalM4-20261210/gpu-m4-sync-final/`, `.../gpu-m4-fallback-lod/`, fixture `.../fixture/`. No raw GPU texture-byte readback; end-to-end raw GBuffer/depth captures were checked against independent CPU oracles. Frontend/interactive tests and performance data waived; not claimed as tested |
| 2026-12-10 | M5 | `TerrainEditSmoke`; offscreen `TerrainRenderSmoke --m3-authoring`; `cmake --build --preset build-debug --parallel 8`; `git diff --check` | Edit smoke PASS 744 checks, including 200 ordered dabs in frame batches, contiguous preview sequence, one Recipe record/Undo and final baked hash. Offscreen DX12 preview smoke PASS 6782 checks: async update on shared same-scene GUID instances, preview depth changes before publish, cancel restores exact published depth, synchronous update and Promote reuse without depth discontinuity; NativeValidation errors=0 over 135 frames. Full Debug build exit 0; diff check clean. Artifacts: `F:/AiluEngine/TestArtifacts/Terrain/M5/TerrainIncrementalM5-20261210/edit-smoke/`, `.../render-preview-fixed/`. Frontend/interaction and performance data waived; not claimed as tested |
| 2026-12-10 | M6 | `cmake --build --preset build-debug --target TerrainPhysicsSmoke Editor --parallel 8`; `TerrainPhysicsSmoke`; final `cmake --build --preset build-debug --parallel 8`; `git diff --check` | Targeted Debug build exit 0; CPU/Jolt smoke PASS 1556 checks; final full Debug build exit 0. Exact height change set: 1 rebuilt/3 reused, 66,564 source bytes copied, 1 compound; weight-only: 0 rebuild/0 copy/0 compound; missing chain: full-copy fallback; reverse/forward height publications: one tile each. Existing seam/shape lifetime checks passed. Artifact: `F:/AiluEngine/TestArtifacts/Terrain/M6/TerrainIncrementalM6-20261210/physics-acceptance/`. No frontend/interaction or performance validation per user waiver. `git diff --cached --check` reports trailing whitespace in pre-existing staged generated `SceneSettingsWindow.gen.h` and `SceneStreamingWindow.gen.h`; neither is part of this task and was left unchanged |

填写模板：分辨率、笔划类型/半径/dab 数、编译模式、硬件、帧流水线模式；Tracy capture/截图/日志路径；测试总数/失败数；相关代码提交。没有运行结果不要填写 PASS。

## Blockers

- 性能数据由用户豁免；不得将其记作已测或性能通过。
- M2 中真实 Editor Checkpoint 确认/取消输入与性能 Trace 未执行，按用户明确指示豁免；Automation checkpoint 权限拒绝及 Undo/Redo 有 CPU smoke 证据。未验收 UI 双主题交互。
- M1 UI/Automation 共享 history 的双入口联动未做 Editor 原生交互验收；共享预算/lineage 通过同一命令管理器和 CPU history smoke 验证。
- M3 non-Undo Editor front-end confirm/cancel 未做真实 input 验收；按用户明确指示豁免，不写作已测。
- 后续前台/交互测试由用户明确要求跳过；M5/M6 继续执行 CPU、build、Automation 或离屏 GPU Gate，不启动人工 UI 测试。

## Next Step

此计划已归档；没有剩余里程碑。用户豁免的前台/交互与性能验证不属于已完成验收证据。

## Known Follow-ups

见 README。每次遇到可延期事项追加，禁止将硬 Gate 降级成 Follow-up。

## Outcomes

M1 PASSED：局部 CPU candidate 工作、shared bounded history、20 stroke smoke；性能数据按用户指示豁免。
M2 PASSED：独立 Recipe V2 owner、V3 content-addressed sidecar、旧 schema migration、分组 replay/checkpoint 与 Automation API 已经实现并通过最终 Debug build 和五项受影响 smoke。真实 UI 确认/取消和性能 Trace按用户明确指示豁免；不代表已通过 UI 交互或性能验收。
M3 PASSED：普通局部 Undo 改为稀疏 64×64 packed Delta，非局部操作保留 snapshot fallback；添加可按 revision/hash 核验的 runtime change set、bounded shared retention 和显式 non-Undo 路径。1025² 200 笔、2049² exact Undo/Redo、Automation permission、M5 compatibility 与完整 Debug build 均通过。前台确认/取消按用户指示豁免，未声称完成 UI input 验收。
M4 PASSED：Renderer 消费连续 revision change sets，具备 DX12 region upload、per-fence staging retention、增量 LOD residual 和 bounds cache；CPU LOD 等价、height/weight 区域、Undo/Redo、同步/异步提交、full fallback、多视图/shadow 与完整 Debug build 均通过。Debug-layer NativeValidation errors=0；未采样性能或执行前台交互。
M5 PASSED：stroke Working 批次更新与单记录提交、200 dab 连续 preview packet、scene-scoped renderer generation、Cancel/Promote 均通过 CPU/offscreen GPU smoke；完整 Debug build 成功。用户豁免前台交互与性能数据，未声称完成手势或性能验收。
M6 PASSED（按用户明确 waiver 验收）：collision consumer 使用连续 change set 做 dirty-tile更新，未变化 tile 共享 immutable source/shape；weight-only 不重建 compound；revision 缺链回退全量；正向/反向高度变更及最终 full Debug build 通过。SceneView 首尾 pick 修复源码完成并编译，但实际前台/交互运行按用户指示跳过；不声称 input runtime 验收或性能达标。

## Resume Protocol

读取 README → 本文件 → 当前 mX；对照实际 git diff、最新验证和 Next Step，按当前 Gate 继续。更新本文件后再切换 milestone。
