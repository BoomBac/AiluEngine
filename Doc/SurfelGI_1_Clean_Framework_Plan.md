# Surfel GI 具体实现清理与基础框架 / Debug 保留方案

> **文档目的**：当前工程中的 Surfel GI 经历了多轮 AI 迭代（M0–M6），在 `SurfelGIFeature` 及相关 Shader 中堆积了大量针对局部测试指标的补丁、复杂状态机与冗余 Buffer，导致算法主干被淹没、渲染效果不可控。  
> 本文档梳理出一套**外科手术式的清理方案**：**彻底移除现有的具体算法实现与修补逻辑，但完整保留 ECS/编辑器接入框架、RenderGraph 管线骨架以及全部 Debug 可视化能力**，为你重新掌控和分步实现 Surfel GI 提供干净的基线。

---

## 1. 现状诊断：当前代码里到底堆积了多少非核心实现？

在清理之前，先盘点当前 Surfel GI 涉及的文件与膨胀点，明确哪些是**基础设施（应保留）**，哪些是**过度复杂的具体实现（应移除）**。

### 1.1 当前相关文件全集与处置结论

| 类别 | 文件路径 | 当前规模 / 职责 | 处置方案 |
| :--- | :--- | :--- | :--- |
| **ECS 组件与序列化** | `Engine/Inc/Scene/Component.h` (`SurfelGIComponent`)<br>`Engine/Src/Scene/EntitySerializer.cpp`<br>`Engine/Src/Scene/PrefabSystem.cpp`<br>`Engine/Inc/Assets/AssetDocument.h` | 场景组件序列化、Prefab 同步、Inspector 反射属性 | **保留**（维持资产兼容性，清理无用运行时临时标记） |
| **Editor UI 与自动化** | `Editor/Inc/Inspector/ComponentEditors/SurfelGIComponentEditor.h`<br>`Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp`<br>`Editor/Src/Inspector/ComponentInspectorFields.cpp`<br>`Editor/Src/Automation/AutomationCaptureService.cpp` | Inspector 面板控件、Debug 模式切换按钮、`Manual Spawn` / `Spawn Once` 触发接口 | **完整保留**（重点！用于后续单步调试与可视化） |
| **管线主入口** | `Engine/Inc/Render/Features/SurfelGI.h`<br>`Engine/Src/Render/Features/SurfelGI.cpp` | 381 行 Header + 2175 行 CPP；包含 28 个 Kernel、27+ 个 Buffer、3 个 Pass | **重构精简**（保留 Feature 与 3 个 Pass 的骨架及 Debug 绘制，移除具体算法调度） |
| **附属 CPU 追踪器** | `Engine/Inc/Render/Features/SurfelSurfaceOwners.h`<br>`Engine/Src/Render/Features/SurfelSurfaceOwners.cpp` | 维护 Entity/Submesh/Generation 到 160B Owner 矩阵槽位的映射 | **直接移除**（属于进阶动态物体跟随实现，初期无需引入） |
| **附属光照失效追踪** | `Engine/Inc/Render/Features/SurfelLightingChanges.h`<br>`Engine/Src/Render/Features/SurfelLightingChanges.cpp` | CPU 端对比材质/灯光/环境哈希，生成 16 个 AABB 失效包围盒 | **直接移除**（用简单的时域 EMA 即可自然响应动态光照，无需 CPU 维护失效域） |
| **附属时间状态** | `Engine/Inc/Render/Features/SurfelTemporalState.h` | 4096 ticks/sec 的独立整数回绕时钟 | **直接移除**（直接使用引擎标准帧号 `_FrameIndex` 与 `_DeltaTime` 即可） |
| **Deferred 消费端** | `Engine/Src/Render/Features/CommonPasses.cpp`<br>`Engine/Res/Shaders/hlsl/deferred_lighting.hlsl` | 在延迟光照前调用 `RecordGather` 生成 `_SurfelIrradianceTexture` 并采样 | **保留接口契约**（当 Gather 未启用或返回空 Handle 时自动回退到 IBL/DDGI） |
| **Debug Shaders** | `Engine/Res/Shaders/hlsl/surfel_disk.hlsl` (`.alasset`)<br>`Engine/Res/Shaders/hlsl/surfel_coverage_debug.hlsl` (`.alasset`)<br>`Engine/Res/Shaders/hlsl/surfel_tile_grid.hlsl` (`.alasset`) | 绘制 3D 16 边形 Surfel 圆盘、全屏 Coverage 灰度图、16×16 屏幕 Tile 网格 | **重点完整保留**（仅将读取的结构体字段对齐到精简后的 `SurfelData` / `SurfelLightingData`） |
| **核心算法 Shaders** | `Engine/Res/Shaders/hlsl/surfel_common.hlsli`<br>`Engine/Res/Shaders/hlsl/Compute/surfel_placement.hlsl`<br>`Engine/Res/Shaders/hlsl/ray_trace/surfel_lighting.hlsl`<br>`Engine/Res/Shaders/hlsl/Compute/surfel_gather.hlsl`<br>`Engine/Res/Shaders/hlsl/surfel_query.hlsli` | 共计 ~2800 行 HLSL，包含双网格、切平面协方差拟合、双反弹控制变量、Guide 筛选等 | **清空具体算法实现，保留干净的 Struct 与 Kernel 入口桩（Stub）** |
| **可见性加速 Shaders** | `Engine/Res/Shaders/hlsl/Compute/surfel_visibility_bounds.hlsl` (`.alasset`)<br>`Engine/Res/Shaders/hlsl/surfel_visibility_bounds.hlsli`<br>`Engine/Res/Shaders/hlsl/surfel_visibility.hlsli` | 手写 GPU 二叉树 BVH 构建与 64 步无栈遍历可见性证书 | **直接移除**（直接用引擎已有的 `SceneRayTracingProxy` / `RayQuery` 即可，无需再造一套 BVH） |
| **旧验收测试与脚本** | `Test/Surfel*.cpp`、`Test/*Surfel*.py` 及 `Test/CMakeLists.txt` 中对应 Target | 针对 M0–M6 复杂内部布局硬编码的测试 | **移除或归档**（避免阻塞 `SurfelData` 结构体瘦身） |

