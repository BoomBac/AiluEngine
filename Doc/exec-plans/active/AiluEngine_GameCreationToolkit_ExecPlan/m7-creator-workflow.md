# M7 — Creator Workflow & End-to-End Delivery

> 前置 M6 PASS。收尾目标：把 M1~M6 接成用户与 Agent 都能顺畅操作的创作体验；真实试玩与交付优先，不开发通用 Agent 平台。

## Purpose / Scope / Non-goals

完善“一键创建/选定工程 → Agent 创作 → GameView 反馈 → 用户试玩 → 再修改 → 回退/验证 → 独立 Player”流程。原创 3D 热气球经营原型作为端到端回归。
不实现模型接入服务、云部署、分布式编排、工作树自动管理、完整产品级模拟经营、NavMesh、多人联网或复杂定价算法。本阶段不执行被跳过的网页 M0 A/B。

## Baseline / Relevant Files

`Engine/Inc/Project/ProjectTemplate.h`、对应 cpp、`Engine/Res/ProjTemplate/README.md`、Editor launcher/ProjectHandoff、`Editor/Inc/Widgets/AgentDockWindow.h`、对应 cpp、`Editor/Inc/Automation/AgentDockService.h`、AgentSessionClient、GameView 的实际 UI/RenderView owner、`Doc/architecture/runtime-lifecycle.md`、`Test/ProjectTemplatePlayerMatrix.py`、`Engine/Src/BuildPipeline/` 与现有 AiluBuild/Player、M1~6 工具/示例。
先查已有 Agent Dock session/approval/diff/capture 能力、模板创建入口、player pack CLI；复用而非重复建设。

## Architecture Constraints / Target Outcome

### A. 创作会话：做到少操作，不加新 Agent 服务

1. SDK/CLI 给出最小 `project info`、create-from-template（复用现有 ProjectTemplate loader/create owner，找不到可复用公开入口时才新增窄 CLI adapter）、connect、play/stop、capture、test、build/launch 的 task-local 工作流；现有 launch 与 path policy 不改。用户指定 project、选已有 Editor 则仅连接该身份；不能覆盖已有目录、抢占他人进程或自动终止用户 Play。启动失败指出依赖/工程/权限问题。首次可用与 ready 分别确认。
2. Agent Dock 复用已有 session、审批、日志及 artifact UI；仅增加当前 project/scene/revision、当前阶段/操作状态、last capture、recent error、变更概要、试玩/停止/打开报告动作。无模型编排，外部 Agent 仍掌控需求/执行；UI 不自动发送任务或长期采集每帧状态。复用 GameView，用户可直接交互。没有 suite 编写会话也可使用 SDK/CLI。
3. 用户选中对象并请求修改：复用 selection read model，提供有界摘要，如 entity GUID/name/component types/revision/related asset refs。Agent 应按 GUID 指定目标，用户变更选择或数据时禁止盲写；可通过明确 preview diff 确认。若既有 API 已有此能力，做简明入口/文档即可，不额外加全局 selection 事件。
4. 编辑期修改成功发送既有 dirty/refresh，正常 GameView 跟随现有资源生命周期更新；能热重载的 Lua 更新保持 session，需 restart 的操作明确显示并通过用户授权快速 stop/restart。错误不假装成功。场景持久化写在 Edit，Play clone 由正常运行逻辑使用。
5. 检查点不是新版本控制系统。复用现有 Git 或 scoped copy/manifest（按 checkout 允许且用户确认；选择一个机制），仅追踪本次创作明确的著作资产文件及依赖、GUID/hash、源文件、scene revision、变更摘要和相关验收。不能 snapshot GPU cache/asset registry 或全部用户目录。回退前先 diff、明确人类修改冲突；通过 owner Undo/asset 正式更新或用户明确授权的 Git 路径恢复并正常 reload/reindex。不可自动 reset/clean/stash 或覆盖用户其他文件。资产历史不支持全局原子恢复就明确范围与限制。第一版只需上一轮受控恢复/检查点，完整版本树非目标。
6. Build/Player：沿用正式 AiluBuild CLI/profile/asset closure。为游戏产物选择 task-private 新目录，不覆盖用户已有 package；报告缺依赖/strict shader error；正常 Player 使用原生输入而不是仅 Harness。若已有 UI 打包按钮则复用。

### B. 最终原创游戏要求：Balloon Park

