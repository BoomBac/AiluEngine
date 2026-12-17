# M6 — Automated Playtest & Red/Green Repair

> M6 PASS · 2026-12-17。本轮停在 M6。前置 M5 PASS。目标：降低 Agent 用现有 Gameplay Harness 做真实玩法验证的调用和观察成本，不是重新实现模拟系统。

## Purpose / Scope / Non-goals

建立简单、可版本控制的试玩 scenario 文件与 Python runner，组合既有固定步进、action 注入、事件、snapshot、UI 观察、capture、assert。失败报告直接指向对应阶段/实体/脚本/事件；支持一次故障红绿验证。非自动规划玩家、RL、全流程视觉评分或新物理时钟。

## Baseline / Relevant Files

`Editor/Src/Automation/AutomationGameplayService.cpp`、GameplayRunSession 所在 Engine Gameplay、`Editor/Inc/Automation/E2EGameAcceptance.h`、对应 cpp、`Editor/Src/Automation/AutomationUIService.cpp`、ViewCaptureService、EditorLogService、`Doc/architecture/{e2e-game-acceptance,runtime-lifecycle}.md`、`Test/RunE2EGameMcpSmoke.ps1`、现有 native UI acceptance、M1 SDK。

## Architecture Constraints / Target Outcome

### A. Playtest spec

新格式是测试资产/SDK 输入，不是游戏数据、不是 Engine 解释器。第一版普通 JSON（YAML 不引外部依赖），schema/version、project/scene URI、seed、fixed_delta、max_steps、wall timeout、明确 action map、script expected hash/scene revision（必要时）、有序 checkpoint 与输入。例：
```json
{
  "version": 1,
  "scene": "project://Scenes/Park.almap",
  "fixed_delta": 0.0166666666667,
  "seed": 1,
  "max_steps": 240,
  "actions": [{"name":"Build","type":"button"}],
  "inputs": [{"step":5,"name":"Build","value":{"type":"button","value":true},"hold_steps":1}],
  "checkpoints": [
    {"step":0,"capture":"initial"},
    {"step":120,"assert":[{"kind":"event_occurred","event":"facility_created"},{"kind":"event_occurred","event":"balance_changed"}],"capture":"built"}
  ]
}
```
字段只在 client mapping 中解释，现有 gameplay.start/input/step/snapshot/assert 参数以 real schema 为准。step 为固定模拟步而不是 wall time/rendered frame；验证 sorted/unique checkpoint ID、input 合法、max budgets；反复运行同 seed 的 scripted metrics，不要求 runtime-spawned GUID 或跨平台像素严格相同。

### B. Runner / diagnosis

SDK `playtest.run(path, artifacts_dir)`：只在 Edit/no-other-run 时 start，记录 run_instance/scene revision；排队输入→分步→等待 checkpoint→有界 snapshot + domain selectors→native assert + 独立 fixture 断言→capture read→finally stop；任何失败/timeout/cancel 的 ownership 无歧义，若 session 已换立即停止，不能 stop 非本 task 的 session。只读观察不影响 simulation；不额外推进 UI/physics。
- 业务指标：优先 Lua gameplay.emit_event 结构化 payload 与真实 snapshot/domain；若现有 payload 是 string 则按已约定数据解析，拒绝伪造事件。重要业务数据如余额另设独立断言（实际 state read via existing supported API/fixture telemetry）；不得将发出请求/截图当余额变化证明。
- 复用现有 gameplay.assert，必要 SDK 对 bounded snapshot/value 执行简单等于、范围、事件 count、位置容差与事件序列断言。禁用任意代码 eval、无限循环、低层直接读 ECS 和大 JSON 拷贝。UI 真正互动通过已验证 ui.interact/native input runner；不支持的输入注入方式必须明确。实际 Player native input 与 Harness action override 分开报告。
- 捕获与 run_id/run_instance/step/frame/revision 关联；记录真实 PNG、日志首个错误及 stack（提供时）、断言期望/实际、关联实体/asset、input history（有界）、截断/丢失标识、last passed checkpoint、rc/status。提供 concise summary 和完整 JSON/artifacts，失败时可选最后 checkpoint 截图（无图时显式 unavailable）。
- max_steps、steps_per_tick、max log/texture bytes、wall time、取消；不盲目加大现有限制，不做 GPU readback 每 step。Headless/Harness graphics policy 按现有宿主支持，真实截图需要合法 graphics 路径。
- 保存独立 replay.json、acceptance.json 或同 spec 冻结 hash；修复游戏时不能改 oracle。若修改设计要求，另起 scenario version 并说明理由。
- 记录真实 RPC 调用、steps/second、首次失败定位时间（若可测）。加速只利用已有 fixed-step 安全推进或减少不必要 capture/roundtrip，不额外建 physics/update 路径。

### C. 两个真实用例与故障修复

M4/5 park：按顺序建造设施、余额扣除、重复/无效放置失败、游客/设施指标（尚未设计则用已有 capacity 值或实际 UI/交互状态，不虚构游客）、暂停/恢复；真实 HUD 观测与截图。第二个角色控制/交互 fixture：移动、交互、相机、事件/位置断言。
人为在 task-private fixture 中引入可定位故障：例如扣费金额错误或关闭建造 action binding，保持 acceptance hash 不变。运行得到 FAIL 且证据指出余额/事件不符；Agent 读取错误与脚本/组件状态，通过 M1/M2 修复并再次运行得到 PASS。新进程重开 replay 关键数字/事件一致。保留前后报告和 capture。

## Validation / Acceptance Criteria

- [x] 两个原生 scenario 可从 SDK/CLI 无手工逐条 MCP 调用运行；step 语义、输入、owner、timeout、cancel、错误和有界输出测试通过。
- [x] red-green 故障实测：原 fixture PASS、故障真实 FAIL、修复后相同 oracle/hash PASS；保存重开复测，无伪造事件或降低标准。
- [x] 报告记录期望/实际、指标与 first failure、真实截图及 step/revision、日志/错误状态；自动解析的断言与视觉检查结论分开。
- [x] 执行失败后无残留 active run、输入 override/自动 update flags/订阅/资源占用；源 Edit revision 不因 runtime 操作改变（除明确修复）。
- [x] 相关原 M6 GameplayHarness/E2E smoke、UI/Physics 对应受影响回归通过。记录测量与局限；更新 progress PASS。

## Known Follow-ups / Outcomes / Resume Protocol

不把本次场景固定策略推广为通用自动玩家；更多测试可由未来 Agent 生成并独立审核。M7 用此 runner 做完整游戏的 workload/回归。初始 NOT_RUN；最终验收 PASS，证据与历史失败见 progress.md 的 M6 final acceptance。

## Outcomes — 2026-12-17

已交付版本化 playtest spec (`Tools/GameCreation/ailu/playtest.py`、`Tools/GameCreation/playtest.md`、`examples/playtest/{park_playtest,training_playtest}.json`) 与 `Game.Playtest()` / `ailu playtest` / `ailu playtest-validate` 入口。
最终 `playtest-run-20261217-07`、Debug 构建 (`build-20261217-06`)、95 个 Python 单测、相关原生 CPU/GPU 回归及 7 张关键 PNG 独立实审全部 PASS；保留先前失败记录与边界说明于 `progress.md`，不继续进入 M7。
