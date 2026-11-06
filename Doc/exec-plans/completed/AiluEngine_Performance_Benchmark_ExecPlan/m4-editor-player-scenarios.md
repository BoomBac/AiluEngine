# M4 — Editor & Player End-to-end Benchmark Scenarios

**Status: BLOCKED / Release golden and Player device removal / T4.2–T4.4**。2026-11-06 用户授权开始，M3 依赖已通过。

## Purpose

证明微基准之外，AiluEngine 在真实 Editor/Player 场景下的 CPU/GPU/整帧体验可复现，且不混淆场景内容与 UI 开销。

## Scope

Editor Idle / Dynamic SceneView、Player raster steady-state、固定相机轨迹与资源加载场景；自动化场景配置、验证产物与延迟/卡顿统计。

## Non-goals

不复刻 Unity/UE 场景来做跨引擎排名；不进行美术重构；不在此阶段优化 UI/渲染功能。

## Architecture Constraints

- `Editor` 与 `Player` 分开报告；前台/隐藏窗口/离屏不应混为同一 case。
- 空闲基准固定无输入；动态基准使用可重复相机路径/固定种子，不能用人工鼠标随机操控。
- 稳态帧只在资源、Shader、PSO 等预热完毕后统计；冷启动/载入另做独立 case，不要混到运行时帧分布。
- 场景的像素内容和实体/Draw/Pass 数必须校验；禁止“跑得快是因为场景根本没加载”。

## Baseline

`EditorMain.cpp` 支持 `--profile-capture`；`AutomationSceneService.cpp` 和 `AutomationCaptureService.cpp` 已有场景/渲染自动化入口；`PlayerApp.cpp` 有 Player 初始化和启动场景机制；旧 UI 性能优化有 300 帧空闲 Debug 采样历史。

## Target Outcome

至少两个可以独立运行的端到端案例，每个记录实际 CPU Wall、逻辑/渲染线程、GPU queue/per-pass、P50/P95/P99、帧间隔、Draw/Dispatch/内存，另提供场景真实性核验。

## Relevant Files

`Editor/Src/EditorMain.cpp`、`Editor/Src/Automation/AutomationSceneService.cpp`、`Editor/Src/Automation/AutomationCaptureService.cpp`、`Player/Src/PlayerApp.cpp`、`Engine/Src/Framework/Common/Application.cpp`、`Tools/Profiling/CaptureEditorProfileBlocks.ps1`。

## Milestones

M4 只建立端到端场景；M5 根据这些数据设计预算和预警。

## Current Milestone / Implementation Steps

### T4.1 — Case 目录与环境快照

选择至少三个 case（其中两个必须实际跑通）：

| Case ID | 场景 | 核心变量 |
| --- | --- | --- |
| `editor.idle` | 固定 Dock/静态 SceneView/无输入 | UI Update/Prepare/Record、CPU idle、Present/Wait |
| `editor.scene_dynamic` | 自动控制相机沿固定路径，实场景渲染 | Scene traversal、RenderGraph、GPU pass、帧 P95 |
| `player.raster` | 固定实际 raster 场景，关闭 Editor 额外 UI | CPU/GPU frame、Draw/Dispatch、memory |
| `player.load_scene`（可选） | 标准冷启动/资源加载 | 首帧、最大卡顿、加载时间与峰值内存 |

- 场景素材优先复用 RHI baseline 的 Empty/3D fixture；其 3D 场景只有少量几何，不可冒充真实复杂场景。新增固定规模场景时校验资产 hash。
- 保存固定 `render_width/height`、画质开关、相机/光照、GPU 特性、项目配置；不同画质不是同一 case。

### T4.2 — 端到端逐帧采样

- 至少 120 帧预热、300 有效帧、3 次独立运行；实际样本太少/场景未稳定必须明示失败。
- 记录包含 `cpu_frame_wall_ms`、`cpu_main_work_ms`、`cpu_render_work_ms`、`cpu_wait_ms`、`gpu_queue_elapsed_ms`、`frame_interval_ms`，以及 GPU busy/pass 数据（若 M3 已可信提供）。
- 渲染线程、主线程、GPU 不求和；记录 Frame ID、Queue ID；整帧 wall 与 UI record 单项耗时分别呈现。
- 正式测试关闭 VSync/限帧，另可添加 presented UX case（按目标 60Hz），但不得互相比较 FPS。

### T4.3 — 可重现动作与场景内容校验

- 自动化相机移动用固定路径与时序，并验证轨迹点/可见 Draw/Scene Entity 数；预热帧和测量帧动作稳定。
- 冷启动/资源 load case 独立统计 P95/P99/max spike，不能用稳态 300 帧均值覆盖首帧体验。
- 测量时禁用截图/高开销捕获；Golden/截图在独立验证帧取得，明确不会干扰采样。
- 保护并还原 Editor 配置/项目资产/相机参数；用户当前项目不作为测试临时目录。

### T4.4 — 比较 Editor 与 Player 的共性负载

