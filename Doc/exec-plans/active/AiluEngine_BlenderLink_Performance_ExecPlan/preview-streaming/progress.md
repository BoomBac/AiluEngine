# Progress

## Current Milestone / Progress

M4-P1 定向门槛通过，进入 M4-P2（2026-12-16）。已接入 CPU 预览、AssetLoader external ticket、Plugin 分阶段发布与保存门禁。
最新用户授权编译与快速预览复测：`PE16-n01/s/scene_0` 单次 `preview_ready=18.172795s`，进入20秒目标；首帧读回、稳定性能及完整质量仍未据此验收。
代理完成 Loader/Importer 与 Plugin 异常边界审查，并独占实现负例脚本，现无活动写入者。定向 Debug Editor、Plugin 与两个 smoke 均编译链接通过。

## Decision Log

- 2026-12-16 用户确认旧 94.006s 数据来自另一台机器，应忽略其性能对比；以 `PS16-02/s/scene_0` 为当前机器基线。

- 用户选择允许低分辨率先可用、原图后台补齐；Full Transfer保持原合同，R8仍不做。
- external ticket属于同AssetLoader Impl，不伪造Catalog GUID；worker结果不捕Plugin对象，避免DLL卸载后析构。
- 常规并发/bytes限制加明确单件大图上限；metadata估算不等同codec/OS硬内存保证。
- Save Assets在升级未完成/失败时明确阻塞；不能将preview artifact和原图source/settings混存。
- 原图 mip 与 Import 共用 WIC 初始化门闩；预览非 WIC 任意比例缩图用 TRIANGLE，精确双轴 2x 用 BOX。
- 原图升级的纹理发布与材质重绑定可能部分成功；保存门禁不能仅依赖 committed 标记，失败和 preview-only 状态都需保留。
- 原图保存配方使用 16384 上限，避免默认 2048 设置在重导入时缩图；Full Transfer 设置保持原合同。
- 材质升级副本通过 Engine 的 CreateInstance 创建，避免 Plugin 控制块超过 DLL 生命周期。
- 保存门禁与提交标记按实际场景消费者匹配旧 preview snapshot 的弱引用，兼顾部分升级失败和旧记录残留。

## Surprises & Discoveries

DecodeExternal目前不应用_max_size，预览必须新增真正的缩图路径。已有局部上传限mip0，不是完整streaming。
94s运行的14.2s材质导出没有packed PNG转换phase，但包含RecordingLink同步hash/copy，不能归因于PNG编码。
原生验证先后发现默认 2048 保存配方错误和 Plugin MakeRef 材质卸载后访问违例，均已窄修并重编验证。
长 stage 名称生成 261 字符的 `.pending-<guid>` 复制路径，现有 CopyFileW 路径失败；短 stage 复测通过，该通用资产路径问题列为 Known Follow-up。

## Validation / Blockers

旧94s报告为异机历史证据，不作为本机比较基线。P1 证据目录：`F:/AiluEngine/TestArtifacts/PreviewStreaming_20261216-01/`。
首轮 Editor 构建通过，后续因误用 `BlenderLiveLink` target 停止（MSB1009）；已改用实际 `AiluBlenderLiveLink`。
4096x2048 三角色隔离 Blender fixture 生成与原生 runner dry-run 通过。
TextureExternalPreviewSmoke PASS 39 checks；ExternalTexturePrepareSmoke PASS 57 checks。
`native`：512 preview、full 同 GUID 替换及 pending-save 拒绝通过，但 source recipe 校验失败；保留失败证据。
`native-fixed`：source/recipe 通过，退出访问违例（Plugin 控制块）导致总体 FAIL。
`native-lifetime-fixed`：preview/full GPU ready、同 GUID 替换、pending-save 拒绝通过；Editor/Blender 均退出 0、配置恢复，
但长测试路径 source copy 失败，总体 FAIL。
`nl/scene_0/summary.json` runner PASS：512x256 GPU-ready preview、4096x2048 原图 GPU-ready、同 GUID/不同 ObjectId 替换、
pending-save 拒绝和 saved-original source SHA256/recipe 均通过。Editor/Blender/Observer 退出码均 0，所有共享配置恢复，原生 D3D error 0。
observer 总体仍 INCONCLUSIVE（首帧未暴露、preview capture bracket 跨升级）；runner PASS 不是完整 P1/视觉 PASS。
无性能或视觉通过结论。性能机制与边界记录：`Doc/performance/2026/2026-12-16-blender-link-progressive-textures.md`。

## Next Step / Outcomes

P1 最终证据：`F:/AiluEngine/TestArtifacts/PS16-02/`。`n3` 原生 replay 取消/替代 PASS，旧快照 cancelled 且无 End，
新 768x768 源 full-ready；旧 512x256 绑定在新 Begin 后保持稳定，捕获前后 GUID/ObjectId/尺寸一致。
`p` 真实 Blender 正例 PASS：GPU-ready 预览、同 GUID 原图替换、pending-save 拒绝、完整源/recipe 校验通过。
`preview-pixels-final.json` 和 `full-pixels-final.json` 各 12 项独立颜色/投影检查通过，分别覆盖连续三帧；进程退出 0、配置恢复、D3D error 0。
此前 `n2` 发现旧 preview-only 记录阻塞替代快照 full-ready，已改用实际消费者+弱 snapshot 门禁，并通过 `n3/p` 回归。
P1 验收针对受控 fixture；冻结预览图像不证明正常路径最早显示帧，也不代表全场景 shader parity。
当前读取 `m2-shed-readiness.md`，复测 The Shed 的分阶段就绪；20s、完整 M4 及最早显示帧仍 OPEN。

### P2 本机基线 / Next Step

`PS16-02/s/scene_0/summary.json` runner PASS（只表示完成关联/恢复审计）：End 确认 204.806s，首次 preview_ready 观测 209.068s，
可处理纹理升级结束 457.193s；预览失败 84、原图升级失败 0，full_resolution_ready=false。Editor/Blender exit0，12项共享状态恢复，D3D error0。
本机 i7-8700 / GTX1050 / Debug，完整录制、RPC 采样、无 GPU capture。旧机器 94s 不比较，不据此声称收益或回归。
P2 的 20s 门槛未通过。下一步：同机 CPU decode/resize/mip probe 补足 worker 成本，再做无录制对照；详细指标和约束见 m2。
本轮进程已全部退出；不继续依赖正在运行的 Editor。通用长路径、最早显示帧、完整源视觉与离线重开仍是独立 follow-up。

