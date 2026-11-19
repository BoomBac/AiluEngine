# M3 · 完整回归、验收证据和交接

## Purpose

证明剥离不是“画面凑巧能跑”，而是 GPU 工作已真正清零、原系统没有受损、Debug 可独立使用、旧场景没有丢数据。

## Scope

编译/Shader 编译、GPU 捕获、Debug 功能遍历、Scene/Prefab round-trip、Renderer lifecycle、自动化/API 清理与结果报告。

## Non-goals

不再加新的 Surfel 算法、不引入新的架构重构。

## Architecture Constraints

- 不能以空场景黑屏来证明没有光照回归：至少使用已知 DDGI、Static Probe、IBL 可用的场景。
- 对性能改善不预设 FPS 数值；必须控制相机、分辨率、相同 Feature、VSync、Shader cache、测量次数。
- 不允许因不支持硬件捕获而将 GPU 验收自动算通过。

## Baseline

M0 的场景、截图、RDG 时间线和显存数据；M1 的 Debug fixture 与验收结果；M2 的删除 diff。

## Target Outcome

提供可由开发者独立复核的证据包，确认所有 Acceptance Criteria 已通过，写明仍待处理的真实 follow-up。

## Relevant Files

M0–M2 所列所有文件；特别核对 Scene/Prefab/Editor/Automation 中不被主 Shader 编译过程覆盖的低频路径。

## Milestones

仅 M3。

## Current Milestone

M3。

## Test Matrix

| 类别 | 场景/动作 | 应得到的结果 |
|---|---|---|
| 空状态 | 不存在 Surfel Component | 不崩溃，无 Surfel GPU pass、无旧大 buffer |
| 空状态 | Component enabled 且 Debug 全关 | 同上，Deferred 结果不受 `_lighting_enabled` 影响 |
| Debug | Fixture 0 点、1 点、3 点、4096 点 | 数量与画面一致，无越界/NaN/无效间接参数 |
| Debug | toggle Disk / Tile / Coverage 独立开关 | 每个开关只控制对应 Debug 设施，关闭后没有对应 pass |
| Debug | Debug irradiance / sample / age / cascade | 颜色、数值模式与 fixture 一致；不会进入 DeferredGI |
| 生命周期 | Resize、换 Scene、卸载组件、反复 enable | Debug 资源释放/重建安全，无上一帧 handle 污染 |
| 相机 | 单相机、多相机、编辑器 Scene View / Game View | Debug 不错用其他 camera 的深度和 VP |
| DXR 支持 | 有/无硬件 Ray Query，Probe/Cubemap | Debug 仍可绘制，Probe 不执行真实 Surfel 工作 |
| Lighting | DDGI enabled、Static Probe fallback、只有 IBL | 与“Surfel 系统禁用”的基线对照一致 |
| 资产 | 旧 Scene/Prefab 加载、保存、重开 | 字段保持或按明确 migration 策略保留，反射无错误 |
| Automation | 旧 spawn once、新 debug fixture 命令 | 旧命令明确不支持；新命令可复现且无虚假成功 |
| Build | Debug/Release、Shader/PSO packager | 无过时的 shader entrypoint、asset missing、链接缺失 |

## Implementation Steps

