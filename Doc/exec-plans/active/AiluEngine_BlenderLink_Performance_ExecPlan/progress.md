# Progress — Blender Live Link Performance

## Current Milestone
M4 — **RESUMED**（2026-12-14）。用户明确要求阅读交接并继续，恢复 actual 全内容指纹与 offline 集成；历史停止记录和失败不变。
本次证据：`F:/AiluEngine/TestArtifacts/blp4-20261213/resume-20261214/`。Debug四目标已通过，Player与Editor Engine DLL匹配；小场景原生/重开完成且清理通过。
最新收窄烘焙子阶段：`F:/AiluEngine/TestArtifacts/BlenderBakeScope_20261214/`及短路径buv-*，实现与有界验收完成；完整M4仍OPEN。
最终交付审计：`F:/AiluEngine/TestArtifacts/BlenderBakeScope_20261214/delivery-verification.json`，14项均通过，状态为PASS_BOUNDED_BAKE_SCOPE。
只加载README、本文件、m4-cross-sync-reuse.md。
历史详情：history-through-m3-20261213.md、history-m4-fixtures-20261213.md、history-m4-upload-owner-20261213.md。

## Progress
- 2026-12-15用户授权开始20秒快速预览优化，选择512px先可用、原图后台补齐；当前子阶段见`preview-streaming/README.md`、`progress.md`与`m1-preview-textures.md`。
  尚在实现，未声称20秒通过；Full Transfer、完整M4与R8原边界保留。
- 2026-12-15用户完成部分优化后要求重编并复测：`cmake --build --preset build-debug --target Editor AiluBlenderLiveLink`通过，未新增生产代码。
  `F:/AiluEngine/TestArtifacts/shed-preview-20261215-01/s0/scene_0/preview-comparison.json` PASS_SCOPED_PREVIEW_TIMING；Quick Preview单次244.436→94.006s。
  当前同步改为940次deferred资产登记及一次集中提交（1158实体），不含显式Save Assets；未运行持久化验收，不能把该差值全部称为同工作量算法提速。
  GPU Scene501→1次/68.029→0.273s，场景更新73.922→0.695s；纹理加载48.410→49.699s。
  source/settings/Blender/addon、wire消息数和几何总字节一致，decoded mip总字节及原88次EXR缺图同名计数集合一致；不是完整内容/视觉验收。
  两进程exit0、12共享文件恢复、源及依赖未改。单样本/OS缓存不受控；性能笔记`Doc/performance/2026/2026-12-15-blender-link-preview-retest.md`。
- 用户要求单次Quick Preview计时：`F:/AiluEngine/TestArtifacts/shed-preview-20261214-02/s0/scene_0/summary.json` PASS。
  可见Debug Editor/package03，单次冷进程但OS缓存不受控；加载并连接后显式触发至sender drained+Engine applied End共244.436s，启动/复制/hash不计入。
  Blender生成122.391s（含capacity wait80.409s），后续drain102.675s，World11.320s；材质bake batches/pass均未发生。
  Engine Apply累计128.197s，texture.load_external累计48.410s，scene.update_gpu_scene累计68.029s；这些包含/重叠指标不相加。
  Editor/Blender均exit0，12文件恢复、原source/deps不变。首次01读到用户旧installed插件而缺Preview入口，未同步的FAIL保留；02隔离24模块与源码全匹配。
- 用户新增授权：优先二维纹理处理、逐通道路由与安全烘焙共享，**R8暂不做**。当前执行细节见m4-bake-scope.md，原完整M4门槛不变。
- 随后用户明确允许Standard Lit加入纹理scale/offset；实现逐槽向量、旧资产identity与所有现有采样消费者一致。此授权扩展此前Non-goals中的shader表达范围。
- **收窄子阶段有界完成**：单图仿射RGBA8 recipe、逐通道、六槽runtime UV/full+mask（CB256/MaterialData240）、weak bake-output共享，原GUID/atlas策略保留。
  Build-debug Engine/Editor/Plugin/Player及相关tests通过；SamplerSmoke仅针对include/fixture/Present helper窄修重编，真实MotionVector alpha scope缺陷修复。
  CPU107/106、GPU16samples+5capture分析、BUFFER-POOL PASS；Blender43共享case首次2pass/第二0pass，独立像素差0，worker/send异常透传。
