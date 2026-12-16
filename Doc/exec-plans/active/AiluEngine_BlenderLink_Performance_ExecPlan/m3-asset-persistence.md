# M3 — AssetSystem 索引省写与有界批量持久化

## Purpose / Scope
针对当前逐资产 `CreateAndSave` 全量索引备份与写入，先省略已持久化且索引未变的写入，再为 Live Link 新增资产提供通用 bounded batch 持久化。保留 AssetSystem 唯一资产权威、现有依赖与发布语义。2026-12-12用户明确“继续M3”，以M2 USER-RELEASED WITH LIMITATIONS授权执行，不改写其完整验收OPEN事实。

## Non-goals / Architecture Constraints
不重做 AssetDatabase/Registry、不引入新 DB/SQLite/全局 transaction manager、不延迟整个 FullSync 到 End 才保存。不能用磁盘文件存在、`_database.Find`、`IsDirty()==false` 单独证明索引已经持久化。AssetSystem owner-thread 操作；发布后观察者能看到完整有效资产。现有 atomic file replace 是单文件原子性，不承诺天然的多文件崩溃事务。不得降低已有故障恢复能力。

## Baseline / Relevant Files
- `Engine/Src/Assets/AssetEditor.cpp:397–450`：RapidJSON 按 `_uri_to_guid` 序列化 `guid/path/type`，包含单个 pending record 与 excluded GUID；`CreateImpl`、`SaveCandidate`（1275+）、`RegisterDocument`、`SaveDatabase`、`MovePath`、Delete/Import 等所有索引写入点。
- `AssetSaveFiles::Remember`（972+）对已有目标创建备份，`SaveCandidate`（1351–1403）保存 document、mesh/native sidecar、数据库，继而 CommitCandidate 或已有对象路径，编辑状态和 deferred events；`AssetPersistence.cpp` 原子保存 helpers；`AssetSystem.cpp:2004+` 局部节点准备/Registry 发布，不需全量复制。
- `AssetDatabase.h` 有 AssetRecord 与 AssetEditState；前者包含多项元数据，索引只持久化 top-level `guid/uri/type`。`AssetEditState` 的 revision/saved_revision 不等同于索引存在性。`AssetSystem` startup index loading、storage mount 生命周期、AssetHandlers、Residency、CommitCandidate/NotifyPublishedGroup、AssetRegistry；`LiveLinkSession::UpsertMaterial/PersistMesh/PublishMesh/UpsertWorld`。

## Target Outcome
无索引变化的已有 durable 资产更新不备份/写 AssetDatabase；新资源按有界批次写索引，减少累计 entries/bytes 与 I/O。任一成功返回的资产都有可解析的 durable 文档/依赖、正确 GUID/handle、编辑状态及通知；部分失败可解释，重启不会把缺失文档当作成功资产。

## Implementation / Milestones

### M3.1 — 索引写入省略（先落地、独立 gate）

- 定义最小 `persisted index` 语义：当前挂载域最后一次成功加载/写入的 top-level GUID/规范 URI/type；不含子资产。先检查现有 catalog/mount metadata 是否已提供此信息。若没有，使用 AssetEditor 内部的已持久化条目集合/轻量索引快照（仅三个字段，不复制 AssetRecord 或依赖数据），随真实数据库 load、successful SaveDatabase、mount reset 更新。没有可信加载状态则保守写；不能通过每次重新读全磁盘索引判断。
- 处理当前 SaveDatabase 在 pending record 写入但 CommitCandidate 之前成功的时序：内存 persisted state 仅在对应文件事务成功时确认，若 SaveCandidate/Move/Delete 等回滚数据库也恢复相应状态，禁止先更新后不回滚。将状态与现有 AssetSaveFiles/事务边界结合；逐项审计所有 SaveDatabase 调用和启动异常恢复、mount change。若观察到外部索引被改/丢失，应失效该状态并走保守路径；以现有 ownership 模型为准。
- `SaveCandidate` 基于 durable index 是否已包含相同三字段决定 `_needs_index_write`。false 时不 Remember database path、不 SaveDatabase、不 MarkWritten database path，其他文件准备、文档和 sidecar、依赖、CommitCandidate、saved revision、通知保持原样。资产内容不变的 skip 属于 M4，本项仍正常保存内容。
- 新资产、Create-only 未持久化条目、URI/type/domain 变更、删除、需恢复的索引全部保留写入；注意现有 SaveDatabase 遍历 live catalog 可能纳入尚未保存的条目，不能把无 durable document 的项纳入可信 durable proof。至少同时保证对应文档已成功持久化、identity 匹配、索引有已提交条目；明确现有 Create-only 行为，不额外改变文件格式。
- 新增 counters `index_write_required`, `index_write_skipped`, `db_backup_bytes`, `db_entries_serialized`, `db_write_bytes`。现有记录（Texture/Material/Mesh）更新、Create→Save、new、rename/delete、load/mount switch、保存失败回滚用例；对索引不变的成功更新验证零数据库写入/备份，且重启读取正确。

