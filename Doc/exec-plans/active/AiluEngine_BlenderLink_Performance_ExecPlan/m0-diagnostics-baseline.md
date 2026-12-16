# M0 — 端到端性能诊断与基准

> 2026-12-12 当前状态：BLOCKED，未进入M1。生产端71.9min后按用户指令停止；保持路径身份的Engine真实前缀测量发生device removal与`0xC0000005`退出。当前GPU cohort已停止。实际修改、证据和恢复约束见 `progress.md`；耗时/工作量/内存/失败边界见 `m0-results.md`。下列内容为未全部通过的实施与验收契约，不是PASS声明。

## Purpose / Scope
在不改变生产路由和同步行为的前提下，让 Full Sync 的主要成本全部可解释，并能独立运行 Blender export 和 Engine replay。优先复用现有计时、测试 runner、Tracy 以及 progress/report 机制。

## Non-goals / Architecture Constraints
不做性能优化、不调整分辨率/队列/Tick budget/线程模式，不引入新的遥测服务。日志不能每次调用都刷屏；任何采集失败都不能破坏正常同步。计时 owner 与原操作 owner 一致，跨线程聚合使用既有同步设施或线程局部计数，避免热路径全局锁。

## Baseline / Relevant Files
`object_sync._full_sync` 当前 phase 包含 scene_scan、objects、materials、geometry_and_other、instances；未独立计 world/settings、FlushMaterials、出口清理、背压。`connection.py` 有 diagnostic batch、queue_wait_sum、sendall_sum，但不含生产线程 capacity 阻塞、partial packet 真实跨度、最终 drain wall。`material_bake.py` 已有 Bake session/batch、_Measure；`png_encoder.py` 有 submit/wait。`BlenderLiveLinkPlugin::Tick` 已有 FullSync import、按 type apply、50ms Slow Apply；Texture import 不含后续 source copy/save。详见 README；使用最新本地 Test/BlenderLinkPerformance*.py、Validation/runner.py 及技能文档。

## Target Outcome
一个 run 可定位各阶段 wall/cpu/次数/规模、缓存、队列、慢资源和最后进度；JSON 可机器读取，Console/Engine 日志可手动阅读；失败和中断也有证据。真实场景报告能区分生产与消费瓶颈。

## Implementation / Milestones

### M0.1 — 统一报告与关联

- 定义 `schema_version=1`、run_id（每次同步新的随机 ID，不是 source session_guid）、source_session_guid、mode(cold/warm/incremental)、start/end/status、host PID、版本/hash、配置、输入场景标识；FullSyncBegin JSON 增加可选 run_id，旧 Engine 忽略、旧 Add-on 缺失则本地生成 ID 并标明 unmatched。不要改变 wire framing、顺序和协议版本；如确需新字段只使用原 JSON extensibility。
- Blender 每次同步诊断 scope 从 `export_scope`/`ExportSession` 进入前开始，结束记录 cleanup；发送队列 drain 可以晚于 generation。Engine 从收到/应用 Begin 分别记录起点，End 成功应用、队列状态、可用的 scene maintenance 完成边界分别记录。断连、取消、替换 Begin、异常、queue overflow 都终结对应 run 为 failed/cancelled/incomplete。不要将仅生成/收到 End 当作 Engine 成功。
- 建议目录 `Saved/Diagnostics/BlenderLiveLink/<run_id>/`（测试 evidence 仍放实际 Editor 输出旁，runner 可传双方目录或收集两端文件）。生产 Blender 不假定能写 Engine 工程目录；用本地可写诊断目录记录，并输出路径，由 runner 合并。`blender_summary.json`、`engine_summary.json`、`slow_items.json`、`summary.json`（合并由 runner 生成）；不需要后台服务。
- 聚合结构：每 phase `count,total_us,max_us,bytes`；`cache_hits/misses`、size/count；慢项固定 top 10（kind、resource name/guid、seq、duration、size、reason）。若有 P95 使用有界 histogram/采样并声明算法，否则省略。JSON 明确 `inclusive`/`exclusive`/`overlapping`，区分 wall、CPU、累计 wait。轻量 RAII scope 或 Python context manager 复用现有统计，异常安全，关闭时无昂贵字符串构造；C++ 时间使用 steady_clock，Python perf_counter。
- 每约 5s 于已有安全边界写一次有界摘要/原子更新 partial 文件；进入可能长时间阻塞 Bake/Save/大 mesh 之前输出当前资源和 phase（长操作内无法 heartbeat 如实说明）。完成后写最终摘要；异常时 finally 输出，进程崩溃由最后 partial + runner exit 判定 incomplete。限制日志文件/TopK，避免每 packet fsync；失败报告写入失败仅告警。
- 两端独立单调时钟；runner 在同一时钟记录 trigger→sender drained、Engine Begin/End applied、必要首个完成帧。GUI 无 ACK 时不要宣称精确端到端：报告各自窗口及 run_id；可选完成确认若确实需要，另行兼容协商，不是 M0 必要条件。

