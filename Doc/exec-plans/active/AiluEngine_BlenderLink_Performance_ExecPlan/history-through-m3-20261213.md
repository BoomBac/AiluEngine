# Progress — Blender Live Link Performance

## Current Milestone
M4 — Cross-sync Reuse / **IN PROGRESS**（2026-12-13）。M3 scoped验收通过，测量边界和历史限制明确记录；M0/M1/M2用户放行保留原限制。

## Progress
### 2026-12-13 — M3 resume / source terminal proof and per-frame camera diagnosis

- 最终scoped gate **PASS**：`m3-scoped-acceptance.json`冻结19个源码/二进制SHA，Engine三个副本一致，原Shed/固定副本/raw packets SHA不变。
  `build-sequential-camera.log`exit0，batch-sequential PASS1012，BlenderCameraSmoke PASS36独立投影参考及2048权重静止/antipodal/运动回归。
- `visual02/scene_0`两次actual End、保存及`reopen02`fresh身份/绑定均PASS，owned进程exit0/共享配置恢复；payload-sequential PASS14/22artifacts。
  原比较器/相机plan/阈值不改，`strict-visible-fixed-camera.json` **PASS26**：两对象共同内部GBuffer差0，screw Final差0，wood Final≤baseline1LSB。
- 同binary A/B/B/A四轮`source-groups-ab01.json` **PASS110**。完整保存边界group_save+save_candidate-single_source.candidate，cold中位
  151.534→131.398ms（142.818–160.250 vs124.781–138.014），warm139.698→127.388ms（132.565–146.830 vs125.414–129.361）。
  provider9→3、目录资格miss cold9→3/warm18→6；每cycle hash14,902,192B、miss18/cold9-warm27hits、decode/DB/source/backup工作量完全相等。
  非decode Apply下降，warm wholeApply范围重叠仍INCONCLUSIVE，不称全Shed/Release收益。
- 验收边界显式按机制组合：原索引工作量/128-32 CPU fixture与本次等价安全source语义控制，不修补原M2 before World copy unavailable。
  新128CPU single797.491ms（765.384–829.597）/batch674.525ms（666.747–682.302）。旧force native负向19及batch恢复合同未改变，当前CPU含全部原故障/强杀检查。
- 内存guard为1s采样下界：single private4.628–4.712GB、sequential4.613–4.842GB（有一轮高约129MB，不称同峰或下降）；peak WS约2.8GB、
  commit压力约58%、最低available约15.2–15.4GB。范围重叠，无明确异常趋势；局部context hard32、逐项清digest且不增加decoded staging。
- 原work comparator首轮FAIL1/39是把replay未执行的当前addon源码与历史producer强制相等；保留原FAIL，修为native仍严格相等、replay须exact原包SHA和全部依赖/config。
  `original-work-parity-replay-aware.json` **PASS39**。不是放宽画质或payload条件。
- 性能笔记更新`2026-12-12-blender-link-m3-asset-index.md`，新增`2026-12-13-stationary-camera-interpolation.md`。只读复核确认分机制scoped验收闭合；进入M4。

- 用户“继续BlenderLink_Performance_ExecPlan”，从M3未通过gate继续，不启动M4/整景长生产，不重复此前已通过的全部矩阵。
- 原生前置CIM inventory未发现Blender/Editor；续跑证据根`F:/AiluEngine/TestArtifacts/blp3-resume-20261213/`。保留已有staged/unstaged/untracked改动。
- 现有a4/a5两轮各9项single，每轮目录资格miss18次、filesystem query9次；资格检查13.794–15.977ms，provider acquire5.861–7.357ms。
  hash_file包含资格检查，不相加。只移除single最终target校验后无后续消费者的proof入缓存；完整hash/stamp/源fingerprint/逐字节碰撞检查保留，batch不变。
- 为排查严格可见帧FAIL，RenderGraph选中抓帧时复制该view的camera position/stable VP/render VP/stable projection，随同一readback进入manifest每帧view_state。
  不改变相机插值、渲染或像素阈值；standalone无Camera明确null。此证据是recording时CPU相机值，不冒称GPU常量读回。
- 轻量Python AST与scoped diff检查通过；整合`build-debug` exit0、现有batch smoke PASS1002。`replay01/scene_0`两轮实际End与保存通过，
  `reopen01`fresh Editor身份/绑定通过，两阶段均owned退出0并恢复。`payload-pre-camera-fix.json` PASS14，22份TextureArtifact payload与原M3 before一致。
- cold资格18→9次、完整hash读取14,902,192B及9hits/18miss保持；warm资格18次及27hits保持。cold保存+非重叠source开销137.596ms，warm135.310ms，
  属于一次探索，原World copy缺失/跨日缓存不受控限制不变，尚不认定总保存gate通过。
- `camera-frames-{replay01,reopen01}.json`记录各6组三连续帧。replay01两对象GBuffer首对相同position/VP时PNG完全一致，第二对分别出现
  screw position5.96e-8/VP9.54e-7、wood2.38e-7微漂，同时分别1509/196全图像素变化>1LSB。Final wood同矩阵仍2LSB变化，不能全部归因为camera。
  `strict-visible-pre-camera-fix.json`保留FAIL5/26；未更改原比较器、阈值或golden。
- 用户追加“持续进行里程碑推进，直到完成本计划所有内容”。继续逐gate，不把此指令当作M3已通过。根据新逐frame证据，限定修复
  FirstPersonCameraController相等端点Lerp/NLerp非幂等，不重构Renderer；增加现有BlenderCameraSmoke静止2048权重/antipodal/运动回归。
  同时实现单ready group内共享provider/资格但每项仍独立事务的AssetEditor显式Sequential API，避免跨group文件proof复用。下一次统一构建后定向native。

### 2026-12-13 — User-directed The Shed identity diagnosis / no production optimization

- 用户另行授权先查93源→747烘焙身份及不降保真方案。仅进行历史日志/源码审计与独立background只读盘点，未继续M4、未重启完整同步/任何Cycles bake、未编译或改变生产逻辑；M3仍IMPLEMENTED / NOT ACCEPTED。
- 复用Blender Link Validation Skill的source/owner/hash/锁流程。原生runner预检先因用户Blender61144阻止启动（两次均无子进程）；只读CIM确认其为用户打开原Shed，保留窗口。此后仅CPU只读盘点，独立进程不接GPU/Editor配置/源保存，单独记录preflight例外与原用户PID；磁盘场景不包含其未保存编辑。
- `F:/AiluEngine/TestArtifacts/blp-audit-20261213/`为证据根。source01–04均正常退出，原blend前后SHA保持`fe6294a8...1c6e1`。source01/02的embedded node tree同名导致引用不唯一，原数据保留；最终source04增加run内唯一tree_id并校验完整引用，同时补used-slot、UDIM tiles、UVbounds、texspace。报告引用精确版本，不把操作PASS当作视觉验收。
- 历史747已对账：87个完成baked源名+5direct+1volume-only=93源；746个完成(material,object)批次+1个active=747派生身份。同对无重复。全scene当前111个baked源/1248 unique identities是独立分母，非原747。`history01/{history_summary,bake_batches}.json`保留原日志行、GUID、批次/通道/耗时及缺失字段。
- Top4完成批次/累计Cycles：metal191/513.385s、greenhouse130/504.286s、Bark121/433.893s、ivy120/1026.769s。前四562/746；Ivy两材质占完成Cycles约48.44%。实际规则：679对象因modifier、205因spatial、188共享分支。1266个bake槽全有面使用、atlas_promoted=0，不把unused-slot风险当本场景实际成本。
- 最终72保守直传候选（70当前used，171材质用户对），由85个coords-only→79有限恒等UV图→排除额外有效效果/alpha/TILED/多UV得出。对应历史53个源/93完成批次/266.493s Cycles；这是成本归属，不是节省预测。完整名单/逐项排除见`analysis-direct/material-patterns.json`。
- 两个大户并非无运算贴图：metal334/greenhouse216用户，Mapping虽恒等，但Base=diffuse×ARM.R、rough=ARM.G、metal=ARM.B，normalStrength1。现base-path×常量合同不足；不能丢AO或把预乘PNG称无损（filter乘积不交换）。metal TILED仅1001且used UV在tile内，仍需明确解析/边界验证。Bark为Object→SPHERICAL Gradient→ColorRamp；Ivy含Random/Noise/HSV/Overlay/normalStrength5/Translucent，不可套普通直传。
- `analysis01`绑定source03：历史746全部匹配；top4按mesh/slots/UV/scale/texspace分组为70/7/78/77个候选（原191/130/121/120）。只做重复输入候选，不称安全merge/实测收益；跨process129对象UVMap hash变化未数值定位。
- 另查到Ivy源Random上下文风险：ChannelGraph通用copy OBJECT_INFO，临时AiluBakeObject仅mesh/matrix，未见源身份补偿；历史120 color仅73种PNG SHA，最大同导出geometry46对象color完全相同。`history01/ivy_color_hash_check.json`标SOURCE_RANDOM_UNVERIFIED，不以可能丢随机的相同输出证明共享正确。
- 已交付中文性能诊断/方案 `Doc/performance/2026/2026-12-13-the-shed-bake-identity-audit.md`，以及`audit-findings.json`。建议先精确UV no-op白名单，再UV-only通道/等价输入复用；有限base modulation需单独明确所有材质消费者合同；Ivy先查源上下文再去重。本次没有实施这些优化，也没有视觉/性能after结论。M3原性能/视觉阻塞不变。

