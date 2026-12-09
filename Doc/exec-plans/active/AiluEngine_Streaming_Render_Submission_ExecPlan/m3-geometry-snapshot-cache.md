# M3 follow-up — Production geometry snapshot cache

## Purpose / Scope

2026-12-07用户授权：仅将快照缓存移入生产，保持draw数量与原有安全语义，集中修改后编译，并对PickBuffer/DynamicMotion做A/B。
覆盖现有几何draw入口的重复VB/IB捕获，轻量封包暂缓。

## Non-goals / Architecture Constraints

- 不改CommandDraw布局、合批、材质、pass业务循环、原生提交顺序、reader join、FrameResource或fence。
- 每条packet仍持有VB/IB快照强引用；缓存只借用已成功commit packet中的Ref，不增加backing读者。
- Clear、TakeCommands及销毁先失效借用缓存。首次资源创建、异常和GPU-backed stream保留完整捕获。
- mutation token不允许并发authoring/recording，沿用原metadata lock与main/job边界。

## Baseline / Target Outcome

生产修改前源码、dirty diff及Debug二进制封存于F:/AiluEngine/TestArtifacts/GeometrySnapshotCache_20261207_01。
以本轮before/after实际Editor的PickBuffer/DynamicMotion主线程profile blocks比较；不复用旧M1数据充当本轮基线。
保持原冻结4K场景/相机/layout/分辨率/配置，180warmup/300完成帧，A/B/B/A/A/B三独立进程重复，预先固定门槛与环境拒收规则。

## Relevant Files

- Engine/Inc/Render/Buffer.h、Engine/Src/Render/Buffer.cpp
- Engine/Src/RHI/DX12/D3DBuffer.cpp、Engine/Src/Render/CommandBuffer.cpp
- Test/GeometrySnapshotCacheValidation.h、Test/RhiValidation.cpp
- Doc/architecture/rhi-dx12.md

## Milestones / Current Milestone

P1：生产缓存、失效/owner验证、集中构建和实际Pass A/B。仅P1，M4未开始。

## Progress

- [x] 封存修改前源码、dirty diff和真实Debug Editor/Engine。
- [x] 实现command-local借用缓存、mutation token与GPU stream fallback。
- [x] 增加真实CommandBuffer路径的转移/清空/异常/COW/GPU子版本回归。
- [x] 静态复核、Debug Editor/Player/RhiValidation及两个相关smoke target构建Exit0。
- [x] GfxCommandLifetimeSmoke、GpuCommandWorkerSmoke（200重启）Exit0；GEOMETRY-VERSIONS normal/GBV均PASS/errors0/完整callback。
- [x] 同条件六轮实际Pass A/B共1800完成帧，独立CSV复算通过，结果分项记录如下。

## Decision Log

- 每CommandBuffer固定256槽VB+256槽IB direct-mapped缓存，冲突回退，epoch失效O(1)；约16KiB/Impl，降低原型64KiB开销。
- token覆盖CPU数据/count、stream/layout、native重建和IB resize；GPU stream返回0，子GPUBuffer版本继续逐draw完整验证。
- SetStream在验证及临时分配成功后再提交vertex_count，防止失败操作改变count却不发布失效。

## Surprises & Discoveries

GetViewVersion不足以覆盖原地SetData/count变化；TakeCommands可早于frontend Clear，并允许同一frontend继续录制。
首轮构建仅新增测试的void指针字节下标导致RhiValidation失败；补显式const u8*转换后相同五target重建Exit0，失败日志保留。
CPU原型的局部收益不能直接外推为每个实际Pass同等比例收益；本轮DynamicMotion未超过预设5%门槛。

## Validation

编译、normal/GBV、原生版本光栅oracle、缓存专属安全检查、profile-block诊断和优化吞吐是不同证据层级。
本轮按用户指定实际Pass做Debug诊断对照，不将Profiler ON数据当Release吞吐或GPU busy。

| 主线程/完成帧指标 | Before P50 ms | After P50 ms | 变化 | 判断 |
| --- | ---: | ---: | ---: | --- |
| PickBuffer | 7.9260 | 7.2310 | -0.6950 / -8.77% | IMPROVEMENT |
| DynamicMotion | 20.39475 | 20.0360 | -0.35875 / -1.76% | NO_CLEAR_CHANGE |
| Frame interval | 74.60315 | 73.6311 | -0.97205 / -1.30% | NO_CLEAR_CHANGE |

PickBuffer三轮before为7.8845/7.9260/8.01665，after为7.2310/7.2606/7.2143ms，最大重复范围0.13215ms。
DynamicMotion三轮before为20.3399/20.4820/20.39475，after为19.9537/20.1688/20.0360ms，最大范围0.21510ms；下降虽超过该范围，仍小于基线5%。
判断规则固定为三重复区间分离、差值大于最大重复范围且大于基线5%，否则NO_CLEAR_CHANGE；不因结果更改门槛。
按原始301帧保留边界/退出记录，仅以telemetry中300个连续完成帧ID对齐主线程scope。嵌套scope不相加。
各轮scene_draw_count=8064，draw_count值域8155/8157（包含非scene/UI等提交），两侧六轮一致；entity=4003、实际SceneView=768x384、async/jobs=1、VSync=0、PSO miss/skip=0。
原始scene、EngineConfig、EditorConfig、dock layout哈希一致，所有环境门禁通过，未剔除慢帧。整体A/B为当前生产修改前后，不是M1对照。
相关native新回归和原有光栅oracle均通过；GPU stream子generation回退、失败packet、TakeCommands/Clear释放和worker原地更新恢复有实际证据。

已测Engine_d before=`2e8fab614e23b007f10fa49037f6922298bf63ffcb36350636418b0cfeb868e8`，
after=`83de46b16f97051bb461f6024ebbe5c1e58ec2a37b6de3ce941782dae4e822ab`；Editor对应身份见runtime-before/after-identities.json。
验收索引为acceptance-manifest.json、comparison.json、RESULT.md，测试源码/构建前后快照及失败日志均保留在专属目录。

## Known Follow-ups / Blockers

轻量封包保持暂缓。M3既有整体门禁及其他负载不因本轮局部优化自动放行。

## Outcomes / Resume Protocol

P1实施与限定安全验收完成；性能分项为PickBuffer IMPROVEMENT、DynamicMotion/整帧NO_CLEAR_CHANGE。保留生产快照缓存；轻量封包暂缓。
M3整体仍PARTIAL，M4未开始，不声称剩余DynamicMotion/PickBuffer增量已消除。
恢复时读取本文件和progress；若继续优化，先定位剩余具体共有路径，保持当前owner/fence及draw数量，不自动启动轻量封包或合批。
