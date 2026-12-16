# M4 — 跨 Full Sync 资源复用与最终性能验收

## Purpose / Scope
针对无变化的重复 Full Sync，分离一次性同步状态与可复用资源事实，避免重新 Bake/Decode/Build/Save；保持 FullSync 是权威重建/对账入口，错误和资源变更仍可恢复。第一版限定同一 Blender 来源、同一 Ailu 工程、同一运行环境/受控会话，不要求跨进程持久缓存。M3 PASS 后执行。

## Non-goals / Architecture Constraints
不引入全局 Asset Cache Manager，不把所有 runtime 资源永久强引用；不允许无版本、无验证地复用旧资源；不省略 FullSync 的对象身份、层级、可见性、材质绑定或 prune。保持现有精确 geometry cache、Resource/Asset Residency、owner thread、revision 和 failure 语义。M4 不添加破坏性协议字段、不要求新旧 peers 强制升级。

## Baseline / Relevant Files
`LiveLinkSession::Begin/ResetSceneState/Clear/End`、`UpsertMesh/PublishMesh/PersistMesh/UpsertMaterial/UpsertWorld`、`LiveLinkMeshCache.*`，`material_bake.py` `_payloads` / `_meshes` / ExportSession / invalidate，`material_sync.py` image/scalar cache、`dirty_tracker.py` edit invalidation、`object_sync.py` sent_materials、identity/connection；AssetSystem/Registry Handle、Residency、AssetEditor M3 API；existing persistence/instance/validation runner。当前 Begin 清资源 maps/cache；Mesh 已存在 exact-body cache 和当前 component geometry equality；Blender 已有 `_payloads` cache，先测其真实命中/失效，不假定每次都重烘焙。`_textures` 现有 key 是 path+content+sRGB+file size+mtime，未覆盖所有 import/sampler settings。

## Target Outcome
在无变化、资源仍有效且可安全证明同一输入时，重复 sync 继续校验对象和资源，但不重复昂贵转换和持久化。任何变化只使依赖受影响的资源失效；miss 能回退到正确原路径。没有内存无界增长，关闭/reconnect/切换工程行为清楚。

## Current Milestone / Progress（2026-12-14，已恢复）

用户已明确要求继续。四份提案已配套应用，强摘要与每End checkpoint接入source_snapshot/final capture及durable fresh reopen。
本次证据根 `F:/AiluEngine/TestArtifacts/blp4-20261213/resume-20261214/`：Debug四目标PASS，含Player匹配ABI；
native-small01冷暖各141项source-wire-actual/10步增量恢复通过，reopen-small01 durable内容与文件证明通过，代表近景26项通过。
>4096/共享Mesh、原前缀内存分域均已有有界证据。本次新增烘焙收窄子阶段见m4-bake-scope.md，有限二维处理、逐通道、逐槽UV与安全输出共享已通过有界验收。
完整The Shed、原OOM与M3 cold guard仍OPEN；不把局部工作量减少当作完整场景耗时或内存峰值收益。
下面停止记录是恢复前历史，不覆盖本段与progress的当前状态。

M4资源复用实现和有界功能验收已完成，完整The Shed full03的失败前缀已在initial-version修复后恢复；真实Scene consumer Residency、
invalid-but-alive首候选剔除及跨DLL prepared owner工厂修复已通过CPU189与entity04 native206/正常退出闭环，旧entity02/03失败证据保留。
完整The Shed full04保持原source/2048/installed01/operator/noSDK，DRED和upload diagnostics明确开启，但659 bake后在CreateCommandList时#834失败，未收到End。
所有owned退出、配置/source/deps恢复通过，guard未主动停止；新崩溃栈区别于旧Page析构，正在核command pool/sentinel/分配证据。
新pool诊断/invalid-fence边界Debug/STATE25/UPLOAD2696及原前缀2512回放通过（无End），OOM仍未闭环。
用户已要求停止并交接。shed-receiver-full01在590bake/last2361停止，无End/source refs；源/422依赖不变，全部owned/PNG worker退出，raw FAIL另记USER_STOPPED。
当前无native/build。actual全内容SHA/每End checkpoint/strict validator三份方案仅F-only未应用；旧counts-only实际态不追认为全内容通过。
完整cold/warm/incremental与最终验收仍未完成，恢复入口见HANDOFF-M4-20261214.md及progress.md。
schema2 weak facts按完整编码内容/decoder/recipe共享Texture，逐incoming路径仍完整hash与短read lease，并验证current CPU/owned source；
没有可靠跨Apply文件版本合同，故不采用计划中“每run同path仅hash一次”的推测性省略。完整hash成本在最终ABBA中计入。
immutable版本URI避免共享Texture被一个消费者更新污染；完整source/recipe变化、外部资产变更、cache失效都走原导入回退。

