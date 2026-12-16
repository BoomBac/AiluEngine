# Progress — Blender Live Link Performance

## Current Milestone
M4 — Cross-sync Reuse / **IN PROGRESS**（2026-12-13）。用户要求持续完成整个计划；每个实际gate通过后推进，不把此指令当作自动放行。

M0–M3详细历史保存在[history-through-m3-20261213.md](history-through-m3-20261213.md)。旧FAIL、用户放行和原基线缺失字段全部保留，按需读取。
当前只读README、本文件和m4-cross-sync-reuse.md；不要为恢复执行加载全部历史。

## Progress
### 2026-12-13 — M3 scoped acceptance / frozen baseline
- 证据`F:/AiluEngine/TestArtifacts/blp3-resume-20261213/m3-scoped-acceptance.json`。Debug整合PASS；CPU1012；BlenderCameraSmoke36独立投影参考及2048权重幂等/运动回归PASS。
- 原相机plan/原比较器阈值，visual02+fresh reopen02 **PASS26**；payload **PASS14/22artifacts**；结构/必要工作量 **PASS39**。
- 同binary single/sequential交错四轮 **PASS110**，完整保存cold151.534→131.398ms，warm139.698→127.388ms，实测范围分离。
  provider9→3、目录资格miss cold9→3/warm18→6；每cycle完整hash14,902,192B、decode/DB/source/backup工作量相等。
- 性能按机制组合：原索引/128-32 CPU与本次等价安全source语义控制。**不追认旧M2 before缺Worldcopy的总成本或全Shed/Release收益**。
  warm wholeApply范围重叠仍INCONCLUSIVE；内存仅1s采样下界guard，无明确异常趋势，不称峰值相同或下降。
- 相机最小相等端点幂等修复关闭原严格视觉阻塞；背景时变雾候选未改。旧失败报告不覆盖。两份性能笔记见下方Validation。

### 2026-12-13 — M4 implementation
- 证据根`F:/AiluEngine/TestArtifacts/blp4-20261213/`，`m3-baseline-provenance.json`保留M3源/二进制/输入SHA。
- owner分配：engine agent拥有LiveLinkSession及新的LiveLinkReuseCache、AssetEditor只读CanReuseSavedAsset；Blender agent拥有Python bake proof/atlas invalidation；
  test agent拥有BlenderLiveLinkReuseSmoke/AssetPersistedIndexSmoke及对应CMake；root拥有Performance runner/native wire+RPC oracle和文档/集成。不可互相覆盖dirty。
- Engine方向：同project mount epoch/source/schema的有界weak facts，逐Apply完整source SHA+短read lease、完整Texture recipe、canonical Material+ordered deps/revision/current语义；
  sync实体/修订每Begin重置，facts单独作用域，原exact mesh byte cache保留但复用前检查durable/current。`AILU_BLENDER_RESOURCE_REUSE=0`为同binary诊断control。
  API只读证明须由AssetEditor持有，不在plugin直接写数据库。仍在实现，尚未冻结/编译，不计PASS。
- Blender方向：复用既有_payloads/_meshes，新增有界input/output内容proof、ready barrier及保守node白名单，跨sync重新核实依赖，未知类型miss，不放松bake identity/2048默认。
  `blender-proof-cpu01/report.json`纯CPU8合同PASS；旧m1_bake_analysis_smoke的fake uv_layers缺.active是测试漂移，未为迎合它改生产代码。
- 原生Blender `blender-native01`仅setup import runner失败，保留；修测试sys.path后`blender-native02/report.json` **PASS104**、owned exit0。
  覆盖真实FullSync→Recorder cold/warm0Bake、graph/group/UV/modifier/spatial、output missing/corrupt、source same-stamp/generated、handler、默认2048及真实worker失败恢复。
  这是sender/原生bake证据，不是Engine应用/图像验收。正在补packed/mode/slot/unsupported/LRU后冻结。
