# M2 · 彻底移除既有 Surfel 算法实现

## Purpose

在 M1 独立 Debug 已验收的基础上，将 AiluEngine Surfel 还原为“Feature/Component/Debug 钩子 + 空 GI”状态。**重点不是注释算法或只是关闭开关，而是删掉复杂实现和资源生命周期。**

## Scope

删除旧 placement / spatial index / migration / owner tracking / lighting scheduling / ray tracing / two-bounce / gather / visibility / query。保持 Renderer 可创建 `SurfelGIFeature`；保留 Scene/Prefab/Inspector/自动化框架；保留 M1 的 Debug。

## Non-goals

不重新实现 GI，不替换成 SS GI/DDGI，不改其它渲染 Feature，不删除所有 `SurfelGIComponent` 历史字段。

## Architecture Constraints

- Feature 不能在 `AddRenderPasses()` 中执行旧的 `EnsureGpuResources()` 资源分配，不建立 `SceneRayTracingProxy`，不加载旧 compute shader。
- 不保留编译但不 enqueue 的旧 shader 算法；未来从学习手册重建，不从注释尸体中恢复。
- `DeferredLighting` 不可见 Debug fixture。用户启用 `_lighting_enabled` 也不改变实际 scene lighting，必须在 UI 写明 `Not Implemented`。
- 不允许 `RGHandle` 指向已释放的旧 coverage 或 irradiance；新 Debug coverage 使用自身独立 handle。
- Scene serializer/反序列化和 Prefab Diff 的历史字段仍能 round-trip。

## Baseline

- `SurfelGI.cpp` 主要入口：`RecordGather:966`、`Placement::OnRecordRenderGraph:1076`、`Lighting::OnRecordRenderGraph:1575`、`Debug::OnRecordRenderGraph:2025`。
- Shader 删除候选：`Compute/surfel_placement`、`Compute/surfel_gather`、`Compute/surfel_visibility_bounds`、`ray_trace/surfel_lighting`、`surfel_query.hlsli`、`surfel_visibility.hlsli`、`surfel_visibility_bounds.hlsli`。
- 生产依赖：`SurfelLightingChanges.cpp`、`SurfelSurfaceOwners.cpp`、`SurfelTemporalState.h`。
- 外围依赖：`Renderer.cpp`、`Renderer.h`、`CommonPasses.cpp/.h`、`RenderingData.h`、`deferred_lighting.hlsl`、`Component.h`、`AssetDocument.h`、Prefab/AssetHandlers/Inspector、`AutomationCaptureService.cpp`。

## Target Outcome

仍注册一个 `SurfelGIFeature`，但只在 Debug 开关/fixture 需要时 enqueue `SurfelDebugPass`；正常 scene GI 与 Surfel 彻底解耦。旧 Shader 和其变体不再参与构建、热重载与 PSO 生成。

## Relevant Files

见 `README.md` 处置表，M2 只动真实算法及其外围引用；M1 的 Debug shader/material 和 fixture 不可删除。

## Milestones

本文件是 M2，禁止跳过 M1。

## Current Milestone

M2。

## Implementation Steps

### 1. 清理 Feature 的生产状态

- 将 `SurfelGIFeature` 定位为 **Debug host / future extension point**，继续继承 RenderFeature、保留 `AddRenderPasses()`、ECS 设置查询及必要的 Debug pass、必要的 Debug 材质和资源状态。
- 保留 `SurfelPlacementPass` / `SurfelLightingPass` 的空类型仅当与未来架构接口直接有关；若无用途，则移除这两类，避免留下两套虚假的执行路径。建议移除，未来重建时再引入。
- 删除 `RecordGather`、`RecordVisibilityBounds`、`RecordRayTracingUpdates`、`EnsureCandidateResources`、`SetComputeParameters`、`SyncSurfaceOwners`、`EnsureGpuResources` 的生产版以及相关内存成员；M1 的 `DebugSource::UploadIfDirty` 作为新独立逻辑保留。
- 删掉 `SurfelLightingStats` 的伪实时 readback 入口；如 Editor 希望保留 Debug 统计，定义真正的 `SurfelDebugStats`（fixture_count、rendered_count、coverage_elapsed）并显式标注非生产 GI。

