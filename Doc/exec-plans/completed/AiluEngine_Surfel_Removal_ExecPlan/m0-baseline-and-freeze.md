# M0 · Baseline、依赖冻结与可验证的回退

## Purpose

建立 **删之前** 的证据，避免“GI 看上去没问题”实际是原算法被意外破坏、或 Debug 被连带删除。M0 不修改算法行为。

## Scope

1. 全局搜索并记录精确调用图/Shader include/资产路径；确认 `AiluEngine_Source(6).zip` 与当前仓库差异。
2. 明确 4 种测试情形：无 Surfel Component；有 Component、功能 disabled；有 Component 且 GI on；有 Component 且 Debug only。
3. 采集基线：GPU pass 列表、主要 Buffer 大小、Debug 磁盘/coverage/tile、DeferredGI 的开关前后截图，是否已有 GI 偏差。
4. 审核自动化命令 `render.surfel_spawn_once` 行为与返回错误格式，准备后续 fixture 指令。

## Non-goals

不改 Surfel、Shader、Renderer 的运行语义；不删文件；不生成默认值与旧资产不兼容的序列化。

## Architecture Constraints

- 不将 Surfel 输出“全黑”和“无效”混同：记录 `_SurfelIrradianceTexture.a` 有效性以及 Deferred 的降级路径。
- 捕获显存时明确“估算 / 工具实测 / RDG transient peak”区别。
- 记录 ProbeCapture、Cubemap、DXR 不可用和多相机情形的正常现状；未来不需复制旧异常行为。

## Baseline

- 核心注册：`Renderer.cpp:119–122`、`Renderer.cpp:140`；对象 `SurfelGIFeature`。
- `SurfelGI.cpp`：`AddRenderPasses:671`、`RecordGather:966`、`PlacementPass:1076`、`LightingPass:1575`、`DebugPass:2025`。
- `CommonPasses.cpp:1072–1082,1156–1158`；`deferred_lighting.hlsl:244–272` 控制 GI 使用。
- `surfel_disk.hlsl` 的 procedural draw：16 个扇面三角，共 48 顶点/点。
- Debug 控件来自 `SurfelGIComponentEditor.cpp`；ECS `Component.h:657+`；Legacy 资产 `AssetDocument.h:996+`。

## Target Outcome

形成一个可复现的 baseline 报告，确定 M1 的 Debug fixture 最小契约，创建可回退的分支或 Git commit。

## Relevant Files

`Engine/Src/Render/Features/SurfelGI.cpp`、`Engine/Inc/Render/Features/SurfelGI.h`、`Engine/Src/Render/Features/CommonPasses.cpp`、`Engine/Res/Shaders/hlsl/deferred_lighting.hlsl`、`Editor/Src/Automation/AutomationCaptureService.cpp`、相关 Scene/Asset/Inspector 文件。

## Milestones

此文档仅对应 M0；后续见 `README.md` 里程碑表。

## Current Milestone

M0。

## Implementation Steps

1. `rg -n -i 'surfel|_surfel' Engine Editor` 导出 `surfel_refs_before.txt`；核对 `*.alasset` 与 include 路径，并保存 GPU kernel 名单。
2. 在开发机建立可复现测试场景：白色水平地板、竖直墙、两个几何体形成内角、可移动遮挡物。保留一个已有正常测试场景作为对照。相机/曝光/灯光固定。
3. 对同一帧/同一视角分别截取 `no component / enabled + no debug / enabled + debug`；记录 GPU pass 树中 `Surfel *` 的调用与费用，记录 buffer allocator。
4. 固定 Debug 预期：级联颜色、筛选、半透明、irradiance 颜色、sample-count、age、coverage 灰度、16px tile overlay 的可见效果。明确 `DebugOnly` 如何打开。
5. 记录旧场景 round-trip：打开并保存后，`SurfelGIComponent` 是否还在，`_base_cell_size` 等是否不被误清空。
6. 建分支/commit；更新 `progress.md` 的实际源码 revision 和截帧位置。

