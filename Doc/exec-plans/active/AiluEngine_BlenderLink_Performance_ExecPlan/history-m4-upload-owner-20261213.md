# Progress — Blender Live Link Performance

## Current Milestone
M4 — Cross-sync Reuse / **PREFIX02 PASS / LIVE CONSUMER RESIDENCY FIX**（2026-12-13）。用户要求持续完成所有milestones；不把此指令当作自动放行。
当前只需README、本文件、m4-cross-sync-reuse.md。M0–M3历史在history-through-m3-20261213.md，M4实现/失败详情在history-m4-fixtures-20261213.md。

## Progress
- M0–M2为历史USER-RELEASED WITH LIMITATIONS，不追认完整The Shed成功、旧device-removal/AV或51.9GB原因。M3历史SCOPED ACCEPTANCE PASS保留。
- M4生产已冻结并Debug整合通过；追加共享纹理版本修复的窄编通过。未commit/push/merge，保留所有其它dirty。
- Engine：同Registry/mount/source/schema/Scene范围的bounded weak facts；逐Apply完整source SHA+短read lease、完整Texture recipe、Material依赖/当前语义、Mesh exact-byte/current-array校验。
  facts16,384条/64MiB逻辑metadata，canonical Mesh1GiB；不长期pin旧资源，不跳过实体/层级/visible/slot/prune对账。
- 共享Texture的旧固定URI在A-only recipe/content变更时会污染B，alias-control01已真实FAIL。改完整key版本URI、overwrite=false，既存未知URI选新后缀保留旧消费者；
  helper57和alias-fixed01真实wire42 PASS；这是schema1历史检查，随后schema2内容共享见下，不承诺跨进程命中。
- Blender：复用既有payload/atlas/prepared缓存，以完整输入/output proof和ready barrier验证，未知输入miss；默认2048、保守bake identity不变。
  native08 PASS275/68cases，instance-budget01 PASS41；干净FILE/packed proof不隐式加载像素。两类超200k loop树prototype走既有普通instance路径，其它eligible继续merge。
- CPU memory：imported Texture仅保留canonical backing，CPU访问/region/重建指向同数据；2D/Cube/3D staging沿真实cmd submission fence退休。
  texture-cpu02 PASS119、decode01 PASS101、真实DX12 TEXTURE-CPU PASS682/0errors（debug layer/InfoQueue，GBV关闭）。不等同旧OOM已修复。
- 最终Addon zip与22源码模块逐文件一致，隔离安装installed-final01；package-final01报告记录SHA。native实际使用registered connect/Full Sync operator，不保存用户prefs/blend。
- native-small01像素恢复原FAIL：同像素被Blender从RGBA改存RGB PNG。保留每次源文件全SHA相等，跨步骤独立解码RGBA8逐像素exact，未放宽像素阈值。
- native-small02在baseline snapshot对非Mesh误请求mesh summary而FAIL；测试器已按RPC合同分组，生产未为此修改。所有旧失败保留。
- 最终native-small03 PASS：真实cold/warm、10步transform/vertex/factor/pixels变化与恢复、source/Engine最终恢复、配置恢复/owned退出均成功。
  独立bpy→wire→baseline actual Engine冷暖各PASS56；capture/save成功；fresh reopen-small01 PASS（Editor/Node exit0）。原plan/原阈值可见近景PASS26。
- 六轮实际config verified交错控制全部正常退出：source-single01、reuse-disabled01、reuse-enabled01、reuse-enabled02、reuse-disabled02、source-single02。
  m4-resource-ab02.json工作/输入审计PASS39；warm Apply中位1038.072→96.4425ms（-90.709%），End applied1109.753→135.7635ms（-87.766%），范围分离。
  warm Decode/Create/Build/Save/DB/copy=0，但完整source14,902,192B和Texture snapshot162,179,756B仍hash。cold Apply多40.4725ms（+3.792%），明确是复用准入成本/当前条件下的开销。
- m4-replay-payload-parity02.json PASS6：与干净M3 exact raw replay比较全部Texture语义/source bytes、Material绑定及22种artifact section签名。
  仅按完整语义归一Texture版本URI/名称，依赖表按无序集合重排，不忽略有效recipe字段。初次把含变更遗留的native项目当干净raw baseline的失败报告保留。
