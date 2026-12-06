# End-to-End Game Acceptance

## Purpose

本文档描述 M6 之后长期有效的端到端游戏验收能力：如何用固定 prompt 和固定输入回放，验证 AiluEngine 能从空场景
构建、保存、运行、观察并修复固定 2D fixture 与跨 Physics3D/骨骼动画/Game UI 的 3D 游戏。该能力是测试/验收层，不是 Engine 内置的游戏生成器。

## Fixed fixture

固定输入不在引擎 checkout 内：E2E fixture 含下载/派生美术，统一放在测试产物根目录下，由
`AILU_E2E_FIXTURES` 指向“包含各 fixture 目录的那一层”。仓库只保留 driver 脚本。默认证据/产物根为
`F:\AiluEngine\TestArtifacts\ai-native-engine\`，fixture 位于其 `fixtures\` 子目录：

```text
F:\AiluEngine\TestArtifacts\ai-native-engine\fixtures\space-shooter\
  prompt.md                 固定自然语言需求
  game.recipe.json          固定 agent 产出：GameRecipe + Lua 源占位符
  project_assets.json       初始 CC0 纹理与 gameplay InputActionAsset
  replay.json               固定步进输入序列与 checkpoint
  acceptance.json           独立客观阈值、事件名和 tracked entity 名
  defect.json               预置缺陷目标与 bad/good 值
  scripts/player_controller.lua
  textures/                 CC0 Kenney space-shooter art
```

- `AILU_E2E_FIXTURES` 未设置时，`AutomationBatchRunner` 仍会尝试 checkout 内的
  `Test/E2E/<fixture>`（仅用于兼容旧布局）；两者都不存在时 M6 测试以 `m6_fixture_unavailable` 失败并提示设置该变量。
- `game.recipe.json` 的 `source` 可以使用 `@fixture:<relative-path>`；loader 在 JSON 解析后读取真实 Lua 源，
  因此 recipe 仍是自包含、可读的 fixture。
- `project_assets.json` 由 driver 先通过 `asset.create kind=texture` 导入 PNG，再创建
  `project://Input/M6InputActions.alasset`；这些是初始项目内容，不是运行时生成的玩法数据。
- 输入、期望值和缺陷定义分别存档；修改 `acceptance.json` 会改变内容 hash 并使 M6 报告失败，不能通过删除失败断言
  或放宽阈值“修复”游戏。driver 内置 FNV-1a baseline，MCP 脚本内置 SHA-256 baseline；运行前的阈值修改会被拒绝。
- fixture 只依赖公开 Automation/MCP 能力：`game.recipe.*`、`scene.inspect_entity`、`scene.save`、
  `editor.apply_transaction`、`editor.play_mode`、`gameplay.*`、`render.capture_view*`。

## Driver modes

`Editor/Src/Automation/E2EGameAcceptance.cpp` 提供三种 mode，均由 batch 入口驱动：

```text
M6.EndToEnd      空场景 → recipe preview/apply → 保存 → 固定步 replay → assert/capture
M6.DefectRepair  注入受控缺陷 → 失败 replay + 证据 → 诊断 → 修复 → 再次 replay + 保存
M6.Reload        新 Editor 进程重新打开已保存场景 → 同一 replay → 对比客观指标
```

`M6.DefectRepair` 依赖已由 `M6.EndToEnd` 保存的同一场景；`M6.Reload` 设计为独立进程运行，以证明持久化而不是
同进程缓存。

### Interactive Editor Play mode

`project_assets.json` 生成 `project://Input/M6InputActions.alasset`。Player Lua 在 `on_create` 中检查
`input:has_action("MoveX")`：固定步 harness 已提供 action 时跳过；普通 Editor Play mode 则加载该 asset 并 push
`Gameplay` context。绑定为 A/D 轴和 Space/左键射击。`editor.play_mode {action:"play"|"stop"}` 提供受控入口，
`Test/RunM6PlayModeSmoke.ps1` 通过真实窗口键盘消息验证玩家 X 变化、Projectile 生成和 HUD 增长，并检查
GameView 下半区非黑，防止正交相机的体积雾再次把 2D sprite 压黑。

