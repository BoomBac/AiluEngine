# M1 validation — 2026-11-05

**Gate: PASSED（Benchmark Core 的明确范围）**。M2 未开始；不授予历史 RHI 性能、完整引擎正确性或用户视觉验收。

证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m1-20261105-001/`。
入口：`validation.json`、`independent-audit.json`、`workspace-integrity-final.json`、`core-final-07.log`。
HEAD `49e7139483ac46ed33c111154eeb537bf0cff502` / master；保留 M0 dirty，本轮未提交。

## Implementation and source

- `Test/RunBenchmark.ps1` / `.py`：PowerShell7 + Python 标准库薄 adapter，复用原 RHI/Editor wrapper 与旧分析器。
  显式实参/PID/时间/退出码/二进制 hash、真实 GPU LUID/driver、环境/时钟端点、case/workload/hash、13 份源码快照。
- `BenchmarkCases.json` / `BenchmarkSchema.json` / `BenchmarkData.py` / `AnalyzeBenchmark.py`：v1 JSON/CSV、完整 availability/reason、
  真实 source-frame、精确 uint64 Fence、原始数据保留、明确 warmup、线性分位数与无效分母，离线可重算。
- 原始 AnalyzeRhiPerformance.py / CompareRhiPerformance.py 字节不变，Debug adapters 仍要求旧分析器 PASS。
  wrapper 仅新增 configurable root/timeout/进程身份及隔离依赖 staging，不修改旧 golden/冻结阈值。
- `EditorMain` 持有有界 collector/订阅，异常解除订阅；serialized before-update 连续边界记录实际 engine frame ID。
  热路径预分配，无逐帧文件/JSON/截图/GPU readback；Tick 后导出，finalization 前复用 native PNG/DDS capture。
- benchmark preset 通过必填环境根隔离 Release /O2；Tracy/Profiler/DebugLayer/PIX OFF；现有 preset 保持不变。
  wall case v2 固定配置相机，避免 dt 插值漂移。GPU 时间显式 unavailable，不从 wall 推断 GPU busy。
- 使用/限制/重算命令见 `Test/BenchmarkUsage.md`。架构事实已同步 editor-runtime-boundary.md。

## Gate evidence

| Gate | Result | Evidence |
| --- | --- | --- |
| CORE-01 | PASS | 独立小样本 oracle、与旧 Percentile 一致；九轮另以 statistics inclusive quantiles 核算 |
| CORE-02 | PASS | NaN/Inf/负数/缺列/短样本/重复/坏 warmup/次要指标异常均拒收 |
| CORE-03 | PASS | 未完成 Fence INVALID；超过 2^63 的 ID 精确解析，不经 float |
| CORE-04 | PASS | 非零/超时/缺 executable/golden 均非 PASS；失败仍输出完整指标列 |
| CORE-05 | PASS | 原分析器/比较器未改；合成16组冻结 PASS/REGRESSION 与旧规则一致，baseline 字节保留 |
| CORE-06 | PASS | 成功/非零/超时/缺 executable 后恢复 dirty bytes；原有 sentinel 存活，mutex 排它；真实9/9保护文件一致 |
| CORE-07 | PASS | RHI compute65、Debug EmptyEditor 各3轮，native/旧分析器/归一化全部 exit0 |
| Optimized collection | PASS | Release wall v2 独立3轮，每轮120 warmup+120 sample，严格 Debug golden 一致 |
| Build | PASS | build-debug-camera-final.log/json、build-rhi-final.log/json、build-benchmark-03.log/json，全部 exit0 |
| Offline/statics | PASS | 11 tests；独立 audit；normalized 三文件重算字节一致；Python AST/JSON/PowerShell syntax、diff check |

## Accepted cohorts

每组使用完整三轮，不剔除慢帧。选择依据是构建/正确性/前台/数据完整性，未按耗时挑选。

| Case | Cohort under runs/ | Primary scope | P50 per repeat (ms) |
| --- | --- | --- | --- |
| rhi.compute65 v1 | 20261105-114509-27b59a7e/rhi.compute65 | Debug serialized validation probe | 34.41405 / 34.94125 / 34.74795 |
| editor.empty v1 | 20261105-114712-9e4bdd94/editor.empty | Debug serialized validation probe | 30.54765 / 27.10245 / 25.16955 |
| editor.empty.wall v2 | 20261105-121849-802e783f/editor.empty.wall | Release main-thread frame wall | 8.16735 / 8.00470 / 7.98150 |

总计9轮、1080 sample / 2160 raw rows；sample invalid=0。warmup/sample、实际 ID、Fence、exit、schema、源码快照与恢复记录独立核对。
优化三轮 P50 标准差0.10127ms，仅为这三轮描述，不作显著性/噪声预算阈值结论。Debug 与 wall 范围不同，不计算收益百分比。

硬件 GTX1050 / LUID `0x000000000000CC02` / driver31.0.15.5161；i7-8700，Win10 19045，MSVC19.50.35727.0，SDK10.0.26100.0。
seed17，120 warmup/120 sample；Compute320×180/65 dispatch，Editor1280×720窗口/704×384 target、VSync配置ON、串行/GraphicsJobs OFF。
Seed 实际传入 Compute native CLI；EmptyEditor 不含随机 workload，seed 仅保留统一 invocation 元数据，不声称设置了全引擎随机状态。
Compute golden `0d277c493be728dd91feaf85de5f5420d194223fe4c5ed300ab22c0110d8b1dd`；
Editor Debug/Release native payload 均 `ab90e24fefc01ccd6404970b6c125ad27f0ce4e044a3289599d66d3b098898c4`。
最终 Release Editor `F6AEBC3C49BE41D06A753A87E107C6C4A45C95FBD36E0FED185D517D79251DF7`，
Engine `B5438D7145E7582351C4BA0DF020EBE24FEC24D20128C5E6487961A88D829281`。
Debug 实测早于最后的 benchmark-only 相机修复，原始二进制/源码版本分别记录在各轮 manifest；最后 Debug 编译验证通过，legacy 条件分支未变。

## Rejected attempts and fixes

- 最初离线测试发现失败零数据时缺指标列，修复；早期 red/green 日志均保留，最终11/11。
- 首次 Release 编译缺显式 CommandBuffer/GraphicsContext/RenderingStates include（Debug 传递 include 曾掩盖），修复后编译通过。
- `20261105-113736-40413aca` RHI 旧分析器通过，新规则拒绝首次空数据库加载诊断。源码确认 fixture 会创建空 DB；
  现仅允许声明案例、精确任务路径、三类加载签名且最终 DB 恰为 {"assets":[]}，逐条记录 diagnostics，其余错误仍拒收。
  原拒收结果保存在原目录和 rejected-source，不重写为 PASS。
- `20261105-115127-c6c5d992` Release loader `0xC0000135` / 无样本：缺 FBX SDK DLL，新增显式 staging。
  Debug SDK 字节与先前三轮一致；Release SDK hash 见 dependency-verification.json，各轮也记录。
- `20261105-120007-892c5e15` 前两轮 PASS、第三轮前台失败；`20261105-120724-01adcaa6` 前台失败。
  诊断证明 LockApp 前台，未操作锁屏/用户进程。用户解锁后继续；这些不完整 cohort 不进入 accepted 三轮统计。
- optimized-adapter-04：隐藏 metadata 子进程的本地编码异常，尚未启动 native。改为显式 UTF8 JSON/bytes 和注册表电源 GUID；错误日志保留。
- `20261105-121252-8f1b97f0` 第一轮 PASS、第二轮严格 golden INVALID；相机Y从3变为2.9999，962像素不同。
  源码静态相机 Lerp 随 dt 有舍入漂移。仅 wall v2 SnapTo/插值0后新完整 cohort 三轮严格一致；没有修改参考/容差。
- 所有重试使用新目录；未删除坏帧、覆盖旧 raw、修改历史 frozen 值，未终止任何用户 Editor。

## Limits and follow-ups

- 电源/频率/温度/后台负载未控制，记录时钟端点；前台只观察激活，非每帧监测。优化采样期无桌面截图，结束后 native PNG/DDS。
  PNG 已检查；这不是用户视觉验收。VSync配置不保证每个采样区间都受显示刷新同步。
- legacy secondary RenderingStates 是已发布快照，旧 timer rolling 只诊断；GPU queue elapsed 不是 GPU busy。whole-process message coverage 仍有限。
- 采样开关开销四配置、长期漂移/完整产品场景/正式回归阈值留后续；M1不授予这些门禁。
- RTX5070 冻结原始数据本机缺失，保持 UNKNOWN/INCOMPARABLE；历史25个FAIL不变。
- M0 初始化失败 cleanup AV 与 Type allocator warning 未在本阶段修复，不声称 leak-free。
- 只完成M1；M2没有读取/执行。本计划仍active。