### 2026-12-12 — M3 final gate / IMPLEMENTED NOT ACCEPTED

- 2026-12-13收尾：最后冻结身份`blp3/final-source-binaries.json`记录23个源码/二进制SHA；Python AST8文件、三项Node语法、scoped git diff --check PASS（仅既有LF→CRLF提示）。无Editor/Blender遗留进程。状态保持IMPLEMENTED / NOT ACCEPTED，不自动继续下一阶段。
- HEAD仍`c7ecc1487f834477b93a334eb9775cba8112740a`。最终生产代码冻结；M3仅AssetEditor/AssetSystem proof+batch、Plugin ready texture groups及相应测试/文档。保留M0–M2、用户AGENTS/Doc归档与独立ECS计划全部dirty；没有开始M4或恢复原整景生产。
- 实现：durable index proof；共享prepared-save的32/64MiB bounded batch（硬128/256MiB）；真实成功前缀、fail-closed journal/pre/post-index恢复；immutable源；局部有界hash proof/目录资格memo；默认低填充source-safe single。详见architecture和性能笔记，不把fullbatch进程恢复承诺套在普通single上。
- 最终整合 `cmake --build --preset build-debug --target ALL_BUILD AssetBatchPersistenceSmoke AssetPersistedIndexSmoke AssetPersistenceSmoke ScriptDependencySmoke AssetRegistrySmoke BlenderPersistenceSmoke` exit0，`blp3/build-final-small-group.log`。新增single fixture首轮`batch08single` FAIL429：root误以为带external source Mesh仍生成almesh，实际Handler只在无source或almesh source时生成sidecar；修正oracle后仅窄编测试target，`build-final-single-fixture-fixed.log` exit0，生产代码未改，原FAIL保留。
- `batch09single/report.json` **PASS1002checks**，包括fullbatch原全部982项、single真实source URI/复用/同size变内容、失败只留完整未引用源、retry复用orphan、stale在hash/copy前拒绝。普通MeshFixture与source-backed Mesh语义区分，不假称CPU加载graphics payload。最终index04 PASS50、persist04 PASS118、dependency04 PASS43、Registry PASS259、BlenderPersistence PASS；`cpu-results-final.json`中batch项仍是原首轮FAIL，最终batch以独立fixed日志/report为准，不改旧JSON。
- 最终128Mesh四个交错CPU trial：single中位1.105984s（1.105766–1.106202），batch32中位0.931747s（0.927916–0.935578），约15.8%下降。DB128→4次、entries8384→324、write1,393,731→53,860B、backup1,372,465→32,594B；正文106,532B/sidecar149,888B一致。是Debug CPU fixture，不是The Shed端到端收益。
- 默认真实同流 `a4/scene_0` 与独立重复`a5/scene_0`均PASS，分别日志`after-small-group-replay.log`/`after-small-group-repeat.log`。原始raw packets SHA一致、9个distinct依赖/2048/AUTO/World保留，每轮actual End无Apply失败、owned进程exit0、共享状态恢复。每轮3组9纹理，auto实际fullbatch=0/source-safe single=9；32为满组策略，当前自然未达到，不作为推测性能交叉点。
- before→default cold DB13→13、entries104→104、bytes25,785→25,785；warm DB13→2、entries189→31、bytes48,057→7,878。after DBbackup cold22,409/warm7,374B，before专属DBbackup counter unavailable（不是0）。cold未为计数强行合批；warm剩2个新Mesh身份属于M4，未越界复用。
- a4/a5完整API SaveCandidate中位cold88.718ms/warm89.362ms，另源验证/复制等非candidate成本66.438/55.287ms，两者不重叠合计155.156/144.648ms。before SaveCandidate105.701/119.408ms，材质源复制另约15ms，World复制独立时间unavailable，不能只比较SaveCandidate而宣称总保存下降。整体Apply before1.068150/1.068390s；after中位1.121877/1.083254s，decode/load分别954.642/927.265ms，非decode部分167.235/155.989ms（before141.435/144.724ms）。OS cache/load未受控、before只有一进程两周期；**真实总保存/latency收益gate INCONCLUSIVE**，不是通过。
- `ab-default-work.json`39结构/必要工作量检查PASS；`asset-parity-a4.json`14检查PASS，11个Mat/Tex文档语义/源bytes/import settings和22个TextureArtifact payload签名与before精确一致。`reopen04/summary.json`、7项实际身份/绑定检查PASS，源/持久GUID、Mesh几何/factor/非fallback保留。历史Header材质名为URI GUID而非wire人类名的现象如实记录，不扩大命名修复。
- `negative01`原生业务断言全过，但observer正常exit的ack读取竞态导致总FAIL。只修测试Wait先读ack、观察到退出后再读一次以关闭race，并要求exitcode0；四项纯contract检查PASS。独立force cohort `negative02/scene_0/negative/m3_native_failures.json` **PASS19checks**：断连无End不prune、无Begin delta拒绝；材质两图真实index deny-replace失败后doc/source/index恢复；World第二doc deny-replace零发布、environment及发布revision不变；每例合法FullSync恢复与旧Mat/Tex字节不变。实际Engine forced/fullbatch counters证明未走single fallback，测试不混入性能样本。
- a4/reopen04四份独立近景coverage均PASS（`visibility_plan02/coverage-{a4,reopen04}-<guid>.json`），原Still01 camera为空的历史coverage FAIL保留。最终`visible-stability-a4-reopen04.json` **FAIL4/26checks**：screw GBuffer after A/A及AB最大9/255（before A/A0），wood GBuffer before A/A4/255，wood Final最大2/255高于before噪声1/255。实际pose/VP及三连续frame/finite/coverage均验证，未放宽阈值或删除原帧；payload parity不能替代严格视觉gate。
- a3离线定位1429个内部>1LSB像素、1382个小连通分量，最坏58LSB；非ROI外物体，最坏ray仅一个triangle命中。`CameraControllers.cpp`每frame weighted Lerp及实际target/position差1ULP支持相机微漂假说，但未建立逐frame GPU因果，不称已定位或修复。图/完整bbox/ray与假说记录在`visibility_plan02/screw_localization_a3_reopen03/`；不扩大M3去重构Camera/Renderer，也不通过换相机筛选golden掩盖失败。
- 汇总证据 `F:/AiluEngine/TestArtifacts/blp3/m3-final-validation.json`：status FAIL、milestone IMPLEMENTED_NOT_ACCEPTED；性能INCONCLUSIVE+视觉FAIL阻塞。最终Editor SHA`e787b4f037854d8044877536dfc5c927c80d84c88f4866ef04c5471766ec45d7`、Engine`c7ccdf53e2fd1c0730d38262f6344a44db340b93e98a79cec0db819b98078f98`、Plugin`9b356636b3d1fbd434ea2860adb9149e5548df4bae65ec3364e625889708cc4a`。Engine三处副本hash一致。
- 最终原The Shed/固定子集/raw packets SHA重新核对全不变；a4/a5/reopen04/negative02全部owned清理和配置恢复通过，最后无Editor/Blender进程。性能笔记`Doc/performance/2026/2026-12-12-blender-link-m3-asset-index.md`保留失败尝试、真实机制与证据等级。当前M3没有PASS，不进入M4。