- root新增`m4_native_reuse.py/.mjs`和`--reuse-validation`，复用既有owned Editor/peer/锁，独立真实CPU绑定/mesh数组/文档链检查，不新建Editor控制器。
  当前M3二进制负对照`pre-m4-control/scene_0` **EXPECTED FAIL**于warm仍有昂贵decode/save；原输入恢复true、observer exit0、原raw SHA不变、cleanup无错。
  新生产代码尚未构建，不能把该负对照当M4实现失败或成功。
- Blender扩展`blender-native03` **PASS210/53cases**，补direct packed/generated/base+alpha双方变化、同stamp输出损坏、mode/slot/unsupported/LRU，默认2048真实3pass后warm0。
  native04新EXR oracle因自造源被Blender判sRGB而FAIL，未把相同color/data像素误判生产cache alias；固定fixture明确Linear Rec.709后另轮验证。
  正在补仅single1001 TILED的bake-input proof（多tile/未知token/packed/dirty保守miss），不做UDIM direct flatten。
- cold准备只读审计确认 imported Texture2D长期双CPU像素副本及Texture upload全局8000frame清理滞留。memory agent实施两项局部修复：canonical backing统一和
  三类upload用现有cmd.RetainResource/fence释放；不改全局GC/Residency/画质，非旧device-removal因果结论。与M4其它代码一起构建并补CPU/native readback gate。
- Blender最终`blender-native07/report.json` **PASS275/68cases**、exit0，补FILE未保存paint owned save_copy且原disk SHA/dirty状态保持、single1001 cold真实3pass后warm0、
  EXR双role/所有前述边界。native04 EXR fixture失败保留，后轮明确Linear Rec.709验证。最终22个Addon模块SHA与新zip逐文件一致；
  `addon-package.json`记录zip SHA`7ee2e59b...20b4e6`及隔离installed-scripts路径，不修改用户安装/prefs。
- Engine首轮build有一处owner proof调用const snapshot的非const GetType C2662；改用既有ResolveMutableSnapshot只读观察，`build-owner-const-fixed.log`整合 **PASS**。
  CPU `reuse-cpu01`PASS53、`owner-cpu01`PASS70、`texture-decode01`PASS101；texture-cpu01因旧stack Texture fixture不符合当前owned Material绑定契约FAIL保留，
  只修test MakeRef持有后窄编，`texture-cpu02`PASS119。生产ownership未放宽。
- `texture-gpu01`真实DX12 **PASS682/0errors**，InfoQueue callback完整、debug layer启用、GBV关闭；覆盖2D/Cube/3D、region、多mip/重建及fence后逐byte读回。
- 新binary `r1`native lifecycle仍 **FAIL**于warm昂贵工作（9Decode/11Save，Mesh已0Build/0Save）。9个Texture是owned-source验证异常：
  Catalog._source_reference由typed Save保存为owner-relative basename，缓存admission裸ResolvePath漏owner URI目录。正在按现AssetStorage规则补正确owner解析和细分miss原因；
  不跳过源hash、不改zero-work oracle。该轮original输入恢复/owned清理/配置恢复通过。新生产补丁冻结后仅窄编plugin再重跑受影响native。

## Decision Log
### M4 current checkpoint (supersedes implementation-in-progress statements above)
- Engine source-owner basename resolution已修复，`r2/scene_0/reuse_validation/m4_native_reuse.json` **PASS33**：原生warm零Decode/Build/Save、factor/recipe/mesh/same-stamp/missing/deleted-doc/reconnect；原输入/配置恢复，owned退出。
- Blender最终`blender-native08` **PASS275/68cases**；`blender-instance-budget01` **PASS41**。干净FILE/single1001 proof完整hash文件但不读取会触发decode的is_float，
  probe证实未载入像素保持未载入。超出200k loop的两个树prototype使用现有prototype/instance path，其它eligible实例继续合批，不提高上限、不降画质。
- 全Shed实际depsgraph有28,467 instances/9prototypes，非旧10401局部计数；其中两类超预算prototype共6instances须普通路径。预计canonical mesh工作集约616MiB（静态估算，非实测peak）。
  默认canonical mesh budget改1GiB，weak metadata16,384条/64MiB；不满足budget仍合法miss。`build-cache-budgets.log`PASS，helper PASS53/mesh smoke PASS。
