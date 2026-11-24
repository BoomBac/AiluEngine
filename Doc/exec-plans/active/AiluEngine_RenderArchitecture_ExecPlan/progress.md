# Render Architecture ExecPlan — Progress

## Current Milestone

**M1 — Legacy Removal & Correctness**（实现、编译与合成 GPU 验收通过；真实项目视觉验收未完成）

## Progress

| Milestone | 状态 | 验收证据 | Commit |
|---|---|---|---|
| M1 清理旧路径与立即缺陷 | Partial | Engine/Editor/Player 与 acceptance targets 编译通过；TAA Feature/Probe Graph 运行通过；Motion Vector 捕获、10 个 Layer/Shadow/CustomVP case、6 个交替相机尺寸 case 通过。真实项目默认场景视觉验收/前置基线未完成 | — |
| M2 RenderPath 与 Feature 合约 | Not started | — | — |
| M3 Scene/View 数据与生命周期 | Not started | — | — |
| M4 Capture / 输出 / GPU 提交 | Not started | — | — |
| M5 回归与硬切收尾 | Not started | — | — |

当前阶段 TODO：

- [x] 保存工作树状态：`master` / `61d80838f855df2d6ed6da53bbc3cde12963ea79`；开始时工作树已含大量用户改动，未清理或覆盖
- [ ] 采集改动前真实项目运行画面基线；改动前只有源码构建基线。已从空项目模板复制出隔离 GPU fixture
- [x] 完成 M1 代码修改：删除旧对象/队列路径，统一 RenderGraph，补 LayerMask 与 RenderingData 默认值，按 Camera RuntimeId 保存尺寸状态，Pass 录制检查 Active
- [x] 构建 Engine / Editor / Player；编译受接口影响的 TAA 和 Motion Vector acceptance targets
- [x] 合成 GPU fixture 验证 Deferred/Probe Graph、Feature Active、LayerMask/Shadow/Custom VP 和交替分辨率
- [ ] 用真实项目补采最终输出图像，检查天空盒、阴影、透明、后处理和 Editor Debug Graph；通过后才进入 M2

## Decision Log

| ID | 决策 | 原因 | 日期 |
|---|---|---|---|
| D001 | 不保留旧 Pipeline/FramePacket 兼容入口 | 旧路径已退出主流程，兼容只会增加复杂度 | 2026-11-20 |
| D002 | RenderGraph 是唯一常规 Scene 渲染路径 | 避免 RenderPass 双 API 与数据两套生命周期 | 2026-11-20 |
| D003 | 暂不合并全部 View 到单一 RenderGraph | 减少一次改造范围，同时能独立验收 View 作用域 | 2026-11-20 |
| D004 | 每一阶段强制编译和测试后才推进 | 破坏性改动可控且容易定位回归 | 2026-11-20 |
| D005 | Shadow View 使用加载的 `EngineConfig::ShadowCaster` mask；普通 View 使用 Camera mask | Tag layer 是单选 layer bit；`Application::NameToLayer` 返回未初始化的 `_object_layers` 槽（运行实测 `0xCCCCCCCC`），不能作为 ShadowCull mask 来源 | 2026-11-20 |

新增决策请追加 ID、原因和替代方案；不要直接改写旧决定而丢失历史。

## Surprises & Discoveries

- [静态分析] `Scene.cpp` 持续注册旧 `OnAddRenderObject`，旧队列的消费已被注释。
- [静态分析] `Renderer::Cull` 当前忽略 `_layer_mask`；`ScenePrimitive` 没有 LayerMask 字段。
- [静态分析] `RenderingData::_pre_width/_pre_height` 没有默认初始化。
- [静态分析] Scene CB 的环境光启用状态依赖第一份 RenderRequest。
- [静态分析] Probe GPU 产物与 Readback 存在执行顺序要求。
- [实际实现核对] Tag 编辑器将 `_layer_mask` 保存为单个 layer bit；ShadowSystem 的 `Application::NameToLayer` layer table 未初始化，M1 改用已加载的 `EngineConfig::ShadowCaster`。
- [环境] checkout 没有用户实际 Editor 项目/场景；基于工程空模板建立了 F 盘隔离测试项目，完成合成场景 GPU 运行验收。改动前无法使用该 fixture 采集视觉基线。