### P2 下一小步实现状态 / 用户测试门禁（2026-12-16）

已实现 Importer 的 resize/mip/pack 阶段及 `TexturePrepareProbe` CPU 诊断 executable；不改过滤、并发、预算与发布行为。
probe 线程局部 collector 与结果完全由自有 worker 持有；源 proof/header estimate 分开测量，无 GPU/Editor/实际 Loader 排队结论。
当前产物目录 `F:/AiluEngine/TestArtifacts/PS16-03/`。首轮新 target C1083（RapidJSON include path）已窄修；
已启动的最终 Debug 构建退出 0（TexturePrepareProbe / TextureExternalPreviewSmoke / ExternalTexturePrepareSmoke），静态 diff 检查通过。
用户随后要求“本轮实现完后等待我指令再开始测试”，之后明确授权“开始测试”。本轮测试已完成，不自动扩大到下一优化或整场景对照。
`PS16-03/decode.log` PASS 39 checks；`prepare.log` PASS 56 checks（本轮实际日志值，合计95）。
`probe/samples.json` 和 `analysis.json` PASS：8 cases、每条 preview/full 路径3次，共48 samples，独立源 hash复核均未变。
真实 4K 颜色图预览总 wall 中位数2973.872ms，其中源解码854.659ms、resize1526.870ms、mip33.998ms、两次源hash550.145ms。
同文件 linear 对照：总1685.727ms、解码832.249ms、resize310.576ms。该对照用于定位成本，后续优化仍须保留 sRGB 线性光过滤语义。
4K法线预览总2274.644ms，解码1169.998ms、resize366.053ms、两次源hash715.223ms。
旧 EXR 失败案例在6次调用中均按预期拒绝，不算成纹理导入成功。全部测试进程已退出，未启动Editor/GPU。
阶段为inclusive wall，独立中位数不相加；仅3次，首个4K sRGB预览范围2918.71–5466.49ms，有明显波动，无Release/整场景收益结论。
第一小步完成。下一步按 m2 做同二进制无录制对照，之后再选择过滤/预算/其他优化；本轮不改算法和预算。

### 剩余测试授权与最新范围（2026-12-16）

用户授权继续完成剩余测试；随后明确不重建完整录制组，并要求先不管后台升级、专注 preview_ready 速度。
保留旧 `PS16-02/s` 为本机参考，但其 Engine DLL 与当前部署不同，不能把差值全部归因于录制开关。
当前测试目录 `F:/AiluEngine/TestArtifacts/PS16-04/`；`nr` 无录制/默认采样 PASS，首次preview_ready 197.968s，End确认197.784s，
Blender generation106.862s；`light` 同二进制无录制/轻量采样 PASS，preview_ready 198.461s，End确认198.279s，generation83.821s。
`light` 使用 `--preview-only`，预览就绪即收尾；样本结束仍有292项后台升级，不等待且未将其算为本轮失败。
轻量模式仅改测试harness：RPC history_limit=1且request_id单调、所有timing samples保留、完整checkpoint最多每5s及结束写入；生产算法/预算未改。
后台升级和post-refinement结构/GPU捕获已从本轮范围移出，不自动启动；已有原图链证据保留。当前目标仍是预览就绪速度。

### 剩余预览测试结果 / Outcomes

`PS16-04/comparison.json` PASS：两组 Editor/Engine/Plugin/Blender/source/add-on/config hash及消息计数一致，原源与依赖未变，
所有自有进程exit0、共享配置恢复、D3D error0。两个组均记录84个预览失败，不隐藏、不视为完整源质量通过。
只比较预览前缀：默认/轻量 RPC中位数68.738/58.660ms，max3269.198/4481.255ms；预览就绪差值+0.493s，单次未观察到明显改善。
默认组退出时RPC日志含1579条（包含原图阶段历史），轻量组只留1条；日志字节数不作为同长度区间的速度对比。
轻量组 request_id=sample_count=891，bounded history及preview-only结束条件均通过；完整timing samples仍保留。
按最新范围可执行的剩余对照已完成；不重跑完整录制组、不继续后台链或GPU捕获。本轮未修改生产算法/预算。
P2仍OPEN：当前参考约198s，正在优化预览纹理准备/保留sRGB语义的过滤，不扩展后台升级。

### 整数比例缩图优化（2026-12-16）

已实现 RGBA8 整数比例区域核：sRGB LUT解码、double线性光累加、最终一次编码量化、alpha数值平均；非整数/HDR等fallback保持。
该BOX区域核与旧TRIANGLE不同，明确不要求旧像素逐字节一致。预算、并发、Full Transfer与发布规则不变。
`PS16-05` Debug定向构建通过；302 checks预览smoke、57 checks准备smoke通过；基础probe和paired-reference probe各48 samples通过。
初次跨运行总wall未改善且有环境波动，因此补同进程旧过滤参考，未在该阶段声称整链路收益。
paired 4K sRGB resize 128.343ms vs旧参考1435.691ms；1K sRGB49.274ms vs100.814ms，具体数据与权衡见
`Doc/performance/2026/2026-12-16-blender-preview-integer-area-filter.md`。
`PS16-05/shed` 无录制、轻量采样、preview-only 原生复测已 PASS，preview_ready 144.243s，之前light为198.461s，本次观测减少54.218s（27.3%）。
每侧仅一次，不称稳定Release收益；源/全部依赖、配置、消息计数、几何载荷字节一致，Engine DLL随本次优化改变。
原图不等待；仍84个预览失败，未隐藏。源与依赖未变、全部owned进程exit0、配置恢复、D3D error0。
`PS16-05/comparison.json` 已保存CPU参考、原生前后观测与源码/二进制/证据hash。所有测试进程已退出。
本优化小步实现/验证/性能笔记完成；P2的20s目标仍OPEN。下一步应根据当前预览临界路径处理解码/hash/Mesh/producer，不继续等待后台升级。

### 驻留维护小步 / Outcomes（2026-12-16）

