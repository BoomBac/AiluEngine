# M1 · 独立 Debug 骨架（重点里程碑，必须先通过）

## Purpose

让 Debug 完全不依赖旧 Surfels 的生成、网格、光照、可见性和 DXR，从而为 M2 安全删除复杂实现扫清障碍。M1 完成后，**Debug 功能必须实际可用**，且可以在不开真实 Surfel GI 时观察固定点集。

## Scope

保留并独立实现 `SurfelDebugPass`、Debug 磁盘、Coverage 灰度、16px tile grid、样本数/年龄/irradiance 展示、按级联颜色。建立 **fixture 注入层**，支持确定性状态和动态上传；M1 暂时不移除旧实现（可同时存在但运行模式隔离）。

## Non-goals

不让 fixture 参与真实 GI；不复刻 placement 生成、邻居检索和真实 coverage；不实现真实 ray hit candidate。

## Architecture Constraints

- **Debug 显示输入**与**GI 计算输出**分离。不要在 DeferredLighting 读取 Debug buffer。
- CPU fixture 可在不支持 DXR/Ray Query 的设备上生成且完全确定性；不依赖 `_scene_rt_proxy`。
- 默认 fixture 为空、GPU 不分配超过 Debug 小容量；显式 `LoadFixture` 才有点。推荐最大 4,096，实际可配。
- Debug 颜色/年龄语义明确标记 `Fixture`；原生产数据不应“误装成”真实亮度。
- 保留旧 `SurfelData` 的 96 字节 shader ABI 仅限向后兼容原 disk shader；更优选新 `SurfelDebugData`，并使 debug shader C++/HLSL layout 静态断言匹配。

## Baseline

- 现 disk：`surfel_disk.hlsl::VSMain` 使用 `SV_InstanceID` 读取 `_SurfelPool`，每 instance 48 顶点；`_SurfelLighting` 读 color、sample count、last frame。
- 现 debug：`SurfelGI.cpp:2025–2175` 通过 `_draw_args` 的 indirect draw；同时夹杂 Migration Finalize 与 Query Debug Readback，必须拆开。
- 现 coverage：`surfel_coverage_debug.hlsl` 只显示输入 R 通道，并不计算 coverage；计算在 `surfel_placement.hlsl::SurfelCoverageCS`。
- 现 tile：`surfel_tile_grid.hlsl` 与 GI 无关，可保留原文件。

## Target Outcome

切换到 **DebugFixture** 模式，不执行 placement/lighting/gather，却能在场景中看到带方向的圆盘、选择 cascade、显示 fixture irradiance/age、切换覆盖度视图与 tile 网格。旧 GI 路径在本阶段仍可单独切换为基线用于对照。

## Relevant Files

- 重点：`Engine/Inc/Render/Features/SurfelGI.h`、`Engine/Src/Render/Features/SurfelGI.cpp`、`surfel_disk.hlsl`、`surfel_coverage_debug.hlsl`、`surfel_tile_grid.hlsl`。
- 可新增：`Engine/Inc/Render/Features/SurfelDebugData.h`、`Engine/Src/Render/Features/SurfelDebugData.cpp`、`Engine/Res/Shaders/hlsl/Compute/surfel_debug_coverage.{hlsl,alasset}`（或者直接 CPU/小 Compute 生成 heatmap）。
- Inspector：`Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp`。

## Milestones

仅 M1。

## Current Milestone

M1（仅在 M0 PASS 后）。

## Implementation Steps

### 1. 定义最小 Debug 契约

建议：

```cpp
struct SurfelDebugData
{
    Vector3f _position = Vector3f::kZero;
    f32 _radius = 0.1f;
    Vector3f _normal = Vector3f::kUp;
    u32 _cascade_level = 0u;
    Vector3f _irradiance = Vector3f::kZero;
    u32 _sample_count = 0u;
    u32 _last_update_frame = 0u;
    u32 _flags = 1u;
};

class SurfelDebugSource
{
public:
    void SetPoints(std::span<const SurfelDebugData> points);
    void Clear();
    u32 PointCount() const;
    bool UploadIfDirty();

private:
    Vector<SurfelDebugData> _points;
    Ref<GPUBuffer> _debug_points;
    bool _dirty = true;
};
```

- 上例仅说明接口意图，类型/对齐需要按 AiluEngine GPUBuffer/Shader 的既有惯例实作；`SetPoints` 应复制输入而非保存临时 span。
- 必须有**显式值**的 fixture：1 个水平盘，1 个竖直盘，1 个斜盘；分别赋不同级联、亮度、样本数。至少一个点为无效点（flags=0）用于 discard 验证。
- `LoadFixture` 接口应能由 Editor 和自动化调用；如需要指定场景锚点，使用固定世界位置或场景选中物体中心，不能触发 RT tracing。

### 2. 独立绘制