## Validation

| 阶段 | Build | Smoke | Debug/Graph | 回归 | 结果/证据 |
|---|---|---|---|---|---|
| Baseline | 通过 | 未运行 | 未运行 | 未运行 | 源码改动前 `cmake --build --preset build-debug --parallel` 成功；当前 dirty snapshot；未采集真实项目画面 |
| M1 | 通过 | 通过 | 通过 | 部分 | TAA/Probe exit 0 / D3D12 errors 0；MotionVector `rg_first` manifest completed（320x180，engine frame 89）；LayerMask/Shadow/CustomVP 10 cases、per-camera resize 6 cases exit 0。日志/manifest 在 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M1_20261120`；真实项目图像检查未完成 |
| M2 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| M3 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| M4 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| M5 | 未运行 | 未运行 | 未运行 | 未运行 | — |

记录每轮：命令/配置、执行时间、退出码、错误摘要、日志文件路径、截图/PIX/RenderDoc 或自动化捕获结果、问题号。

## Blockers

当前：合成场景 Runtime 和 Graph 回归已通过；M1 仍缺改动前真实项目视觉基线及默认场景 live visual inspection，不能据此标记 Passed。

## Next Step

后续用用户实际项目采集 Debug Deferred 输出和图像，检查天空盒/阴影/透明/后处理与 Editor Debug Graph；改动前 visual baseline 缺失需保留为缺口。LayerMask、Custom VP、ShadowCaster、异分辨率、Feature Active 与合成 Deferred/Probe Graph 已有 runtime 证据。M1 未通过前禁止进入 M2。

## Known Follow-ups

Forward+、多后端、异步 Compute、Parallel Recording 属于非本轮任务；见 `README.md`。

## Outcomes

当前：**M1 实现、编译与合成 GPU 验收完成；真实项目视觉门未完成，M1 仍为 Partial，M2 未开始**。完成各 Milestone 后按模板追加结果：

```text
Milestone: M1
Build: PASS — build-debug; Player target
Tests: TAA Feature/Probe runtime PASS; Motion Vector RG capture PASS; LayerMask/Shadow/CustomVP 10 cases PASS; alternating camera/resize 6 cases PASS
Evidence: D3D12 errors=0; GPU capture manifest at F:/AiluEngine/TestArtifacts/RenderArchitecture_M1_20261120/motion_vector_rg_first; TAA, LayerMask, resize logs and capture manifest in the same task directory. No pre-change visual baseline or real-project visual inspection
Behavior changes: legacy render queue removed; camera rendering is RenderGraph-only; primitive layer masks filter camera and shadow views; RenderingData defaults are explicit; resolution history is bounded per Camera RuntimeId; inactive passes are skipped during graph recording
Problems/fixes: scoped exposure-switch declarations after Graph-only simplification; runtime test found uninitialized ShadowCaster layer-table value, fixed ShadowSystem to read loaded EngineConfig mask
Commit: uncommitted working tree
Decision: Partial — code and synthetic runtime gates pass; real-project visual gate remains open
Next Milestone: M1 continuation; M2 remains NotStarted
```

```text
Milestone: Mx
Build: ...
Tests: ...
Evidence: ...
Behavior changes: ...
Problems/fixes: ...
Commit: ...
Decision: Accepted / Rejected
Next Milestone: M(x+1) only if Accepted
```

## Resume Protocol

每次续做：先 `README.md` → 本文件 → 当前 `mX-*.md` → 阶段涉及源码。核实实际 commit 与验证记录；继续未完成的本阶段。若文件与分支不一致，停止切换 Milestone 并记录冲突。