### M0.2 — Blender / Transport 埋点

在现有 phase 之下扩充，优先 `_Measure` 和 connection diagnostic batch；计时单位微秒，展示毫秒。嵌套统计有父子路径或单独标识。最低必需项目：

| 埋点 | 位置 | 工作量 |
|---|---|---|
| scene_scan, guid_repair, world/settings, object_metadata | object_sync、identity、world_sync | objects、世界纹理 |
| depsgraph_acquire, evaluated_mesh, material_analysis, bake_identity | EvaluatedMeshInfo、requires_bake/for_object、_bake_identity、mesh_sync | 原始/求值对象、cache hit/miss、唯一材质 |
| atlas_evaluation, atlas_projection, context_enter/restore | prepared_mesh/_override | mesh、face、atlas 次数 |
| bake_graph_prepare, cycles_bake, bake_readback, bake_cleanup | _export_materials，每 channel | batches、pass、target/dummy count、resolution、实际目标像素数（与输出像素区分） |
| image_load/read, scalar_conversion, base_alpha_pack, png_native_encode | material_sync、material_bake | source image size、转换数、读/写字节 |
| png_submit_wait, png_drain_wait, worker_encode | png_encoder/worker；worker 指标若不可得标 unavailable | jobs、output bytes、queue highwater |
| mesh_evaluation, mesh_encode, instance_scan/merge | mesh_sync/object_sync | unique/prototype/instances、loop vertices、triangles、packet bytes |
| source_buffer_cleanup, session_cleanup, final_material_flush | temporary_image_buffers、ExportSession、FlushMaterials | buffer releases、files、cache stats |

- `capacity_wait_us`：在 `_wait_for_send_capacity` 只有首次发现容量不足时开始计，成功/失败都累计 wall；`capacity_wait_count` 与 `max_us`；区分内部 poll/sleep，不能再次计入 exclusive 阶段。`socket_would_block_count`、send syscall duration、packet_inflight（first byte → last byte）、queue wait（enqueue → first byte）、final drain（最后生成 → 实际发送完成）。包含 in-flight packet 的发送队列统计定义清楚（避免 double-count），接收端同样记录 count/bytes highwater、receiver blocked/backpressure、drops/coalesced 与 failure。
- sender phase 可能包含 capacity_wait、PNG wait，报告保留 inclusive 并提供不重叠的主线程分解（或明确无法获得 exclusive）；queue_wait_sum 是逐包累积不可与 wall 相加。计数 `source_materials`, `direct_material_ids`, `bake_material_ids`, `bake_cache_hits`, `bake_passes`, `bake_pixels`, `textures`, `mesh_packets`, `instances`，记录分辨率分布。统计路径不额外加载全部图片。

### M0.3 — Engine / Editor 埋点

新增 `PROFILE_BLOCK_CPU`（按当前 profiler 规范）及活跃 Sync 的聚合；通用 Asset/Scene 代码保持可单独 profile，不依赖插件。若需把统计汇入报告，使用轻量通用 scope collector/现有 telemetry，插件只标记当前 owner 的 run 与阶段，禁止 Engine include 插件 header。异步 worker 仅在有明确 run context 时关联，否则标独立指标。

| Scope | 记录 |
|---|---|
| LiveLink Apply、DecodeMesh、Mesh cache、PublishMesh、Material parse/bind/rebind、CopyTextureSource、Begin/End/prune | type/seq、bytes、cache、actual user count、reconcile count |
| AssetSystem::LoadExternalTexture/TextureImporter::DecodeExternal（拆 source decode / GenerateMipMaps）/CreateTextureFromArtifact/Texture::Apply | decode/CPU staging/submit、尺寸、格式、mip、bytes、hit/miss |
| Mesh::CreateFromData / BuildDerivedData / UploadGpuResources | geometry、unique meshes、BVH builds、bytes |
| AssetEditor::SaveCandidate / handler->Save / ExtractAssetDocumentReferences / PrepareVersionResidency | serialize、dependency、revision |
| AssetSaveFiles::Remember / backup cleanup / WriteDocument / WriteSidecar / WriteNativeSidecar | count、file bytes、backup bytes、write/replacement cost、failures |
| AssetEditor::SaveDatabase | `serialize`、`write` 分开；entries scanned/written、bytes、calls；数据库备份单列 |
| AssetSystem::CommitCandidate / NotifyPublishedGroup | owner groups、events、duration |
| Scene::UpdateBounds / RebuildBVHTree / UpdateGpuScene / TransformSystem::RebuildOrder | entities、submeshes、triangle/BLAS bytes、actual rebuild vs skipped |
| AssetSystem::TrimResidency / AssetBrowser::RefreshContent / RefreshDirectoryTree / hierarchy 更新（查当前实现） | calls、records/entries、evictions、UI 维护 |
| Application/Render boundary / Live Link Tick | budget、ticks、empty/starved/backlog、wait、overshoot、maintenance wall |

