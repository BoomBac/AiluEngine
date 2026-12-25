# M4-P2：The Shed 分阶段就绪与剩余瓶颈

## Implementation / Scope

最新指定小步（2026-12-24）实施及验收完成：preview 保留原图并发 per-slot UV / roughness、metallic 通道和有限乘法因子；
受限白色 Transparent + Emission 图使用专用加法 pass，保留 alpha/不写深度，运行时求 Fresnel/ramp/控制空间；控制对象变化重发材质。
能力不匹配显式拒绝，Math-only 图与旧peer UV策略回归通过；不做R8/通用节点编译/完整UDIM/普通normal强度。
当前源为 I:/Downloads/the_shed/the_shed.blend，SHA fe6294a8 开头；旧 D:/Downloads 路径仅为下文历史记录。

构建、receiver174 / helper117 / 真实producer38 / Sampler GPU与五组数值分析通过；安装副本25模块逐文件一致、5项偏好不变。
Shot_01 before/after同最终Editor/Engine/LiveLink、1536×768/FOV53.701626/ReverseProjectionX=true，220项runtime/capture检查通过。
先等待preview_ready再捕获，GBuffer/FinalBlit各3连续实际帧且恢复相机。源Eevee参考有效；旧原生包通过replay重采正确投影基线。
大块悬浮白色实体颗粒已消除；整体亮度、墙面与残余高亮不判完整视觉通过，Filmic与首tile/其他近似留待后续。

SHP24-t01 / t02独立纯计时为20.802427s（超过门槛）/17.980918s（达到），失败0、待绑定0，原图378项未等。
首GPU像素计时与稳定多轮性能保持OPEN，不只挑选第二次。恢复/provenance审计19项通过；本次指定材质修复已完成，完整M4仍OPEN。
报告 `F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/visual-report.md`；性能机制与边界见 `Doc/performance/2026/2026-12-24-blender-preview-material-routing.md`。
以下为历史指定小步，冲突时以此段及progress最后记录为准。

最新指定小步（2026-12-16）已完成：基于独立CPU峰值收窄大EXR工作集，并限制最多四次后发preview绕过，ordinary originals不受屏障阻断。
EX16-n02真实preview_ready17.916394s、纹理失败0、待绑定0；原图378项未等待。最长准入9.878→2.120s，预算/并发上限不变。
独立四图批次中位1.406→0.841s，同时private峰值增加，详细机制和证据见progress末尾及exr-workspace-admission笔记。
本次仍不是完整视觉/稳定多轮性能/后台原图完成验收；下列历史记录保留。

2026-12-16最新EXR修复验收：OpenEXR替换不支持DWAA的TinyEXR，实际84源CPU原图/preview均通过。
`EX16-n01/s/scene_0`首次owner preview_ready18.630750s、texture_failures=0、pending_materials=0；原图378项未等待。
本次同样preview-only/timing-only，单次Debug就绪数值达20s门槛；首GPU像素、稳定多轮和完整质量门槛仍未通过本次验收。
以progress最后记录及 `2026-12-16-exr-dwaa-preview.md` 为最新结果；下文历史失败数据保留。

最新用户范围：跳过重新采集完整录制对照，继续无录制/轻量采样测试；先不管后台升级，专注预览就绪速度。
后续测试使用 `--preview-only`，测量结束条件为preview_ready，随后正常关闭自有进程；不为了本轮测试改变生产后台升级行为。
原图结束时间和post-refinement捕获不再是本轮验收门槛。完整录制旧基线作为有二进制漂移的参考，不能作严格单变量归因。

在 P1 定向门槛通过后，使用同一 The Shed 源、Debug Editor、隔离工程和既有 runner，分别记录触发至应用 End、
preview-ready 状态首次观测、原图升级结束及失败计数。优先采样，不凭理论收益继续改生产代码。
完整录制成本保留在 raw wall 内，不能从计时直接扣除。初次采样不并发 GPU capture，避免把捕获负载混入性能比较。

