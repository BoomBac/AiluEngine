# Streaming Render Submission — Progress

## Current Milestone

2026-12-07 当前P3限定验收完成：用户授权PickBuffer/DynamicMotion合批与FindPass/variant缓存，轻量封包仍暂缓。见[m3-scene-pass-batching.md](m3-scene-pass-batching.md)。
原GBuffer queued producer/emitter共享至DrawSubmission.cpp（SceneDrawSubmission.h导出），使用原实例索引与快照owner路径。初版全排序Pick改变127个像素ID，明确拒收并保留；最终Pick使用kSubmissionOrder只合相邻兼容项，64槽pass-local模板缓存不跨pass持有资源。DynamicMotion不透明合批、透明队列保序不合批，原stencil选择保持。Shader专用pass索引随PreProcess失效；Material每Pass按刚体/CPU_DEFORM分别缓存，active hash变化或ConstructKeywords重建失效。
最终build-debug ALL_BUILD + MotionVectorGpuAcceptance Exit0；原生负缓存reload、alpha/layout/rebuild、非连续ID/上传版本隔离、A/A/B/A/A顺序与透明隔离PASS，D3D12 errors=0。真实24份DDS验证Pick/GBuffer整数ID逐字节相同、Motion有限float逐值精确相同（仅+0/-0等价，无非零容差）。四连续帧/静止4K场景的数值证明不扩大为动画/live交互或全部RHI/GBV认证。
严格双聊天ready后A/B/B/A/A/B六进程1800完成帧通过，全部原301 profile帧保留；独立原CSV/源码/二进制复算通过。DynamicMotion P50 20.09575→2.72490ms（-86.44%）、PickBuffer7.20910→5.36520ms（-25.58%）、整帧间隔75.17030→52.93900ms（-29.57%），均超过重复区间/range/5%门槛。SceneDraw8064→2944，queued primitive总量12000不变。两侧4003实体/768×384/async/jobs1/VSync0/PSO miss或skip0/启动输入hash一致；环境门禁通过，插件原字节恢复，CPU/GPU窗口已RELEASE。
证据`F:/AiluEngine/TestArtifacts/ScenePassBatching_20261207_01/RESULT.md`与`final-verification.json`；before Engine8dadd24d/Editor65c98315，最终Enginebd8db567/Editor6a3c1899及匹配test35e7527a。首轮插件恢复mtime缺口、测试夹具/捕获/解析/独立复算驱动失败与更正均保留在P3记录，不当作最终样本。用户允许正常关闭7336，但owner已自行退出，本聊天未执行关闭。结论为Debug Profiler ON的组合优化收益，尚未在Develop重测或重验全M3；M3仍PARTIAL，M4未开始。

2026-12-07 P2匹配诊断六轮完成（1800完成帧）：M1/current/current/M1/M1/current，两侧私有PDB精确配对、Debug核心编译参数一致，输入与draw/绑定/变体形状计数全部一致。M1是0737b9e2+dirty patch源码复原，使用当前工具链/只读依赖，不是原冻结binary；M1 FSR=0/current=1的固有功能宏差异已记录，所有采样无FSR profiler pass。主树三个cpp实时hash均与封存before一致，恢复后的默认build-debug已通过。
相对复原M1的插桩均值增量：DynamicMotion总+2.514157ms=alloc+0.367724、geometry+0.539330、setup+0.005763、material+0.510165、append+0.208175、outside+0.882999；PickBuffer总+2.016117ms=+0.248025/+0.520274/+0.000305/+0.823381/+0.247251/+0.176880。嵌套IsReady仅+0.110707/+0.103228ms，version capture无明确变化；112-byte binding与72-byte BufferDataVersion在M1已存在。DynamicMotion外部FindPass/variant合计约+0.696436ms，主体与有效输入未改，当前不宣称已证明cache miss或指令布局根因。原始/复算见matched-capture-manifest.json、matched-analysis.json、phase-verification.json。
匹配VS补充定位完成：首轮驱动误用profile-capture 900超过Profiler缓存上限，初始化前参数拒绝，无采样，已保留vs-capture-manifest-rejected-01.json；改用支持900帧的submission入口后，vs-captures-02两侧各30秒/100Hz、900完成样本、正常退出0、环境/输入/插件恢复通过。精确私有PDB及加载字节匹配，样本6142/6190，timestamp+TID栈覆盖98.14%/99.53%，lost_events均0。CPU/GPU窗口已明确归还两个并行聊天。
VS确认当前CommandDraw构造新增shared_ptr<GPUBuffer>/_Ptr_base初始化；geometry native owner vector新增78个inclusive样本（71含Debug iterator、28含critical-section）。FindPass/variant两侧均已有堆/迭代器成本；材质ready子调用样本3→31、refresh0→9，Profiler Start/End65→143。分类嵌套且帧率不同，不换算成精确净毫秒或把共有锁全部算新成本。最终RESULT.md/final-verification.json为PASS_BOUNDED_DIAGNOSIS，完整机制仍PARTIAL：材质未细分余项+0.333963/+0.692471ms及未改查找/variant增量未做因果隔离。生产无新优化，轻量封包/合批暂缓，M3整体仍PARTIAL；下一轮可用录制并发负对照或CSwitch/ReadyThread验证共享锁影响，不能提前宣称成立。

2026-12-07 当前P2：用户要求继续归因回归，见m3-regression-attribution.md。三个生产cpp已按hash恢复，默认恢复构建通过；完整同DLL六轮cache off/on诊断通过。DynamicMotion命中7992/8000、PickBuffer7994/8004，无冲突/版本失效/不可缓存回退。几何段均节约约0.87–0.88ms，append/commit段约增加0.12–0.13ms（含插桩）；正式P1结论不变。首轮误把额外2个Pick几何draw排除导致计数门禁拒收，旧队列保留，第二完整队列有效。
完整旧M1源码核对纠正一项早期假设：CurrentBufferDataVersion捕获和112-byte binding条目在M1已经存在，新增仅persistent标志汇总；不把getter/初始化gross成本当新增。当前已在codex/m3-attribution-m1隔离工作区按0737b9e2及dirty补丁复原并校验30份source hash，准备相同边界的旧/新阶段对照；不是原冻结binary的重放，也不以c1d7e972代替M1源。生产保持P1快照缓存，轻量封包/合批暂缓。M3仍PARTIAL。

2026-12-07 最新授权：将快照缓存移入生产，轻量封包暂缓，draw数量与原有安全语义不变，集中构建后对PickBuffer/DynamicMotion A/B。
P1实现与限定验收已完成，见m3-geometry-snapshot-cache.md；before源码/dirty/Debug Editor+Engine封存于GeometrySnapshotCache_20261207_01。
固定256+256槽借用缓存，仅从已commit packet借用Ref；Clear/TakeCommands/析构epoch失效。专用token覆盖CPU内容/count、stream/layout、native重建、IB resize；GPU stream返回0完整捕获。
Debug Editor/Player/RhiValidation及生命周期/worker smoke构建Exit0；两CPU smoke Exit0（含200重启），GEOMETRY-VERSIONS normal/GBV均PASS/errors0/完整callback，新缓存安全和原生版本光栅oracle通过。首轮测试void*字节断言编译错误修正后重建，原失败日志保留。
真实同条件A/B/B/A/A/B、180warmup/300完成帧、六进程1800帧复算通过。PickBuffer P50 7.9260→7.2310ms（-8.77%，IMPROVEMENT），DynamicMotion 20.39475→20.0360ms（-1.76%，NO_CLEAR_CHANGE），整帧间隔74.60315→73.6311ms（-1.30%，NO_CLEAR_CHANGE）。区间/最大重复范围/5%门槛保持不变，未剔除慢帧。
scene_draw_count8064、draw_count值域8155/8157均两侧一致；4003实体、SceneView768x384、async/jobs1、VSync0、PSO miss/skip0、输入/scene/layout哈希一致，全部环境门禁通过。封存Engine before2e8fab61、after83de46b1，完整身份/原CSV见acceptance-manifest.json/comparison.json/RESULT.md。共享插件已恢复，两并行任务CPU/GPU窗口已明确归还；主树保留快照缓存，CommandDraw/业务Pass循环不改，轻量封包暂缓。结果为Debug Profiler ON局部诊断，不是Release/GPU吞吐；M3仍PARTIAL，M4未开始。

2026-12-07 用户先授权快照复用与普通draw封包轻量化，随后明确先做最小测试、再决定生产迁入。当前阶段收窄为test-only P0，见m3-draw-capture-prototype.md。生产Engine/Editor源码hash和原dirty已封存于DrawCapturePrototype_20261207_01；只增加opt-in原型测试入口。四组相同4000条CPU命令（原路径/缓存/轻量/组合），相同预分配payload槽，显式test mutation token，真实VB/IB快照owner与COW检查；不含生产pool获取/材质、GPU绘制或Editor整帧收益。合批不动，生产迁入未开始。

2026-12-07 P0原型实验完成：Debug RhiValidation构建通过；独立DRAW-CAPTURE-PROTOTYPE三normal+一GBV均PASS/errors0/完整callback，环境告警0。三进程各31轮，64几何/4000draw原路径1.3786ms、仅缓存0.7377ms（-46.49%，明确改善）、仅轻量1.3437ms（-2.53%，NO_CLEAR_CHANGE）、组合0.6919ms（-49.81%）。1/8几何仅缓存的重复范围较大，按原5%+区间/范围规则均NO_CLEAR_CHANGE，8几何组合明确改善；保留所有数据。独立构造/析构0.1819→0.1396ms（节省0.0423ms），组合相对缓存再省0.0458ms；普通封包320→224bytes但payload槽未变，不能声明池内存减少。缓存每recorder65544bytes，生产完整失效/后端类型解码尚未接入。pilot第二进程有外部link/CPU，原整组拒收；有效证据为standalone-run-manifest.json/comparison.json/RESULT.md。相关8份生产源码hash未变；按最新要求停在测试阶段，建议优先快照复用、轻量封包暂缓。P0通过范围仅CPU原型安全/局部结果，不等于真实Pass/整帧或M3整体放行。

2026-12-07 追问其他几何Pass：离线复算同组六轮，GBuffer主线程P50 2.11540→2.23845ms（+0.12305ms、+5.82%），并非零增长。三轮阶段计数均显示每完成帧GBuffer64次DrawSceneMesh、DynamicMotion/PickBuffer各4000次；GBuffer经EmitQueuedDraws把4000 primitives合为64个instanced batches，后两者逐对象提交instance_count=1。M1/current既有RPC的batch/instanced primitive计数也同为64/4000。该夹具light关闭cast shadow，ShadowCastPass没有mesh提交；StaticMotion为全屏绘制。因此其他Pass不是等量4000次封包的对照，新增逐draw成本的绝对量会不同。证据`PassRemainder_20261207_01/geometry-pass-comparison.json`及RESULT追问节；无新构建/采样/生产代码修改，仍不把当前构造/快照总成本当作各自净增量。

2026-12-07 本轮最终诊断记录：`PassRemainder_20261207_01/RESULT.md`、`final-verification.json`。六轮数据最终按预先规定的300个完成帧180–479对齐，DynamicMotion 17.06135→20.21925ms（+3.15790），PickBuffer 4.94580→7.86075ms（+2.91495）；原301 raw归约保留，结论相同。独立重读原CSV并用标准median复核全部六轮PASS。
真实场景阶段计时另用封存诊断DLL做streaming/defer/streaming三轮900完成快照，全部Exit0、workload检查PASS、环境门禁告警0。每Pass每帧4000 DrawSceneMesh；geometry捕获总成本约1.38–1.48ms，packet获取/typed构造/UnsubmittedCommand构造约1.68–2.04ms，material约4.15–4.46ms（均含插桩开销，不是各项新旧净增量）。Persistent upload calls/entries/owner refs全部0，Pool get/submit/release各约0.002–0.031ms。defer对DynamicMotion仅-0.1615ms、NO_CLEAR_CHANGE；PickBuffer约-0.4368ms，说明消费时机只解释较小一部分。
定位到M1之后共有安全封包/geometry快照路径变重：c1d7e972已加入绑定快照与UnsubmittedCommand，当前业务循环/impl与M3入口相同不代表与M1相同。匹配Develop PDB的CommandDraw 176→320是布局事实，不能仅凭sizeof把全部3ms分账；旧版各内部阶段尚未单独插桩，当前总成本不能当作全部新增净成本。下一步优化应落在重复geometry验证及direct draw封包构造，保留版本/owner/fence，不从业务pass循环猜测。
临时两cpp已按SHA精确恢复，实时字节复核PASS；临时默认Debug构建及恢复后的默认Debug构建均Exit0。诊断DLL/PDB/源码候选封存，后续native从冻结程序完成，主树无本轮新增生产渲染优化。两项并行任务CPU/GPU窗口均已明确归还，插件隔离恢复。原Develop VS污染对照仍拒收，本轮不宣称有效Develop新旧CPU成本比、Release吞吐、GPU或视觉验收；M3整体仍PARTIAL，M4未开始。