- **buv-n02/s0/scene_0真实installed冷暖PASS**：两个End独立source-wire-actual各223，cold1batch/2pass/1shared hit，warm无新增bake/PNG job。
  buv-r02 strict fresh PASS，三Mesh四流/拓扑与非identity UV一致，无豁免；owned均exit0/12恢复。仅capture transport与有界GBuffer查看，不是完整Shed视觉验收。
- shed-final source/state未变：123材质/1085原身份；39绑定（Material.001）仅eligible，实际hit需runtime proof，未报告全Shed新耗时/峰值收益。
  package03/source/installed24模块一致，Engine78afdd51…与Editor/Player/test匹配；native package01后只读Analyze能力修复经r3policy01验收，03较02仅format/AST一致。
  原n01缺PNG及r01颜色1ULP strict FAIL、g01/g02/g03失败均保留，不回填。性能笔记：2026-12-14-blender-link-bake-scope.md。
- 用户最新要求另开子代理排查异常内存峰值；独立源码/像素分析与runtime采集已完成本轮有界诊断，未实施R8或宣称OOM已修。
- 最新candidate-projection01.json：Engine fe5a359f…、Editor a8d010ec…，Player部署Engine与Editor完全一致；build-projection01四目标PASS。
  补齐Native backing bridge漏拷两ObjectID，新增2项原生断言；texture-tagged02整体PASS1869（实际窗口/像素计数），debug0。
  原texture-tagged01 Graph ownership FAIL保留；已确认读回oracle自身frontend CommandBuffer保留Ref，改为真fence后Clear再Release，原等值断言不变，
  三帧external id/native均未变且owner_baseline==owner_current；同case的helper open1/64KiB→完成collect后0/primary1及完整mip读回通过。
- MEMORY-REPRESENTATION已实际运行：ordinary DEFAULT1GiB无长期CPU pixels/UPLOAD时，private/WC均增加约1GiB；独立UPLOAD1GiB释放后回其baseline。
  memory-representation01内部DIAGNOSTIC_ONLY，outer PASS/debug0；DEFAULT释放后约240MiB WC残留照实记录，不当泄漏或全部回收证明。
- mt03 Tagged prefix已MEASURED_PARTIAL/exit0/12恢复/NullString环境精确恢复/owned清理；1200 source Texture聚合均allocation1、retiring0、physical匹配。
  严格外部join FAIL1200，唯一是旧bridge把allocation两ID导出0；已修源码并以新原生小case验证，不回填mt03旧JSON，不重采整前缀来赌PASS。
- nt02真实runner PASS：规范type32→type31合成fixture，两End和final实际2实体/1共享Mesh/4104顶点/2052三角四流与拓扑通过，保存成功。
  nr02 fresh strict原始FAIL保留，仅两条预期缺失几何断言失败；Scene.open及capture成功，4实体非几何状态完整、两空Mesh明确原因/null binding，无durable豁免。
  nullmesh-input02/expected-negative-audit01.json独立26项PASS_EXPECTED_NEGATIVE。两批Editor0/12恢复/owned退出；F wrapper收尾误读exit_codes的FAIL保留。
- 最新真实IPC审计PASS_SMALL_IPC_IDENTITY：390 managed primaries（45Texture/80RenderTexture/265非共享buffer）四字符串ID正确，0违规；116共享slice排除。
  23个buffer resource/owner不同但各自正确join，不误要求两ID相等；该小场景修复证据不替代mt03旧1200严格FAIL，不新增整前缀重跑。
- memory-prefix01原2512前缀MEASURED_PARTIAL/exit0，全部owned退出及12恢复通过，无End不当full PASS。
  终点memory只读oracle同owned checkpoint前后通过：Texture CPU实际23,304,899,911 B/1212个对象，allocator requested23,878,942,708 B，
  reserved-requested仅9,821,584 B；PSAPI private54,023,712,768 B、GPU logical24,663,500,844 B、native backing26,727,153,664 B分别呈现不相加。
  1212个Texture恰有1212 managed natives，retiring0；该次初始采样的direct Texture UPLOAD staging尚在ledger覆盖外，后续Tag及mt03证据见上方。
- 独立source统计：1200份unique encoded合1,338,982,134 B→完整mip decode23,297,959,032 B，约17.4倍；355个8bit linear data PNG严格灰度+alpha255，
  当前mip7,941,215,100 B，R8+replicate理论1,985,303,775 B（尚未实施或实测private收益）。详见memory-peak-rootcause01及新性能诊断笔记。