## Architecture Constraints / Non-goals

保持 Full Transfer、默认 bake 质量和源 blend 不变；不忽略缺图或提前 End。
状态 RPC 是 CPU owner 对 GPU-ready/Present 信号的观测上界，不自动等同最早显示帧。
88 次历史 EXR 缺图与新增失败分开比较，缺图不能记为性能收益。完整 M4、持久化全源与 shader parity 独立。

## Baseline / Relevant Files

用户确认旧 94.006s 来自另一台机器，不作为比较基线；本轮 `PS16-02/s/scene_0` 是当前机器的新基线。
源 `D:/Downloads/the_shed/the_shed.blend`。
`Test/BlenderLinkPerformance.py`、Plugin preview/status/diagnostics、P1 的独立像素脚本。
测试产物写短目录 `F:/AiluEngine/TestArtifacts/PS16-02/`，避免通用源复制临时路径超过 MAX_PATH。

## Validation / Acceptance Criteria

1. 原生 sender drained 和本次 Engine applied End，消息计数、run/PID、源 hash 关联通过；正常退出且共享配置恢复。
2. 报告 preview-ready 与 full-ready/已完成但有失败的区别，采样负载与轮询延迟明确记录；理论收益不写成实测。
3. 确认完整几何可操作与实际首帧图像证据后才判定 20s 目标；单次计时不声称稳定性能通过。
4. 根据诊断明确剩余瓶颈；若需要新优化，先更新本文件约束和独立验证条件。

## Known Follow-ups / Resume Protocol

先读 README/progress/本文件，核对正在运行的 owned PID 与证据目录，不重跑或覆盖已有证据。
最早显示帧的直接计时、通用长路径支持、全源视觉与离线重开继续单独跟踪。

## Baseline Results（当前机器，2026-12-16）

`PS16-02/s/scene_0`：i7-8700、12 logical processors、GTX 1050，Debug，Full recording + readiness RPC sampling，无 GPU capture。
运行使用的 EngineConfig、源码/插件 zip、二进制、source/recording hash 与 PID 见该目录 run/summary。

| 指标 | 本机单次基线 |
| --- | ---: |
| 触发至 sender report + Engine-applied End 确认 | 204.806s |
| 首次观测 preview_ready | 209.068s |
| 可处理纹理 refinement_settled | 457.193s |
| preview_texture_failures / refinement_failed | 84 / 0 |
| full_resolution_ready | false |
| Blender generation / export-and-drain | 123.932s / 123.935s |
| prepare peak running / reserved bytes | 4 / 1,099,560,336 B |

preview_ready 是 owner GPU-ready/Present 观测，不是最早显示帧；缺图未隐藏，不能称为完整源质量就绪。
CPU reservation 是估算额度，不是进程总内存或 GPU 占用。源复制/启动在触发前，触发后的录制、RPC 和准备成本保留在 raw wall。
录制 dependency hash 35.007s、copy 2.744s、geometry hash 13.027s 分别为已有包含/重叠阶段，不从总耗时直接扣除。
Engine End 前记录 Mesh Upsert 54.180s、derived data 28.414s、preview tick 21.837s、asset trim residency 33.206s，亦不可直接相加。
CPU worker 解码阶段尚未汇入主线程诊断。RPC 客户端重复写累计记录会干扰测量，需保留该条件并做独立轻量/无录制对照。

## Next Step / Acceptance

20s 门槛未通过，P2 保持 OPEN。下一步仍在 P2：先用同机、同源的 CPU decode/resize/mip 定向 probe 补足 worker 耗时；
再做 timing-only 对照明确录制成本，禁止把异机 94s 作为优化前值。
缩图 TRIANGLE 大比例过滤及保守估算造成大图独占是待测假设，不能在测量前描述为已确认根因；Mesh/producer 也需按本机区间处理。

