# AiluEngine — 基础植被渲染 M1 ExecPlan

> 状态：COMPLETED（M1 全部实现并验证通过） | 基线：`902099bb` | 任务规模：中等，跨 Scene / Assets / Render / Shader，M1.1–M1.4 已一次性实现并通过编译与冒烟验收。

---

## 1. Purpose

为 AiluEngine 建立**基础且可持续演进的植被渲染管线（M1）**，在保持现有 `Scene`、`Renderer` 和 `StaticMeshComponent` 通用路径简洁性的前提下，打通从场景植被集群数据、CPU Chunk 剔除、`RenderFeature` / `RenderGraph` 多 Pass 绘制，到风场动画、TAA/SR 运动向量与延迟次表面透射着色的完整闭环。

同时通过 `multi_compile _ FOLIAGE_INSTANCED` 变体机制，让**手动摆放的少量 `StaticMeshComponent` 网格**与 **大范围 `FoliageChunk` 集群**共用同一份植被 Shader（`foliage_lit.hlsl`）与 `.alasset` 材质资产，避免后续 M2（Editor 笔刷 / `TerrainScatter` 导出）与 M3（GPU Compute 剔除 + `DrawIndexedIndirect`）阶段产生资产迁移或管线返工。

---

## 2. Scope / Non-goals

### Scope（M1 包含）
- **数据结构与组件**：紧凑 32 字节 GPU 实例结构 `FoliageInstanceData`、Chunk 分块结构 `FoliageChunk` / 品种描述 `FoliageLayer`、`ECS::FoliageComponent` 反射注册与场景序列化（`EntitySerializer` + `AssetReferences`）。
- **场景提取与缓存**：`SceneRenderPreparation` 提取 `FoliageComponent` 只读快照与修订号；`FoliageRenderer` 仅在数据修订变化时上传静态实例 `StructuredBuffer`。
- **渲染器扩展**：`FoliageRenderer : public RenderFeature` 注册到 `Renderer`，实现 CPU Chunk AABB 视锥 + 距离剔除，使用 `CommandBuffer::DrawIndexedInstanced` 调度 `ShadowCaster`（`82u`）、`GBuffer`（`182u`）、`MotionVector`（`452u`）及可选 `Wireframe`（`602u`）Pass。
- **植被着色与光照**：
  - `foliage_common.hlsli` + `foliage_lit.hlsl`（含 `GBuffer`、`ShadowCaster`、`MotionVector`、`DepthOnly` 4 个 Pass），支持 `ALPHA_TEST`、双面法线翻转、法线向上混合、顶点风场动画与远距离 Scale-out 淡出；
  - `deferred_lighting.hlsl` 利用 `_GBuffer3.a < 0.0` 哨兵接入植被次表面透射与 Wrap Diffuse 分支，不新增或修改现有 GBuffer MRT 格式。
  - 验证同一份植被材质可直接赋给普通 `StaticMeshComponent`（开启 `EMotionVectorType::kPerObject`）并在主相机与预览视口正常渲染。
- **Smoke 测试与构建验收**：新增 `FoliageRenderSmoke`（集成到 `Test/CMakeLists.txt`）与 Debug 全量构建验证。

### Non-goals（M1 不包含，留待 M2 / M3）
- 不实现 GPU Compute 逐实例视锥 / HZB 遮挡剔除与 `CommandBuffer::DrawIndexedIndirect` 多指令扩展（M3）。
- 不实现植被多级 LOD 网格数组与 Billboard 交叉面切换（M3）。
- 不实现 Editor 视口植被笔刷 UI、`TerrainScatter` 到 `FoliageComponent` 的自动化烘培接口与 Undo 命令（M2）。
- 不实现独立的 `.ailufoliage` 二进制 sidecar 文件格式与完整 `IAssetHandler` / `BuildAssetGraph` 接入（M1 数据暂随 `FoliageComponent` 或轻量容器持久化，待大场景侧车需求明确时在 M2 升级）。
- 不支持 Path Tracing（`RayTraceGI`）、软件光追 BVH/BLAS、`VoxelDebug` 与单株草独立物理碰撞 / 独立 Pick ID。

---

## 3. Architecture Constraints