Blender native08 275/68cases、instance-budget01 41、Engine helper62/owner70、content-fixed01真实wire51、CPU119/101及真实DX12 texture682通过。
最终schema2 native-small04冷暖source/wire/最终actual各56、10步增量与恢复、durable fresh reopen和原26项代表近景通过。
四轮同binary ABBA工作审计39通过：warm Apply1043.3145→94.4995ms（-90.942%），cold1021.409→1111.226ms（+8.793%），
完整语义及22artifact signatures parity6通过。该ABBA冻结于材质表可靠性修复前，不和新binary拼为同条件数据。

full02实际FAIL暴露固定512材质表容量合同；保持稳定IDs/owner/fence和严格SetData bounds，改为按required_count几何增长的新Ref。
新Debug整合、真实GPU BUFFER-POOL53及原失败输入material-prefix01回归通过：seq2089、513Mat、893decode/17,051,242,684B精确符合独立预期，
Editor0/配置恢复/owned退出；仍无End，结果为MEASURED_PARTIAL。full03保持原始源、默认2048、安装包operator和内存保护，661 bake后真实FAIL：
隔离debug/crash证明UploadBuffer::CreateLargePage的CPU-UPLOAD staging分配E_OUTOFMEMORY触发#642 BREAK，Editor2170/Blender1；guard无signal、配置/原源恢复。
已修已确认的completed command大页过保留边界，并消除GPUOnly初始上传重复shadow/command staging；保留小页策略/generic FrameUpload、完整版本和fence合同，
不把任一局部机制说成OOM唯一根因。相关实际GPU与独立分析通过，upload-prefix02已完整应用原失败输入：last2509/728Mat/655Mesh、
1193decode/23,174,926,124B精确符合独立预期，queue0、Editor/observer正常退出、源/配置恢复；无End，仍仅MEASURED_PARTIAL。

动态实体原entity02发现Scene组件raw Ref不形成residency demand、旧alive cache候选阻塞后续有效项；原entity03 driver206通过但Plugin卸载后
Scene销毁Plugin创建的shared control block崩溃，整体FAIL。Scene独立consumer channel与Engine `CreateResolvedAssetSet()`工厂修复后，
`F:/AiluEngine/TestArtifacts/blp4-20261213/build-scene-binding-engine-factory.log` 构建PASS，`scene-consumer-cpu02.log`与`scene-consumer-cpu02/result.json`记录CPU189，
`entity-lifecycle04/scene_0/reuse_validation/m4_native_reuse.json`与根/stage summary全部PASS：driver206、Editor0/observer0、owned全退出、
12文件/原recordingSHA恢复、native_errors0、最终timing_file_verified=true。缓存继续weak，实际需求只由Scene消费者/短pending prototype持有；
有界生命周期与正常退出通过，不追认旧失败或完整The Shed通过。

## Decision Log / Surprises & Discoveries / Validation

详细证据见progress.md及history-m4-fixtures-20261213.md；旧失败不覆盖。full02的D盘system-managed pagefile确实动态增长，
本次明确异常是buffer合同，不能把早期容量估算当实际OOM/device-removal根因。
merged transient geometry按本阶段明确约束不强制持久化；connected会话必须验全部geometry，durable资源离线验证不能称完整Shed geometry重开成功。
用户已明确选择保持原范围：会话内验全部geometry，离线仅验durable并列明transient限制；完整离线场景重建为follow-up，不改变该owner/serialization合同。

## Implementation / Milestones

### M4.1 — 明确生命周期与资源复用契约

- Sync state 每次 Begin 重置：seen、incoming sequence/revision、parent/object mapping、pending binds、进度、失败/resync flag。保留当前 Begin 扫描现有 scene tag 并重建对象映射；同源身份复用不意味着跳过对账。
- 可复用 resource facts 作用域为 `(project/mount identity, source session GUID, converter/import schema/version)`；保存可验证 fingerprint→Asset GUID/Handle/weak object 信息，不能直接持有上一 Scene 的 entity、组件裸指针、旧 snapshot 或 `_mesh_revisions`。将资源 cache 生命周期和 ResetSceneState 分离；若 source/project/quality/settings/schema 改变或资产卸载/删除/被外部编辑，正确 invalidate/重新解析。Clear/plugin unload 清理；disconnect/failure 后只保留已完成且可验证的 durable 资源，未完成 pending 删除；重连必须 Full Sync reconcile。
- 资源是否有效至少检查 Asset GUID/URI/type、已持久化状态、当前 registry revision/handle、项目归属、实际源/转换 fingerprint、相关依赖。不可只检查同名或 path exists。使用现有 AssetHandle/Residency，Resolve 失败走受控 load 或重新导入，不长期强 pin。记录 hit/miss/reason，bounded metadata（例如按条目/字节上限 LRU，默认阈值由 M0 规模确定），被逐出不影响正确性。Engine 已有 canonical mesh cache 应保留其准确 equality 与 budget，不把 source revision 当内容 hash。