---

## 2. 重点保留部分：整体框架与 Debug 系统设计

清理的核心原则是：**代码删减后，工程不仅能 100% 编译通过，而且在 Editor 中挂载 `SurfelGIComponent` 后，所有 Debug 视图、Inspector 按钮、RenderGraph Pass 挂载点都能正常工作。**

### 2.1 保留的 RenderGraph 管线架构

在 `Renderer` 中，`SurfelGIFeature` 继续通过 `AddRenderPasses` 挂载三个清晰的 Pass，职责边界如下：

```mermaid
flowchart LR
    subgraph BeforeDeferred["ERenderPassEvent::kBeforeDeferedLighting"]
        P1["1. SurfelPlacementPass<br/>(池维护 / Grid 构建 / Coverage / Spawn)"]
        P2["2. SurfelLightingPass<br/>(光线追踪更新 Surfel Irradiance)"]
        P3["3. SurfelGIFeature::RecordGather<br/>(由 DeferredLightingPass 调用，输出屏幕 GI 纹理)"]
        P1 --> P2 --> P3
    end

    subgraph Deferred["DeferredLightingPass"]
        D1["采样 _SurfelIrradianceTexture<br/>合成漫反射间接光"]
        P3 --> D1
    end

    subgraph AfterRender["ERenderPassEvent::kAfterRender"]
        DBG["4. SurfelDebugPass<br/>(Coverage 全屏图 / 3D 圆盘 / 16x16 Tile 网格 / 统计读回)"]
        D1 --> DBG
    end
```

### 2.2 重点保留的四大 Debug 功能（你的核心观测工具）

