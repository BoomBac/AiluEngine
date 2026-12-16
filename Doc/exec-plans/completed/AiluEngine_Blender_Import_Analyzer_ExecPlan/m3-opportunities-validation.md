# M3 — 优化机会反事实统计、耗时关联与真实场景报告

> 前置：M2 PASSED。已有同一 snapshot 的结构化理由和身份；此阶段只做诊断/推荐，不修改路由，不启动后续材质转换开发。

## Purpose / Scope / Non-goals

把“节点出现次数”转化为可行动的优化优先级；区分 potential affected identities 与经验证可完全消除的 planned identities。结合已有 Performance ExecPlan 记录（若可可靠关联）展示实际耗时。最终对 The Shed 输出真实报告并推荐后续 3–5 项工作。无需实际执行每个候选优化，也不强制再次全量烘焙 30–60 分钟。

## Baseline / Relevant Files

M0 reason/evidence 与生产 policy；M1 snapshot/identity/summary APIs；M2 Overview/Materials；现有 Blender Link 性能日志、计时 schema 与 `Test/BlenderLinkPerformance*`、Validation runner、之前 Performance ExecPlan。以实际当前模块名为准。没有匹配的历史数据就报告 unavailable，不创建第二套 profiler。

## Architecture Constraints

不为反事实运行 Cycles、GPU、纹理生成或修改节点；候选规则是受限的只读诊断评估，禁止挂到生产导出上。不能用节点名称推断数学/颜色/坐标等价。候选收益必须重算整个依赖影响（material、object atlas、mode、identity 去重），未知覆盖保守处理。不同运行/源版本/质量档位不可合并实际耗时；不得简单相加重叠 reason 或嵌套计时。

## Implementation

### 1. 候选规则与分级

为候选机会定义稳定 code、适用条件、证据和限制。建议优先以下几类，只有满足明确约束时才纳入 `proven`；其余标 `candidate` 或 `unknown`：

| Opportunity | 保守条件 / 注意点 |
|---|---|
| Constant Folding | 当前有效 Math/Map/Mix 的所有实际输入为常量，支持精确的具体运算和 clamp/类型转换；未知组、非有限数或复杂运算仅候选 |
| Identity Mix | 对实际支持的 MIX 类型/数据类型、factor/clamp 语义证明只取 A 或 B；不能只看到 factor=0/1 就假定任意 blend identity |
| Explicit UV Recognition | 显式坐标为生产实际导出的同一 UV（含 active/render UV、命名 UV、坐标系）；无法确认时仅候选 |
| Identity Mapping | 真实 Mapping 类型、输入/变换默认值及链接语义确认为 identity；不能忽略 sampler/projection |
| Texture Factor Mapping | 现有目标材质的乘数语义与图表达式等价；必须考虑通道、线性色彩空间、clamp/alpha/normal、纹理地址；不满足则候选 |
| UV Transform / Normal Strength | 识别可表达模式并明确需要 Engine support；未实现或未证明等价时不计 proven |
| 2D Texture Processing | 图只依赖兼容二维纹理/常量，颜色与过滤/mips/UV 坐标语义可证明；不确定则候选 |
| Partial Channel Bake / Surface Bake | 记录可疑通道分布、共享 UV/atlas 约束；不能宣称仅一个 channel 触发就一定能免去整个 bake |

单个候选可以包含多个 reason code，但不得因同一个 reason 的子码被移除就把整个分支自动视为 resolved。保留 source/role/path evidence。

### 2. 计算单项优化的反事实

在只读 planner/evaluator 中输入 `opportunity` 和当前 evidence，对明确满足条件的决策做模拟 replacement，不改变真实判断路径或 Blender data。用同一 mode、同一 effective export set 重新评估 material-level route、object-level forced bake、atlas requirement 和 dedup identity。优先使用 M0 的结构化决策证据或复用纯函数；不要为每个候选重新运行全部 depsgraph 或复制完整节点图。只有当所有阻塞条件（包括显式 BAKE、其他通道、不确定分支、object 联动）都已消除，并且相应唯一 identity 在反事实集合中确实消失，才计入 `provable_removed_identity_count`。若 identity 重新划分导致数量变化，报告 before/after known count 与 removed/net delta，不能仅按 GUID 字符串差集判断（应使用同一等价规则追踪仍有 work item 的逻辑身份）。