分析PS16-05发现owner trim累计26.280s、558次扫描342194条记录；源码存在目录值复制、重复handle/state读取和无预算完整载荷统计。
已增加私有owner短借用FindRecord并用于trim/dirty refresh，复用resident entry，按当前预算决定压力测量；pin/grace/dirty/fence/最终淘汰检查不变。
Debug定向构建PASS，既有AssetResidencySmoke PASS198 checks，借用/预算回调路径独立源码审查通过。
证据 `F:/AiluEngine/TestArtifacts/PS16-06/`：首轮 `shed/shed/scene_0` FAIL，最终Scene UpdateGpuScene32.335s导致状态RPC超时，
无有效preview_ready成绩；最低可用RAM约79MiB，不能仅凭相关性断言根因。进程exit0、源/配置恢复、D3D error0，失败证据保留。
同二进制/相同门禁 `shed-repeat/scene_0` PASS，preview_ready162.855s；trim14.973s、586次扫描343723条记录，
相较原26.280s局部观测减少43.0%，但整体比144.243s慢18.611s；Mesh48.627s（derived25.295s）、render47.847s、hash21.071s也更慢。
不声称整链路提速或稳定Release回归；本轮只证明局部维护工作减少，20s/P2仍OPEN。
comparison.json审计PASS且performance_verdict明确NO_OBSERVED_WHOLE_PATH_GAIN；前后源/全部依赖、配置、add-on、消息计数、几何字节一致，
84预览失败保留、292后台升级不等待；全部owned进程exit0、恢复通过、D3D error0。前后Editor/Engine/Plugin因依赖重建改变，优化后两轮hash一致。
性能笔记：`Doc/performance/2026/2026-12-16-blender-preview-residency-observation.md`。
当前部署最新有效观测162.855s，同时保留144.243s历史参考；不删除/覆盖失败和较慢样本。
下一步优先Mesh/BVH：BuildRange逐内部节点重复分配五个数组，可构建期复用；需先实现精确节点/重排索引/遍历等价验收，不跳过派生数据。
该下一步尚未实施；本轮代码与最小充分验证已收尾，不扩展后台升级或整场景捕获。

### BVH scratch复用 / 本轮收尾（2026-12-16）

驻留优化未体现整链路收益后，继续实现直接阻塞Mesh导入的BVH BuildRange工作区复用。
Build调用局部scratch首次binning才分配五个数组，父节点完成分割后子递归复用；不改SAH/partition/节点/索引算法、Builder布局或线程权限。
`PS16-07/build.log` Debug定向构建PASS，Engine产物与Editor部署DLL hash一致。
`bvh.log` PASS827 checks，覆盖独立primitive覆盖/tight bounds/射线oracle、确定性、小fixture节点预期及多bin/leaf设置；
`material.log` CPU trace/path消费者PASS106 checks。有限测试不是所有输入的旧/新逐字节证明；没有复制旧算法作为oracle。
native尝试被preflight阻挡：其他任务Editor PID46656已打开，未启动本轮native进程、未改配置。
用户明确选择“保留该Editor，先汇报已完成测试和热点”，因此结束测试尝试，不结束该实例、不再开始其他优化。
`PS16-07/summary.json` PARTIAL_VALIDATION；BVH后的native/整体收益UNMEASURED，不将原162.855s算作新部署成绩。
性能笔记：`Doc/performance/2026/2026-12-16-blender-preview-bvh-scratch.md`；原生最新有效数据仍为BVH前PS16-06/shed-repeat。

剩余热点（BVH前inclusive wall，嵌套与跨进程区间不相加）：Mesh48.627s（derived25.295s、decode11.232s），
producer instances31.219s（static merge17.948s），world23.182s，Main source hash21.071s/796次；
多帧render47.847s、trim14.973s也是维护成本，但不是GPU busy或固定单帧耗时。
已有4K importer probe中decode约760ms/1056ms（sRGB/normal），两次hash485ms/592ms，resize128ms/180ms，非native临界路径测量。
整数RGBA8快路径已减少中间图，估算仍32B/source pixel；约644MiB的4K请求在256MiB普通额度外独占，预算估算与准入是待核实候选。
下一步先补当前BVH部署native观测，再按真实临界路径选择decode/预算估算/source proof复用或producer，不自动实施；20s/P2保持OPEN。

### Mesh批量解包与World直传 / 最新用户测试门禁（2026-12-16）

用户授权Mesh保持协议、批量解包和减少重复拷贝，完整数据扫描默认关闭；明确不继续修改BVH算法。
已实现只读PayloadView + Mesh::CreateFromStreams：包结构/长度/计数检查始终保留，四条float32与indices直接填最终Mesh owner数组。
`AILU_BLENDER_LIVE_LINK_VALIDATE_MESH_DATA=1`在Plugin加载时启用完整finite/index扫描，默认关闭；RPC/日志显示设置。
index访问保护融合原bounds遍历；VB/IB独立backing保持异步寿命，不保存packet指针。正常codegen仅更新Mesh.gen.h行号宏。
用户另行授权World简单图直接转换子代理，并要求只读静态分析render_frame；详见相应性能笔记，渲染路径未修改。

新测试门禁之前已完成：`PS16-08/build.log` Debug定向构建PASS，Engine/Editor/Test DLL hash一致；
parser1348 checks、Mesh cache回归PASS、独立offscreen Mesh/VB/IB一致性与源包释放寿命67 checks PASS。
World早期版本合成10 checks PASS，最后识别边界/延迟加载修正的状态以World笔记为准，不将早期结果覆盖后续改动。
用户随后明确“全部完成后停止先别测试，等我命令”。从该指令起，不再启动任何构建、smoke、Blender/Editor或native性能测试，
仅完成静态审查、实现边界收紧与文档归档。整场景预览复测尚未开始，本轮整体收益UNMEASURED，20s/P2保持OPEN。

render_frame静态结论：旧观测47.847s/2574帧=18.59ms/帧，含RenderPipeline调用线程的帧槽获取、剔除/等待、graph记录、提交；
非GPU busy，Present/资源/Scene/Editor更新单独计时。下一步需细分等待/记录，而非据此关闭渲染或改变质量。
性能笔记：`2026-12-16-blender-mesh-bulk-ingestion.md`、`2026-12-16-blender-world-direct-import.md`。
Current Milestone仍M4-P2；Next Step为等待用户明确测试命令。收到后先验证最后World识别修正，再按可用独占窗口补preview-only原生观测。
World改动目前仅在仓库add-on源码，未覆盖AppData中已安装的旧add-on。后续native应使用仓库addon operator（不加--installed-addon），
或受控同步安装目录并核验实际loaded module SHA256；否则旧installed-addon结果不覆盖本次World快路径。当前不进行部署或测试。