- 新无SDK的M3 source groups复验m3-source-groups-final.json：work118项全PASS，warm完整持久化137.128→124.446ms（-9.248%）；cold持久化范围重叠，
  cold wholeApply guard FAIL（中位+1.949%，分布边界仅差0.160ms）。该新整合binary/新URI布局结果不是历史M3总成本；不把本轮整体性能写PASS，不覆盖旧数字/失败。
- 完整The Shed `shed-full01/scene_0`已因实际提交压力安全中断：峰99.204%；逐行复核发现limit曾短时增长约1.008GiB，但不足以消除当时压力，不能再写完全无增长。
  解码约8.7GiB时尚无End，不能称cold完成或自然OOM/device removal，亦未证明更大pagefile增长不可能。
  root仅在CIM命令行核实归属后停止owned Blender37612，parent runner finally关闭Editor41804（exit0）、所有owned退出、配置/源及依赖SHA恢复通过。
  `shed-full01-safe-stop.json`保留决策和原sample，summary保持FAIL/incomplete。原源SHA fe6294a8…6e1，默认2048和安装包未降级。
- 正在量化本轮已导入Texture的完整recipe/编码source SHA重复率，并评估同decoder/完整recipe/完整编码内容的跨path复用。
  仅在immutable版本URI和所有current/owned source验证均保持、每个incoming path仍完整hash/短lease时实施；不改Blender bake identity、不降画质、不引入全局或跨进程cache。
- 上项已实施：TextureContentKey schema2=小写实际decoder extension+完整recipe+SHA+role；同路径和不同路径均逐输入hash/lease，current/owned source proof保留。
  World保存真实incoming codec suffix。content-control01旧binary真FAIL，build-content-reuse通过，helper62、content-fixed01 native51 PASS（同stamp/recipe隔离、不同decoder边界）。
- 实际505旧doc审计为318组，但旧Engine最终比录制多1395/1396两条Material。content-prefix-input01只保留原durable1394前缀，逐路径同bytes替换，不补End。
  content-prefix01真实MEASURED_PARTIAL（queue0/seq1394/无End/Editor0/配置恢复）；content-prefix-matched02独立PASS7081：同输入500纹理→313唯一，
  10,004,812,488→5,905,579,628 decoded/staging bytes，187hit；复制430,632,887B也精确对齐。不可用旧505与新500直接算收益，不当完整Shed通过。
  Export recorder现每completed-send callback后flush Python缓冲，非fsync保证，减少主动终止丢记录窗口。
- 最终schema2 native-small04也已PASS：source→wire→Engine冷暖各56、10steps增量及恢复、capture/save、fresh reopen-small02、严格m4-small-visible02 PASS26。
  最终四轮content-disabled01/enabled01/enabled02/disabled02均PASS，m4-resource-content-ab01 work39；warm Apply1043.3145→94.4995ms（-90.942%）、End1114.3525→133.107ms（-88.055%）。
  cold Apply1021.409→1111.226ms（+8.793%）单列准入开销；最终m4-content-payload-parity01完整语义/22artifact PASS6，不称所有成本改善。
- shed-full02使用F盘full_cold_memory_guard.py包装原runner，guard report full02-memory-guard.json，命令full02-command.json；默认2048/原bake identity/最终zip/实际配置noSDK均保留。
  guard离线PASS23且full01全685采样不会误停；允许短峰和>=256MiB响应增长，持续30s压力>=98.5%且可用RAM<1GiB才核实CIM/parent持handle停该owned Blender。
  极端headroom<128MiB且可用<256MiB持续5s另保护；原runner仍负责Editor与配置finally，不改OS配置。
  **该轮已FAIL并清理**，约36min/bake456/1714passes，Editor1/Blender1、无guard signal、原源/依赖与全部配置恢复，owned均退出。不得再按上述旧PID操作。
  真正异常仅写editor-state/FileAppender_log.txt:2716：Buffer upload exceeds requested bytes or has null source；Blender连接关闭和GpuCommandWorker Stop均为后果。
  full02日志审计证明最终DBWIN/engine copy同到seq2088且691条SlowApply一致；先前“只到1514”是早期观察，不能写transport已丢后段。
  EditorMain outer catch直接FileAppender.Print，不走OutputDebugString，解释最终异常只在文件。runner已改用隔离FileAppender为authoritative metrics/error源并保留debug transport。
  本轮CIM证明D pagefile 24GiB→26643MiB→32858MiB；2214个PSAPI样本maxlimit69.2897GiB、峰pressure99.502%，无已确认OOM/device-removal，不把内存估算当本次错误。
