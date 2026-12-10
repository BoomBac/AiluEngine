# M8 — Streaming Editor, Automation & End-to-End Delivery

> 前置：M7 USER RELEASED WITH GAPS（2026-12-09 用户明确放行）；原渲染/GPU/性能缺口保留，不记作 PASS。本轮用户明确授权增加场景默认/继承/集中配置组的 authoring 语义；继续复用 M7 调度与安全子树，不做空间分区。

## Purpose / Scope / Non-goals

让开发者与 Agent 可以无需直接修改 JSON/C++ 便创建、配置、测试并诊断流式场景；实际证明启动、资源驻留、帧预算、回收与兼容性成立。无 World Partition 编辑器、空间可视化框架、运行态存档、复杂曲线 profiler 或地图渲染工具。

## Baseline / Relevant Files

M7 已实现 Streaming API、SceneAssetDocument/SceneMgr、Editor Inspector/Scene hierarchy/Editor config、AutomationSceneService/现有 automation registry、Asset Debugger/Memory Debug、Build validation、Player startup/Test。先读 UI design/layout/visual validation 文档；渲染验收按 `.agents/skills/ailu-render-frame-validation/SKILL.md`。

## Design / Implementation

### 1. Editor authoring

**2026-12-09 用户授权调整**：以 Scene Settings 窗口作为场景级设置入口，Streaming 为第一批业务设置，统一启用、默认策略、默认距离及预算。
普通实体默认继承，不在每个实体 Inspector 复制场景设置。Inspector 显示 effective policy/归属配置组/来源/安全常驻原因，提供少量显式例外和恢复继承入口；子实体继承其原子子树根。
命名配置组集中维护多个原子子树根的策略与成员；按选择创建/加入/移出组，支持多个实体/子树的批量策略/距离/恢复继承。多选显示 mixed，不把未编辑字段统一覆盖。
批量操作先解析并去重根、检查全部输入后提交，失败不留下部分变化或脏/Undo记录；一次操作为一次 Undo/Redo。
旧场景缺少新字段时保持常驻/eager兼容；已有显式策略优先于新默认。集中配置组不合并调度单元，每个子树仍按独立 baked bounds 调度。

配置解析与校验由 SceneStreamingSystem 的纯文档入口共享，Editor/Agent 使用同一 authoring 操作。继承场景默认的已知动态不安全子树保持常驻并显示具体原因；显式配置不绕过静态安全、Prefab及实体引用约束。
提供共享的 Rebuild Streaming Bounds（单组/全场景）和 Validate Streaming；修改走现有 Undo/Redo、dirty/revision、document capture。
保留 Scene/Prefab Save/Apply，partial runtime 不能作为完整 authoring Scene 保存源。Light/Dark 共用原生控件几何与语义主题；本轮不运行前台视觉/输入验收。
具体本轮契约及必要测试见 [m8-authoring-refinement.md](m8-authoring-refinement.md)。

### 2. Scene Streaming 面板（最小可用）

```
Scene Streaming | Active Scene | Enabled | Source position | Freeze distance source
Total Groups / Loaded / Loading / Ready / Unloading / Failed
Total Document Entities / Active ECS Entities / Queued
CPU integration ms / budget / oversize count / deferred updates ms
Asset pins / resident bytes / evictable / pending retirement (Asset Debugger source)
Group GUID/Name      Policy       State       Distance    Count    Error
[Manual Load] [Release my request] [Retry] [Inspect dependency]
```

复用 M6 Asset Debugger 的数据，不建第二套资产统计；显示 scene-local loaded dependency count 与 asset-global resident bytes 区别。刷新使用低频/owner snapshot，不能持有所有对象的强快照/创建 pin。Query unloaded group 信息来自 document/index；不实例化供查看。手动操作有独立 request owner；退出面板/Play/scene 释放其请求，禁止按钮直接调用 AddObject/RemoveObject/Evict。`Freeze distance source` 是调试 override 而非暂停整个 AssetSystem；取消恢复实际源。轻量历史计数/耗时可复用已有 profiler，首版不要求新图表组件。B1 Light/Dark 采用同一几何及交互设计，真实状态而非 mock UI。

### 3. AI Native 命令（复用 Automation）