输出：opportunity_code、mode、affected_material_count、affected_identity_count、provable_removed_identity_count（无法证明为 null 或保守下界）、remaining_bake_count、unknown_scope、representative evidence、required Engine changes。多个单项机会结果重叠不可相加；可选计算一个明确组合并重新评估，不输出未经证明的总收益。结果属于潜在工作量收益，不是实际加速比。对无法可靠模拟的项，只列出 affected 和 evidence 并标 `candidate`。

### 3. 关联已有实测 Bake Timing

检查现有 `Bake batch` / `Bake session` / performance report 中的实际字段，优先复用 M0 之前的 Performance 诊断链路。如果已有按 material/identity/channel 的记录，接入当前 snapshot 查询；若只有 object/batch 总时间且一个 batch 多材质，保留 batch 级，不平均分给各材质。可增添极小的关联 metadata（run_id/source signature、mode、quality/resolution、真实 identity key 或稳定 binding locator、cache hit/executed/pass count、wall/CPU semantics），不改变 bake 或计时系统。

分析内临时 ID 不能跨进程直接匹配。只有可验证同一 source/version、同一有效 route 和 identity equivalence、mode 与实际 run 时才关联；记录 match/unknown coverage。过期 run 显示历史标签、不冒充当前场景时间。缓存命中不等于实际执行；区分 planned/actual/skip。时间 ranking 使用独立记录的 exclusive 或明确 inclusive 的 bake batch wall time，不与 transport/backpressure 混加。若只有日志片段或匹配不足，保留原报告链接/路径、显示 unavailable；缺数据不阻塞核心分析工具，作为可明确验证的 follow-up。

### 4. Automation / UI / 报告完善

扩展 M1 summary 的 opportunities 与 optional timing summary，给每个 opportunity 提供关联 material filter（例如 `opportunity` query，复用分页）；M2 Overview 点击机会跳 Materials，说明是 candidate 还是 proven（lower bound），详情展示 remaining blockers。实际时间表显示 run_id/quality/matching coverage；不能跨模式自动套用。

最终 `material_bake_analysis.json/.md` 内容：
- provenance、coverage、source/linked library 状态、版本和分析耗时。
- Full/Preview 独立 route totals；source/slot/object/identity 数量及膨胀比例。
- 决定性 reason 与 additional/approximation/identity 维度统计；Top reasons 按 unique identity 排序，明确重叠。
- Opportunity 表：affected、provable removal/unknown、剩余阻塞、实现成本和是否涉及 Engine；对候选不宣称必然消除。
- Top 慢材质/batch（仅可关联时），真实 timing/实际 pass/cache；缺失原因。
- 可追溯到逐材质/对象/slot/identity 的 detail，列出未知覆盖及限制；最后给出 3–5 项优先建议，说明为何工作量会下降和正确性风险。

## Validation / Acceptance Criteria

- Fixture：单一可折叠 blocker（可消除）；两个互相独立 blocker（只移除一个不可消除）；两个候选重叠（不可加）；显式 BAKE；另一个材质触发 atlas 的传播；共享 identity 多对象（去重）；Full/Preview 策略不同、missing/unknown、不同 UV/Mapping/sampler、Mix blend/颜色/clamp、linked library/instance。验证真实 route 未变化，反事实不会改变 production behavior。
- 时间关联 fixture：同 run/同 source 正确匹配，过期 run/mode/分辨率/身份不一致拒绝；多材质 batch 不虚构单材质耗时；缺失时显示 N/A。核对无重复计时框架。
- 使用实际 The Shed `.blend` 及可访问依赖运行只读 Analyze（优先 headless，另用真实 Editor 验证查询/展示），记录 Blender、插件、Editor 版本/哈希、场景和依赖覆盖、报告路径。至少一次重复分析确认计数稳定（非确定 GN 需说明）。不因本工具再执行整场景 bake；若已有完整 run 直接复用。如果没有真实 scene，标 BLOCKED 并附具体获取/路径需求，不用模拟数据当结论。
- 原窗口、Automation/普通同步相关回归仍 PASS；最终截图/报告可审阅。按历史优化记录要求记录问题、方案、原理、收益证据（没有耗时对比不强求）。
- Gate：真实 report、可信的 opportunity 统计与具体下一轮优先建议；时间缺失明确 unavailable，不能用估算代替；缺真实场景/必要测试时 gate 不得 PASS。

## Known Follow-ups / Outcomes / Resume Protocol

用户审核结果后另立材质转换任务；不要主动修改 AUTO/FULL policy。更新 progress 的最终 Outcomes、决策、发现、真实 evidence 与 blocker，保留各阶段失败历史。