### 2. 删除 Shader 算法与冗余库

逐一删除（每删一组就搜索依赖）：

```text
Engine/Res/Shaders/hlsl/Compute/surfel_placement.hlsl
Engine/Res/Shaders/hlsl/Compute/surfel_placement.alasset
Engine/Res/Shaders/hlsl/Compute/surfel_gather.hlsl
Engine/Res/Shaders/hlsl/Compute/surfel_gather.alasset
Engine/Res/Shaders/hlsl/Compute/surfel_visibility_bounds.hlsl
Engine/Res/Shaders/hlsl/Compute/surfel_visibility_bounds.alasset
Engine/Res/Shaders/hlsl/ray_trace/surfel_lighting.hlsl
Engine/Res/Shaders/hlsl/ray_trace/surfel_lighting.alasset
Engine/Res/Shaders/hlsl/surfel_query.hlsli
Engine/Res/Shaders/hlsl/surfel_visibility.hlsli
Engine/Res/Shaders/hlsl/surfel_visibility_bounds.hlsli
```

- `surfel_common.hlsli` 由 M1 提前拆除生产依赖；仅留 Debug ABI，或在新的 `surfel_debug_common.hlsli` 里重新声明必要结构；若不再使用则删除。
- 删除 `SurfelLightingChanges.{h,cpp}`、`SurfelSurfaceOwners.{h,cpp}`、`SurfelTemporalState.h` 前确认只被旧算法引用；不可误删其它系统可能使用的共用 `SceneRayTracingProxy`、`ray_query.hlsli`、`gi_ray_lighting.hlsli`。
- 删除 shader 资产时检查打包规则、资源导入缓存及生成的 shader manifest；不要留下启动时查找不存在 shader 的错误日志。

### 3. 清理 Deferred Lighting 两端（原功能回退）

`CommonPasses.cpp/.h`：

- 移除 `SetSurfelGI`、`_surfel_gi` 指针、`friend DeferredLightingPass` 的 Surfel 私有访问、`kSurfelQueryEnabledPropertyId`。
- 移除对 `_surfel_gi->RecordGather` 的调用、对 RG handle 的读和 `_SurfelIrradianceTexture` 的常规绑定；旧非 RG `Execute()` 路径上的 `SetInt(...,0)` / black texture 也可随 shader 接口完全删除。
- 保留所有 DDGI、Static Probe、环境 LUT 绑定以及 RT 的原始数据依赖。严格按现有代码检查控制流，不得让 DDGI 停止工作。

`deferred_lighting.hlsl`：

- 移除仅用于 Surfel 的 `#include "surfel_common.hlsli"`、`_SurfelQueryEnabled`、`_SurfelIrradianceTexture`、`SampleSurfelIrradiance(float2 uv,...)` 和 `has_surfel_irradiance` 逻辑。
- 原优先级为 `if (DDGI) -> else Surfel -> else StaticProbe`。新逻辑应为 `if (DDGI) -> else StaticProbe`。`has_diffuse_gi` 条件改为 `has_ddgi_irradiance || has_static_probe_irradiance`，环境光/Direct Lighting 的兼容行为保持。
- 两条代码路径做 shader 编译与直观画面对照；没有真实 GI 时不能因“有 Surfel Component”而强行将值设为 0。

示例控制流（**非完整 HLSL 实现**）：

```hlsl
float3 diffuse_irradiance = 0.0f.xxx;
bool has_diffuse_gi = SampleDDGIIrradiance(world_pos, normal, diffuse_irradiance);
#if defined(STATIC_DIFFUSE_PROBE_GPU)
if (!has_diffuse_gi) has_diffuse_gi = SampleStaticDiffuseProbeIrradiance(world_pos, normal, diffuse_irradiance);
#endif
// 后续 EvaluatePBR / Environment 与 baseline 保持一致。
```

### 4. Renderer / RenderingData / ECS / Editor