### 2026-12-12 — M3 authorization / preflight
- 用户“继续M3”，M2记录USER-RELEASED WITH LIMITATIONS，原完整The Shed/大前缀失败、GPU pathtrace/逐项native save-reopen/全部负向native未覆盖事实保留；不恢复旧长生产或失败cohort。
- 已读README/progress/当前M3、最新AGENTS、architecture index/asset-system和LoadAssetDB/AssetEditor SaveDatabase/CreateImpl/SaveCandidate/AssetSaveFiles、现有AssetPersistence测试；HEAD仍`c7ecc1487f834477b93a334eb9775cba8112740a`，保留全部已有dirty。继续复用三项Blender/Performance/Frame skills及F短证据根，不修改质量/Residency/协议。
- M3证据根`F:/AiluEngine/TestArtifacts/blp3/`，before保存AssetEditor/AssetSystem/Session源码。`b/scene_0/summary.json` before native cold+同进程warm两轮及capture PASS，复用固定SHA的The Shed双对象原World/Camera/2048副本，每轮90s timeout；不是全景。只在前轮Engine应用完成后触发后轮，避免历史跨Begin/End coalescing干扰。
- M3.1由AssetEditor持有轻量三字段durable proof与DB/document fingerprint；load/成功保存确认，unknown/external改变/rollback保守失效。必须同时证明文档身份，不用catalog/IsDirty/文件存在代替；只skip DB备份/写，正文/sidecar/依赖/发布/savedrevision/通知不动。proof维护分配/查询失败不得让已成功业务误报失败，清proof后下次重写即可。
- ownership分配：engine agent仅AssetEditor/AssetSystem必要load/reset hook，runner agent仅新AssetPersistedIndexSmoke/CMake，blender agent只读batch/recovery/Plugin接入审计，root负责基线/文档/集成；未过M3.1独立gate前不实现/默认启用batch。
- M3.2审计确认不是“延迟SaveDatabase”即可完成：缺跨owner prepared-save、可关联持久recovery清单、显式rollback结果和启动恢复；PrepareVersionResidency跳过missing引用不能证明依赖durable/current。Plugin source copy在事务外覆盖稳定路径，batch必须接管source备份/复制或不可变路径，否则会损坏旧资产reload来源。严格遵循M3原计划的process-kill恢复gate，不建立全局WAL/transaction manager，不以unsafe实现凑批次指标。
- M3.1独立gate：`cmake --build --preset build-debug --target AssetPersistedIndexSmoke AssetPersistenceSmoke` exit0，`blp3/build-index-gate.log`。最终AssetEditor.obj/DLL时间晚于最后header-identity补丁，两个测试加载同一新Engine DLL；当前Editor/Plugin尚未完成ABI整合，不启动它们。
- `blp3/index01/report.json` PASS 50 checks；`blp3/persist01.log` PASS 118 generic persistence checks，两进程exit0。新建/未保存条目需要索引写；durable update仍写正文359B并推进edit/snapshot，仅DB backup/write为0、DB bytes/mtime不变。覆盖source/native/mesh sidecar、dependency、外部DB/document改变、move/delete、fresh-owner reopen、mount reset；真实publication failure在文档和DB落盘后触发Registry.Stop，确认rollback及fresh-owner恢复。不是batch/GPU验收。
- 新持久证明必须确认落盘Header format/GUID/type与读前后file fingerprint一致；通用handler成功不等同磁盘identity通过。proof失败只清缓存、不将已成功保存误报失败；不是安全哈希，外部保留全部文件元数据的恶意篡改不在证明契约内。
- M3.1 gate通过后已授权内部继续M3.2/3：engine负责共享prepared-save、有界batch和owned journal启动恢复，runner负责128/32/故障/强杀fixture，plugin负责Material/World ready textures接入。只在这些独立gate通过后进行最终整合/native；不把M3.1通过视为整个M3通过。
- M3.2当前合同：同步CreateAndSaveBatch，默认32/硬128，prepared bytes默认64MiB/硬256MiB；显式oversize-single只允许独立1项且仍完整事务，不降低纹理质量。依赖须已durable+published；source由Asset复制到稳定内容hash+size URI并验证复用，不覆盖未知shared源。所有备份/journal先于目标修改，final marker前pre/post-index强杀均可恢复旧durable状态；成功前缀则先恢复后缀与prefix index再确认。metadata与未知内容/reparse/path conflict恢复失败必须fail-closed，不称断电atomic。
- Plugin M3专属diff已对照before审查：只Material最多5 unique pending textures和World2图，处理真实成功prefix、失败FullResync、零提交batch_limit才安全单项重试；保留M2typed consumer/GUID，不改Tick/协议/Mesh。尚未构建/运行，不计验收。
- 根新增最小运行时验收入口：Performance Runner `--persist-scene`仅对隔离工程在capture后调用scene.save；`m3_reopen_project.py/.mjs`复用owned PID/独占锁/配置恢复，新Editor打开同一saved scene，核对entity/mesh/material并capture。`m3_compare_persistence.py`比较两轮实际End、source/dependency hash、DB/all-file工作量和PNG；均仅AST/node语法验证，native待最终整合。多End replay增加逐End真实应用等待，防止下一Begin提前进入coalescing，包字节不变；单End发送路径不变。
- M3.2安全/成本审查追加：Windows owned target casefold去重、拒绝不受支持8.3路径segment别名，manifest只准exact一条DB控制项及asset-root普通owned文件；SHA-256/size用于目标old/new/备份验证，不识别的字节或reparse/path异常保留清单并fail-closed。全部为新batch路径局部约束，不改全局URI语义。
- 未变化索引batch也必须零DBbackup/write/serialization；用old==new的只读DB journal观察项验证一致性，不能为journal额外备份DB。final marker前统一rollback-all的processkill契约不需要每项落盘progress，移除逐owner journal flush，仅内存成功prefix与必要失败修复/最终marker落盘；等待实测判断安全journal整体开销。
- Plugin新增Begin恢复检查：在ResetSceneState/清失败flag前受控RecoverPendingBatch，失败拒绝新Begin；避免metadata-only+End绕过incomplete资产封锁而prune。批次serialized/source cap不等于decoded texture RAM cap，原纹理双份CPU buffer不在本阶段重构；PSAPI外采峰值仍只是采样下界。
- 128/32 CPU fixture新增同binary single128×2/batch32×4×2交错fresh-root对比，包含journal/prepare/publish/cleanup完整API wall，numeric-only observer避免oracle IO混进计时；只硬验真实工作量，不预设wall收益。native失败/断连测试另独立neg阶段准备，不混入a性能/内存对照。
- root轻量验证：比较器47项selfcompare除4项“DB应下降”外均通过，4项为预期FAIL，原文`blp3/comparator-self.json`保留；gated replay fake-peer检验全部原包字节完全一致、两项原End callback均调用PASS。不是实际Engine replay。
- M3.2生产和测试已冻结，开始唯一整合命令`cmake --build --preset build-debug --target ALL_BUILD AssetBatchPersistenceSmoke AssetPersistedIndexSmoke AssetPersistenceSmoke ScriptDependencySmoke AssetRegistrySmoke`；`blp3/build-debug.log`、工具session38435。期间不启动Editor/GPU。新private helper `Engine/Src/Assets/AssetBatchPersistence.h`不引入全局WAL/后台服务；其它阶段/用户dirty保持。
- 当前source locator压短为最多8个ASCII角色字符+SHA256前128bit+size+原扩展，完整SHA256与既存逐字节检查仍强制，避免原stem+全hash额外75B触发已有260路径限制；不宣称修复所有long-path。真实恢复失败返回-1，不借测试注入错误码。final-marker前backup/pending准备等任意强杀窗口仍可能留orphan，禁止通配删除，pre/post-index gate不等于任意时刻无残留/断电atomic。
- `m3_native_failures.py/.mjs`已冻结，仅新测试files：复用父锁/Editor，一个owned Node，三项负向（无End断连及拒非法delta、新材质两纹理索引锁失败、World交换真实两图第二doc锁失败）及finally实际FullSync恢复。隐藏enabled/private_world_revision unavailable，不以CPU字段相同伪证隐藏状态；仅独立neg正确性stage调用，不混入a性能/内存。尚未native验收。
- 整合命令session38435 exit0，Engine/Plugin/Editor和全部显式targets PASS，`blp3/build-debug.log`无编译/链接错误。Engine产物、Editor旁和Test旁DLL hash一致。首轮CPU `cpu-results-02.json`：index02 PASS50、persist02 PASS118、ScriptDependency PASS43、Registry PASS259。
- 首轮batch01保留FAIL138：四个32-item batch已实际写索引4次/entries33+65+97+129=324；失败发生fresh-owner `LoadSnapshot<Material>`。已核对AssetLoader::RequiresGraphics CPU-only策略拒Material，并非typed document保存失败；修测试为实际Material文档反序列化+Catalog/Handle metadata核对，不绕过loader/GPU策略、不用Create/Save伪造重开，真实GPU依赖加载留给freshEditor。后续fault/kill/perf尚未执行，不凭这四批的计数提前PASS。
- BlenderPersistenceSmoke首试0xC0000139：exe仍2026-10-25旧版，未列显式targets，ALL_BUILD未重建它；当前DLL已更新。按版本边界记录启动失败，待与batch修正版一起窄编目标，不误报新代码运行时崩溃。原`BlenderPersistenceSmoke-02.log`保留。
- freshEditor oracle新增明确旧行为：M2 before落盘Material Header._asset_name已为URI GUID，runtime wire label为人类名称；重开按Header名加载。测试严格比较source GUID/durable GUID/fallback/factors与真实geometry，并单独验证loaded name等于saved Header，记录显示名差异，不扩展修复通用资产命名。渲染像素仍独立严格对照。
- 测试修正版仅窄编`AssetBatchPersistenceSmoke BlenderPersistenceSmoke` exit0，日志`build-cpu-fixtures-fixed.log`。重跑`batch02/report.json` PASS975，包括连续trusted32两轮0DBbackup/write/serialize、真实stale第三owner保留2-prefix、锁后缀/cleanup incomplete阻断及显式幂等恢复、source内容版本/复用、pre/post-index强杀与startup拒绝恢复；`BlenderPersistenceSmoke-03.log` PASS真实source身份/legacy/native roundtrip/truncation。前版FAIL不覆盖。
- **性能gate发现真实回退，当前不放行M3**：batch02四个交错fresh-root 128小Mesh trial，single2次1,058,604/1,055,446us（median1,057,025），batch32x4两次1,516,794/1,536,994us（median1,526,894，约+44.5%）；同payload document106,532B/sidecar149,888B不变。DB single128calls/8384entries/1,393,731writeB/1,372,465backupB → batch4/324/53,860B/32,594B，工作量下降不能代替wall验收。
- batch32_0总1,516,711us，persist913,937us而atomic text287,884us，prepare220,841/publish51,557/cleanup79,890us；fileprepare/hash/flush仍有约250ms未细分。正在仅增加FlushFile/IdentifyFile/IdentifyBytes/SafePath及journal prepare诊断，不改行为，待窄构建/CPU对照定位后再决定安全修复。新增逐文档FlushFileBuffers可能是主因，目前是推测；不删必要持久化/校验，不因计数漂亮默认认定batch胜出。
- Probe窄构建`build-batch-probe.log` exit0，`batch03probe/report.json`仍PASS975且同workcounts。single median1,009,505.5us、batch1,324,648us；batch32_0额外`flush_targets`470,735us，272次flush_file499,927us，其中FlushFileBuffers457,493us；hash_file1316次120,701us、path1052次119,742us。**确认重复target hardflush成本超过总回退331ms**。原probe源码`blp3/probe-source/`及binary identity `batch03probe-binaries.json`，最初batch02 binary identity另存`batch02-binaries.json`，失败/回退不覆盖。
- 仅删除新增batch层的逐doc/almesh额外hardflush loop；实际阅读确认原SaveAssetTextAtomically仍write→ofstream.flush→close→Replace/Move。没有减少正文/sidecar/source/index/backup任何保存、完整SHA/逐字节/Verify、backup/source temporary/index/finalmarker硬刷新；仍同single-save原有process-interruption恢复等级，不能声称powerlossatomic。正在窄编AssetBatchPersistenceSmoke（`build-batch-flush-fixed.log`、session99877），随后重跑975/2x2完整API测量；未测前不判收益。
- 该窄编exit0；`batch04/report.json`再PASS975，全部故障/强杀/readonly oracle不变。single2次1,081,349/1,099,680us（median1,090,514.5）；batch32x4两次1,043,895/1,060,248us（median1,052,071.5，约-3.5%）。相同doc/native字节、128→4索引提交/8384→324entries/1,393,731→53,860writeB保留。这里只证明CPU Debug小fixture，原44.5%回退与probe均保留，不能外推整景收益。
- M3 Runtime after开始：原始`b/scene_0/export/packets.bin` SHA与9条original dependency路径/hash已验证PASS，不用portable SHA去重流；`--mode replay --stage a --timeout90 --startup-timeout120 --capture --capture-timeout90 --persist-scene`，日志`blp3/after-replay.log`、工具session86625。两个真实End逐个等待应用后才发送下一Begin；只同流双对象The Shed，不恢复已停止原整景生产。期间不编译/并发其它native。
- a真实同流/End/cleanup/保存成功，`reopen01/summary.json`新Editor重开binding/geometry/durable GUID等7项及capture transport PASS；材质label按原Header名变URI GUID，作为既有显示名行为单独记录。Native实际性能仍回退：cold DB13→7/entries104→61/DB25785→15193B，warm13→2/189→31/48057→7878B；但cold batch290546+single42068us/warm287094+37324us，对照before单项105701/119408us（旧Plugin sourcecopy另计，Worldcopy缺分项）。Apply1.546/1.410s vs1.068/1.068s，不因工作量下降放行。
- source hash probe定位CSP常数：a内小hash12次仅14647B耗7980us；file hash171次110817us，warm159次136125us。已改每个batch/Recovery Journal本地非复制CryptoProvider RAII一次Acquire/Release，逐file独立Hash state且完整SHA/read/exact Verify/flush不变，无global/TLS。窄build `build-batch-provider.log` exit0，`batch05provider/report.json`仍PASS975；CPU single median1,163,891us（1,096,438–1,231,344）vsbatch933,541.5us（895,292–971,791），约-19.8%；逐hashcreate1064次1010us/provider4次752us，filehash1316次42425us，memoryhash260次1525us。当前最终source/binary为provider variant，a/reopen01是前variant，下一步仍须native复测。
- **纠正visual证据范围**：root实际view b/a/reopen01 Final与GBuffer发现原Still01相机未看见两个目标，GBuffer全黑。原`ab-initial.json`47checks PASS不含coverage，不是材质视觉PASS；保留原文件，新`ab-coverage-audit.json`49checks中两项coverage明确FAIL。旧M2历史不改，不能把相同背景升级为保真。正在按正确SoA wire positions(offset76/每xyz12B，而非48B交错属性stride)及actual world_matrix生成各目标closeup，近面约0.1m，必要只收窄validation FOV，不改blend/材质/World/质量。新增check强制对象ROI和全局coverage。
- 独立保真补证`asset-parity-a.json` PASS14：11个实际Material/Texture documents经Project GUID→稳定URI规范化后全部语义相同、9源完整SHA/字节和import/sampler/2048设置一致；before的22种真实TextureArtifact descriptor/subresource/pixel sections逐字节签名全部保留（缓存key/文件名不作像素比较）。这是内容/绑定保真，仍不代替可见渲染；需与最终可见capture及freshreopen合并验收。
- a2最终provider同流/End/保存/cleanup PASS（`after-provider-replay.log`）；`ab-provider-work.json`37项仅structure/work PASS，明确不把原空视角当图像验收；`asset-parity-a2.json`14项/22种texturepayload exact。cold asset批172796+单项38284us、warm177189+37206us，Apply1.265/1.268s；DB仍7/2。小readygroup延迟仍未过，不用CPU128提升替代LiveLink实际gate。
- 取景离线工具`Test/m3_visible_capture.py`：正确SoA/HeaderAABB/actualWorldMatrix、垂直FOV源码语义与near-plane检查，plan01初版保留，最终`visibility_plan02`含每对象closeup（screw FOV4.479°仅验证相机，wood53.7°），原blend/World/2048不动。a2两近景每帧coverage PASS，screw约246378px、wood486460px；root已实际view木板纹理/螺钉表面，没有只看manifest。
- `reopen02`新Editor同二进制打开a2保存工程binding/identity7项和两近景coverage PASS。Wood GBuffer三帧全部byteequal，final内部最多1LSB；screw重开前两帧有稀疏瞬态，第三帧共同几何内缩3px区域与native精确相同，不能说整序列/整图byteequal。`visible-parity-a2-reopen02.json`旧22checks用了After A/A高max(0.36/0.42)，不作为最终稳定性认证；独立诊断`visible_interior_a2_reopen02.json`保留尾部与9pairs。driver已加32个推进帧实际pose/VP bit-stable等待及独立保留warmup，最终variant再验证，不放宽色差阈值迎合。
- 根据a2成本继续最窄修复：cold21次新增physical flush52.65ms，warm15次48.69ms；源7.45MB在同API被累计hash约52.2MB。新增batch的OS确认等级改为与原SaveAtomic一致(write→flush/close→atomic Replace/Move)，删除未要求的backup/journal/index/source-temp额外FlushFileBuffers；CopyFileW同步完成/关闭temp、原MoveWT、所有写/备份/恢复/校验仍在，不承诺powerloss。不是跳过正文/资产持久化。
- 新Journal本地hash proof cache硬4096，首次完整SHA，后续仅同规范absolute path+volume/fileID/size/writeTime稳定才复用，缺stamp/变更fullSHA；只local fixed NTFS/ReFS准入，未知/network/FAT/ID0不cache，FS资格按Journal volume缓存，SafePath/reparse每次重查；cache allocation失败退fullSHA，fresh Recovery新cache首验仍全读。增加真实cache hit/miss/bytes重用计数与same-size原位改写+mtime变更post-index回归，验证不能缓存隐藏unknown bytes。当前窄build `build-batch-proof-cache.log` / session67987，之后重跑完整CPU与最终native/负向，不提前PASS。