- md02同binary/同prefix/DRED的debug配置分支关闭control已完成；终点先VirtualQueryEx元数据再同样snapshot。
  runner新增显式diagnostic flag，默认不变、原锁和finally恢复；control同时影响experimental ShaderModels及pipeline cache eligibility，不唯一归因D3D12库。
  此前mid01因pipe重建ENOENT未得stats，ERROR保留；F-only helper只对未连接ENOENT/EBUSY有界重试，实际新SHA及watcher启动旧SHA漂移另记。
- md02终点已成功：debugoff的private仍54,047,649,792 B，自有allocator请求与baseline完全相同；VirtualQueryEx完整11272regions/0.909s，
  其中MEM_PRIVATE53,875,122,176 B，WC保护0x404为27,729,571,840 B，普通RW26,138,308,608 B。不以protect唯一归因driver或UPLOAD；
  后续Test-only MEMORY-REPRESENTATION已运行，数据见上方最新记录；此处保留md02采样条件。
- Capture补充仅fingerprint opt-in的精确no-readable-mesh fallback，用于fresh reopen的空StaticMeshComponent保留非几何状态；其它错误/原limits仍FAIL。
  nullmesh-cpu01执行当前Capture源码的11项mock通过；后续synthetic type32负向native结果见上方nt02/nr02，始终不授权其Classify豁免。
- 本次candidate.json：Editor f0fa70f1…、Engine b17d3c76…、Plugin77940486…；Player749af6e3…及其Engine与Editor完全一致。
  集中构建暴露当前工作区缺MouseEvent/Widget/Path直接include及移出inline的CollectRetiredResourceStates缺导出；最小补齐后build-retry03四目标PASS。旧失败日志保留，不改变UI行为。
- native-small01真实installed operator PASS：冷暖两个独立appliedEnd checkpoint、source-wire-actual各141项/0失败；新增增量gate避免hash消耗driver预算，10步与恢复PASS。
  所有owned exit0/配置及原source/deps恢复；最终capture也有强摘要。reopen-small01 PASS_DURABLE_ONLY，实际跨进程四流/拓扑及durable字节证明通过，exclusions=0。
  visible-reopen-small01.json按原规则26项PASS；这是两个代表视角的数值图像证据，不是完整The Shed视觉验收。
- >4096/共享Mesh专项ls03 PASS：4104顶点/2052三角，两个实体在冷暖checkpoint各共享同一实际MeshObjectID/1摘要，独立31项与两次真实数组cap拒绝probe通过。
  nonmesh父节点null映射保留；Editor/Node/probe均exit0、12恢复、5 owned PID最终为空。large-shared-checkpoints01/result.json保存总报告。
  原native01长路径保存失败与ls02 F-only wrapper漏参失败保留；仅缩短harness路径/补参数，没有改生产源码、binary或断言。
- 2026-12-14恢复：HEAD仍为c7ecc148，保留全部其它dirty/staged deletions；Editor/Engine/zip与交接SHA一致，Plugin DLL已漂移为16463028…，本次统一重建并单独记录候选。
- 四份F提案已核base并配套应用；wire/helper需忽略CRLF空白后apply（base文件SHA完全匹配）。Editor只读review通过，32 submesh原上限保留。
- `resume-20261214/fingerprint-semantic01.json` CPU22项通过，含4流改字节、winding/重复失败、整tri重排通过；22个Addon模块source/zip/installed完全一致。
- 每End checkpoint严格关联owned PID/run/sequence，checkpoint内按MeshObjectID去重；source_snapshot和最终capture在显式--engine-checkpoints时也请求指纹。
  replay原wall包含oracle暂停；native每sync trigger重置在前一checkpoint完成后，总wall保留全部开销，不做相减收益。durable新schema集成审查/修复进行中。
- M0–M2历史USER-RELEASED WITH LIMITATIONS，M3 historical SCOPED PASS；旧完整The Shed失败/缺基线不追认。新无SDK M3 cold guard FAIL独立保留。
- M4生产复用、生命周期/像素有界验收和Debug整合已完成；所有改动未commit/push/merge，保留巨大其它dirty/staged deletions。
- Engine：scope=registry lifetime/mount epoch/source/schema/Scene；facts weak且16,384条/64MiB，canonical Mesh1GiB。输入全SHA/read lease、Texture完整recipe/current CPU/owned source、Material语义、Mesh exact wire/current arrays均验证。
  Texture schema2按实际decoder extension+完整recipe+编码内容SHA+role跨path共享，immutable版本URI/overwrite=false防一个消费者更新污染另一个；没有跨进程命中承诺。
