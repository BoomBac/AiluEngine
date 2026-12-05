# S2-M2 · Animator 运行观测、事件和自动化断言

## Purpose / Scope

Agent 可在固定步运行后知道实际状态、转换进度、Motion 采样、参数与失败原因，不必推断动画截图或读内部内存。复用 AnimationInstance/AnimationEvaluation 和现有事件，不改变动画行为。

## Relevant Files

`AnimationSystem.*`, `AnimationInstance.*`, `AnimationController.*`, `AnimationEvaluation.*`, `AnimationEvent.*`, `Skeleton/SkeletonAnimationBinding.*`, `SpriteAnimationBinding.*`, `ScriptAnimator.*`, `GameplayRunSession.*`, `AutomationGameplayService.*`（共享）。

## Implementation

### 1. Runtime Snapshot

在 `AnimationSystem` 增加小型、按 Entity 读取的原生 value snapshot 或等价 API。确认真实 instance 生命周期、pending commands、线程/WaitFor、assets revision；不暴露 `_controllers`/`_animation_instances` 的引用或裸指针给外部异步访问。

必要字段：entity GUID/run identity、controller/clip/skeleton asset refs（已解析/缺失）、当前 state 名称、next state、state time/motion duration/normalized time（区分 unwrapped 和 loop phase）、transition elapsed/duration/progress、parameters 实际 typed values、queued command count（可用时）、evaluated motions 和真实 blend weights、root_motion（实际有值/是否已消费可区分）、Sprite 帧或 skeleton binding 状态、diagnostics。direct clip 无 controller 时独立 mode，不伪造 state。骨骼矩阵默认不输出；仅可选少量指定 bone transform，且明确 local/global space。

- 输出权重从实际 `AnimationEvaluation` 读取，不能把 elapsed/duration 直接当作所有 motion 的真实权重（除非该实现就是线性）。未初始化、资产未 ready、动画跳过或未 join 时返回明确 unavailable/stale。
- 在现有 owner thread、`AnimationSystem::Update`/求值完成且相关 jobs safe point 后采集；不得在 RPC 中推进动画或无意义阻塞每帧。正常运行无 observer 时不采集全量。
- `animation.inspect` 允许读取当前实例；`gameplay.snapshot` 通过 S0 domain selector 返回，时间点/scene revision 与 run 对齐。

### 2. 事件、转换和诊断

复用 `AnimationEventQueue`/现有 ScriptAnimator event router，记录真实事件名、source state/clip、sample time、entity、step、sequence。明确事件在 loop、transition、跨越多个 key 时的真实触发规则；不修改 Lua 既有行为。新增状态 transition trace（begin/end/from/to/reason）若需要，由现有状态推进处小量记录或比较前后实际状态，按需启用、有界；不能把每次 snapshot 的相同 state 误记为进入事件。若无法可靠获知某个 transition 中间阶段，就标注缺失，不凭空补全。

诊断重点：missing clip/asset、invalid controller/parameter、unbound skeleton tracks、等待未满足的 exit time/条件、transition priority 抑制、速度为零或未初始化、root motion 未消费（有真实证据才报告）、expected animation event 缺失（仅相对 fixture/user contract，不默认所有 Clip 必须有 Attack 事件）。需要 condition trace 时复用现有 evaluator 的判定结果，不另写一套状态机。事件截断、step mismatch、stale asset revision 明确。

### 3. 控制与断言

优先现有 `ScriptAnimator` 参数控制 + `gameplay.input` 驱动真实 gameplay；如需要隔离 controller 测试，使用现有队列提交明确 step 的参数命令，返回消费状态；不要提供随意写 `_current_state` 的接口。Lua 缺失必要 getter 可最小补充并生成声明，不把所有 internal state 暴露可写。

扩展 `gameplay.assert`：animator_state（可区分 current/next）、parameter equals/near、transition_progress 范围、motion_weight 容差、animation_event occurred/count/step range、binding_valid。与 run identity/Entity GUID 匹配；失效/截断不能 PASS。按 S0 的统一错误与报告结构，避免另造测试 runner。

## Validation / Acceptance Criteria

- [x] 固定步 60Hz controller fixture：Idle → Run → Idle、Attack Trigger/exit、事件发出、blend 中间时刻真实 weights、非循环终点、loop wrap、参数命令消费，使用事先确定的 oracle；同配置两次 replay 行为一致（不要求跨机器 bitwise）。
- [x] 2D Sprite animation 与 3D Skeleton Clip 各一 fixture，证明 snapshot 不依赖只在可见 skinning 时才存在的数据；动画 skipped/未 ready 标明真实状态。
- [x] 缺失 motion、错误参数类型、不满足转换条件或缺事件的故障注入：诊断/断言失败具体，修复后同一 replay PASS。
- [x] 切 Scene/Stop/disable/reload/Entity generation reuse、观察者移除及有界事件溢出；无悬挂引用、旧 trace 不进入新 run。原 Lua 事件与 RootMotion 行为回归。
- [x] 相关动画/Script/Gameplay smoke、真实公开 MCP `gameplay.step/snapshot/assert` 回放和 build-debug PASS。日志/trace/证据路径独立。

## Outcomes / Resume Protocol

交付原生 runtime snapshot、按需 trace、诊断及断言 adapter；更新实际 schema/API、integration requests、S2 progress。独立 commit，M2 PASS 后进入 M3。


### Owner evidence / final Integration PASS

Source2ec26656 has Debug/native84/adapter55/animation16/Script13 and actual C# MCP PASS363main/365includingcleanup.
Evidence/limits are in m2-acceptance.md. Integration5a3285a1 CLOSED the lifecycle row with scoped reload evidence: native directly tests
edit-revision invalidation and real same-GUID BlendSpace publication/fresh binding, not a literal ReloadAsset call or retained-source live refresh;
unchanged M1 handler/reload passing evidence is retained. Stop/Scene/disable/full generation/unsubscribe/overflow/Lua/RootMotion are executed PASS.
Formal M2 PASS is in5a3285a1413267ca7ab66ac659aa5bd3626ddfdd final S2-M2 section and independent receipt.
Literal M2 ReloadAsset NOT_RUN remains explicit; source review confirms edit/reload both fresh-object publish and pointer OR editrev check handles preserved revision.
M3 predecessor gate is now released; no M3 implementation/runtime result is implied by M2.
