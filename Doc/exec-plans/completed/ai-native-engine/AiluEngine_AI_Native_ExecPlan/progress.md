# Progress — AiluEngine AI-Native

> 唯一阶段状态记录。每次 Agent 开始/结束工作均更新本文件，不依赖聊天上下文。

## Current Milestone

- **无（计划已归档）**
- M6 状态：`passed`
- 阶段闸门：M0–M6 全部 `passed`；计划已迁移到 `Doc/exec-plans/completed/ai-native-engine/`。
- 基线日期：2026-11-13（M0/M1/M2/M3/M4/M5 完成于 2026-11-14；M6 完成于 2026-11-15）

## Progress

| Milestone | 状态 | 核心验收结果 | 证据 |
| --- | --- | --- | --- |
| M0 权限与 Automation 基线 | `passed` | 权限矩阵、未授权拒绝、合法写/事务/撤销、Schema、超时/关闭/重连全部通过 | `F:\AiluEngine\TestArtifacts\ai-native-engine\m0\` |
| M1 插件扩展点 | `passed` | 插件注册/发现/调用/注销、100 次循环、失败 OnLoad 回滚、live MCP | `F:\AiluEngine\TestArtifacts\ai-native-engine\m1\` |
| M2 可观测性 | `passed` | 有界 observe、Scene/Game/Camera view capture、MCP PNG content、cancel/limits | `F:\AiluEngine\TestArtifacts\ai-native-engine\m2\` |
| M3 Gameplay Harness | `passed` | 固定步、InputAction 注入、3 次 determinism、120/600 steps、snapshot/assert/cancel/capture | `F:\AiluEngine\TestArtifacts\ai-native-engine\m3\` |
| M4 2D 内容构建 | `passed` | asset.create/write_script、GameRecipe preview/apply、幂等/冲突/回滚、Lua fixture、save/reload | `F:\AiluEngine\TestArtifacts\ai-native-engine\m4\` |
| M5 Agent 插件 | `passed` | AiluAgentPlugin、Agent Dock、审批/拒绝、插件启停/失败隔离、Dark/Light 截图 | `F:\AiluEngine\TestArtifacts\ai-native-engine\m5\` |
| M6 端到端游戏验收 | `passed` | 空场景构建太空射击、固定 replay、缺陷注入/诊断/修复、新进程 reload、无插件 MCP 全链 | `F:\AiluEngine\TestArtifacts\ai-native-engine\m6\` |

### M6 Checklist

- [x] 固定 prompt、recipe/replay/acceptance/defect fixture 与初始空场景。
- [x] `M6.EndToEnd`：recipe preview/apply、实体/资源校验、保存、step 25/60/110/180 replay、assert、PNG capture。
- [x] 通用 Lua `gameplay.emit_event` 遥测；`GameplayRunSession` 管理 sink 生命周期与有界事件。
- [x] `M6.DefectRepair`：Enemy A collider `kPickup` 注入、失败 checkpoint/事件/截图证据、诊断、修复、复测并保存。
- [x] fixture hash baseline 在 driver/MCP 脚本中锁定，并在运行前后校验；失败断言/阈值不能被测试侧修改。
- [x] `M6.Reload` 新进程读取保存场景，脚本/sprite/物理引用解析，同 replay 指标一致；稳定后的 state hash
      （step 60/110/180）一致，step 25 在飞行 projectile 的 runtime GUID 例外。
- [x] CC0 Kenney 真实纹理存档到 fixture，并通过 `asset.create kind=texture` 导入；背景/玩家/敌人/子弹/HUD 使用真实纹理。
- [x] `project_assets.json` 创建项目 InputActionAsset；普通 Editor Play mode 支持 A/D 移动、Space/左键射击。
- [x] `editor.play_mode` 与 `Test/RunM6PlayModeSmoke.ps1`：真实窗口键盘消息验证移动/射击/HUD。
- [x] `Test/RunE2EGameMcpSmoke.ps1` 无插件真实 MCP 构建/运行/观察/缺陷修复/复验。
- [x] `AutomationJson` `\uXXXX` 解码修复与 transport 单测；Debug 全量构建和 M0–M5 回归通过。
- [x] 架构文档、summary、progress 更新；计划迁移 completed。

### M3 Checklist

- [x] 梳理 Application BeginFrame / Input / FixedUpdate / Script / LateUpdate / Render 时序和外部时间依赖。
- [x] 定义 GameplayRunConfig：scene_guid、seed、fixed_delta_time、max_steps、render_policy、artifact_policy。
- [x] 建立 GameplayRunSession 状态机（idle/running/paused/completed/failed/cancelled）和 run_id。
- [x] 实现 Input Action 层注入、每 step 释放/顺序和停止清理；禁用硬件 polling。
- [x] 实现 gameplay.start/step/pause/resume/input/status/snapshot/assert/stop，长推进逐帧 session Tick。
- [x] State Snapshot 白名单：GUID/transform、2D velocity、bounded events、state hash。
- [x] 断言格式：entity_exists、position_near、value_within、event_occurred、scene_error_count。
- [x] 60/120/600 steps、输入重放、重复 seed、暂停继续、取消、Editor 退出和恢复测试。
- [x] `gameplay.capture` 绑定 run_id + step_index 到 M2 view capture。
- [x] Debug 构建、现有基础 Smoke、新增 Gameplay Test 通过；文档和 progress 更新。

### M4 Checklist

- [x] 审计 Sprite/Script/Collider2D/RigidBody2D/Camera 的 descriptor、Automation 写入和资源引用能力。
- [x] 补全 SpriteRenderer/Script/RigidBody2D/Collider2D component descriptors；GUID 写入立即解析 runtime pointer。
- [x] 实现 `asset.create`（script/sprite/material/prefab）与 `asset.write_script`，限制 project://、hash/compile 校验。
- [x] 实现 `game.recipe.preview` / `game.recipe.apply`：dry-run、`$id` 引用、camera、幂等更新、名称/脚本冲突。
- [x] Asset 创建成功后持久化 project asset DB；中途失败回滚已创建 asset/文件并恢复脚本源。
- [x] 创建 Lua 2D fixture：空场景 → recipe → 保存 → 重开 → M3 固定步输入 → 断言 → M2 capture。
- [x] `gameplay.start` 支持 `input_actions`，生成内容使用自己的 action 名。
- [x] Debug 全量构建、M4 batch、live MCP、M0-M3 回归通过；文档和 progress 更新。

### M5 Checklist

- [x] 创建 `Plugins/AiluAgentPlugin`、Manifest、CMake Target，使用 M1 automation side interface。
- [x] 定义有界 session 状态（idle/running/needs_approval/completed/failed/cancelled）与 task step 结果。
- [x] Editor core `AgentSessionClient` 通过 Automation Gateway 执行已批准 plan；artifacts/screenshot 由同一 session 记录。
- [x] 高风险写/外部操作默认需要显式审批；Reject/Cancel 不修改场景。
- [x] Agent Dock 随 `agent.session.state` 注册/注销出现/移除；`plugin.list/load/unload` 提供生命周期入口。
- [x] 插件失败 OnLoad、运行时 unload/reload、外部 MCP 断连不影响 core Editor/Automation。
- [x] M5 batch 3/3、live MCP、Dark/Light 双主题截图、M0–M4 回归通过。

## Decision Log

| ID | 决定 | 状态 | 原因 |
| --- | --- | --- | --- |
| D-001 | Agent UX 为可选插件，底层 Automation 保留 Editor 内置 | 规划采纳 | 防止 Editor/Player 依赖 AI |
| D-002 | Orchestrator 优先外部进程 | 规划采纳 | 故障隔离、兼容 Codex/Claude |
| D-003 | Gameplay Runner Runtime 底座 + Editor Adapter | 规划采纳 | 保持 Editor / Player 共用能力 |
| D-004 | 插件 Automation 扩展采用 additive v1 Side Interface，不升级 ABI v2 | M1 定稿 | v1 布局不变；真实 DLL 100 次循环通过 |
| D-005 | 固定步 gameplay contract：默认 1/60、每 tick 最多 16 步、hash 量化 1e-3、位置容差 0.01 | M3 定稿 | `step(N)` 不等于渲染帧；避免主线程长阻塞 |
| D-006 | 权限由 host-issued `AutomationPermissionSet` 决定；请求 JSON 的 `allow_*` 字段废弃并忽略 | M0 采纳 | 客户端自声明不得构成授权依据 |
| D-007 | `EditorAutomationRegistry::Invoke` 作为唯一权限与 Schema 校验网关，null policy 回落 read-only | M0 采纳 | 避免 Registry 公共执行捷径 |
| D-008 | 外部 pipe 默认 read-only，启动参数 `--automation-grant=...` 显式授予 safe/destructive/external | M0 采纳 | 安全默认 + 可审计的宿主批准 |
| D-009 | capability schema 升级为 v2，新增 method version/run_mode、嵌套 fields、enum/range 和 output schema | M0 采纳 | MCP 从同一注册源生成 Schema，避免第二套定义 |
| D-010 | Editor UI 方法移入 `AutomationEditorService`，core registry/transport 不再链接 EditorApp/UI | M0 采纳 | 保持 automation core 可独立测试 |
| D-011 | 插件回调跨 DLL 只传 UTF-8 JSON 字符串与 POD handle/result；host 立即复制 | M1 采纳 | 不传 STL/反射对象/Editor 指针 |
| D-012 | Plugin registration record 增加 typed Automation handle，scope close 先注销再 OnUnload | M1 采纳 | 保证 FreeLibrary 前移除回调 |
| D-013 | Tool List 采用每次 `tools/list` 重建；不实现动态 list_changed 通知 | M1 采纳 | 当前 sidecar 无缓存；避免不必要协议扩展 |
| D-014 | View capture 在 `_before_render` 切换 camera、下一帧 capture target(0)，结果为渲染帧画面 | M2 采纳 | 不依赖 pass 名称，兼容 SceneView/GameView/Camera |
| D-015 | MCP 图片采用 `image/png` content + 去除 base64 的文本元数据；Host 不支持时读 files 降级 | M2 采纳 | 让 Agent 真能解码图片，同时保留兼容路径 |
| D-016 | `editor.observe` 保持 read-only，有界输出；截图由独立 external-effect capture 方法触发 | M2 采纳 | 读观察不应隐式写文件或提升权限 |
| D-017 | Gameplay run 使用 Play-mode clone + Application 自动 scene/input update 关闭 + 手动 fix-step 序列 | M3 采纳 | 隔离 source scene，保证 step 语义 |
| D-018 | 输入注入使用 InputAction override + device polling 关闭 | M3 采纳 | 不依赖系统键鼠，不受环境输入扰动 |
| D-019 | Snapshot 白名单和 128 实体/事件上限；seed 暂为 metadata | M3 采纳 | 有界输出，随机源所有权留后续 |
| D-020 | `gameplay.capture` 把 view capture 关联 `run_id + gameplay_step` | M3 采纳 | 生成可机器读取的 run/step 视觉证据 |
| D-021 | GameRecipe 是 Automation 输入对象/JSON，不新增 Engine runtime 类型或资产格式 | M4 采纳 | 复用现有事务、组件和 asset handler |
| D-022 | Recipe 实体所有权写入 `TagComponent._tag = recipe:<id>:<entity_id>`；MainCamera 按 tag 匹配 | M4 采纳 | 可重跑更新且不复制实体；不新增 ECS 组件 |
| D-023 | Recipe 不覆盖内容不同的脚本；脚本替换只走 destructive `asset.write_script` | M4 采纳 | 权限可审计，避免无提示覆盖用户资产 |
| D-024 | Authoring 创建成功后 `SaveAllUnsavedAssets`；失败回滚 asset/文件/脚本源 | M4 采纳 | Batch Finalize 不保存 asset DB；保证重开 GUID 可解析 |
| D-025 | `gameplay.start` 增加可选 `input_actions` | M4 采纳 | 生成内容可用自己的 action 名，同时保持 M3 默认 |
| D-026 | AI Dock 为 Editor core-owned UX；插件只提供有界 JSON session 状态 | M5 采纳 | 不让 Editor UI 指针跨 DLL，卸载无窗口悬空 |
| D-027 | Session 状态机与 8 sessions / 32 steps 上限；不持久化无限对话 | M5 采纳 | 有界内存与可预测清理 |
| D-028 | 已批准 plan 通过 Automation Gateway 执行；destructive/external 默认需显式勾选 | M5 采纳 | 复用 M0 授权与 Undo/错误语义，审批可审计 |
| D-029 | `plugin.list/load/unload` 提供生命周期入口；load/unload 为 destructive | M5 采纳 | 支持 Dock 动态启停与失败隔离验证 |
| D-030 | 保留 DemoAIProvider 为 Demo/Test fixture，不引入模型推理 | M5 采纳 | 插件不承担 LLM Provider 职责 |
| D-031 | M6 固定 prompt 与 agent 产出分开存档到 `Test/E2E/space-shooter`；driver 不在 C++ 中生成玩法 | M6 采纳 | 避免为演示硬编码游戏生成器，支持外部 MCP 复用 |
| D-032 | Engine 增加通用 Lua `gameplay.emit_event`；`GameplayRunSession` 持有 sink 生命周期 | M6 采纳 | 让真实游戏脚本上报可断言事件，不引入 AI 语义 |
| D-033 | 缺陷通过 `editor.apply_transaction` 修改 collider preset；修复走同一受控路径 | M6 采纳 | 可审计、可复现，不改测试断言 |
| D-034 | fixture hash 前后校验并写入报告 | M6 采纳 | 防止通过修改 acceptance/阈值“修复”失败 |
| D-035 | `M6.Reload` 独立进程运行，比较 checkpoint 指标和 state hash | M6 采纳 | 证明保存/重开而非同进程缓存 |
| D-036 | `AutomationJson` 完整解码 `\uXXXX`（含 surrogate pair） | M6 采纳 | System.Text.Json 会转义 `<`/`>`，旧实现会丢弃 Lua 字符 |
| D-037 | 普通 Play mode 使用项目 InputActionAsset；脚本用 `input:has_action` 区分 harness | M6 采纳 | 同一 Lua 同时支持自动化 replay 与人工游玩 |
| D-038 | `asset.create` 增加 `texture` / `input_action`；纹理先作为项目初始内容再导入 | M6 采纳 | 真实 art 可复现，Automation 不接受任意外部绝对路径 |
| D-039 | 增加 `editor.play_mode` 与 PlayMode smoke | M6 采纳 | 可受控进入 Play mode 并客观验证真实输入链路 |
| D-040 | 正交相机跳过 `VolumetricFog` pass，并在 per-camera CB 中关闭 fog sampling | M6 采纳 | 2D/ortho 场景不应被高度雾按屏幕位置压黑；SceneView/3D 相机保持原路径 |

## Surprises & Discoveries

- 2026-11-13 静态检查：已有 MCP / Automation / Transaction / Capture / BatchRunner / PluginManager；计划以复用为主。
- 2026-11-14：`EditorAutomationService::Initialize` 原先把 theme/content-scale/Debug UI 方法直接注册到 core，导致独立 Test target
  链接 EditorApp/UI 符号失败；拆分为 `AutomationEditorService` 后 core 测试可独立链接。
- 2026-11-14：严格 scalar array item 类型校验会破坏既有 Console 调用；M0 仅对 arrays of object、enum、range 逐项校验。
- 2026-11-14：Engine `PluginManager` 不能直接 include Editor registry；通过 `IPluginAutomationService` 转发。
- 2026-11-14：SceneView/GameView 都显示 `RenderPipeline::GetTarget(0)`；M2 在 `_before_render` 覆盖 camera，下一次
  `_before_update` 捕获上一帧结果。
- 2026-11-14：Application 自动 SceneMgr/InputSystem update 必须在 gameplay run 期间关闭，否则每个渲染帧会额外推进
  scene 并重置 action frame state。
- 2026-11-14：Play-mode clone 不修改 source scene edit revision，可用作停止后的隔离检查；runtime scene 的 camera/probe
  systems 随 ExitPlayMode 销毁。
- 2026-11-14：M3 fixture 使用 Editor `GameplayProbeSystem` 和 action override，不需要新增 InputActionAsset/Lua 资产；
  脚本公开标量与随机源所有权仍需后续扩展。
- 2026-11-14：`--automation-grant` 兼容 `--automation-grant=all` 和空格形式。
- 2026-11-14：Batch mode 的 `ResourceMgr::Finalize` 不保存 asset DB；authoring 必须显式 `SaveAllUnsavedAssets`，否则
  重启后 scene 的 script/sprite GUID 引用无法解析。
- 2026-11-14：`Guid::IsValid()` 只检查非空；asset_refs 的 path/guid 混合输入必须先做 GUID 形态检测。
- 2026-11-14：`JsonArchive` 不创建父目录；创建 `.alasset` 前必须 `create_directories`。
- 2026-11-14：M4 fixture 相机 orthographic size 需要覆盖脚本移动范围，否则 step 后 capture 中 sprite 会离开画面。
- 2026-11-14：单独 `DockManager::AddDock` 创建的 float node 在真实 Editor 中显示为空白宿主；core dock 需要
  `OpenInWorkspace` 才能进入可见主 Workspace 并参与主题绘制。
- 2026-11-14：动态创建的 `UI::Button` 需要显式 `SetStyleId("Editor.ToolbarButton")`，否则在 Dark/Light 下显示为
  无主题白块。
- 2026-11-14：插件失败注入必须用 `_putenv_s`；`SetEnvironmentVariableW` 不更新 DLL 内 `std::getenv` 的 CRT 副本。
- 2026-11-15：正交 capture 路径把 `Camera::Size()` 当作 half-width；fixture 相机 size=24 才能覆盖玩家/敌人/HUD。
- 2026-11-15：Lua 不暴露 `entity:add_component`，运行时组件用 `ScriptComponent.add` / `add_entity_box_shape`。
- 2026-11-15：play clone 中运行时新建 RigidBody2D 需等 physics sync 后设置 velocity/gravity；fixture 在 update 中保持。
- 2026-11-15：`AutomationJson` 旧实现消费 `\uXXXX` 但不输出字符；真实 MCP Lua 源码因此编译失败，已修复并加单测。
- 2026-11-15：`ScriptSmoke.exe` 在默认全量构建中可能是旧二进制；需要显式 `--target ScriptSmoke` 后再作为证据。
- 2026-11-15：普通 Play mode 需要项目级 InputActionAsset；harness 的 action map 与项目 context 同名 action 不能同时覆盖。
- 2026-11-15：真实纹理通过 GitHub API base64 获取（raw.githubusercontent 在本环境被重置），并作为 fixture 初始内容存档。
- 2026-11-15：GameView 下半部纯黑不是 dock letterbox 或 half-height viewport；RenderDoc 显示 `SpriteRenderPass`
  绑定了 `_VolumetricFogAccum`，正交相机的 height fog 在屏幕底部透过率接近 0，把 sprite 乘成黑色。正交相机跳过
  体积雾后恢复正常，见 `m6/rdc/` 与 `m6/rdc-fixed/`。

## Validation

- 当前状态：M0/M1/M2/M3/M4/M5/M6 `passed`。
- 证据根目录：`F:\AiluEngine\TestArtifacts\ai-native-engine\m0\` 至 `...\m6\`。
- HEAD：`fc10c2c9` + M0–M6 working tree。

### M6 证据

| 日期 | 命令 | 测试 | 结果 | 证据 |
| --- | --- | --- | --- | --- |
| 2026-11-15 | `cmake --build --preset build-debug` | Debug 全量构建 | exit=0 | `m6/build-debug.log` |
| 2026-11-15 | Editor batch `M6.EndToEnd`（空 `M6Start.almap`） | recipe 构建/保存、step 25/60/110/180、assert、capture | passed | `m6/batch-e2e/result.json` |
| 2026-11-15 | Editor batch `M6.DefectRepair` | `kPickup` 注入、失败 checkpoint/截图、诊断、修复、复测、保存 | passed | `m6/batch-defect/result.json` |
| 2026-11-15 | Editor batch `M6.Reload`（新进程、保存后的场景） | 脚本/sprite/physics 引用、同一 replay 指标；step 60/110/180 hash 一致 | passed | `m6/batch-reload/result.json` |
| 2026-11-15 | `Test/RunM6PlayModeSmoke.ps1` | 真实 Play mode A/D + Space，玩家 X 0→≈5.4、Projectile、HUD 2.7；GameView 下半区 non-black ratio=1.0 | PASS | `m6/play-mode/play-report.json`、`m6/play-mode/play-gameview.png`、`m6/play-mode/play-capture/` |
| 2026-11-15 | 真实 CC0 纹理 + Play 输入资产 | 7 张 Kenney PNG、A/D/Space 绑定、项目重开解析 | passed | `m6/project/Assets/Textures/M6/`、`m6/project/Assets/Input/M6InputActions.alasset` |
| 2026-11-15 | `Test/RunE2EGameMcpSmoke.ps1` | 无插件 MCP 构建/运行/观察/缺陷修复/复验 | PASS, 9 PNG | `m6/mcp-live/`、`m6/mcp-live-run.log` |
| 2026-11-15 | Editor batch `M0.*` / `M1.*` / `M2.*` / `M3.*` / `M4.*` / `M5.*` | 早期阶段回归 | 3/3 + 1/1 + 6/6 + 5/5 + 4/4 + 3/3 passed | `m6/regression-m0/`…`m6/regression-m5/` |
| 2026-11-15 | `Test.exe --automation-security-tests` | Automation core/transport/command/AI | exit=0 | `m6/automation-security-tests.log` |
| 2026-11-15 | `PluginSmoke.exe` | ABI/加载/卸载/失败隔离/100 次循环 | 10 passed, 0 leaked | `m6/PluginSmoke.log` |
| 2026-11-15 | `ScriptSmoke.exe`（显式构建） | Lua binding smoke | passed | `m6/ScriptSmoke.log` |
| 2026-11-15 | Editor batch `M6.EndToEnd` + 篡改 `acceptance.json` | 预运行阈值修改拒绝 | failed as expected (`m6_fixture_unavailable`) | `m6/tamper-check/result.json` |

### M5 证据

| 日期 | 命令 | 测试 | 结果 | 证据 |
| --- | --- | --- | --- | --- |
| 2026-11-14 | `cmake --build --preset build-debug` | Debug 全量构建（含 AiluAgentPlugin） | exit=0 | `m5/build-debug.log` |
| 2026-11-14 | Editor batch `M5.*`（`--m5-plugin`） | load/plan/unload/reload、审批/拒绝/应用、失败 OnLoad/3 次循环 | 3/3 passed | `m5/batch/result.json` |
| 2026-11-14 | `Test/RunAgentPluginMcpSmoke.ps1` | live MCP session/plan/Dock/Dark/Light/unload/reload | PASS | `m5/mcp-live/`、`m5/mcp-live-run.log` |
| 2026-11-14 | Editor batch `M0.*` / `M1.*` / `M2.*` / `M3.*` | 早期阶段回归 | 3/3 + 1/1 + 6/6 + 5/5 passed | `m5/regression-m0/`…`m5/regression-m3/` |
| 2026-11-14 | Editor batch `M4.*` | M4 内容构建回归（4 个测试） | 4/4 passed | `m5/regression-m4/` |
| 2026-11-14 | `Test.exe --automation-security-tests` | M0 回归 | exit=0 | `m5/automation-security-tests.log` |
| 2026-11-14 | `PluginSmoke.exe` | ABI/加载/卸载/坏版本/100 次生命周期 | 10 passed, 0 leaked modules | `m5/PluginSmoke.log` |

### M4 证据

| 日期 | 命令 | 测试 | 结果 | 证据 |
| --- | --- | --- | --- | --- |
| 2026-11-14 | `cmake --build --preset build-debug` | Debug 全量构建 | exit=0 | `m4/build-debug.log` |
| 2026-11-14 | Editor batch `M4.ContentAuthoring` | preview/apply、幂等重跑、prefab、save、Lua 固定步、assert | passed | `m4/batch-content/result.json` |
| 2026-11-14 | Editor batch `M4.Diagnostics` | path/texture/Lua compile/name conflict | passed | `m4/batch-diagnostics/result.json` |
| 2026-11-14 | Editor batch `M4.Rollback` | 中途 asset 创建失败 → asset/文件回滚、场景未变更 | passed | `m4/batch-rollback/result.json` |
| 2026-11-14 | Editor batch `M4.Reload`（新进程、保存后的 scene） | script/sprite/2D physics refs 解析、Lua x≈6、capture 断言 | passed | `m4/batch-reload/result.json` |
| 2026-11-14 | `Test/RunContentAuthoringMcpSmoke.ps1` | live MCP preview/asset.create/gameplay/capture/stop | PASS, x≈6, PNG step0/step60 | `m4/mcp-live/`、`m4/mcp-live-run.log` |
| 2026-11-14 | `Test.exe --automation-security-tests` | M0 回归 | exit=0 | `m4/automation-security-tests.log` |
| 2026-11-14 | Editor batch `M0.*` / `M1.*` / `M2.*` / `M3.*` | 早期阶段回归 | 3/3 + 1/1 + 6/6 + 5/5 passed | `m4/regression-m0/`…`m4/regression-m3/` |
| 2026-11-14 | `AssetPathSmoke` / `ScriptSmoke` | Asset/Script smoke | exit=0 | `m4/AssetPathSmoke.log`、`m4/ScriptSmoke.log` |

### M3 证据（摘要）

见 `F:\AiluEngine\TestArtifacts\ai-native-engine\m3\summary.md`；最终回归仍为 `M3.*` 5/5 passed。

未执行项：cross-driver 物理确定性、逐 step 视频流、Lua 公开标量快照、长时间 Editor 退出中途 run、纹理 import 生成。

## Blockers

- 无阻塞。

## Next Step

1. 计划已归档到 `Doc/exec-plans/completed/ai-native-engine/`；不再作为 active 任务恢复。
2. 后续任务按需扩展纹理导入、Prefab 实例化、复杂 UI、跨驱动确定性等 Known Follow-ups，并建立新的 active ExecPlan。
3. 复现 M6 时使用 `Test/E2E/space-shooter` fixture 和 `F:\AiluEngine\TestArtifacts\ai-native-engine\m6\summary.md` 的命令/证据路径。

## Known Follow-ups

- 外部 pipe 的 host grant 目前是启动期配置，后续可增加短期 capability token 或交互批准。
- 旧的手工 UI/渲染 acceptance 脚本若通过 pipe 传入 `allow_write`/`allow_destructive`，需要以
  `--automation-grant=all`（或对应子集）启动 Editor。
- 插件 Automation Method 的 schema 声明、异步 handler/取消、Tool List Change 通知留给后续按需扩展。
- `render.capture_view` 当前只支持 PNG、单 active job、`include_ui=false`；capture status 现在附带 camera
  position/forward/projection 元数据用于诊断。
- Gameplay snapshot 暂不包含 Lua/脚本公开标量，seed 暂为 metadata；render/artifact policy 暂为 metadata。
- M6 fixture 覆盖基础 sprite HUD、Lua、Physics2D contact；纹理导入、Prefab 实例化、音频、复杂 runtime UI、
  3D 资产/关卡生成留给下一期。
- 当前 M6 缺陷修复使用场景数据路径；脚本内容替换/热重载闭环由 M4 能力覆盖，尚未并入 M6 fixture。
- M6 视觉验收目前是图像级检查，人工签字、构图/可读性评分和跨 GPU 像素确定性不在首版范围。
- Agent 审批 diff 目前是 operation/target/summary/permission/undoable；逐属性 before/after diff 为后续增强。
- Agent Dock 的 hover/pressed/focus 原生输入状态未纳入本次双主题验收。

## Outcomes

M0：可信权限 gateway、默认只读外部 pipe、显式 host grant、v2 能力 Schema、结构化错误和拒绝/回滚/撤销/重连/超时测试。

M1：additive v1 automation side interface、owner/handle 注册、卸载前注销、registry revision、demo plugin、100 次生命周期 smoke、
Editor batch live test 和真实 MCP `tools/list`/`tools/call`。

M2：有界 `editor.observe`、Scene/Game/Camera 异步 `render.capture_view`、结构化 status/read/cancel、camera/frame/scene metadata、
MCP `image/png` content + file fallback；原 RenderGraph pass capture 无回归。

M3：Engine 固定步 `GameplayRunSession`、InputAction override 注入、Play-mode clone/restore、3 次 determinism、120/600 steps、
bounded snapshot/hash/events、assertions、cancel、`gameplay.capture` run/step 关联和 live MCP 验证。

M4：`asset.create` / `asset.write_script`、`game.recipe.preview/apply`、Sprite/Script/RigidBody2D/Collider2D descriptors、
`ScriptSystem::ValidateScriptSource`、asset DB 持久化与回滚、Lua 2D fixture 的 save/reload、M3 输入/断言与 M2 capture 联动。

M5：可选 `AiluAgentPlugin`（有界 session 状态、`agent.session.*`）、core Agent Dock/审批/artifact 预览、
`plugin.list/load/unload`、失败 OnLoad 与启停隔离、M5 batch 和 live MCP + Dark/Light 视觉证据。

M6：固定 prompt/fixture、初始 CC0 纹理与 InputActionAsset、空场景 recipe 构建与保存、通用 Lua
`gameplay.emit_event`、固定步 replay 与客观断言/PNG、`kPickup` 缺陷注入/诊断/修复/复测、新进程 reload 同 replay、
普通 Editor Play mode（A/D、Space/左键）、无插件 MCP 全链、fixture hash 防篡改与 `M6.*` 报告归档。
