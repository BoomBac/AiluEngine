# Highcourt CPU Hotspots Optimization

## Purpose

针对 `Editor.exe`（`F:\AiluEngine\artifacts\out\editor\bin\x64\relwithdebinfo\Editor.exe`）加载 `empty.ailuproject` / `Highcourt.almap` 的 VS Profiler CPU Usage 实测热点（1~4 号优化项），在不破坏渲染/状态/编辑器UI正确性与现有内存所有权契约的前提下，消除结构体/算法冗余、Write-Combined 显存读、全局锁与堆节点分配，复用引擎现有分配器（`ScratchScope` / `ScratchVector`、容量保留扁平哈希表与内联定长缓冲区），完成 Debug 编译/功能验证与 Release+Symbols 性能复采对比并维护记录。

## Scope / Non-goals

- **Scope（对应 1~4 点）**：
  1. 消除 `VolumetricFogPass` 对 Write-Combined 上传堆的逐字节 FNV-1a 读取（改为一次 `std::memcpy` 至栈数组后计算），缓存 `_blue_noise_handle` 与 `VolumetricFogPropertyIds`；在 `RenderGraph` / `Renderer` 中按需门控 `RenderGraphDebugSnapshot` 构建（`SetDebugEnabled`/`IsDebugEnabled`），用稠密 `_compile_index` + `ScratchScope`/`ScratchVector` + 边位集替代 `RenderGraph::Compile()` 堆节点哈希图，抽取 `CullViewPrimitives(..., bool sort_by_distance)` 跳过阴影视锥冗余排序。
  2. 清理 `Material::CaptureDrawState` 冗余 `_variants.at(variant_hash)`、`static const ShaderPropertyId` 缓存 `_MaterialID`/`_SamplerMask` 与 `_common_uint_cache`；为 `PipelineStateHash<T>::GenHash` 增加 16 槽位 `thread_local` TLS 缓存；将 `EmitQueuedDraws` 参数改为 `std::span<const QueuedDrawItem>`，并在 `DrawSubmission` / `CommonPasses` 中复用 `ScratchScope(GetThreadScratchAllocator())` + `ScratchVector`；将 `CommandBuffer::_resource_owner_ids` 改为容量保留开放定址 `FlatPointerSet`，并将 `RequireResourceOwner` 的 `dynamic_pointer_cast` 替换为 `static_pointer_cast`。
  3. 内联化 `CoreType.h` 中 `IsValidResourceState` / `IsReadOnlyResourceState` / `IsResourceStateCompatible` 快速路径；将 `CommandRecordingContext::_resolved_bind_res` 改为 64 项内联数组 + 溢出缓冲 `ResolvedBindingBuffer`；移除 `Shader.cpp` / `D3DContext.cpp` / `D3DBuffer.cpp` 热路径 `dynamic_cast`；用 `#if AILU_ENABLE_ENGINE_PROFILER` 门控 `D3DContext` `CommandProfiler`；将 `D3DResourceStateTracker` 改为容量保留 + epoch 标记扁平表与零分配 `StateView`/`ForEachState`；`SubmitCommandBuffersImpl` 惰性获取 `QueueResourceState` 命令表，`D3DCommandBuffer::RequireState` 增加空转 early-out。
  4. 在 `Profiler.h/.cpp` 与 `Application.cpp` 中增加 `IsCpuProfileBlockActive()` / `IsGpuProfileBlockActive()` 并通过 `std::optional::emplace` 延迟构建 `PROFILE_BLOCK_CPU`/`PROFILE_BLOCK_GPU`（避免未连接时执行 `std::format`），同时门控 `BeginFrame`/`EndFrame`；在 `DockWindow.cpp` / `EditorLayer.cpp` 登记 `LoadEditorIconAtlas()` 到静态图片纹理缓存，并在 `UIRenderer::SubmitBlock` 中缓存 UI `ShaderPropertyId` 与相邻节点材质/纹理状态。
- **Non-goals**：
  - 本轮未重构全局 `FrameAllocator`、`CommandPool` 或 `JobSystem` 队列，也未调整 `ntdll`/`nvwgf2um` 驱动及堆锁结构。
  - 未修改资产序列化格式或破坏 `RenderGraph` / `DX12` 公共契约。

## Architecture constraints

- 遵循 `Doc/architecture/memory-allocation.md`：`ScratchScope(GetThreadScratchAllocator())` 内存仅限单线程作用域内使用。
- 遵循 `Doc/architecture/render-graph.md`：FrameDebugger 捕获会话或 Live Debug 页面启用时保留完整 `RenderGraphDebugSnapshot`。
- 遵循 `Doc/architecture/rhi-dx12.md`：不打破公共 RHI 头文件隔离（`CheckRhiPublicHeaders.py`）、`GpuResource` 状态/fence 生命期与 `CommandProfiler` PIX/DRED 标记。
- 默认构建验证使用 `cmake --build --preset build-debug`；效率复采使用隔离 `Release`（`AILU_ENABLE_PROFILING_SYMBOLS=ON`）与同条件 `Editor.exe` VS Profiler 采样的独立记录。

