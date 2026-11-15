# M3 — Deterministic Gameplay Test Harness

## Purpose

让 Agent 可编排地启动、固定步进、注入输入、读取状态、停止游戏，并生成可重放的结构/行为/视觉证据。

## Scope

- Game Run 会话：start / pause / step / input / snapshot / stop / status / cancel（拟定语义，允许统一为少量方法）。
- 输入注入通过 Input Action 层，而非 Win32 模拟键盘/鼠标。
- 固定模拟步数、随机种子、运行状态快照、基本行为断言和 Runner 报告。
- Play/Test 场景隔离与可靠恢复；与现有捕获接口关联。

## Non-goals

不承诺全 GPU 确定性、不引入外部物理引擎、不要求所有 Editor 场景完全无头加载、不替代现有引擎 smoke/性能基准。

## Architecture Constraints

- **运行时原语放 Engine**，不得依赖 `AiluAgentPlugin`；Editor 负责方法暴露与项目上下文。
- 与 `Application` 现有 frame/fixed-update 协调，明确 fixed step 和 rendered frame 不同。
- 不能在 Automation 主线程回调中循环调用自己负责调度的帧 Tick，避免重入/死锁；采用 RunSession job 状态机逐帧推进。
- 输入事件按模拟步编号投递，定义同一步内顺序和释放行为；停止后清理所有注入的状态。
- Play/Test 使用 clone/temporary scene 或同等可靠的可回滚隔离；不能污染用户编辑场景的 Undo/Dirty。

## Baseline

`Application` 已有 fixed-step 机制、Editor Play/Simulate Mode、`SceneMgr` 更新；`AutomationBatchRunner` 有 offscreen/CPU 测试；`InputSystem`、Lua 与 Physics2D 已存在，但并未核实可复用的确定性注入入口。

## Target Outcome

一个简单测试场景在相同 seed 和输入序列下多次运行得到相同（或明确定义容差内）的玩家位置、碰撞/得分事件与状态摘要；运行结束恢复原 Editor 编辑状态；失败提供可重复的输入轨迹和诊断。

## Relevant Files

`Engine/Inc/Framework/Common/Application.h`、`Engine/Src/Framework/Common/Application.cpp`、`Engine/Inc/Input/*`、`Engine/Inc/Scene/Scene.h`、`Engine/Inc/Framework/Script/*`、`Editor/Src/Automation/AutomationBatchRunner.cpp`、`Player/Src/*`、新建的 Editor Gameplay Automation adapter 及 Runner 测试文件。

## Implementation Steps

1. 梳理 Application `BeginFrame` / Input / FixedUpdate / Script / LateUpdate / Render 的精确时序；记录所有外部时间依赖与随机源。
2. 定义 `GameplayRunConfig`：`scene_guid`、`seed`、`fixed_delta_time`、`max_steps`、`render_policy`、`artifact_policy`；定义 step 为 **固定模拟步数**，不与渲染帧混淆。
3. 建立 `GameplayRunSession`（由适当 Runtime/Test Runner owner 管理）：`idle/starting/running/paused/completed/failed/cancelled`，以 `run_id` 标识，支持快照/报告。
4. 实现 Input Action 级测试注入：每步先处理测试输入，再更新 Lua/Physics；追踪按下/抬起/轴输入；测试超时/停止时强制清理。
5. 实现最小 `gameplay.run`（或 `gameplay.start`）、`gameplay.step`、`gameplay.snapshot`、`gameplay.status`、`gameplay.stop`，长请求返回 job ID 后轮询，不能等待 Editor 主线程自己推进。
6. 实现只读 State Snapshot 的白名单：Entity GUID + Transform、2D 速度、脚本可公开标量、碰撞事件摘要；不可暴露裸指针或无限 ECS 数据。
7. 定义断言格式：entity_exists、position_near、value_equals/within、event_occurred、scene_error_count，失败产生规范报告与必要截图。
8. 在轻量 Pong/移动角色 fixture 中测试 60/120/600 steps、输入重放、重复 seed、暂停继续、取消、Editor 退出和恢复。
9. 把与 M2 Capture 关联的 screenshot 绑定到 `run_id + step_index`，对 AI 暴露读取入口。

## Acceptance Criteria