- 让 Disk shader 只使用 Debug structured buffer，或者将旧 ABI 适配为 Debug 数据，不再读 `_surfel_pool/_surfel_lighting`。
- 使用 `DrawProcedural(48 * point_count, ...)` 或**小型、正确初始化的** indirect args。优先复用引擎已可靠的 draw API。空 fixture 不发 draw。
- 仍支持 `Debug Cascade`、Opaque、Show Irradiance、Sample Count、Last Update Age；后者取 `_frame_index - _last_update_frame`，有溢出策略。
- 像素绘制有深度遮挡、背面双面显示、无效 disc 不可见；资源加载不完成则跳过，不引入无效 SRV。

### 3. 独立 Coverage Debug

- 设计 **诊断覆盖度**，不是声称已有真正 Surfel GI coverage：对 fixture 点做受限计算或解析距离（小点数可采用简化 GPU loop），例如：

  `w = saturate(1 - tangent_distance/radius) * saturate(dot(n_receiver,n_surfel)) * saturate(1 - abs(dot(delta,n_surfel))/radius)`；`coverage = Σw`。

- 明确仅 Debug mode 使用。若无 fixture，输出 0（背景可用 sentinel）；复用 `surfel_coverage_debug.hlsl` 做全屏热图。
- 深度/法线重建遵守引擎 reversed-Z 和当前 GBuffer packing；禁止 CPU 直接读场景完整深度再“假画”覆盖度。
- 改变点数/相机/屏幕尺寸时 coverage 刷新；当模式关闭不创建 texture 或 dispatch。

### 4. Tile 与 Inspector

- Tile overlay 原样保留 16px；不依赖 Surfel enable、DXR、lighting history。
- Inspector 默认展示 `Draw Surfels / Coverage / Tile Grid / Cascade / Lighting Debug Mode / Exposure / Opaque / Load Fixture / Clear Fixture`。
- 旧 GI 参数保留在 Component/Serializer 但放置 `Legacy (inactive after M2)` 分组，M1 先标预期；不要暴露失效的 `Spawn Once` 为有效按钮。

### 5. 与旧系统共存的隔离检查

- 开始 M1 时增加一个内部模式 `kLegacyGI` / `kDebugFixture`（可只用于开发期间），后续 M2 删除 `kLegacyGI`。
- `DebugFixture` 模式下建立独立 GPU 资源并只 enqueue DebugPass。旧 `_draw_args`、`_surfel_pool` 必须不是 Debug 的输入。

## Acceptance Criteria

- [x] Fixture 3 盘显示正确的位置、半径、法线朝向；第 4 个 invalid 盘被剔除；连续运动相机不乱跳（`01_cascade_translucent.png` / `07_moved_camera.png` / `12_runtime_game_view.png`）。
- [x] 级联筛选、半透明/不透明、irradiance、sample count、age 5 类视图有可复现截图（`01`~`06`）。
- [x] Coverage：无 fixture 0（`floor_max=0`）；单盘中心 coverage 高于边界（`floor_max=186`）；反向法线趋近于 0（`floor_max=0`）；两盘叠加不会减少（`sum 4,776,369 > 2,860,341`，`max=188`）；背景不影响主画面（`sky_max_diff_08_vs_off=1`）。
- [x] Tile Grid：显示 16×16 像素网格，并可独立开关；无 DXR 情况下有效（`11_tile_grid.png` / `12_runtime_game_view.png`）。
- [x] 关闭所有 Debug 开关时不发 Debug Draw/Compute，不分配 Debug RT（`All-off timings: []`，`fixture_buffer_bytes=0`）。
- [x] Fixture GPU buffer 不大于显式设置的小上限（`kMaxDebugSurfels=4096`，实测分配 4,096 B），且**绝不用于 DeferredLighting**（`deferred_with_fixture` 无 GI 泄漏）。
- [x] 旧 GI 基线暂时仍可复现：通过 `ESurfelExecutionMode::kLegacyGI` 切回并通过 `13_legacy_gi_baseline.png` 与 `SurfelTemporalSmoke` 验证。
- [x] Renderer/RenderGraph 无 resource lifetime、barrier、UAV/RTV 警告（`log_rg_warnings=[]`、`log_d3d_errors=[]`）。

## Progress

DONE（2026-11-18）— M1 已完成实现并通过全部构建、RenderGraph、视觉及覆盖度定量验收。

## Decision Log