在重新实现算法的每一步时，你都需要依靠以下四个已经打通的 Debug 通道来直观检验数据是否正确，因此它们必须**原汁原味保留并简化依赖**：

#### (1) 3D Surfel 圆盘可视化（`SurfelDebugPass` + `surfel_disk.hlsl`）
- **工作原理**：使用 `cmd->DrawProceduralIndirect(_disk_material.get(), 0u, _draw_args.get())` 进行无顶点缓冲的间接实例化绘制。
  - 每个 Instance 对应 `_surfel_pool[instance_id]` 中的一个槽位；
  - 每个圆盘由 16 个扇形三角形（`vertex_count_per_instance = 48`）组成，在 `VSMain` 中根据 `surfel._position`、`surfel._normal`（构造正交切向量 `tangent` / `bitangent`）和 `surfel._radius` 动态展开，并沿法线偏移 `0.001m` 防止 Z-Fighting。
  - 若 `(surfel._flags & kSurfelValid) == 0` 或被 `_DebugCascade` 过滤，则将顶点置于裁剪空间外并在 PS 中 `discard`。
- **保留的 4 种着色模式（对应 Inspector 中的 `Lighting Debug` 按钮）**：
  1. **`Cascade / Status` (`_DebugLightingMode == 0` 且 `!_DebugShowIrradiance`)**：
     - 默认按 `surfel._cascade_level` (L0~L4) 显示 5 种区分度极高的颜色（青、绿、黄、橙、紫）；
     - 若带有状态位（如当前帧新生成、向细级联迁移、向粗级联迁移），用高亮色覆盖，方便观察动态分裂与回收。
  2. **`Irradiance` (`_DebugLightingMode == 1` 或 `_DebugShowIrradiance != 0`)**：
     - 读取 `_SurfelLighting[instance_id]._irradiance`，乘以 `_DebugIrradianceExposure` 后通过简单的 Reinhard 映射 `color / (1 + color)` 显示在圆盘上；
     - 若该 Surfel 尚未完成有效光照采样（`(lighting._flags & kSurfelLightingValid) == 0`），显示醒目的**品红色 `float3(0.5, 0.0, 0.35)`**，一眼即可看出哪些点还没有光线数据。
  3. **`Sample Count` (`_DebugLightingMode == 2`)**：
     - 将 `log2(lighting._sample_count + 1) / 8.0` 映射为“深蓝 → 青 → 绿 → 黄 → 白”热力图（0 到 256 次采样），直观观察样本累积速度。
  4. **`Update Age` (`_DebugLightingMode == 3`)**：
     - 计算当前帧号与上次更新帧号之差 `age = _DebugFrameIndex - lighting._last_update_frame`，映射为“蓝（刚更新）→ 红（很久未更新）”，直接检验光线预算调度器是否公平、有无饥饿死角。
- **辅助开关**：
  - `Debug Cascade`（`-1` 显示全部，`0~4` 单独隔离查看某一级联的圆盘）；
  - `Opaque Debug Disks`（切换 `alpha = 0.9` 半透明混合与 `alpha = 1.0` 实心圆盘）。

#### (2) 屏幕空间 Coverage 灰度图（`SurfelDebugPass` + `surfel_coverage_debug.hlsl`）
- **工作原理**：当勾选 `Debug Coverage` 时，`SurfelPlacementPass` 分配并写出 `R32_FLOAT` 格式的 `SurfelGI_Coverage`（存入 `rendering_data._rg_handles._surfel_coverage`），随后 `SurfelDebugPass` 使用 `surfel_coverage_debug.hlsl` 将其全屏 Blit 到最终颜色缓冲：
  - 天空/背景像素写入哨兵值 `kInvalidCoverage = 1e20f`，Shader 中识别并显示为纯黑 `0.0`；
  - 有效表面像素将 `saturate(coverage)` 显示为灰度：
    - **纯黑 (`0.0`)**：完全没有 Surfel 覆盖；
    - **中灰 (`< _spawn_coverage_threshold`)**：覆盖不足，下一帧应该在此区域触发 Spawn；
    - **纯白 (`>= 1.0`)**：覆盖饱和，不应再生成新 Surfel。