| Command (建议 canonical 名称，若既有同义命令则扩展) | 输入 / 输出 / 约束 |
|---|---|
| `scene.streaming.configure` | 场景启用、默认策略/距离、预算/scan interval；持久配置与 runtime override 明确区分，runtime拒绝改默认策略 |
| `scene.streaming.set_policy` | scene GUID + 单个或批量entity GUID + policy/可选距离；子实体归一到根并去重，支持inherit，返回effective policy/source |
| `scene.streaming.groups` | 命名配置组list/create/update/remove/assign/unassign；成员为原子根，批量全或无提交，一次Undo |
| `scene.streaming.validate` | 返回非法 group GUID、成员/组件/Bounds，CPU-only，无实例化 |
| `scene.streaming.request_load` | runtime scene instance id + entity GUID → request id + group GUID/state |
| `scene.streaming.request_unload` | 释放调用方 request id；不强制破坏其他需求，返回 remaining demand |
| `scene.streaming.set_source` | 有效 scene instance id + position 或 clear override；无 source 语义明确 |
| `scene.streaming.query` | entity/group GUID、policy、state、desired、generation、distance、members、error、依赖状态 |
| `scene.streaming.stats` | document/active count、group states、budgets/actual time/overruns、asset stats 摘要 |
| `scene.streaming.await_ready` | request id + timeout → Ready/Failed/Canceled/Timeout；此处 Ready 表示组实际 Loaded；不阻塞 owner tick |

所有 runtime 命令校验 SceneLifetimeReference 或明确 instance generation，不能仅凭 scene asset GUID 找任意实例。请求 session owner，释放/断连/场景销毁清理 pin；不允许 Agent 任意后台访问 ECS。结构化成功/失败，明确错误码（InvalidScene/InvalidGroup/InvalidPolicy/AssetFailed/Canceled/Timeout 等），保留依赖诊断；只读查询无 side effect。API 与 Editor 同调用服务，无第二份调度算法。实际命令名及 JSON schema 更新现有 `.ailu`/automation help 文档，复用现有等待/轮询能力，不引入通用 promise 系统。

### 4. End-to-end fixture 与运行方式

使用 M0 fixture 或可由现有内容 authoring API 生成的隔离测试场景：

| Fixture | 内容 | 验证 |
|---|---|---|
| SharedAssets | 3 个组，A/B 同 Mesh/Material/Texture，C 独享资源 | A/B 分别 unload、C 独立回收、shared 只构建一次 |
| Hierarchy | 3 层静态子树、Prefab 成组、非法动态组、跨组 EntityReference | group 原子、GUID/sibling、非法拒绝、未加载 Resolve |
| Failure | 缺失/损坏资源、loader 注入延迟、连续请求取消、reload 失败 | failure/retry、stale callback、旧版本保留 |
| LargeStatic | 2k–10k 可重复生成静态实体/组，含重复/独享 Mesh/Material | 流式 active entity reduction、预算、CPU/GPU payload、帧成本 |
| Lifetime | Play/Exit、场景切换、关闭工程/重挂载、退出进程 | 旧任务/引用、owner teardown、GPU 退休 |

固定场景规模、seed、镜头位置/移动路径、帧率或固定 delta、scan interval、初始 source、预算、warmup。测试先记录 streaming disabled eager 基准，再在同一配置启用 streaming。至少 3 次，分别冷/热 DDC；每次采样帧数/时间明确，报告 median/P95/max、load latency、peak active ECS、handler invocation/commit count、CPU/GPU live payload、evictable/retired、allocator reserved。输出 JSON/CSV 到 M8 TestArtifacts，不把测试数据当真实项目内容。

自动化脚本至少做：
1. 开始 Play/Player，await 初始 AlwaysLoaded/区域；记录启动到可用时间、active groups/asset stats。确认不发生全量实体或全部资产预加载。
2. 通过 set_source 或固定相机路径进入 A，等待加载完成；离开 A 进入 B，验证 A 卸载后原 GUID 无 runtime handle，B 中共享资源仍 Ready；在滞回区小幅往返不触发重复 IO。
3. 快速跳转/取消，注入 slow/failed asset，验证不创建过期实体、不丢失 last known good；再次 request 正常加载。记录 budget overrun 的原因与 oversized group 数。
4. 离开所有 Distance/Manual 组、释放 session demand，等待 grace 或显式 Trim unused，再等现有 render/GPU fence retirement drain；比对 CPU/GPU live payload、resident/retired（非 reserved）回落。重复 20 次，无单调泄漏。
5. 路径往返后在相同视角 capture，比较应加载的几何/材质与 eager 参考，使用现有 frame-validation 流程；不因有 PNG 就标视觉 PASS。保留全场景 BuildGraph closure，严格 package 包含未加载区域所有必需资产，Player 只按需加载而不裁剪合法依赖。
6. 退出 Play、回到 Editor 完整编辑场景，保存重启仍保留所有实体/配置。重新打开项目及 strict Player package 测试相同规则，不依赖 Editor 或开发机绝对路径。