- `Renderer.cpp` 保留 `_owned_features.push_back(SurfelGIFeature)`、`_features.push_back(_surfel_gi)`。删去 `_lighting_pass->SetSurfelGI(...)`；`Renderer.h::_surfel_gi` 可保留为 Feature 指针或改为局部只经 `_features` 引用，但不为 Debug 之外创建特殊通路。
- `RenderingData.h::_surfel_coverage`：若 M1 Debug coverage 仍通过这个全局 handle，保留且每帧 reset；更理想由 `SurfelDebugPass` 内部只持有当前 view 的 handle，慎防跨相机复用。
- `SurfelGIComponent` 与 `SceneSurfelGIComponentDocument` 原字段不删除，继续按原 `EntitySerializer.cpp`、`PrefabSystem.cpp`、`AssetHandlers.cpp` 读写。运行时算法设置在 Inspector 标明 `Legacy / No effect`，不误导。
- `SurfelGIComponentEditor.cpp` 的 `Spawn Once` button 若存在必须改为 M1 fixture 操作，且 UI 文本准确（不要仍叫真实 Surfel Spawn）。`ComponentInspectorFields.cpp` 同理分离 Debug 与算法字段。
- 生成式反射/资产绑定文件通过项目生成流程再生；只在明确知道生成器的情况下更改原始 AST / APROPERTY，禁止手工反射删属性。

### 5. 自动化命令

- 旧命令 `render.surfel_spawn_once` 不允许返回“已成功触发真实 Surfel 放置”。可选策略 A：注册但返回明确的 `unsupported / feature_removed`；策略 B：完全移除（需审计测试脚本）。**优先 A，避免旧脚本假阳性**。
- 提供 Debug fixture 的正式命令（例如 `render.surfel_debug_load_fixture` 和 `render.surfel_debug_clear_fixture`），并在命令帮助中写明“只供调试，不产生 GI”。

### 6. 死代码与构建清理

- `rg -n 'Surfel(Placement|Lighting|Migration|Gather|Query|Visibility)|surfel_(placement|gather|lighting|visibility)' Engine Editor` 检查残余。
- 核对 Shader PSO 变体注册列表中不再有 `AL_SURFEL_TWO_BOUNCE`、`AL_RAY_QUERY_DXR_INLINE` 的 Surfel 特化；全局共享宏不能因同名而粗暴删除。
- 清理不再引用的 static constantes/向量、readback 和 stats；核对资源 import 不存在无写入的虚假依赖。

## Acceptance Criteria

- [x] `SurfelGI.cpp` 只保留 Feature 生命周期、设置同步及 Debug；**不存在**原算法核函数派发/生成池、RT 代理、Query Grid、Schedule、Two Bounce 状态。
- [x] 上表旧 Shader assets 和相应实现被删除；构建/热加载/PSO 日志中无对应 kernel 或 missing asset error。
- [x] `DeferredLighting` 不访问 `_SurfelIrradianceTexture`，DDGI 和 Static Probe/IBL 回退路径在 HLSL/C++ 都完整。
- [x] `SurfelGIComponent` 旧资产可加载；legacy 参数显示为 inactive（或仅序列化但不在 UI 中冒充有效设置）。
- [x] `Surfel` GI enabled/disabled 切换**不会创建旧容量的 Buffer 或发射任何 `Surfel Lighting / Surfel Grid / Surfel Gather` Pass**。
- [x] M1 的 Disk、Coverage、Tile Grid 及 Debug Fixture 全部仍通过，不依赖 DXR。
- [x] 禁用 Debug 时，没有 Surfel 专属 Texture/Buffer 分配及 GPU pass（Feature 对象的普通 CPU 存储除外）。
- [x] 旧 `render.surfel_spawn_once` 不出现“静默成功”；新 fixture 命令能生成/清空点数据。

## Progress

COMPLETED (2026-11-18).