### 2026-12-12 — M2 authorization / source audit
- 用户明确指令“继续M2”，记录M1 USER-RELEASED WITH LIMITATIONS；不重复M1实现、不恢复原整景生产/旧device-removal cohort。
- 已按Resume读README/progress/当前M2、architecture index/scene-ecs/threading与相关源码、三项Validation/Performance/Frame Skill；HEAD仍`c7ecc1487f834477b93a334eb9775cba8112740a`，保留M0/M1及独立用户dirty。独立ECS Access计划仍NOT_STARTED，不实施其storage/scheduling重构。
- 当前M2根负责Scene失效及最小只读state诊断；独立文件ownership分配Session actual-change分类、Mesh revision补漏、CPU测试，完成后统一build-debug。禁止跨帧mutation、禁止以跳过Bounds/DXR/material上传或资产持久化获得收益。
- 源码确认MarkDirty混合document/_dirty/_tlas_dirty，Apply成功尾部统一MarkEdited；Mesh无same-pointer geometry revision且多个setter不清derived-ready，必须补最小revision/ready语义才能安全收窄失效。保留owner SetBounds契约，不自动重算导入/动画bounds，不修改Triangle/BVH算法或GPU生命周期。
- M2证据根`F:/AiluEngine/TestArtifacts/blp2/`；已保存修改前Scene/Mesh/Session源码与Engine DLL/hash。before真实来源同流replay `b/scene_0/summary.json` PASS：使用M1原socket `blp1/sb/scene_0/export/packets.bin`及完全相同原始distinct dependency路径，不改protocol/不补End，原World/Camera/2048/持久化保留；最后将用同流对照。
- M2.2 Tick mutation batching暂不实施：先检查M2.1后真实成本；M0主成本为decode/mip/persist，M1有界Scene工作约毫秒，不凭包数增加等待/批处理复杂度。
- 生产实现候选已冻结：Scene分离document/geometry/TLAS、mutation独立合并；legacy入口保守，metadata/Rename/Reparent只收窄已核对路径；Mesh GeometryRevision与ready失效补漏，Bounds仍由owner负责；Session按actual mutation标记、保留Material clone/save，无新增M4 cache。只读Automation state新增software_geometry_rebuild_count/scene_has_unsaved_edits，供独立逐帧oracle，不新增reflection写入口。
- CPU `SceneInvalidationSmoke`与既有SceneAssetSeparation/SceneStreaming/EditorSceneStreaming targets已准备。正在运行唯一整合命令`cmake --build --preset build-debug --target ALL_BUILD SceneInvalidationSmoke SceneAssetSeparationSmoke SceneStreamingSmoke EditorSceneStreamingSmoke`；日志`blp2/build-debug.log`，工具session59308。构建结束后先查exit/error，再依次CPU测试和有界native/replay；不得在构建中启动Editor/GPU以污染同一输出/资源窗口。
- `m2_scene_invalidation_{driver.py,observer.mjs}`准备中；Validation runner已加仅synthetic materials允许的`--scene-invalidation`，继承隔离控制器、原peer、初始155项绑定oracle与严格Begin/End/恢复，逐项检查实际frame/state/counter，不用固定delay当完成。性能笔记已创建`Doc/performance/2026/2026-12-12-blender-link-m2-scene-invalidation.md`，验收数据待填。
- 整合ALL_BUILD的Engine/Plugin/Editor与默认targets已通过；新CPU target首轮因ECS/Render均有CCamera而C2872失败，保留`build-debug.log`。仅Test两处明确ECS::CCamera后窄编四个相关targets PASS（`build-scene-tests-fixed.log`），没有重复ALL_BUILD。
- CPU实际PASS：SceneInvalidationSmoke139checks/20Prepare/13零派生几何maintenance dispatch（明确非GPU/TLAS）；SceneAssetSeparation156checks含save-listener dirty、Play/Simulate和document保存；SceneStreaming351checks；EditorSceneStreaming36checks仅stdout无result.json（`EditorSceneStreamingSmoke-01.log`）。四进程均exit0；原`cpu-results-01.json`该target的result路径为空文件并不存在，应读其log，不伪称JSON存在。
- Native01/02在setup共享mesh阶段FAIL，保留`n/20261212-210214-21418663`及第二run原始日志/流。raw stream独立检查metadata两GUID与mesh slots正确，seq23/38/39 geometry[44:]完全相等；无Apply失败。native02增强独立actual/asset.inspect证实：MarkerRed/Green非fallback、factor正确，但Registry当前映射已消失、对应asset state=unloaded/resident=false/pins0/published_revision2。普通Ref快照持续被Session持有却没有consumer pin，不能用GetAssetPath(retired snapshot)恢复持久身份，且原组件清空durable material GUID存在后续保存丢失风险。不是把空source_guid直接认定checker，也不关闭Trim/重发material遮蔽。
- 为通过正确性gate，补修仅Session真实ownership：复用AssetRef<Material>::FromBinding(BindAssetReference(saved GUID))作为consumer，生命周期仍Session Reset/Clear；实际_p_mats和稀疏有序_material_guids同步保存durable Asset GUID，fallback仍原语义。无Assets/RHI改动、无explicit keep、新cache或M3保存省写。完成后仅plugin必要窄编，重跑受影响native；其余CPU/Engine二进制未改不重复整合构建。
- consumer补修仅plugin窄构建PASS（`build-plugin-consumer.log`）；native03进一步暴露observer对Light/Camera/Parent无条件请求mesh summary的工具错误，仅按实际mesh字段选择请求，保留03 FAIL，不改断言。
- 最终native04 `n/20261212-211406-8c2c34f5/summary.json` PASS，Editor/Blender/Node均exit0、source/shared state恢复。初始155项source/wire/实际Engine绑定+负控PASS；22步/66个edit/TLAS/packing断言PASS。Material factor/texture/Light/Camera/rename/World的changed+restored全部TLAS=0、packing=0，文档edit增量保留；shared transform各TLAS+1、packing0；shared geometry/visibility正确重建；keep-world reparent structure+1而TLAS/packing0；metadata noop/stale meshrev的edit/TLAS/packing全0。sender/observer所有command/ready/applied/ack和独立actual保留。
- `m2_capture_assertions.json` PASS：两组GBuffer各3连续真实frame、finite pixels；红ROI从1→0.53725493（PNG显示编码，对应CPU factor0.25），绿控制ROI不变，已实际查看capture。仅Material factor可见性，不宣称Light/Camera/World所有最终光照或DXR alpha图像通过。
- 有界同流after `a/scene_0/summary.json` PASS；`replay-ab.json`40项独立检查PASS，完全相同socket录制SHA、原distinct dependency路径及9依赖hash、配置/相机、source→wire→实际Engine两mesh/152tris/324loop vertices/材质factor、Begin/End/end_applied与owned清理。相同输入未补End/未降低2048/AUTO/未绕过持久化。
- before→M2实测：software geometry packing5次/5.384ms→1次/1.094ms，BVH5次/1.328ms→1次/1.026ms；累计triangle bytes29184→14592、BLAS bytes6528→3264。Apply12次1.014→1.045s、Engine窗口1.281→1.363s，不能宣称端到端加速。SaveCandidate均13次94.625→83.023ms，SaveDatabase均13次22.264→25.262ms；Trim均5次11.205→8.852ms。Texture miss7、decoded bytes162179756/pixels29622272、file writes28/91726B、累计DBentry104均相等，维护与保存没有被关掉。
- PSAPI1s Editor private peak4,188,913,664→4,161,212,416B仅采样下界；OS cache/后台负载未控制，GPU budget unavailable，不宣称稳定内存收益。三帧GBuffer字节一致；FinalBlit A/B最大2/255等于旧臂A/A噪声，阈值A/A+2e-6通过，非字节一致。实际camera position/VP最大差4.768e-7（界限2e-6），请求/曝光/AA/尺寸/投影一致。
- 已构建的LightTransportSceneAdapterSmoke实际Scene CPU射线hit/transform/normal/material回归PASS；StandardSurfaceScene首轮因旧fixture stack Texture违反当前owned-snapshot保护FAIL，仅Test改MakeRef后窄编PASS13checks（`build-standard-surface-fixture.log`/`LightTransportStandardSurfaceSceneSmoke-02.log`），生产Material guard未改。它们不代表production GPU AS/path-traced image或DXR alpha验收。
- M2.2有据跳过：本样本修后geometry maintenance约1ms、Apply仍约1s，未看到逐包结构等待成为主成本；不增加Tick entity batch/跨帧scope。当前源Bounds/geometry/alpha/raster上传与资产Trim/persist均保持。
- 最后AST5文件、Node syntax与限定diff --check通过。已更新scene-ecs/plugin-system架构事实及中文性能笔记；全部owned native进程已退出。剩余完整gate见M2文件；不进入M3。
- 最终`blp2/M2_RESULT.json`核对source/binary hash与清理：原The Shed仍`fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`；Editor`3e014c9657727f9a3825b7d3968006fff04e63ed01178ef075a02dbf79bdb5dd`、Engine`df8cec9bba2ff173bf8f24e0d04b3d299c75576e5247973c6e6f2c81604602ab`、Plugin`45c243af8a1dfd410165a35851ceaf56e100c9fb90968ce86c0829f5d99a4697`。Editor/Blender进程列表为空，所有工具session已收束；无待轮询任务。