## 当前小步：CPU Prepare Probe（已完成测试）

用户于 2026-12-16 要求实现完成后等待指令，之后明确授权“开始测试”；本步 smoke 与 probe 已完成，未扩展至完整 Editor/算法修改。

新增 `Test/TexturePrepareProbe.cpp`（显式 target `TexturePrepareProbe`，不加入默认测试聚合）。单个自有 CPU worker 激活线程局部 collector，
调用生产 `DecodeExternalPreview(512)` / `DecodeExternal`，每个 case 交替执行，最多 8 cases、每条路径最多 5 次。
Importer 新增 `texture.preview_resize`、`texture.filter_mips`、`texture.pack_artifact` 阶段，沿用已有 `texture.source_decode`，不修改算法。
源 proof 前后采用公共资产 SHA256/file-stamp helper、全新空 cache，并在外层保持只读 lease；单独记录 header estimate 和前后 hash。
这是一条受控 CPU probe，不测实际 AssetLoader 排队/owner 消费、GPU 上传或原生 Editor 临界路径，不把结果直接从 209s/457s 扣除。

输入为 UTF-8 JSON：`repeats` 和 `cases`；每个 case 包含 `name/path/sha256/srgb/width/height/expect_decode`。
启动参数为 `TexturePrepareProbe.exe <manifest.json> <fresh-F-artifact-directory>`；输出 `samples.json` 包含源 proof、尺寸、mip、
artifact 字节、估算预算、每次 wall 与阶段 inclusive us。文件缓存不清除，首次样本保留，不称冷缓存。

验证完成：原有预览/准备 smoke 分别39、56 checks PASS；8 cases x 2 paths x 3 repeats 共48 samples PASS，源 proof 独立复核不变。
案例包括真实4K颜色 sRGB/linear对照、真实4K法线、1K JPEG、4K非方形图、float DDS、RGBE HDR、已知失败 EXR。
数值见 progress 和性能笔记，证据 `PS16-03/analysis.json`。阶段为 inclusive wall，首轮保留、OS cache不受控，不能推导原生209s的精确组成。
下一步保持同机同二进制，按计划做 timing-only 单变量对照；本轮不修改过滤算法/预算，不自动启动下一轮整场景测试。
开始对照前核对实际 Editor/Engine/Plugin hash；若与 `s` 基线不同，应在同一部署二进制下补齐对照组，不把不同二进制的差异归因于录制开关。
上述补齐完整录制组要求已被用户明确豁免；本轮仅将 `nr` 与 `light` 的同二进制预览阶段进行对照。

## 剩余预览对照结果（2026-12-16）

`PS16-04/comparison.json`：两组同二进制/源/配置/add-on，均 timing-only，正常退出、源与配置恢复，完成关联审计 PASS。

| 指标 | 默认状态日志 nr | 轻量状态日志 light |
| --- | ---: | ---: |
| preview_ready首次观测 | 197.968s | 198.461s |
| End确认 | 197.784s | 198.279s |
| Blender generation | 106.862s | 83.821s |
| 预览前状态采样数 | 846 | 891 |
| RPC wall中位数 | 68.738ms | 58.660ms |
| RPC wall最大值 | 3269.198ms | 4481.255ms |
| 预览失败数 | 84 | 84 |

每种条件仅一次、OS cache和运行噪声不受控；生产者区间变化不等同预览临界路径变化。
轻量采样没有带来可见的预览就绪改善（差+0.493s），不声称统计无差异或稳定速度结论。
`light` 的最后一条状态仍有292个后台升级，测量按用户要求在preview_ready结束；正常退出时取消/清理，未等待所有原图。
本轮余下的预览对照执行完成，20s门槛仍FAIL。原始显示帧的精确时间、全源视觉与后台质量不在最新范围内。
下一实施小步仅针对预览准备机制，先验证保持线性光语义的缩图方案及预算造成的大图独占，不把关闭sRGB当优化。