### Replay and assertions

- replay 输入全部通过 `gameplay.input` 的绝对 step/hold 参数注入，`gameplay.step` 只推进固定步。
- 每个 checkpoint 读取 `gameplay.snapshot`，同时使用：
  - 引擎原生 `gameplay.assert`：steps、事件、`scene_error_count`；
  - fixture 客观阈值：player x、shots/kills/score 事件数、HUD scale、projectiles。
- 截图通过 `gameplay.capture` 请求并读取 `render.capture_view_read`，报告记录 `run_id`、`gameplay_step`、
  `camera_position/forward/orthographic/size`、文件路径和 PNG 校验结果。
- Engine 的 gameplay 事件来自 Lua `gameplay.emit_event` 和 Physics2D contact；测试不解析 UI 文本，也不依赖
  Agent 的主观判断。

### Defect diagnosis and repair

- 缺陷通过 `editor.apply_transaction` 修改受控场景数据（M6 fixture：Enemy A collider `_preset = kPickup`）。
- 失败证据包括：checkpoint 失败、缺少 `enemy_destroyed`/`score`/`game_over` 事件、HUD 未增长、缺陷帧截图。
- driver 根据 inspector 读回的实际 `_preset` 和失败事件生成 diagnosis，再通过同一 transaction 路径恢复
  `good_value`，重新运行完整 replay。
- 修复后再次保存场景；`M6.Reload` 在新进程中读取该场景并重放。

## Reports and artifacts

Batch run 目录包含：

```text
result.json         顶层 batch 结果，含 m6[] 结构化报告
m6-report.json      各 M6 mode 的聚合报告
m6/<test>/report.json
m6/<test>/fixtures/ 固定 prompt/recipe/replay/acceptance/defect/Lua 副本
m6/<test>/captures/ 每个 checkpoint 的 PNG
```

每个 M6 report 记录 fixture hash/integrity、build 结果、checkpoint metrics/snapshot、native assertion、defect
前后 preset、diagnosis、repair 状态、capture metadata 和耗时。截图只是辅助视觉证据，不能替代行为断言。

## External MCP path

`Test/RunE2EGameMcpSmoke.ps1` 在**不加载 AiluAgentPlugin** 的 Editor 上通过真实 MCP 重放同一 fixture：

1. `tools/list`/`automation.list_methods` 验证 `agent.session.*` 不存在；
2. recipe preview/apply、scene save；
3. 固定 replay、snapshot、assert、PNG content 读取；
4. 注入缺陷、验证失败、修复并复测；
5. 再次保存并校验 fixture hash。

这证明端到端验收不依赖 M5 插件 UI 或模型 SDK。

## 2D platformer fixture: Mario 1-1

`<fixtures-root>/mario-1-1/`（默认 `F:\AiluEngine\TestArtifacts\ai-native-engine\fixtures\mario-1-1\`）是第二个
内容验收样例：从公开 Pygame 关卡数据提取 1-1 布局，使用 CC0 Kenney 美术，经 `asset.create` +
`game.recipe.apply` 生成 183 个实体的可玩横向卷轴关卡，场景为 `project://Scenes/Mario11.almap`。玩家控制
A/D、Shift 跑、Space/W/Up 跳。

驱动与证据：

- `Test/RunMarioAuthoring.ps1`：导入 47 张纹理、创建 InputActionAsset、应用 recipe、保存场景，并直接校验
  保存后的场景 JSON（`editor.observe` 只返回最多 128 个实体）。`-Fixture` 指向上面的 fixture 目录。