- [x] 形成源代码审查与多里程碑实施契约；未实施源码变更。
- [ ] M0 诊断和基准
- [ ] M1 无效工作消除
- [ ] M2 场景失效收敛
- [ ] M3 资产持久化
- [ ] M4 跨同步复用与最终对比

### 2026-12-12 — M0 user release / M1 implementation
- 用户明确指令“放行M0，进行M1的实现”，作为M0 gate放行依据；不将71.9min用户中止、e2 device removal/AV或未执行的完整场景/视觉验收改成PASS。
- 已读最新AGENTS（新增性能工程笔记要求）、README/progress/M1、architecture index/plugin-system与asset边界，以及Doc/performance/EXAMPLE.md；当前HEAD仍为`c7ecc1487f834477b93a334eb9775cba8112740a`，保留已有M0与独立用户dirty。
- M1范围限定四项：ExportSession短期分析/object缓存、非目标同分辨率共享dummy、scalar转换语义复用、material→object反向索引。并行文件ownership隔离；完成相关代码和轻量测试后统一build-debug，不展开M2/资产保存/RHI修复。
- 持续保持2048/AUTO、原bake identity、shader/UV/alpha/normal/scalar数学与持久化；不恢复用户已中止的整场景长生产。先使用小fixture和有界真实来源测试，未跑的整场景项单列，不借用户放行M0自动放行M1。
- 新性能工程笔记拟为`Doc/performance/2026/2026-12-12-blender-link-m1-redundant-work.md`，解释各机制Why/How/权衡与已有数据；不为补笔记重跑长benchmark，不将理论收益当实测加速。