## Relevant files

- RenderGraph & Fog: `Engine/Inc/Render/Features/VolumetricFog.h`, `Engine/Src/Render/Features/VolumetricFog.cpp`, `Engine/Inc/Render/RenderGraph/RenderGraph.h`, `Engine/Src/Render/RenderGraph/RenderGraph.cpp`, `Engine/Src/Render/Renderer.cpp`
- Render Frontend & Allocators: `Engine/Inc/Render/PipelineState.h`, `Engine/Inc/Render/Material.h`, `Engine/Src/Render/Material.cpp`, `Engine/Inc/Render/SceneDrawSubmission.h`, `Engine/Src/Render/DrawSubmission.cpp`, `Engine/Src/Render/Features/CommonPasses.cpp`, `Engine/Src/Render/CommandBuffer.cpp`
- RHI DX12 & Shader: `Engine/Inc/Render/CoreType.h`, `Engine/Inc/Render/GraphicsPipelineStateObject.h`, `Engine/Src/Render/Shader.cpp`, `Engine/Inc/RHI/DX12/D3DResourceStateTracker.h`, `Engine/Src/RHI/DX12/D3DResourceStateTracker.cpp`, `Engine/Inc/RHI/DX12/D3DQueueResourceStateTracker.h`, `Engine/Src/RHI/DX12/D3DQueueResourceStateTracker.cpp`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Engine/Src/RHI/DX12/D3DBuffer.cpp`, `Engine/Src/RHI/DX12/D3DCommandBuffer.cpp`, `Engine/Src/RHI/DX12/D3DQueue.cpp`
- Profiler & UI: `Engine/Inc/Framework/Common/Profiler.h`, `Engine/Src/Framework/Common/Profiler.cpp`, `Engine/Src/Framework/Common/Application.cpp`, `Engine/Src/UI/UIRenderer.cpp`, `Editor/Src/Dock/DockWindow.cpp`, `Editor/Src/Widgets/EditorLayer.cpp`

## Current milestone

Completed (M0-M3 全部完成并归档)

## Progress

- [x] M0: 完成 `Editor.exe`（`relwithdebinfo`，`Highcourt.almap`）VS Profiler 基线采样（`65,446` 样本，`1 ms` 间隔，98.54% 符号解析，`F:/AiluEngine/TestArtifacts/VSProfiler_Highcourt_20261211_2115/capture`）及 4 个热点集群源码根因核查。
- [x] M1: 并行实施 1~4 点优化（Fog/RenderGraph、Material/PSO/Scratch/CommandBuffer、DX12 RHI/StateTracker/CoreType、Profiler/UI 纹理缓存）。
- [x] M2: `cmake --build --preset build-debug` 编译通过，`CheckRhiPublicHeaders.py` 对改动头文件零新增错误，5 个冒烟测试可执行文件与 5 个核心 `RhiValidation` GPU/RHI 用例全部通过。
- [x] M3: 完成隔离 `Release`（`AILU_ENABLE_PROFILING_SYMBOLS=ON`）VS Profiler 复采与符号解析（`F:/AiluEngine/TestArtifacts/VSProfiler_Highcourt_20261211_2115/capture_release`），对比优化效果。

## Decision Log

- 2026-12-11: 基线核查确认 `relwithdebinfo`（`develop`）对 `Engine.dll` 使用 `/Od`、对 `Editor.exe` 使用 `/O1`，并开启 `TRACY_ENABLE` / `AILU_ENABLE_ASSERTS=1`。优化聚焦结构性热点与引擎现有分配器复用（`ScratchScope`、容量保留扁平开放定址表、`ResolvedBindingBuffer` 内联缓冲）。
- 2026-12-11: 将 1~4 点按文件无重叠切分为 4 个并行子代理推进；`RenderGraph::SetDebugEnabled` 默认保持 `true` 以保障不显式开启的既有测试与调试面板兼容，需要时可显式关闭快照。
- 2026-12-11: 性能复采采用隔离 `Release` 目录与 `AILU_ENABLE_PROFILING_SYMBOLS=ON`，明确区分不同编译优化层级（基线 `/Od` vs 复采 `/O2`），避免误将编译器优化单独归功于源码改动。

## Surprises & Discoveries

- `VolumetricFogPass` 对 `D3D12_HEAP_TYPE_UPLOAD`（Write-Combined）缓冲区逐字节调用 `Hash::Fnv1a64`，优化前单个 lambda 占全部进程样本 `0.8%`（`VolumetricFog.cpp` 共 `559` 样本 / `0.9%`），改用 `std::memcpy` 栈拷贝后完全从 Top 30 文件与 Top 60 自耗函数中消失。
- `AILU_ENABLE_ENGINE_PROFILER=0` 且 Tracy 未连接时，基线 `format`（`522` / `0.8%`）与 `Profiler.cpp`（`371` / `0.6%`）合占 `1.4%` 自耗；门控后均从 Top 30 文件/Top 60 自耗函数中消失（Release `/O2` 下仅 `std::_Optional_destruct_base<CPUProfileBlock,0>::{ctor}` 出现在 6.0% 包含耗时栈中，自耗表中为 0）。
- `EditorToolbar`、`EditorToolRail` 与 `DockWindow::_title_widget` 原因未登记 `_texture_cache_static_images` 而静默回退 `kGeometry`；补充登记与材质状态去重后，`UIRenderer::Record`（基线 `2,306` / `3.5%` incl）与 `UIRenderer::SubmitBlock`（`2,131` / `3.3%` incl）均退出 Top 40 包含耗时列表。

## Validation

- **Debug 编译与静态检查**：
  - `cmake --build --preset build-debug` -> exit `0`。
  - `python Test/CheckRhiPublicHeaders.py` -> `roots=17 headers=19 native_seams=30 errors=2`（仅既有 `.cpp` 项 `Engine/Src/Render/RayTracing/RayTracingShader.cpp` 与 `Engine/Src/Render/Shader.cpp` 引入 `RHI/DX12/D3DShaderCompiler.h`；本次修改的公共头文件零新增违规）。
- **Debug 冒烟测试（最新运行全部通过）**：
  - `RhiStateMappingSmoke.exe`: `checks=57520 failures=0` (exit `0`)
  - `RhiCommandTypesSmoke.exe`: `checks=165 failures=0` (exit `0`)
  - `RenderPathContractSmoke.exe`: `PASS: 6 cases` (exit `0`)
  - `RhiResourcePoolSmoke.exe`: `buffer-pool` / `texture-pool` / `buffer-hash` 均 `PASS` (exit `0`)
  - `VolumetricFogSmoke.exe`: `PASS: bounds, optional serialization, entity clone, prefab overrides and native volume DDS` (exit `0`)
- **Debug RHI 集成验证（`RunRhiValidation.ps1`，`-Iterations 1 -Warmup 1`）**：
  - `STATE-CORRECTNESS`, `BIND-NULL`, `QUEUED-OWNERS`, `CMD-WORKER`, `DRAW-CAPTURE-PROTOTYPE` 均输出 `RhiValidation PASS errors=0` (exit `0`)。
- **VS Profiler 采样对比**（均使用 `Highcourt.almap` + `25s` warmup + `~30s` `CpuUsageBase.json` `1 ms` 采样，零丢包）：
  - **基线（`RelWithDebInfo`: `Engine /Od`, `Editor /O1`, `TRACY_ENABLE=ON`）** (`capture/capture.json`, `capture/analysis/report.md`):
    - `target_cpu_seconds: 62.265625 s`（`207.471%` 单核等效 / `6.483%` 整机），`65,446` 样本，栈覆盖 `94%`，符号解析 `99%`（`0.9854`）。
    - `Engine.dll` 自耗 `43,578`（`66.6%`），`Editor.exe` `443`（`0.7%`）。
  - **优化后（隔离 `Release` + `AILU_ENABLE_PROFILING_SYMBOLS=ON`: `/O2`, `TRACY_ENABLE=OFF`）** (`capture_release/capture.json`, `capture_release/analysis/report.md`):
    - `target_cpu_seconds: 51.3125 s`（`-17.6%`），`170.902%` 单核等效 / `5.341%` 整机，`53,623` 样本（`-18.1%`），栈覆盖 `95%`，符号解析 `99%`（`53,104/53,623`，`55/58` 系统模块及全部 `Engine.dll`/`Editor.exe` 符号均解析）。
    - `Engine.dll` 自耗降至 `22,759`（`42.4%`，降幅 `-47.8%`），`Editor.exe` `347`（`0.6%`）。

## Outcomes

- 1~4 号优化项已全部落地、通过 Debug 编译与针对性 RHI/渲染/Fog 冒烟验证，且无任何编辑器配置文件污染或残留后台进程（已核对 `EditorConfig.json` 与 `EngineConfig.json` 哈希与基线备份一致）。
- Release+Symbols 复采验证了目标热点的大幅下降或消除：
  - `xhash` (`4,757` -> `1,898`, `-60.1%`)、`type_traits` (`3,852` -> `628`, `-83.7%`)、`xstring` (`1,610` -> `197`, `-87.8%`)、`xtree` (`1,663` -> `510`, `-69.3%`)、`algorithm` (`945` -> `255`, `-73.0%`)、`Material.cpp` (`1,684` -> `1,076`)、`D3DBuffer.cpp` (`693` -> `368`)、`D3DCommandBuffer.cpp` (`692` -> `387`)；
  - `VolumetricFog.cpp`、`CoreType.h`、`Object.h`、`format`、`Profiler.cpp` 与 `UIRenderer::Record`/`SubmitBlock` 均退出 Top 热点榜单。
- 后续若继续推进更高收益的 CPU 减负（第 5 点范围之外的剩余热点）：优先关注 `ntdll` 堆分配与 SRW 锁争用（`RtlpLowFragHeapAllocFromContext`、`RtlReleaseSRWLockExclusive`/`Acquire`）、`PsoKey` 哈希查找、`D3DResourceStateTracker::FindOrInsertSlot` 及 `EmitQueuedDraws` / `ResolvedBindingBuffer` 剩余构建成本。