- 重写 `Engine/Inc/Render/Features/SurfelGI.h` 与 `Engine/Src/Render/Features/SurfelGI.cpp`（2214 行 -> ~240 行）：移除 `SurfelPlacementPass`、`SurfelLightingPass`、`ESurfelExecutionMode`、`SurfelLightingStats`、`SurfelData`/`SurfelLightingData`/`SurfelSecondLightingData`/`SurfelCandidate`/`SurfelHitCandidate`、`SceneRayTracingProxy` 及全部 40 个生产 kernel 与常驻池；新增只读调试统计 `SurfelDebugStats`（`DebugStats()`）。
- 删除 `SurfelLightingChanges.{h,cpp}`、`SurfelSurfaceOwners.{h,cpp}`、`SurfelTemporalState.h`。
- 删除旧 Shader 资产：`Compute/surfel_placement.{hlsl,alasset}`、`Compute/surfel_gather.{hlsl,alasset}`、`Compute/surfel_visibility_bounds.{hlsl,alasset}`、`ray_trace/surfel_lighting.{hlsl,alasset}`、`surfel_query.hlsli`、`surfel_visibility.hlsli`、`surfel_visibility_bounds.hlsli`、`surfel_common.hlsli`、`surfel_disk.{hlsl,alasset}`。
- 清理 Deferred Lighting：`CommonPasses.{h,cpp}` 移除 `SetSurfelGI`、`_surfel_gi`、`_SurfelQueryEnabled`、`_SurfelIrradianceTexture` 与 `RecordGather`；`deferred_lighting.hlsl` 改为 `DDGI -> StaticDiffuseProbe -> IBL`；`Renderer.cpp` 移除 `SetSurfelGI` 及 `RenderingData::_rg_handles._surfel_coverage`。
- 更新 Editor & Automation：`SurfelGIComponentEditor.cpp` 移除 Execution Mode 下拉，显示 `GI Status: Not Implemented (GI Removed)` 与 `Lighting (Not Implemented)`；`ComponentInspectorFields.cpp` 移除 `Spawn Once` 并标注 `[Legacy / No Effect]`；`AutomationCaptureService.cpp` 使 `render.surfel_spawn_once` 与 `mode=legacy_gi` 返回 `feature_removed`，新增 `render.surfel_debug_clear_fixture` 并标注无 GI。
- 清理已失效旧测试目标：`Test/CMakeLists.txt` 移除 7 个旧 `Surfel*` 目标并删除对应 `.cpp`/`.py` 文件；同步更新 `Doc/architecture/rendering.md`。

## Decision Log

- 2026-11-18：同时删除已被 M1 `surfel_debug_disk` / `surfel_debug_common.hlsli` 完全取代的 `surfel_disk.{hlsl,alasset}` 与 `surfel_common.hlsli`，使仓库不再保留对生产 `SurfelData`/`SurfelLightingData` ABI 的任何 shader 引用。
- 2026-11-18：移除 `RenderingData::_rg_handles._surfel_coverage`，因 M1 `SurfelDebugPass` 已改用 pass-local `coverage_handle_ptr`。
- 2026-11-18：保留 `DeferredGeometryPass` 写出的 `_SurfacePrimitiveIdentity`（R32_UINT），避免改动 GBuffer material shader 的 SV_TARGET4 输出与 PSO RTV 状态。
- 2026-11-18：移除 `Test/CMakeLists.txt` 中 7 个已删除算法目标（`SurfelTemporalSmoke`、`SurfelSurfaceOwnersSmoke`、`SurfelLightingChangesSmoke`、`SurfelSurfaceGpuAcceptance`、`SurfelLightingGpuAcceptance`、`SurfelCoverageGpuAcceptance`、`SurfelVisibilityGpuAcceptance`）；`Test/StreamlineM2GiToggleAcceptance.mjs` 与 `Test/AnalyzeStreamlineM2GiToggle.py` 暂未改动（留待 M3/Streamline 协同评估）。

## Surprises & Discoveries