- Blender：既有payload/prepared4096、atlas4缓存补完整input/output proof与PNG ready barrier，未知graph miss；默认2048/bake identity不降级。
  干净FILE/packed proof避免隐式像素加载；两类oversized树6实例走原prototype/instance，其余28,461静态merge，完整源共28,467实例/9proto。
- Texture canonical backing/command真实fence staging已修；CPU119/101、DX12 texture682 PASS。Sender native08 275/68cases、instance-budget41、helper62/owner70、content-fixed01真实wire51 PASS。
- 最终zip与22模块一致，隔离installed-final01；native-small04真实operator冷暖、10步increment恢复、source/wire→最终actual各56、durable reopen-small02、原严格近景26及payload语义/22artifact6 PASS。
- 最终schema2 ABBA（材质表/RHI修复前冻结binary）：work39 PASS；warm Apply1043.3145→94.4995ms（-90.942%）、End1114.3525→133.107ms（-88.055%）；
  cold1021.409→1111.226ms（+8.793%）。完整source14,902,192B和Texture snapshot162,179,756B仍hash；不能称所有成本改善或新binary同条件重复。
- native capturer配置曾漂移：旧runner读repo seed而实际runtime启RenderDoc。现在核实际exe-dir config、--disable-native-capturers临时RDC/PIX off并finally恢复原bytes，F盘editor-user-dir隔离；旧报告不改。

### 完整源失败与已闭环修复
- full01因人工保护主动停止，无End；不是自然OOM/device removal。full02约36min后固定512材质表越界，日志无name的原FAIL保留。
  材质表按required_count/fenced slot几何增长新Ref，严格bounds不变；Debug、真实BUFFER-POOL53及原前缀seq2089/513Mat/893decode/17,051,242,684B回归通过。
- full03约56min/661bake、发2508records、CPU日志到2508后D3D12 #642 CreateCommittedResource E_OUTOFMEMORY，隔离crash指向UploadBuffer大页CPU-UPLOAD staging。
  Editor2170/Blender1、guard无signal、owned/所有配置/原源与deps恢复。D pagefile实际动态增长，不把旧55GiB估算当固定硬限。
- command completed大页从current/retire按真实fence或显式abandon立即回收；open、closed可提交、started未stamped继续pin。
  小页高水位/generic FrameUpload Reset原样。GPU UPLOAD-PAGE2696/8cases、384words+4全body12,583,680B独立验证，STATE-CORRECTNESS25/38全部PASS、0errors/GBVoff。
- upload-prefix01仍FAIL：safe diag2497 source_decode1181/load_external1180/22,973,599,548B，debug后来到2504。
  #834 MAP/kernel OOM发生在异常unwind的Page释放；下层queue先见UINT64_MAX，原始removed reason未记，不能锁定末次申请为唯一根因。
  记录证明同一mesh_data_buffer persistent源189,540,096B又复制command大页同量；累计attempt不是live RAM，completed页回收生效仍未解决全部故障。
- GPUOnly初始去掉额外heap shadow/command大页，完整immutable version+strong owner同Metadata锁发布；new native强制copy并正确失效/登记generation cache。
  CPUUpload requested整段shadow/prefix保留；frame B→recreate仍由合法captured binding恢复，不读失效frame POD或拿更旧A冒充B。
  queue sentinel先现有ReportDeviceRemoved记录原始reason/DRED。Debug整合PASS；两次新增test私有/未export调用问题均仅test改既有接口后窄编PASS，日志保留。
- buffer-initial-gpu01真实BUFFER-READBACK91 PASS；独立六份/18,874,368B、旧新旧/recreate/captured-frame/inflight/旧CPUUpload/async全部通过，shadow0/command large0/retire复合assert0。
- **upload-prefix02 MEASURED_PARTIAL成功**：last2509、1193decode/23,174,926,124B、queue0、5audit、Editor0/Node0/owned退出和完整恢复、native errors0。
  独立upload-prefix02-upload-audit01 PASS3349markers，1296有效persistent initial/46empty分组、全部shadow0、无同owner+command额外initial大Copy；18个非initial Mesh Copy保留。
  DRED/noSDK明确，仍无End，不称整场GPU/视觉验收，不做跨native/replay RAM%或唯一OOM根因声明。