1. **依赖方向**：`Engine` 不得依赖 `Editor`；`FoliageRenderer` 作为 `RenderFeature` 挂载于 `Renderer`，不将每株草注册为 `ScenePrimitive` 或 `ECS::Entity`，不向 `Scene` 堆砌渲染派生资源。
2. **RenderGraph 显式资源契约**：所有 Pass 在 `OnRecordRenderGraph` 中显式声明 `_gbuffers`、`_surface_primitive`、`_depth_target`、`_motion_vector_tex`、ShadowMap 及实例 `StructuredBuffer`（SRV）读写访问；空 Chunk 列表时跳过 Pass 注册或跳过无效 Draw；使用 RenderGraph 与 `Ref<GPUBuffer>` / `FrameResource` 既有生存期机制，不插入全局 CPU-GPU 同步等待。
3. **Stencil 与 MotionVector 契约**：
   - `FoliageGBuffer` 写入 `Stencil {Ref:1, Comp:Always, Pass:Replace}`，防止像素被天空/大气/体积云覆盖；
   - `FoliageMotion` 在 `MotionVectorPass` 之后（`452u`）以 `Load + ZTest LEqual` 覆写风场动态像素的运动向量，使用同一纯风场函数和 `_PrevWindTime` 重算 `prev_world_pos`；
   - 手动放置的风吹 `StaticMeshComponent` 需配置 `_motion_vector_type = EMotionVectorType::kPerObject`（否则 [CommonPasses.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Features/CommonPasses.cpp#L1159) 会跳过动态 MV 绘制）。
4. **寄存器与 GBuffer 契约**：
   - 走 `FOLIAGE_INSTANCED` 分支时**不**定义 `AL_SCENE_PRIMITIVE`，不引入 `primitive.hlsli`（`t16–t19`、`b0`）；实例缓冲绑定至独立槽位（如 `t20`），避免与标准材质贴图 `t0–t5` 冲突；
   - `_GBuffer3` 为 `kRGBAHalf`（FP16）：`a >= 0.0` 保持现有标准 PBR / 地形行为完全不变；`a < 0.0` 标识植被次表面分支，此时 `GBuffer2.rgb` 存 `SubsurfaceColor`（不再作为自发光叠加），`abs(GBuffer3.a)` 存透射强度，固定 `dielectric_specular = 0.04`。
5. **反射与代码规范**：
   - 遵循 `AGENTS.md` 命名规范（局部变量 `snake_case`，成员 `_snake_case`，静态变量 `s` 前缀，常量 `k` 前缀，类型/函数 `PascalCase`，行宽约 160 列）；
   - 新增反射头由 `AiluHeadTool` 正常扫描生成 `*/generated/*.gen.*`，严禁手工编辑生成文件；
   - 唯一允许的构建命令：`cmake --build --preset build-debug`（禁止 `build-develop`）；
   - 所有测试输出与图像捕获产物统一写入 `F:\AiluEngine\TestArtifacts\FoliageM1\<run-id>\`。

---

## 4. Relevant Files

### 现有文件（计划查阅/修改）
| 文件 | 预期动作 | 说明 |
|---|---|---|
| [ShaderFeatureInterop.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/ShaderFeatureInterop.h) | 修改 | 新增 `FoliageInstanceData`（32B）与对齐 `static_assert` |
| [RenderingData.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/RenderingData.h) | 修改 | 新增 `FoliageRenderInstance`、`SceneRenderData::_foliages`、`RenderViewContext::_foliage_renderer` |
| [Renderer.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/Renderer.h) / [Renderer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Renderer.cpp) | 修改 | 注册内置 `FoliageRenderer`，在 `PrepareSceneRenderData` / `CollectViewPasses` 调用准备与视图裁剪 |
| [SceneRenderPreparation.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/SceneRenderPreparation.cpp) (及对应 `.h`) | 修改 | 新增 `ExtractFoliages(const Scene &)` 提取 `FoliageComponent` 快照 |
| [Component.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Component.h) / `Scene.cpp` | 修改 | 引入与注册 `ECS::FoliageComponent` |
| [EntitySerializer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Scene/EntitySerializer.cpp) / `AssetReferences.cpp` | 修改 | 将 `FoliageComponent` 纳入序列化、`handled_component_types` 与依赖收集（注：缺漏会在构建实体文档时抛异常） |
| [deferred_lighting.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/deferred_lighting.hlsl) | 修改 | 在 `DeferredLightingPSMain` 与 `CalculateLightPBR` 接入 `_GBuffer3.a < 0.0` 植被次表面透射分支 |
| [Test/CMakeLists.txt](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Test/CMakeLists.txt) | 修改 | 注册 `FoliageRenderSmoke` 目标 |

### 计划新增文件
| 文件 | 用途 |
|---|---|
| `Engine/Inc/Scene/Components/FoliageComponents.h` | `FoliageLayer`、`FoliageChunk`、`ECS::FoliageComponent`（带 `ACLASS`/`APROPERTY` 反射） |
| `Engine/Inc/Render/Foliage/FoliageRenderer.h`、`Engine/Src/Render/Foliage/FoliageRenderer.cpp` | `FoliageRenderer`（`RenderFeature`）、`FoliageStagePass`、Chunk GPUBuffer 缓存与 CPU 裁剪提交 |
| `Engine/Res/Shaders/hlsl/foliage_common.hlsli` | 共用风场偏移、距离渐隐、叶片法线混合、表面初始化、GBuffer 透射打包 |
| `Engine/Res/Shaders/hlsl/foliage_lit.hlsl` & `.alasset` | 共用植被着色器（`GBuffer`、`ShadowCaster`、`MotionVector`、`DepthOnly`；支持 `ALPHA_TEST` 与 `FOLIAGE_INSTANCED`） |
| `Test/FoliageRenderSmoke.cpp` | M1 独立冒烟测试（组件序列化、Chunk 裁剪、RenderGraph Pass、逆光透射、风场 MV 与同材质手工摆件验证） |

---

## 5. Current Milestone & Sub-milestones

当前阶段：**M1 — 基础植被渲染闭环（已完成）**

### M1.1 数据结构、组件注册与序列化
- **目标**：完成植被组件数据模型、反射生成与场景序列化闭环，不涉及渲染。
- **核心任务**：
  1. 在 `ShaderFeatureInterop.h` 定义 32 字节 `FoliageInstanceData`（`_position`, `_packed_rot_seed`, `_scale`, `_packed_tint`）及打包/解包 CPU/HLSL 辅助函数。
  2. 新增 `FoliageComponents.h`，定义 `FoliageLayerDesc`（Mesh/Material `AssetRef`、`_cull_distance`、`_fade_range`、`_cast_shadow`、`_shadow_cull_distance`）、`FoliageChunkData`（`_bounds`、`_layer_index`、`_instance_offset`、`_instance_count`）及 `ECS::FoliageComponent`（`Vector<FoliageLayerDesc>`, `Vector<FoliageChunkData>`, `Vector<FoliageInstanceData>`, `_revision`, `_visible`, `_cast_shadow`, `_layer_mask`）。
  3. 接入 `Scene.cpp` 注册、`EntitySerializer.cpp`（读写与 `handled_component_types`）及 `AssetReferences.cpp` 依赖收集。
- **独立验证**：触发 `build-debug` 验证 `AiluHeadTool` 反射生成与引擎编译；编写/运行组件添加、复制与场景序列化往返测试。

### M1.2 植被着色与延迟次表面透射模型
- **目标**：完成共用植被 Shader 与 `deferred_lighting.hlsl` 透射分支，可先通过普通 `StaticMeshComponent` 在视口/Preview 直接目视验证着色效果。
- **核心任务**：
  1. 修改 `deferred_lighting.hlsl`（及所需 `lighting.hlsli` 重载/参数）：检测 `environment_data.a < 0.0` 时切换至 Foliage Subsurface 分支（Wrap Diffuse + View-Light Backlit Transmission，`dielectric_specular = 0.04`，`subsurface_color = gbuf2.rgb`，跳过自发光累加）。
  2. 编写 `foliage_common.hlsli`：统一 `ApplyFoliageWind`（根部锚定 + 世界空间相位主摆动 + 叶尖抖动）、距离 Scale-out 缩放到 0、`OrientSurfaceToFace` + `_NormalUpBlend`、以及 `PackFoliageGBuffer`。
  3. 编写 `foliage_lit.hlsl` 与对应 `.alasset`：提供 `GBuffer`（`Stencil Ref=1`、`Cull: Off`）、`ShadowCaster`（含 pancaking）、`MotionVector`（`_WindTime` / `_PrevWindTime` 双时间点）和 `DepthOnly` 4 个 Pass，全部声明 `//multi_compile _ ALPHA_TEST` 与 `//multi_compile _ FOLIAGE_INSTANCED`。
- **独立验证**：运行 Shader 编译检查与单棵手工放置草丛（`StaticMeshComponent` + `EMotionVectorType::kPerObject`）的逆光/阴影/风场运动渲染验证。

### M1.3 `FoliageRenderer`（`RenderFeature`）与 `Renderer` 接入
- **目标**：实现大范围 Chunk 实例渲染通道并与 `Renderer` / `RenderGraph` 完整对接。
- **核心任务**：
  1. `SceneRenderPreparation` 新增 `ExtractFoliages`，按实体生成只读快照与 `_revision` 追踪，提取到 `SceneRenderData::_foliages`。
  2. 实现 `FoliageRenderer`（参照 `TerrainRenderer` `Impl` 隔离模式）：
     - `PrepareResources`：按 `(scene_id, entity_identity)` 缓存 GPU `StructuredBuffer`（SRV），仅当 `_revision` 变化时重建/上传，并缓存对应源材质的 `CreateInstance()`（开启 `FOLIAGE_INSTANCED` 关键字，同步源材质属性版本）。
     - `PrepareView`：针对主相机和 `ShadowSet` 各视图执行 **Chunk AABB 视锥 + 距离剔除**（阴影视图额外受 `_shadow_cull_distance` 和 `ShadowCaster` layer 过滤），记录当前/上一帧 `_WindTime` 与 `_PrevWindTime`（不连续帧或视图重置时令 `prev = cur`）。
     - `AddRenderPasses` & `RecordStage`：注册 `FoliageShadows`（`82u`）、`FoliageGBuffer`（`182u`）、`FoliageMotion`（`452u`）、`FoliageWireframe`（`602u`），使用 `DrawIndexedInstanced` 绑定 Chunk 实例缓冲与偏移常量进行绘制。
  3. 在 `Renderer` 中注册 `FoliageRenderer` 并挂载各调用点。
- **独立验证**：全量 `build-debug` 编译通过，RenderGraph 校验与 DX12 InfoQueue 零警告/错误。

### M1.4 端到端 Smoke 测试与帧连续性验收
- **目标**：形成自动化回归门禁，覆盖性能特征、正确性与多模式兼容性。
- **核心任务**：
  1. 新增 `Test/FoliageRenderSmoke.cpp` 并接入 `Test/CMakeLists.txt`：
     - 构建含数千～上万草叶 Chunk 的测试场景 + 1 个手工摆放共用同材质的 `StaticMeshComponent`；
     - 验证超出 `_cull_distance` 的 Chunk 不被提交绘制；
     - 验证开启阴影、逆光方向光下草叶背面透射亮度的像素数值差异；
     - 验证开启 TAA/运动向量后，静态帧与连续风场帧的 `_CameraMotionVector` 数值非零且无 NaN；
     - 验证 `SceneRenderPreparation` 提取的 `ScenePrimitive` 数量不随植被实例数增长。
  2. 将测试图像与日志输出至 `F:\AiluEngine\TestArtifacts\FoliageM1\` 并按 `.agents/skills/ailu-render-frame-validation/SKILL.md` 完成分析。

---

## 6. Progress

- [x] **M1.1** 数据结构、组件注册与序列化
- [x] **M1.2** 植被着色与延迟次表面透射模型
- [x] **M1.3** `FoliageRenderer`（`RenderFeature`）与 `Renderer` 接入
- [x] **M1.4** `FoliageRenderSmoke` 与帧连续性/Debug 构建验收

---

## 7. Decision Log

| 日期 | 决策 | 依据与替代方案 |
|---|---|---|
| 2026-12-17 | **首版即拆出 `FoliageRenderer`（`RenderFeature`），不走 `StaticMeshComponent` 堆实体** | 项目明确存在大范围植被渲染需求；普通 `ScenePrimitive` 每帧构建 256B `PrimitiveData` 并在多视图 CPU 逐个遍历排序，且后续改数据/Shader 会造成场景与工具返工。 |
| 2026-12-17 | **M1 采用 CPU Chunk 剔除 + `DrawIndexedInstanced`，M3 再演进 GPU Culling + `DrawIndexedIndirect`** | `CommandBuffer::DrawIndexedInstanced` 现成可用；而 `DrawIndexedIndirect` 目前在 `CommandBuffer` 尚未暴露且 `D3DContext::ExecuteIndirect` 硬编码 `MaxCommandCount = 1u`。Chunk 级裁剪已足够支撑数万实例，不阻塞 M1 交付。 |
| 2026-12-17 | **同一份 `foliage_lit.hlsl` 通过 `//multi_compile _ FOLIAGE_INSTANCED` 兼顾 Chunk 与手工摆件** | 对标引擎内 `blender_dust.hlsl` 的 `PER_OBJECT_CB` 做法；默认分支走 `AL_SCENE_PRIMITIVE`，`FoliageRenderer` 用材质衍生实例开启 `FOLIAGE_INSTANCED`，实现一套材质/着色资产双路复用。 |
| 2026-12-17 | **使用 `_GBuffer3.a < 0.0` 哨兵接入延迟透射，不修改 GBuffer MRT 结构** | `_GBuffer3` 为 `kRGBAHalf`（FP16），标准材质写入正数 `dielectric_specular >= 0.0`。用负值区分植被分支并借用 `GBuffer2.rgb` 存透射色，零显存与带宽惩罚，零回归风险。 |

---

## 8. Surprises & Discoveries

以下为立项前静态代码核查确认的关键事实（执行各子步骤时须遵守）：

1. **`EntitySerializer` 严格白名单校验**：[EntitySerializer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Scene/EntitySerializer.cpp#L1199-L1235) 会遍历实体所有组件并与 `handled_component_types` 比对，未登记组件会直接抛出异常。
2. **手动摆件的 MotionVector 门槛**：[CommonPasses.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Features/CommonPasses.cpp#L1159) 中 `DynamicMotion` 只绘制含 `kPrimitivePerObjectMotion` 标志的物体；手动放置且带风场的 `StaticMeshComponent` 必须设置 `EMotionVectorType::kPerObject`。
3. **`DrawIndexedInstanced` 暂不支持外部 variant hash 覆盖**：[CommandBuffer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/CommandBuffer.cpp#L896-L914) 固定传 `UINT32_MAX`，因此 M1 采用 `FoliageRenderer` 内部缓存 `Material::CreateInstance()` + `EnableKeyword("FOLIAGE_INSTANCED")`（或顺手扩展该参数），避免污染用户源 `.alasset`。
4. **M3 间接绘制现状**：[D3DContext.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DContext.cpp#L3159) 已存在 `_draw_indexed_cmd_sig` 与 `ExecuteIndirect`，但当前 `MaxCommandCount` 固定 `1u`，作为 M3 扩展点保留，不在 M1 触碰。
5. **`AiluHeadTool` 嵌套命名空间约束**：反射头文件必须使用嵌套 `namespace Ailu { namespace ECS { ... } }`，若写为 C++17 `namespace Ailu::ECS` 会生成重复的 `Ailu::Ailu::ECS`。
6. **`Shader::ParserShaderProperty` 引号内逗号截断与 `_SamplerMask` 扩展**：[Shader.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Shader.cpp#L820) 原实现按首个 `,` 拆分属性显示名与类型，导致显示名带括号逗号的属性被判为 `kUndefined` 丢失；已修复为按闭合引号后的 `,` 拆分。同时在 [Material.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Material.cpp#L1936) 让 `foliage_lit` 复用标准贴图采样掩码与 `ALPHA_TEST` 切换逻辑。
7. **`Mesh` 顶点输入布局与 HLSL 寄存器约束**：`Mesh` 默认上传 `POSITION/NORMAL/TEXCOORD/TANGENT`（无 `COLOR` 流），风场权重使用高度比例 `local_pos.y / _HeightScale`；`_FoliageInstances` 显式绑定 `: register(t14)` 以避开材质贴图 `t0-t9`、GPU Scene/SH `t16-t19` 与 DDGI/Surfel `t22-t25`。

---

## 9. Validation

- **编译与代码生成（每阶段收尾执行）**：
  ```powershell
  cmake --build --preset build-debug
  ```
- **Smoke 测试执行（产物输出至独立盘目录）**：
  - `FoliageRenderSmoke` 输出路径：`F:\AiluEngine\TestArtifacts\FoliageM1\<run-id>\`
  - 重点检查项：
    1. Debug 构建与 `AiluHeadTool` 反射生成零错误；
    2. DX12 InfoQueue / RenderGraph 验证零资源状态与屏障错误；
    3. 远距离 Chunk 剔除生效、`ScenePrimitive` 计数解耦、逆光透射像素断言通过、风场 MV 与 TAA 帧连续性正常。

---

## 10. Outcomes

### 已完成修改与新增文件
- **数据结构与 ECS 组件**：`Engine/Inc/Render/ShaderFeatureInterop.h`（32B `FoliageInstanceData`）、`Engine/Inc/Scene/Components/FoliageComponents.h`（及其 `generated/FoliageComponents.gen.*`）、`Engine/Src/Scene/FoliageComponents.cpp`（`BuildFoliageChunks` 与打包函数）、`Engine/Inc/Scene/Component.h`、`Engine/Src/Scene/Scene.cpp`、`Engine/Inc/Assets/Documents/SceneDocuments.h`、`Engine/Src/Assets/AssetDocument.cpp`、`Engine/Src/Scene/EntitySerializer.cpp`、`Engine/Src/Assets/AssetReferences.cpp`、`Engine/Src/Assets/PrefabAsset.cpp`。
- **渲染器与材质/着色**：`Engine/Inc/Render/RenderingData.h`、`Engine/Src/Render/SceneRenderPreparation.h` / `.cpp`（`ExtractFoliages`）、`Engine/Inc/Render/Foliage/FoliageRenderer.h`、`Engine/Src/Render/Foliage/FoliageRenderer.cpp`、`Engine/Inc/Render/Renderer.h` / `Engine/Src/Render/Renderer.cpp`、`Engine/Src/Render/Shader.cpp`、`Engine/Src/Render/Material.cpp`。
- **Shader 与资产**：`Engine/Res/Shaders/hlsl/lighting.hlsli`、`Engine/Res/Shaders/hlsl/deferred_lighting.hlsl`、`Engine/Res/Shaders/hlsl/foliage_common.hlsli`、`Engine/Res/Shaders/hlsl/foliage_lit.hlsl`、`Engine/Res/Shaders/hlsl/foliage_lit.alasset`、`Engine/Res/assetdb.alasset`。
- **测试**：`Test/FoliageRenderSmoke.cpp`、`Test/CMakeLists.txt`。

### 验证证据
- 全量 Debug 构建：`cmake --build --preset build-debug` 返回 `0`。
- `FoliageRenderSmoke` 目标构建并执行通过（`BUILD_EXIT=0`, `SMOKE_EXIT=0`），产物目录：`F:\AiluEngine\TestArtifacts\FoliageM1\run_20261217_163830\`。
  - `FoliageRenderSmoke-report.json`：`total_chunks=4, visible_chunks=2, visible_instances=2500, scene_primitives=1, green_gbuffer_pixels=12064, nonzero_mv_pixels=11740, sss_on_green=9548.764, sss_off_green=7768.915`。
  - `D3D12Validation.json`：`completed=true, frames=10, errors=0`（295 条消息，0 错误）。
  - 验证覆盖：Debug 构建、实体序列化往返、`cull_distance` 剔除、`ScenePrimitive` 计数解耦、GBuffer/Final 像素与有限值、风场连续帧运动向量、逆光次表面透射增量及 D3D12 零错误。
- **M2/M3 衔接说明**：[Doc/architecture/rendering.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/rendering.md) 可在后续整合植被渲染长期架构节时补充 `FoliageRenderer` 章节；M2 将承接 Editor 植被笔刷与 `TerrainScatter` 导入，M3 将演进 Compute 剔除 + `DrawIndexedIndirect`。