- 2026-11-18：`Profiler::GetPassGPUTime()` 在同一 Editor 进程内保留历史运行过的 pass 键值，因此在启用后再关闭 `SurfelDebugPass` 的同一进程里 `render.gpu_timings` 仍保留 `Surfel Debug Overlay` / `Surfel Debug Coverage` 历史键；但在未开启过 Debug 的新鲜进程（`M0_Corner_Baseline` 开启前、`00_Empty`、`01_cornell_bleed`）中，Surfel 相关 pass 键为 `[]`。
- 2026-11-18：`F:\AiluEngine\AiluTestProj` 仅含 `empty.json`（缺少 `.ailuproject`），验证脚本在 `try/finally` 中临时复制为 `empty.ailuproject` 并在退出后清理。

## Validation

- `git grep -n -E "(Surfel(Placement|Lighting|Migration|Gather|Query|Visibility)|surfel_(placement|gather|lighting|visibility)|AL_SURFEL_TWO_BOUNCE|ESurfelExecutionMode)" -- Engine Editor Player Test CMakeLists.txt`：Engine/Editor/Player/CMakeLists 0 残余（仅剩 `Test/StreamlineM2GiToggleAcceptance.mjs` 与 `Test/AnalyzeStreamlineM2GiToggle.py` 外部测试脚本引用的 `'Surfel Coverage'`）。
- `cmake --build --preset build-debug --target Editor InspectorMultiEditSmoke AssetMigrationSmoke ShaderDependencyPathSmoke Test`：全部编译链接通过；`AiluHeadTool` 自动更新 `RenderingData.gen.{h,cpp}`。
- `InspectorMultiEditSmoke.exe`：`PASS coverage: 25 registered components, 198 field undo/redo checks`（含 `SurfelGIComponent`）。
- `ShaderDependencyPathSmoke.exe`：`ShaderDependencyPathSmoke: PASS`。
- `py F:\AiluEngine\TestArtifacts\SurfelRemoval-M2\m2_verify.py` -> `F:\AiluEngine\TestArtifacts\SurfelRemoval-M2\m2_verify_report.json`（9/9 断言通过）：
  - `render.surfel_spawn_once` 与 `mode=legacy_gi` 均返回 `success=false, code="feature_removed"`；
  - `M0_Corner_Baseline.almap` 开启 `_enabled=true, _lighting_enabled=true` 且 Debug 关闭时：`timings_gi_on_debug_off_surfel_keys=[]`、`fixture_buffer_bytes=0`，切换 `_enabled` 仍无任何 Surfel/RayTrace pass；
  - `DeferredLightingPass` 在有无 Debug fixture 下 `mean_abs=0.000411`（仅 TAA subpixel edge 差异，无 fixture 渗入）；
  - M1 Debug 视图（Cascade 半透明 `max_diff=153`、Irradiance 不透明 `max_diff=139`、Coverage 单盘 `floor_max=186`、16px Tile Grid `max_diff=180`）均正常绘制；`render.surfel_debug_clear_fixture` 后 `point_count=0, buffer_bytes=0`，关闭 Debug 后与初始画面 `max_abs=1, mean_abs=0.00237`；
  - `00_Empty.almap`（无 Component）`Surfel` pass 为 `[]`；
  - `DDGITest/01_cornell_bleed.almap` 仅运行 7 个 `DDGI Probe *` pass，`DeferredLightingPass` `max=25, mean_rgb=[0.039, 2.804, 0.039]`，DDGI 正常；
  - `02_RedFloor_WhiteWall.almap` 经 `scene.save` round-trip：`missing_keys=[]`, `changed_keys={}`；
  - `FileAppender_log.txt`：`log_surfel_errors=[]`, `log_rg_warnings=[]`, `log_d3d_errors=[]`。

## Known Follow-ups

M3 完成全场景、自动化和 RenderGraph 复查，并确认 `StreamlineM2GiToggleAcceptance.mjs` 是否需要同步去除对旧 `'Surfel Coverage'` pass 的依赖。

## Outcomes

M2 验收全部通过：`44 files changed, 595 insertions(+), 8622 deletions(-)`（含 ExecPlan/Architecture 与 M1 工作区变更统计基准），生产 Surfel 算法与大缓冲已彻底移除，Debug 骨架与 GI 回退路径完整可用。

## Resume Protocol

只有 M1 Debug fixture 全部通过才能开始；出现 Regression 先回滚当前变更，不允许带失败进入 M3。