### 恢复测试 / 用户已修改BVH懒构建（2026-12-16）

用户重新授权运行测试。先核对当前Mesh/Renderer/Scene/JobSystem/Artifact改动，再集中build-debug定向构建通过。
`PS16-09` parser1348、cache、BVH827、heap/artifact41、Mesh内存88、offscreen ingest67通过。
SceneInvalidation原148项通过后，补充两worker/两个不同Mesh的Job派发分支、共享去重、禁用和幂等性回归，最终152项PASS；
该测试不证明同时执行或GPU软件光追切换画面正确。
World首轮FAIL：RNA声明默认值与节点初始化值不同；保留world.log/world-diagnose.log，窄修后world-fixed22项PASS。

The Shed仓库addon operator、timing-only、lightweight、preview-only原生PASS：preview_ready118.9206s，
对比PS16-06/shed-repeat162.8546s减少43.9340s（27.0%），只是单次Debug观测，非稳定Release结论或单机制归因。
源/依赖/Engine配置、消息计数、几何字节一致；Editor/Blender exit0、配置恢复、源不变、D3D error0。
84预览失败维持，292后台原图不等待；已核验实际loaded modules，除world_sync.py外内容与旧installed组一致。
完整审计与来源/二进制/证据hash：PS16-09/comparison.json。

当前两个明确缺口：
- LiveLink UpsertMesh默认build_derived_data=true，普通Apply虽懒构建，显式factory契约仍建476次BVH（11.636s）。
  本轮没有擅自更改创建策略；Mesh upsert18.570s，批量复制计入CreateFromStreams13.484s，decode2.815ms不是全部搬运成本。
- World仍Cycles回退18.766s。只读检查确认goegap_1k.hdr加Group Input强度8、Mapping Z旋转-4.8的组封装，
  当前matcher拒绝GROUP；简单HDR判断本身正确，缺的是组参数解析。检查disposable副本，未改原blend。

其他剩余inclusive热点：render_frame44.563s/2789帧、Main source SHA16.882s/796次、trim12.043s、preview tick18.055s，
嵌套和跨进程重叠，不相加；native worker decode/预算等待仍无独立临界路径归因。
本轮测试与缺口定位收尾，所有自有进程已退出。P2/20s仍OPEN；下一步需处理上述LiveLink显式构建与World组封装，未自动开始新优化。

### 两项缺口修复实现 / 用户暂停构建

用户已要求修复两项。LiveLink UpsertMesh移除即时derived参数，所有创建统一传false；保留通用Engine factory显式契约与消费者按需构建。
World加入有界Group接口、常量/CombineXYZ及Generated→Mapping Z旋转解析，实际TheShed副本识别HDR/强度8/旋转-4.8。
PS16-10/world-group-r3的非恒定图正负旋转Cycles对照通过；首次VECTOR没有Location的失败及空图fixture问题均保留并修正。
Test/BlenderMeshIngestSmoke补充源包销毁后延迟构建、IB修订上传/ready与最终CPU数据一致性，尚未运行。
集中build-debug提交后，用户明确“先暂停构建，另一个会话正在进行gltf的拓展工作”。自动审批按此指令拒绝CreateProcess，
本轮新构建未启动，没有终止或干预其他会话进程。所有后续构建/测试/原生观测暂停，不重试。
当前两项源码修复已保留，C++与新增GPU过渡检查未编译/运行，整体收益未测；等待用户恢复指令。
恢复时须重新检查gltf会话合入后的Mesh/API状态，不能沿用暂停前已编译产物作为最终代码证据。

### 恢复构建测试 / 两项缺口验收（2026-12-16）

用户明确恢复构建测试，并豁免已在其他会话验收的glTF测试。重新核对glTF合入后的Mesh/API签名仍兼容。
PS16-11集中build-debug定向构建PASS；parser1348、Scene懒构建/Job152、offscreen ingest105项PASS，
新增后者覆盖源包销毁后的延迟BVH、IB修订上传ready、wrapper身份和新旧入口数据一致性。
World源码及测试hash与PS16-10/world-group-r3通过版本一致，复用35项正负旋转/Group合成证据，未无理由重复Cycles全组。

The Shed仓库addon operator、timing-only/lightweight/preview-only原生PASS：preview_ready93.8917s，
前一观测118.9206s，单次Debug观测减少25.0289s（21.0%）；20s仍OPEN，非稳定Release或隔离单机制收益。
验收关键计数：Mesh BVH构建0次、无software-RT按需构建请求，World direct=1/cycles=0。
Mesh upsert18.570→7.443s，CreateFromStreams13.484→1.950s；World18.766→0.252s（direct conversion0.224s）。
源/全部依赖、配置、消息数、几何字节一致；Editor/Blender exit0、配置恢复、源不变、D3D error0，所有自有进程已退出。
84纹理预览失败不变，292后台原图不等待；未把审计/就绪PASS当作全场景视觉验收。
comparison.json保存关键计数断言、全部来源/二进制/证据hash，根汇总在PS16-11/summary.json。

本小步两个缺口均在当前预览配置通过验收；其他软件光追模式仍应按需建BVH，不能把本次0次外推到所有渲染模式。
剩余inclusive热点：render_frame32.935s/2114帧、source SHA17.975s/796次、trim12.968s、preview tick18.118s；
区间重叠，不相加，worker解码/预算排队未独立归因。未自动进入新优化，M4-P2/20s和全源质量仍OPEN。

### 纹理 worker 分段统计 / 真实纹理局部测试（2026-12-16）

按用户要求补齐生产 worker 的两次 SHA、源解码、解压、缩图、mip、pack，以及 setup/admission/pool/worker/completion 五段。
worker 本地 collector 经不可变 completion 归并，status 每票可查，Loader 累计与 Live Link RPC 暴露统计；不改变预算、过滤或 proof。
PS16-12 定向 Debug 构建通过，smoke 81 checks、sRGB/过滤 302 checks、7 张真实材质纹理三轮三模式共 63 samples 全部通过。
生命周期误差最大 9µs，跨调度 artifact 一致；实际使用 EXR 保留两条 importer/header 预期失败，不计入成功 worker。
源纹理/原 blend/副本哈希不变，Engine/Test/Editor DLL 一致，自有测试进程退出；未启动 Editor、未改共享配置、glTF 继续跳过。