- 独立content-prefix-input02保留全部2088条已落盘记录，lastseq2089（513Mat/452Mesh/无End），1682路径逐SHA、无fallback；预期report PASS7546：
  完整prefix应893个唯一Texture、17,051,242,684 decoded bytes；比旧Engine2088 checkpoint多2089一条Mat/4图89,478,480B，不能混算。
- 已确认并修复一项必然越界：PrepareMaterial上传完整稳定CPU LUT，FrameResource却固定512项。现按cache.size向fenced slot owner请求几何增长/CreateSync新Ref，
  512仅初始floor，不resize旧native、不改material IDs、不放宽bounds，检查u32上传byte-range；异常增加buffer name/bytes等以定位其它caller。
  build-material-table-growth.log整合Editor/Plugin/RhiValidation PASS；material-buffer-gpu02真实BUFFER-POOL **PASS53/0errors**，debug层/InfoQueue完整，GBV off。
  实际512→513→1025全word读回、旧Ref保留、旧512仍拒513/过大请求拒绝均通过；gpu01仅CLI要求fresh目录而FAIL保留，未触及生产。
- material-prefix01/scene_0已完成MEASURED_PARTIAL：原失败输入全部2088条/lastseq2089应用，513Mat、893 decode、17,051,242,684B精确符合独立预期；
  completion audit五项通过，Editor0、owned全部退出、配置恢复，无End不称完整Shed通过。新authoritative FileAppender路径实际使用/配置核实通过。
- shed-full03/scene_0运行命令与旧工具session23579/runner PID28548仅供历史关联；**该轮已FAIL并清理，工具exit1已收集，勿操作旧PID**。
  默认2048/installed-final01/真实operator、cold+warm+source-reference+10增量+capture/save，沿同memory guard运行。
  full03-command.json/full03-start-provenance.json/full03-binary-provenance01.json记录新身份，原full02 frozen报告保留历史。
- shed-transform-preflight01.json只读预检PASS：28,467实例/9proto矩阵有限且无singular，min abs(det)=2.3752e-7 >1e-12；
  28,461 eligible static merge、6 oversized fallback，1,070非空direct矩阵亦通过。仅数值合同，不当完整native或published数量验收。
- shed-view-preflight01.json PASS26：两代表对象full source名称唯一、完整positions SHA与旧plan输入相同，世界bounds/矩阵及camera投影误差<1e-6；
  旧GUID仅输出label，不能当full实际身份。transient离线缺失对遮挡/GI/阴影/反射的影响仍INCONCLUSIVE。
- 后续容量只读审查无本source必然触发的第二处512上限；software TLAS65,536/primitive131,072，完全展开有效submesh估算36,942低于两者。
  descriptor retiring/ring实际占用、其它Engine实体/完整pass仍需运行，不从静态估算宣称native安全。
- 最终审计comparison-audit01/audit.md/json列17个冻结证据；M0→M4整Shed稳定加速基线不可用，历史M3/新cold guard FAIL/旧binary ABBA/新full03不拼为同条件。
  m4-remaining-acceptance-audit02.json给最终分析CLI。full03只在两End后抓一次actual baseline snapshot，两份source/wire均对最终unchanged warm actual，不能称两个actual时点。
- 新opt-in实体fixture已静态验证，待full03清理后跑entity-lifecycle01：ordinary+两shared instance add、warm、显式delete、End前不提前prune、End后prune、readd/恢复；
  实际query集合/独立triangle CPU数组/绑定/shared asset/命中与昂贵工作量均断言，默认原51路径不改。未运行不记PASS。