## 当前优化：整数比例 RGBA8 线性光区域过滤

为 RGBA8 UNORM / SRGB 且源宽高均能整除目标宽高的缩图，直接遍历每个输出像素的完整源区域。
sRGB RGB 使用不可变256项查表解码，double累加线性光，最后仅编码量化一次；alpha始终数值平均。
linear/data/normal RGBA8 做数值区域平均，不加归一化或swizzle。其他格式、非整数比例沿用原DirectXTex路径，不改变Full Transfer。
这是BOX区域核，和原大比例TRIANGLE的空间权重不同；保持的是线性光语义，不承诺像素逐字节等同旧TRIANGLE。
不分配整幅float中间图，不改变估算预算、并发、owner、source proof、GPU上传与版本发布规则。

验收顺序：独立gradient/impulse/alpha区域积分和既有gamma/HDR/DDS/NPOT/单轴CPU smoke，Debug定向构建与有界准备smoke；
之后使用相同manifest CPU probe对照，源hash和输入保持一致。若局部效果明确，再用同机无录制轻量采样preview-only测The Shed。
不等待后台原图、不重建完整录制对照；整场景只报告本机单次观测，不把局部收益直接换算成20s通过。

### 本优化小步 Outcomes

`PS16-05/comparison.json` PASS：Debug构建、302像素checks、57准备checks、两轮各48 CPU samples通过。
同进程4K sRGB区域过滤128.343ms，旧参考1435.691ms；linear/normal及1K颜色同进程参考也有改善。
The Shed preview-only首次就绪144.243s，之前同类light为198.461s，单次观测减少54.218s（27.3%），未达到20s。
源/依赖/配置/add-on/消息计数/几何载荷一致、84预览失败保留；进程exit0、配置恢复、D3D error0。
BOX和TRIANGLE核不同，正确性由独立线性光区域积分验证，不承诺旧像素逐字节一致；整场景视觉和最早显示帧仍未验收。
生产并发/预算/后台升级未改，当前小步到此完成，P2保持OPEN。

## 历史小步：CPU Prepare Probe（等待要求已由后续测试授权解除）

用户于 2026-12-16 要求该轮实现完成后等待指令再测试，随后明确“开始测试”“继续完成剩余所有测试”；以上 probe 已完成验证。
本轮已在此要求前启动 Debug 编译，仅记录其完成状态，不执行构建出的程序。

新增 `Test/TexturePrepareProbe.cpp`（显式 target `TexturePrepareProbe`，不加入默认测试聚合）。单个自有 CPU worker 激活线程局部 collector，
调用生产 `DecodeExternalPreview(512)` / `DecodeExternal`，每个 case 交替执行，最多 8 cases、每条路径最多 5 次。
Importer 新增 `texture.preview_resize`、`texture.filter_mips`、`texture.pack_artifact` 阶段，沿用已有 `texture.source_decode`，不修改算法。
源 proof 前后采用公共资产 SHA256/file-stamp helper、全新空 cache，并在外层保持只读 lease；单独记录 header estimate 和前后 hash。
这是一条受控 CPU probe，不测实际 AssetLoader 排队/owner 消费、GPU 上传或原生 Editor 临界路径，不把结果直接从 209s/457s 扣除。

输入为 UTF-8 JSON：`repeats` 和 `cases`；每个 case 包含 `name/path/sha256/srgb/width/height/expect_decode`。
启动参数为 `TexturePrepareProbe.exe <manifest.json> <fresh-F-artifact-directory>`；输出 `samples.json` 包含源 proof、尺寸、mip、
artifact 字节、估算预算、每次 wall 与阶段 inclusive us。文件缓存不清除，首次样本保留，不称冷缓存。

测试批准后的最小验证：先运行原有预览/准备 smoke，再运行代表性 manifest，核验相同文件 sRGB/linear 对照与首轮/重复样本；
依据阶段数据决定下一步，当前不修改过滤算法/预算，不开始无录制整场景对照。