### 当前实体/Residency缺口
- entity-lifecycle01仅harness等FileAppender End未flush超时FAIL，Engine实际End13 completed，Editor0/配置恢复。
  root已修为owned runID+PID JSON真实Begin/End gate；耗时取完整行，必要显式debug fallback且重叠一致，结束后FileAppender再验。旧FAIL保留。
  diagnostics-off明确log-only，receiver无Engine；source-reference时runner window包含report/oracle就绪开销。旧diag positive/wrongPID/missingRun CPU PASS3。
- entity-lifecycle02实际driver FAIL，add/warm/delete、End前不提前prune、合法End prune均PASS，readd几何/绑定/pose正确但共享Mesh GUID分裂；所有owned退出/恢复通过。
- entity-lifecycle02-cache-audit01确认两层：Scene Ref<Mesh>仅snapshot lifetime，默认10s grace后Registry合法evict清current；测试原“B自动pin”前提错误。
  同时cache.Find只返回first alive exact entry，旧alive但已noncurrent不剔除，遮蔽同一步新valid候选，造成额外同geometry Create/Save。
- **生产consumer/cache修复已Debug/CPU通过**：失效candidate剔除重试；实际LiveLink Scene消费者接既有Scene-owned AssetReferenceBinding/ResolvedAssetSet RuntimeRequired demand。
  facts保持weak，不关Residency/改budget/grace；独立provider/channel只替换自己latest bundle，不覆盖其它GUID-only依赖束；destroy/rollback/Scene结束释放，Begin/disconnect保留仍存在实体的需求。
  检查prototype pending logical sync pin与World实际owner；transient仍不强制持久化。优先复用现有设施，不新增全局cache/manager。
- build-live-consumer-residency.log整合PASS；scene-consumer-cpu01.log/其result.json **CPU180 PASS/scene_binding_channels_verified**，mesh-cache-live-invalid01.log PASS全部identity/collision/weak/budget/invalid-alive。
- entity-lifecycle03真实driver **206项全部PASS**：11.016s grace后consumer>0/explicit_keep0、严格旧GUID/zero-work、删除末consumer后pin0→正常trim卸载、orphan只1canonical Mesh、warm0、disconnect/reconnect需求保留。
  但Editor退出3221225477/0xC0000005，整体summary **FAIL**。entity-lifecycle03-layered-audit01独立14项PASS，Driver/observer退出0、原packet及18组依赖SHA/bytes、12文件恢复全部核对。
- 退出AV已定位：Plugin内std::make_shared<ResolvedAssetSet>的control-block析构代码位于Plugin DLL；Plugin卸载后Scene::Shutdown最后释放owner跳入已卸载代码。
  最小fix：EntitySerializer.h/cpp导出Engine工厂CreateResolvedAssetSet，Plugin唯一创建点用工厂；Scene保留同owner，不clone、不提前清实际需求，Streaming prepared owner身份合同不改。
  build-scene-binding-engine-factory.log整合PASS；scene-consumer-cpu02.log/result.json **189 PASS**，含真实factory/shared use_count/weak最后consumer释放及原channel/pins。
- **entity-lifecycle04/session77953已PASS/exit0收集**：原206逻辑全PASS、Editor0/observer0/owned退出、12文件恢复/原packetSHA、native errors0、最终timing file复验true。
  这次明确覆盖Plugin卸载后Scene bundle正常析构；不把entity03原退出FAIL追认为PASS。测试默认51不变；仅opt-in entity lifecycle加safe_write grant调用现有trim，不借test-only pin。
  root observer独立review补齐：最终FileAppender timing不一致硬FAIL，复验经cleanup且只解析timing不让预期负向Apply阻断恢复；diagnostics-off累计index+1且元数据可缺；拒重复runID；prefix标签明确无End。
- **full04实际已启动**：full04-command.json/full04-start-provenance.json，guard runner2776仅供启动关联，操作任何PID前须重新核CIM。
  原source/default2048/installed-final01真实operator，cold+warm、source reference、10increment、capture/save、noSDK；DRED与upload diagnostics开启，明确是诊断条件下单pair观察，不是稳定timing control。
  原full_cold_memory_guard规则不改，不改OS内存设置；原full03/prefix01失败保留，不由新run开始宣称修复所有历史问题。