### M3.2 — 最小通用 Batch API

建议公开 `AssetEditor::CreateAndSaveBatch(std::span<const AssetCreateRequest>)`（最终名字以代码惯例为准）。request 携带 URI、Ref<Object>、overwrite、source_reference、import_setting 的有界生命周期；result 每项 success/GUID/code，加 `committed_count` / failure reason。**不要求初版支持任意依赖图或全类型；先实现 Live Link 的 top-level Texture/Material/Mesh，其他类型走现有单项接口。** 设计目标不是一次强事务包住整个场景，而是有限 ready batch。

实施路径：

1. 从 `CreateImpl`、`SaveCandidate` 提取最小共享 preparation 与 persistence/publish helper，不复制整套逻辑。Prepare 每个 record/candidate、expected revision、typed handler save result、source/document/sidecar、dependency/residency、saved state；校验 batch 内 GUID/URI/native sidecar 冲突。依赖必须已 durable + published，或在同批按受支持顺序可严格解析；初版只接受依赖已经提交的候选，不能提前绑定尚未发布 GUID。无法安全合批的请求 fallback 到单项；不得错误报告成功。
2. 批次内写入 document/mesh/native sidecar 与相关源文件，使用现有 file backup/atomic replace。index 只备份一次，扩展 SaveDatabase 接收有限 pending record 集合及 excluded 项（按 URI merge；保留稳定格式与顺序）。无需改变磁盘 schema；旧单项入口复用同一 writer。未变化条目不触发索引写入。批次建议 32 个新资产起步、最大 128 且按实际准备字节设有界 cap；大资产允许独立单项；禁止在整个 Full Sync 累积所有 pixel/mesh payload。
3. 在合法 owner 操作内写入含本批完整 durable 文档的索引后，按确定顺序发布 candidate，保留 `_edit_states`、dependency origins、Residency、subasset validation、expected revision、snapshot owner 以及 `CommitCandidate` 的检查。使用 deferred events，在批次结束向观察者发布真实已成功组；不能跳过每个 owner 的必要事件。禁止回调在中间观察到未持久化候选。仅共享现有发布能力，不扩大 Registry 重构。
4. 失败语义：写文档/索引之前失败，撤销本批未发布的文件修改并恢复索引/状态；若发布中出现部分失败，保留已完整发布的成功前缀（包含磁盘文件、索引和事件），未发布后缀恢复备份/移除新建文件，使用原子索引重写恢复为成功前缀并同步 persisted state。若无法恢复，明确 fatal/incomplete 并阻止继续该 batch/Full Sync，保留恢复文件与诊断，不静默继续。不要伪造跨多个 owner 的 Registry rollback。所有失败路径逐个测试。
5. 崩溃恢复：现有单资产多文件写入也并非天然 crash-atomic。先核对启动索引加载/恢复规则。若批次扩大了未索引文件/替换风险，增加最小批次恢复清单（run/batch ID、目标 URI、备份/临时路径、准备/索引提交状态）或复用现有等价机制，按落盘事实在启动/显式 recovery 时恢复旧索引/文档或完成已持久化的批次；严格限制目录/owned 文件，禁止删除用户其它数据。清单原子写入，失败保留；不得新增全局 WAL/后台服务。至少证明进程强杀在文档写入、索引提交后不会产生索引指向缺失文件；若不能可靠自动恢复，必须提供检测与明确可重复恢复流程，不能称 crash-atomic，也不能以扩大风险的实现默认接入。

工程策略：先在小 fixture 用 32/128 independent textures/meshes 验证 batch 语义，再接 Live Link。避免引入跨帧、跨多个 Engine owner 的开放事务；单次 API 返回前已明确成功前缀与失败后缀。不允许用无限期延迟 SaveDatabase 方案替代。

### M3.3 — Live Link 接入

当前 `UpsertMaterial` 立即 LoadExternalTexture→copy_file→CreateAndSave→SetTexture，随后保存 Material；`PersistMesh` 保存后才能提供 Mesh GUID。不能只把 CreateAndSave 改成 deferred 而让 Material/Entity 引用无效资产。

- 第一版优先把单 Material 需要新建的各通道 Texture 作为 ready group：解析设置、cache hit、准备 runtime texture 和 source copy 的归属/清理，调用 batch 保存缺失 Texture，再绑定并保存 Material；失败时不发布引用缺失的 material。World lighting/background 同样可合批但需保留世界语义。所有源文件复制纳入失败清理/immutable source 规则，禁止覆盖其他材质仍引用的源。
- 扩展到一个 Tick 内有限连续 ready 命令前缀：只预收/准备原顺序中可安全独立的资源（如已存在材质依赖的多个 Mesh）；按纹理→材质→mesh 的依赖就绪关系分组，但不得重排可观察的 upsert/delete/revision/instance/Begin/End 语义。若需要引用尚未发布资产或有变更冲突，flush 当前批/走单项；不持有未提交的事务跨 Tick。发布实体必须发生在依赖资产 durable 成功后。保留 seq/queue backpressure、实际 applied count 和 error/resync；只消耗确实已处理的命令。
- 若现有交替 material→mesh 协议导致 batch 填充率低，不做大规模 protocol rewrite。先记录 fill ratio、per-type batch count 和可获得的收益；再判断是否需要另立计划进行依赖调度。现有 Mesh exact cache/持久化 GUID 复用路径保留。
- 不把 long batch 的 wall 伪装成单 packet 计时；记录 batch prepare/persist/publish time、size/bytes、budget overshoot、成功前缀与回滚计数。默认 batch 上限依据真实 M0/M3 测试确认，保证 editor 可用，非大资源不无限超出原 Tick 策略。