## 当前小步：预览前 owner 驻留维护冗余工作

以 `PS16-05/shed` 的144.243s为本机最新基线。Engine owner上 mesh_upsert累计40.291s（含derived20.985s），
trim_residency26.280s（558次扫描、342194条记录），reuse_source_hash17.809s；producer generation53.528s、末尾drain35.821s，
world17.380s、instances24.310s（含static_merge14.100s）。这些是inclusive/重叠区间，不相加或直接推导whole-run收益。

本小步仅优化驻留维护：私有owner-only `FindRecord`短借用代替扫描/dirty refresh的AssetRecord复制；复用刚取得的resident entry状态和handle；
没有CPU/GPU预算时不计算无消费者的完整payload统计。仍保留epoch失效、pin/dirty/grace、稳定点/fence和EvictGroup最终检查。
借用不越过Catalog mutation/回调，公开Find仍返回独立副本；预算可能被淘汰回调改变，因此每次测量依据当时预算判断。
增加observe/pressure子阶段计数，先build-debug与既有AssetResidencySmoke，之后相同The Shed轻量preview-only复测。
不改生产者、Mesh派生、texture过滤、预算配置或后台升级，不补完整录制组。

### 驻留观察小步验证与后续

`PS16-06/build.log` PASS；`residency.log` PASS198 checks。首轮native在最终Scene UpdateGpuScene32.335s期间RPC超时FAIL，
最低可用RAM约79MiB，无有效就绪成绩；正常退出/恢复、无D3D error。保留失败后，同二进制相同设置`shed-repeat` PASS，
preview_ready162.855s，原历史参考144.243s。trim26.280→14.973s（扫描记录342194→343723，淘汰同为11groups），
局部成本观测下降43.0%；未修改的Mesh、render、hash区间更慢，整链路没有观测到收益。首次32s停顿在复测中为0.525s，根因未证实。
比较审计PASS不代表性能通过：`comparison.json` performance_verdict为NO_OBSERVED_WHOLE_PATH_GAIN，20s和P2保持OPEN。
源/依赖/配置/add-on/消息数/几何字节一致，84预览失败不变；两轮进程exit0、配置恢复、源不变、D3D error0。
后续优先直接阻塞Apply的Mesh48.627s（含derived25.295s）；候选BVH BuildRange每内部节点五数组改为构建期工作区复用。
先精确验证节点/重排索引及遍历等价，保持完整派生数据，再测局部与preview-only；该后续未开始，不等待后台升级。

## 当前实施小步：BVH 构建期工作区复用

驻留成本下降没有体现为整体提速，因此继续处理直接阻塞Mesh导入的派生数据构建（最新25.295s，嵌套于Mesh48.627s）。
BVH BuildRange每个需要分割的节点分配bins和四个prefix/suffix数组，数据在分割完成后不再使用；深度优先递归可复用同一工作区。
只将五数组改为Build调用局部scratch，首次binning才分配并逐节点复位/覆盖。叶子/重心重合不增加工作区分配；
不改变bin数、SAH算术与tie顺序、partition、节点创建顺序、三角形重排、leaf大小、Builder对象布局或多次Build既有语义。
worker/GPU/Scene lifetime与纹理语义不变，仍在owner构建完整derived data。
验证：独立结构/覆盖与射线oracle、确定性/小fixture预期、既有CPU trace消费者测试，Debug集中构建后相同preview-only观测。
证据使用新的`PS16-07`，以当前部署`PS16-06/shed-repeat`为前一观测，保留144.243s历史参考与RPC失败。

### BVH小步 Validation / 本轮停止点