使用现有合法低多边形资源及简单几何，不依赖外部商业游戏关卡/UI/角色资产。实际内容允许 art 简化，但必须显现互动与经营循环。
基础功能锁定：
- 3D 小型公园场景：地面、路径、气球起降区域、至少两种服务设施装饰/预制体；可移动 orbit/pan/zoom 相机；使用 M3 catalog 和 M5 preset。
- 经济：显示初始余额，购买/拆除或取消放置（明确退款/不退款规则）、票价调整和收入，余额不可因失败操作异常变化。
- 游客：少量普通 Lua 驱动实体沿已有合法固定 waypoint 路径移动，状态 waiting/boarding/flying/returned；有限队列与载客上限。不得为示例新建寻路引擎或复杂模拟；如果已具备可靠通用导航可复用。
- 热气球：逐步起飞、巡航、返回（简化时间状态机 + 现有 transform/动画）、容量和完成事件；收入只在明确交易点计一次。
- HUD：余额、游客/队列、设施按钮、票价/状态、暂停/恢复。Game UI 正常交互，合理屏幕比例。
- 稳定循环：至少两次完成起飞/返回、购买成功/余额不足、暂停恢复、取消放置、游客容量上限/重复扣费断言。基础声音/粒子只在现有 kit/资产便于复用时接入，不列为硬需求。
- 默认可玩启动场景、明确简短操作说明、GameView 和独立 Player。

### C. 冷启动创作及多轮修改（真正衡量能力）

保持任务输入独立于实现源码：给一个新的 Agent 会话（由用户或现有执行环境授权创建；不自动启动额外 agent）提供短 Toolkit README、游戏需求和素材目录，禁止先给完整游戏实现脚本/fixture 答案。若执行者只能在同一会话完成，标明 cold_agent NOT_RUN，不得宣称独立冷启动通过，必要时请求用户另开会话并提供 prompt；本 gate 要求独立验证。
创作轮次：
1. **首次可玩**：从 Empty 或已合法安装的 kit 创建场景、基础互动和经济循环。
2. **功能调整**：加入/调整票价、设施容量及游客服务流程；保留上一轮功能和用户手工调整。
3. **美术迭代**：通过 preset/语义素材增加装饰、HUD 排版和反馈；保留既有资产 GUID/用户手工布局。
4. **故障修复**：用 M6 固定 fixture 注入一次业务错误，例如每次模拟 tick 重复计费；验证 FAIL → 修复 M2 Lua → 相同 oracle PASS；失败证据保存。
5. **回退与再交付**：在 task-owned project 执行受控检查点恢复验证，重放至最终版本；保存后新 Editor 会话读取，Cook 标准 Player，隐藏源工程路径后以正常 native input 完成一次关键过程。

每轮用户能直接试玩，Agent 返回改动简介、实际截图和已验证/未验证项。建议记录 first playable wall time、每轮 latency、工具调用数、源文件数/代码量、用户介入次数、引擎源码改动次数、回归通过率；不假设模型 token 可得，缺则 NA。不额外开展 M0 HTML 基准。用实际记录决定未来优化，不能只凭主观觉得“更快”。

## Validation / Acceptance Criteria

- [ ] 新工程创建/连接、用户授权、会话状态、GameView/选择目标、错误反馈及截图均真实可用；禁止覆盖他人项目或 session。
- [ ] 完成原创游戏基础需求，维护普通权威 Scene/Asset/Lua；创作阶段除确证的 API 缺口，不需要改编译 Engine。若发生引擎修复，报告原因、耗时和回归，不掩盖。
- [ ] 独立冷 Agent 实际使用 Toolkit 完成生成和后续需求，无人工摆场景/绑定脚本；记录完整过程和必要介入。未独立执行则 BLOCKED，允许提交已完成成果但不能标 M7 PASS。
- [ ] M6 自动试玩、真实 native Editor Play、重新打开工程、独立 Cook/relocated Player 各有独立证据；关键 loop、无效操作、容量/余额及手工修改兼容通过。
- [ ] 受控检查点/恢复测试，目标内容可恢复、冲突可定位、用户其他资料不受影响；关闭会话释放 owner resources。
- [ ] 最终报告比较每轮真实创作成本、发生的 blocker、最有价值工具与现有缺口；列清未测网页 A/B，留 M0 未来选择。M1~M7 progress 全部必要 gate 真实 PASS 后完成。

## Known Follow-ups / Outcomes / Resume Protocol

默认视觉质量、更多 gameplay modules、素材覆盖、共享导航、Web A/B、对比其他引擎的开发效率，基于最终报告另立计划。不自动扩展产品 scope。M7 初始 NOT_RUN。
完成后归档计划并保留实际交付路径、冷 Agent prompt/输出/日志、回归 fixture、关键截图、game package 的版本与运行说明。
