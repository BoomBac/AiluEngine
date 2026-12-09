# M3 follow-up — Pick and motion draw batching

## Purpose / Scope

2026-12-07用户授权优化PickBuffer和DynamicMotion，检查并实现合批及FindPass/variant缓存。此授权解除此前仅针对合批的暂缓限制。
只修改两个Pass及共享的既有queued submission入口；不迁入轻量封包。

## Non-goals / Architecture Constraints

复用原有geometry/material/pipeline bucket与instance primitive索引表；不同材质、变体、几何、submesh及状态不能误合。
Pick全部保持原提交顺序，只合并相邻兼容项；DynamicMotion透明队列保序。每个实际packet仍完整持有版本/owner，
FrameResource上传在draw快照构造之前完成，GPU/fence/COW语义不变。
保留精确primitive/entity/submesh映射和每primitive前帧变换，CPU_DEFORM/alpha-test变体不能串用。

## Baseline / Target Outcome

本轮before源码/dirty/实际Debug Editor+Engine封存于F:/AiluEngine/TestArtifacts/ScenePassBatching_20261207_01。
目标是减少实际draw封包与重复关键词/hash构造；用真实4K场景同条件独立交错A/B评估PickBuffer和DynamicMotion。
draw数量允许因本轮授权合批减少，但primitive覆盖和输出必须保持。Debug诊断不等于Release/GPU吞吐。

## Relevant Files

Engine/Inc/Render/{Shader,Material,SceneDrawSubmission}.h；Engine/Src/Render/{Shader,Material,DrawSubmission}.cpp；
Engine/Src/Render/Features/CommonPasses.cpp；Editor/Src/Render/PickPass.cpp；Test/MotionVectorGpuAcceptance.cpp。

## Milestones / Current Milestone

P3：两个Pass合批、查找缓存、最小正确性检查、集中build-debug、受控性能/输出验收。M4不开始。

## Progress

- [x] 检查Shader实例索引、GBuffer queued submission、FrameResource版本和缓存重建调用链。
- [x] 封存before源码、dirty和实际二进制。
- [x] 实现并检查状态/缓存失效边界；共享原有MakeQueuedDrawItem/EmitQueuedDraws，保留透明队列排序和原stencil选择。
- [x] 初版与保序修订均build-debug ALL_BUILD + MotionVectorGpuAcceptance构建Exit0；测试夹具修复构建单独保留。
- [x] 初版原生cache/batch检查PASS/errors0；实际输出发现Pick ID变化，拒收初版，不以draw数量下降放行。
- [x] 修订Pick为kSubmissionOrder邻接合批，64槽pass-local几何模板缓存；新增跨材质顺序与透明隔离检查。
- [x] 保序版本原生cache/batch检查PASS，D3D12 errors=0；24份真实DDS完成并通过精确数值oracle。
- [x] 同条件A/B/B/A/A/B六进程、180warmup/300完成帧，共1800帧；原CSV独立复算、二进制/源码/输入/环境门禁通过。
- [x] 更新报告与长期架构事实，两个共享CPU/GPU窗口已明确RELEASE。

## Decision Log / Surprises & Discoveries

两Shader已通过LoadPrimitive(SV_InstanceID)支持直接及非连续primitive索引，沿用既有实例机制，无需改Shader ABI。
FindPass专用索引随Shader::PreProcessShader重置；variant缓存在Material的每Pass状态上，区分刚体/CPU_DEFORM，并随active hash/材质重建失效。
为让Editor复用Engine批处理，原匿名queued producer/emitter移入已有DrawSubmission.cpp，通过SceneDrawSubmission.h导出；无第二套合批算法。
基线生产源码patch与P2先前恢复构建一致（规范化CRLF比较），实现期间无无关生产源码变更，正常AHT输出单列；见source-isolation.json。
初版全状态排序使Pick 127/294912像素换成不同对象ID，非零覆盖20450像素两侧相同；GBuffer surface primitive ID逐字节相同。
初版已拒收（initial-output-verdict.json、visual-03、runtime-after原样保留）。不将这种次序变化视为可接受的Pick优化。
Motion原始字节有183个像素不同，但解码四通道全部有限、逐值精确相同，仅+0/-0编码不同；float oracle改为有限值精确相等，
不加入非零容差。Pick与GBuffer整数ID继续要求逐像素逐字节一致。
保序修订SceneDraw数量不预设为132：先正确性pilot核对所有队列共12000个primitive（包含单实例），再冻结计数用于完整六轮性能。