- `Test/RunMarioPlayModeSmoke.ps1`：真实 Play mode 移动/跳跃/相机跟随 + GameView 非黑校验。
- `<fixtures-root>/mario-1-1/tools/prepare_mechanics_scenes.py` + `Test/RunMarioMechanicsSmoke.ps1`：问号块、
  踩敌人、旗杆通关三组受控场景。
- 证据根目录：`F:\AiluEngine\TestArtifacts\ai-native-engine\mario-1-1\`。

该 fixture 也暴露了当前 2D 能力缺口：无 tilemap/tileset、无 2D flipbook authoring、Lua 不能按路径加载
Asset、无运行时 UI/text Lua binding、`asset.create` 不支持 audio，且 recipe 上限为 256 entities / 64 assets。
当前 workaround 是地面纹理带、隐藏模板实体、世界空间 sprite HUD 和独立脚本；详见 fixture README 与 gap
report，未在 recipe 中隐式补齐。

## Boundaries

- E2E fixture（外部 `AILU_E2E_FIXTURES` 或兼容的 `Test/E2E`）和 `E2EGameAcceptance` 属于测试/验收层；
  Engine 只新增了通用的 `gameplay.emit_event` 事件通道，不知道“太空射击”或具体评分规则。
- 不保证跨显卡/驱动的像素级确定性；行为断言基于固定步、输入回放和 Engine 状态。
- snapshot state hash 包含 entity GUID；runtime-spawned entity（如飞行中的 projectile）跨进程 GUID 可能不同，
  因此跨进程 reload 验收使用玩法指标/事件，而不是要求所有 checkpoint hash 相同。
- 当前 fixture 覆盖基础 2D sprite/sprite HUD、Lua 脚本、Physics2D contact、CC0 纹理导入、项目 InputActionAsset 和
  camera capture；Prefab 实例化、复杂 UI、音频和 3D 关卡生成仍不在 M6 范围。

## Packaged Player delivery acceptance

The separate Player-delivery path uses `Test/PlayerDeliveryAuthoring.py` to reproduce a frozen Neon Survivor fixture in public Empty projects.
Only initial PNG inputs are copied; asset.create, recipe preview/apply and scene save create/register the content. Six typed Lua resource properties
replace the former string-path loader arguments. An explicit screen-size scale mode and 1280×720 reference resolution adapt the original
fixed-pixel canvas to the Player window. Both changes have a reversible transformation and frozen hashes. Ordinary Editor Play and fixed-step action
preflight are recorded separately from packaged Player behavior. The Empty template supplies the existing profile with no supplemental asset roots.

`Test/PlayerDeliverySmoke.py` observes explicit startup/first-valid-frame/normal-exit evidence from the production Player.
`Test/PlayerDeliveryE2E.py` additionally binds actual package asset/actor GUIDs and Lua bytes to the authoring report, hides only the selected private
source project's Assets/Library/Config, and restores those directories and their byte inventories in finally. It uses ordinary foreground SendInput
at the configured Player resolution; it stops on foreground loss and does not substitute fixed-step input or gameplay mutation RPCs.
Read-only snapshots and script events establish short-window dash speed gain, pause/upgrade entity/time freeze, defeat/restart and 90 game seconds
of victory/restart in the same process. Captures use native production readback, and fresh closed-run logs are checked for script failures.

`Test/PlayerDeliveryLayout.py` separately resizes the owned Player window to 1280×720, 1600×900 and 1920×1080 and checks actual
HUD edges, centered menu and footer pixels in production captures. It restores the configured 1600×900 client size, clicks the scaled
Start button with native mouse input and requires a new run_start event and playing state. This explicit resize matrix does not replace
normal-configuration smoke/E2E or certify other aspect ratios. Existing projects can use the authoring driver's public viewport-update
mode; it preserves identities and binds the new report to the original public authoring report.

Initialization, first-frame and exit loop variants are separately authored and statically valid. Their explicit runtime deadlines must fail in the
expected phase; cleanup only owns the launched process. They do not alter the normal frozen game's source, timing or balance.
See [Player delivery replay guide](../../Test/PlayerDeliveryAcceptance.md) for commands, evidence layers and environment limits.


## Character and collision-layer public operations

physics_character_state uses the existing per-assert run_instance/run/actual Scene/revision/completed-step identity and rejects half-step
reads. Each assertion selects one field: grounded, blocked, position, velocity, support_entity_guid or trigger_overlap (requires an
other_entity_guid). Position/velocity require m/m/s respectively. Numeric state and complete contact proof are distinct; truncated or
unavailable contacts cannot prove false/absence. Body and character snapshots share max_items, retaining legacy body ordering/hash.
physics.inspect_layers/preview_layers/apply_layers distinguish authored names/masks and actual runtime masks. Authored edits use the
existing editor.apply_transaction operation scene.set_physics3d_collision_config with scene_guid,names,masks and top-level expected
Scene revision. Normal undo/redo/no-op/lifetime checks apply; reads never create or synchronize a World. Native/adapter/Script CPU
fixtures are separate from actual public Editor replay and save/new-process reload evidence; private combination is not formal integration.


### Background packaged Player probe

`Player --run-probe <run_id> <fresh_output> --graphics hidden-compat` explicitly requests the existing hidden window/swapchain mode
for the ordinary packaged Player. The original four-argument probe keeps windowed mode. The entry point passes this choice to
Application initialization; probe code does not disable render jobs, skinning, input or change the gameplay clock.
`PlayerDeliverySmoke.PlayerRun(..., graphics_mode="hidden-compat")` selects it and launches without a console window.
The probe remains entry-point-owned diagnostics; game actions use native window input/game UI, never Editor/MCP APIs inside Player.

## Cross-domain 3D acceptance

A 3D workflow uses the same public authoring, transaction, `gameplay.*`, `physics.*`, `animation.*` and `ui.*` capabilities.
The fixture owns content and Lua gameplay; Engine does not identify a particular test game. Imported skeletal actions retain their real
source/license and explicit take selection. Skeletal Clip patch supports events; it does not synthesize joint tracks. BlendSpace motion
weights are observed from actual Animator evaluation, separately from rendered skinned geometry.

Domain predicates and `physics.query` use the current `status.run_instance`, caller `run_id`, Scene, completed step and revision.
Each Start produces a new run instance even if the caller reuses `run_id`; a matching caller ID alone cannot authorize an old observation.
Manual steps include the existing ScriptSystem safe point, so normal script reload drains on the same owner without a second clock.
Readers reject an in-progress half-step. An incomplete/truncated contact or event observation cannot prove absence; bounded events use
one earliest-128/drop-new queue. Typed units, complete Entity identities and weak Scene ownership retain the domain contracts.

Controlled defects keep the original oracle and independently preserve red and green evidence. A scripted known repair proves the API;
a cold Agent repair additionally records the restricted inputs, diagnostic attempts, exact public edits and actual replay result. Neither
one successful case nor a native capture transport result substitutes for all required behavior, persistence and image checks.

Standalone delivery uses real BuildAssetGraph/AiluBuild, a statically verified paired RuntimeSuite and typed Cook payloads. Process exit is
part of the result: a successful final JSON event followed by a native crash is FAIL. Actual Player validation runs without Editor/MCP,
keeps task-owned source Assets unavailable until process cleanup, audits loaded suite modules and consumes the existing Player probe's
read-only snapshots/events/captures. The probe's gameplay events carry run/PID/frame/entity; Scene association comes from the same live
process's strict Scene snapshot because the event record itself has no Scene field. Input remains native window input, not probe state injection.

Record Debug build, CPU/GPU numerical checks, native capture completion, independent image review and human visual review separately.
Provider revisions and binary hashes are part of every result; a task-private SDK experiment is not a default-provider or upstream certification.
