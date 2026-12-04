# S1-M2 · 运行观测、查询与固定步物理验收

## Purpose / Scope

将 3D 物理已有能力接入通用玩法运行/验收；不新增物理模拟循环。提供实际状态、3D contacts、受控查询与可验证断言，保留现有 2D 客户端。

## Relevant Files

`Physics3DSystem.*`, `Physics3DWorld.*`, `Physics2DSystem.*`, `Physics2DWorld.*`, `ScriptPhysics2D/3D.*`, `Engine/{Inc,Src}/Gameplay/GameplayRunSession.*`, `Editor/Src/Automation/AutomationGameplayService.cpp`（共享），S0 contract.md。先核对 `Physics3DSystem::Update` 同步和 `DispatchEvents`，现有 GameplayRunSession::Start/Stop/RecordEvent 与 physics 2D subscription。

## Implementation

### 1. 安全的物理快照

实现按需 domain snapshot value type。每个 body 包含 Entity persistent GUID（runtime entity 如无可持久化 GUID 则标明本 run 的稳定 ID）、dimension、configured/created、motion、真实 origin pose、linear/angular velocity、sleep/awake（仅从真实 SDK 状态读取，不从速度猜）、实际 shape/center/dimensions、layer/mask/trigger、diagnostic code、step、world epoch。2D 用真实 2D 值；3D vec3/quat 保留单位和坐标语义。场景 authored 数据与 applied 数据明确区分；不存在/disabled/not_ready/unsupported 不返回默认零冒充真实值。

- 读 `Physics3DSystem` 已有公开接口；缺 sleep 等只增加小型原生只读接口。禁止直接从 render thread/worker 借用 Jolt 指针。
- 只在 Step/dispatch 同步结束后的合法 owner 采集；按 entity whitelist、domain selector、max items、cursor/截断限制。正常运行不做每帧全量拷贝或 JSON 构造。
- 保留原 2D `gameplay.snapshot.entities` 兼容；新字段放 `domains.physics` 或 S0 约定位置。现有 `_state_hash` 不静默改变其定义；需要新 digest 则版本化，并记录 GUID/跨进程确定性限制。

### 2. Contact 与事件

接入 3D Begin/Stay/End 或实际 SDK/World 支持的事件类型（不可凭空生成 Stay）。记录 dimension、self/other GUID、point/normal3、trigger、step、sequence、world_epoch。现有 2D vec2 normal 保留；同一 contact 的 directed event 语义与去重策略明确，断言不能把双向回调算两次不相关碰撞。

复用已有原生订阅与 GameplayRunSession 有界事件存储；如系统只有 per-entity 订阅，新增最小 observer/复制路径，必须处理动态生成/删除 entity、world teardown、Stop、reload 和退出 Play，不能在 SDK worker 回调内访问 ECS/脚本或 Automation。队列截断/溢出显示；查询/断言不能在事件缺失时假 PASS。按需 trace，不默认保存所有接触历史。

### 3. 空间查询与测试控制

`physics.query`（或现有等价入口）选择 2d/3d、raycast / overlap / spherecast（依实际支持），明确最大距离、方向、layer/mask、trigger inclusion、结果数、origin 初始重叠语义、查询场景和时间点。返回 hit GUID/distance/point/normal/initial_overlap，缺失或无 hit 区分 error 与正常 empty。校验 finite 和非零方向，使用现有过滤。编辑态如现有 API 会构造/synchronize World，则必须明确用隔离 preview world 或 owner 合法同步，不能暗中修改 active runtime。

真实玩法通过 Lua 和 `gameplay.input` 执行。若测试需施加 force/impulse/velocity，使用已有原生命令队列，限定 active run、目标 step，返回 queued/applied receipt；不要直接写组件速度绕过物理同步。默认只用 fixture Lua 完成测试控制，避免增加无实际需求的远程修改接口。

### 4. Assertions

新增共享 `gameplay.assert` 领域判定：body_created、velocity/pose_near（有限值+合理容差）、contact/trigger occurred/count（run、step range、entity pair、dimension）、query_hit（直接测试结果或只读 query）。使用 expected/actual/diagnostic；对未知字段、事件截断无法确认、过期 run 返回明确失败。避免跨平台逐位一致承诺。

## Validation / Acceptance Criteria

- [ ] 固定步 fixture：零重力/阻尼无碰撞，质量 2 kg，世界力 4 N 每固定步施加，60×1/60s 后速度约 2m/s；按 SDK 积分和误差选定独立 oracle，理论位移约 1m 不当作逐位真值。验证实际 step 及 command consumption 次数。
- [ ] dynamic box 落地、static ground 支持、kinematic target、trigger enter/exit、layer/mask 过滤、raycast/overlap/spherecast（按支持范围）；真实 3D 法线含 Z 分量的 case，证实没有丢维度。
- [ ] disabled/delete/reuse entity、切场景/Stop/重复运行、事件截断、未同步读取、非法查询均有测试；旧 handle/旧 epoch 不误命中，2D 正常响应兼容。
- [ ] 有意错误 Layer/Mask 或不支持 collider，断言失败并报告具体原因，修复后同一 replay PASS；不能通过改阈值或隐藏事件使测试通过。
- [ ] 运行 3D、2D、Script、GameplayRunSession/Automation 相关 smoke，至少一次真实隔离 Editor/MCP `gameplay.*` 回放，保存 receipts；build-debug PASS。

## Outcomes / Resume Protocol

交付 snapshot/event/query/assertion 领域代码和集成 glue 请求；记录真实 API/schema、边界、订阅清理证据。独立 commit 后更新 progress，M2 PASS 才进入 M3。