- full04现场检查点（2026-12-13 22:43 HKT）：462 bake / Engine seq2101 / 517 Material，已越过原512容量故障位置，queue0、native errors0，尚无End。
  Editor private38.82GiB、系统commit70.30/72.37GiB、available3.64GiB；只读CIM确认D页文件由25,606MiB动态增长到39,086MiB（14:17/14:38 UTC采样），未改OS设置。
- **full04最终FAIL**（约23:05 HKT / 659 bake）：Editor2170/Blender1、guard无signal、全部owned退出、source/dependencies及全部共享文件恢复true；没有End。
  新隔离crash位于D3DCommandBuffer构造CreateCommandList（cpp:128）→RHICommandBufferPool::Get→GpuCommandWorker boundary；debug #834 MAP_OUTOFMEMORY_RETURN。
  不是旧prefix01的Page析构栈；安全Engine JSON停2509、完整CPU日志后来到2512，不能混作同一完成边界。
  DRED flags已开启但现日志无实际removed-reason/DRED输出，不能凭最后UploadPageCreate唯一归因；当前检查command pool分配/ready/sentinel与真实内存同sample证据。
- full04-failure-audit01.json：最终FAIL、审计14 PASS；4072 samples回放guard一致，无signal/持续normal最长1.010s/extreme0。
  peakcommit88,585,564,160B及该sample limit89,756,639,232B（headroom1,171,075,072B），不拿跨sample极值拼压力。
  原raw完整2511 records/last2512/727Mat/655Mesh，无End；content-prefix-input04全部2384 dependency逐SHA/fallback0，prefix SHA6c420b1b5d9b3ea6798e7f5c127ccf33d53043734ca1ae90de918fb399eb9f06。
  独立schema2预期safe2509=1196decode/23,275,589,416B，CPU/raw2512=1200/23,297,959,032B，差异只属范围，不是优化。
- 已实施最小invalid-device/diagnostics修复：pool acquire/grow前核fence sentinel，锁外经GraphicsContext默认空hook→DX12既有一次性actual-reason/DRED报告。
  opt-in grow census与ctor allocator/list pre-marker含raw reason/fence/DXGI；API返回FAILED准确HR记录；正常初始10/cap128/growth/wait/IsReady/retire不变，不抑制debug break。
  因为原pool在cap前遇lost fence会将所有候选判不ready后尝试扩容，可能绕过实际reason；这是边界与证据缺口修复，不宣称OOM已解决。
  build-command-pool-diagnostics/build.log集中编Editor/AiluBlenderLiveLink/RhiValidation（build-debug）PASS；独立review无新增阻塞。
  command-pool-state01/native：25 cases/38 transitions/0errors；command-pool-page01-analysis.json：2696 checks/8cases/384words+四全body12,583,680B PASS，正常池/retire路径通过。
  command-prefix01采用原完整prefix04，DRED+uploaddiag/default debugbreak，settle120s，timeout1800；无End不可full PASS。
- command-prefix01最终**MEASURED_PARTIAL成功**：591.764s、last2512/1200decode/23,297,959,032B、queue0、Editor0/Node0/owned退出、全部恢复与native errors0；120s仅观察，不称GPU完成。
  新census仅见启动时grow到pool_size22后创建、当时全部available但pending；不能由此归因无限增长。当前final binary原生组合故障仍未闭环。
  command-prefix01-layered-audit01.json独立19项PASS：13 grow均集中启动1s、23 allocator/list marker完整配对、所有pre-reason为S_OK，无sentinel实际触发；原full04 FAIL保留。
- 为避免后续引擎迭代每次仅得到同一失败前缀，先独立产完整Blender wire/source refs，再用完整流迭代引擎，最后仍须完整native验收，不将receiver替代Engine成功。
  最小runner变更允许receiver+installed operator/source-reference，incremental仍native、capture仍拒receiver；原native默认/质量不改。
  receiver-operator-small01/session69268 **PASS**：两合法wire End/receiver与sender流完整SHA一致、Blender0/源恢复；独立source-wire-0/1各28项PASS，仅source_wire_only、无Engine actual。
  shed-receiver-full01原计划为原I:/Downloads/the_shed/the_shed.blend/2048/installed-final01/operator，2sync+source-ref，timeout21600，仅Blender+FastReceiver，不启Editor/不改Engine配置；现已用户停止。
  命令：Python -B Test/BlenderLinkPerformance.py --mode receiver --source-blend I:/Downloads/the_shed/the_shed.blend --sync-count 2 --installed-addon --addon-operator --source-reference --output F:/AiluEngine/TestArtifacts/blp4-20261213 --stage shed-receiver-full01 --timeout 21600 --startup-timeout 180。
  环境PYTHONPATH=blp1/pydeps，BLENDER_USER_SCRIPTS=blp4-20261213/installed-final01，PYTHONDONTWRITEBYTECODE=1；生产Addon/Engine冻结。
