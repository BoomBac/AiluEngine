# M2 — Terrain Rendering & Physics

## Purpose / Scope

将 M1 地形接入 Graph-only raster 与现有 Jolt physics。先保证正确性，再让后续 Authoring 可提交新版本；CPU Patch Selection 是 M6 的参考基线。M2 内分 A（raster）、B（physics）、C（集成），可分别实现但 C 必须统一通过。禁止恢复遗留 direct-command 路径或提前写 GPU quadtree。暂不实现复杂材质、GI/RT geometry、实时雕刻。

## Relevant Files

读取 `Doc/architecture/{terrain,rendering,render-graph,rhi-dx12,threading,physics3d}.md`（terrain 若 M1 已创建）。检查 `Engine/Src/Render/SceneRenderPreparation.*`、`RenderingData.h`、`Renderer.cpp`、`ShadowSystem.*`、`DrawSubmission.*`，定位实际 GBuffer、Depth、ShadowCast、MotionVector、Editor ID/Picker passes 及 RenderFeature registration。旧 `GpuTerrain.*` 与 `gpu_terrain*.hlsl` 仅参考。物理：`Physics3DSystem.*`、`Physics3DWorld.*`、`Physics3DInternal.h`、`Physics3DTypes.h`。现有 `Physics3D*Smoke`、`RenderPathContractSmoke`、`EditorPickingAcceptance`、render-frame validation skill。

## Implementation A — Raster

### 1. Scene extraction / resource ownership

- SceneRenderPreparation 的当前 scene/frame 数据提取 enabled/visible terrain instances，保存 full entity identity、asset snapshot owner、world translation、bounds、material refs、revision/instance epoch。参照 ScenePrimitive 的身份契约，不将每个 Patch 当 ECS entity 或持久 static mesh。
- Renderer-owned 缓存：以 asset stable slot/identity + revision 管理 R32_FLOAT height texture、RGBA8_UNORM weight texture、必要 min/max/error 数据及 layer bindings；相同资产共享；per-view visible patch buffer 独立（main、secondary、probe、shadow）。View/frame 借用不得跨 frame，延迟 command capture 持有安全资源引用并随 fence 退役。禁用或卸载 scene/asset、场景克隆和 frame-in-flight replacement 均能正确释放。
- 初版允许全量 CPU → GPU upload on asset revision change，仅用现有 RHI texture/upload command。读取时确认 upload ready，未 ready 可保留 last complete revision（明确 pending），不可把 uninitialized SRV 绑定给 draw。禁止每帧重传 height/weight。M3 在编辑后可验证 dirty/refresh，M6 才进一步优化上传。
- 首选可复用的几何阶段接入点，在现有 RenderPass/RG 中记录 terrain draw；不把 Terrain 作为 deferred lighting 之后的 overlay。`GpuTerrain` 旧 reflected setting 仅保留兼容或明确弃用（如果删除需证明旧引用不存在）；不能使其全局参数覆盖资产。先检查当前 shader variant、materials、picking 和 render pipeline 注册方式，再决定最小 API 落点。禁止把 Terrain 特例到处散落。

### 2. Patch / LOD 数据模型

CPU 计算静态 min/max bounds + 几何误差，每视图遍历。推荐规则 Grid 16×16 cells（17² verts），所有 patch 共享一个 vertex grid；index variant 可复用（边缘 stitching）。Patch 描述只含 grid origin（整数 cell index）、stride/LOD、terrain instance index、edge mask；物理尺寸来自 asset spacing，避免 hard-coded kNodeWidth。

```cpp
struct TerrainPatch
{
    Vector2u _cell_origin;
    u32 _lod; // stride = 1u << lod; finest 0
    u32 _edge_mask; // coarse neighbor per L/R/T/B, documented bits
    u32 _terrain_index;
};
```

Patch 覆盖 16*stride cells。对非方形地形，用可整除的方形根节点集合（边长为较短轴或更小的 2 次幂），不能生成超边界 patch。Lod 最大值由尺寸/patch resolution 计算。CPU 先选 parent/children，再协调相邻差不超过 1；遮挡/视锥裁剪放在邻居关系确定之后，防止可见边界被错误 stitched。节点 AABB 从所有覆盖源采样的 min/max（含边界）与 translation 得出，不能仅取角点或平均值。MinMax 用 CPU 先构建；M6 才考虑 GPU。

LOD 建议 geometric error：对 node coarse Grid 的同样三角形插值，与其覆盖的原始 height samples 比较，取最大绝对误差；必要时保守包含 child max。可先简单 brute precompute 在 revision 更新时，不能每 view/frame 重建。透视投影 error_px ≈ error_m * viewport_height / (2*tan(fov_y/2)*max(near_distance,epsilon))，distance 使用 camera 到 node AABB 保守距离；正交 error_px = error_m * viewport_height / ortho_height。若 error_px > `_lod_error` 且可细分则 split。相机在 node 内/near crossing 优先细分；正交 shadow 用 shadow view 投影尺度，不借主相机的可见性。允许 initial fixed LOD debug override 验证，但生产路径必须实际选择 LOD。