### 5. 最终验收阈值

结构/正确性硬阈值：活跃 ECS 数等于实际 Loaded group members + always-loaded + 合法 runtime-only 实体；重复同 GUID 请求一次有效构建；正常组不超硬计数/并发上限；所有 oversized/time overrun 记录；0 stale callback publish、0 duplicate GUID、0 新增 GPU debug-layer error、0 被 pin 的资源错误驱逐。场景退出后仅保留明确常驻资源，所有可回收 fixture 独享 payload 在 drain 后释放；不以 OS working set 绝对值判定。

性能不是跨机器固定 FPS 指标：同机同 fixture 对照 eager，要求在稳定小可见区域 active ECS 数和独享 resident payload 显著低于全量（由 fixture 实际选中 group 比例计算，不伪造百分比）；同一组不重复构建；记录启动/帧 P95/max 和集成成本，若流式帧 spike 因新结构导致可复现明显恶化，定位并解决或保持 BLOCKED，不通过加大 budget/减少对象/关闭 feature 掩盖。单组不可抢占允许可解释超限，不将 1ms 当严格保证。

## Validation / Acceptance Criteria

- [ ] Editor 可启用/禁用、配置、校验及重烘焙；Undo/Redo/Save/reopen 保持字段和完整实体；Light/Dark 基本视觉/输入验收；运行态不能误保存部分 Scene。
- [ ] 所有 Agent 命令实际调用与 JSON 结果可复现；超时、非法对象、取消、session 清理、无 source 均明确；Agent 能独立创建并测试简单流式场景，无 C++ 修改。
- [ ] SharedAssets/Hierarchy/Failure/LargeStatic/Lifetime 自动化矩阵全部通过；真实 CPU/GPU 证据、frame capture 分析、20 次回收、预算与 baseline 对照报告齐全。
- [ ] Editor + Player + CPU-only Build closure/strict package 回归通过；旧资产/旧场景默认行为一致，未加载实体的依赖仍进入 package；无额外资源池/streaming-specific Renderer 分支。
- [ ] build-debug PASS，更新 `Doc/architecture/asset-system.md`、`scene-ecs.md`、`runtime-lifecycle.md` 及 automation 文档；最终 diff review、清理临时代码、更新 progress Outcomes 与 Known Follow-ups，归档 ExecPlan。

## Outcomes / Next

B PHASE PASSED 后交付完整系统。未来空间分区只改变 group selection/index，磁盘 scene chunk 只改变 document storage；均复用当前实例化和驻留机制。未做动态状态恢复必须在长期文档中明确，不能把静态 streaming 宣称为完整大世界系统。

## Current Milestone / Progress / Decision Log / Resume Protocol

2026-12-09：M8 IN PROGRESS，当前 master 实现。用户要求集中编译、必要后台测试、禁止前台测试；当前身份/证据及实际结果以 progress.md 为准。
恢复只读 README.md、progress.md、本文件与相关源码。未测视觉/GPU/交付门槛保持未完成；不因实现完成归档计划，不提交或推送。

## Implementation / necessary background outcome — 2026-12-09

配置持久化、Inspector authoring/Undo、bounds/validation、原生诊断面板与 Automation API 已实现。共同 capture 拒绝部分 streaming runtime 保存源。
Debug 产品和必要 smoke 构建 PASS；CPU 核心337 checks、Automation42 checks、BuildGraph PASS。详细修复/身份/未测门槛见 [m8-validation.md](m8-validation.md)。
本轮不运行前台测试；上列完整 Acceptance Criteria 保持未勾选，不能以后台子集替代。M8 IN PROGRESS，不归档、不提交、不推送。

## Authoring refinement current state

本轮当前状态与基线以 progress.md 和 m8-authoring-refinement.md 为准。旧337/42/BuildGraph结果保留历史身份，不覆盖新增继承/分组/批量行为。