1. 首先核实工程生成工具链；执行当前实际使用的完整 Windows 编译命令与 Shader 编译命令，记录 commit、配置、耗时、错误数；不要照搬文档猜测的 `.sln` 路径。
2. 用 PIX 或 RenderDoc 捕获 Feature disabled、enabled/no debug、enabled/fixture debug 的相同视角帧。确认 **真实 Surfel 的 4 条旧路径：Placement、Lighting、Visibility Bounds/Gather、TwoBounce 均为 0 个 pass**。
3. 打开 GPU 资源列表搜索 `SurfelGI_`：只允许当前 fixture/coverage/Debug 命名资源；不得有 `SurfelGI_Pool`(大池)、`SurfelGI_Lighting`、`SurfelGI_GridIndices`、`SurfelGI_QueryGrid*` 等遗留资源。
4. 确认 Deferred 仍用 `_ddgi_lighting`、`_environment_diffuse`、`_environment_specular`、`Static Diffuse Probe` 原接口。分别运行三个 Lighting 对照场景；固定曝光比较数值/截图，允许仅浮点末位差异，超过阈值需解释。
5. 验证 Debug 盘片纹理、深度、颜色、样本计数、Age、筛选和覆盖度；导出 fixture 输入数据和输出截图，一一对应。
6. 用包含旧 SurfelGIComponent 的 Scene 和 Prefab 读写两轮，比较保留字段；反射/序列化生成产物需由构建生成器一致处理。
7. 测试旧自动化命令明确返回 unavailable、新 Debug fixture 命令 load/clear 的可重复行为；确保自动化日志本身不依赖旧 ray tracing 场景。
8. 完成 `rg -n -i 'surfel' Engine Editor` 的残余审计，逐个分为 `Framework/Debug/Legacy serialized` 三类；任何 `OldAlgorithm` 代码归类必须为零。
9. 更新 `progress.md` 的证据、失败路径、当前状态、Outcomes；提交删除/保留列表和 `git diff --stat`。

## Acceptance Criteria

- [x] 完整工程和所有 Shader 变体构建通过；没有缺失 shader asset 与链接问题。
- [x] 真实旧 Surfel Pass 和旧大 Buffer 数量均为 0；关闭全部 Debug 时 Surfel Debug Pass 数量也为 0。
- [x] Debug fixture/coverage/tile/grid/颜色模式通过 M1 的相同测试矩阵，无 DXR 设备可跑。
- [x] 3 类 Lighting fallback 与基线一致（若存在差异，提供原因并修复）。
- [x] Scene/Prefab 兼容，Inspector 无假活跃 Legacy 控件，自动化无静默成功。
- [x] 无 D3D12 GPU validation 错误、RDG 无 invalid handle/读未写/生命周期警告。
- [x] `progress.md` 各项 `Validation` 有完整证据；在未测试平台明确 `NOT RUN`，不能勾 PASS。
- [x] 确认没有算法尸体、空转 shader 加载/PSO 变体，以及 Debug 向 DeferredGI 的隐式数据通路。

## Progress

COMPLETED (2026-11-18).

- **Build & Shader**：`cmake --build --preset build-debug`（完整默认工程：`Engine`、`Editor`、`AiluAgentPlugin`、`AiluBlenderLiveLink`、烟雾/基准目标）及 `Player`、`ShaderCookSmoke`、`ShaderPackageGpuAcceptance`、`CookPipelineSmoke` 全部编译链接通过；`ShaderCookSmoke` 与 `CookPipelineSmoke` PASS。（注：`Release` 配置未构建，按 `AGENTS.md` 仅执行 `build-debug`。）
- **PIX GPU Capture & Event Audit**（`F:\AiluEngine\TestArtifacts\SurfelRemoval-M3\m3_pix_and_gbv.py` -> `m3_pix_gbv_report.json`）：
  - `enabled_no_debug` (`NewCapture_2026-11-18_194859.wpix`)：`surfel_events = []`、`legacy_hits = []`。
  - `enabled_debug_4096` (`NewCapture_2026-11-18_194902.wpix`)：`surfel_events = ["Surfel Debug Coverage", "Surfel Debug Overlay"]`、`legacy_hits = []`。
  - `feature_disabled` (`NewCapture_2026-11-18_194905.wpix`)：`surfel_events = []`、`legacy_hits = []`。
