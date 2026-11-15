# M6 — End-to-End 2D Game Generation Acceptance

## Purpose

通过真实游戏任务证明 AiluEngine 能在 Agent 驱动下完成“生成 → 运行 → 观察 → 发现问题 → 修复 → 复验”，而非只证明单个 API 可调用。

## Scope

- 用统一提示词构建可玩 2D 太空射击游戏。
- 自动生成场景、Lua 游戏规则、Sprite/Camera/UI、基础敌人和碰撞/计分行为。
- 执行可重放 Gameplay Test，采集状态、日志、截图并自动诊断预设错误。
- 故障注入及恢复测试；输出最小结果报告和差异清单。

## Non-goals

不要求商业级玩法深度或高品质自动美术，不以模型主观视觉评价代替行为验收，不进行模型排行榜比赛。

## Architecture Constraints

- 输入 prompt 固定并存档；允许 Agent 生成代码/资源，但不得无权限调用系统外部工具或改写 Engine 底层核心。
- 以 M2–M4 已实现的公开能力操作项目，不允许为演示专门硬编码“太空射击游戏生成器”。
- 客观断言独立于 Agent 判断；截图可以辅助视觉检查，不能掩盖实际玩法失败。
- Agent 插件可选：至少验证通过外部 Agent/MCP 的一条完整路径。

## Baseline

M0–M5 通过后，应已有安全工具、插件扩展点、可观察画面、Gameplay Runner、2D 内容构建和 AI Dock（可选）。

## Target Outcome

从空项目或已知最小项目出发，少量自然语言目标即可生成并运行包含玩家移动、射击、敌人、碰撞、分数和基础 UI 的游戏，且能检测与修复一个预置缺陷。生成结果保存重开可继续运行。

## Relevant Files

当前 M0–M5 新增 API 与示例；`Test/`、`Player/`、`Doc/architecture/`、`Doc/exec-plans/active/ai-native-engine/`。所有新增 fixture、报告入口应使用规范的 Test 目录，不污染 Engine Runtime。

## Implementation Steps

1. 制定**固定自然语言需求**与不可变初始 fixture；定义可选运行预算、Agent 最大迭代次数和可访问工具白名单。
2. 让 Agent 使用 Scene/Asset/Recipe/Script 接口创建场景，生成 Player/Enemy/Projectile/Score UI 及摄像机、输入 Action。
3. 编写客观验收：角色右移后 X 坐标变化、射击生成 Projectile、敌人被命中扣血/消失、分数增加、死亡/重新开始或结束状态、没有严重日志错误。
4. 自动执行固定步输入序列，保存 replay manifest、state snapshots、结构化断言结果、指定 step 截图。
5. 注入一个明确缺陷（例如碰撞层配置导致命中无效）；Agent 必须通过日志/状态/截图定位，修改受控数据或脚本并重新测试，而不能删除失败断言。
6. 重新打开保存的项目/Player，执行同一 replay；对比期望与实际，记录输出和耗时/步骤统计。
7. 人工视觉终验只评估布局、可见性、基本反馈与明显缺陷；与自动行为/截图传输结果分开记录。
8. 对插件关闭时的纯 MCP 工作流做一次回归，证明 Agent Plugin 非必要依赖。

## Acceptance Criteria

- [x] 不经人工摆场景，Agent 可以构建并保存可玩的最小游戏。
- [x] 固定玩法输入回放下核心行为断言全部通过，输出可复现报告。
- [x] Agent 能发现预设故障、提出/实施修复、复测通过；不能通过篡改测试阈值作弊。
- [x] 图像可供模型读取，GameView 可看到玩家、敌人、弹幕和 UI；实际视觉验收单独记录。
- [x] 项目重开后游戏仍可运行，关键引用/脚本/资源无丢失。
- [x] 插件关闭时外部 Agent/MCP 仍可完成最基本的构建-运行-观察-验证链。
- [x] 普通 Editor Play mode 可交互游玩：A/D 移动、Space/左键射击，使用真实 CC0 纹理和项目 InputActionAsset。
- [x] 全部阶段证据存档，架构文档同步；本计划从 active 迁移 completed。