63 次 worker 累计 69.013s：解码 37.896s/54.91%，两次 SHA 18.409s/26.68%，缩图 10.267s/14.88%。
逐项大 PNG worker 1.09–2.09s，4K JPEG 0.35–0.39s；数据为 Debug 局部诊断，不外推到整场景。
7 图批量及时 Release 中位 7.868s，压力 Release 中位 7.737s，所有批次 peak_running=1、peak_queued=6。
六张 4K 估算 532–669MiB 均需独占，末图准入等待约 6.022s，pool 等待约 0.1ms；工作集准入是本样本明确串行因素。
累计准入等待 164.774s 跨票重叠，不能加到场景或 batch wall。当前没有修改额度；需核实 codec/真实峰值后再决定是否降低估算。

结果与来源：PS16-12/summary.json、analysis.json、probe/samples.json、run.json、selection*.json。
性能笔记：`Doc/performance/2026/2026-12-16-blender-texture-worker-timings.md`。
本轮统计与局部测试收尾；最新 native 仍 PS16-11 的 93.892s，未宣称整体提速，P2/20s 和完整质量保持 OPEN。

### 实测峰值 / 预览工作集与 Ready 分开计费（2026-12-16）

用户继续授权核实内存峰值、优化估算及准入。PS16-13 先保留旧 DLL/probe，再用独立进程门禁与 Windows private/working-set high-water 测量。
显式源图峰值约两份 RGBA8/128MiB，含首次执行开销的逐项 4K private 增量约 148–229MiB；不能把初始化基线当纹理缓冲。
整数 WIC 预览估算改为 16B/source pixel +64B/output pixel +一倍文件 +16MiB，4K 约 290–359MiB；非整数/其他格式及原图仍用旧模型。
预览预算有界 768MiB、最多四派发、单项最多2GiB；原图/已持有原图额度的混合批次维持256MiB，超适用预算明确独占。
Ready preview 退还临时工作集，仅收 artifact 容量/元数据/64KiB，到 Release/Cancel 才释放；原图 Ready 策略不变。
保留源 lease/双 SHA、mount/epoch、sRGB 线性光过滤；worker 不修改 owner 计数。

定向 build-debug/最终增量构建 PASS；admission smoke107、preview310 checks 和优化后真实源91次准备 PASS。
覆盖估算分支、Ready退额幂等、保留后续准入、混合预算、独占/取消/Unmount/Drain、proof与sRGB oracle；跨调度 artifact 字节一致、最终归零。
两 worker 三轮批次中位5.046s/5.083s（及时Release/保留），旧A9.512s/10.211s、旧末次A及时11.816s；
四 worker中位8.295s/6.231s且波动大，不称四worker更快或稳定Release提速。新准入初始两张4K加1K，派发峰值3，实际并行受pool限制。
最后图两worker准入等待6.283→3.148s；保留结果无需旧版每轮六次压力释放，七图Ready额度仅10.939MiB，最终0。
新最大估算753.20MiB<768MiB；进程private峰值相对门禁增量约368MiB，旧约150MiB，是以有界内存换并行，未减少实际进程峰值。

源/原blend/副本不变，Engine/Test/Editor DLL hash一致，所有自有进程退出，未启动Editor或改共享配置；glTF继续按用户要求跳过。
PS16-13/summary.json、analysis.json、run.json、baseline-gated/optimized及batch-*保存完整数据；性能笔记为
`Doc/performance/2026/2026-12-16-blender-preview-memory-admission.md`。
private增量包含首次初始化/allocator漂移，1K单项增量也可能超过每票估算；调度估算不构成全进程/任意WIC硬上界。
本小步实现与局部验收完成，不自动扩展codec/后台升级；最新native仍93.892s，尚未在新部署复测，P2/20s保持OPEN。

### 首次冷预览免SHA / 全量驻留观察合批（2026-12-16，实施完成、未测试）

用户授权实现合批与首次全量免SHA，随后明确“实现完成即可，不需要测试”。本轮没有启动构建、smoke、Blender或Editor。
Engine新增owner-only驻留观察token，普通无预算扫描批内合并、最后token结束于下一稳定Tick观察；force/启用预算路径保持，
dirty/pin/版本/依赖仍立即生效，grace观察重建，Unmount/shutdown清token且旧token不重用。
LiveLink成功Begin持有scope，直到End应用、几何已Present且预览材质全部绑定后结束；失败/reset/断线/scene与mount变更均收尾。

首次Begin尝试消费cold机会，限当前Preview全量模式；批次GUID+路径+recipe去重，文件读租约保持到ready/reset，
不算源SHA和跨批snapshot复用SHA、不将空digest当已验证内容，后续同步与增量仍严格。
worker新增显式read-lease preview策略，保留文件身份/头部/形状/预算/结构检查；后台原图仅在真正ready后worker计算并核对双SHA。
World复用原图队列取回真实proof并沿同GUID发布；未验证deferred外部源不能保存，需严格原图重发布。
sRGB线性光缩图未修改，普通Full Transfer维持严格证明，不改协议/磁盘schema。

静态审查修正提前派发原图、End后增量混用cold策略、失败Begin遗留旧scope以及材质失败未释放scope。
新增/更新四份回归源码但均未编译运行；不能报告测试通过或当前性能收益。当前交付为代码+静态审查+文档，20s/P2仍OPEN。
性能机制、权衡及待验证项：`Doc/performance/2026/2026-12-16-blender-first-sync-maintenance.md`。
后续按用户新指令安排验证，不自动启动测试；最新原生93.892s仍是旧实现PS16-11观测。

### 当前工作区编译与快速预览复测（2026-12-16）

用户明确要求“优化了一些，编译一下测试快速预览的效率”，据此恢复构建与验证。
`PreviewEfficiency_20261216_01/build-retry.log`定向build-debug通过Editor、Engine、AiluBlenderLiveLink及四个相关CPU目标。
首轮被既有颜色分级UI两个缺少tooltip实参的调用挡住；仅补空参数，原失败build.log保留。
AssetResidencySmoke214、ExternalTexturePrepareSmoke161、BlenderLiveLinkReuseSmoke110及AssetDeferredCreationSmoke通过，glTF未测试。