2026-12-07 本轮完整交错Debug profile-block对照已完成：冻结M1/current各三独立进程，A/B/B/A/A/B、180warmup/300完成快照，共1800快照；原场景/输入/分辨率/draw条件相同，全部Exit0、PSO miss/skip0、前台观察0。证据`PassRemainder_20261207_01/paired-clean-manifest.json`、`paired-clean-analysis.json`，有效目录`paired-blocks-clean-04`。主线程DynamicMotion P50 17.0599→20.2191ms（+3.1592ms，重复最大range0.2465ms），PickBuffer 4.9456→7.8604ms（+2.9148ms，range0.1679ms），剩余增量稳定复现；整帧诊断P50 62.8843→74.1739ms。以上为Profiler ON的Debug诊断，不是Develop/Release吞吐验收或纯M3净成本。
用户授权向VFX聊天协调独占CPU/GPU时段，并自行退出Token Monitor、暂停OneDrive同步。初次全局CPU监视将未归属内核时间直接计为外部干扰，口径过强；三组拒收与独立归因启动全部保留、不回收单边样本。最终同一门禁：启动前原CPU idle≤10%门禁，全程拒绝并行编译/其他Editor及连续3次可观察外部进程CPU>10%；全局/未归属CPU仍完整记录，不能宣称整机绝对无背景负载。旧版裸Pass名与新版Frame-prefixed名字按同一主线程scope规范化，原CSV不改。六轮结束后已归还VFX时段。下一步临时逐draw阶段计时（哈希保护恢复原源码），不修改owner/fence行为；M3仍PARTIAL，M4未开始。

2026-12-07 Pass剩余增量继续排查：用户选择等待另一项VFX任务结束，期间不构建/采样、不关闭其他任务。复核发现`PassFrontEndDiagnosis_20261207_01`新旧Develop VS对照的旧侧同时存在大量cl.exe（全进程74675 samples、目标4396，当前侧12738/5869），这组耗时/CPU成本对照拒收；匹配PDB和原始trace保留。三轮defer-until-seal负对照的第三轮与VFX构建重叠，整组不作调度净成本结论。证据`PassRemainder_20261207_01/ENVIRONMENT_REVIEW.md`。重新采样将全程检测并行编译/其他Editor，不能只在启动前检查CPU idle。
匹配Develop PDB核实CommandDraw 176→320 bytes、CommandPayload 5184→5360、MaterialDrawState 72→80；下层确有变化，但布局本身不证明毫秒级耗时份额。下一步在独占窗口完成冻结Debug的交错profile-block对照，再决定逐draw内部计时。M3仍PARTIAL，M4未开始。

2026-12-07 本轮 ResourceMgr 扫描修复已完成限定验收，开始后续 Pass 原因排查。默认Debug及五个相关target构建Exit0；Catalog/Registry/加载/Residency四CPU回归Exit0，Residency193 checks，含256次稳定tick无扫描、worker最后pin释放、Ready/Reloading切换与到期观察。真实native 20轮PASS，GBV完整callback报告110frames/errors0/warnings313；首轮漏传夹具路径导致失败保留在gpu-residency，最终gpu-residency-final使用原M4驱动/封存fixture重跑。
实际Debug Profiler ON同原场景，Resources P50：4K1.8879→0.0277ms、Empty1.7041→0.0202ms（独立诊断cohort，不作整帧吞吐声明）；DynamicMotion/PickBuffer仍19.9529/7.7658ms。证据ResourceResidency_20261207_01；Debug Engine9757d977。未动Pass实现、CPU reader join或GPU fence；payload预算启用路径仍完整测量/收集。M3整体仍PARTIAL、M4未开始。接下来同配置Develop新VS与现有defer-until-seal负对照定位共享逐draw路径及调度影响。

2026-12-07 本轮授权：先修复 ResourceMgr::Tick 自动维护的逐帧全量扫描，保留原驻留/驱逐语义，再排查 PickBuffer/DynamicMotion 增量。当前完成实现，构建/验收进行中，未标PASS。ResourceResidency_20261207_01 保存修改前源码与冻结二进制索引。
实现为 Registry residency epoch（零/非零需求切换与状态/publication变化）+ Catalog revision + 最早unused观察时间；无变化、无deadline、无payload预算时跳过全量扫描。最后pin可从worker/Registry销毁后释放，epoch控制块使用独立标准堆ownership。dirty直接事务通过已有RefreshDirtyResidency失效观察，加载状态切换也失效；显式EvictUnused及payload预算启用时保留原完整pressure/eviction路径。原CPU reader join和GPU fence无改动。
新增回归覆盖连续128 tick/nonzero pin copies不扫描、worker最后pin释放次tick观察、Reloading/取消、无新变化时grace到期驱逐；既有dirty/edit/inflight/预算/回调reacquire/cascade/remount/shutdown继续作为门禁。验收后才能给性能结论，后续pass目前未修改。

2026-12-07 最新：用户授权采用 UI 方式直接修复，**Gizmo 动态几何复用已实现并完成限定验收；M3 整体仍 PARTIAL，M4 NOT STARTED**。
证据 `F:/AiluEngine/TestArtifacts/GizmoDynamicGeometry_20261207_01/RESULT.md`。dynamic VB 默认开启 bindless SRV，原地 SetData 要求关闭该开关且无 SRV index，因此旧 Gizmo 即使 backing 独占也必定走慢路径；此前 owner 是唯一待查原因的假设已被源码纠正。
关闭几何 vertex SRV 后按活动 FrameResource 槽保留缓冲，以 RenderPassContext frame id 重置帧内游标，每次 Submit 单独一组，纹理四边形惰性创建；不修改通用 SetData、GPU fence 或 owner/COW 规则。
默认 Debug、Develop Editor、Debug RhiValidation 构建 Exit0；GEOMETRY-VERSIONS normal/GBV 与 BUFFER-DYNAMIC PASS/errors0；新增世界线/屏幕线/纹理四边形同帧两次 Submit 的 wrapper/native/原始顶点字节隔离 normal/GBV PASS。
Develop 旧 c0d8d5d8 与新 439df55f，180warmup/300samples、三负载各三重复/两侧交错18进程5400帧，独立原始 CSV 复算 PASS。4K P50 27.5233→19.6768ms（-28.51%）和 Empty 3.9623→1.3448ms（-66.06%）明确改善；16K 65.1323→62.3056ms（-4.34%）不超过重复噪声，NO_CLEAR_CHANGE。全部慢帧保留，16K 一次 CPU idle 拒收后按原阈值重试。
真实资源 inventory 三时点：12 个 line VB allocation/native ID 全稳定；三个活动 screen VB 的内容版本递增，其余无 queued line。旧 screen allocation ID 持续更换。两侧各三连续帧 GizmoPass capture，屏幕轴颜色掩码相同，整图 max_abs=2/255、RMS≤0.05693，落在各自时序 baseline 内（max2、RMS≤0.05755）；代表图人工检查，PASS_WITH_TEMPORAL_BASELINE。世界线/纹理四边形只有 native 字节检查，无新增视觉认证。
以上修复前/后是本轮独立 cohort；先前同日 M1 P50 17.7970/1.5479/59.8526ms 仅作参照，不能混池或据此放行全部 M3。未重采修复后 VS/CSwitch、Release 或 GPU hardware timing；精确等待份额仍未测量。插件 manifest 已恢复，未推进 M4。

2026-12-07 Profile Block 补充：用户要求查看耗时点，使用已构建修复后 Debug Engine5daa18cc、Editordd97035d 冻结程序，三原场景各180warmup/300完成快照（总900），内置Profiler ON；全部退出0/error0/PSO miss或skip0/前台观察0，插件原字节/mtime/SHA恢复。原始block每场景301 frame IDs含边界/drain，单独诊断，不混入Develop矩阵。
证据 `F:/AiluEngine/TestArtifacts/GizmoProfileBlocks_20261207_01/RESULT.md` / `block-analysis.json`。4K Main P50：DynamicMotion20.2954ms、PickBuffer7.7833ms、Scenes17.9807ms、BuildPrimitives10.9681ms；Gizmo0.1462ms（修复前12月6日Debug参考19.5990ms）。DynamicMotion/PickBuffer的native RecordGroup在worker，301个frontend span内无同Main instrumented native区间；仍缺内部函数/wait细分，不能把所有scope视为活跃CPU。
16K Main：Scenes77.2499ms（含Transform累计39.0555）、BuildPrimitives49.1988ms、Cull7.2360ms、Gizmo0.1432ms；即使0 visible仍先做全量renderable提取。Resources三场景1.579..1.888ms，入口ResourceMgr::Tick尚无子block归因。各父子/跨线程scope不可相加。当前Develop编译时Profiler OFF，只有上一轮轻量阶段数据，不声称已有Develop完整block或用Debug值解释精确Develop份额。本轮未改生产源码/未重新编译；M3 PARTIAL、M4未开始。

前序诊断记录（保留）：

2026-12-07 固定成本/Pass增量追查：只读源码/history及既有VS raw events复核，证据 `F:/AiluEngine/TestArtifacts/M3RemainingCost_20261207_01/RESULT.md`。Tick固定开销落到资产系统M4提交7d07a01c新增的每帧TrimResidency(false)：QueryResident全量枚举/排序，逐owner多次Catalog Find值拷贝、dirty/pin/state检查；budget/grace early-return在这些工作之后，10秒为驱逐grace而非扫描周期。既有Develop当前4500个CPU样本中Tick51/Trim51，Debug当前Tick64/Trim64；分别采到resident排序/AssetRecord副本，未以样本数换算墙钟或宣称绝无等待。M1 Develop Tick零采样不是零耗时。
相同4K Debug Main pass P50，M1→Gizmo修复前→当前：DynamicMotion17.4345→20.1019→20.2954ms，PickBuffer5.2104→7.7554→7.7833ms；M1到当前+16.41%/+49.38%，Gizmo修复前后基本不变。baseline跨M1/M2/M3与同期资产改动，不独归渲染M3。源码区域SHA确认当前与渲染M3入口c1d7e972的DynamicMotion业务pass、PickBuffer mesh循环和DrawSceneMesh impl完全一致；共享下层/缓存/调度贡献仍需隔离，不宣称纯业务循环新增。未修改生产代码/重新采样/编译，M3 PARTIAL、M4未开始。