#### (3) 16×16 屏幕 Tile 网格叠加（`SurfelDebugPass` + `surfel_tile_grid.hlsl`）
- **工作原理**：当勾选 `Draw Screen Tile Grid` 时，在屏幕最上层用半透明洋红色绘制 `16×16` 像素的网格线（`fmod(sv_pos.xy, 16.0) < 1.0`）。
- **调试配合**：配合 Inspector 上的 **`Manual Spawn`（暂停每帧自动生成）** 与 **`Spawn Once`（单步执行一次生成 Pass）** 按钮，你可以点击一次按钮，对照 16×16 格子观察每个 Tile 内选出的最高优先级像素位置是否合理。

#### (4) 精简的 GPU 状态异步读回（Frame State Readback）
- 保留每 300 帧（或手动触发时）通过 `cmd->ReadbackBuffer` 异步读取 `_surfel_frame_state` 的前 8 个 `uint32` 计数器并输出一条清晰的 `LOG_INFO`：
  - `active_count`（当前存活 Surfel 总数）
  - `high_watermark`（历史最高槽位水位线）
  - `free_count`（空闲栈剩余可复用槽位数）
  - `spawned_count`（本帧新生成数）
  - `recycled_count`（本帧回收数）
  - `updated_lighting_count`（本帧执行光线更新的 Surfel 数）

---

## 3. 数据结构与 GPU 资源瘦身方案

将原来膨胀到 96B / 80B / 72B 的结构体以及 27+ 个 GPU Buffer 彻底清理，恢复为直观、极简、C++ 与 HLSL 1:1 对应的基础结构。

### 3.1 核心数据结构精简对比

#### (1) `SurfelData`（从 96 字节精简至 **48 字节**，对齐 16B 倍数）

| 操作 | 字段 | 类型 | 说明 |
| :--- | :--- | :--- | :--- |
| **保留** | `_position` | `float3` | 世界空间圆盘中心位置 |
| **保留** | `_radius` | `float` | 世界空间圆盘半径 |
| **保留** | `_normal` | `float3` | 世界空间单位法线 |
| **保留** | `_flags` | `uint` | 状态位（`kSurfelValid`, `kSurfelMigratedFiner`, `kSurfelMigratedCoarser` 等） |
| **保留** | `_cascade_level` | `uint` | 所属级联网格级别 (`0 .. CascadeCount-1`) |
| **保留** | `_spawn_frame` | `uint` | 生成时的帧号（用于调试或简单的出生平滑） |
| **保留** | `_spawn_pixel_x` | `uint` | 生成时的屏幕像素 X（用于调试溯源） |
| **保留** | `_spawn_pixel_y` | `uint` | 生成时的屏幕像素 Y（用于调试溯源） |
| *移除* | *`_target_radius`, `_retire_start_weight`, `_transition_tick`* | - | *移除复杂的迟滞衰减与 32/60s 退休渐变状态* |
| *移除* | *`_object_id`, `_owner_generation`, `_local_position`, `_local_normal`, `_owner_radius_scale`, `_owner_transform_revision`* | - | *移除 160B Owner 刚体跟随绑定（初期专注于静态/基础场景，后续按需扩展）* |

```cpp
// Engine/Inc/Render/Features/SurfelGI.h 与 Engine/Res/Shaders/hlsl/surfel_common.hlsli
struct SurfelData
{
    Vector3f _position = Vector3f::kZero;
    f32      _radius = 0.0f;
    Vector3f _normal = Vector3f::kUp;
    u32      _flags = 0u;
    u32      _cascade_level = 0u;
    u32      _spawn_frame = 0u;
    u32      _spawn_pixel_x = 0u;
    u32      _spawn_pixel_y = 0u;
};
static_assert(sizeof(SurfelData) == 48u, "SurfelData must match HLSL layout (48 bytes)");
```