实现完成；Debug集中构建PASS，BVH独立结构/覆盖/射线/确定性及小预期fixture PASS827 checks，既有CPU trace/path消费者PASS106 checks。
未把旧算法复制为oracle，未建立全输入逐字节等价证明；源码保留原算术与分割次序。
native在preflight发现其他任务Editor PID46656而拒绝启动，未启动本轮native进程或改配置。
用户明确要求保留该Editor并先汇报测试与剩余热点；本轮在此收尾，不再开始新优化。
`PS16-07/summary.json` PARTIAL_VALIDATION，当前BVH部署整体性能UNMEASURED。最新有效native仍是修改前162.855s；不宣称20s达成。
剩余热点清单与预算估算准入候选见progress及`2026-12-16-blender-preview-bvh-scratch.md`，后续先补当前部署native观测。

## 当前小步：Mesh批量解包 / World简单图直接转换（2026-12-16）

用户授权保持Mesh协议，批量解包、减少重复拷贝，数值校验默认关闭；BVH不再改动。
Mesh payload只解码小端76B头与各submesh头，以只读byte spans借用四条属性流与indices，长度/计数/三角形格式检查始终保留。
`AILU_BLENDER_LIVE_LINK_VALIDATE_MESH_DATA=1`启用有限值/索引范围完整扫描，默认关闭；Engine仍在既有bounds访问时融合索引范围保护。
Engine新增CreateFromStreams，直接复制到Mesh最终owner数组，消除Plugin临时HeapVector及跨allocator逐元素转移。
现有VB/IB独立CPU backing仍保留，保证异步上传/快照寿命；不以Mesh↔Buffer互持引用或悬空packet指针换零拷贝。
保持当前BVH/IB重排、发布、版本与材质slot规则；布局/大小/浮点/字节序由编译期断言约束。

用户随后授权子代理实现World直传优化：不改JSON/C++，对明确简单Background/HDR图直接做scene-linear方向转换并输出既有两EXR，
省去12次Cycles渲染。复杂节点/映射等保持烘焙回退；这是直接像素转换，不声称原HDR文件零拷贝。
子代理另行静态分析render_frame：47.847s/2574帧=18.59ms/帧，含RenderPipeline调用线程任务等待/记录/提交，非GPU busy。
不修改渲染路径。证据PS16-08，集中build-debug；CPU parser、Engine offscreen小buffer一致性/寿命及Blender合成World对照分层验收。
其他Editor按用户指令保留，若仍存在则不启动完整native预览对照；不等待后台原图。

### 本小步实现与停止点

Mesh实现完成；门禁前Debug集中构建PASS，parser1348 checks、cache回归、Engine offscreen67 checks通过，DLL部署hash一致。
数据校验默认off，结构与必要索引访问保护保留；现有协议、BVH和发布/材质slot规则保持。独立VB/IB backing未强行消除。
World早期合成10项通过，收紧socket/mapping/FILE延迟加载条件的最后改动只做静态审查，须等测试命令再验。
render_frame静态分析完成，不修改渲染代码；旧47.847s是2574帧的调用线程wall，不代表GPU忙碌。
用户新门禁为“全部完成后停止先别测试，等我命令”。从该时刻停止新增构建/程序/性能测试，仅实现和静态/文档收尾。
Current Next Step：等待用户测试命令，再跑最后World回归与preview-only原生对照；当前没有本轮整场景收益结论，P2/20s仍OPEN。

### 恢复测试后的结果

用户已授权测试当前懒构建改动。PS16-09构建通过，parser1348、cache、BVH827、heap/artifact41、Mesh内存88、ingest67、
SceneInvalidation（补Job派发覆盖后）152项及World最终22项通过。World首轮默认映射误判已窄修，失败证据保留。
preview-only原生PASS，preview_ready118.9206s，原162.8546s参考下降27.0%；单次Debug/多机制变动，不能单独归因或当稳定Release收益。
84预览失败不变、原图不等待、源/配置恢复和进程退出通过，D3D error0；源、依赖、消息计数、几何字节一致。
LiveLink仍通过默认true显式构建476次BVH，11.636s；World HDR被Group封装且带强度8/Z旋转-4.8，direct matcher不支持GROUP，
仍走18.766s Cycles。完整日志/计数/只读graph与comparison.json在PS16-09。两项明确后续未在测试任务内自动实施，P2/20s仍OPEN。