2026-12-07 用户指定的 **Develop基线对照与VS CPU诊断完成：性能REGRESSION，M3性能未放行，M4 NOT STARTED**。
证据 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_Develop_VS_20261207_01/RESULT.md` / `combined-manifest.json` / `diagnosis-summary.json`。旧M1 Editor09d9c9dd、Engine09cc2b4c；当前Develop Editorcb40f5af、Enginec0d8d5d8。当前Editor target构建Exit0，Engine /Od、Editor /O1、release CRT、Profiler OFF，与旧Develop编译器/SDK/开关一致；未修改性能实现，tracked源码diff构建前后相同。
有效三重复×两侧×三负载、180warmup/300samples，共18进程5400帧，独立CSV重算PASS。P50：4K17.7970→28.4977ms（+60.13%）、Empty1.5479→4.4402ms（+186.85%）、16K59.8526→68.7503ms（+14.87%），均超过重复range和5%阈值；4K/Empty P95也退化，16K P95仍NO_CLEAR_CHANGE。12月3日原Develop 4K17.336/Empty1.261/16K52.827ms单列参照，不与今天数据混池。
两侧4K各30秒VS CPU Usage、3000完整快照、退出0/error0/PSO miss/skip0/前台观察0；实际10ms采样、lost events/buffers0。Engine/Editor均验证Windows EXACT_SYMBOLS私有PDB（SymPdb=3、GUID/DBI age匹配、无强制修改）；原始timestamp+TID校正栈5731/5760、4474/4500。平均活跃CPU1.783→1.377核；它受帧率下降影响，不单独证明等待原因。
真实差异：当前Gizmo::Submit→VertexBuffer::SetData→GpuResource::ApplySync→D3DContext::CreateResourceSync存在native backing创建/驱动分配与Immediate/descriptor清理；SetData72个inclusive样本、旧0（零采样不等于零耗时）。Gizmo VB本来已是dynamic；具体存活owner/快路径失败原因尚未实测。native record sum8.5611→10.6615ms、lists11→28、submits3→7，首提交7.0159→0.2817ms提前仍未带来整帧收益。ECS哈希、Material capture是共有热点；Develop不复现Debug STL锁主热点，不能沿用其归因。CPU Usage无CSwitch/ReadyThread，精确wait链/各因素净份额仍未证明。
环境纠正：LastWar于00:44:07启动，影响原16K末两轮和首份旧Develop VS；当前VS首次被CPUidle三次拒绝，未启动。用户退出后完整六进程16K及两份VS重采，原数据全保留、整组替换，不筛有利子集。最终以combined-manifest为准；两份最终ETL无LastWar，插件manifest原字节/mtime/SHA已恢复。Release收益/GPU硬件时间/本Develop完整RHI或视觉验收不在本轮范围。

以下保留2026-12-06及更早记录，不能替代上述Develop证据：

2026-12-06 历史版本对照完成：**性能REGRESSION，用户观察到的整体版本退化已证实**。M3内部开关A/B的NO_CLEAR_CHANGE不代表相对旧程序没有退化；M3性能未放行，M4 NOT STARTED。
已找到 `StreamingRenderSubmission_20261203_cpu_debug_03` 的M1冻结程序（Editor8aca3d1e、Engine dbe31cd3）及原始三重复CSV。旧程序SHA与原记录相符、无重编/二进制修改；当前为f6d513b6/c3eced66。该M1是M2/M3前基线，不是整个计划开始前的未修改版本。
发现并更正上一轮脚本场景误选：`editor.idle` 实际为Baseline3D（12 entities/19 scene draws），并非历史EmptyEditor（2 entities/0 scene draws）。上一轮同scene内部A/B仍可复查，但EmptyEditor称呼及历史空场景结论撤回；原报告备份/更正说明保留在AB目录，原CSV不改。
本轮目录 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_Historical_20261206_01/`；用原M1场景、Engine/Editor输入、Dock共同约束两版程序，同机old/current/current/old/old/current，各180warmup/300samples，共18进程5400完整样本。共同资源为冻结M1 Engine/Res与Engine/Inc，仅补入当前启动必需的两份VFX shader；测试scene无VFX组件。历史目录未改，试验shader ABI头无源码差异。全部退出0、无runtime error、PSO miss/skip0、前台观察0，旧/新两侧scene/config/Dock hash及实际draw/entity/尺寸一致。
低扰动P50（三重复分位数的中位数）：4K **64.3838→94.4111ms（+46.64%）**，EmptyEditor **6.6058→12.0279ms（+82.08%）**，16K preparation **140.9821→159.3025ms（+12.99%）**。三组P50均超过重复区间/噪声及5%阈值；4K/Empty P95也退化，16K P95 163.8872→179.0889ms仍NO_CLEAR_CHANGE。不是混用Debug/Develop或筛选有利样本；旧原始2700帧也已独立重算。
旧程序首次试跑因当前Blender插件ABI加载Windows127拒收，原证据保留；GPU独占且无其他Editor条件下临时关闭两侧autoload，finally恢复原manifest字节/时间并校验，未更换DLL。两阶段结束均restored=true，原始SHA `5e75c5dfa9e57a30016569927f1d5971f8ae146444a0c79b8cf32cf7d1511204`。本cohort明确为无插件版本对照，不与旧plugin-enabled数据混池。
六份独立block诊断各300完成快照、全部正常退出，raw边界/drain帧保留。4K Main RenderGraph::Execute **26.1948→53.132ms**，Application::Render44.5154→73.086ms，Application::Scenes17.7798→18.3816ms。Empty RG1.296→6.157ms；16K RG1.4164→7.3051ms、BuildPrimitives42.1315→47.9369ms。主要新增包含耗时在前端执行/等待窗口，不是把submit CPU约1ms增加解释成整帧约30ms回退。
时间线阶段交集：4K异线程RecordCommandBatch与Main Application::Scenes重叠中位15.7334→0ms（旧301/301、新0/301）。这只是含wait/help的阶段交集，不是有效CPU busy或可直接相加的净损失；结合旧M1在Seal后录制、当前Gizmo更新可强制排空前缀的源码，支持原有跨帧重叠被即时边界削弱的判断。确切函数Self CPU/因果份额尚未测量，不能把全部回退唯一归因M3。
准备失败与更正保留：首次插件ABI错误、当前包缺旧资源中VFX shader、共同副本漏拷Engine/Inc导致DXC失败/跳绘（该进程已停止、日志保留，后续加入错误即停watchdog）均不计性能PASS。最终有效数据只在`runs-frozen/`，`comparison.json`/`RESULT.md`为索引；初始保护脚本把空进程JSON null当非空的分析错误也保留。

2026-12-06：用户已恢复一次 A/B 性能诊断，先前性能延期在本轮诊断范围内解除。18进程/5400完整样本的 Debug A/B 已完成，三种负载均无明确整帧变化；不自动推进 M4 或视为 Release 性能认证。
目录 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_AB_20261206_01/`；HEAD `058eebf9`，既有dirty保留。新增默认关闭的进程级 `AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL=1` 控制普通异步消费等待Seal；ordered Pause及满容量排空仍可推进前缀。A/B用同一Engine/Editor，保持同一scheduler、async与Jobs，避免混入M1/M2版本差异。
相关Debug targets构建Exit0；Engine SHA256 `c3eced66bf1e7421d6ba9ecfe7457dd5b73bc8e229ef28a9fc07842ca5781bf7`。A/B两模式CPU Worker回归、两模式各8项真实offscreen/readback全部PASS；这不是将旧9d4c76b7的全部RHI/GBV结果迁移到新hash。
每场景A/B/B/A/A/B六独立进程、180warmup/300samples，关闭D3D debug、PIX/RDC、Tracy连接与重型Profiler，固定fixture/GUID、相机、Dock、分辨率与隐藏窗口条件；沿用CPU idle/GPU mutex门禁。全部样本连续、退出0、前台占用观察0、PSO miss/skip0。一次idle第4轮在启动前被CPU门禁拒绝，原观测保留，恢复到相同阈值后仅继续未启动项。
三次独立运行分位数的中位数（不合并样本）：4k P50 A93.9115/B93.7900ms（-0.13%）、P95 98.3798/104.0513ms；Baseline3D（原误标idle）P50 13.5181/13.0430ms（-3.51%）、P95 14.5535/14.3274ms；16k preparation P50 160.5421/160.8901ms（+0.22%）、P95 181.5454/181.3087ms。按既有比较器的区间分离、delta大于重复range及P50 5%/P95/P99 10%规则，三组内部开关均NO_CLEAR_CHANGE。4k B末轮P95=121.47753ms保留，不筛慢帧；这不替代顶部M1整版退化结论。
4k首提交中位33.6157→0.63645ms，说明开始时机生效；但recording work sum34.8401→34.801ms无明确下降，record batches5→19、native lists11→36、submits4→8、submit CPU1.4741→2.5127ms，存在明确碎化/提交开销。较早的首提交不能代替整帧收益。
独立诊断blocks与性能矩阵分开采集：4k GizmoPass包含时间A22.4299/B18.912ms，批量提交作用域1.941/4.538ms，DynamicMotion/PickBuffer仍为主要frontend/native工作；源码Gizmo动态VB更新的非独占路径经PrepareLegacyMutation执行Flush。包含时间有嵌套和等待，不相加推导整帧，也不是VS函数Self CPU采样。16k诊断与最终建议见本轮报告。
三份独立诊断各300完成快照并正常退出；16k B Application::Scenes约77.9778ms、RenderPrepare.Scene51.833ms（内含BuildPrimitives47.876ms），Worker WaitForMain79.9407ms/WaitForCommand64.333ms，主要CPU侧更新/准备成本不在可提前消费的现有命令窗口内。报告建议先验证Gizmo慢路径排空边界、批次碎化，再单独处理Scene/primitive CPU热点；本轮未实施优化。
静态边界检查当前FAIL两处：Shader.cpp:11、RayTracingShader.cpp:9的D3DShaderCompiler.h include未登记；已核对HEAD包含同样内容，非本轮修改，不顺手修复。19命令coverage与本轮diff-check PASS。Profiler原始CSV带尾部drain frame（4k为301个frame_index，完成快照300）；保留全部行，最初按300断言的分析失败日志也保留，复用原捕获重算。

以下为2026-12-05验收记录；本轮诊断完成后以最新结果与限制为准。

2026-12-05：本轮修复与功能/正确性验收完成。M3 总状态 **PARTIAL：功能/正确性 PASS，正式性能 A/B USER-DEFERRED**；M4 NOT STARTED。
证据目录 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_M3_20261205_fix01/`；`acceptance-summary.json` / `RESULT.md` 提供逐项索引，修复前工作区 diff 与目标文件保留在 `workspace-before.diff` / `before/`。

三项审查问题已修复：显式 SetMultiThreadRendering(false) 同步等待 sealed generation 或取消未 Seal 帧并 join；配置变更使用 RequestMultiThreadRendering 延迟应用；Pause 内 Flush 不消费作用域内后入队命令；单线程 admission 满额时在锁外排空合法前缀。
运行中另修复 Stop 后拒绝同步 producer、旧 failure 阻断同步恢复：join/drain 后恢复 admission，显式 Stop 确认旧 failure，但不推进未完成 generation。背压 fixture 原先错误要求后续 Job 不录制，已改为禁止越过阻塞前缀提交，保留并行录制契约。

最终 Engine SHA256 `9d4c76b7648c09b5f3b9d89435609d33996c1e6b73b8082571de48c2f8c92d39`。`build-debug-final.json` Exit0；六个测试目标构建 PASS，cpu04 五项 PASS，restart-final 含 200 轮及 sealed stop/unsealed cancel/config request 断言 PASS。静态检查 RHI headers errors=0、19 类命令覆盖 PASS。
14 组真实 RHI 全 PASS（包含 streaming/flush normal+GBV、geometry GBV），完整 Debug 消息证据、errors=0。CMD-STREAMING 真实 fence：A69/B70 先于 terminal71；下一帧 prelude73、Immediate75、Pause 后 deferred76，读回全部正确。GPU-gate 延迟完成及 128 native-list 容量拒绝/等待通过。
实际 Editor 冻结 4k scene 三配置各连续 300 样本（frame180～479），每帧8064 draws / 4003 entities、SceneView768×384、PSO skip0。异步有效同帧重叠300/300、中位38.6452ms；同步负对照0；Jobs-off异步300/300。保留 raw Tracy、Profiler CSV、真实 GPU capture/replay 与 PIX timing。此为重叠/协议证据，不是性能收益或正式 A/B。
实际 Dock create/resize/close 后继续渲染并正常退出；24 项 offscreen、四种 production ShaderUpdate queue 红→蓝、Dark/Light UI-only 各90帧与原生1040×680图像全部 PASS。PIX 双窗口与实际 Editor GPU replay Exit0。

证据边界：一次全新 reload fixture 在 Begin/测试报告前启动超时，根因未确定，原日志保留；预热隔离 fixture 四配置随后通过，不声称冷启动稳定性已通过。PIX timing GUI 显示摘要后发生查看器 NullReferenceException；CLI 不支持 timing replay，保留原错误。只读原 timing 数据库得到目标 Direct queue 372 个 execution、5040.9734ms 窗口、执行区间覆盖1.48178%、最大 gap157.6776ms；这不是物理 GPU 利用率。ETW lost events/buffers=0，但 DroppedData Type3=8503 语义未确定，完整逐 draw GPU occupancy 未证明。
UI-only 图像人工可读，fixture 的空 Launcher.json 产生预期 recent-data 警告；仅验收生命周期/渲染，不扩大为 Launcher 完整输入、全部 Editor 交互或可选 SDK/独立 Player 运行验收。历史性能延期不由本轮功能授权自动解除。
失败历史：初轮 CPU 两项生产缺陷及一项 fixture 断言已定位修复并复测；build-fix-04 因本轮测试占用 DLL 导致 post-build copy 失败，已在测试退出后以 build-debug-final 独占重跑 PASS；初次 offscreen 因 fixture scene 不存在失败，修正 fixture 后24项通过。全部原失败保留，不计 PASS。

以下保留 2026-12-04 构建与验收历史：