## Acceptance Criteria

- [x] 当前代码构建运行（若失败，要先报告 baseline failure，不进入 M1）。
- [x] 4 种情形至少各一张截图，Editor/运行时至少各一组；统计 `_SurfelIrradianceTexture` 的有效性区分。
- [x] 有对照的 RDG pass 列表/具体 GPU buffer 名称以及占用的工具截图或文本。
- [x] 旧场景能打开、保存并读回 Component；兼容字段有示例。
- [x] `progress.md` 已填写测试命令、结果和可复核证据。

## Progress

COMPLETED (2026-11-18).

## Decision Log

- 2026-11-18：在 `9f5143eb569015a1d5fdd2e682bc9b007f81a3a2` 创建本地分支锚点 `surfel-removal-baseline` 作为可回退基线，不改变当前工作分支。
- 2026-11-18：在 `F:\AiluEngine\AiluTestProj\Assets\Surfel\M0_Corner_Baseline.almap` 建立固定相机/灯光测试场景，并以 `02_RedFloor_WhiteWall.almap` 作为现有场景对照。

## Surprises & Discoveries

- `SurfelGI.cpp` 实际共有 40 个 compute kernel（`surfel_placement.hlsl` 30 个、`surfel_lighting.hlsl` 7 个、`surfel_visibility_bounds.hlsl` 2 个、`surfel_gather.hlsl` 1 个）+ 3 个 graphics shader；默认 `262144/64/5` 配置下常驻 GPUBuffer 配方总计 114.55 MiB（开启 `_two_bounce` 为 186.55 MiB），`50000/64/5` 场景配置为 50.61 MiB。
- `Surfel Visibility Gather` 的 write output #0 为 `counters` buffer，#1 为 `SurfelGI_VisibleIrradiance` 纹理；实测该 pass 在 `832x448` 分辨率下耗时高达 **113.16 ms**。
- `02_RedFloor_WhiteWall.almap` 经 `scene.save` round-trip 后所有 22 个旧字段完整保留，新增默认 `_two_bounce: false`。
- 当前仓库与计划草案高度一致，Windows DX12 环境可正常构建 `Editor` 与 `Surfel*` 测试目标并抓取截图/DDS/GPU timings。

## Validation

- 构建：`cmake --build --preset build-debug --target Editor SurfelTemporalSmoke SurfelSurfaceOwnersSmoke SurfelLightingChangesSmoke SurfelVisibilityGpuAcceptance` — PASS。
- CPU Smoke：`SurfelTemporalSmoke.exe` (`failures=0`)、`SurfelSurfaceOwnersSmoke.exe` (`600 actual ECS reuse cycles`)、`SurfelLightingChangesSmoke.exe` (PASS)。
- Runtime GPU Acceptance：`SurfelVisibilityGpuAcceptance.exe ... parallel on two` — 1231 frames, `InfoQueue available=1 errors=0`, `Surfel component compatibility/round-trip passed`。
- Editor + GameView + Pass 抓图（4 种情形 + Coverage/Irradiance Disk + `02_RedFloor_WhiteWall` 对照）与 `SurfelGI_VisibleIrradiance` DDS 像素分析全部完成，产物位于 `F:\AiluEngine\TestArtifacts\SurfelRemoval-M0\`（详见 `M0_Baseline_Report.md`）。

## Known Follow-ups

M1 的测试 fixture 设计应最小化，优先使用显式数据而非模拟真实 GBuffer 生成。

## Outcomes

M0 已完成并验收通过，完整基线报告见 `F:\AiluEngine\TestArtifacts\SurfelRemoval-M0\M0_Baseline_Report.md`。已具备进入 M1 的全部前提。

## Resume Protocol

复查 `README.md` + `progress.md`，仅执行本文件；未满足验收清单时不启动 M1。
