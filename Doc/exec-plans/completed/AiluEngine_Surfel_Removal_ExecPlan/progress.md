# Progress · Surfel Removal

## Current Milestone

**COMPLETED (M0–M3 全部验收通过)** — 已归档至 `Doc/exec-plans/completed/AiluEngine_Surfel_Removal_ExecPlan/`。

## Progress

- [x] M0：采集源码与渲染基线，记录关键变量、输出、截图、RDG 和显存（基线锚点 `surfel-removal-baseline` @ `9f5143eb`）。
- [x] M1：独立 Surfel Debug fixture/渲染/coverage/tile grid。
- [x] M2：移除真实 Surfel 算法、去除 Deferred GI 接入。
- [x] M3：彻底回归、资产兼容、性能与自动化验收。

## Decision Log

- 2026-11-18：设计决定：先分离 Debug，再删除算法；`SurfelGIComponent` 保留旧场景字段，Legacy 不再驱动真实算法。
- 2026-11-18：设计决定：Debug fixture 永不影响 DeferredLighting；没有 fixture 时不创建大缓冲。
- 2026-11-18：设计决定：源文件基线为 `AiluEngine_Source(6).zip`；不是正在运行的工作副本。
- 2026-11-18：M0 实施决定：在 `9f5143eb` 建立 `surfel-removal-baseline` 分支锚点；在 `F:\AiluEngine\AiluTestProj\Assets\Surfel\M0_Corner_Baseline.almap` 建立固定相机/灯光基准场景，全部抓帧与报告存入 `F:\AiluEngine\TestArtifacts\SurfelRemoval-M0\`。
- 2026-11-18：M2 实施决定：彻底删除 `SurfelPlacementPass`/`SurfelLightingPass`/`ESurfelExecutionMode`/`SurfelLightingStats`、旧 `.hlsl/.alasset`（含 `surfel_disk` 与 `surfel_common.hlsli`）及 7 个旧 `Test/Surfel*` 目标；`DeferredLightingPass` 改为直接由 `DDGI -> StaticDiffuseProbe -> IBL` 回退。

## Surprises & Discoveries

- 基线已知：Debug disk 仍依赖 `_surfel_pool/_surfel_lighting/_draw_args`；coverage 依赖 placement shader，不可直接全删。
- 基线已知：Deferred Lighting 通过 `CommonPasses.cpp::RecordGather` 决定是否使用 Surfel；必须处理 HLSL 与 C++ 两端。
- 已确认（2026-11-18）：本机 Windows + DX12 环境可完整构建并运行 `Editor.exe` 与 `Surfel*` 测试目标；`SurfelGI.cpp` 含 40 个 compute kernel，默认 `262144/64/5` 配置常驻 GPUBuffer 114.55 MiB（two-bounce 186.55 MiB），`Surfel Visibility Gather` 实测单帧 GPU 耗时 113.16 ms。
- 已确认（2026-11-18）：`SurfelGI_VisibleIrradiance`（832×448 RGBA16F）在 `case3_gi_on` 中 84.1411% 像素 `alpha > 0`（有效几何），15.8589% 像素 `alpha == 0` 且 RGB=0（天空回退）。

## Validation

| 检查 | 状态 | 证据 / 说明 |
|---|---|---|
| 基线构建 | PASS | `cmake --build --preset build-debug --target Editor` + 3 CPU smoke + `SurfelVisibilityGpuAcceptance` 均成功 |
| 基线捕获（Surfel On/Off） | PASS | `F:\AiluEngine\TestArtifacts\SurfelRemoval-M0\M0_Baseline_Report.md`；4 情形 SceneView + GameView + Deferred + `SurfelGI_VisibleIrradiance` DDS/PNG + 1231 帧 `SurfelVisibilityGpuAcceptance` (`InfoQueue errors=0`) |
| 旧场景 round-trip（M0 基准） | PASS | `02_RedFloor_WhiteWall.almap` 经 `scene.save` 保留全部 22 个旧字段（`_base_cell_size=0.125`, `_lighting_hysteresis=0.8899`, `_max_surfel_count=50000`） |
| Debug fixture 独立性 | PASS | `F:\AiluEngine\TestArtifacts\SurfelRemoval-M1\m1_verify_report.json`；all-off `Surfel` pass=0 / `fixture_buffer_bytes=0`，5 类 Debug 视图 + coverage（`empty=0`, `single=186`, `opposite=0`, `wall=0`, `two=188/sum 4776369`, `sky_diff=1`）+ 16px tile + GameView + LegacyGI 基线回归全通过 |
| Surfel pass 为零 | PASS | `F:\AiluEngine\TestArtifacts\SurfelRemoval-M3\m3_pix_gbv_report.json`；PIX 抓帧 `enabled_no_debug` (`NewCapture_2026-11-18_194859.wpix`) 与 `feature_disabled` (`NewCapture_2026-11-18_194905.wpix`) 均 0 Surfel GPU 事件；`enabled_debug_4096` 仅含 `Surfel Debug Coverage` 与 `Surfel Debug Overlay` |
| 显存资源无旧大池 | PASS | 源码全检仅含 3 个按需 Debug 资源（`SurfelGI_DebugFixturePoints`、`SurfelGI_DebugDummyPoint`、`SurfelGI_DebugCoverage`），4096 点 fixture 上限 `262144` B，关闭/清空后 `0` B |
| Legacy 场景与 Prefab round-trip | PASS | `F:\AiluEngine\TestArtifacts\SurfelRemoval-M3\m3_matrix_report.json`；`02_RedFloor_WhiteWall.almap` 2 轮 `scene.save` 与 `asset.create kind=prefab` 均 `missing=[]`, `changed={}` |
| 3 类 GI 回退（IBL / DDGI / Static Probe） | PASS | `SurfelGI` 开启 vs 禁用 `DeferredLightingPass` 对比：`IBL mean_abs=0.000406`、`DDGI max_abs=0`、`StaticProbe mean_abs=0.000166` |
| D3D12 GBV 与残余审计 | PASS（Surfel/Deferred 0 错误） | `native-validation.json`（65 帧，`gbv=true`，仅 2 条既有 `default_sprite_0_0` 错误）；`surfel_residual_audit.json`：`Framework=8, Debug=11, LegacySerialized=11, OldAlgorithm=0` |
| Release 构建配置 | NOT RUN | 按仓库规则默认仅执行 `cmake --build --preset build-debug` |

## Blockers

- 无（Windows + DX12 实机构建与自动化抓帧验证正常）。

## Next Step

ExecPlan 已全部验收完成并归档；后续如重启 Surfel GI 算法研发，参考独立的 `AiluEngine_Surfel_Algorithm_Study_Guide.md`。

## Outcomes

M0–M3 全部验收通过：生产 Surfel GI 算法、40 个 kernel 与百兆级常驻大池已彻底剥离；`SurfelGIFeature` 与独立 Debug 骨架（0–4096 点 fixture、Disk、Coverage、16px Tile Grid、Inspector、自动化命令）、3 类 GI 回退路径、Scene/Prefab 兼容、PIX/GBV 与残余审计均通过实机验证。

## Resume Protocol

恢复时只读取 `README.md`、本文件和当前 M 文件；对上一阶段 PASS 证据复核后再执行。所有执行日志和失败测试追加此处，而不是覆盖历史。