### 2026-12-12 — M1 implemented / bounded acceptance
- 四项实现已冻结：ExportSession纯分析/object route/GUID缓存（保留原identity算法与source-only资格）、membership替代历史全集copy、每channel最多一个同分辨率独立dummy、snapshot语义scalar共享、Session两表反向用户索引。无M2/AssetSystem持久化/RHI实现修改。
- 整合构建`cmake --build --preset build-debug --target ALL_BUILD BlenderMaterialIndexSmoke` PASS（`F:/AiluEngine/TestArtifacts/blp1/build-debug.log`）。后续只因测试故障注入设施修复窄编CPU smoke，无第二次整合build。
- `analysis-pure-final/summary.json` PASS：底层direct分析1217→11；source route/GUID等价。evaluated conversion8→10是两次显式invalidate后的重新采样，原实现未清metadata；不宣称这个计数改善。`scalar_pure_01` PASS，`scalar_native_02`原生20项PASS，同channel双consumer转换2→1、不同channel/colorspace独立、packed edit/invalidation与旧模块PNG精确对照。
- `dummy-native-02/summary.json` PASS：12槽重叠UV，单/双target与64/32显式fixture尺寸，旧A/A/shared共45个成功pass+异常注入；单target每pass dummy10→1，输出target/pixels/passes不变，全部PNG字节一致、解码差异0、源槽/UV/datablock恢复。生产默认2048及4-entry atlas/128MiB预算未改。
- `material-index-smoke-fixed-02.log` PASS：实际用户visited4 vs原全表4100，独立forward rebuild oracle/lifecycle与28个可捕获allocation failure rollback。故障target为独立std-only Debug CRT、`_ITERATOR_DEBUG_LEVEL=0`；不改变production Debug STL/ABI，不证明生产Debug OOM可恢复。
- 真实The Shed `shed-subset-01/summary.json` PASS：panel_screw_022(140tris)与plank_021(12tris)的source metadata/route/GUID/geometry/UV/encoded mesh一致；shed_brackets_metal按原AUTO/2048在before/current各4个必要原生pass，四PNG解码差异0。20次重复分析22.691→2.053ms、单次arm wall4472.818→4375.401ms仅为顺序单样本/非受控cache，不外推吞吐提升。原blend和所选依赖hash不变。
- 既有`material_fidelity_smoke.py`与`m3_stateful_smoke.py`当前M1原生PASS（`fidelity-native/`、`dirty-native/`）：默认2048、direct/BAKE、constant/mapped channel/normal与8项dirty/save-reopen GUID检查。
- 小型真实Engine验收before `matref/20261212-202340-d939b2cd` 与current `mat/20261212-202551-2c502a5b`均PASS：155项source/wire/Engine绑定+负控，46项图像检查、增量绑定及6个单项往返observer、严格Begin/End/owned cleanup。`material-ab.json` PASS：固定1408×768、AA0、相机/曝光/投影一致，三帧GBuffer/lighting-final/mutated GBuffer均PNG/DDS字节一致，A/A及A/B max difference=0。已实际查看marker albedo；不等同全景光照/最终视觉认证。
- 测试设施失败原样保留：scalar01预期未反映generated colorspace setter重置buffer；dummy01 bpy.ops动态proxy未被spy拦截；CPU首轮exit3是MSVC noexcept Debug proxy allocation，第二轮exit1是故障保护内调用方临时string准备。修测试边界后通过，不归因production输出差异。
- 小场景01/02源恢复FAIL定位为既有atlas LRU持有的BakedSparseMesh.001；exporter仅允许明确owner的最多4 mesh，其他增删仍FAIL。03旧runner无启动automation grant且过早等Blender；04capture已成功但缺Pillow；在F任务pydeps隔离安装Pillow13.0.0后离线图像PASS。05为Windows ack刚发布文件的短暂PermissionError，增加保留原deadline/token/run/status的读重试；06全套PASS。未覆盖这些FAIL记录。
- 测试camera adapter已按实际vertical setter用source view_frame推FOV；Validation/Performance runner对需要capture的隔离Editor显式授予safe_write,external_effect，未改共享用户配置/生产权限。测试产物、temp、diag统一F任务目录。性能工程中文笔记已创建并记录机制/证据/限制。
- 固定GUID实景子集已完成：`shed2/source.blend` SHA256 `92550884f9d1445ef0f78cd64125b7ecca1c1d8082c4a81f19cd95c42d26d619`，源几何/UV/槽/matrix在裁剪前后独立一致，原World/Still_01/必要依赖保留；`sb/scene_0`（before Blender modules）与`sa/scene_0`（current）Performance native均PASS，150s有界，实际运行约20s。不是完整The Shed。
- 两臂同Editor SHA256`9bab3d46b7da676a725c2b123321d1708a78c0faabcbcd6079066e1ed366b1c6`、Engine`cd3d53db7812b63310dcc1a874115cb4307812cd358bee76ce746e512ee7fe5a`、Plugin`800292e8e74d416d3db4799deda941d9ef8be79e38d4bc79bfaec708b93aa028`。两臂Engine均已含M1反向索引，Cpp工作量对照另由CPU oracle提供。
- `shed-native-ab-fixed.json`独立35checks PASS：source→wire→实际Engine双mesh/152tris/324loop vertices、两材质绑定无fallback；raw mesh除revision外完全一致，材质factor/纹理内容hash相等，Begin/End/end_applied与owned清理通过。两臂2batches/8×2048 targets及passes/33,554,432 pixels/0dummy/7PNG/7texture misses/13SaveCandidate/13SaveDatabase/28file writes/104累计DBentry writes，未绕过持久化。
- 单样本before→M1：Blender scope20.495→18.976s，Engine窗口20.619→19.716s、Apply1.114→1.049s，SaveCandidate100.865→95.841ms、SaveDatabase26.669→24.640ms，GPU Scene7次3.973→3.811ms/BVH7次2.726→2.080ms。TrimResidency1874帧96.163ms vs1790帧150.707ms，窗口帧数不同不可当固定帧对比；inclusive不能相加。1s PSAPI Blender private peak1,722,658,816→1,722,880,000B、Editor4,196,659,200→4,266,250,240B，没有确认峰值改善；encoder child/GPU budget unavailable，系统cache/后台负载未受控，不宣称稳定加速。
- 实景子集GBuffer三帧字节一致，FinalBlit A/B max=2/255，等于before三帧A/A噪声，阈值A/A+2e-6。相机请求/投影/曝光/分辨率/AA配置一致，实际position/VP相差2.384e-7（float32一ULP、显式界限2e-6）。初次完整camera JSON严格比较因absolute frame和派生浮点量FAIL，保留`shed-native-ab.json`；没有把它改写为PASS，也不把FinalBlit说成字节一致。
- 最后提取test exporter的SourceRestoration统一cold/warm owner检查；`rw/scene_0/summary.json` receiver cold+同会话warm PASS，最后AST(11文件)/限定diff --check PASS。正式production Python/C++在原生验收前冻结；后续只调整测试/文档。
- 收束证据`blp1/M1_RESULT.json`记录最终source/binary hash与验收范围；原The Shed SHA仍为`fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`，最终Editor/Blender进程列表为空，各runner owned清理/共享状态恢复通过。没有运行中cohort或待轮询session。