#### (2) `SurfelLightingData`（从 80 字节精简至 **32 字节**）

| 操作 | 字段 | 类型 | 说明 |
| :--- | :--- | :--- | :--- |
| **保留** | `_irradiance` | `float3` | 当前滤波后的漫反射辐照度 $E$ |
| **保留** | `_history_weight` | `float` | 历史权重或辅助标量 |
| **保留** | `_last_update_frame` | `uint` | 上次发射光线更新的帧号（供 `Update Age` Debug 视图使用） |
| **保留** | `_sample_count` | `uint` | 累计采样的光线总数（供 `Sample Count` Debug 视图与收敛权重使用） |
| **保留** | `_flags` | `uint` | 状态位（`kSurfelLightingValid = 1u`） |
| **保留** | `_random_seed` | `uint` | 采样随机种子 / 游标 |
| *移除* | *`_sampled_irradiance`, `_inherited_irradiance`, `_inheritance_depth`, `_last_update_tick`, `_last_update_sequence`, `_relative_error`, `_sequence_epoch`* | - | *移除双轨滤波、4 层 Donor 继承树、tick 时钟与 20-bit epoch 状态* |

```cpp
struct SurfelLightingData
{
    Vector3f _irradiance = Vector3f::kZero;
    f32      _history_weight = 0.0f;
    u32      _last_update_frame = 0u;
    u32      _sample_count = 0u;
    u32      _flags = 0u;
    u32      _random_seed = 0u;
};
static_assert(sizeof(SurfelLightingData) == 32u, "SurfelLightingData must match HLSL layout (32 bytes)");
```

#### (3) `SurfelCandidate`（从 72 字节精简至 **48 字节**）

```cpp
struct SurfelCandidate
{
    Vector3f _position = Vector3f::kZero;
    f32      _radius = 0.0f;
    Vector3f _normal = Vector3f::kUp;
    f32      _coverage = 0.0f;
    u32      _cascade_level = 0u;
    u32      _pixel_x = 0u;
    u32      _pixel_y = 0u;
    u32      _priority = 0u;
};
static_assert(sizeof(SurfelCandidate) == 48u, "SurfelCandidate must match HLSL layout (48 bytes)");
```

---

### 3.2 GPU Buffer 列表清理（从 27 个减至 **11 个核心 Buffer**）

| 保留的 GPU Buffer | 元素类型与大小 | 容量 | 用途 |
| :--- | :--- | :--- | :--- |
| `_surfel_pool` | `SurfelData` (48B) | `max_surfel_count` | 存储所有 Surfel 的几何属性 |
| `_surfel_lighting` | `SurfelLightingData` (32B) | `max_surfel_count` | 存储所有 Surfel 的辐射度/照度与采样计数 |
| `_surfel_state` | `u32` (4B) | `8` | 全局池状态：`[0]=HighWatermark`, `[1]=ActiveCount`, `[2]=FreeCount` 等 |
| `_surfel_free_list` | `u32` (4B) | `max_surfel_count` | 回收槽位空闲栈 |
| `_active_surfel_indices` | `u32` (4B) | `max_surfel_count` | 当前活跃 Surfel 的紧凑下标列表 |
| `_surfel_frame_state` | `u32` (4B) | `16` | 每帧统计计数器（供 Debug Readback 使用） |
| `_grid_cells` | `SurfelGridCellData` (`offset`, `count`, 8B) | `res³ × cascades` | **唯一一套**级联空间网格 Cell 表 |
| `_grid_indices` | `u32` (4B) | `max_surfel_count` (或 `×27`) | 网格紧凑索引表 |
| `_surfel_candidates` | `SurfelCandidate` (48B) | `tile_count` | 屏幕 16×16 Tile 选出的候选点缓冲 |
| `_surfel_dispatch_args` | `SurfelDispatchArguments` (12B) | `1` | 按活跃/水位线数量间接 Dispatch 的参数缓冲 |
| `_draw_args` | `SurfelDrawArguments` (16B) | `1` | `SurfelDebugPass` 绘制 3D 圆盘的 `DrawProceduralIndirect` 参数缓冲 |