- LOD seam：首选 edge stitching 或细边奇数 vertex 高度取粗边相邻端点线性插值（实际位置/顶点序列一致）；只在 coarse neighbor 的边调整细顶点，四角保持原点。不要用裙边遮挡来冒充无裂缝。至少相邻 LOD 差 ≤1；shadow/depth 等 pass 共享同一 view 的 seam 参数。
- CPU selector 返回 bounded list；容量可由最细 patch 上限算出（每 instance）。检查多实例总量/资源预算，超限明确 fail 或按策略整体降低 LOD，不静默丢 patch 产生洞。统计 roots、visible patches、triangles、LOD histogram、cull reason。无重复/重叠、无超界、无非有限 AABB。
- VS 按整数 cell index `Load` R32 height（细级严格对应 source），不要 use linear wrap。需要跨 seam 求邻点时 clamp 到 valid cell；地表法线中心差分（one-sided 边界），切线基一致。几何 normal/query 与 smooth shading normal 区分。共享 shader 函数供 raster depth/ID/shadow。

### 3. 材质/RenderGraph 路径

四层 PBR：每层 albedo（sRGB decode）、normal（linear）、mask/roughness（linear）；world/local meter tiling = local_xz/tile_size；WeightMap cell-centered linear clamp。使用现有 shader binding/material conventions；如不同尺寸 texture 不适合 TextureArray，首版独立绑定四层固定 slots，缺省使用 engine fallback。不得把四层材质制作成 per-patch Material。加权 albedo、roughness、AO/metal 按现有 GBuffer 约定，normal 在相同 tangent/world basis 加权后 normalize，zero vector fallback；不要错把 normal map 当 sRGB。Shader 变体保留现有打包/反射/PSO artifact 流程。

- GBuffer/depth：terrain 写和普通 opaque 一致的目标与深度，参与 lighting、遮挡、fog。若存在 depth prepass/HiZ，确认 terrain 在用于其深度的正确阶段。每个 pass 声明实际读取 height/weight/patch/material textures 和写入目标；避免 RG 只记录 color/depth 忘了 VS SRV。
- Shadow：各 shadow view 使用该 view 的 frustum/LOD/patch list，必要时为近影子设保守细分；测试主相机看不到但能投影的地形。Shadow caster flags 生效；同一 geometry path，不能用主相机 list。
- Scene view / Game view / probe raster 等实际支持的视图明确声明；path tracing 不支持时返回可观察 capability/reason，不展示假 geometry；现有非地形场景行为保持。
- Picking：已有 ID buffer 写完整 entity mapping（非 runtime index 裸值）；CPU terrain raycast 可辅助 brush/pick，但对象遮挡与 editor selection 必须遵循现有选取语义。
- Motion/temporal：静态 terrain 提供正确 camera/object motion（平移变化使用前一 transform），revision/LOD 变化无法可靠对应历史时按当前 renderer 约定 invalidate history/reactive；至少不得把无效 motion 当作正常。若某 temporal view 不支持，明确降级并记录，而不是默默产生鬼影。Camera cuts、scale invalidate 走现有机制。

## Implementation B — Physics

### 4. Jolt HeightField 适配

