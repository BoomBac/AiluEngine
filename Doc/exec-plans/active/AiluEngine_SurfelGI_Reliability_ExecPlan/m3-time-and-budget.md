# M3 — 时间一致性与预算调度

## Purpose / Entry

M2 Passed。把视觉过渡与实际时间关联，同时在预算不足时保证新点、失效点和旧点都能获得更新。
样本可信度仍由真实样本量决定，不能把“经过时间”伪装成“已经收敛”。

## Relevant Files

SurfelGI.cpp::SetComputeParameters / lighting cursor、SurfelData/LightingData、surfel_common.hlsli、placement/lighting shader、现有 frame timing。

## Implementation

1. 分离渲染帧号、GI 更新序号、经过秒数、真实 ray sample 数和随机序列游标。确定时间由哪个已有 frame snapshot 提供。
2. 半径/贡献过渡改为基于经过时间的曲线，参考 60 Hz 保留当前名义速度；大 dt、暂停/恢复、cut 有显式处理。
   每个共享 lighting state 每引擎帧只累计一次时间，不因多相机重复加速。
3. 光照响应使用点上次有效更新后的 dt，而不是假设所有点每帧被更新；sample maturity 与 M2 响应历史独立。
4. 保留受控总 ray/update budget：新暴露、失效、可见高误差点优先，并为后台点预留公平份额。
   使用有界队列/分桶/轮转；不默认引入全池每帧排序、同步读回或无限 urgent backlog。
5. 定义过载退化：记录 backlog、覆盖年龄、有效 rays/sec、p95/max 更新间隔。不能静默提高总预算或永久饿死离屏点。
6. 若引入持久策略选项，兼容旧 per-frame 配置并清楚区分 rays/frame 与 rays/second；不让旧资产加载后出现隐式倍增预算。

## Validation / Acceptance Criteria

- 30/60/120 Hz 实测运行：在等 rays/sec 和相同时间轨迹下，半径/淡入/光照响应的 t50、t90 差异 ≤20%。
  同时保留相同 rays/frame 的对照，明确质量差异来自不同总工作量，不能混为一组比较。
- 预算饱和与未饱和两组：已请求 eligible 工作的实际预算不超过声明上限，固定夹具 max 更新年龄不超过预先冻结的公平性上界。
  上界从保留的后台预算与活动点数推导，不能等看到结果后填写。
- 256-sample 成熟度只能由实际 ray 贡献推进；暂停、低预算、跳帧不会凭空成熟；长期游标无短周期重复/溢出坏值。
- 大 dt/cut/pause-resume 不产生 NaN、半径超查询界或一次性无界 dispatch。
- 至少两种池规模与三档预算，记录 CPU/GPU 成本及响应曲线；Debug/相关 shader 和 M0–M2 回归通过。

## Exit

时间与预算契约、参数兼容和最坏更新年龄写入 architecture / progress。所有比较采用真实观测时间，不能只改 delta 参数模拟低帧率并称 live PASS。

## Execution / Frozen Validation Contract (2026-11-08)

本轮 artifacts：`F:/AiluEngine/TestArtifacts/surfel_reliability/m3/20261108_01/`；编辑前源文件已封存 `baseline-source`。
本节为 2026-11-08 冻结合约；最终 M3 Passed，M4 未开始。旧资产仍是 updates/frame × rays/update，不添加隐式 rays/second 倍率。

- 时间源：已有 per-scene constant-buffer `_DeltaTime.x`（Renderer 从 TimeMgr 墙钟快照填入）。Feature 每 graphics frame 累计一次；
  4096 tick/second 整数时间戳，首帧/缺席后恢复不补跑，单帧 dt 限 0.25 秒。相机 cut 不增加工作预算；半径仅收缩并保持原查询界。
- 名义速度：半径 `0.97^(60*dt)`，贡献过渡 `32/60` 秒，显示响应 `1-0.75^(60*point_dt)`；受影响照度均值使用
  `1-(15/16)^(60*point_dt)`，与默认 60 Hz/4 rays 的 M2 名义响应一致。真实 sample count、sequence cursor 和 GI update sequence 分离。
- 调度：每帧预算 B，保留 `F=max(1,ceil(B/2))` 个活动列表位置用于背景轮转，余量给新点/失效点及可见高误差点。
  固定活动列表 N 的任何 eligible 点最迟 `ceil(N/F)` 次成功 GI 调度获得服务；验证允许统计采样边界额外 1 tick。
  该公式在结果产生前冻结；动态 churn 不冒称固定 N 的严格上界，单独报告观察到的年龄。
- 固定调度夹具 N=512/2048，B=32/128/4096，理论上界分别为 32/8/1、128/32/1 次调度；实际 rays ≤ B×rays/update。
  30/60/120 Hz 等 rays/sec 用 8/4/2 rays/update，另保留各 4 rays/update 对照。t50/t90 仍用原 ≤20% 门槛。
- 暂停/异常 dt/整数 wrap 先做 CPU 合约测试，再做真实 GPU 调度与运行观测；CPU 模型不能替代 GPU 或 live 帧率证据。