原生夹具首次非法切换VB stream数，随后误读EXE自己的未导出FrameResource::Active inline静态槽而崩溃；改为真实刚体/变形布局和
Shader反射slot检查，原生产实现未因此改动。测试构造函数未导出导致的一次链接失败也保留，最终测试构建通过。
捕获驱动漏传--automation-grant=external_effect被主机拒绝，未产生性能样本；已仅对隔离捕获进程补上授权。
DDS解析最初仅支持DX10头，按DirectXTex实际格式表补上合法FourCC113，不更改原始数据或筛帧。
首次夹具失败的finally缺少sha helper，导致插件自动恢复未完成；已按原/禁用hash保护恢复原manifest字节，原mtime无法从已退出进程恢复。
后续正确性进程的插件finally均restored=true；原失败和恢复记录保留，后续驱动已修正。

## Validation

分别记录源码、默认Debug构建、native/D3D错误、捕获完成、数值/图像与性能证据。所有输入和二进制绑定hash。
性能重复沿用三进程/侧、180warmup/300完成帧及既有重复区间/range/5%规则，不筛慢帧。

最终结果为PASS_BOUNDED_OPTIMIZATION，完整索引：
`F:/AiluEngine/TestArtifacts/ScenePassBatching_20261207_01/RESULT.md`、`final-verification.json`、`comparison.json`。
before Engine 8dadd24d/Editor 65c98315；after Engine bd8db567/Editor 6a3c1899；匹配测试35e7527a。
源码实时hash仍匹配after-source-ordered，默认build-debug ALL_BUILD与显式MotionVectorGpuAcceptance构建Exit0。

| Debug主线程包含时间，三次进程P50的中位数 | Before ms | After ms | 变化 | 判定 |
|---|---:|---:|---:|---|
| DynamicMotion | 20.09575 | 2.72490 | -86.44% | IMPROVEMENT |
| PickBuffer | 7.20910 | 5.36520 | -25.58% | IMPROVEMENT |
| RenderGraph::Execute | 33.19630 | 13.71880 | -58.67% | IMPROVEMENT |
| 整帧间隔 | 75.17030 | 52.93900 | -29.57% | IMPROVEMENT |

两Pass的重复区间均分离，改善超过最大重复range及5%门槛。嵌套scope不可相加；本轮为合批与缓存组合收益，没有单独分账。
SceneDraw 8064→2944；最终queued primitive总数12000，包含单实例计数后仍为12000，不以少画primitive换取收益。
两侧4003实体、SceneView768×384、async/jobs1、VSync0、PSO miss/skip0，输入/scene/layout启动hash相同。
每进程原301个profile frame保留，按telemetry对应的300个完成帧归约，无筛慢帧。
全部环境观察无已知并行编译/其他Editor干扰，未出现连续三次可观察外部CPU>10%；不声称整机绝对空闲。

最终Pick及GBuffer整数ID四连续帧逐字节相等；Motion四连续帧全部有限且逐float精确相等，+0/-0等价，无非零容差。
原生夹具覆盖负缓存reload、alpha/layout/rebuild、非连续ID、后续upload版本隔离、A/A/B/A/A原顺序与透明不合批。
这不是动画运动场景、live picking交互或Release/GPU吞吐验收。未重新将既有全部RHI/GBV结果绑定到新binary。
独立复算首轮错误要求退出后重写的EngineConfig字节等于启动输入，已改为核验冻结输入及Popen前记录、实际采样条件和scene原字节；
原错误与更正见verification-driver-correction.json，无重采/删样本。
全部最终进程插件finally restored=true，主树manifest原字节hash一致；首次失败尝试的mtime缺口仍保留。
用户允许正常关闭专用VFX Editor7336，但检查时owner已自行退出，本聊天没有发送关闭消息或终止它。

## Known Follow-ups / Outcomes / Resume Protocol

当前P3限定验收通过。Engine bd8db567、Editor 6a3c1899及匹配测试已封存到runtime-after-ordered/runtime-tests-ordered，
对应after-source-ordered；build-ordered.json Exit0，并检查PickPass.obj晚于最后源码修改。
读取source-manifest.json和本文件，再检查实际diff；不覆盖其他dirty changes。
轻量封包继续暂缓；本轮通过也不自动视为M3整体验收或推进M4。