- 采用独立 Compute shader `Engine/Res/Shaders/hlsl/Compute/surfel_debug_coverage.hlsl`（kernel `SurfelDebugCoverageCS`，`[numthreads(16,16,1)]`）在 GPU 端基于 `_CameraDepthTexture`、`_CameraNormalsTexture`（`UnpackNormal`）与 `_MatrixVP` 逆矩阵重建世界坐标与法线，按解析距离公式计算覆盖度；背景（`_REVERSED_Z` 下 `depth <= 1e-5`）写入 sentinel `1e20f`，并在 `surfel_coverage_debug.hlsl` 中通过 `g_PointClampSampler` 采样后 `discard`，从而保留主画面天空与背景。
- 新增独立 64B `SurfelDebugData`（`static_assert(sizeof(SurfelDebugData) == 64u)`）与 `SurfelDebugSource`（上限 `kMaxDebugSurfels=4096`），与 `SurfelData`/`SurfelLightingData`/`_draw_args`/`_surfel_pool` 完全解耦；默认内置 `kDebugFixture` 为空，仅在 `LoadDefaultFixture` / `SetPoints` 且至少开启一项 Debug 视图时惰性创建并使用 `GPUBuffer::SetPersistentData` 上传数据。
- 在 `SurfelGIFeature` 引入 `ESurfelExecutionMode`（默认 `kDebugFixture`，M1 期间保留 `kLegacyGI` 用于基线对比，并在 3 个旧 `Test/Surfel*GpuAcceptance.cpp` 测试中显式设为 `kLegacyGI`）；`DebugFixture` 模式下仅在至少有一个 Debug 开关开启时入队 `SurfelDebugPass`。
- 新增自动化接口 `render.surfel_debug_load_fixture` 与 `render.surfel_debug_settings` 及 Inspector `Execution Mode / Debug Source / Load Fixture / Clear Fixture` 控件与折叠的 `Legacy (inactive after M2)` 分组，移除旧无效 `Spawn Once` 按钮。

## Surprises & Discoveries

- `RDG::RenderGraph::AddPass` 在进入 `AddPass` 前即按值捕获 execute lambda，若在 setup lambda 内通过 `AllocTexture` / `Write` 更新局部 `RGHandle` 而直接按值捕获进 compute execute lambda，会导致 compute pass 绑定到空 `RGHandle{}` 并读取到别名池中的陈旧纹理。通过 `std::make_shared<RDG::RGHandle>()` 共享句柄后修复。
- `GPUBuffer::SetData` 在物理缓冲创建后仅分配单帧 arena upload（`FrameResourceManager::AllocFrameUpload`），跨帧保持不变的 fixture 复用现有 `_debug_points` 缓冲会在后续帧读到被复用/清零的上传区，导致两盘测试和随后的 `GameView` fixture 丢失；改用 `GPUBuffer::SetPersistentData` 彻底解决。
- `SurfelDebugOverlay` 在未启用 `GizmoPass` 的 `GameView` 路径上需显式先调用 `SetRenderTargetLoadAction(..., kLoad)` 再 `SetRenderTarget`，并设置完整 `Viewport` 与 `ScissorRect`。

## Validation

- 构建验证：`cmake --build --preset build-debug`（全目标含 `Engine_d.dll`、`Editor.exe`）exit 0；`SurfelTemporalSmoke.exe` 输出 `SurfelTemporalSmoke failures=0`。
- 自动化与视觉验证：`python F:\AiluEngine\TestArtifacts\SurfelRemoval-M1\m1_verify.py` exit 0，报告与截图位于 `F:\AiluEngine\TestArtifacts\SurfelRemoval-M1\m1_verify_report.json` 及 `F:\AiluEngine\TestArtifacts\SurfelRemoval-M1\captures\`：
  - 关闭全部 Debug 开关：`debug_all_off_timings_surfel_keys=[]`，`fixture_buffer_bytes=0`，`00_all_debug_off.png` 与 `deferred_0000.png` 无 GI 泄漏。
  - 5 类视图与运动相机：`01_cascade_translucent.png`、`02_cascade_opaque.png`、`03_cascade_filter_1.png`、`04_irradiance.png`、`05_sample_count.png`、`06_update_age.png`、`07_moved_camera.png` 均正确；第 4 个 `flags=0` fixture 盘被剔除。
  - Coverage 定量指标：`sky_max_diff_08_vs_off=1`、`floor_max_08_empty=0`、`floor_max_09_single=186`（`sum=2,860,341`）、`wall_max_09_single=0`、`floor_max_09b_opposite=0`、`floor_max_10_two=188`（`sum=4,776,369`）。
  - Tile grid 与 GameView：`11_tile_grid.png`、`12_runtime_game_view.png`（800×450 `MainCamera`）正确渲染 3 个 fixture 圆盘及 16px 网格，且不依赖 DXR/RayQuery。
  - Legacy 基线回归：`13_legacy_gi_baseline.png` 在切回 `kLegacyGI` 后复现红墙间接光照基线。
  - 日志检查：`log_rg_warnings=[]`、`log_d3d_errors=[]`。

## Known Follow-ups

M2 删除旧算法后，移除开发期间的 `kLegacyGI` 分支，只留下 DebugFixture / 未实现的框架钩子。

## Outcomes

已完成独立 Surfel Debug 数据源、Disk 渲染着色器、Compute Coverage 计算与可视化、16px Tile Grid、Inspector 控件、自动化命令以及完整验证产物（`F:\AiluEngine\TestArtifacts\SurfelRemoval-M1\`），满足 M1 全部退出条件。

## Resume Protocol

仅在 `progress.md` 有 M0 的 PASS 证据时开始；调试验收有任一失败禁止 M2。
