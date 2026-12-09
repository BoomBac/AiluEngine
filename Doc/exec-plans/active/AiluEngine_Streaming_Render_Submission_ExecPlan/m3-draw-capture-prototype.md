# M3 follow-up — Draw capture minimal prototype

> 后续状态：2026-12-07用户已授权仅快照缓存迁入生产，P1限定验收完成，见[m3-geometry-snapshot-cache.md](m3-geometry-snapshot-cache.md)。以下为P0历史原型记录；轻量封包仍暂缓。

## Purpose / Scope

用户先授权快照复用、普通draw轻量化，保持draw数量和安全语义；随后明确先做最小测试，看到效果后决定是否移入生产。
本阶段仅增加RhiValidation的opt-in测试原型，不修改Engine/Editor生产路径。

## Non-goals / Architecture Constraints

- 不修改合批、排序、材质、shader、原生提交、FrameResource或fence。
- 原型封包绝不交给生产backend解码或CommandPool::DeAlloc；在相同预分配CommandPayload槽上做正确的具体类型构造/析构。
- 快照仍用真实VB/IB API和每packet强引用。缓存仅借用已commit packet内的Ref，Clear先失效缓存再销毁命令。
- 测试显式提供mutation token；生产API的完整失效接入、GPU stream覆盖和真实Editor收益属于后续集成门禁。

## Baseline / Target Outcome

基线为当前CommandDraw及CaptureBindingSnapshot。相同4000条未提交CPU draw封包，四组交错：原路径、仅缓存、仅轻量封包、组合。
使用1/8/64份四stream几何、31轮；另测独立构造/析构。预分配槽尺寸、命令数量、索引/顶点绑定及实例数保持一致。
输出局部收益、重复噪声、命中计数及限制，不能直接声明Pass或整帧收益。

## Relevant Files

- Test/DrawCapturePrototypeDiagnostic.h
- Test/RhiValidation.cpp、Test/RunRhiValidation.ps1（独立DRAW-CAPTURE-PROTOTYPE case）
- F:/AiluEngine/TestArtifacts/DrawCapturePrototype_20261207_01

## Milestones / Current Milestone

P0：原型实现、集中测试target构建、原生正确性与独立进程A/B复算。P0实验已完成，生产迁入未开始。

## Progress

- [x] 生产源码hash、已有dirty diff和测试入口原字节封存。
- [x] 实现四路径原型与owner/异常/缓存Clear失效检查。
- [x] Debug RhiValidation target构建Exit0；独立case构建Exit0。
- [x] 三normal与一GBV独立进程均PASS/errors0、完整callback证据，环境告警全为0。
- [x] 独立进程重复、环境审计、完整CSV复算与迁入建议。

## Decision Log

- 不把原型布局直接交给旧native解码器；避免混合类型导致析构或ABI错误。
- 采用相同预分配槽隔离构造/捕获成本；生产pool acquire、material capture不在计时范围内。
- 先保留逐packet owner，原型缓存不额外延长backing读者寿命。
- pilot两次native正确性均PASS/errors=0；第二轮出现外部link.exe及CPU干扰，原计划整组三轮性能数据拒收。改为独立case缩短后续占用窗口，保留原始pilot证据。

## Surprises & Discoveries

现有GetViewVersion不覆盖所有内容/子GPU stream变化，不能直接作为生产缓存完整失效依据。
独立case仍有约47–54秒初始化/退出，四进程总约196秒；计时仅围绕CPU RecordAndClear或构造/析构，不包含初始化。
无已识别外部干扰不等于无调度/频率波动，1/8几何部分组的进程间范围仍很大，不能只凭中位数降幅放行。

## Validation

检查未提交A/B版本、真实native旧/新字节、pending worker覆写拒绝、Clear后owner释放与worker原地更新恢复、构建异常后不污染缓存、uncacheable fallback。
本原型不提交GPU draw；现有GEOMETRY-VERSIONS的native测试独立保留，不能把其通过等同于新封包backend已验收。

三normal各31轮，四路径交错，完整1116行录制数据、93对构造数据均保留；GBV不参与性能统计。每轮draw=4000、VB+IB捕获/命中合计8000。
缓存full captures为2/16/128，其余为命中；不同路径均保留逐packet强引用、instance_count=1，无合批。
采用仓库P50判断规则：三进程中位数区间分离，差值大于两侧最大重复范围且大于基线5%，否则NO_CLEAR_CHANGE。

| 几何数 | 原路径 ms | 仅缓存 ms | 仅轻量 ms | 组合 ms | 明确改善项 |
| --- | ---: | ---: | ---: | ---: | --- |
| 1 | 1.5542 | 0.7826 | 1.5489 | 0.7422 | 无：重复范围较大 |
| 8 | 2.3509 | 1.2235 | 2.2858 | 1.1476 | 组合；仅缓存仍未超过重复范围 |
| 64 | 1.3786 | 0.7377 | 1.3437 | 0.6919 | 缓存与组合 |

64几何仅缓存-0.6409ms/-46.49%，组合-0.6867ms/-49.81%。仅轻量-0.0349ms/-2.53%，NO_CLEAR_CHANGE。
组合相对仅缓存再少0.0458ms/-6.21%，该局部增量通过门槛，但绝对量很小。
独立构造/析构0.1819→0.1396ms（-0.0423ms/-23.25%，IMPROVEMENT）；不能当成整个逐draw路径的同等比例收益。

普通封包320→224 bytes；间接原型328 bytes；payload槽仍5376 bytes，未缩小池内存。缓存每recorder65544 bytes，为后续集成需要评估的开销。
测试二进制身份：runtime-02 RhiValidation SHA256 `87e74623b0f8fd925ea217ee2aea94cf24242a9189936c04816c8eee5755e043`，
Engine_d SHA256 `2e8fab614e23b007f10fa49037f6922298bf63ffcb36350636418b0cfeb868e8`；相关8份生产源码hash未变。
入口末次仅按代码风格拆行，无语义变化。原始run-manifest.json记录pilot整组拒收，standalone-run-manifest.json及comparison.json是本轮有效索引。

## Known Follow-ups / Blockers

生产完整invalidation及backend typed destruction尚未实现；这些是后续迁入条件，不是原型PASS自动放行。
Debug局部实验不能证明Develop/Release或真实PickBuffer/DynamicMotion收益。生产集成需完整mutation token/线程失效协议、GPU stream fallback、Clear/异常/原生fence门禁、同场景实际Pass A/B；缓存容量与内存还需按实际CommandBuffer数量评估。

## Outcomes / Resume Protocol

P0限定正确性PASS，性能为上述分项结果；建议优先集成快照复用，轻量封包暂缓，不能用布局缩小解释剩余数毫秒增量。
本轮按用户最新要求停在测试阶段，尚未迁入生产。完整报告见专属目录RESULT.md，复算入口analyze_standalone.py。
恢复时先读取本文件、progress.md及有效manifest，明确生产迁入决定与范围，再实现和验收；不要复用已释放的CPU时段或挑选pilot数据。
M3整体仍PARTIAL，M4未开始。