### 2026-12-12 — M0 implementation / preflight
- HEAD `c7ecc1487f834477b93a334eb9775cba8112740a`；启动时 `git status --short --ignore-submodules` 无顶层改动。默认 status 受 DirectXTex submodule 访问权限限制，未修改 submodule。
- 已读 README、progress、M0，以及 architecture index/plugin-system/asset-system/scene-ecs/threading/rendering；复用 Blender Link Validation、Performance Profiling、Render Frame Validation Skill。
- 原始输入 `I:/Downloads/the_shed/the_shed.blend`（246,839,458 bytes）；相邻 textures 420 文件共 2,176,182,494 bytes。原始文件只读，不保存。
- 实际 Blender `D:/blender5.0/blender.exe`；Editor `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`。debug cache 的 CMAKE_HOME_DIRECTORY 指向当前 checkout，输出 F:/AiluEngine/artifacts。
- 初始未发现 Blender/Editor 进程。保留默认 multithread rendering/graphics jobs/VSync 与 2048 AUTO，不沿用旧 performance runner 强制单线程配置。
- 任务证据根目录 `F:/AiluEngine/TestArtifacts/BlenderLink_Performance_M0_20261212_01/`；此位置遵循当前 AGENTS，优先于 Skill 历史的 beside-Editor 路径约束。
- 并行实施相互独立的 Blender 诊断、Engine 诊断、现有 runner 扩展；协调者负责 source inventory、集成构建与运行，未启动 M1 优化。
- 新增独立只读 `Test/BlenderLinkValidation/source_inventory.py`，直接通过 bpy/evaluated depsgraph 清点源几何、材质槽与依赖/hash，不调用生产转换 helpers；正在执行 The Shed preflight。
- Source inventory 已 PASS：Blender 5.0.1；源 SHA256 `fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`；数据块 objects=1112/meshes=612/materials=124/images=416，场景 mesh objects=1072；独立求值 triangles=2,839,632、loops=6,027,278，depsgraph original=1098/instances=28,467。392 个外部依赖存在，共 1,239,098,674 bytes；逐文件 SHA256 见 `source_inventory.json`。清点约 20.31s（含 hash，不是 Full Sync baseline），源文件未变。
- 已实现两端 schema v1/run ID、bounded Top10/phase counters、5s 安全边界 partial/final、失败与断开状态。Engine 通用 collector 位于既有 Profiler，插件拥有并显式激活 owner-thread context；无 context worker 不关联。Blender 记录 inclusive wall/thread CPU、Cycles/atlas/mesh/PNG/cleanup/transport；精确 GPU 完成与 PNG worker CPU 未建立。
- 扩展既有 Performance runner，复用 Validation 生命周期，提供任意 source-blend、独立 receiver、真实 socket-submitted 录制和显式保存纹理依赖的 replay 流、同会话 warm、全局锁/隔离工程/恢复/hash、Windows PSAPI 1s 内存采样；默认渲染配置未改变。
- `cmake --build --preset build-debug` PASS（`build-debug.log`）；默认 ALL 不包含 ProfilerCapacitySmoke，因此对 plugin 诊断口径窄修与该 smoke 运行 `cmake --build --preset build-debug --target AiluBlenderLiveLink ProfilerCapacitySmoke` PASS（`build-diagnostic-targets.log`）。`ProfilerCapacitySmoke.exe` PASS（`profiler-smoke.log`）：nested inclusive、异常展开、TopK、线程隔离、卸载生命周期及既有 profiler capacity。
- Blender-free diagnostics smoke PASS，证据 `F:/AiluEngine/TestArtifacts/BlenderLinkPerformance_M0_20261212/python-diagnostics-smoke-final/`。真实 Blender `material_fidelity_smoke.py` PASS（本任务 `python-native-fidelity/assertions.json`）：默认 2048 assert、AUTO/direct、实际 bake 像素、mesh/UV/BOX height 保留。64px 为既有轻量测试显式参数，不是生产/大场景配置。
- 首次 cube receiver cold+warm 实际运行，原始 socket 录制与 receiver SHA 完全一致，两 run 均 sender_drained、原始场景恢复。但 completion audit FAIL：runner 把收到完整 End 后 release 导致的正常 disconnect 记 failed。保留 `cube_receiver/scene_0/summary.json`，正在修 runner 分类并重跑，不计为 baseline PASS。
- `cube_receiver_fixed` 已 PASS：cold+same-session warm 两 run、wire/receiver SHA 相等、sender run-ID/drain 审核、内存采样、正常清理；EOF 回归同时确认 partial header/payload/new Begin without End 必须 FAIL。首次 native `cube_native` FAIL：Editor exit `2147483651`，`Profiler.cpp:528` Tracy thread owner assertion。定位新增 Plugin PROFILE_BLOCK_CPU 的 CPUProfileBlock 条件布局不匹配（Plugin 未定义 TRACY_ENABLE、Engine 已启用）；仅 Plugin CMake 对齐现有 Editor/Test 的 TRACY_ENABLE/IMPORTS/ON_DEMAND，待窄构建及复测，不关闭原有 profiling。
- **正在运行** The Shed 独立 receiver：命令 `D:/blender5.0/5.0/python/bin/python.exe -B Test/BlenderLinkPerformance.py --mode receiver --source-blend I:/Downloads/the_shed/the_shed.blend --output F:/AiluEngine/TestArtifacts/BlenderLink_Performance_M0_20261212_01 --stage shed_receiver --timeout 7200`。工具 session `5763`，Blender owned PID `54780`、PNG worker `46880`，sync run ID `78a0856b-e7c0-4130-b8e9-4c899b054f53`。证据 `shed_receiver/scene_0/`，runner log 位于根目录 `shed-receiver-runner.log`。勿启动其他 Blender/Editor 或构建以污染该性能窗口；勿改已加载 production Python，完成后才统一修诊断缺口。
- 运行约 301s partial（非最终基准）：58 bake batches / 212 Cycles passes，Cycles inclusive 207.51s，World 10.69s，接收约 20.69 MB / 1209 packets，尚无 End。partial 可定位 `Ivy_Instance_2.060:color`。原始文件和texture仍只读；所有后续 runtime temp 已改入 stage/temp。
- 扩展现有 `BlenderLinkPerformanceCapture.mjs`：查询实际 scene mesh snapshot，选择当前存在的 `FinalBlit` 而非可选 TransparentPass；3帧 GBuffer/最终 PNG，核对 capture_index/engine_frame连续、PNG dimensions、恢复相机。仅完成 Node syntax，尚未声明 capture/image/visual PASS。
- 在等待完整 receiver 的同时仅准备 Test 工具（未并行运行其他Blender/Editor/build）：`m0_sender_regression.py`（固定GUID双材质小fixture，on/off各2次、同会话warm、disconnect/timeout/注入失败；AST/diff通过，cohort未跑）；`m0_old_peer_smoke.py`（选一轮流仅去Begin诊断字段，保留strict-runner FAIL另审计旧peer，离线负控通过）；`m0_heavy_mesh_smoke.py`（合法扩展cube至240,000 vertices/120,000 triangles、type20 payload12,960,084B，离线属性/非mesh不变/负控通过，controlled慢Apply未跑）。准备证据 `old_peer_prepared_01/`、`heavy_mesh_prepared_02/`，不覆盖此前guard拒绝证据。
- 现有材料增量driver/Node observer增加三个单项（transform/material rebind/mesh vertex）及逐项恢复，共六个transition，记录同Blender时钟trigger→drain→实际CPU状态observer ack，保留原三材质mutation group/GBuffer oracle。仅两文件语法/diff通过，native未跑；Engine单项phase/GPU完成未建立，不能把CPU-state ack当FullSync End。
- 新增 `compare_performance_source.py`，复用既有wire解析，把只读bpy source inventory的主mesh数量/槽/材质名与wire比，并将wire mesh/material绑定与实际snapshot比；仅AST通过，尚未跑大场景。实例/source transform/UV、像素/视觉验收仍为独立层级。
- 约46分钟的owned process单次观测已保存 `shed_receiver/scene_0/owned-process-observation.json`：Blender lifetime CPU6082.95s、peak-to-date working set3,455,770,624B；PNG worker CPU78.56s、peak-to-date working set61,964,288B。这不是完整encoder峰值或纯encode CPU。receiver的1s系统/Blender内存序列继续采样，系统commit和available RAM变化显著。

### 2026-12-12 19:17 HKT — User stopped producer; Engine prefix measurement authorized
- 用户明确指令：不再等待不可接受量级的生产耗时，记录并终止生产端，开始测 Engine Apply、持久化、场景维护。该指令取代等待完整 The Shed export 的执行安排；不表示完整 Full Sync 已通过或允许进入 M1。
- 已停止 owned Blender PID54780；随后查询 Blender54780/encoder46880均已不存在。原始 `.blend` hash后查已保存 `source-hash-after-stop.json`。完整停止证据 `producer-user-stop.json`，其中 Blender lifetime CPU10440.06s、PNG worker132.05s，峰值working set分别3,455,770,624B/61,964,288B。
- 最后可用checkpoint 4312.377s（71.873分钟），仍在 `cycles_bake / Ivy_Instance_1.050:color`，无 End。747 bake batches（746完成）、2840 Cycles passes、634 mesh packets；已观测93 source materials、747 bake identities、5 direct identities、2841 target/886 dummy images，2048不变。Cycles累计3014.067s，object_materials累计4221.192s、bake_batch4198.973s为嵌套范围，不相加。已生成15,632,171,008目标+dummy像素；`bake_output_pixels`仅non-dummy target像素，不是最终编码输出像素。
- 旧runner按进程断开写了FAIL（WinError10054），保留其原报告；用户停止是本次中断原因，不将此记录当生产端自动崩溃或完整同步成功。源partial保持原样，不伪造sender_drained。
- 可复用已接收完整数据包前缀，原始 `received_packets.bin` 与 sender `export/packets.bin`、portable `export/packets_replay.bin` 均保留。将显式生成路径可用的 `packets_prefix.bin`，只改纹理路径并保留依赖hash；不得补造 FullSyncEnd、执行假的 prune 或把前缀当全场景。
- 已运行 `cmake --build --preset build-debug --target AiluBlenderLiveLink` PASS（`build-plugin-final.log`），包含 Tracy ABI、bounded report 字段与消息统计修正。正用既有cube录制流做Engine-only复测（session88532、stage `cube_replay_fixed`）；不再启动 Blender 生产。