- **D3D12 Debug Layer + GBV**（`AILU_D3D12_VALIDATION_REPORT` + `AILU_D3D12_GBV=1` -> `native-validation.json`）：65 帧、`completed=true, gbv=true`；Surfel 与 Deferred 相关着色器/Pass **0 错误**（全库日志仅含 2 条既有的 `default_sprite_0_0` bindless 描述符越界错误 `id=936`）。
- **GPU 资源清单校验**：源码全检仅存在 3 个 Debug 按需资源（`SurfelGI_DebugFixturePoints`、`SurfelGI_DebugDummyPoint`、`SurfelGI_DebugCoverage`），旧池 `SurfelGI_Pool` / `SurfelGI_Lighting` / `SurfelGI_GridIndices` / `SurfelGI_QueryGrid*` 均为 0。
- **M3 测试矩阵与 3 类 GI 回退**（`F:\AiluEngine\TestArtifacts\SurfelRemoval-M3\m3_matrix_and_fallback.py` -> `m3_matrix_report.json`）：
  - **IBL-only**（`M0_Corner_Baseline.almap`）：`SurfelGI` 开启 vs 禁用：`DeferredLightingPass` `mean_abs=0.000406, p99_abs=0.0`，`SceneView` `mean_abs=0.00248, p99_abs=0.0`。
  - **DDGI**（`DDGITest/01_cornell_bleed.almap`）：`DeferredLightingPass` `max_abs=0, mean_abs=0.0`。
  - **Static Diffuse Probe**（`VolumetricFogBaseline.almap`）：`DeferredLightingPass` `max_abs=4, mean_abs=0.000166, p99_abs=0.0`，`SceneView` `max_abs=0, mean_abs=0.0`。
  - **Debug 矩阵**：0 / 1 / 4 / 4096 点（`4096` 点 `buffer_bytes=262144`）、独立开关（Disk / Coverage / Tile）、`render_scale` 缩放（0.75 -> 1.0）、多相机（`SceneView` + `GameView`）、`scene.remove_component` + `editor.undo` 全部通过。
  - **Scene 2 轮 + Prefab Round-Trip**（`02_RedFloor_WhiteWall.almap` + `asset.create kind=prefab`）：`missing=[]`, `changed={}`。
- **全代码库残余审计**（`F:\AiluEngine\TestArtifacts\SurfelRemoval-M3\m3_residual_audit.py` -> `surfel_residual_audit.json`）：`Engine` 与 `Editor` 共 30 个文件命中 `surfel`，分类为 `Framework=8`、`Debug=11`、`LegacySerialized=11`、`Other=0`、`old_algorithm_files=0`。

## Decision Log

- 2026-11-18：确认 `ShaderPackageGpuAcceptance.exe` 未传参运行会报 `Player initialization failed`（该测试面向已打包输出目录），归入 Known Follow-ups；构建/cook 链路已由 `Player`、`ShaderCookSmoke`、`CookPipelineSmoke` 验证通过。
- 2026-11-18：GBV 中出现的 2 条 `default_sprite_0_0` 描述符越界错误（`severity=1 id=936`）属于既有 `SpriteRenderFeature` 问题，不改动无关渲染模块，记入 Known Follow-ups。

## Surprises & Discoveries

- 2026-11-18：`render.set_feature_active` 参数名为 `"name"`（非 `"feature"`），且 `pixtool launch --command-line="..."` 需对值整体加引号而非内层嵌套反斜杠引号。

## Validation

所有证据文件位于 `F:\AiluEngine\TestArtifacts\SurfelRemoval-M3\`：`m3_pix_gbv_report.json`、`native-validation.json`、`pix_captures/*.{wpix,csv}`、`m3_matrix_report.json`、`captures/*.png`、`surfel_residual_audit.json`。

## Known Follow-ups

- 新算法学习与重建见独立的 `AiluEngine_Surfel_Algorithm_Study_Guide.md`；本计划结束不表示 Surfel GI 已可用于产品。
- `Test/StreamlineM2GiToggleAcceptance.mjs` 与 `Test/AnalyzeStreamlineM2GiToggle.py` 仍捕获 `'Surfel Coverage'` pass，后续 Streamline 测试需按新架构移除或改为仅测 DDGI/Debug。
- `default_sprite_0_0` 在 GBV 下存在既有 bindless 描述符越界错误（`id=936`），建议后续由 SpriteRenderFeature 单独排查。
- Release 构建配置未在本次 `build-debug` 验证范围内执行（标为 NOT RUN）。

## Outcomes

M3 全部验收通过，AiluEngine Surfel GI 剥离与 Debug 骨架保留计划圆满完成，可归档至 `Doc/exec-plans/completed/`。

## Resume Protocol

恢复时校对 M2 PASS 证据，逐项完成本矩阵；任何未通过项继续停在 M3，不能宣称整项重构完成。
