# M4 — Composable Gameplay Kit

> 前置 M3 PASS。把已有示例项目中的高复用玩法变成 Agent 能直接组合的短脚本，而不是再完成一个通用游戏框架。

## Purpose / Scope / Non-goals

提取 4 类薄玩法模块：角色/相机控制、交互、经济、简单放置；配合已有物理、输入、Prefab、UI，提供小型可玩的示例。优先 3D，保留 2D 模板兼容。只做两种真实场景需要的最小实现；不试图完成背包、任务、技能、AI Behavior Tree、NavMesh、网络、存档等全部玩法系统。如果两种场景没有需求，不提取。

## Baseline / Relevant Files

- `Engine/Res/ProjTemplate/README.md` 及 RPG、FirstPerson、Top Down Shooter 等实际模板的 Assets/Scripts、Input、Prefab。
- `Engine/Inc/Framework/Script/{ScriptEntity,ScriptScene,ScriptInput,ScriptCamera,ScriptTime}.h`，对应实现、lua declarations，Physics3D/Animation API 以现行注册为准。
- `Doc/architecture/content-authoring.md`、`Doc/architecture/game-ui.md`、`Test/ProjectTemplateContentCheck.py`、`Test/ProjectTemplatePlayerMatrix.py`。
- M1-3 SDK、asset catalog、Prefab/typed AssetRef owner。

## Architecture Constraints / Target Outcome

### A. 模块分发契约

建议将可复用 Lua 源 + 相关 Prefab/Widget/InputAction 放到单独版本化 game kit 样例目录（具体与现有模板目录约定对齐，不引入 package manager）。SDK 提供 `kit.install(module_names)`，把固定版本的源码和必要小资产按正常公开登记接口安装到 project-local 目录，记录 manifest：模块 ID/version/source URI/content hash/dependency list/license、安装结果与 exposed API。不能直接编辑 registry seed；若已有合法 project template copy 流复用。
- 已安装同版本同 hash 则复用；不同 hash（用户编辑）冲突并建议 copy/显式升级，不覆盖。
- 项目启动不依赖开发机绝对路径、Tools/GameCreation、Editor、MCP 或 kit 源仓库。typed 资源引用和 Lua module 文件通过现有 Cook 依赖规则收集；无 owner 支持的动态路径不可隐式进入包。通过正式 build profile roots 仅添加真实必要资源，非全资产打包。
- 每个模块：短 README、输入/生命周期/参数/事件/示例、普通 Lua 源和清晰 namespace。局部 state 于组件实例或明确游戏控制器；禁止任意全局表当跨场景 singleton。启动/销毁清洁；script reload 按 M2 规则。
- 不建立统一 ServiceLocator、复杂 DI、Gameplay ECS 子系统。共享参数/结果是简单数据，native API 不可用时明确 fail/restart_required，不能悄悄生成 C++ 实现。

### B. 第一批模块（锁定最小行为，非完整通用实现）

1. **Character / Camera**
   - 从模板提取移动、相机更新的独立部分。以两个薄 module（movement + camera）相互组合：速度、输入 action name、turn/follow/orbit 参数。经营游戏使用自由 orbit/pan/zoom；小 RPG 使用简单已有运动和 follow 相机。坐标/单位按现有 API，物理角色不能直接无条件覆盖物理 transform；复用已有 movement/body 方法。
   - 不创建底层 CameraSystem、不增加输入层；切换 UI focus/relative mouse 复用现有输入契约，退出/销毁释放捕获。
2. **Interaction**
   - 统一 action（按键/按钮由游戏提供）、可选 radius/raycast candidate、callback；选择目标明确 GUID/nearest 排序，不能命中失效 entity。距离/查询阈值参数化；只在实际操作时查询，不每帧全场景扫描。结果事件 interaction/success/fail reason。
3. **Economy**
   - 简单 Lua 模块维护余额、收入支出、原子 purchase（检查余额→调用已明确成功的设施创建→扣款/提交；失败不收费，必要先 reserve/abort）。数据单位固定整数或明确舍入，拒绝无效/负价，禁止每帧反复收费。提供可读 summary 与 telemetry（例如 balance_changed）。
   - 不做交易数据库、复杂财务、时间序列、经济平衡算法。可被两种不同场景用作资源消费逻辑。
4. **Placement**
   - 经营场景中的格网/区域物体放置：ghost 可由已有 primitive/透明材质或 gizmo/基础实体实现；确认时检测区域/网格占用（第一版使用简单权威 occupancy map）、调用已有 prefab spawn、事件回传 exact entity；移除释放 occupancy 和明确退款规则（不考虑退款亦应显式设计）。取消、失败不得扣费。
   - 不做通用施工、复杂障碍寻路、投影贴花、新物理组件、Editor scene authoring 的第二实现。运行时放置与 M3 编辑期放置分离，只有正常 Lua ECS/Prefab API 操作 runtime clone。

建议接口示意（需对齐模板本身的生命周期）：
```lua
local camera = require("gameplay.camera")
local economy = require("gameplay.economy")

local wallet = economy.new({ balance = 1000 })
-- script instance calls camera.update(...) via existing lifecycle.
-- game controller owns wallet and provides purchase/place callbacks.
```
无需为示例名称重构目前 Lua 绑定；以已有 API 选择函数。模块使用用户定义 gameplay.emit_event 作为观测通道，Engine 不解释余额或玩法。

### C. 两个独立样例

A：小型 3D park 原型，相机、设施放置、余额扣减、已有 Prefab、简单交互。
B：探索/训练场，角色移动、相机跟随、购买或与道具交互。复用至少两个模块（camera 和 interaction/economy），两项目安装同源版本而非人为复制修改一份独立实现。场景/输入配置各自独立。保留原模板，不要求全部改用 kit；选择最接近的一个模板做相关回归。

## Validation / Acceptance Criteria

- [ ] 模块可单独/组合安装；manifest、hash、license、依赖清楚；重复安装、用户修改冲突、错误依赖均有明确结果。
- [ ] 两个项目真实运行，共享至少两模块；普通 Lua/Prefab authoring，不改 Engine 来实现游戏专有逻辑。
- [ ] movement/camera、互动、成功/失败购买、取消/无效放置、释放 occupancy、场景 stop/reload 的行为断言通过；两实例状态隔离、事件和 UI/输入订阅无泄漏。
- [ ] 两个样例保存重开；至少 park 原型走 Cook + relocated standard Player，源项目隐藏后验证正常资产依赖/实际输入，不能用 harness 截图代替正式 Player。
- [ ] 相关模板、Lua/Physics/Prefab 回归通过，记录代码量/复用次数与限制。progress PASS。

## Known Follow-ups / Outcomes / Resume Protocol

后续玩法以真实游戏需要再提取；不提前全面铺模块。寻路若现有 API 未支持，只在 M7 使用固定路径/简易 waypoint 示例，不升级出独立导航系统。初始 NOT_RUN，M4 gate 通过后才进入 M5。