## Validation / Acceptance Criteria
实施决策（以实际数据收敛，不扩大M4范围）：

- persisted proof 和 full batch API 已落地，共享单项 preparation/persistence/publication；独立128/32及故障/强杀测试通过。
- batch07directory CPU四个交错trial的32项批次wall中位数0.877880s，单项1.067303s；索引128→4次，正文/sidecar字节保持相等。
- 真实The Shed双对象每轮只有3组9张纹理。a3的full batch135/136ms再加普通保存36ms，仍慢于before保存106/119ms加源copy；低填充默认改用source-safe single overload。
- 该overload共享immutable source完整验证和原子无覆盖copy，再走原SaveCandidate；失败可留未引用的immutable source，不能冒充full batch组中断恢复。达到32项或独立验收env force才走full batch，当前自然组未达到32，不称实测break-even。
- 默认小组cold保持必要逐项索引写，warm依靠M3.1省写；不为了使cold计数降低重排协议、跨Tick积压或删恢复保障。报告中明确区分默认策略和force批次，原性能gate仍按真实wall判断。
- 旧source camera看不到两对象，覆盖审计FAIL；新增visible closeups+exact持久化payload parity。a3/reopen03 coverage通过，但screw严格帧稳定性仍FAIL，未将此里程碑标PASS。

- [x] M3.1 独立验证：已 durable 且索引字段不变的 update → 零 db backup/write；新建/未保存/rename/delete → 索引正确；source/native sidecar、依赖、编辑状态和 reopen 通过。失败恢复后 persisted state 不与磁盘不一致。
- [x] 独立 128 个新 asset fixture，32 个一批时索引提交约 4 次（额外启动/维护写入独立计），不会 128 次；按实际 batch cap 或 fallback 原因报告。验证每项 GUID/type/path、依赖解析、registry handle、events、重启加载与现有单项 API 行为；无全量 Registry copy 回归。
- [x] 注入文件写失败、索引写失败、stale revision、类型/URI 冲突、publication failure、通知/cleanup failure、断连；验证成功前缀、后缀恢复、备份清理/保留及不误报。隔离进程强杀测试覆盖 pre-index/post-index 边界；能检测并恢复，不夸大 crash atomicity。
- [x] Live Link 有界同流 replay：binding/geometry/persistence/reopen、无Apply失败；原索引工作量/128-32 CPU fixture证明DB/entries/bytes下降，
  完整save wall以本次同binary、等价安全source语义的single→Sequential交错对照证明下降。明确这是分机制证据组合，旧M2 before Worldcopy缺失仍unavailable，
  不追认历史M2→M3总成本或全TheShed收益。报告自然组2–5项、普通逐项事务、批次原因及1s内存采样guard；无已确认明显资源/延迟退化。
- [x] 一次整合 Debug build、AssetPersistence/相关 dependency/registry/LiveLink persistence fixture；无真实故障验收则 INCONCLUSIVE，不进 M4。

最终gate：**IMPLEMENTED / NOT ACCEPTED**。整合build、CPU1002、native负向19、结构39、payload14、fresh reopen通过；默认cold保留13次必要索引写，warm13→2，但source完整验证后总保存收益INCONCLUSIVE。最终可见coverage通过，严格帧稳定性FAIL4/26（`blp3/visible-stability-a4-reopen04.json`）。未勾选的整体运行时性能/视觉gate仍阻塞，不进入M4；详见progress最新final gate与性能笔记。

2026-12-13更新：上述为保留的历史gate，最新 **SCOPED ACCEPTANCE PASS**，详见`blp3-resume-20261213/m3-scoped-acceptance.json`及progress。
同binary安全source A/B110项和完整保存cost通过；原相机/阈值严格近景26项通过、payload14/22及fresh重开通过。资格/provider仅ready group内共享，
每项清digest并保留普通事务；当前CPU1012、独立相机36参考及2048变化权重幂等通过。接受的性能边界如上显式修订，不覆盖历史失败或补造原缺失数据。

## Known Follow-ups / Outcomes / Resume Protocol
更高级多 owner 原子事务、跨帧 staging、导入调度和通用大规模 FBX 批量化另立任务。记录本版支持的类型、依赖限制、实际 crash recovery 契约与收益；更新 progress。若某种批量设计不安全，先保留 M3.1，停止在当前 gate，不能以不安全方式强行完成。