### M4.2 — Blender 端缓存正确性与 warm bake

- 首先用 M0 的 bake counts 运行两次无变化 Full Sync，验证 `_payloads` 实际是否跨 Full Sync 保留、dirty_tracker/invalidate 是否由 exporter 自己触发、PNG ready 文件是否存在。已满足的路径不重新实现，修复误失效/误命中；保留源图/节点/几何编辑、撤销、reconnect 后真实 dirty 的识别。
- 明确 payload key = source identity + material/graph content version + evaluated geometry/UV dependency version + object transform/coordinate dependency（按现有保守 bake identity）+ resolution/channel/converter version + source image revisions。优先复用现有有效 dirty-tracking generation，在没有可靠 revision 时保守重算，不要求 M4 完成任意 Blender graph 的持久化内容寻址；不缓存未完成或文件缺失的结果。纹理输出 ready 后才记为可复用；PNG encoder 失败、用户修改文件或重新载入图像必须失效。
- 对 dirty event 验证：直接图像/packed/generated、node tree/group 参数、mapping/UV、modifier/evaluated mesh、材质 slot/OBJECT overrides、transform 对空间坐标材质、分辨率/模式变化。现有 `_bake_identity` 的保守 per-object 策略不放松。普通 UV-only transform 不影响 bake 时应保留有效 payload；不能确认时 miss 是合法结果。
- Keep cache bounded：复用现有四条目 atlas LRU，只缓存已转换文件/metadata，不持久留 float buffers；清理 owned temp artifacts 时保留仍可被已发布包/当前 Engine 使用的文件，记录 ownership，避免删除用户图像。不要为了 warm test 在生产跳过 real edit 或禁用 depsgraph handler。

### M4.3 — Engine 端纹理、材质、Mesh、World 复用

- Texture cache identity 完整表达 source snapshot fingerprint 与 import recipe（content、sRGB、normal/object-box height、sampler/filter、mip、compression、实际尺寸/其他有效字段、converter version）。mtime+size 可以作快速筛选，但不能在来源可能同 mtime/size 改写时证明内容相同；以文件 hash 或可靠内容 revision/既有 artifact key 证明。避免为每个引用重新读取同一巨大文件；每 run 对同一稳定 source 计算一次并统计 hash 成本，输入变动则重新验证。不要把同路径不同 usage 错误合并。Cache hit 直接解析已有持久资产并绑定，跳过 decode、GPU create、copy、save；若 residency 已退，则测量 reload 而不是宣称零成本。
- Material：构建 canonical payload signature（有效 shader、所有 factor/keyword/alpha/double-sided/box bump/transmission、ordered texture dependency identity+revision/import setting、转换版本）；排除纯传输 seq/日志等无关字段。匹配且当前 durable asset 未被替换/用户修改时复用，跳过 CreateInstance/CreateAndSave/无效全量 rebind；仍确保本轮 `_materials` mapping 和真实引用者正确。资源相同但对象 slot 改变仍执行绑定。外部 Ailu 编辑冲突策略沿用现有源权威（明确是 source 重写还是保留本地修改，不能静默选择；初版不证明一致就 fallback 现有行为并记录）。
- Mesh：优先使用现有 exact geometry body cache（忽略协议 revision/对象 GUID，但包括 bounds、attributes、indices、material-slot mapping）和组件相等复用；保留 byte equality/collision 校验。确保 Begin 后可重新连接已存在的 durable mesh GUID，geometry unchanged 不再创建/保存随机 GUID mesh；只要相同几何不意味着相同 per-entity material bindings。缓存 miss 时走现有 CreateFromData、BVH/upload、M3 持久化；revision 重置不能令新 baseline 被判 stale。支持 prototype/shared/merged transient 语义，不将 transient static batches 强制持久化。
- World：按 lighting/background source fingerprint + role/有效导入设置复用；不凭 `_world_revision` 字符串相同跳过真实内容更新。保留 active environment 设置、scene dirty 与依赖更新。
- 重复 Full Sync 时仍完整接收/处理协议并更新对象；本阶段只消除已验证不变的昂贵资源处理。Blender 大 Mesh 仍需 encode/transfer 时如实报告，未来 geometry reference protocol 另做。