追加运行诊断：原两房间夹具的真实频率未达到目标，保留全部结果。修正 native driver 的限帧等待：使用高精度 waitable timer，
小幅唤醒抖动不重置整个 deadline，长 stall 不补跑。另增加固定 384×192、单房间三面+挡板的轻量模式，仅用于判断生产
Renderer/Surfel pass 在较低夹具开销下是否能产生真实 120 Hz 观测；不更改原两房间矩阵、M0 ROI 或任何数值阈值。
该模式关闭 Debug layer，不能作为 InfoQueue/GBV 证据；若未达到目标频率，仍不能通过跨帧率门槛。

## Current Outcome / Resume

状态 **Passed（2026-11-11）**；停在 M3，M4 未开始。当前证据根：
`F:/AiluEngine/TestArtifacts/surfel_reliability/m3/resume_20261110_01/`，以 report.md、summary.json 和 progress.md 最终验收为准。
真实三帧率、预算/公平性、sample/epoch、M0–M2 回归和正常 shutdown 均通过。旧失败与弃用 observer 实验保持原状态。

## Repair iteration / 2026-11-09

Artifacts: `F:/AiluEngine/TestArtifacts/surfel_reliability/m3/fix_20261109_01/`。旧失败证据保留，当前修复仍属 M3。
次级选灯/天空采样改用绝对 sample cursor 与 epoch，消除 ray 在帧内的分组和 frame index 对随机输入的影响。
Compute artifact fingerprint 在成功编译/加载发布时缓存，查询只读取同一变体的已发布身份；不改变 hash 算法或热重载失效含义。
配对 native 验证在同一池内顺序运行 30/60/120 Hz 的 8/4/2 rays 和各 4 rays 对照。每次清光照后累计 2048 rays 作为初态，
保持原单房间、384×192、spacing=4 与 ROI；阶跃 10→20 后单独清光照，以 16384 rays 的无偏历史建立参考。
测试 feature 在 Renderer policy 之后保留实际 geometry/deferred/depth/Surfel passes，移除无关效果；不修改生产 Renderer policy。
观测 shader 仅在 ROI 外前 32 行编码生产池状态，ROI 输出真实 GI。相位按实际 render tick 推进，避免异步 capture completion 改变初态。
须检查真实频率、同槽位/初始 cursor、reference 非 responsive、连续 capture 后再比较原 t50/t90 ≤20%；以上协议不预先代表通过。

## Discarded observation experiments / 2026-11-10

下列 sampled/crop/pacing 是诊断历史，不是最终驱动；已从测试源码移除。

- `geometry-sampled:30/60/120` 保留原单平面/挡板、384×192 生产视图、grid=16、8/4/2 rays 与原出生/收缩轨迹。
  先对空池运行 60 帧维护/网格以预热 PSO；出生仍逐帧读取，以确认真实零权重 cohort。
- 半径阶段仅降低 observer 负载：`frame_interval=ceil(target_hz/20)`，目标 30/60/120 分别每 2/3/6 帧读取一次。
  所有生产帧仍完整执行，dt 来自原墙钟快照；不跳过维护/迁移/网格/lighting。pause/cut/return 保留逐帧读取。
  manifest 间隔必须与声明相同，shader frame 必须等于捕获 engine_frame；actual_hz 用完整 engine-frame 跨度 / 实测墙钟，不用 observer 样本数冒充渲染频率。
- pacing 用高精度 timer 与持续 deadline；允许最多四个周期的有限落后，长 stall 丢弃 catch-up。500 ms pause 仍重置 deadline。
  该策略不改 TimeMgr dt，不增加单个 frame 的预算或 dispatch；每帧仍写原始 wall timeline。
- 几何 strip crop 未改善 cadence，首版还因测试材质跨 shutdown 析构而异常退出；修正退出后仍无收益，已从最终测试代码移除，失败源码/数据保留。
- 两套 grid build 合并相容 UAV 阶段并保留全部 6 dispatch/6 barriers；readback 只移除无消费者的字节统计日志扫描。
  新版本必须独立完成回归，旧 SHA 的 M0/M2 图像不转述为新二进制证明。
- 私有 shader 的准备在启动前检查 marker；错用 camera probe 的 paced_final 组被分析器拒绝，保留为协议失败，不能参与曲线验收。
- 旧 Engine 配合 full build 后仓库新版 BlenderLiveLink plugin 出现 `0xc0000139`。后续 Editor 对照使用同一当前 Engine/Editor/plugin，并记录插件 SHA。
  启动失败不是 GI 曲线，也不据错误导出符号推断具体音频问题。

## Final observation / acceptance — 2026-11-11

geometry_30/60/120_sealed 使用本轮原始完整逐帧 geometry-offscreen 驱动，没有 observer 降采样/crop/pacing 改动。
最终 Test 源码仅新增 full-60hz 参数用于 M2 elapsed-time 阶跃回归。生产采集将拥有的 CPU 快照交给既有 Core::ThreadPool，
session futures 在 shutdown 前 drain；GPU fence/map/copy 不变。两 grid build 保留原全部 dispatch/barrier。

最终重建样本门控 87.5% 4–6 + 12.5% 4–5；20% 新 cohort 细节失败、10% 运动失败均保留。12.5% 独立三次完整静态路径和同帧同池
R11/R11 细节对照通过；B10 通道的 legacy20 仅诊断。未改变任何冻结阈值/ROI/曝光/spacing/rays/budget/query 范围。
最终数值、成本、InfoQueue 适用范围、版本和恢复信息见 progress.md 与最终报告。M3 Passed；不开始 M4。