`F:/AiluEngine/TestArtifacts/PE16-n01/s/scene_0/summary.json`原生PASS，采用仓库addon operator、timing-only、lightweight和preview-only。
加载并连接后触发：首次观察preview_ready18.172795s，sender drain+Engine End18.177946s；启动/复制/hash准备和录制依赖IO不计入。
此为单次Debug本机观测，不与异机历史94s比较，不声称稳定Release或最早GPU显示帧。
Blender生成13.905s、后续drain0.653s；Engine Apply累计3.009s、Mesh upsert2.520s、RenderFrame累计8.269s；包含/并发区间不能相加。
冷预览read lease免hash378项、read-lease准备ready292项、trim观察延期587次，trim累计0.010909s；World direct1、场景集中提交1、GPU Scene重建1。
预览材质待绑定0；84个EXR预览失败，294个原图升级未等完，full_resolution_ready=false。未据此通过完整视觉或离线保存验收。
Editor/Blender均exit0、12个共享文件恢复、原blend/全部依赖不变，Apply/commit/queue/D3D原生日志错误0。
完整审计及binary/source/evidence SHA：`F:/AiluEngine/TestArtifacts/PreviewEfficiency_20261216_01/verification.json`，11项通过。
发行zip发现world_sync.py落后于实测源码，保留旧包到本次F目录后重新打包；24模块源码/zip一致，未改用户Blender安装及偏好。

### 84 个 DWAA EXR 预览失败修复（2026-12-16）

用户明确要求排查并修复84个EXR。实际84图全部DWAA/compression8、单部件scanline HALF、sampling1：79张1024²、4张2048²、1张4096²。
TinyEXR在ParseEXRHeader就拒绝此压缩，Estimate因此失败；不是源图过大。已用固定SHA的OpenEXR3.3.5/Imath3.1.12/libdeflate1.18静态依赖替换生产EXR路径。
真正header-only准入与解码共享校验，FLOAT Slice直写RGBA32F，不增加全图副本；原图与预览均修复。保留flat tiled/任意单通道RGBA复制，
UINT正确转float、非零窗口、Unicode路径及现有并发/工作集上限；每文件禁用额外codec worker。两次header读取需核对window/channel防源改写越界。
纹理importer version 2→3，使旧DDC失效，不改schema/协议/R8/烘焙范围。依赖构建已隔离Imath的Debug后缀缓存写入。

Engine/Editor/Plugin定向Debug与三个测试目标构建通过；EXR118cases/5303checks（含全部84真实源+四路并发）、旧解码101、预览310通过。
早期依赖命名/新测试include及双CR日志解析失败产物保留，均修复后定向重跑；未重新跑无关/glTF套件。
`F:/AiluEngine/TestArtifacts/EX16-n01/s/scene_0`原生PASS，sender drained+当前run/PID Engine End关联审计PASS。
首次preview_ready18.630750s，texture_failures=0、pending_materials=0，原图待378且未等待，full_resolution_ready=false。
单次Debug owner遥测达到20s数值门槛，不代替首个GPU像素/完整视觉/稳定性能验收；旧18.17s缺84图，不能宣称同工作量性能收益。
Editor/Blender exit0，12项恢复、原blend/全部依赖不变、原生日志错误0，Engine/Editor/Test DLL一致。
总审计 `ExrPreviewFix_20261216_01/verification.json` 8项通过；此84图修复小步完成，P2完整视觉、全质量/离线重开与完整M4保持OPEN。
性能机制、权衡和证据：`Doc/performance/2026/2026-12-16-exr-dwaa-preview.md`。

### 大EXR工作集与准入公平性（2026-12-16，指定小步验收完成）

用户授权先测实际峰值、优化估算/顺序，再跑相同快速预览。产物 `F:/AiluEngine/TestArtifacts/EX16-adm/`；原生对照为EX16-n01的18.630750s、失败0。
保留c58cafcd开头的旧Engine及仅编译的既有ExternalTexturePrepareProbe到baseline-runtime，生产改动前完成独立进程门禁/Windows high-water测量。
两个4K EXR各2进程，private绝对峰值526–528MiB、相对门禁增量275–314MiB；补测2K增量88–98MiB、1K增量31MiB。
门禁之后仍含首次codec/worker/allocator初始化漂移，不是纯codec malloc上界。四图旧版批次三轮约1.34–1.45s，数据在baseline-batch-02。
早期batch监控脚本误展开清单为单图，baseline-batch保留为无效对照；修复嵌套清单后重新执行，不能使用其0.30s作四图成绩。

实现中：仅scanline HALF ZIP/DWAA、1K/2K/4K方图→512采用20B/source pixel+64B/output pixel+file+32MiB，4K约372–377MiB；
其他codec、tiled、FLOAT/UINT、形状、尺寸、preview尺寸及原图保留旧模型。额度仍768MiB/4并发，普通original256MiB、单项最大2GiB独占不变。
preview最多被4次后发preview成功准入绕过，再形成仅约束preview的排空屏障；ordinary original继续原规则，防止保留Ready original的依赖循环。
不撤销Ready额度，不承诺caller不释放Ready或original流量干扰时的绝对wall上界。
最终Debug构建、准入213、EXR119cases/5341checks（实际84源）、preview310通过。
优化后同四图批次三轮中位1.406038→0.840867s（约-40.2%），reservation1057.27→748.95MiB、在途准备峰值2→3；
绝对private545–548→785–786MiB，是有界并行增加内存，不是降低实际峰值。单图4K绝对private仍526–527MiB，与旧版基本相同。
最终Engine4958bf10开头，原/新runtime与provenance、单图和batch原始高水位保留。
`EX16-n02/s/scene_0`原生PASS，首次preview_ready17.916394s，前18.630750s，单次约-0.714s/-3.8%；失败0、待绑定0，原图待378未等待。
最长单项准入9.877788→2.119639s，累计准入80.408616→65.128779s（跨票重叠，不是可相加wall）。Blender外层14.097→14.081s，
worker累计35.743→36.280s，没有codec提速结论；两张4K EXR退出Top10，新拖尾主要PNG。实际native reservation峰值767.64MiB<768MiB，最多4在途。
全Editor 1秒采样private峰值8.31→8.11GiB，不是全进程真实峰值降低证明；CPU独立进程高水位才是本轮EXR工作集测量依据。
sender/本次run/PID Engine End关联审计PASS；Editor/Blender exit0、原源/全部依赖不变、12项恢复、原生日志错误0；verification.json十项通过。
性能笔记 `Doc/performance/2026/2026-12-16-exr-workspace-admission.md`。本指定小步完成，完整M4/稳定性能/视觉/后台原图与离线重开保持OPEN。