M2 PASSED；M3 源码实现已集中合入主干工作区（未提交）。用户最新要求修复后编译：已修复 profiling 取值，并执行 `cmake --build --preset build-debug`，Exit0。测试与验收继续 NOT RUN / USER-DEFERRED；M3 尚未通过验收。
修复：`Engine/Src/Render/RenderGraph/RenderGraph.cpp:1170` 的 frontend pass profiling 标记改取 `data._frame._frame_index`（RenderPassContext），不再误用 GraphicsContext。最新构建日志 `build-debug-incremental-02.log`，机器结果 `build-debug-incremental-02.json`（TestsRun=false / AcceptanceRun=false）；此前 C2039/C7595 失败保留在 incremental-01，已被本轮成功构建覆盖。
隔离 worktree 基线 `c1d7e972`；准备合入时发现主干新增 VFX 提交，已将 runtime-lifecycle.md、EditorMain.cpp、RenderPipeline.cpp 三方合并到 `974fa4a2`，无文本冲突，保留 VFX 内容及原有无关 dirty changes。
M3 证据目录：`F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M3_20261204_01\`，`integration-manifest.json` 记录 31 个合入文件及 SHA256，main-before 保留原文件，baseline-binaries 保留旧二进制。
用户暂停指令到达前已尝试一次 `cmake --build --preset build-debug`，Exit1：Engine target 的 Application.cpp 等对象报 C1085 / No space left on device（F 盘）；无成功 M3 二进制。收到指令后不重试、不清理其他任务产物、不运行测试。
源码静态检查：RHI public headers errors=0、19 类命令包覆盖 PASS、git diff --check PASS。M3-01～06、CPU/RHI/GBV、Editor、Tracy/PIX 及图像验证均 NOT RUN。run_core_tests.py 已准备但未执行。
以下为 M2 历史证据：`F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_acceptance_20261204_01\`，`acceptance-summary.json` 含逐项 AC 索引及各 cohort hash。
M2 Engine SHA256 `b572133f029c22f67a62d3cc2b998dad769fb6a1a8250dec32516ed4adde48d0`；Editor `65ddc599d518d9c5db8bd2c084db0eda5ece9de88fdd4700439b0c7b27defc56`。
集中 Debug 与隐藏定位修复增量构建均 Exit0。CMD-FLUSH normal/GBV 验证真实 DX12 blocked-prefix、后到 ingress、无 GPU wait/无提前 EndFrame、真实 readback 与失败取消；末轮同样 PASS。
production Shader reload queue 四种 async/sync × Jobs 配置红→蓝/CDB 全 PASS；最终 DLL 再复测 async PASS。原直接 Compile 用例2项、Offscreen*两模式各8项亦 PASS。
1000-visible、seed17 场景 async/sync/jobs-off 与 M1 控制组场景区域逐像素一致，scene_draw_count 均2001；总 DrawCommandCount 含 UI 绘制，不作为场景等价判据。
最终真实多窗口完成创建、主窗960/1088/1280宽 resize、副窗512×320 resize、关闭后继续抓帧及 worker停启；CDB cpp/AV/D3D12 errors0，Editor/debugger Exit0、无强制清理。关闭后场景 RMS0.042/max_abs2。
最终双主题 UI-only Launcher 各90帧生命周期/原生 backbuffer 抓帧 PASS。按用户最新要求，前台窗口诊断 USER-SKIPPED，仅保留隐藏运行保护。
首次多窗口因 SetPosition 强制显示和30s CDB退出上限而拒收，原失败保留；hidden标志传播/隐藏定位已修。复测正常退出约50.7s，45s dump显示CRT/STL静态析构，不在GPU fence等待。
末轮 RHI RESIZE-CHURN 冷资产导入超240s、未进入用例断言，保留为启动超时、不计 PASS。初轮同case已 PASS；最终DLL通过预热隔离 Library 的既有 Editor OffscreenResize 及上述实际多窗口resize/capture复测。
inplace01 的 CPU5/GPU10、双主题/Popup/CDB120 有效结果继续保留；其冻结的几何/owner/FrameResource/UI源码与当前一致，最终仅新增 WinWindow 隐藏定位变化；不把旧 cohort 写成最终 DLL 全量重跑。
原冻结 workload 精确89→12与性能 A/B仍未重现，性能 USER-DEFERRED。DXR受设备限制、关闭的OIDN/Streamline和未触发的FSR专属业务运行标N/A；通用native callback/实际fence owner静态审计已完成。

### UPLOAD / UI job 实现摘要

容量内、无 GPU-stream/bindless 别名的动态映射 VB/IB，在当前 backing 无外部快照/native 读者时直接更新现有映射及 CPU shadow。
常态检查为既有 metadata 锁、缓存类型/容量与共享 owner 引用计数；不轮询 fence、扫描队列、分配 vector 或重建 native。冲突时 Main 保留 COW 慢路径，job 明确拒绝。
UI Record 的独立 job 已恢复，WaitHandle::Get 传播失败，局部清理在异常时 join/清 packet/归池。Cache quad 改按 frame slot 复用，popup block 在 Prepare 预建。
新回归区分未提交 CPU packet 和已提交 GPU-inflight owner，另覆盖退休后再次原地写；四场景 normal/GBV 均通过真实像素读回。CheckRhiPublicHeaders 默认静态检查、19命令 coverage 和修改文件 diff-check PASS。

### 先前 UI 异常定位（历史 cohort）

2026-12-04 本机续跑：仅保留 M0/M1 外部产物，历史 M2 目录与冻结 CPU fixture 未找到；旧 DLL 为 ff03cf2b，不能引用历史最终 hash 作为本机已验收证据。
此前定位目录 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261204_resume01\`；不覆盖最新 acceptance01 的后续验收结果。
新 46ae6199 版本已复现 UI draw_command_count=10 / capture 300 帧无 target；CDB 捕获到 UI worker 调用 published VB SetData 的 C++ 异常。
此前临时修复将 UI frontend Record 放回 Main，保留 GpuCommandWorker 的 native 录制并行。该历史版本 Engine SHA256
`f94590ba2067616959167ebbe66e2e096aec44ee05fecb83780c75b73d5eeec9`：默认 build-debug、最终五 CPU smoke、后台 Dark/Light 窗口读回及 CDB 120 帧全部通过。
两套主题各六个静态 UI 区域与本机旧版同场景对照逐像素一致；普通抓帧与 CDB 均 Exit0，CDB C++ first-chance / AV 为 0。
本轮确认并修复了真实 UI 中断机制；原冻结 fixture 缺失，不能声称重现了历史精确 draw_count 89，也不据此完成全部 Editor 模式/输入/多窗口验收。
该 f94590ba 证据不覆盖后续 UPLOAD/并行 UI 新源码，当时 M2 仍 VALIDATING；当前闭环以顶部 acceptance01 为准。性能复测 **USER-DEFERRED**，无新增性能结论。
以下表格保留历史 8628001c / f21ae1d9 / 0a52662c 的证据范围，不覆盖本轮 UI ownership 修复；旧产物位置保持原样。

## Progress

| 阶段 | 状态 | Evidence |
|---|---|---|
| M0 | PASSED | 基线 commit `0737b9e2`；跳过重型基线量化，流式观测字段、5 项边界审计、静态检查/Debug 构建/5 项 RhiValidation/200 轮重启测试全 PASS，产物见 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m0\` |
| M1 | PASSED | `Render::GpuCommandWorker` 上移至 `GraphicsContext` 唯一持有，统一 `WakeState` + `JobSystem::SetPostPromiseHook` + `PumpFrame`（动态合批 + 有界 6-slot 窗口 + 连续就绪前缀按序提交）；`build-debug`、`CheckRhiPublicHeaders --compile`、`GpuCommandWorkerSmoke`、`GfxCommandLifetimeSmoke`、`RenderWorkerRestartRegression`（200 轮）、6 项 `RhiValidation` 及 3 项 `--gbv` 均 PASS，产物见 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m1\` |
| M2 | PASSED | M2-01～06 已闭环；inplace01 的有效 CPU/GPU/捕获与 acceptance01 的真实Flush/GBV、production reload四模式、1000-visible像素对照、多窗口/CDB、双主题UI-only合并验收。各hash/限制见 acceptance-summary.json；不宣称SDK/N/A或性能PASS |
| M3 | 功能已有PASS；性能REGRESSION（Debug同机M1对照） | 内部消费开关A/B不代表无整体退化；真正M1/current复测4K+46.64%、Empty+82.08%、16K+12.99%，18进程5400样本；6份独立诊断定位前端/等待窗口，未唯一归因M3，未推进M4 |
| M4 | NOT STARTED | 依赖 M3 PASSED |

- [x] 读取 AGENTS.md 与当前阶段相关架构文档、源码。
- [x] 整理主干并提交基线 commit `0737b9e2`，落库 ExecPlan 并完成 M0 边界审计。
- [x] 在 `RenderingStatesData` / `GpuCommandWorker` / `render.submission_stats` 填充流式性能与水位指标（`RunSync` + `RunAsync` 均已校验）。
- [x] 完成 M0 静态检查、Debug 构建与既有 RHI/Worker 回归门禁，推进至 M1。
- [x] M1 T1.1–T1.5：`GpuCommandWorker`、`CommandGroup`、`SubmitParams`、`RecordingBatch` 上移至 `Engine/Inc/Render/GpuCommandWorker.h` 与 `Engine/Src/Render/GpuCommandWorker.cpp`；`GraphicsContext` 成为唯一 owner，`D3DContext` 仅保留窄 backend hooks 与 `D3DSubmissionPayload`；`D3DGraphicsServices` 通过 `GraphicsContext::SubmitShaderUpdate` 转发。
- [x] M1 验证全部通过，已同步 `Doc/architecture/rhi-dx12.md` 与 `Doc/architecture/runtime-lifecycle.md`。
- [x] 续跑 CPU baseline preflight：Debug / Develop 各 3 场景 × 3 独立进程 × 300 样本，共 5400 帧；独立重算、同原生源码、同冻结场景/GUID、同输入配置/插件集合、PSO warm、退出码和日志错误检查全 PASS，详见 [baseline-cpu.md](baseline-cpu.md)。
- [x] M2 源码实现：Registry 固定原子页目录 + 显式 `Publish(handle)`、完整借用 `ReadScope`、静止期退休/复用；actual-submit fence + creation revision、版本 owner/POD 侧车、phase 外 persistent upload、Capture/统计 owner 与 Main shader 更新边界。
- [x] M2 当前静态检查：`CheckRhiPublicHeaders.py` `errors=0`；`CheckGfxCommandCoverage.ps1` 19 种命令 PASS；`git diff --check` PASS。TLAS/Compute/readback/packet RAII 收尾后已重跑；新增测试目标接线与 capture packet guard 静态检查通过。
- [x] M2 完整 `build-debug-02.log` PASS；显式 Registry/RenderingStates/FrameCaptureOwnership/Worker/Lifetime/RhiValidation 六 targets 全部编译链接通过。Geometry oracle 不再依赖未导出的 layout ctor，改复用 Cube layout 后链接通过。
- [x] M2 cpu-02 五 smoke PASS；restart-01 生产抽取的真实线程 200 轮及 NotifyRenderFailure 传播/重启清除 PASS；rhi-03 BUFFER-DYNAMIC / STATE-CORRECTNESS（TLAS hit=17/miss=37）/ GEOMETRY-VERSIONS PASS、0 errors；rhi-04 STATE-LIFETIME 10000 PASS、0 errors。
- [x] cpu-03 最终五 smoke 全 PASS；rhi-05 前 7 normal + rhi-06 八 normal/五 GBV 合计 15+5 全 PASS，均完整 Debug/GBV store、0 errors；对应 Engine 8628001c，不覆盖后续启动 flag 修改。
- [x] `GRAPHICS-CAPTURE` 真实 GPU 三模式已导出 JSON，Dashboard 解析 55 events/12 pass，Light/Dark headless 渲染并人工查看可读；FullFrame 2872 checks / 250 ready images / 6852 texels PASS。不是完整 Editor 视觉验收。
- [x] restart-02 生产抽取+真实线程 PASS：启动无 pending、frame0 首 Present 提前 join exactly once、200 轮启停、error 传播/重启清除。
- [x] pending=false 后集中 build-startup-and-raster PASS；raster-01 真正同未提交 CB 的 VB/IB DrawA→SetData→DrawB 64-pixel 红/黑 oracle normal+GBV PASS、0 errors（f21ae1d9），不是旧 Map/native version 检查。
- [x] 动态 CPUUpload VB/IB 空 submit/readiness 最小修复与 GPU gate oracle 完成最终 Debug build/test；final-01 五 CPU smoke + 六 RHI（Geometry normal/GBV、BUFFER-DYNAMIC、STATE-CORRECTNESS、CMD-WORKER4、DESC-WORKER4）全 PASS，RHI complete callback/message 均 true、errors0；restart-final 200轮/frame0/errorreset PASS。
- [x] 实际 UI 中断已修复，并通过后台双主题、Popup、1000-visible场景成对像素、真实多窗口及CDB正确性检查；原冻结workload的精确89→12/性能比较单列USER-DEFERRED，不与当前正确性验收合并。
- 性能测量已按用户要求暂停：cpu-impact-02/03 均不提供有效等价性能结论，后续采样不再启动；保留原始证据，转正确性收尾。
- [x] M3 源码集中合入，修复 RenderGraph profiling 取值后 `cmake --build --preset build-debug` Exit0。
- [x] M3-01～06：2026-12-05 CPU/RHI/GBV、Editor、Tracy/PIX 与图像/数值功能验收完成，证据范围和限制见顶部及M3文件末尾。
- [ ] 正式成对性能A/B仍USER-DEFERRED；M3整体PARTIAL，M4未开始。

### M2 ownership / 顺序审计（源码检查，非运行验收）

| 对象 / 入口 | 当前 owner 与约束 | 证据 / 限制 |
|---|---|---|
| Registry `Add/Publish/Resolve` | 256 slots/page × 4096 固定原子目录，最多 1,048,576 slots；懒分配页、release/acquire 发布。Add 仅 staged；生产者完成初始化后逐 handle 发布；Resolve 无全局锁 | inplace01 Registry concurrency smoke：跨页并发、未发布不可见、地址稳定、容量失败 PASS |
| Registry `RetireAndCollect/Clear` | 完整 raw borrow 由 `ReadScope` 覆盖；读者存在时拒绝退休。Main join/drain 后才递增 generation、复用 slot；旧 GPU owner 独立保留至 actual fence，锁与 writer gate 外析构 | Registry smoke与STATE-LIFETIME/FRAME-POOL：乱序fence、pending release、析构重入、Inventory锁序及实际GPU gate PASS |
| Draw / Dispatch / readback packets | 记录时捕获 material/global/binding/几何/argument data version；POD 载荷不嵌入 Ref，CommandBuffer → SubmitParams/CommandGroup 的 owner 侧车固定 persistent upload 等生命周期 | inplace01最终Geometry normal/GBV四场景真实像素、CMD-* packet释放与Capture PASS |
| CPU/GPU buffer 与 FrameUpload | 当前 frontend upload phase 内使用 frame slot；phase 外（prelude、terminal 后 setter）改用 owned persistent upload。native version 按所捕获 generation/owner materialize；slot reset 仍等真实 slot fence | Geometry/BUFFER-DYNAMIC/FRAME-POOL已覆盖phase外更新、slot reuse旧字节、VB/IB版本及延迟fence复用 |
| native creation / readiness / metadata | CPU-only Upload CompleteCreation(revision,0)，不空submit；有GPUcopy仍actual fence。metadata锁/drain分工，VB/IB重建清cache、旧包保活 | 真实Geometry gate/readback normal+GBV与acceptance01三配置/旧版1000-visible像素对照PASS；不声称重现原冻结workload |
| native callbacks / SDK / external fence | 回调 owned capture 与 CommandGroup owner 保活；SR借用RDG transient由slot实际fence延迟释放、worker完整ReadScope保护，callback内native pins接力；OIDN owned输入/native refs、FSR submit lease按actual fence退休 | 静态审计无未解决owner缺口；CMD-FLUSH/POSTSUBMIT与GPU gate验证通用边界。DXR/关闭SDK/未触发FSR专属业务运行N/A，不计SDK PASS |
| Capture / readback / ImGui | armed/active 才复制 owned graph/pass metadata；recording writer 与 backend finalizer 分工；readback 持有快照/资源。ImGui draw data 仍由 terminal 在 Main 完成 UI 后消费，resize 保留安全点 | 真实 GPU 三模式 capture 导出/55 events/12 pass解析、Light/Dark headless+人工可读、FullFrame 数值 PASS；不扩大为完整 Editor 视觉验收 |
| Immediate / worker borrow | Main prefix drain 后退休/ReadScope；worker覆盖PumpFrame/失败join。offscreen不无条件Flush；single在RunSync/scope后退休，async在Main join；pending初始false | acceptance01 CMD-FLUSH真实DX12 normal/GBV、STATE-SUBMIT-FAILURE、inplace01 CMD-*及真实Dock关闭后的worker停启/抓帧/正常退出PASS |
| Shader compile / reload | reload 对象由 Ref 队列保活，Main rare boundary 先 Flush 再修改 Shader/Material；MPSC 通知队列存 handle/id，consumer `ReadScope` Resolve/type 校验；ctor 通知延后至工厂 adopt/publish 后补发 | CPU通知容量/重复/retired handle与production SubmitShaderUpdate→Material/PSO红蓝像素四模式/CDB均PASS。无内容变更asset.reimport仅作API smoke，不当revision切换证据 |
| RenderingStates / ResolveStats | frontend → group/batch → backend，CPU complete 发布 frame-id display copy；RecordCommandGroup 在 Process 前附着 stats/GroupCount；snapshot/reset/tick 按边界归属 | inplace01并发snapshot/partial drain/abort与CMD-WORKER实际telemetry PASS；acceptance01场景计数三模式/旧版均2001。性能USER-DEFERRED |
| DXR TLAS / scene bindings | TLAS持有instance/scratch/TLAS/BLAS；DXR/Compute AS共享TLAS+SRV owner；BLAS检查命令版本topology/stride/index | 历史15+5及最终0a52662c STATE-CORRECTNESS、Geometry normal/GBV PASS；不外推SDK业务/完整Editor |

## Decision Log

- 2026-12-07：按用户授权实施 Gizmo 局部复用；禁用不需要的 vertex bindless SRV，并同时隔离 GPU frame-slot 和帧内多次 Submit。保留通用动态写入独占检查/COW；不直接删 Flush 或提前释放 native owner。
- 2026-12-07：性能与资源/图像诊断分别运行；不以带 automation/inventory/capture 的帧计时。对本轮完整三重复统计，16K 保留 NO_CLEAR_CHANGE。图像初次严格零差异断言未通过，保留实测差异并仅按各自时序 baseline 接受，不能标逐像素一致。

- 2026-12-07：依用户纠正切换到Develop同配置基线，保留先行Debug VS为单独补充，不跨配置推导；旧Develop私有PDB通过GUID/DBI age及SymPdb严格验证，不为LLVM Info-age差异修改镜像或PDB。
- 2026-12-07：背景游戏影响时拒收整个16K cohort与旧VS，保留所有慢帧/失败记录；用户退出后完整重采。仓库Stack相邻行关联问题用产物内timestamp+TID校正，不顺手修改通用parser。

- 2026-12-06 历史对照：应将M1冻结整版与当前整版比较，不能以当前binary内开关消融替代。原idle误选是采样脚本错误，显式更正并用原manifest场景复测；保留旧结论的实际适用范围。
- 2026-12-06 历史对照：旧版ABI与新插件不兼容，两侧统一关闭autoload并在GPU独占保护下运行，finally恢复。资源副本按旧头文件/场景/layout一致，并共同补齐仅启动所需VFX shader；所有失败尝试单列拒收，不修补旧binary或吞错计PASS。

- 2026-12-06：A/B使用同一binary与scheduler，仅以启动时环境变量延迟正常异步消费；Pause/容量边界仍可排空。这是机制消融对照，不是历史M1/M2二进制对照。开关默认关闭、不热切，后续M4收敛时复核是否移除。
- 2026-12-06：按用户“一次诊断”范围完成Debug成对数据及独立blocks，不以三场景诊断扩张为Release/GPU性能认证或自动进入M4；保留噪声、CPU门禁拒绝和既有静态检查失败。

- 2026-12-05：显式 Set 的 teardown 同步保证与配置 Request 分开；Stop 确认旧 failure 后可恢复同步入队，旧未完成 generation 不标成功。Pause 固定序列和单线程锁外前缀消费沿用现有 scheduler，不新增全局设施。
- 2026-12-05：功能/正确性与正式性能验收分开记账。M3-01～06 在下述受测范围通过；A/B采样强度不同，不得以本轮三模式时长宣称加速。保留 M3 PARTIAL 与 M4 NOT STARTED。

| 日期 | ID | 决策 | 原因 |
|---|---|---|---|
| 2026-12-03 | D001 | 四阶段顺序：M1 上移+调度、M2 并发安全、M3 流式、M4 收敛 | 保证每阶段可独立验收；先解决模块归属 |
| 2026-12-03 | D002 | Worker 唯一 owner 优先位于 GraphicsContext 通用实现层，不放 RenderPipeline 或 DX12 | 初始化、UI-only、offscreen、资源生产不依赖 RenderPipeline |
| 2026-12-03 | D003 | 保留 WaitForRender、既有 FrameSlot 与 GPU fence，不新增 RHIThread | 只做同帧流式，降低风险 |
| 2026-12-03 | D004 | ResourceUpload、terminal 与外部 GPU 同步继续作为显式边界 | 保持 CPU-side native/version/descriptor 和外部 fence 语义 |
| 2026-12-03 | D005 | M2 优先采用稳定分页 slot 的新增发布 + 静止期退休；若实际源码不适合，先记录可证安全的最小替代 | 避免 Resolve 全局锁或复杂跨帧回收 |
| 2026-12-03 | D006 | 使用 Tracy/PIX 和已有指标，不开发新面板 | 已有诊断设施充足 |
| 2026-12-03 | D007 | 先用暂定阈值、有限窗口和 A/B 验收，不固定预测收益 | 实际性能受 GPU 瓶颈、submit 开销及 Job 竞争影响 |
| 2026-12-03 | D008 | 设立独立 M0 阶段（跳过重型基线量化，保留流式性能数据填充与 5 项边界审计） | 先冻结 `0737b9e2` 并消除 M1 前接口/命令/关闭顺序盲区，同时保持最小可观测数据 |
| 2026-12-03 | D009 | 续跑前建立当前 M1 dirty 工作区的 Debug 和 Develop CPU 基线；此基线不采 GPU/图像 | 用户最新明确基线范围；保留两套配置原有 Profiler/Tracy 编译开关，使用不依赖内置 Profiler 的轻量 CPU 快照采样 |
| 2026-12-03 | D010 | Develop 与后续 A/B 强制复用首次 Debug 冻结 fixture；原生程序与自动加载插件一起保留 | 同 seed 再生成仍会改变资产 GUID；旧 Develop Blender 插件发生 ABI 加载错误，已重编插件并重采，未将错误 cohort 混入最终数据 |
| 2026-12-03 | D011 | M2 选择固定 256×4096 分页 + 每资源显式 Publish；Sync/PublishPendingAdds 仅保留已停止生产者的静止期兼容入口 | 后台 Add 后仍可能 Name/Apply，不能并发批量发布 unfinished wrapper；地址稳定不要求 GPU 已完成 |
| 2026-12-03 | D012 | Main prefix drain 后再做资源 mutation/退休与 Shader/Material 更新；版本数据用 POD + owner 侧车，phase 外 persistent | 保持现有单帧/slot 架构并避免 Main 等自己 seal、frame upload 被下一轮 reset 或后台改前端材质 |
| 2026-12-03 | D013 | 审批服务恢复后重试 Debug；不把审批失败当编译失败或阶段通过 | 自动审批连续三次 HTTP 403，构建进程未执行；用户选择恢复后重试 |
| 2026-12-03 | D014 | offscreen EndFrame 不加无条件 prefix Flush；单线程退休放在 RunSync 返回后，async 保持 Main pipeline join 点 | 无条件 Flush 改变 M1 CMD07 合批/统计语义；退休必须晚于完整 ReadScope 退出，不能在回放中触发 |
| 2026-12-04 | D015 | RenderPipeline frame pending 初始 false，仅实际 Present/terminal 提交后进入 pending；旧 cohort 与启动修复分开记录 | cpu-impact-01 Editor 启动无样本挂起揭示初值 true 与 WaitForPendingRenderFrame 冲突；frame0 不能靠 frame count 排除合法 pending |
| 2026-12-04 | D016 | 按用户最新要求暂停性能测量、转正确性收尾，不再启动后续采样 | cpu-impact-02 日志 ERROR 拒收；03 虽退出/日志正常但 draw workload 不等价，不能出性能结论；恢复采样需用户重新明确要求 |
| 2026-12-04 | D017 | UI frontend Prepare/Record 均由 Main 执行；移除其 JobGroup 派发，保留后端 native Graphics Jobs | CDB 确认 UI job 违反 published VB/IB Main mutation，future 未读取使异常被隐藏。旧 UI frontend 与 camera 生成的重叠取消；性能影响留待用户恢复后的等价 A/B，不放松资源 owner guard |
| 2026-12-04 | D018 | 按用户方案替代 D017 的整段 Main Record：保留 DrawerBlock 原 VB/IB，安全 UPLOAD 容量内写允许 job，资源重建保留 owner 边界；本轮不编译 | UploadRevision 非零不代表数据正在使用。按实际 backing 的 CPU/native owner 区分冲突；既有锁与 O(1) 状态/引用数替代每次 flush/recreate。UI job 单 producer、Get 传播异常并清理；泛化 native 使用必须遵守 snapshot/retain 协议 |
| 2026-12-04 | D019 | 用户改为完成后编译验证；实现收尾后集中构建并执行后台正确性回归 | 覆盖 D018 中“不编译”的临时限制；不恢复性能采样，仍按各新二进制 hash 记录证据 |
| 2026-12-04 | D020 | 补真实DX12 CMD-FLUSH及production Shader reload queue像素夹具，不以mock flush或直接Compile冒充生产链路 | 前者验证前缀/后到组/实际queue fence/readback/失败取消；后者正常RenderPipeline边界消费queue并更新Material/PSO，四模式各有像素与CDB证据 |
| 2026-12-04 | D021 | hidden-compat浮动Dock继承隐藏标志；隐藏WinWindow.SetPosition不再SWP_SHOWWINDOW | 多窗口实测发现创建隐藏后被定位操作重新显示；仅修隐藏分支，普通窗口行为保持。最终多窗口正常resize/关闭/worker重启/退出 |
| 2026-12-04 | D022 | 前台窗口诊断按用户要求跳过，隐藏保护保留；CDB退出使用有界120s并在45s记录dump | 旧30s窗口在完整debug场景退出前清理进程，保留FAIL。最终50.7s正常Exit0，dump采样在CRT/STL静态析构，不能把强制退出或等待fence当PASS |
| 2026-12-04 | D023 | M2-01～06按已完成证据闭环；原冻结workload/性能保持USER-DEFERRED，SDK专属未启用路径明确N/A | 本阶段为通用publication/版本/owner正确性，不无限扩大到全部可选SDK业务或性能A/B。SDK通用owner/fence仍做源码审计；记录当时 M3 尚未开始，后续由 D024 恢复 |
| 2026-12-04 | D024 | 按用户新授权恢复 M3；在独立 worktree 完成实现后集中合入并编译验证 | 保持主干隔离；工作区基线 `c1d7e972`。性能 A/B 仍维持 USER-DEFERRED，M3 正确性/画面/trace 验收尚未运行 |

## Surprises & Discoveries

- Gizmo shader 的两个 pass 均从 input assembler 读顶点，纹理仍使用自己的 SRV；VB 默认 bindless=true 才是本轮确认的确定性快路径阻断。dynamic=true 本身不足以启用原地写。
- 实际 4K fixture 每槽分配两组，但只有第一组屏幕线有数据；native pointer 可能被驱动复用，验证分配是否更换须同时看 allocation_id，不能只看地址或随内容更新的 native_version。

- 2026-12-05：初次 overlap 分析误将 GizmoPass 中 Main 同步原生 pump 及其间 bookkeeping 算作 frontend，导致同步负对照出现假重叠。最终保守排除含 native pump/submit/record/shader compile 的整个 frontend pass，并扣除 Wait/Join/Sleep/Backpressure，再按同 frame id、异线程求交；同步回归0，异步中位38.6452ms不变。初版 JSON 保留，不作为最终证据。
- 2026-12-05：PIX timing 是可只读检查的 SQLite；GUI 摘要可打开但随后查看器异常，故只报告原始 ApiQueueExecution 区间，不外推 hardware utilization。新项目 reload 冷启动超时尚无因果诊断，预热通过不覆盖该失败。

- 当前 UPLOAD 原地写采用 native backing 身份的共享 owner：CPU draw/BLAS snapshot 先持有，native RequireStateSnapshot 再保留到实际提交 fence 完成。
  私有 snapshot cache 仅在 use_count=1 时可丢弃，然后 backing 独占才可写；更换快照的 count/拓扑不会绕开旧 backing 的读者。
  FrameResource::NewFrame 在 slot fence 后统一释放已完成 native owner，扫描不在 SetData 中；直接 native borrow 仍需外部同步，不由这套引用协议自动保护。
- UI cache quad 原本每 widget 只有一个跨帧对象；popup backdrop 还可能在 Record 中 AL_NEW DrawerBlock。恢复 job 同时修正为按 slot 的 quad/rect，以及 Prepare 预建 popup blocks，避免已创建/扩容边界在 job 内触发。
- CPU shadow 与映射一起更新，慢路径复制 CPU shadow，避免为保留未修改字节去读 write-combined UPLOAD 映射。
- 本机真实复现的 UI 异常：`RenderPipeline::Render` 把 `record_ui` 派发到 JobSystem worker，`DrawerBlock::SubmitVertexData` 调用
  `VertexBuffer::PrepareLegacyMutation` 的 Main guard 抛 `std::logic_error("Published vertex buffer mutation requires the main thread")`。
  JobSystem 将异常写入 future，而该调用丢弃 WaitHandle、只 Wait(JobGroup)，所以日志无此异常且普通进程 Exit0，UI/capture 已中断。
  后台 CDB `exception-check/debugger.log` 记录至少三次 e06d7363 和完整 UI/worker 栈；该调试运行随后 180s 超时并由驱动清理，只算异常证据，不算生命周期 PASS。
  修复不放松 buffer/Main 约束：Main 调用 UI frontend Record，随后仍经现有 worker/jobs 录制 native lists。修复后 CDB 120 帧 Exit0、C++/AV=0；后台双主题读回通过。
- 本轮首个默认 Debug 在 Engine 链接遇到 LNK1201；F 盘余量约 18GB，保留旧 PDB 到本轮目录后重建，集中 Editor/RhiValidation/五 smoke 目标构建通过。
  旧版 control 首次准备缺 AssetDatabase.json 的运行拒收；control-02 补齐合法空 DB 后 Exit0、日志 ERROR0，Dark/Light capture completed、draw_command_count 88/90。
  本轮设备 GTX1050，受支持 DXR 路径不能在此复验；不得把历史其他环境的 DXR 数值记为本机 PASS。
- 源码预审：Worker 和 Group 并非纯调度，含 DX12 DescriptorRecording、PIX、native list 命名、shader update、frame cleanup；上移需拆开后端操作。
- `ParallelQueue` 与 worker CV 分离，存在丢唤醒窗口；MPSC 序号取得与队列插入也不在同一临界区。
- `CapturePassMetadata` 在当前 checkout (`0737b9e2`) 已采用 `Ref<const RDG::RenderGraphDebugSnapshot> _graph_snapshot` 持有所有权，不存在裸图指针风险。
- `D3DContext.cpp` 中 `TracyD3D12Context` / `TracyD3D12NewFrame` / `TracyD3D12Collect` 均处于注释关闭状态；CPU zone 有效，GPU 队列证据需依赖 PIX 与 `D3DGPUTimer`。
- `OidnGpuDenoiser.cpp` 与 `StreamlineSrPass.cpp` 通过 `CommandCustom` (`RecordNativeCallback`) 触发外部 fence wait/signal、post-submit threadpool 任务及第三方 native list 操作；`CommandProfiler` 使用 `D3DCommandBuffer` 栈式配对，M1 合批不得拆开同组或破坏配对。
- `RenderingStates::Reset()` 使用 `memset(&s_render_data, 0, offsetof(RenderingStatesData, _flag))`，新增帧性能字段必须置于 `_flag` 之前。
- `PresentFrame()` 之后还有 `_after_update_delegate`；存在帧前资源创建命令。不能把 native Present / 逻辑 Seal 混为一谈。
- 现有 `WaitHandle::IsReady/Get` 支持轮询 ready/一次性消费；Job promise ready 在 callable captures 释放之后发布。完成通知必须遵循同一语义。
- `Engine/Src/Render/*.cpp` 使用 `/Yu"pch.h"`：新增 `.cpp` 必须以 `#include "pch.h"` 作为首行 include，否则前置 include 会被忽略。
- `RunSync`（`is_sync_mode == true`）下整个帧已被推进队列，若在 `in_flight_batches.size() < kMaxRecordingBatches` 且存在后续 `EndFrame` 边界时遇到部分就绪即提交，会打破 `CMD09` 的失败整批取消（`before_failure == after_failure`）契约；M1 `PumpFrame` 对 `is_sync_mode` 仅在 `at_capacity || all_in_flight_ready` 提交，而在 `RunAsync` 保留 `boundary_waiting / deadline_expired / drained_all_work` 的就绪前缀流式提交。
- M1 非阻塞调度下快速空回调可能在调度器休眠前即完成就绪并提交，`_head_of_line_wait_count` 为 0 属于正确结果；已同步更新 `RhiCommandPacketValidation.h` 中 `CMD async` 遥测断言并补充失败详情日志。
- CPU baseline：现有 E2E sampler 强制关闭 async rendering/Graphics Jobs；新增轻量 `--submission-profile-capture`，不依赖内置 Profiler。M1 下 `_after_update` 的 DisplayData 稳定、对应上一应用帧；M3 当前源码将 Main candidate 暂存并按真实 GraphicsContext frame id 与已发布 CPU-complete DisplayData 配对，仍待运行检查。
- CPU baseline：SceneView 实际按 Dock 量化为 768×384；`--render-size 704x384` 指 GameView，不能把请求值当实际 SceneView 尺寸。高 DrawCall fixture 关闭 CPU state batching，实际 SceneDraw 恒为 8064。
- M2 预审问题已实现：Add后尚有Name/Apply/CreateResource，Push不得批量发布unfinished wrapper；revision/actual fence、atomic readiness、frontend terminal release及失败退回已验证相应历史cohort；最新CPUUpload readiness最小修复与Editor绘制差异不据旧PASS外推。
- Shader 通知容量只做源码上界核对：ResourceMgr 固定启动 graphics 列表 135 个 pass/variant，仓内 Engine/Res + Editor/Res 全部 52 个 Shader 资产合计 167 个；队列容量 256，同 handle/pass/variant 合并，超限日志并抛错、不自旋。135/167 不是运行高水位，不能推断自定义项目不会溢出。
- Registry Inventory 先短锁复制 borrowed entries，再持完整 ReadScope 于 registry 锁外取得 resource metadata 锁；避免 Upload 持 metadata 后 Publish 形成相反锁序。退休/Clear 释放 writer gate 后才析构，允许析构重入 Inventory。
- 验证中发现并修复：动态 VB `SetStream(nullptr)` 恢复合法重分配；VB/IB native recreation 清 wrapper binding cache、旧包独立保活；RecordCommandGroup 在 Process 前附着 stats/GroupCount；移除 offscreen 无条件 Flush、改在 RunSync/scope 退出后退休。该轮重跑已由 cpu-03 与 8628001c 的 15+5 完成；随后 pending=false 与新 raster 的 targeted 回归另列。
- 构建发现 Texture atomic `+=` 被 Math 通用重载捕获，改显式 `fetch_add/sub`；geometry test 的 layout ctor 未导出，改复用 Cube layout，随后链接通过。均不把失败尝试算 PASS。
- `GRAPHICS-CAPTURE` fixture 使用真实 D3D12 RenderGraph：三个 graph、12 pass、9 dispatch、15 edges；CaptureService 真实 finalize 后复用既有 CaptureExporter 导出 JSON。三模式已运行，Dashboard 解析 55 events/12 pass，Light/Dark headless 渲染及人工查看可读；不是 Tools CPUfixture，也不等同完整 Editor 视觉验收。
- DESC08 在 Main 安装 controlled gate 前，先 warm EndFrame 消费启动 Shader 通知；严格 cancel/no-submit 断言保持不变。独立 stats 审阅确认 fixture 隔离合理，未通过放宽 oracle 掩盖错误。
- cpu-impact-01 无样本挂起定位到 pending 初始true，已改false；restart-02与build-startup-and-raster PASS，后续Editor idle能Exit0。draw89→12差异尚未在最新修复后确认，不能以启动/targeted通过推断完整UI正常。
- 新增真实 VB 与 IB GPU raster oracle：同一尚未提交 CB 内 DrawA→SetData→DrawB，逐 64 pixel 对比旧红/新黑；raster-01 normal/GBV 已 PASS、0 errors（f21ae1d9）。这是实际 GPU draw/readback 证据，与旧 Map/native 检查分开。
- cpu-impact-02 idle 300 样本、Exit0，但端口 17777 冲突产生日志 ERROR，严格拒收；保留 foreign Editor PID41072 不动。cpu-impact-03 使用现有 `AILU_BLENDER_LIVE_LINK_PORT=6261` 并验证 listener，idle300 Exit0/error0，但 current/baseline draw_count 12 vs 89、frame 36.5323ms vs 6.9106ms，workload 不等价，无性能结论；下一 16k 被严格 CPUidle gate 拒绝。用户要求暂停继续测量，不能绕 gate 或继续启动采样。
- 动态 CPUUpload VB/IB readiness 最小修复已获最终0a52662c独立证据：SetData fence增量0（vertex70→70、index76→76）、VB/IB立即Ready；Draw提交时GPU仍inflight，gate显式释放后native_draws2、旧红/新黑逐像素均通过normal/GBV。未据此推断完整Editor绘制恢复。
- `Test/GpuCommandWorkerSmoke.cpp` 需遵循 `Allocator::Shutdown()` 先于 `LogMgr::Shutdown()` 的析构顺序（`PrintLeaks()` 依赖日志系统），与 `MeshMemoryAccountingSmoke.cpp` 一致。
- 关闭窗口时若 `Application::State()` 先进入 `EApplicationState_Exit`，`PumpFrame(false)` 与 `WaitForWorkerFrameStart()` 若未与 `Application::SetMultiThreadRendering(false)` 协调，`RenderThread` 会在未触发 `NotifyMain()` 的情况下提前退出，导致 `ShutdownEditorServices -> SetMultiThreadRendering(false) -> WaitForRender()` 死锁；已修复为：`PumpFrame(false)` 仅响应显式 `_is_stop`、`WaitForWorkerFrameStart()` 返回后检查 `IsWorkerExitRequested()`，且 `Application::SetMultiThreadRendering(false)` 在 `State() == EApplicationState_Exit` 时跳过退前 `WaitForRender()` 并直接调用 `Stop()` join 线程（已通过 Debug 重编、200 轮重启测试、`GpuCommandWorkerSmoke`、`CMD-WORKER`/`CMD-RESIZE-STOP` 与 `Editor.exe` `CloseMainWindow -> ExitCode=0` 验证）。
- M3 当前源码实现加入显式 frame generation 与 Begin/Seal/CPU Complete：Begin 在帧槽/Setup 安全点后开启消费；Present/EndFrame terminal 可先提交前缀，但必须等 Seal 才执行 terminal 和完成；Main 等待具体 generation。
- M3 Immediate pause 在 Worker sequence 边界排空并退出 `ReadScope` 后交回 Main 独占，终端前 pause sequence 不跨越 terminal。活动帧资源退休延后到安全帧界，并保留 actual submission fence。
- M3 admission credits 覆盖 ingress、本地队列、合批和阻塞批次：活动帧 high/low watermark 256/128 groups，prelude 上限 4096 groups；native command-list outstanding 上限 128，容量等待依据实际 GPU fence 并在锁外进行。上述均为源码观察，尚未运行压力/生命周期验收。

## Validation

| 日期 | 阶段 | 命令 / 场景 | 结果 | Evidence |
|---|---|---|---|---|
| 2026-12-07 | Gizmo UI式复用构建/原生 | 默认Debug、Develop Editor、RhiValidation；GEOMETRY-VERSIONS normal/GBV、BUFFER-DYNAMIC；世界/屏幕/纹理双Submit | PASS；errors0、完整消息证据；保持既有 GPU old/new raster oracle；双Submit为native字节/packet隔离 | GizmoDynamicGeometry_20261207_01/build-*.json、rhi-gizmo-*/、rhi-buffer-dynamic/ |
| 2026-12-07 | Gizmo Develop性能 | 修复前/后18进程5400帧；同场景/config/Dock/flags，零PSO miss/skip | 4K -28.51%、Empty -66.06%明确改善；16K -4.34% NO_CLEAR_CHANGE；独立复算PASS | GizmoDynamicGeometry_20261207_01/manifest.json、comparison.json、independent-final-checks.json |
| 2026-12-07 | Gizmo资源/图像 | 三次原生inventory、两侧各三连续GizmoPass帧 | 12 VB原生分配稳定；screen轴mask完全一致；整图PASS_WITH_TEMPORAL_BASELINE，非精确像素相等 | GizmoDynamicGeometry_20261207_01/native-reuse-analysis.json、image-comparison.json、diagnostic-*/ |
| 2026-12-07 | Develop build | 当前RelWithDebInfo Editor target；冻结旧/新exe/dll/PDB | PASS/Exit0；编译器、SDK、flags、Engine /Od和Editor /O1匹配旧基线；tracked源码diff不变 | Develop_VS_20261207_01/build-current-develop.json、manifest.json、final-integrity.json |
| 2026-12-07 | Develop repeated CPU | 4K/Empty完整原cohort+16K六进程干净补测 | 18进程5400有效帧、独立重算PASS；三P50 REGRESSION，16K P95 NO_CLEAR_CHANGE；受LastWar影响原cohort另存拒收 | Develop_VS_20261207_01/combined-manifest.json、comparison.json、independent-final-checks.json、environment-audit.json |
| 2026-12-07 | Develop VS CPU | 两侧各30秒/3000快照，严格私有PDB与timestamp+TID栈校正 | Capture/workload/symbols PASS；10ms、丢事件0、正常退出/恢复；Gizmo同步资源创建链实测，精确wait份额未测 | Develop_VS_20261207_01/vs-*/capture/、analysis-*/verified-symbols.json、stack-audit-*.json、RESULT.md |
| 2026-12-06 | M3 historical regression | 冻结M1/current交错3重复×3scene；6份独立blocks | 三P50明确退化：4K+46.64%、Empty+82.08%、16K+12.99%；旧/新原程序均未改、输入与draw一致、PSO/退出/错误均合格；临时autoload原样恢复 | `StreamingRenderSubmission_Historical_20261206_01/comparison.json`、`RESULT.md`、`manifest.json`、`scene-phase-overlap.json` |
| 2026-12-06 | M3 A/B diagnostic | 同binary A/B/B/A/A/B × 3场景；180warmup/300samples；两模式CPU与各8offscreen | 18进程5400有效样本；三组P50/P95/P99均无明确整帧变化。较早首提交/更多列表及提交成本已量化；Debug限定 | `StreamingRenderSubmission_AB_20261206_01/manifest.json`、`ab-report.json`、`checks.json`、`diagnostic-*/` |
| 2026-12-03 | M0 baseline | `CheckRhiPublicHeaders.py --compile`、`build-debug`、`CMD-WORKER`/`CMD-POSTSUBMIT`/`STATE-OVERLAY`/`STATE-SUBMIT-FAILURE`/`DESC-WORKER`、`RenderWorkerRestartRegression.py` | PASS（跳过重型 benchmark/PIX 量化） | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m0\` |
| 2026-12-03 | M1 | `cmake --build --preset build-debug`、`CheckRhiPublicHeaders.py`（及 `--compile` 17/17 `errors=0`）、`GpuCommandWorkerSmoke`、`GfxCommandLifetimeSmoke`、`RenderWorkerRestartRegression.py`（200 cycles）、`RhiValidation`（`CMD-WORKER` `p50=1.3408ms/p95=2.293ms` parallel、`CMD-POSTSUBMIT`、`STATE-OVERLAY`、`STATE-SUBMIT-FAILURE`、`DESC-WORKER`、`CMD-RESIZE-STOP`，全部 12 iters `errors=0`）、GBV（`CMD-WORKER`/`STATE-SUBMIT-FAILURE`/`DESC-WORKER` 4 iters `errors=0`） | PASS（M1 验收门禁全绿；完整 Editor 场景 A/B baseline 按前序指示跳过） | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m1\` |
| 2026-12-03 | CPU baseline preflight | Debug 全量构建、Debug RhiValidation fixture target；Develop RelWithDebInfo Editor + Blender plugin target；两套各 9 次 CPU 运行；`AnalyzeStreamingSubmissionBaseline.py` 重算/控制变量/日志校验 | PASS：5400 样本，0 PSO miss/skip，0 日志错误；仅 CPU 基线，不重宣称 M1 全回归/GPU/视觉验收 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_cpu_report_03\report.json`，完整说明见 `baseline-cpu.md` |
| 2026-12-03 | M2 static | `CheckRhiPublicHeaders.py`、`CheckGfxCommandCoverage.ps1`、`git diff --check` | `errors=0`；19 种命令 PASS；diffcheck PASS。收尾后已重跑；不等同编译/运行验证 | 当前工作区检查输出，未生成运行产物 |
| 2026-12-03 | M2 build | 默认 Debug + 显式六 targets | 完整 Debug PASS；六 targets 编译链接 PASS（atomic 运算与 geometry test 链接问题已修） | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\build-debug-02.log`、同目录 `build-tests*.log` / 后续增量日志 |
| 2026-12-03 | M2 CPU | Registry / RenderingStates / FrameCaptureOwnership / Worker / Lifetime | cpu-02 五 smoke PASS；后续 Engine cpp 修复后须 final 五项重跑，不据旧 cohort 声称最终通过 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\cpu-02\results.json` |
| 2026-12-03 | M2 restart | 生产抽取的真实线程 loop、NotifyRenderFailure 传播和重启清除 | 200 轮 PASS | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\restart-01.log` |
| 2026-12-03 | M2 GPU partial | BUFFER-DYNAMIC、STATE-CORRECTNESS（含 TLAS hit=17/miss=37）、GEOMETRY-VERSIONS；STATE-LIFETIME | rhi-03 三项 PASS、0 errors；rhi-04 lifetime 10000 PASS、0 errors；仅代表这些已完成 case/二进制 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\rhi-03\`、`rhi-04\` |
| 2026-12-04 | M2 CPU cohort | cpu-03 最终五 smoke | 全 PASS；Engine 8628001c，早于 pending=false 修复 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\cpu-03\results.json` |
| 2026-12-04 | M2 GPU cohort | rhi-05 前 7 normal + rhi-06 八 normal/五 GBV | 合计 15 normal + 5 GBV 全 PASS、完整 store/0 errors；Engine 8628001c。DESC08 warm启动隔离通过独立审阅，严格断言不变 | 同任务 `rhi-05\results.json`、`rhi-06\results.json` |
| 2026-12-04 | M2 capture | GRAPHICS-CAPTURE 三模式、Dashboard、FullFrame | 原生 JSON 导出；55 events/12 pass 解析；Light/Dark headless+人工可读；FullFrame 2872 checks/250 ready images/6852 texels PASS。不是完整 Editor 视觉验收 | 同任务 `rhi-06\`、`capture-view\`、`capture-view-render-02\` |
| 2026-12-04 | M2 startup correction | cpu-impact-01；pending=false；restart-02 | cpu-impact-01 无样本挂起，不计性能；restart-02 启动无pending/frame0 earlyjoin exactlyonce/200轮/error重启 PASS | 同任务 `cpu-impact-01.log`、`restart-02.log` |
| 2026-12-04 | M2 latest build / raster | Editor/RhiValidation/五 smoke 集中编译；真实 VB/IB 64-pixel oracle | build-startup-and-raster PASS；raster-01 normal/GBV PASS、完整 store/0 errors；Engine f21ae1d9 | 同任务 `build-startup-and-raster.log`、`raster-01\results.json` |
| 2026-12-04 | CPU measurement rejected | cpu-impact-02 idle300；cpu-impact-03 idle300/后续16k gate | 02 Exit0但端口冲突 ERROR拒收；03 Exit0/error0但draw_count12 vs89、frame36.5323 vs6.9106ms不等价，无性能结论；16k被严格CPUidle gate拒绝。用户已暂停后续采样 | 同任务 `cpu-impact-02\` / `.log`、`cpu-impact-03\` / `.log`；foreign PID41072保留 |
| 2026-12-04 | M2 final correctness | CPUUpload readiness/无空submit修复、五CPU、六RHI、restart | 全 PASS；Engine0a52662c。六RHI：Geometry normal/GBV、BUFFER-DYNAMIC、STATE-CORRECTNESS、CMD-WORKER4、DESC-WORKER4，complete callback/message true、errors0；restart 200轮/frame0/errorreset PASS | 同任务 `build-final-cpu-upload.log`、`final-01.log`（FINAL_TARGETED_PASS）、`final-01\results.json`、`restart-final.log` |
| 2026-12-04 | M2 本机修复前回归 | 五 CPU；Geometry normal/GBV、BUFFER-DYNAMIC、STATE-LIFETIME10000、FRAME-POOL12、CMD-WORKER4、CMD-POSTSUBMIT4、CMD-RESIZE-STOP4、DESC-WORKER4、GRAPHICS-CAPTURE | 全部 PASS，RHI errors0/message evidence complete；Engine46ae6199。此 cohort 仍有真实 Editor UI 异常，不外推完整 Editor PASS | 新 root `checks-results.json`、`checks.log`；restart 源码抽取 200 轮亦 PASS，见 `restart.log` |
| 2026-12-04 | M2 Editor 异常定位 | current 后台窗口与 CDB first-chance | 窗口 capture 300 帧失败/draw10；CDB 至少3次 e06d7363，VB Main guard→UIRenderer→JobSystem 栈。普通退出0不能证明无异常；CDB调试运行超时清理，不算生命周期PASS | 新 root `current/run.json`、`exception-check/debugger.log`、`exception-check/run.json` |
| 2026-12-04 | M2 UI owner 修复 | 默认 build-debug、最终五 CPU、后台 Dark/Light 窗口、CDB 120帧 | 全 PASS；Enginef94590ba，Editor99dfb7a3。两主题每套六个静态UI ROI RMS/max_abs=0；capture completed各1帧/Exit0/error0，前台占用观察0；CDB Exit0/debugger0、C++/AV=0，无强制清理。只覆盖本轮空场景/窗口组成 | 新 root `build-ui-main.log`、`final-cpu-results.json`、`fixed/run.json`、`ui-comparison.json`、`exception-check-fixed/` |
| 2026-12-04 | M2 UPLOAD inplace / UI job 最终验证 | 静态、集中Debug、CPU5、GPU10、后台Dark/Light与Popup、worker-path CDB120 | 全 PASS；Engine9e4680b8，Geometry normal/GBV四场景旧red/新clear及prefill/冲突拒绝/退休后复用全通过，GPU errors0/完整message证据；UI六区域每主题max_abs0、前台观察0；CDB cpp/AV0、Main50640/UI53904。初次IB夹具缺快照FAIL已修正复测，未覆盖原日志 | `StreamingRenderSubmission_M2_20261204_inplace01`：`validation-summary.json`、`checks-results.json`（初次几何FAIL保留）、`geometry-final-results.json`、`fixed/run.json`、`ui-comparison.json`、`exception-check-fixed/` |
| 2026-12-04 | M2 acceptance闭环 | 真实DX12 Flush、production reload queue、场景/模式、多窗口/Launcher、native/SDK owner审计 | M2-01～06 PASS。初轮4 RHI gate与18既有Editor batch、4种queue reload PASS；最终Engine b572133f的Flush normal/GBV、预热OffscreenResize/reload、真实多窗口/CDB与Launcher PASS。原失败/冷启动超时保留，不计PASS | `StreamingRenderSubmission_M2_acceptance_20261204_01/acceptance-summary.json` 与逐项索引 |
| 2026-12-04 | M2 SDK scope | 通用native callback/owner/实际fence静态审计 | OIDN输入/native refs、FSR submit lease、SR transient slot/ReadScope/native pin接力无未解决缺口。DXR设备不支持、OIDN/Streamline关闭、当前TAA未触发FSR专属调用，运行N/A；非SDK业务PASS | 当前源码与M2 SDK审计小节 |
| 2026-12-04 | M3 implementation | 隔离 worktree 源码实现与 ExecPlan/architecture 更新 | 源码检查阶段；Debug build、CPU/RHI/GBV、Editor lifecycle、真实 GPU gate/readback、Tracy/PIX 和图像检查全部 NOT RUN；M3 未通过验收 | `F:\AiluEngine\Worktrees\streaming-render-m3`，基线 `c1d7e972` |
| 2026-12-04 | M3 Debug build | 修复 profiling 的帧上下文取值，build-debug 增量构建 | PASS / Exit0；未运行测试或验收，不据此判定 M3 PASSED | `StreamingRenderSubmission_M3_20261204_01/build-debug-incremental-02.log`、对应 json |
| 2026-12-05 | M3 build/static | 最终默认 build-debug；六测试目标；RHI headers/19命令/diffcheck | PASS；最终默认构建Exit0；中间copy冲突失败保留 | fix01/build-debug-final.json、build-tests-01.json；acceptance-summary.json |
| 2026-12-05 | M3 CPU/GPU | cpu04五项、restart200轮；14组真实DX12，含GBV与128池容量 | 全PASS；RHI完整Debug消息、errors0；最终Engine9d4c76b7 | fix01/cpu04-results.json、restart-final.log、rhi-results.json |
| 2026-12-05 | M3 Editor/runtime | 冻结4k场景async/sync/jobs-off、真实Dock；24 offscreen、4 reload、双主题UI-only | 全PASS，正常退出；图像范围及冷启动超时另列 | fix01/editor-*/、batch02-results.json前三项、reload03-results.json、ui-only-results.json |
| 2026-12-05 | M3 overlap/PIX | 同frame有效工作区间、Tracy、GPU replay、timing队列区间 | 异步300/300 median38.6452ms，同步0；两GPU replay Exit0；timing数值范围受限，不宣称加速/物理利用率 | fix01/editor-async/overlap-analysis.json、editor-sync/overlap-analysis.json、editor-async/timing/queue-analysis.json |
| — | M4 | A/B matrix + final regressions | NOT RUN | — |

## Blockers

M2-01～06在当前受支持raster/compute范围已无未解决阻塞；验收不扩大为全部Editor交互或可选SDK业务矩阵。
DXR/关闭SDK/未触发FSR专属运行明确N/A。末轮RHI cold-start timeout发生在用例断言前并保留原记录；已使用预热隔离Editor入口验证最终DLL resize。性能USER-DEFERRED，无等价性能结论。
M3 三项审查问题与测试暴露的 Stop 恢复问题均已修复并复测；构建与本轮两模式回归通过。功能验收的二进制与范围按各cohort分别引用。
Debug内部开关A/B已完成；同机M1整版对照已证实明显性能REGRESSION，是当前性能放行阻塞。Develop同配置亦已确认三负载P50退化；Release及成对GPU硬件时间仍未验证，不能据当前结果唯一归因M3。当前HEAD两处既有RHI静态seam失败单列；历史启动/PIX查看器限制继续保留。

## Next Step

最新已定位Tick底座为资产M4逐帧residency扫描；若授权修复，考虑按变更/到期/pressure维护或分摊扫描、减少内部metadata副本，保留dirty/pin/eviction及真实CPU reader join/GPU lifetime。DynamicMotion/PickBuffer需先细分共享逐draw路径或构造M2末→M3干净对照，不能把M1整版差额全算到M3。

Profile Block 最新建议：4K 优先拆分 DynamicMotion/PickBuffer 共用 DrawSceneMesh 的 packet/geometry/material snapshot 路径及MotionVector pass/variant查询；16K 优先拆分 primitive提取/retain/build/merge/intern/upload 与重复Transform更新；另查 ResourceMgr::Tick 固定成本。现有block只能定位范围，细函数份额需Develop VS或明确Profiler ON诊断，不直接删除owner/snapshot或跨配置计算收益。

最新修复已完成本轮限定检查；若继续 M3 性能验收，应以新 439df55f Develop 为当前身份，与 M1 重新组成受控对照并解释剩余 4K 差距，不能把修复前/后收益直接当作全部 M3 性能放行。Release/GPU timing、修复后 VS wait-chain 和完整世界/纹理视觉矩阵仍独立未验收；本轮不自动开始后续优化或 M4。

前序建议（实施前记录）：

2026-12-07：Develop比较与VS函数诊断已完成。本轮不自动实施优化或进入M4。首个隔离实验应验证Gizmo动态backing按安全frame-slot/fence复用，记录SetData慢路径/实际创建次数及Pause等待，保持旧snapshot与实际GPU lifetime；随后检查批次碎化导致的重复状态工作。不要把共同ECS/材质热点或低CPU占用本身当作完整回退原因；精确wait链需另行ETW调度证据。

12月6日前序建议保留：

本轮历史对照完成，不自动进入M4或实施性能修复。下一步应先解释并修复相对M1的共享路径回退：优先测Gizmo动态更新为何触发前缀排空及原跨帧重叠损失，再测前端snapshot/owner与primitive构造的分配/锁/复制成本；批次碎化约1ms增量不足以解释4K约30ms回退。任何移除同步都必须保留真实fence/ownership保证；优化构建结论另行采样。
原 CPU 4k fixture 已从本机既有目录复制并实际运行；本轮没有重跑 M1 对照，不套用历史基线数值。冷启动超时若另行诊断，应先保留启动栈与资产导入状态，勿用 warm PASS 覆盖。

## Known Follow-ups

见 README 的 Known Follow-ups。未授权范围不得顺手实现。

## Outcomes

2026-12-07 最新：Gizmo 局部复用修复已落地，构建/原生 lifetime 与同帧双Submit限定检查通过，4K/Empty 明确改善，16K 无明确变化。真实屏幕轴图像在 baseline 内；不外推完整 M3/所有 Gizmo 视觉/Release/GPU 性能。新证据以 GizmoDynamicGeometry_20261207_01 为准，原有失败和历史对照仍保留。

2026-12-07：Develop同配置性能回退已证实，私有符号VS诊断和环境纠正闭环；提出Gizmo重建/同步及批次碎化隔离实验，未改性能实现。M3仍PARTIAL/性能REGRESSION，M4未开始。具体构建、计时、CPU采样和视觉边界按最新RESULT分别引用。

当前实现恢复 UI job，允许独占 mapped UPLOAD backing 在容量内原地更新，保留旧快照/native GPU 使用，补齐异常 join/Get/清理、cache quad 分槽与popup预建。
在inplace01有效结果之上补齐真实Flush/GBV、production reload四模式、1000-visible成对像素、实际多窗口resize/close/worker重启/CDB及双主题UI-only，M2-01～06闭环并标PASSED。
修复hidden Dock标志传播及WinWindow隐藏定位；最后M2 Engine b572133f、Editor65ddc599，证据见acceptance01。历史失败、启动超时与SDK/N/A各自保留边界。前台诊断USER-SKIPPED，性能USER-DEFERRED。
M3 本轮修复 teardown stop、Pause flush、单线程背压及 Stop 恢复，最终Engine9d4c76b7完成上述功能/正确性验收。M3整体PARTIAL，正式性能门禁延期，M4未开始；不以重叠或单轮Debug时长代替收益结论。
2026-12-06 Engine c3eced66完成机制A/B与独立诊断；首提交更早，但三负载无明确整帧变化，并揭示列表/提交碎化与即时更新排空边界。Debug诊断完成不等于Release收益或整体无条件PASSED；M4仍未开始。
后续同机冻结M1对照确认4K/Empty/16K性能退化；此前“空场景”实为Baseline3D的脚本错误已更正。最终历史对照样本/6份诊断合格，所有原失败与临时配置恢复记录保留，生产性能实现未修改；M3性能未放行。

## Resume Protocol

最新先读 GizmoDynamicGeometry_20261207_01/RESULT.md、manifest.json 与 native-reuse-analysis.json；生产源码增量为 Gizmo.h/cpp，另有专属 native 回归。不要重新沿用“Gizmo 已 dynamic 所以只可能是 owner”的推断；bindless guard 已确认并修正。M3 仍 PARTIAL，不推进 M4。

只读取 README.md、本文件、当前 milestone。依据最新记录恢复，不跳过未通过门禁；每完成可验证任务更新此文件，保存原始测试产物位置，不复制海量日志。
M2已PASSED，其 acceptance01 汇总与源码快照只作为 M3 前置参考，不用 f94590ba 串行 UI 历史程序代替当前实现证据。用户已恢复 M3，按当前实现继续；M3 未完成验收前不得推进 M4。
`StreamingRenderSubmission_M2_20261204_resume01` 中 `fixed/run.json`、`ui-comparison.json`、`exception-check-fixed/run.json` 等仅供先前串行 UI 回归参考。
每次续跑先核对worktree HEAD/status、核心实现diff及binary hash，再读取最新历史对照索引。区分9d4c76b7功能cohort、c3eced66内部消融和dbe31cd3对c3eced66整版比较；三者不能互相替代。当前性能REGRESSION，不得沿用旧内部NO_CLEAR_CHANGE作放行依据；勿重用误标idle的Baseline3D当EmptyEditor。先确认plugin-isolation restored=true及manifest原SHA，再使用原始输入继续；优化构建收益未验证，M4未启动。

最新续跑先读Develop_VS_20261207_01/RESULT.md与combined-manifest.json：旧09cc2b4c/currentc0d8d5d8为Develop独立cohort，不套用Debug c3eced66数据或9d4c76b7完整功能PASS。原16K受背景干扰cohort及首份Develop旧VS拒收，必须保留，勿重新合并；性能门禁未通过，Release/GPU/视觉未验证，下一步优化须保持实际fence/owner并用同配置复测。