### 2026-12-12 — Engine measurement outcome / cohort stopped
- 详细实测报告：`m0-results.md`；结构化最终报告 `F:/AiluEngine/TestArtifacts/blp0/M0_20261212_RESULT.json`，可读副本 `.md`。源级diff检查通过；代码未提交，独立用户改动保留。
- 长artifact路径使mesh atomic sidecar临时文件达到264字符时写失败；换短工程根 `F:/AiluEngine/TestArtifacts/blp0/` 后单条Mesh Apply/持久化成功，未跳过保存。尚无OS错误码证实长路径根因，保留原失败。
- `blp0/c1` 一次发送两轮FullSync，现有queue coalescing跨Begin/End删去第一轮Object/Mesh，strict audit正确FAIL。未修复或把首轮空场景End当成功；大prefix只有一轮Begin。
- `blp0/e1` 的初始prep把相同bytes的不同原始路径合并成同一路径，改变Engine路径cache命中/持久化工作量；发现后主动停止，标记 `PREP_PATH_ALIAS_CONFOUND`，不可作基准。此异常没有通过改变生产缓存来掩盖。
- 正确输入 `blp0/in2/packets_prefix.bin` SHA256 `27d0065983242e6ffb3c9a8a79773a7e414cda8c3b16b65d68fed3916e48f749`，217,587,079B、2507完整消息、末seq2508、Begin1/End0，633mesh/750material/1103object metadata。2453原始路径一对一对应2453目标路径，允许different-name hardlinks但不合并cache身份；非path字段、binary payload与依赖hash独立审核PASS。
- **e2 FAIL**（`blp0/e2/scene_0/summary.json`）：Engine active窗口131.791856s，记录1394 Apply、末seq1395、126mesh/156material/全部1103 metadata。无coalesced/overflow/已记录Apply或filewrite失败；但GPU device removal `reason=0x887A0007`后Editor以3221225477 (`0xC0000005`)退出，未完成前缀/5s settle/owner成功确认。不能标 MEASURED_PARTIAL，更不能标全场景PASS。
- 实际inclusive owner wall：Apply100.426s；material parse/bind90.280s；LoadExternalTexture500次81.660s，其中DecodeExternal74.815s、GenerateMipMaps55.642s、source decode9.958s；SaveCandidate757次14.797s；SaveDatabase757次3.189s（serialize1.633/write1.520）；CopyTextureSource498次0.793s/539,527,659B。嵌套范围不相加。
- Scene维护：UpdateGpuScene230次/10.043s，BVH/TLAS rebuild230次/1.662s，UpdateBounds0.045s；TrimResidency230次/12.678s，扫描80,003 records、evict249groups。Material反向扫描172,068 records/rebind46仅0.117s。Tick230次、229次超软预算，overshoot累计93.399s、最大1.844s；没有禁用这些更新来提速。
- 磁盘覆盖：已埋点file writes1615次178,530,649B；DB bytes75,685,786、backup75,486,379B，另texture source copy539,527,659B。是对应API逻辑字节，不是全部物理磁盘流量或最终目录大小。
- Editor private峰51,935,993,856B，peak working set20,541,140,992B，最低available RAM85,647,360B。JSONL同采样最高commit pressure99.6329%；原summary的peak bytes与最后limit不能配对。报告代码已极小修正，独立派生 `blp0/e2_memory_derived/`，原e2证据SHA未变，纯数据动态limit正负测试PASS。
- 故障前未找到能证明具体分配/资源错误的OOM/E_OUTOFMEMORY/DRED因果记录。实际RenderDoc包裹device、DRED=false、InfoQueue dummy，尽管配置请求不同；阴性validation证据受限。内存压力与reset先后有据，直接因果及AV栈/内存owner未建立，不宣称已定位根因。
- 计划因压力停止e2时，Get-Process51368已notfound，未执行kill；runner先观测异常退出再cleanup。`blp0/cleanup-verification.json`确认producer54780/worker46880/e1Editor60440/e2Editor51368均不存在，原blend SHA未变，e2共享状态restoration全部成功。任务缓存/纹理/流有意保留为证据，不删除原始数据。
- 最后仅修新增Python诊断best-effort错误（Record缺phase/异常、Write/print BrokenPipe/setup失败不得阻断业务或遮蔽原异常），迁移smoke到未被ignore的 `Test/BlenderLinkValidation/diagnostics_smoke.py`；`blp0/diagfinal/smoke_summary.json` 12项PASS。未再启动任何Blender/Editor/build，也未回写旧测量源码hash。

## Decision Log
| Date | Decision | Rationale / evidence |
|---|---|---|
| 2026-12-12 | 保持默认保真与协议；先测量后改动 | 历史降质与 GPU Bake 存在副作用；无 The Shed 实测 |
| 2026-12-12 | M1 Blender/材质索引，M2 单独处理 Scene | 失效与渲染边界需要独立 gate |
| 2026-12-12 | 资产保存需通用安全批量接口，禁止延后至 End 的裸索引写入 | SaveCandidate 包含文件恢复、依赖、发布等契约 |
| 2026-12-12 | M4 首先限定同工程同源会话，重启缓存不是必做 | 控制缓存身份、驻留与持久化风险 |
| 2026-12-12 | 诊断数据按 owner/main thread 显式关联；未知 worker/GPU 数据标 unavailable | 不改变线程/同步策略，不用 CPU scope 冒充 GPU completion |

## Surprises & Discoveries
- 当前 zip 仅包含 Engine/Editor，插件和测试参考之前 GitHub master；实施时必须复核本地工作区。
- SaveDatabase 已优化内循环，仍逐资产备份、写入整库；CommitCandidate 已局部化。
- Blender 已有 bake payload 和 PNG 缓存；必须测出真实失效原因才扩大跨会话缓存。
- Scene MarkDirty 同时影响文档、TLAS、软件 GPU Scene；Begin/EndEntityMutation 不自动回滚已发生的 ECS 修改。
- 旧 `connection_transport_smoke.py` 假定 connect 前可 send、ACK 不含当前 required features；其 pre-connect 失败已在 HEAD 原始 connection.py 复现，属于测试漂移。新 focused transport smoke 覆盖 partial send/背压/异常，不为迎合旧 smoke 改生产路由。
- 实施期间出现其他任务的 AGENTS 和 Doc 根文档删除/归档改动；未恢复、修改或纳入本任务。审查与验证限定本任务实际修改。

## Validation
| Gate | Status | Evidence |
|---|---|---|
| M0 | USER-RELEASED WITH LIMITATIONS | 用户明确放行；原生产USER_STOPPED_INCOMPLETE与e2 FAIL_DEVICE_REMOVAL/0xC0000005事实保留，完整同步/GPU验收未成立 |
| M1 | USER-RELEASED WITH LIMITATIONS | 用户“继续M2”；四项实现及有界PASS保留，完整The Shed OPEN，不追认完整场景PASS |
| M2 | USER-RELEASED WITH LIMITATIONS | 用户“继续M3”；既有有界PASS及所有未测项保留，不追认完整PASS |
| M3 | SCOPED ACCEPTANCE PASS | 新整合Debug、CPU1012、同binary安全source成本110、原严格近景26、payload14/22、保存重开通过；原负向19保留，旧总成本缺失/全Shed收益不追认 |
| M4 | IN PROGRESS | 先读当前m4及真实实现 |

每次执行追加：日期 / HEAD / 命令 / 输入与二进制 hash / 报告路径 / PASS-FAIL-INCONCLUSIVE-BLOCKED / 原因。保留真实失败记录。

## Blockers
- M3旧gate限制保留为历史：旧M2 before总成本缺Worldcopy，不能追认总收益。2026-12-13已由等价安全source同binary成本及原严格近景闭合当前scoped验收，旧FAIL报告不覆盖。
- M0遗留：e2的严重内存增长、GPU device removal、访问异常owner/因果尚未恢复；用户放行后进入M1，不追认该cohort PASS，不恢复它。当前M1有界小fixture Engine/GPU已独立通过，仍不能覆盖原大前缀失败。
- 输入/依赖/Debug build已确认；生产已按用户指令停止，不恢复长生产等待。ABI配置已窄修并实际不再触发assert；长路径与cross-sync coalescing另有失败证据，不借机扩大重构。
- 残余M0诊断能力：活跃 transport snapshot 尚未写进partial；warm cache命中的 bake identity/source/direct计数不完整；`bake_output_pixels`仅non-dummy target像素，报告已注明；World/graph/readback资源checkpoint覆盖仍待补齐。best-effort KeyError/日志/setup错误已修并纯Python验证。无exclusive分解继续保持inclusive limitation。
- 每次 Cycles pass强制checkpoint写两个JSON，需fixture A/B量化诊断开销；DIAGNOSTICS=0当前仅关新phase/report，transport原有及新增采样仍执行，开关范围不得误报。
- PSAPI fallback尚不采encoder children，GPU预算/worker encode duration明确 unavailable；系统cache未控制，不将新进程叫作冷磁盘。过程中系统commit压力大幅变化，保留1s采样而非声称受控机器。
- 历史M0旧camera adapter与actual vertical setter不匹配的问题已在M1测试工具修复（source view_frame推导）；旧receiver错误camera证据不回写，M2复用M1正确camera。生产相机协议/Editor UI未改。

## Next Step
1. M3 scoped PASS已冻结，当前M4。只读README/progress/m4-cross-sync-reuse.md，核实Begin/ResetSceneState及当前Blender缓存实际代码，不重复本轮已通过构建/CPU矩阵。
2. 实现同工程同源跨FullSync复用，保持源/设置/版本/发布/卸载与失败resync合同，先最小fixture再native cold/warm/incremental最终验收。
3. 用户要求持续完成所有里程碑；M4真实验收后更新文档/性能笔记并归档计划。原全景设备故障、旧M2成本缺失和未测Release不追认。
4. 命令使用真实CPython `D:/blender5.0/5.0/python/bin/python.exe -B`，`PYTHONDONTWRITEBYTECODE=1`、F目录TEMP/TMP；图像分析设置`PYTHONPATH=F:/AiluEngine/TestArtifacts/blp1/pydeps`。

## Outcomes
M0/M1/M2 USER-RELEASED WITH LIMITATIONS；M3 SCOPED ACCEPTANCE PASS（分机制性能、原严格图像阈值，旧失败/限制保留）；M4 IN PROGRESS。