- durable-only reopen入口已静态/CPU13验证；以完整benchmark SHA/合法End、source-wire-actual PASS、type32及derived UUID共同确定geometry例外，全部实体状态仍必验。
  reopen-durable-integration02真实离线PASS8：原native-small04 source/wire/actual再验56，0排除、2durable Mesh保留，22文档/41文件全SHA roundtrip通过。
  integration01因新helper把.ailuproject当目录而FAIL已保留，仅修测试路径descriptor→parent；真实fresh reopen仍待full03清理。
- full03已越过旧失败边界：当时检查516Mat/seq2088/queue0，无旧buffer异常；原始源/质量不变，继续完整cold，不能据此前缀追认整场成功。
- **full03最终FAIL**：661 bake batches、发送2508记录，Engine debug末已应用seq2508，之后D3D12 CreateCommittedResource返回E_OUTOFMEMORY #642并BREAK；
  Editor2170（0x87A debug-layer异常）/Blender1，全部owned退出、所有配置/源及依赖恢复，guard无verification/signal/error，不能称完整cold或device-removal已解决。
  真实crash仅使用stage/editor-state/crash.log（repo shared crash已恢复旧历史，不能混用）：UploadBuffer::CreateLargePage→Allocate→UploadDataToBuffer→D3DGPUBuffer::UploadImpl→GPUworker。
  是kCpuUpload/kCopySource staging创建失败，不是已确认目标DEFAULT分配失败；旧日志没有申请bytes，不能唯一归因driver或OS。
  3391个PSAPI样本：Editor peakprivate55,617,314,816B；system peakcommit88,868,057,088B，同刻limit89,503,760,384B/headroom635,703,296B/avail790,028,288B。
  较晚maxlimit90,595,069,952B不能倒用为分配前余量。guard重放max持续normal仅2.015s、extreme0、eligible0，按既定保护规则未停，非漏执行。
- 当前源码审查：UploadBuffer large保留current+上一Reset两epoch，small保留单recording高水位；不能称逐帧无界leak。
  fence-ready ReleaseTrackedResources尚不回收upload pool，idle list可能保留已完成large pages直到两次重用；正核实owner/fence并补真实申请/池bytes诊断。
  后续只先做原full03前缀正向回归与最小GPU owner验证，不盲重烘焙；不降默认质量或跳过未知bake输入。
- owner修复已冻结：ReleaseTrackedResources统一仅在submitted+真实fence完成或explicit abandon时释放全部native owner/当前及retire大页；
  open、closed仍可submit、started未stamped保持pin，Cancel/Clear显式abandon，MarkSubmissionStarted拒绝abandoned。小页高水位/generic FrameUpload Reset原样。
  新AILU_DX12_UPLOAD_DIAGNOSTICS=1创建前记录真实owner/申请/command/池bytes/DXGI预算；不以fence提前或关闭debuglayer换数据。
  六处StateCorrectness未提交清理改用正确CancelRecording，业务断言不变。
- build-upload-retirement.log中Engine/Editor/Plugin PASS；仅Rhi新test调用private Close编译FAIL，已改现有FinishValidationRecording，build-upload-retirement-testfix.log单target PASS。
  upload-page-gpu01/analysis真实**PASS2696/8cases**，原384 GPUwords+新增4个全body12,583,680B独立seed/FNV验证，全部open/closed/inflight/idle/cancel/unstamped边界通过；
  upload-state-gpu01 STATE-CORRECTNESS **PASS25cases/38transition subresources**。两者Debug/完整InfoQueue均0errors、GBV off，owned退出/原配置未变。
- upload-prefix01/scene_0原工具session17806**已FAIL并清理/exit1收集，无live native**：新binary回放原full03全部2508record/last2509，诊断开启，预计1193 decode/23,174,926,124B。
  原diag2504=1188/23,130,186,888B，CPU SlowApply2508=1189/23,152,556,508B，raw2509额外4张1k；范围差不当收益，旧GPU未完成不追认。
  创建前诊断与旧失败前缀仍不能证明full03 OOM唯一原因；通过前不重启完整native。
- runner新增独立native_failure_evidence：隔离engine_debug错误行及editor-state/crash SHA/exceptioncode单列，FileAppender阶段metrics保持原源。
  full03-native-failure-evidence01真实离线PASS3，能提取2条native错误/0x87A且空stage不读repo旧crash；原summary未覆盖。