**彻底移除的 16 个冗余 Buffer**：
- 移除第二套重复网格：`_query_grid_cells`, `_query_grid_write_counters`, `_query_grid_indices`, `_query_grid_block_prefix`, `_query_debug_counters`
- 移除两次反弹快照池：`_first_lighting_snapshot`, `_geometry_snapshot`, `_second_lighting`, `_combined_lighting`
- 移除复杂调度与离屏命中队列：`_lighting_schedule`, `_lighting_schedule_state`, `_hit_candidates`, `_spawn_budget`
- 移除 Owner 映射表：`_owner_buffer`, `_primitive_owner_buffer`
- 移除延迟回收双缓冲：`_surfel_deferred_free_list`, `_surfel_active_list_indices`（可在单阶段内直接回收或 rebuild active list）

---

## 4. 具体清理步骤清单（Step-by-Step 实施指南）

当准备动手执行代码清理时，按以下 5 步依次进行，确保每一步都干净利落：

### Step 1：删除附属复杂模块与无用 Shader
1. 删除 C++ 附属文件：
   - `Engine/Inc/Render/Features/SurfelSurfaceOwners.h`、`Engine/Src/Render/Features/SurfelSurfaceOwners.cpp`
   - `Engine/Inc/Render/Features/SurfelLightingChanges.h`、`Engine/Src/Render/Features/SurfelLightingChanges.cpp`
   - `Engine/Inc/Render/Features/SurfelTemporalState.h`
2. 删除自定义可见性树 Shader：
   - `Engine/Res/Shaders/hlsl/Compute/surfel_visibility_bounds.hlsl` 及 `.alasset`
   - `Engine/Res/Shaders/hlsl/surfel_visibility_bounds.hlsli`
   - `Engine/Res/Shaders/hlsl/surfel_visibility.hlsli`
3. 在 `Test/CMakeLists.txt` 中移除或注释绑定了旧 96B/80B 内部布局的 `Surfel*Smoke` / `Surfel*GpuAcceptance` 测试目标。

### Step 2：瘦身 `SurfelGI.h` 与 `surfel_common.hlsli`
1. 将 `SurfelData` (48B)、`SurfelLightingData` (32B)、`SurfelCandidate` (48B) 同步写入 `SurfelGI.h` 和 `surfel_common.hlsli`。
2. 在 `surfel_common.hlsli` 中只保留最核心的常量定义与基础网格坐标辅助函数：
   - `SurfelComputeGridInfo(camera_pos, level, grid_resolution, base_cell_size)`
   - `SurfelComputeRawDesiredRadius(world_pos, camera_pos, tan_half_fov, screen_height, target_pixel_radius)`
   - 状态位常量 `kSurfelValid`、`kSurfelLightingValid` 等。

### Step 3：将算法 Shader 简化为“干净骨架桩（Clean Stubs）”
1. **`Engine/Res/Shaders/hlsl/Compute/surfel_placement.hlsl`**：
   - 移除原有的 27 个复杂 Kernel，只保留 6 个清晰的阶段入口 Kernel：
     - `SurfelFramePrepareCS`：清零 `_SurfelFrameState`，根据 `_SurfelState[kSurfelStateHighWatermark]` 填写 `_SurfelDispatchArgs`；
     - `SurfelMaintenanceCS`：空桩（待填：检查越界回收与半径更新）；
     - `SurfelGridClearCS` / `SurfelGridBuildCS`：清零 `_GridCells` 与空桩（待填：构建空间网格）；
     - `SurfelCoverageCS`：默认对有效深度像素写出 `0.0f`（全黑未覆盖），对天空背景写出 `kInvalidCoverage`（使 `Debug Coverage` 视图立即可见且逻辑自洽）；
     - `SurfelCandidateGenerateCS` / `SurfelCandidateCommitCS`：空桩（待填：16×16 Tile 归约选点与入池分配）；
     - `SurfelPrepareDrawArgsCS`：**保留实现**！将 `_DrawArgs[0]._vertex_count_per_instance = 48u`、`_DrawArgs[0]._instance_count = min(_SurfelState[kSurfelStateHighWatermark], _MaxSurfelCount)` 写出，确保只要池子里有任何 Surfel，`SurfelDebugPass` 就能立刻把圆盘画出来。