- 增加 receive/apply per-message time 和队列深度，不用 `total_ms - sum(queue_wait)` 计算 idle。区分 owner Apply、其他 frame maintenance 与 worker/GPU；GPU 完成用已有 fence/Profiler/采集证据（可选），不要为了计时插入 GPU WaitIdle。
- 内存：runner 采样 Blender/Encoder/Editor private bytes、working set/peak、可用 RAM、page faults/commit 压力；Engine 复用已有 GPU budget/residency/upload telemetry，记录采样周期，记录峰值与超预算次数（若有）。不可靠字段 unavailable。磁盘写入量来自实际计数，不用最终目录大小冒充累计写入。

### M0.4 — Benchmark Runner

- 复用 Test/BlenderLinkValidation/runner.py 与 BlenderLinkPerformance*.py，不创建第二套进程生命周期。扩展现有 performance runner 支持任意 `--source-blend`、`--blender`、`--editor`、`--project`、`--output`、`--timeout`（实际 CLI 以实现为准），保留旧 fixture；超时和 exporter hold 覆盖大场景（如 7200s 可配置，不无限等待）。保持 source、外部纹理/linked libraries 相对路径，校验输入 hash；不能只复制 `.blend` 后缺纹理。记录实际安装模块 hash，避免旧 add-on 和 handler 重复注册。
- A：小 fixture 正常/注入失败/断开；同一 run 的 Begin/End、apply status、报告能对应。B：真实 The Shed cold native；C：独立快 TCP receiver（握手、drain、录制 packets），隔离 Blender；D：相同录制流 replay 到隔离 Engine（保留所有图片文件、路径和字节 hash，别让临时目录提前删除；若重写路径需显式标注，两个 replay 使用同一流）。E：warm same-session、incremental fixture（材质、transform、mesh/texture 单项）。如果真实场景不可用则 blocker，不能使用合成数据冒充。
- 可选探索：只在 disposable copy 上将 bake 2048→512，作为像素成本对照，不是默认策略；不使用该数据比较质量等价优化。记录冷暖 OS cache 条件、输入 hash、shader/renderer config、源码/二进制、队列配置、日志等级、内存峰值。日志级别被过滤时复用 runner 的 owned DBWIN 捕获（先核实冲突），不能误判成功。
- 工具生成对照报告：end-to-end、Blender generation/drain、Engine apply、maintenance、backpressure、各阶段次数/耗时、slow items、failure、规模、quality oracle；注明 overlap 与 sample limitations。比较同样数据/配置的 replay 和 native，不能比较不同 run 的总量当作分解。

## Validation / Acceptance Criteria
- [ ] Python syntax / focused native fixture + Engine 构建/诊断 smoke；不改变 wire 内容（允许可选诊断字段差异）及 material/mesh bindings。
- [ ] 正常 run：两端 run ID、Begin/End、status、计数与 packets 一致；old-peer/missing-field 兼容；失败注入、断开、超时有 partial/report 和明确 status。
- [ ] 可控慢 receiver 使 capacity wait/queue highwater 增长；queue wait sum 不被误当 wall；可控慢 Apply 能归因；计时无负值、无溢出、无嵌套重复计算。诊断开启/关闭小 fixture A/B，报告额外开销且不引入显著回归（若明显则修复）。
- [ ] The Shed native 及 fast receiver/replay 基准，实际资源数量、耗时与内存，至少一份可复用完整录制流和纹理依赖；冷暖及增量测量定义明确。若未能完成，记录实际失败/阻塞并不进入下一阶段。
- [ ] `progress.md` 附 baseline report 路径、真实 Top bottlenecks、对 M1–M4 优先级的证据；用户可从日志判断卡在哪个资源。

## Known Follow-ups / Outcomes / Resume Protocol
后续里程碑读取 M0 报告，不重复建立诊断框架。实际结果、决策和 blocker 写 progress。若数据证明新瓶颈，应先修改计划，而非 M0 中直接改生产行为。