- **prefix01最终Editor2170/#834 MAP_OUTOFMEMORY_RETURN/0x87A**，owned全退出/配置与输入恢复；safe diag2497 source_decode1181、外层load_external1180、decoded22,973,599,548B，debug SlowApply另到2504。
  这些是不同scope/时点的下界，不冒称完整1193。native_failure_evidence实际采到2错误和隔离crash SHA，不读取repo旧crash。
  debug最大Copy request mesh_data_buffer189,540,096B、BLAS41,211,232B；同条command126小页6,291,456B/large0/retire0，已完成大页回收确实生效，但未解决故障。
  同期还有同数据persistent_upload189,540,096B/BLAS41,214,208B，确认pre-native Initial CPU copy→persistent native page→command native大页的重复暂存链。
  不能把累计attempt bytes当live RAM，不能从末条preCreate日志唯一定位失败申请。
  crash下层D3DQueue.cpp121在completed_fence==UINT64_MAX后throw，再BoundaryCmdGuard unwind→Cancel→Page析构中出现#834；可能为二次诊断，原始device removed reason尚未记录。
- 当前必要修复：仅GPUOnly去掉_initial_data堆副本，完整immutable version/strong owner与generation在Metadata锁下发布；新native直接使用既有persistent page记录Copy并Retain，
  native-create强制初始化并同步该command generation cache，确保recreate和旧snapshot重放正确。kCpuUpload完整requested-byte shadow/prefix保留。
  该实现已冻结并实际Debug/GPU验证（见下）。D3DQueue沿已有ReportDeviceRemoved先记录原始reason/DRED再throw，不另建诊断系统。
  runner已加显式--enable-dred临时开启实际runtime breadcrumbs/page_fault，原配置finally逐字节恢复；默认不变，下一prefix诊断不当相同timing控制。
- 架构边界：pre-native一律forced persistent且必须初始化完整；GPUOnly首次上传后旧实现已free heap shadow，后续frame B→recreate原本就靠captured binding恢复。
  保留该frame/ticket合同，不读取无法证明存活的frame POD、不用更旧persistent A覆盖B；新增同frame B→recreate→captured Ensure(B)数值回归。
- build-initial-buffer-version.log中Engine/Editor/Plugin PASS；新test concrete RequireState非export导致LNK2019，root仅改已有command->RequireState(resource)同路径，
  build-initial-buffer-version-testfix.log单target PASS，不扩生产RequireState API。原编译/链接失败日志保留。
- buffer-initial-gpu01真实BUFFER-READBACK **PASS91**，独立AnalyzeRhiBufferInitialValidation **PASS**：6份/18,874,368B完整memcmp+三seed独立FNV、旧新旧/recreate/captured-frame恢复、
  QueueGate in-flight owner release和原CPUUpload prefix/旧snapshot/async全部通过；heap shadow0、command large0/retire复合assert0。
  Debug/完整InfoQueue0errors、GBV off，owned退出/原配置未变。该结果不是完整场景OOM恢复或性能测量。
- upload-prefix02/scene_0/session67459**已MEASURED_PARTIAL成功并清理，工具exit0收集**：新binary/E64C51F0… engine，原prefix03全部2508records/last2509，
  1193decode/23,174,926,124B精确符合独立预期，queue0、5completion checks、Editor0/Node0/allowned退出、所有配置/输入SHA恢复，native errors0。
  DRED breadcrumbs/page_fault开启、native capturers关闭；独立upload-prefix02-upload-audit01.json PASS，3349markers双路一致，1296有效persistent init+46empty分组、
  shadow0、无同owner+command额外initial大Copy、18个非initial Mesh大Copy如实保留；pre-call stats不作GPU完成或live RAM证明，无End不称完整Shed通过。
- entity-lifecycle01/session67437只因新runner切authoritative FileAppender后等待End行未flush超时FAIL，Editor实际diag completed/End13、Editor0/原配置恢复。
  root已修observer：以runID+ownedPID的每run JSON status/Begin/End作为gate；耗时只读完整log行，FileAppender缓冲时显式debug fallback且重叠行一致、最终file交叉验。
  完成报告与耗时来源分离；diagnostics-off明确退到log-only，receiver不冒称Engine gate。真实旧diag positive/wrongPID/missingRun离线PASS3。
  source-reference时runner window明确包括export report/oracle就绪开销，不当producer纯吞吐；旧报告不覆盖。