2. **`Engine/Res/Shaders/hlsl/ray_trace/surfel_lighting.hlsl`**：
   - 只保留 `SurfelLightingResetCS`（清零 `_SurfelLighting`）与 `SurfelLightingUpdateCS`（空桩，待填光线追踪与 EMA 滤波）。
3. **`Engine/Res/Shaders/hlsl/Compute/surfel_gather.hlsl` & `surfel_query.hlsli`**：
   - 清空 `surfel_query.hlsli` 中 400 行的协方差矩阵拟合与 Guide 逻辑，只保留 `SampleSurfelIrradiance(world_pos, world_normal, out irradiance)` 函数签名（初始返回 `false` 和 `0`）。
   - `SurfelGatherCS` 调用该函数并写出 `float4(irradiance, valid ? 1.0 : 0.0)`。当返回 `false` (alpha=0) 时，`deferred_lighting.hlsl` 中的 `SampleSurfelIrradiance` 自动返回 `false`，场景光照回退到正常的 IBL/直接光，不会产生黑屏或脏数据。
4. **验证三个 Debug Shader**：
   - `surfel_disk.hlsl`、`surfel_coverage_debug.hlsl`、`surfel_tile_grid.hlsl` 保持现有渲染逻辑不变。

### Step 4：重写精简版 `SurfelGI.cpp`
将原本 2175 行的 `SurfelGI.cpp` 压缩到 **~450 行**以内，只保留：
1. `SurfelGIFeature` 构造与 Shader/Material 加载；
2. `SyncSceneSettings`：从场景 `ECS::SurfelGIComponent` 读取配置参数（完整保留所有 Inspector 调节项的同步）；
3. `EnsureGpuResources` / `EnsureCandidateResources`：创建上述 11 个基础 Buffer；
4. `SetComputeParameters`：绑定统一的常量与 Buffer；
5. `SurfelPlacementPass::OnRecordRenderGraph`：按顺序录制 `FramePrepare -> Maintenance -> GridBuild -> Coverage -> Spawn -> PrepareDrawArgs`；
6. `SurfelLightingPass::OnRecordRenderGraph`：绑定 `SceneRayTracingProxy` 并录制 `LightingReset`（按需）与 `LightingUpdate`；
7. `SurfelGIFeature::RecordGather`：录制 `SurfelGatherCS` 输出 `SurfelGI_VisibleIrradiance` 纹理；
8. `SurfelDebugPass::OnRecordRenderGraph`：**完整保留** Coverage Blit、3D 圆盘 `DrawProceduralIndirect`、16×16 Tile Grid Blit 与 FrameState 异步 Readback。

### Step 5：编译与基础 Debug 通路验收
完成上述清理后，执行 `cmake --build --preset build-debug` 并启动 Editor：
- [ ] 开启 `Debug Coverage`：画面中所有几何体表面呈纯黑（Coverage = 0），天空呈纯黑，无崩溃或 DX12 Barrier 报错；
- [ ] 开启 `Draw Screen Tile Grid`：画面叠加清晰的 16×16 洋红色像素网格；
- [ ] 开启 `Debug Draw Surfels`：当后续向 `_surfel_pool` 写入第一个测试 Surfel 时，屏幕上立即出现对应的 16 边形彩色圆盘，且在 Inspector 中切换 `Cascade / Irradiance / Sample Count / Update Age` 四个按钮时圆盘颜色按预期切换。