- 若复用同一渲染工作负载，展示 Editor 包含的 UI/Dock/ImGui 额外 CPU 成本；场景特效、分辨率与画质不同时不做简单相减。
- 标出 CPU/GPU bound 的证据，例如 GPU queue 空洞/Present Wait/CPU 提交瓶颈，但没有 PIX/Tracy 证据时只写 `suspected`。

## Test Cases & Acceptance Criteria

- [x] E2E-01：`editor.idle` 三轮完整采样，固定 UI 与 Scene 真实运行，Frame ID/帧间隔可信。
- [ ] E2E-02：`editor.scene_dynamic` 或 `player.raster` 至少一条动态真实场景三轮采样，场景内容/轨迹正确。
- [ ] E2E-03：至少一个实际 Player 案例验证 Editor 与 Player 额外开销分离；若 Player 不能构建，M4 BLOCKED，不能单用 Editor 冒充。
- [ ] E2E-04：P50/P95/P99 + raw + hardware/config + visual golden + correctness 完整；截图不在计时区。
- [x] E2E-05：VSync/后台/离屏区分；预热/载入/稳态不混合；资产和运行设置完整恢复。
- [x] E2E-06：`git diff --check`、必要 Editor/Player smoke、运行器异常退出恢复通过。

全部 PASS 才进入 M5。

## Validation

在实际前台/离屏标签明确的 Windows 环境分别验证 Editor 和 Player；保存自动化场景配置、视频或独立截图/golden 校验、逐帧指标、原始日志和设置 hash 恢复。没有 Player 测量时不能宣称 M4 PASS。

## Progress

- 实现三case与完整来源/配置指纹，入口持有采集器和隔离Dock/userDataRoot；采样外scene/window捕获。
- 最终完整Debug、Debug Player和独立Release Editor/Player均exit0；E2E25+core11+Query10（46 tests）及真实异常恢复通过。
- 最终三个Debug参照各120warmup/300sample通过；Release editor.idle完整三轮通过。
- 接受的6进程共2520raw，含900Debug正确性样本和900Release性能样本；独立Schema/ID/Fence/LUID/统计/源输入与18份normalized重算通过，无删帧。
- 动态Editor和Player在完整原生采样后因strict Debug golden不同而INVALID。PNG最大通道差均2/255，逐帧相机完全相同，差异来源未证实。
- Player间歇DEVICE_REMOVED也在普通无采集器Release入口出现；仅开启DRED的诊断对照通过，不计正式性能结果。
- 9项保护hash及29项无关tracked差异保持，无任务进程残留；原环境/启动/设备/golden失败全部保留。
- 总证据入口：`F:/AiluEngine/TestArtifacts/performance-benchmark-m4-20261106-001/validation.json`及`m4-validation-report.md`。
- M4 BLOCKED，必需Player正式三轮未通过，不进入M5；恢复方向见progress.md最新Next Step。

## Decision Log

优先可靠而小型的端到端场景，再扩展复杂场景。不要通过复杂 art asset 提高测试工程脆弱度。

## Surprises & Discoveries

用户处理前台和CPU空闲条件后，Release Idle三轮通过；这些环境问题不再是当前主阻塞。
Debug/Release相机位置完全相同，图像仍有少量HDR/PNG差异；已确认shader编译模式-Od/-O3不同，但不能据此直接宣称输出正确。
Player设备移除在关闭采集器时也能出现，DRED诊断配置改变表现；根因未确定，低扰动原配置尚未获完整验收。
原长路径下的文件监听异常及清理AV保留，路径限制只是未证实诱因；未修改生产文件监听或lifetime算法。

## Known Follow-ups

复杂光追/体积云/DDGI 代表场景可在系统稳定后加入，不阻塞首版。

## Outcomes

构建、46项离线测试、异常恢复、最终三个Debug参照和Release Idle三轮通过；接受6进程/2520raw，包含900 Debug正确性样本和900 Release性能样本。
独立Schema/ID/Fence/LUID/分位数/配置/源hash及18份normalized文件重算通过；workspace9项hash与29项无关tracked差异保持，无任务进程残留。
E2E-01/05/06通过；E2E-02/03/04尚未完整通过。动态Editor和Player均因严格Debug黄金图像payload不同而INVALID，不能用于性能结论。
两者相机逐帧完全一致，HDR不同像素539/541，PNG最大通道差均2/255；Debug -Od与Release -O3已确认，但差异根因未证明。
Player另有DEVICE_HUNG/REMOVED；关闭整个采集器的普通Release入口也报0x887A0005，DRED开启对照通过；不得据此改用诊断配置跑分。
因此M4 BLOCKED，未进入M5。先解决正确性图像可比契约及普通Player设备移除，再重跑必需完整Release三轮。
最终证据入口：F盘任务目录validation.json、m4-validation-report.md、independent-audit.json及resume-rejection-ledger.json。

## Resume Protocol

从最新 progress、稳定场景配置/asset hash 开始；只修改当前 T4.x，所有可视输出先单独验收再接受测量。