- 等待期间只读准备（尚未执行/落repo）：memory-observer-prepared01/{memory_observer.mjs,README.md,prepared.json}可对未来owned Engine进行有限memory.stats；显式选项才snapshot/inventory，不相加CPU/GPU/DXGI域。
  incremental-helper-patch01/incremental-helper.patch拟将fallback候选与inspect硬cap4096对齐、纠正“无整景scan”耗时标签，并要求transform/vertex changed确实不同baseline/restore确实恢复。
  F内proposed Python/JS AST/node syntax通过；preparation-report.json复用native-small04两原report各4条共8条新assert全部真，沿用1e-4，保留triangle winding；不是fullsource新执行。
  这些测试helper提案仍未落repo；此次停止不再应用或继续验证。
- **用户停止已闭环（2026-12-14 00:27 HKT）**：590 bake，raw/received 2360完整records/seq2→2361/166,814,974B同SHA；portable同完整边界，无End/无source refs。
  receiver-full01-user-stop01.json保留fresh CIM/同handle仅停止owned Blender证据；runner finally结束，原summary FAIL/WinError10054/Blender1保留，逻辑状态USER_STOPPED，不是新的自然故障。
  receiver-full01-user-stop-audit01.json audit PASS：全部owned/PNG worker/conhost退出，源SHA及422依赖未变；receiver无Engine配置改动，restoration count0。
  source Blender cache已随退出丢失，不能从590批续跑或把不同GUID/session前缀拼接成完整流。
- **actual全内容验收缺口仍OPEN**：当前validator actual侧仅counts/material/pose等，positions SHA仅source→wire；不能追认全部actual mesh bytes已验。
  三份配套F-only提案已冻结：proposed-mesh-fingerprints-editor01、mesh-checkpoint-proposal01、wire-actual-fingerprint-patch01；均未repo应用/构建/native。
  Editor提案opt-in SHA四流+保winding/重复的triangle multiset；Capture每个appliedEnd实际checkpoint/局部ObjectID去重；validator CPU smoke22通过，missing摘要INC。
  新schema与durable reopen调用链还需集成审查；完整提案路径、SHA、验证边界与下一步见HANDOFF。

## Decision Log
- weak facts不拥有实体/资源长期lifetime；真实consumer需求归Scene/既有asset binding，Cache失效不等于可跳过current proof。
- 纹理共享用完整content/codec/recipe且immutable source URI；每incoming path全SHA+lease，未知bake输入miss。
- 所有resource/native释放以真实fence/显式abandon；UINT64_MAX不是完成，异常展开错误不冒充唯一原始原因。
- **用户已确认原offline范围**：会话内验全部geometry；离线仅durable并逐项列transient缺失，不扩展完整offline重建。
- 性能按cohort/机制分开；历史M3 PASS、新cold guard FAIL、旧schema2 ABBA和未来新binary full不拼为同条件，采集≠像素或视觉PASS。
- 2026-12-14用户要求停止并交接；保持M4 OPEN，冻结所有未应用提案，不继续native/build，不新建automation。

## Surprises & Discoveries
- 两代表视角source预检PASS26，完整positions SHA一致，矩阵/bounds/投影误差<1e-6；旧GUID仅输出label，非full实际身份。
- full03原DRED关；下一诊断支持--enable-dred临时改实际runtime flags并精确restore，非相同timing control。
- FileAppender硬break可半行且End可缓冲；保留原始debug与隔离crash，runner native_failure_evidence单列hash/0x87A，不读repo已恢复旧crash。
- 完整source snapshot仅在两End后一次抓最终warm actual；两份source/wire可比最终unchanged state，不称两个actual时点。