## 当前小步：闭合LiveLink主动BVH与World组封装缺口

用户明确要求修复这两项。LiveLink私有UpsertMesh移除build_derived_data参数，统一CreateFromStreams(...false)，
普通/原型/合并网格走同一消费者按需路径；不改Engine通用factory的显式参数契约。
软件光追由Renderer/Scene既有EnsureSoftwareRayTracingData触发，debug消费者仍可显式构建；验证延迟构建后GPU IB与最终CPU重排一致。
World仅展开活动链上有界Group接口、常量/CombineXYZ，识别Generated→单位缩放零平移Mapping（只Z旋转）→HDR→Background。
保持两张scene-linear512x256EXR与原协议、相反光照/背景方向，拒绝递归/动画/非支持变换/其他shader图并回退。
PS16-10记录合成非恒定图正负旋转对照、实际TheShed副本匹配与首次VECTOR无Location修正的失败证据。
实现后集中build-debug，offscreen延迟构建IB同步与CPU懒构建回归，再同条件preview-only原生核实direct命中和导入期BVH计数。
不等待后台升级，不新增其他优化。

### 缺口修复 Validation / Outcomes

暂停后用户恢复授权，并要求跳过已验收的glTF测试；PS16-11当前Mesh/API兼容，定向Debug构建、parser1348、Scene152、
offscreen105通过，World复用相同源码hash的35项合成回归。真实The Shed preview-only PASS，93.8917s vs前118.9206s（单次-21.0%）。
关键断言通过：导入期Mesh BVH=0、software-RT需求=0、World direct=1/cycles=0；Mesh7.443s、World0.252s。
源/依赖/配置、消息数、几何字节一致，退出/恢复通过、D3D error0；84预览失败保留，292原图不等待。
两个缺口在本case通过验收，但20s目标和完整视觉质量仍OPEN；不把单次Debug结果作稳定Release结论。
证据PS16-11/comparison.json及summary.json，下一步未自动启动其他优化。

## 当前小步：纹理 worker 分段观测与真实源局部测试

用户要求补齐解码、哈希、缩图与排队统计，并选择 The Shed 实际纹理局部测试。
新增每票 setup/admission/pool/worker/completion 五段生命周期，worker 独立 collector 捕获 importer 子阶段与前后 SHA，
只经 completion queue 回传数值，由 owner 归并到累计 diagnostics、当前诊断 collector 与 Live Link status RPC。
不改变过滤、sRGB 线性光、两次 proof、预算、并发、发布或后台升级策略；不启动完整原生预览/录制对照。

Acceptance：Debug 定向编译链接；成功/失败/取消/真实 pool 阻塞/collector 隔离回归通过；
7 张真实使用纹理各三轮逐项/批量测试，源 SHA、尺寸/mip/sRGB 和跨调度 artifact 字节一致；保留实际失败 EXR 负例。
时间分段满足微秒截断容差，排队总和不得当作场景 wall。产物 PS16-12；实现、定向 Debug 构建及 CPU 局部测试全部完成。
性能机制、边界和最终局部数据见 `Doc/performance/2026/2026-12-16-blender-texture-worker-timings.md`。

Validation / Outcomes：smoke 81 checks、preview sRGB/过滤 302 checks、真实纹理 63 samples 通过；
EXR 两条 importer/header 预期拒绝保留，未准入 worker。五段误差最大 9µs，跨模式 artifact 一致，源文件不变，DLL hash 一致。
63 次 worker 69.013s：解码 54.91%、两次 SHA 26.68%、缩图 14.88%；逐批约 7.7–7.9s，中位 peak_running=1。
六张 4K 估算 532–669MiB 必须独占，末张准入等待约 6s，pool 等待约 0.1ms；累计等待重叠，不等于场景 wall。
下一候选为核实估算/准入与大 PNG 解码/SHA，不自动实施；native 就绪仍引用 PS16-11 的 93.892s，P2/20s 保持 OPEN。