### Blender用户安装副本更新（2026-12-16）

用户反馈连接即自动Full Sync。Editor/Engine/LiveLink DLL与EX16-n02一致，但APPDATA Blender5.0 addons副本仍为旧代码，
旧addon._timer在首次连接直接object_sync.full_sync；前述native通过仓库源码operator，未覆盖用户旧安装路径，部署差异已确认。
用户明确授权直接更新并保留场景/偏好。本轮以发行ZIP840818a9开头替换已安装ailu_live_link，24模块与源码逐文件一致；未改协议/版本握手。
旧目录只读导致跨卷移动清理失败，完整原ZIP已提前保存；重新解包并核对旧manifest后才清理仅本任务临时旧目录，未动已有历史备份。
原版完整备份 `F:/AiluEngine/TestArtifacts/BlenderAddonUpdate_20261216_01/previous-addon.zip` 与previous-addon-verified；全部5项偏好配置前后SHA一致。
当时无运行中的Blender，未关闭用户进程、未打开/保存用户场景。独立factory Blender实际从APPDATA新模块注册，
假transport连接/重连不导出、未授权不flush、显式preview请求分派、factory场景不变与unregister共8checks通过。
此为已安装模块callback smoke，不替代新一轮真实场景/GUI同步；源代码与发行包已与此前真实预览验证一致。
installation.json、runtime-check.json与verification.json保存安装和行为证据，最终PASS；下次正常启动Blender加载新版。

### Shot_01快速预览外观排查（2026-12-16，诊断完成，未修复）

用户提供The Shed Shot_01引擎截图：大量白色颗粒、材质/亮度与Blender差异明显。当前源SHA仍fe6294a8开头。
本轮仅诊断，不改production代码、用户场景/相机/偏好或其dirty shader；不将之前17.92s的就绪遥测当视觉质量通过。

独立CPU后台bpy检查当前原源节点并调用真实preview exporter：
- shed/greenhouse dust是Emission+Transparent Add Shader，Strength接Fresnel/Gradient/Math；preview却输出alpha1、blend/test皆false、固定strength14.8。
  这是白色实体颗粒的强解释；尚未做Engine dust-off/corrected GPU A/B，不能声称已完成视觉修复。
- preview roughness/metallic均发原ARM路径；Standard shader两个slot均采R。木架源B=0、G采样均值.908，误读R均值.532；木板B=0、G=.905、R=.404。
  数据为原图256²规则最近邻网格采样，不是全像素统计；已确认实际导出丢G/B选择。
- preview早退在PlanChannels/ExportChannelValues之前，不发UV transform，也忽略普通Normal Strength等信息；砖墙Mapping Scale为(1.5,2,2)。
- 当前源Filmic/sRGB/None/EV0/Gamma1，接收端只接受Standard/AgX，Filmic停用来源PP。显示管线不匹配已确认，
  但原截图最终effective PP/环境选择无法由当前会话确认，整体过曝不能仅据截图全部归因。

用EX16-n02保留的同SHA隔离副本生成Shot_01 Cycles CPU16spp/960x540参考，另输出CPU OIDN降噪版，保留源Filmic；未保存blend。
此为明确标注的CPU Cycles诊断参考，不是Eevee或高采样golden。原始源码只读与真实export-payload为本轮最高确定性证据。
用户原Shed Editor会话已结束；只读查询新会话发现已切换其他场景，没有改回或捕获无关GBuffer。未绕过existing-process GPU验收门禁。
因此没有三图Eevee/GBuffer/final视觉报告或受控GPU修复验收。完整M4视觉质量保持FAIL/OPEN。

证据 `F:/AiluEngine/TestArtifacts/ShedVisual_20261216_01/`：source-inspection.json、arm-channel-analysis.json、assertions.json、
summary.json（材质保真FAIL，diagnosis完成）、run.json、restoration.json、用户截图及CPU参考PNG。
后续优先让preview复用二维处理/逐通道路由与UV变换，再处理透明发光dust，之后匹配显示管线并做相同Shot_01的受控GPU对照。

### Shot_01 材质修复继续执行（2026-12-24，验收进行中）

用户授权修复 preview 通道/UV、灰尘透明发光，并保持 20s 目标；已确认保存关闭原会话。恢复时 HEAD 为 cc73183d，用户说明其他模块变动不影响本任务。
此前 producer/receiver/shader 实现已在当前源码；本机旧 SHP16-b01、ShedVisual_20261216_01 产物缺失，不能当成本轮可复核图像。
原场景仍为 I:/Downloads/the_shed/the_shed.blend，SHA fe6294a8 开头；D:/blender5.0/blender.exe 5.0.1 可用。

本轮补修：preview 二维规划成功时保留 Math 乘法链的图片来源；UV metadata proof 与 peer capability 分离后显式拒绝旧 peer；
TexCoord override 控制对象的 matrix_world 进入 dirty 轮询；专用 dust pass 显式保留目标 alpha，并适配当前 RGB medium transmission 接口。
不增加 R8、逐 mip streaming 或一般节点编译，不覆盖用户原源/偏好/无关 dirty work。

定向 build-debug 的 Editor、AiluBlenderLiveLink、BlenderLiveLinkReuseSmoke、SamplerSmoke 已通过；CPU receiver 174 checks、dust helper 117 checks 通过。
当前 Editor B00C9976、Engine 95803EDF、LiveLink 13D13029 开头，完整 hash 在 ShedPreviewFix_20261216_02/build-provenance.json。
实际 producer 专项、Sampler GPU、安装副本更新、独立 timing-only 与 Shot_01 捕获/参考对照仍在执行；不得把源码或构建通过写成视觉/20s PASS。
由于旧基线丢失，在替换现有安装副本之前以当前同一引擎重新采集旧 producer 基线，产物 SHP24-b01。
性能机制与证据等级见 Doc/performance/2026/2026-12-24-blender-preview-material-routing.md。