## Validation
| Gate | Status | Evidence under F:/AiluEngine/TestArtifacts/ |
| --- | --- | --- |
| M0–M2 / M3 | 历史放行 / historical scoped PASS | history-through-m3；blp3-resume-20261213/m3-scoped-acceptance.json，新cold guard FAIL保留 |
| M4 scoped quality / cost | PASS scoped / warm收益+冷开销 | blp4-20261213/native-small04、reopen-small02、m4-small-visible02、m4-content-payload-parity01、m4-resource-content-ab01 |
| RHI可靠性 | PASS组件层级 | material-buffer-gpu02 53；upload-page-gpu01-analysis2696；upload-state-gpu01 25；buffer-initial-gpu01-analysis91/6全body |
| 原失败prefix | MEASURED_PARTIAL成功 | upload-prefix02/scene_0/summary.json，upload-prefix02-upload-audit01.json；无End，不当full PASS |
| Entity lifecycle | PASS206+正常退出 | entity04 summary/driver全PASS、Editor0/observer0、恢复/输入SHA，entity03整体FAIL保留 |
| 新pool边界 / 前缀 | Debug/STATE25/UPLOAD2696；MEASURED_PARTIAL | command-prefix01及layered-audit19，1200decode/23,297,959,032B，无End |
| receiver通路小fixture | source-wire-only PASS28×2 | receiver-operator-small01，无Engine actual |
| 完整The Shed | OPEN；full04 FAIL / receiver USER_STOPPED | 无完整End；receiver stopped590bake/last2361；user-stop-audit恢复通过 |
| actual内容 / 小fixture | Debug/native/reopen PASS scoped | resume-20261214：冷暖各141项、增量恢复、fresh durable内容及代表近景26；非完整The Shed |
| 内存分域 / 表示机制 | MEASURED_PARTIAL / DIAGNOSTIC_ONLY | memory-prefix01、md02、mt03；memory-representation01；不宣称峰值下降/OOM修复 |
| staging / IPC身份修复 | Debug / TEXTURE-INTEGRATION / small IPC PASS | candidate-projection01；texture-tagged02 1869；IPC审计390 primary，旧mt03 FAIL保留 |
| null mesh严格负向 | PASS_EXPECTED_NEGATIVE 26 | nt02 runner PASS；nr02 strict FAIL必须保留，无durable豁免，全部owned退出/恢复 |

## Blockers
真实full cold/warm/incremental仍未完成；full04 #834/CreateCommandList根因尚未闭环，不能由新组件/prefix通过唯一反推已修。
actual全内容摘要已应用且小场景通过，完整场景内容验证仍缺；receiver用户停止后没有完整wire/source refs。
新无SDK M3 cold guard FAIL保留；完整整景稳定加速基线不可用。完整offline transient恢复为用户确认的follow-up。

## Next Step / Resume Protocol
1. 恢复时先读README、本文件、当前m4及交接历史；检查本次实际owned进程和锁，不能使用交接旧PID。
2. >4096共享Mesh、null mesh严格负向、原前缀内存分域及小机制诊断均已完成；不重复未受影响suite。原OOM峰值仍未逐字节归属。
3. 用户已要求R8暂不做；二维/逐通道/UV/输出共享有界子阶段已完成，不重复已通过suite。多图非线性、UDIM、空间及normal-role仍回退，完整The Shed收益待实测。
4. 新完整source receiver必须新stage重新开始，旧Blender cache已丢且没有End；不能拼接前缀。
5. 完整wire/source/actual内容、最终native cold/warm/10增量、capture数值/图像及用户确认的durable-only重开分别验收。M3最新cold guard另用同binary对照解决，不能自动放行。
6. full04-acceptance-commands01.ps1要求旧full04 PASS，当前禁止执行；未真正完成不归档，不commit/push/merge。只用build-debug，所有产物/TEMP在F，不扩大无关suite。

## Outcomes
已按用户要求恢复；M0–M2历史放行、M3历史scoped通过；M4有界质量/consumer/诊断前缀有证据，full04 FAIL及新cold guard保留。
完整receiver历史停在590bake/last2361，无End；actual强摘要已接入并完成小场景冷暖/增量/重开验证。**M4及整体计划尚未完成；当前状态以本文件为准，HANDOFF为恢复前历史。**
性能笔记：Doc/performance/2026/2026-12-12-blender-link-m3-asset-index.md、2026-12-13-stationary-camera-interpolation.md、2026-12-13-blender-link-m4-resource-reuse.md、2026-12-14-blender-link-memory-peak-diagnosis.md。
本次新增：Doc/performance/2026/2026-12-14-blender-link-bake-scope.md（实现/原理/失败与证据边界）。