- [x] 同 seed、同起始 Scene 状态和输入序列，在规定环境/容差内重复获得一致 State Snapshot。
- [x] `gameplay.step(120)` 语义为 120 个固定模拟步，不以 wall-clock 时间推算。
- [x] Agent 不需要系统键鼠即可驱动角色移动和输入 Action。
- [x] 暂停/取消/断线/退出后输入状态、Play 状态和 Editor 场景均正确恢复。
- [x] RunStatus、断言错误、step-index、capture 产物可机器读取；不阻塞主线程。
- [x] Debug 构建、现有基础 Smoke 和新增 Gameplay Test 通过。

## Validation

最小 2D fixture 3 次重复运行、状态 hash/容差比较、异常中止回归、停机后场景 revision/dirty 检查；`F:\AiluEngine\TestArtifacts\ai-native-engine\m3\`。

结果（2026-11-14）：Debug 全量构建 exit=0；Editor batch `M3.*` 5/5 passed（3 次 determinism、120-step pause/resume、
assertions、cancel、600-step long run）；live MCP `gameplay.start/input/step/status/snapshot/assert/capture/stop` PASS，
capture PNG 21477B，`run_id=mcp-gameplay`、`gameplay_step=60`；M0/M1/M2 回归无失败。

## Decision Log

- **D-005 定稿**：固定步默认 `1/60`，允许 `0.0001..0.1`；`gameplay.step(N)` 是 N 个固定模拟步，按每帧最多 16 步的
  session Tick 推进，不以 wall-clock/frame 数替代。State hash 对位置/旋转/缩放/速度量化到 1e-3，repeat 测试使用
  0.01 位置容差。
- 运行隔离使用现有 `SceneMgr::EnterPlayMode()` scene clone + `ExitPlayMode()` restore；Automatic Application scene/input
  update 在 run 期间关闭，由 `GameplayRunSession` 手动按 step 顺序执行 InputSystem → FixedUpdate → Update → LateUpdate。
- 输入通过 InputAction override（`HarnessMove`/`HarnessJump`）和禁用硬件 polling 注入，不使用 Win32 键鼠；每个 step
  重新计算 active command，释放后清零。
- Snapshot 白名单：entity GUID/name/enabled、local transform、2D linear/angular velocity、最多 128 个实体、最多 128 个事件。
- `gameplay.capture` 是独立 external-effect 方法，把 view capture 绑定到 `run_id + gameplay_step`；原 `render.capture_view`
  仍可单独使用。
- seed 目前是 run metadata；首版 fixture 不依赖随机源，因此尚未建立 Engine RNG 所有权。

## Surprises & Discoveries

- 固定时间步只保证调度有界，不自动保证 Physics/Script/GPU 结果的跨环境完全确定性。
- SceneView/GameView/Probe 的 Update 依赖 `Application::_is_playing_mode`；`EnterPlayMode` 必须在手动 step 前调用，
  `ExitPlayMode` 在 stop/cancel/fail 后恢复 source scene。
- 手工执行 `SceneMgr::FixedUpdate/Update/LateUpdate` 时必须关闭 Application 自动 scene/input update，否则会发生双重
  step 和非确定性输入。
- Play-mode clone 不改变 source scene edit revision；M3 测试以 revision 相等作为场景恢复检查。
- M3 fixture 使用 Editor 内部 `GameplayProbeSystem`（tag `GameplayProbe`），不依赖可编辑 InputActionAsset 或 Lua 文件；
  这样能先验证 Runtime 原语和输入注入，Lua 公开标量留待后续。

## Known Follow-ups

- 更复杂行为（NPC/导航/多机）与性能压力测试不属于首版；M4 将把构建好的内容作为 Runner 输入。
- 脚本公开标量、真随机源所有权、per-step screenshot 序列、physics fixture 的 collision assertion 仍可扩展。
- `render_policy` / `artifact_policy` 目前是配置 metadata，未实现逐 step 渲染或自动 artifact 策略。

## Outcomes

M3 完成并通过验收。新增 Engine `GameplayRunSession`、InputAction override/手动 polling 控制、Play-mode 隔离、
固定步 state snapshot/hash、bounded events、`gameplay.start/step/pause/resume/input/snapshot/status/assert/capture/stop`、
Editor `GameplayProbeSystem` 和 live MCP 验证。证据与状态见 `progress.md` 和
`F:\AiluEngine\TestArtifacts\ai-native-engine\m3\`。

## Resume Protocol

M2 `passed` 后开启；先做最小固定步输入注入 + 状态一致性，不可先堆完整行为 DSL。