引擎文档确认 SDK 5.6.0。上游参考：[HeightFieldShapeSettings 5.6.0](https://jrouwe.github.io/JoltPhysicsDocs/5.6.0/class_height_field_shape_settings.html)、[HeightFieldShape.cpp v5.6.0](https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/Jolt/Physics/Collision/Shape/HeightFieldShape.cpp)。实际链接版本在 `Scripts/cmake/Jolt.cmake` 核验。构造输入 row-major `height[z*N+x]`、`offset`、`scale=(dx,1,dz)`。SDK 使用 h00—h11 对角线；129² 输入会内部补齐到 block size 并用 no-collision padding；用真实 SDK 验证边缘，不手动把 129 裁成 128 或复制多余碰撞 cell。对于不方形整体，以方形逻辑 Tile 构造。

首选 **每个 Terrain 实例一个静态 body，内部一个或多个 tile HeightFieldShape**，尽量复用现有 full Entity→body、query filter、contact 生命周期。如果 StaticCompoundShape 可承载 heightfield，多个 tile 构造 compound，dirty tile 重建 shape 并在 safe point 替换 body/compound，未改 tile shape 复用。先写 SDK 小 smoke 证明合法（shape creation、compound raycast、seam contact）；不能假设上游 API 一定满足本 wrapper。若不成立，记录 decision，使用最小的 internal tile body mapping（full Entity+tile key），统一映射 owning Entity，定义 query tie 与 contact pair 聚合；不得破坏原有 rigidbody mapping 或产生重复 gameplay event。必要时单 shape 小地形作为临时 oracle，不能以临时方案跳过 M2 的 tile collision 交付。

- TerrainComponent collision 是静态几何，不需要创建第二个可编辑 Collider/CRigidBody 持有高度数据；Physics3DSystem 识别有效 terrain candidate，同一实体若另有 dynamic/kinematic body 或普通 collider，首版明确冲突错误（或文档化可支持的既有规则，禁止默默覆盖）。使用已有 body filters/layers（default static layer，支持既有 query filter/trigger 约定）；公开 query 返回 owner full Entity 而非 subshape 裸 handle。
- SDK 量化不是精确 float32。先选较高 bits（例如 16，真实可用范围查 SDK），测 raycast height/normal 与 canonical Query 误差；对边界独立量化引起的微小台阶也必须测，不凭高 bits 宣称绝对无缝。可用共享范围、误差约束或适当 tile policy；若无法满足精度，明确拒绝该资产或记录降级，不无声发布 ready。正常 1024m fixture 的实测目标 ≤ 0.02m height/接缝差，flat/plane 更严格；极端高度范围用明确上限/诊断，不能伪造 2cm 保证。
- SDK calls 在 Physics3DWorld 私有实现内，core Terrain headers 不 include Jolt。构建候选 shapes 期间保留旧 body，不阻塞 contact callback；已有 structural sync safe point 安装并记录 applied revision + transform epoch。多个 tile commit 应在同一安全点完成，不让不同版本 tile 混合为 ready。失败保留 last valid shape（若 instance 已删除则移除），报告 failed/stale。运行时初次启用可同步安装以便 Play start；如果 pending，明确禁止依赖该地形的测试开始。
- Physics stepping 与 edit/sim/play/scene retire 复用现有生命周期，禁止由 render/automation thread 操纵 world。Scene clone 创建独立 body，不共享 world；禁用/删除及时清理；terrain shape cache release 在 SDK runtime teardown 前。非有限/非法 transform 不建立 body。碰撞分辨率不随 view/LOD 改变。

## Implementation C — Integration / diagnostics

提供 minimal `TerrainRuntimeStatus`（可从系统汇总，无需新 global service）：asset revision、CPU hash、render uploaded/ready revision、last recorded revision/view id（若尚未被渲染不可用）、collision applied revision、instance epoch、states/errors、patch/tiles stats。M4 直接使用此状态。支持相同 GUID 多 terrain scene，热替换 source candidate 时所有有效实例派生数据刷新；不要求 source update 与 GPU/physics 同步完成，状态必须精确。

准备程序化 fixture（M1 API）：flat、saddle、斜坡、含负值/山峰/材质边界的 1025²；两个 terrain asset / 同 asset 两实例；tile seam 与 shadow offscreen。用现有 render validation skill 取同相机 frame captures（GBuffer/Depth/Final、LOD debug、影子/ID 等实际适用目标），对照 CPU query/geometry expected 与真实图像。不要只以截图传输成功判通过。

## Validation / Acceptance Criteria

| ID | Case | Pass 条件 |
|---|---|---|
| M2-A1 | CPU patch oracle | finest 固定 LOD 覆盖所有 cell；任意 view selection 无洞/重叠/超界；邻接 LOD 差≤1，统计确定；正交/透视/近远切换正确 |
| M2-A2 | seam and bounds | 所有 coarse/fine edge case 的细边高度/位置与粗边线一致（fixture ≤1e-4m），实际 wireframe/深度/移动相机截图无裂缝；高峰不被错误 cull |
| M2-A3 | raster/material | flat/plane/saddle/负高度正确；四层纯色与权重混合的 GBuffer 数值/视觉通过，光照/阴影/普通 Mesh 遮挡正确；R32 height 无归一化误用 |
| M2-A4 | view contract | Scene/Game/camera 多视图、shadow offscreen caster、object picking/ID、depth 与 temporal motion 的支持路径有实际证据；不支持路径可观察；无跨 view patch 覆盖 |
| M2-A5 | Jolt oracle | CPU-only 实际 SDK tile/compound 创建成功；采样 grid + non-diagonal point raycast height（1024m fixture ≤2cm），边界/最外圈无 holes/额外几何；sphere/capsule 穿越 tile seam 无卡住或穿透；坡面落体行为合理 |
| M2-A6 | lifecycle and update | publish 新 height→render+physics 各自 ready；重复修改、禁用、删除、Play/Stop、场景切换和共享资产实例无悬垂；dirty tile 不漏，未改 tile shape 复用；失败保留旧 valid state 并可观测 |
| M2-A7 | Graph/RHI | capture 中每个实际访问有 RG declaration；DX12 Debug Layer 无新增错误、无 UAF/unsafe release；非 terrain scene 和相关 physics/render smoke 通过 |
| M2-A8 | build/package | 阶段 Debug build；Player native payload 与 shader artifact closure 正确，至少用现有 package test 证明地形可渲染/碰撞（若环境需完整 Player，按最小方式验证）；无 Editor-only dependency |

记录样例 camera、frame count、height range、碰撞量化/接缝误差、渲染支持矩阵与图片路径。更新 terrain/rendering/physics architecture 实际实现。
2026-12-05本轮授权仅M2：所有AC通过后更新[m2-validation.md](m2-validation.md)并STOP，不自动进入M3；后续需要新的用户指令。