- **entity-lifecycle02/session61152实际driver FAIL并清理，当前无live native**：add/warm/delete/End前不prune/合法Endprune全部PASS，readd实际shape/binding/pose PASS但shared Mesh GUID分裂。
  entity-lifecycle02-cache-audit01.json证明ordinary/prototype的196B exact geometry未变化，以下两层不能混为一个“放宽测试”。
  1) Scene的Ref<Mesh>只保活snapshot、不提供Registry Residency pin；legit-prune期间12次trim、默认10s grace后旧Mesh从current移除，GetAssetGuid为空；
     因而原“B自动pin Mesh”的测试前提错误，合法nonresident miss不能无条件要求旧GUID。没有通过关Residency/改grace/加test-only pin规避。
  2) 生产canonical cache Find只返回first alive exact entry，失效但仍alive旧候选不剔除，遮蔽同一步新存valid候选，导致同geometry额外Create/Save两份；必须修复。
- 当前生产方案由m3_source_cost负责：失效candidate剔除并重试；LiveLink实际Scene消费者接已有Scene-owned AssetReferenceBinding/ResolvedAssetSet RuntimeRequired demand，
  保持facts weak；若需独立channel替换仅替换该provider latest bundle，不覆盖其它GUID-only依赖束。entity destruction/rollback/Scene teardown释放；Begin/disconnect不丢仍在Scene的消费者。
  原型pending logical sync pin/World实际owner检查，transient不强制持久化、预算不改。优先复用existing owner设施，尚未freeze/build/native。
  m3_final_noise独占SceneAssetSeparationSmoke.cpp和m4_native_reuse.py/.mjs做channel隔离/真实10s后pin、最后consumer释放及orphan eviction fallback测试；不放松现hot严格断言。
- 静态持久化边界已确认并补架构：merged transient mesh不持久化（M4明确约束），其实体可能保存为空mesh GUID，离线重开不保留这部分geometry。
  connected会话内全部direct/prototype/merged均须验收；durable cohort重开可单独PASS，但不能过滤transient后称完整Shed offline重开PASS。
  完整离线持久化/重建是已确认follow-up，不在本轮强制改变transient合同。
  用户已明确选择保持原范围：会话内验全部几何、离线仅验durable并列明限制。完整offline重建不扩展进本轮。
  正在为fresh reopen补明确opt-in durable验收；排除项必须由原wire transient flag及source/actual身份证明，不能凭空mesh GUID过滤未知缺失。

## Decision Log
| Decision | Reason |
| --- | --- |
| 同步状态和weak资源事实分离 | 保留权威对账，不逃逸旧Scene/entity/snapshot lifetime |
| 完整source/CPU semantic proof，不用mtime替代内容 | 同size/mtime改写、外部资产编辑是明确负向合同 |
| Texture版本不可覆写 | 同key共享不意味着一个消费者可以改写其它消费者的依赖 |
| 未知bake输入miss，oversized分流既有prototype | 质量、geometry及预算不因验收降级 |
| 独立oracle开销在producer timing之外单列 | source reference/snapshot/增量不能伪装成纯导出吞吐 |
| 最终明确关闭native capturer并记录真实配置 | 旧runner误记repo seed，实际runtime配置启用RenderDoc；新旧cohort不可直接作性能归因 |
| 用户确认原offline范围 | connected全部geometry；离线仅durable，逐项列transient缺失，不称完整Shed geometry离线重开PASS |

## Surprises & Discoveries
- 实际完整depsgraph有28,467 instances/9prototypes；旧10401只是scene-local子集。两种超预算树proto共6instances走普通路径，不能遗漏或重复。
- 实际配置优先runtime目录。native-small01-config-correction.json保留旧summary/log SHA及RenderDoc init证据；旧报告不改。
  Runner现记录/核实实际EngineConfig，备份并finally精确恢复runtime Engine/EditorConfig；editor-user-dir在F隔离状态。--disable-native-capturers只临时改RDC/PIX。