- `addon-package-final01.json`记录最终zip、22模块与隔离`installed-final01`一致；旧provisional包报告保留。生产Python与native08模块SHA一致。
- `native-small01`已真实使用已安装Addon的connect/Full Sync operator，cold/warm及独立bpy reference完成；增量pixels_restored断言FAIL，未进入capture。
  sender最终source_restored/engine_restored true、cleanup_errors空，原失败保留，待区分oracle与生产问题；所有自有进程已退出。
- 新发现共享Texture GUID被固定URI覆写的潜在alias污染：同source的A/B共享后，只更新A的recipe可能改写B引用资产。正在加入A-only增量原生回归，
  先真FAIL再最小版本URI修复，不放宽输入key或bake identity。
- 全Shed准备：`m4_shed_reference.py`独立bpy事实与`m4_validate_shed.py`流式source→wire→Engine比较；faultseed **PASS10cases**，实际native全场景验收尚未执行。
  Runner在baseline全部End应用后、增量之前保存all-entity `source_snapshot/engine_snapshot.json`，oracle开销单列，不计入producer timings。
- 当前机器32GiB物理/约55GiBcommit、空余commit约28GiB；旧M0机器假设不能复用。完整场景内存可行性仍需实测，不能把双副本/fence修复等同旧故障已解决。
- 上项容量需结合`full-scene-capacity-audit.json`及`full-scene-pagefile-audit.json`：历史prefix单份PNG canonical静态预算51.02GiB（不是完整场景实测）；
  D盘pagefile是system-managed 0/0，有动态增长空间，当前55GiB commit limit**不是硬上限**，不能据此断言full必OOM。准备实际full native并监控增长/设备。
- `alias-control01`在A-only normal recipe变化后真实FAIL旧B引用被污染；生产已用完整key派生Texture版本URI、overwrite=false，并对既存未知URI选新后缀保留消费者。
  `build-immutable-texture-versions.log`PASS，helper **PASS57**；最终`alias-fixed01`真实wire **PASS42**，包含A-only recipe/content不污染B、完整原生命周期。
- `native-small01-config-correction.json`证实旧runner误将repo seed当active配置：实际读取runtime目录EngineConfig并启用RenderDoc；旧报告不改，不追认无SDK环境。
  runner已记录/核实actual selected config、备份恢复runtime Engine/EditorConfig、使用F盘独立editor-user-dir，显式`--disable-native-capturers`暂改RDC/PIX后精确恢复。
  `alias-fixed01`配置选取核实true、Editor exit0/owned退出/恢复通过；新的成本对照与full均使用该明确新cohort，不能将变化归因于cache单独收益。
- `native-small02`cold/warm真实完成，但新all-entity snapshot给非Mesh请求mesh summary违反RPC合同而FAIL；测试器已将Mesh/非Mesh分组，仅Mesh请求summary。
  正在`native-small03`重复同原生/增量/capture流程；生产未因该测试器错误更改。

| Date | Decision | Reason |
| --- | --- | --- |
| 2026-12-13 | M3以分机制证据scoped验收；原成本缺失不补造 | 完整safe-source API同binary A/B与原索引/批次证据互补，原图像阈值已真实通过 |
| 2026-12-13 | M4只保留weak/值事实，强引用与实体状态每Sync重建 | 不绕过现有Registry/Residency，不持有旧Scene裸指针 |
| 2026-12-13 | Source完整hash与短read lease，不跨Apply用mtime证明内容 | 同size/mtime改写是明确负向用例；下游LoadExternalTexture直接解码，未走全局cached fingerprint |
| 2026-12-13 | 缓存未知输入保守miss，复用现有bake而不降低默认质量 | 避免另建全局缓存/万能RNA serializer，unsupported必须列明 |
| 2026-12-13 | 历史进度移至单独history文件，当前progress保持短 | M4恢复只需当前阶段信息；历史事实/失败完整保留 |
| 2026-12-13 | 将已证实的双CPU副本/texture upload滞留局部修复纳入M4 cold准备 | 保留必要canonical和现有真实fence退休，不以未知大场景风险掩盖已确认成本 |