### M4.4 — 最终 Benchmark 与长期回归

2026-12-13冷导入准备发现两项已确认的局部资源滞留，作为大型native验收前的必要可靠性修复纳入本阶段，仍复用现有owner/fence设施：

- imported Texture2D不再长期同时保留空白逐mip shadow与canonical imported bytes；保留canonical用于延迟Upload、CPU快照、ReCreate，像素读写API统一指向实际backing。
  不因readable=false就提前释放仍被backend录制使用的canonical，不引入独立资源管理器。
- Texture upload中间UPLOAD heap通过录制command buffer现有RetainResource保留至其真实提交fence完成，沿用已有region upload合同；不改变全局TrackResource的其它用途/周期。
- 旧e2累计decode/stage约11.15GB，源码可证明上述副本/滞留成本，但尚不能据此认定51.9GB private或device removal的唯一根因。必须用CPU payload及真实DX12读回验证后，
  再执行最终cold；不能只凭理论内存下降标记大型场景PASS。

复用 M0 runner/schema，记录每个 run 的 fingerprint/hit/miss reason，报告 cache lookup/hash cost。保持 same input/画质/构建、相同工程 seed、硬件/存储、渲染配置。cold/warm 定义不能混用：

| Case | 条件 | 主要测量 |
|---|---|---|
| Cold | 新隔离工程/进程，不复用本任务缓存，记录 OS cache | 全量 Bake、Decode、BVH、Save、DB writes、end-to-end |
| Warm | 同进程、同源、同工程，首次成功后不修改 | 资源 hit、零/少量 expensive operations、geometry/packet residual、end-to-end |
| Incremental | 成功 baseline 后单次明确修改 | event→applied/first correct frame、影响资源数量、unrelated misses |
| Reconnect/reopen | 断连或重启后完整同步 | reconcile/persistence correctness；不强制重启缓存 hit |

- The Shed 最终 cold 和 warm native（同版本真实 Add-on，记录两轮质量），同场景单次材质/texture/transform/mesh 变更。用小 fixture 验证 unsupported/故障、linked instances、asset deletion、same size/mtime rewrite。必要时 replay 隔离引擎；每种需要报告稳定改善的指标至少 2 次同条件试验，报告 median/range，不混合 cold/warm；真实大型 warm 不必人为降低质量。
- 形成最终 `summary.json` / comparison（baseline 与 M1/M2/M3/M4）：end-to-end、各阶段 wall/inclusive/exclusive、counts、db bytes、memory peaks、slow resources、hit rate、cache cost、quality、已知限制。报告主要剩余瓶颈及下一步优先级；不以 30–60 min 的用户估计作为精确 benchmark。

## Validation / Acceptance Criteria
- [ ] 无变化 warm fixture：对仍有效且可证明的 Texture/Material/Mesh/Bake，昂贵 Bake/Decode/BVH/Save 次数为零（不包括确实需重新驻留/不支持路径，必须逐项列明原因）；重复 sync 无资产数量持续膨胀、无无界内存增长；对象/层级/材质/UV/visible 与 cold 等价。
- [ ] 改 material factor、图像内容（包括同大小/mtime）、normal/import settings、node group、UV、modifier、transform 空间材质、mesh、材质槽、instance/add/delete，验证 affected miss 与 unaffected hit；不能复用 stale asset。缓存逐出、缺文件、删除/外部修改 asset、source/project switch、disconnect/reconnect、错误/PNG failure 回退正确。
- [ ] 持久化/关闭重启：资产/场景重载与 binding 正确；不承诺重启 warm hit。Runtime handles 不悬空，Residency 行为保持，清理 owned artifacts 安全。真实场景质量使用既有 independent binding oracle 与固定配置 GBuffer/final capture（代表视角，不宣称全图像绝对等价）。
- [ ] 一次整合 Debug build、原生 Blender/Editor fixture，最终 The Shed cold/warm/incremental 报告；若真实运行失败，报告失败原因并保留 blocker，不宣称任务全部完成。
- [ ] 更新 README/progress Outcomes，附真实指标与 Known Follow-ups，记录源/安装 zip hash、最终测试证据和使用诊断命令；只有 M0–M4 均 PASS 才关闭计划。

## Known Follow-ups / Outcomes / Resume Protocol
跨进程稳定 artifact cache、进一步细分 spatial bake identity、async decode、geometry-reference transport、质量档位与压缩策略根据最终证据另立计划。记录不可安全复用的理由与实际性能上限，不人为提高 hit rate。恢复任务时只读本文件、README、progress、当前 evidence。