- 历史prefix2453依赖的PNG单份canonical静态预算51.02GiB，不是完整场景实测；当前约32GiB RAM、55GiB commit limit。D盘pagefile为system-managed0/0可增长，
  所以55GiB不是固定硬上限；full-scene-capacity-audit.json/full-scene-pagefile-audit.json只证明容量风险，不证明必然OOM或增长已成功。
- M3旧可见帧1408x768，新隔离profile1536x768；跨历史捕获直接比较返回FAIL/尺寸INCONCLUSIVE，不缩放、不追认pixel PASS。M4导入→重开同配置26项严格PASS。

## Validation
| Gate | Status | Evidence under F:/AiluEngine/TestArtifacts/ |
| --- | --- | --- |
| M0–M2 | USER-RELEASED WITH LIMITATIONS | history documents，原FAIL保留 |
| M3 | historical SCOPED PASS | blp3-resume-20261213/m3-scoped-acceptance.json；新无SDK复验cold guard FAIL单列 |
| M4 CPU / build | PASS | 整合及build-content-reuse.log，helper62/owner70、CPU119/101、DX12 682 |
| M4 sender native | PASS scoped | blender-native08/report.json 275；blender-instance-budget01/report.json 41 |
| M4 lifecycle | PASS scoped | content-fixed01/scene_0/reuse_validation/m4_native_reuse.json 51 |
| M4 native source / actual | PASS scoped | native-small04-source-engine-0/1.json 56each；10step incremental sender/observer PASS |
| M4 persistence / visible | PASS durable scoped | reopen-small02，m4-small-visible02.json 26；最终m4-content-payload-parity01语义/22artifact signatures PASS6 |
| M4 cost | PASS warm / cold overhead | m4-resource-content-ab01.json：work39、warm范围分离、cold+8.79% |
| Full The Shed | PREFIX02 PASS / ENTITY FIX | full03/prefix01失败保留；原失败prefix02完整应用正常退出；entity02发现consumer/residency与stale候选缺口 |

性能笔记：Doc/performance/2026/2026-12-12-blender-link-m3-asset-index.md、2026-12-13-stationary-camera-interpolation.md、2026-12-13-blender-link-m4-resource-reuse.md。

## Blockers
完整native未完成；full02固定512材质表已闭环，full03进一步暴露UPLOAD大页创建E_OUTOFMEMORY，当前调查owner/fence/真实申请容量。
旧大场景设备故障未被本轮证明解决。
新无SDK M3 cold guard FAIL保留；不能宣称所有指标改进。

## Next Step / Resume Protocol
1. **当前无live native/build**；upload-prefix02/session67459已PASS/exit0，entity02/session61152已FAIL/exit1均收集，勿恢复旧PID。
2. 等live consumer residency+stale candidate修复及必要CPU/native fixture冻结后一次Debug构建；先最小CPU owner/cache smoke，再entity-lifecycle03真实回归，过后才完整native下一轮。
   GPU owner2696/state25/initial91/prefix02不重复无关suite；保留旧失败与scope。完整full04仍未启动，不把它当live。
3. FullSync完成后，用m4_validate_shed.py将每次source_reference_0/1与原始benchmark_recording和source_snapshot比较；增量10steps与原源恢复各自判定。
4. 完整capture/save后fresh Editor重开、同配置source/bindings/代表视角分析；任何不能证明的路径列明，不把capture transport当visual PASS。
   full03清理后先按m4-remaining-acceptance-audit02.json运行entity-lifecycle01小fixture，补动态instance/add/delete真实Engine覆盖；无需额外整场cold重复。
5. 把最终full结果、成本/限制、源码与zip SHA写入README/progress/m4和中文性能笔记，检查scoped diff；真实gate通过后才归档。用户未授权push/merge。
6. Python D:/blender5.0/5.0/python/bin/python.exe -B，PYTHONDONTWRITEBYTECODE=1；所有产物/TEMP在F，图像依赖PYTHONPATH=F:/AiluEngine/TestArtifacts/blp1/pydeps。

## Outcomes
M0–M2历史用户放行，M3历史scoped通过；M4复用/质量/warm收益已验证，cold开销如实保留。512材质表修复经GPU53和原失败输入通过；full03新UPLOAD OOM尚待闭环，整个计划尚未完成。