## Surprises & Discoveries
- 当前Addon含其他已存在的analyzer/sync-mode改动，与历史M3 producer不同；replay未执行当前Addon，验证以exact原包SHA+依赖为依据，native仍需实际Addon身份。
- 全局CalculateSourceFingerprint可能按size/mtime复用，但Plugin miss路径LoadExternalTexture直接解码；不要无必要扩大全局artifact重构。
- HashTextureImportSetting未含sampler，M4局部完整recipe覆盖全部有效设置；实际create仍使用当前完整settings。
- 旧M0严重内存/device-removal/AV因果尚未解决，最终大型native若再失败必须保留BLOCKED，不把旧用户放行套到M4。

## Validation
| Gate | Status | Evidence |
| --- | --- | --- |
| M0 | USER-RELEASED WITH LIMITATIONS | 原生产中断/e2设备移除和AV保留；历史详见history |
| M1 | USER-RELEASED WITH LIMITATIONS | 有界验证保留，完整Shed OPEN |
| M2 | USER-RELEASED WITH LIMITATIONS | 有界验证保留，不追认未覆盖项 |
| M3 | SCOPED ACCEPTANCE PASS | blp3-resume-20261213/m3-scoped-acceptance.json；严格26、payload14/22、工作39、成本110、CPU1012 |
| M4 Blender | SCOPED PASS / final OPEN | CPU8、native275、instancebudget41；已冻结并打包，最终大场景待验收 |
| M4 Engine | SCOPED PASS / final OPEN | 整合build、helper57/owner70、最终native42（含共享纹理A-only隔离）；大场景仍OPEN |
| M4 final | NOT RUN | 最终native cold/warm/incremental、reconnect/reopen/代表图像与The Shed仍待执行 |

性能笔记：`Doc/performance/2026/2026-12-12-blender-link-m3-asset-index.md`、`2026-12-13-stationary-camera-interpolation.md`、
`2026-12-13-blender-link-m4-resource-reuse.md`（继续随最终实际证据更新）。

## Blockers
- 共享纹理alias已实际修复PASS42；像素恢复oracle已按精确RGBA解码修正（保留逐步encoded SHA）。当前待native-small03+重开+新成本对照+完整场景实际验收。
- 旧M0大前缀设备故障仍未诊断，原完整The Shed没有成功基准。M4最终失败不得记PASS。
- M3旧before World copy不可用、全Shed/Release收益未建立；这些不由M4自动改写。

## Next Step
1. 完成native-small03（实际安装operator、baseline source→wire→Engine、精确像素增量、capture/save）和fresh reopen/原严格26图像断言。
2. 执行`F:/AiluEngine/TestArtifacts/blp4-20261213/run-final-cohorts.ps1`六轮，分别给资源cache及M3 source groups形成两组各两次交错控制；实际配置均已核实无native capturer。
3. 按当前M4接受标准跑实际Blender+Editor cold/warm/incremental、安装Addon/zip一致性、代表视角保存重开与最终The Shed。按真实data逐gate，不重复无关passing矩阵。
4. 命令使用`D:/blender5.0/5.0/python/bin/python.exe -B`、`PYTHONDONTWRITEBYTECODE=1`；TEMP/TMP及所有产物写F目录，图像分析PYTHONPATH为`F:/AiluEngine/TestArtifacts/blp1/pydeps`。
5. 任务持续至计划完成或真实不可继续的blocker；成功后更新Outcomes/性能笔记并归档。未授权push/merge，不覆盖其他dirty。

## Outcomes
M0–M2 USER-RELEASED WITH LIMITATIONS；M3 SCOPED ACCEPTANCE PASS；M4 IN PROGRESS，整个计划尚未完成。
