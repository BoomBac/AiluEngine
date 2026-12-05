# S1-M3 · Character Controller、碰撞层与领域闭环

## Purpose / Scope

提供足以支持 FPS/TPS/简单动作游戏的可复用 3D 角色移动设施；不让 Agent 每个项目自己拼大量 Raycast 和刚体 hack。补齐 collision layer/mask 的可发现/可配置工具及其诊断；端到端验收物理领域。2D 保持已有控制方案，本期不强制统一 backend。

## Relevant Files

`Physics/3D/`、`Physics3DSystem.*`、本地 Jolt 5.6.0 provider 的 Character API（只读）、Scene/ECS/Script/ComponentEditor/serialization 的实际接入点、既有 InputAction Lua。先确定 SDK 支持、已有同义模块和生命周期，不假定 CharacterVirtual 必然适合所有需求。公共文件由集成者独占。

## Implementation

### 1. 角色控制设计

优先使用 Jolt 已有 character 支持（先验证本地 SDK API，例如 CharacterVirtual），不手写完整 sweep/slide solver。如果引擎已有可用 controller，复用其语义。Character 是独立运动所有者，与普通 Dynamic Rigidbody 的集成方式明确：不得让两个 system 同时写 pose；如采用独立 virtual character，拒绝同 entity 的普通 Dynamic body 或说明支持的 proxy owner。保持现有 Scene Play/Simulate/Stop 生命周期、固定步调度和 render interpolation。

最小 authoring 配置：capsule radius/height（明确半径、总高或 cylinder 长度）、center、step height、max slope（角度或 cos 明确）、gravity、layer/mask、可选最大速度。使用现有 world 过滤、shape/bounds 规则；不允许未支持的 parent/scale。明确坐标 up axis 和单位。运行状态：position/rotation、velocity、grounded、ground normal、blocked、support identity（真实可用时）、diagnostics。不要将步进内部缓存暴露为持久字段。

- 提供原生创建/销毁/重建及有限容量，配置变化不留下旧 handle；随 Scene clone 重建状态，退出/删除及时清理。
- 以固定步接受 movement intent（期望水平速度或位移，固定一种语义）、jump intent（仅 grounded 或明确可跳条件）、可选 teleport。命令在物理同步点执行，空输入停止或按明确惯性规则。重力只计算一次，不在 Lua 与系统双重积分。
- 实现墙面滑动、地面检测、最大坡度、台阶、天花板阻挡、跳跃与落地；移动平台支持若 SDK 和现有场景语义可靠则实现，否则在验收限定静态平台并登记 follow-up。禁止把 virtual character 伪装为普通动态 rigidbody 或承诺复杂推挤。
- Lua façade 采用现有 ScriptEntity/ScriptPhysics 风格，明确 invalid handle、按需可读状态及移动控制；生成声明和少量示例。Automation 暴露组件创建/配置、inspect、gameplay assertions，不引入专用 AI 移动系统。

### 2. Layer 配置

审计 `SetLayerCollision` 和 2D preset 现状。提供最小可列举 layer 名称/索引、matrix/mask、preview 与安全配置接口；保持后端位宽与保留位限制，拒绝非法 index/mask。明确 per-world runtime 配置与项目/Scene authored 持久化之间的区别。若现有持久化支持，沿用其 owner；若没有，新增最小可保存的项目/场景配置并使用现有序列化/配置加载，禁止全局隐式可变配置。

- 3D layer 与 mask 双方实际过滤规则按 `Physics3DWorld` 实现解释；诊断返回拒绝原因（layer matrix、双方 mask、trigger filter、motion type 等实际适用规则）。
- 2D preset 维持原行为，不为统一名称重写现有 layer 模型。
- 角色、地板、障碍物、pickup trigger 的 fixture 通过 authoring 创建与保存重载，验证层配置在新进程/新 Scene 一致。

## Validation / Acceptance Criteria

- [x] CPU/真实运行 fixture：静止地面、平地移动、松开输入、墙角/斜向滑动、允许与拒绝的坡度、可跨/不可跨台阶、跳跃与落地、天花板、trigger/filter；真实位置/grounded/velocity 断言采用事先固定的容差与步数。
- [x] 配置不合法、禁用/删除/reload、Scene clone/Stop、重复 create/destroy、2D/3D 或普通 Dynamic 所有权冲突有诊断和生命周期证据；既有物理行为回归通过。
- [x] Layer 配置读写、冲突拒绝、保存与 reload、错误过滤原因验证；故障注入后原 oracle 失败、修复后通过。
- [x] 角色通过 Lua/InputAction 与公开 Automation 配置；Agent 可以读取 grounded/blocked 等真实状态，而不是解析日志或像素猜测。
- [x] build-debug、对应 CPU smoke、Script regression、真实 Editor/MCP 领域样例 PASS；GPU/桌面资源按锁分时使用。

## Outcomes / Resume Protocol

交付最小 Character Controller 的使用指南（API/Owner/Lifecycle/Threading/Data Flow/失败模式/测试），碰撞层配置指南、三个 milestone commits、测试证据和共享 glue 请求。记录移动平台/高级形状等未支持项，不宣称成熟商用角色系统。M3 PASS 后停止扩展，通知集成者，不自行合并。

## Source checkpoint — 2026-12-05 HKT

IR009 contract approved60c7a525; owned native/System/Doc/adapter/Lua/Inspector and three new CPU fixtures implemented through1195172, test-only Script type qualificatione6a118e4. Owner M3 build/runtime NOT_RUN; shared-only SHA NOT_RELEASED. See [M3-RESUME.md](M3-RESUME.md) and [m3-usage.md](m3-usage.md) for exact interfaces, limits, current private evidence and minimal remaining validation. Public/cold driver prepared, NOT_RUN. Acceptance boxes above remain pending owner evidence/final Integration gate.

## Owner Debug / CPU evidence — current

Compiledfca855c7/domainfix3a7d9b86/shared332177d7: four affectedDebugtargets PASS162.693s, Native2669/Adapter134/CharacterScript25 PASSexit0, actualcompleteInAir/emptyEntity0 positive/negative assertions included. Previous7c600fcc six-target Debug/NoLua/oldbodyLua evidence reused only in that precise context. First two CPU criteria above passed; publicInputAction/filterrepair/save/cold and finalM3gate remain pending. Original publicFAIL and normalcleanup preserved, no visual/Cook/Player/S4claim. See M3-RESUME.md and m3-air-proof-20261205-01/post-cpu-freeze.json.

## Owner final review submission

All implementation/required owner checks complete at compiled0d8d0010/production2eb10285/shared332177d7: Native3049, reusedexe Adapter134/CharacterScript25 with newDLL, realpublic fault/repaired240 and newprocess cold240/normalcleanup PASS. M3 remains REVIEW_PENDING until explicit Integration gate. See m3-review-freeze.md and M3-RESUME.md; no furtherbuild/test/Editor required absent newfinding.

## Final gate / Outcomes

**M3 PASS (approved_shared_commit)** — Integration approval08300d55741c6faaedaec964099030e39aceb0a0, independent s1-m3-final-review-20261205-01/receipt.json. Acceptedeb21824d/compiled0d8/production2eb/shared332. All stated scope and historical binary/FAIL limitations remain. S1 M1/M2/M3 complete; stop feature/build/native expansion and wait unified formal integration. NoS4/merge/push.