## 当前小步：实测峰值与预览准入优化

用户授权核实实际峰值，降低 4K 独占排队。PS16-13 使用独立 CPU 进程和 Windows private/working-set high-water，
门禁前后区分初始化基线与纹理工作峰值；先保存旧二进制，再做同源局部批量对照。
整数 WIC RGBA8 preview 估算按显式 source copies、codec 余量、输出 mip/pack 余量重算；非整数/其他格式及原图保留旧估算。
预览预算有界 768MiB，原图/混合原图保留 256MiB；并发最多四项、单项最多 2GiB，超普通预算独占。
Ready preview 只收实际 artifact capacity/metadata/固定余量，临时工作集在 owner 收集时退还；原图 Ready 继续旧策略。
所有源 lease/前后 SHA、mount/revision、sRGB 线性光过滤保持。内存估算仍不是对 WIC 内部或进程 commit 的硬保证。

Acceptance：定向 Debug 构建；新/旧估算分支、额度退还/取消/原图混合/独占回归；
真实 The Shed 单项和两种批量压力测试、至少两项大图准入、源 proof/像素 oracle/最终归零通过；
记录峰值绝对值与相对初始化增量，不把 codec 未覆盖分配称为已证明上界。当前实现与局部验证完成。

Validation / Outcomes：PS16-13 Debug 定向构建通过，admission smoke 107 checks、preview 310 checks、优化后真实源 91 次准备全部通过。
原图混合/独占/Ready 退额、源 proof、sRGB oracle、跨调度 artifact 一致与最终额度归零通过。所有源和 DLL provenance 复核通过。
两 worker 批次中位 5.046s/5.083s（及时/保留），旧 A 为 9.512s/10.211s，旧末次 A 及时 11.816s；
四 worker 中位 8.295s/6.231s，波动较大，不把四 worker 当作更快结论。均从一项独占变成两 4K 加一小图准入，保留不再需提前释放。
Ready 七图仅 10.939MiB，峰值估算 753.20MiB <768，批次 private 峰值相对门禁增量约 368MiB（旧约150MiB）。
此为有界内存换并行的实际代价，不是降低进程峰值；估算不构成任意 WIC/进程硬上界，完整机制与局限见 memory-admission 性能笔记。
本小步局部验收收尾，不自动扩展 codec 或后台升级；最新 native 仍 PS16-11 的 93.892s，P2/20s 保持 OPEN。

## 当前小步：首次冷全量预览的维护合并与免SHA

实现：全量Begin到真正preview_ready持有Engine驻留观察token，普通无预算扫描合并到释放后的稳定Tick，force/预算检查保留。
首次Preview Begin用批次GUID/path/recipe与稳定读租约，跳过源及复用snapshot SHA，禁止写入跨批可信facts；
后续重同步/增量严格，原图在全部预览材质绑定后异步采集并验证SHA。World沿同GUID升级，unverified deferred不能保存。
Full Transfer非预览路径保持严格，sRGB缩图不改，wire/asset schema不改。

Acceptance / Validation：静态实现已检查owner/lifetime、正常ready及取消/失败/断线/scene/mount边界；
修正原图提前启动、End后增量策略混用、非法Begin与材质失败收尾。已添加四份回归源码。
用户最后明确不需要测试，因此本轮未构建/运行；编译链接、回归、native扫描次数和耗时门槛均待后续用户指令，未记为PASS。
Outcomes：实施交付完成，P2/20s与实际收益OPEN，历史93.892s不视为新成绩；下一步不自动测试。
性能笔记：`Doc/performance/2026/2026-12-16-blender-first-sync-maintenance.md`。