### Shot_01 指定修复 Validation / Outcomes（2026-12-24）

指定实现完成：先前通道/UV/dust路径保留，本轮窄修 Math-only 来源、旧peer UV错误、控制对象dirty轮询、dust alpha和当前RGB介质透射。
Debug Editor/Plugin/直接测试目标构建通过，接收174、表达式117、真实bpy producer38通过，Sampler实际GPU及五组栅格数值分析通过。
早期producer01真实找图失败和02测试隔离失败保留，修复后producer05通过；glTF及无关测试未重跑。

安装副本从24更新到25模块，源码/zip/安装逐文件一致；旧完整副本备份在ShedPreviewFix_20261216_02/installed-addon-before.zip。
发行zip SHA e22e503f开头；5项偏好和原源/依赖不变。最终 Editor 04445FFE、Engine95803EDF、LiveLink13D13029、dust shader0166EB4B开头。
相机API增加已有ReverseProjectionX的可选布尔get/set并恢复，未改渲染坐标或源相机。其定向Editor重编通过。

旧记录SHP24-b01原生录制成功，原SceneView投影镜像不用于AB；SHP24-b02用该完整记录在最终引擎重放并捕获正确投影。
SHP24-a01由更新的实际安装副本重新原生同步。实际1536×768、vertical FOV53.701626°、相同pose/VP及X翻转；
220项运行时材质/包/捕获检查全通过、基线26项已知错误保留；GBuffer和FinalBlit各三连续实际帧，manifest/selector/session/尺寸与相机恢复通过。
两组均先等preview_ready、失败0/待绑定0；捕获时before/after仍待331/289项原图，混有升级后纹理，不是严格固定512像素benchmark。

Eevee参考04有效：1536×768，实际投影与Engine绝对尺度误差<3e-7，保留Filmic，399 FILE最大512；16个UDIM图像26tile原生分辨率且路径验证。
退出0、纹理创建错误0；原blend/副本未保存且SHA不变。参考01媒体模式、02未重定位UDIM导致缺图、03过严TILED预检的失败产物保留。
实际目视：原大块悬浮白色不透明颗粒消失；整体仍偏亮，墙面与残余高亮有差异。当前log明确Filmic unsupported，首tile和其他节点/normal近似仍在，
不能将剩余像素差异全部归因到某一项；完整源视觉保持FAIL/OPEN。

独立纯计时：SHP24-t01首次owner preview_ready20.802427s（20s门槛FAIL），SHP24-t02为17.980918s（门槛PASS）。
均installed-addon/gated/visible/timing-only/lightweight/preview-only，纹理失败0/待绑定0、原图378项未等待；源码/场景/当前二进制/配置一致，OS cache未控制。
首轮render_frame累计8.827s/max2.234s，第二轮6.977s/max.109s；material_parse_bind累计1.483/.537s，worker累计34.774/34.885s。
仅表明首次使用/渲染及主线程停顿差异，不能据此给具体shader归因或相加成wall；保留首轮超标，不声称稳定20s或整体性能提升。
首GPU显示帧仍未用相同同步时钟测量。当前20s数值最新达到，稳定性能门槛保持OPEN。

最终19项provenance/恢复审计通过：五轮runner均PASS（完成/退出/恢复，不含另列性能与视觉门槛）、全部自有进程退出0、共享状态恢复、原生日志D3D error0。
报告及四张实际图：F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/visual-report.md；verification.json与material-assertions/assertions.json保留原始判据。
性能笔记已更新实际机制、证据等级和边界。本指定修复与对照小步收尾；下一步为显示管线/UDIM等剩余差异的分通道定位，稳定20s与完整M4/持久化另验，不自动扩展本轮范围。

### 整体偏亮/墙面后续任务交接（2026-12-26，PAUSED）

用户随后授权继续修偏亮/墙面、分别确认显示/光照/UDIM影响并保持20s，最后Shot_01对照；本轮当前又要求“整理一下交接文档”，据此暂停实施/构建/测试。
完整状态与可复制继续提示词：[HANDOFF-shading-20261226.md](HANDOFF-shading-20261226.md)，细化计划m2-shading-parity.md。

只读事实：旧来源Filmic被拒后无global PP，resolver为None而非ACES；源Sun50/三AREA117.81、World8，未发现能量单位错误证据；
源无volume但Engine内建Fog仍可运行。两砖墙是FILE，source/wire/实际binding及UV一致，黑块GPU成因尚未定位；木板丢diffuse*ARM.R，屋顶/木条存在真多tile首图复用问题。
CPU证据：ShedDisplayLighting_20261224_01与ShedUdimDiagnosis_20261224_01，源SHA未变。

当前HEAD15f8bf0d（启动时cc73183d）。Filmic固定LUT/模式4（cee1be9a）、AO/UDIM/source同步（65516131）及Sun半角已存在源码，不能再按“尚未写”恢复。
但没有本小步当前二进制的完整专项验收；SamplerSmoke仍有256字节旧布局断言，场景范围无雾override未实现。当前约155项dirty全部保留，
LiveLinkSession/LiveLinkStaging四处FovH→VerticalFov衔接也保留。当前26日二进制SHA及其与24日旧验收的版本边界见交接。

分因素GPU尝试SHD24-d01=FAIL：Diagnostic property is not inspectable: PostprocessVolumeComponent._is_global。
shading_result.stages=[]，不能宣称None/ACES/AgX/Sun/IBL/Fog对照完成。restored=true、共享恢复失败0、自有进程退出，Editor0/NodeCapture1。
后续先修正确的typed Automation字段/诊断接口，不吞检查；当前无新视觉通过证据。

部署差异：发行ZIP仍e22e503f开头旧包；源码26.py、安装25.py，7模块内容不同且preview_udim缺失。以后验证后重新打包/备份更新安装副本，不能只重编DLL。
原blend交接重hash仍fe6294a8...c6e1。交接时无Editor/Blender/SamplerSmoke，无活跃子代理；本次仅文档与只读核对，不继续修复/测试或部署。
旧20.802/17.981s与220checks仅上轮版本事实；当前外观/稳定20s/完整M4保持OPEN。性能笔记追加后续源码机制和未验证边界。