## Validation

固定 prompt + 可复现场景 + replay 输入 + JSON 报告 + PNG 图像；三类明确不同结果：代码构建通过、行为自动化通过、视觉人工验收通过。证据：`F:\AiluEngine\TestArtifacts\ai-native-engine\m6\`。

| 验证 | 结果 | 证据 |
| --- | --- | --- |
| `cmake --build --preset build-debug` | exit 0 | `m6/build-debug.log` |
| `M6.EndToEnd` | passed | `m6/batch-e2e/result.json` |
| `M6.DefectRepair` | passed | `m6/batch-defect/result.json` |
| `M6.Reload`（新进程） | passed | `m6/batch-reload/result.json` |
| Editor Play mode smoke（A/D + Space） | PASS, x 0→≈5.4, projectile=1, HUD 2.7, GameView 下半区 non-black ratio=1.0 | `m6/play-mode/play-report.json` |
| RenderDoc 前后对比（GameView 下部黑） | 修复前 Sprite pass 绑定 `_VolumetricFogAccum`；修复后无 fog pass、无 3D SRV | `m6/rdc/`、`m6/rdc-fixed/` |
| 无插件真实 MCP 闭环 | PASS | `m6/mcp-live/`、`m6/mcp-live-run.log` |
| M0–M5 回归 | 3/3 + 1/1 + 6/6 + 5/5 + 4/4 + 3/3 | `m6/regression-m0/`…`m6/regression-m5/` |
| Automation/Plugin/Script smoke | pass | `m6/automation-security-tests.log`、`m6/PluginSmoke.log`、`m6/ScriptSmoke.log` |
| 篡改 `acceptance.json` 的 score 阈值 | 拒绝（`m6_fixture_unavailable`） | `m6/tamper-check/result.json` |

视觉验收单独记录在 `m6/summary.md`：step 25/60/180 截图分别覆盖玩家、敌人、弹幕、HUD，缺陷帧保留未击毁敌人，
修复帧与验收帧布局一致。图像分析不等于跨 GPU 像素级确定性。

## Decision Log

- **M6-D01 采纳**：固定 prompt 和“Agent 产出”分别存档为 `Test/E2E/space-shooter/prompt.md` 与
  `game.recipe.json`；测试驱动只消费 fixture，不在 C++ 中硬编码太空射击生成器。
- **M6-D02 采纳**：Engine 增加通用 Lua `gameplay.emit_event` 通道，由 `GameplayRunSession` 管理 sink 生命周期；
  事件只进入有界 run 队列，不引入 AI/评测语义。
- **M6-D03 采纳**：缺陷使用受控场景数据（Enemy A collider `_preset = kPickup`）而非删除断言；修复走
  `editor.apply_transaction` 并重新执行同一 replay，保留失败 checkpoint 和截图作为证据。
- **M6-D04 采纳**：fixture hash 在 driver（FNV-1a）和 MCP 脚本（SHA-256）中锁定为 baseline，并在运行前后对比；
  修改 acceptance/replay/脚本会使验收失败，不能通过修改测试阈值作弊。
- **M6-D05 采纳**：`M6.Reload` 设计为独立进程执行，验证保存后的脚本/sprite/物理引用和固定 replay 指标；
  稳定后的 state hash（step 60/110/180）一致。step 25 的在飞行 projectile 是 runtime GUID，跨进程 hash
  不作为一致条件。
- **M6-D06 采纳**：修复 `AutomationJson` 的 `\uXXXX` 解码，保证 MCP/System.Text.Json 传输的 Lua 源码
  （含 `<`/`>`）不被静默丢弃；补充 transport 单测。
- **M6-D07 采纳**：普通 Play mode 通过 `project_assets.json` 创建项目 InputActionAsset（A/D、Space/左键）；
  Player Lua 仅在 `input:has_action("MoveX")` 为 false 时加载，避免覆盖固定步 harness。
- **M6-D08 采纳**：M6 使用 CC0 Kenney 真实纹理；driver 先把 fixture PNG 复制为项目初始内容，再通过
  `asset.create kind=texture` 导入，不让 Automation 接受任意绝对文件路径。
- **M6-D09 采纳**：增加 `editor.play_mode` 受控入口和 `Test/RunM6PlayModeSmoke.ps1`，用窗口键盘消息验证
  玩家移动、射击和 HUD 反馈。
- **M6-D10 采纳**：正交相机跳过 `VolumetricFog`。RenderDoc 显示 `SpriteRenderPass` 绑定了
  `_VolumetricFogAccum`，height fog 在屏幕底部透过率接近 0，把 2D sprite 乘成黑色；fog pass 和 accumulation
  import 只对 perspective 相机生效，PlayMode smoke 增加 GameView 下半区非黑校验。

## Surprises & Discoveries

- 网页小游戏的亮眼首帧并不等价于游戏系统完整；最终评分应以可玩性、可重放、可修改与持续迭代为中心。
- 正交相机在 capture 路径中按 half-width 解释 `size`；fixture 需要覆盖垂直玩法区，否则玩家/敌人/HUD 会被裁掉。
- Lua EF entity 不暴露 `add_component`；运行时创建组件必须使用 `ScriptComponent.add` / `add_entity_box_shape`。
- 运行时新建的 `RigidBody2D` 在首次 physics sync 前不能可靠接收 velocity/gravity 设置；脚本需要在后续 update 保持设置。
- runtime-spawned entity 的 GUID 是进程内生成；跨进程 reload 的在飞行 projectile 会使 state hash 不同，
  但稳定后的 checkpoint 和玩法指标一致。
- `AutomationJson` 原先只“消费” `\uXXXX` 而不输出字符；真实 MCP 调用会因此破坏含比较运算符的 Lua 源。
- 普通 Play mode 需要项目级 InputActionAsset；固定步 harness 的 action map 与项目 context 不能同时覆盖同名
  action，因此脚本通过 `has_action` 区分两条输入路径。
- CC0 纹理通过 GitHub API base64 下载并作为 fixture 资产存档；项目导入仍走 `ResourceMgr::ImportResource`。
- GameView 下半部纯黑不是 dock letterbox 或 half-height viewport：RenderDoc 抓帧显示正交相机的体积雾
  在屏幕底部透过率接近 0，`SpriteRenderPass` 把 sprite 乘成黑色。正交相机跳过体积雾后画面完整。

## Known Follow-ups

- 跨显卡/驱动像素确定性、Prefab 实例化、音频、复杂 runtime UI、3D 资产/关卡生成留给后续。
- 当前缺陷修复使用场景数据路径；脚本内容替换/热重载闭环由 M4 能力覆盖，尚未并入 M6 fixture。
- 视觉验收目前是图像级检查，人工签字和更系统的构图/可读性评分可作为后续工作。
- Play-mode smoke 使用 Win32 键盘消息验证输入链路，不替代真实人工键盘会话；GameView 画面已覆盖完整 viewport，
  但最终视觉风格仍需人工复核。
- 正交体积雾当前直接跳过；若后续需要正交 3D 场景的雾效，应单独实现 screen-space/ortho-safe froxel 重建。

## Outcomes

M6 已实施并通过：固定 prompt + 空场景 → 初始 CC0 纹理/InputActionAsset → recipe 构建 → 保存 → 固定步
replay（step 25/60/110/180）→ 客观断言与 PNG 证据 → `kPickup` 缺陷注入/诊断/修复/复测 → 新进程 reload
同 replay → 普通 Editor Play mode（A/D、Space/左键，GameView 完整显示）→ 无插件 MCP 全链。实现包括通用 Lua
gameplay telemetry、`E2EGameAcceptance` 驱动、`asset.create kind=texture/input_action`、`editor.play_mode`、
正交相机跳过体积雾、`M6.*` batch 模式、fixture/report 归档和 `Test/RunE2EGameMcpSmoke.ps1` /
`Test/RunM6PlayModeSmoke.ps1`。证据根目录 `F:\AiluEngine\TestArtifacts\ai-native-engine\m6\`。

## Resume Protocol

仅在 M5 `passed` 后开启；读取 README、progress、本文件，固定 prompt 与 fixture，不变更既有验收口径。
