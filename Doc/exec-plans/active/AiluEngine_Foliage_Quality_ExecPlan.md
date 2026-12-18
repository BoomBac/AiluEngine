# Foliage Rendering Quality (P0 / P1) ExecPlan

## Purpose

在不重写 `FoliageRenderer` 整体 GPU-Driven 架构的前提下，通过 P0（着色修复、参数接通、淡出与模糊修正）与 P1（材质通道扩展、保覆盖率 Mipmap、顶点级分层风场与法线重构、屏幕空间接触阴影）四个可独立验证的阶段，系统性消除当前植被渲染的常见瑕疵并显著提升近景与中景写实度。

## Scope / Non-goals

- **Scope（P0 + P1）**：
  - **M1 (P0)**：接通 `FoliageComponent` 的 `_wind_strength` 与 `_wind_direction`；用屏幕空间 Dithered Fade 替代模型整体缩小淡出；激活 `FoliageInstanceData::_packed_tint.a` 双色变体与世界空间 Macro Noise；补充 `foliage_lit.hlsl` 掠射角几何法线保护；修正直射透射在全阴影处的过度漏光及 DDGI/StaticProbe 启用时的背面间接天光丢失；修复 `ssao.hlsl` 中 `BilateralBlur` 的单通道法线偏差与缺失深度权重问题。
  - **M2 (P1-A)**：为 `foliage_lit.hlsl` 增加 `_MaskTex`（`R=AO, G=Roughness, B=Thickness`）与正背面差异化着色（背面色偏/粗糙度偏移），并在 `TextureImporter.cpp` 与采样阶段引入 Coverage-Preserving Alpha Mipmap 支持，解决远景植被因 Mip 平均而“变秃/消失”的问题。
  - **M3 (P1-B)**：打通 `Mesh::_colors` 到 GPU `VertexBuffer` 的可选 `COLOR` 流，通过关键字 `FOLIAGE_VERTEX_COLOR` 为 `foliage_lit.hlsl` 提供分层风场权重（树干/枝条/叶片颤动/烘焙 AO），并在顶点着色器中同步重构风弯后的法线与切线。
  - **M4 (P1-C)**：在 `DeferredLightingPass` 之前新增可选的 `ContactShadowPass`（RenderFeature 或内置 Pass），为不投射 CSM 阴影（`_cast_shadow = false`）的密集草丛与近景叶簇提供贴地接触阴影。
- **Non-goals（留待 P2 后续独立 ExecPlan）**：
  - 不实现 GPU Compute 逐实例视锥/HZB 剔除与 `ExecuteIndirect`。
  - 不实现 Multi-LOD 网格切换与 Octahedral Impostor。
  - 不改造 `SceneRayTracingProxy.cpp` / `SurfelPlacement.cpp` 将植被纳入 BLAS/TLAS。
  - 不实现地形-植被运行时地表颜色自动融合（需要跨 `TerrainRenderer` 共享贴图或烘焙通道）。

## Architecture constraints

1. **常量缓冲与互操作布局**：
   - `FoliageRenderer` 走 `CBufferPerObjectData`（非 `AL_SCENE_PRIMITIVE` 路径）。扩展 `CBufferPerObjectData` 时**必须复用现有的 `float _cbo_paddings[10]`**（[ShaderInterop.h#L230-L240](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/ShaderInterop.h#L230-L240)），保持 256 字节对齐与总大小不变。
   - 保持 `FoliageInstanceData`（32 字节）结构不变（[ShaderFeatureInterop.h#L90-L131](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/ShaderFeatureInterop.h#L90-L131)）。
2. **Material `_SamplerMask` 约定**：
   - [Material.cpp#L1953-L1993](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Material.cpp#L1953-L1993) 仅为 7 个 `StandardMaterialProperty`（`kAlbedo/kNormal/kEmission/kRoughness/kMetallic/kSpecular/kAnisotropy`）维护 `_SamplerMask` 位标志。新增纹理属性（如 `_MaskTex`）时，需同步决定：要么默认绑定 `"white"` 贴图（全 `1.0` 乘法恒等，无需改 `_SamplerMask`），要么在 `Material.h`/`Material.cpp` 中显式维护新 bit 位；**严禁只加 HLSL `Texture2D` 并用未定义的 `_SamplerMask` 位判断**。
3. **Vertex Input Layout 兼容性**：
   - [Mesh.cpp#L666-L712](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Mesh.cpp#L666-L712) 当前仅上传 `POSITION / NORMAL / TEXCOORD0 / TANGENT`，未上传 `_colors`。若 Shader 无条件声明 `float4 color : COLOR`，没有顶点色流的网格（包括 `Test/FoliageRenderSmoke.cpp` 中的 `CreateGrassTuftMesh()`）会与 PSO InputLayout 不匹配。必须使用 `multi_compile _ FOLIAGE_VERTEX_COLOR` 按需启用。
4. **RenderGraph 与资源生命周期**：
   - 所有新增 RenderPass（如 Contact Shadow）必须通过 `RDG::RenderGraphBuilder` 显式声明 `Read` / `Write`，不可绕过 RenderGraph 或引入隐式全局可变状态。
5. **构建与产物规则**：
   - 构建仅使用 `cmake --build --preset build-debug`（及单目标 `--target FoliageRenderSmoke` 快速验证，最终执行全量 `build-debug`），禁止使用 `build-develop`。
   - 测试输出与截图统一写入 `F:\AiluEngine\TestArtifacts\foliage-quality\<milestone>\` 下的全新目录（每次运行 `FoliageRenderSmoke` 需使用空/新目录）。
   - `Test/FoliageRenderSmoke.cpp` 的全部断言和 `D3D12Validation.json` 零错误检查必须在每个 Milestone 结束时保持 PASS。

## Relevant files

- `Engine/Inc/Render/ShaderInterop.h`（`CBufferPerObjectData`）
- `Engine/Inc/Render/ShaderFeatureInterop.h`（`FoliageInstanceData`）
- `Engine/Src/Render/Foliage/FoliageRenderer.cpp`（批处理数据填充、关键字启用、Pass 调度）
- `Engine/Src/Render/SceneRenderPreparation.cpp`（`PrepareFoliages` 提取逻辑）
- `Engine/Res/Shaders/hlsl/foliage_common.hlsli`（`ApplyFoliageWind`、`FoliageDistanceFade`、`DecodeFoliageInstance`）
- `Engine/Res/Shaders/hlsl/foliage_lit.hlsl`（GBuffer / ShadowCaster / MotionVector / DepthOnly）
- `Engine/Res/Shaders/hlsl/deferred_lighting.hlsl`（次表面解包、DDGI/StaticProbe 间接透射）
- `Engine/Res/Shaders/hlsl/lighting.hlsli`（`EvaluateFoliageTransmission`）
- `Engine/Res/Shaders/hlsl/Compute/ssao.hlsl`（`BilateralBlur`）
- `Engine/Inc/Render/Material.h`, `Engine/Src/Render/Material.cpp`（仅 M2 若扩展 `_SamplerMask` 时）
- `Engine/Src/Assets/TextureImporter.cpp`（M2 Coverage-Preserving Mipmap）
- `Engine/Src/Render/Mesh.cpp`, `Engine/Res/Shaders/hlsl/input.hlsli`（M3 可选 `COLOR` 流）
- `Engine/Inc/Render/Features/CommonPasses.h`, `Engine/Src/Render/Features/CommonPasses.cpp` / `Engine/Src/Render/Renderer.cpp`（M4 Contact Shadow）
- `Test/FoliageRenderSmoke.cpp`（回归测试与新断言补充）

## Current milestone

M1 (P0) — 已完成并通过验证；下一步 M2 (P1-A) 待开始。

## Progress

- [x] M1 (P0): 风场覆盖、Dither 淡出、变体着色、法线保护、透射修正与 SSAO 双边模糊修复
  - `CBufferPerObjectData` 接通 `_FoliageWindOverride`（`FoliageRenderer` 主相机与阴影批次均写入 `FoliageComponent::_wind_strength` 与归一化 `_wind_direction.xz`）；`ApplyFoliageWind` 使用乘法倍率，非 instanced 路径保持原行为。
  - `DecodeFoliageInstance` 移除 `* decoded.fade` 几何缩放；`foliage_lit.hlsl` 的 GBuffer/MotionVector 增加 `fade` 插值并经 `ApplyFoliageDitherClip`（静态 IGN）裁剪。
  - 新增 `_SecondaryAlbedoColor`、`_TintVariationStrength`、`_MacroNoiseScale`、`_MacroNoiseStrength` 材质属性（默认值保持向后兼容），激活 `tint.a` 双色变体与世界空间值噪声 Macro Noise。
  - `FoliageGBufferPSMain` 增加掠射角屏幕导数几何法线保护（双面法线朝 `view_dir` 对齐）。
  - `lighting.hlsli` 直射透射阴影漏光下限 `lerp(0.30, 1, shadow_atten)` → `lerp(0.06, 1, shadow_atten)`；`deferred_lighting.hlsl` 为植被次表面在命中 GI 路径时补充 `-normal` 间接采样并按 `subsurface_strength * 0.35` 累加。
  - `ssao.hlsl` 的 `BilateralBlur` 改用 `UnpackNormal` 三维法线点积 `pow(..., 8)` 与线性深度差权重；`SSAO.cpp` 为 BlurX/BlurY 绑定 `_CameraDepthTexture` 并在 RenderGraph 显式声明 depth Read。
- [ ] M2 (P1-A): `_MaskTex`（AO/Roughness/Thickness）、正背面差异着色与 Coverage-Preserving Mipmap
- [ ] M3 (P1-B): 可选 `COLOR` 顶点流分层风场与法线/切线弯曲重构
- [ ] M4 (P1-C): Screen-Space Contact Shadows Pass

---

## Milestone Details

### M1 (P0): 核心着色修复、风场接通与淡出/模糊优化

**目标**：在不修改资产格式与顶点布局的前提下，修复已有 Bug 与明显视觉瑕疵。

#### 实现清单

1. **接通 `FoliageComponent` 的 `_wind_strength` 与 `_wind_direction`**
   - **修改 `Engine/Inc/Render/ShaderInterop.h`**：
     在 `CBufferPerObjectData` 中将 `float _cbo_paddings[10];` 替换为：
     ```cpp
     float4 _FoliageWindOverride; // x = strength_scale, y = dir.x, z = dir.z, w = override_active (>0.5)
     float  _cbo_paddings[6];     // 保持 256-byte 对齐不变
     ```
     在 C++ 侧加静态断言 `static_assert(sizeof(CBufferPerObjectData) == 256u);`（若无请确认结构体对齐）。
   - **修改 `Engine/Src/Render/Foliage/FoliageRenderer.cpp`**：
     在 `PrepareView` 的主相机 Batch 与 Shadow Batch 构造处，将 `instance._wind_strength`（作为材质 `_WindParams.x` 的倍率，默认 `1.0f`）和归一化后的 `instance._wind_direction.xz` 写入 `batch._per_obj_data._FoliageWindOverride = Vector4f(instance._wind_strength, dir_x, dir_z, 1.0f);`。
     > **关键约束**：`_wind_strength` 必须是**乘法倍率**（`effective_strength = _WindParams.x * _FoliageWindOverride.x`），不可直接覆盖 `_WindParams.x`；否则默认值 `1.0f` 会导致原设定为 `0.15~0.22m` 振幅的场景风力暴增 4~6 倍。
   - **修改 `Engine/Res/Shaders/hlsl/foliage_common.hlsli`**：
     在 `ApplyFoliageWind` 中，当 `_FoliageWindOverride.w > 0.5f` 时，使用 `wind_strength = _WindParams.x * max(_FoliageWindOverride.x, 0.0f)` 和 `wind_dir = _FoliageWindOverride.yz`（长度过小时回退 `_WindDirection.xz`）；非 `FoliageRenderer` 路径（如 `StaticMeshComponent` 使用 `foliage_lit`）因未启用 `FOLIAGE_INSTANCED` 或走 `PrimitiveData`，`_FoliageWindOverride.w` 为 `0`，自动保持原有 `_WindParams` / `_WindDirection` 行为。

2. **用 Screen-Space Dithered Fade 替代模型缩放淡出**
   - **修改 `Engine/Res/Shaders/hlsl/foliage_common.hlsli`**：
     在 `DecodeFoliageInstance` 中，将 `const float3 scaled = local_pos * inst._scale * decoded.fade;` 改为 `const float3 scaled = local_pos * inst._scale;`（**不再缩小几何体**）。
   - **修改 `Engine/Res/Shaders/hlsl/foliage_lit.hlsl`**：
     - 在 `FoliagePSInput` 和 `FoliageMotionPSInput` 中新增 `float fade : TEXCOORD5;`（`FOLIAGE_INSTANCED` 下赋值 `inst.fade`，否则为 `1.0f`；`ShadowCaster` 保持 `fade = 1.0f`）。
     - 新增共享辅助函数 `ApplyFoliageDitherClip(float2 pixel_pos, float fade)`：
       - 当 `fade >= 0.999f` 时直接返回（零额外开销，不影响近景像素和 `FoliageRenderSmoke` 近景区域）；
       - 当 `fade <= 0.001f` 时 `clip(-1.0f)`；
       - 否则用 Interleaved Gradient Noise：`frac(52.9829189f * frac(dot(pixel_pos, float2(0.06711056f, 0.00583715f))))` 计算阈值 `noise`，执行 `clip(fade - noise)`（若需配合 TAA 可加入 `(_FrameIndex & 7u)` 相位偏移，或先用静态 IGN 保持静止帧稳定，视 TAA 表现决定）。
     - 在 `FoliageGBufferPSMain` 与 `FoliageMotionPSMain` 的 `ALPHA_TEST` 检查之后调用 `ApplyFoliageDitherClip(input.position.xy, input.fade)`（注意不依赖 `ALPHA_TEST` 宏，无 Alpha 贴图的草簇同样平滑淡出）。

3. **激活 `tint.a` 双色变体与世界空间 Macro Noise**
   - **修改 `Engine/Res/Shaders/hlsl/foliage_common.hlsli` 与 `foliage_lit.hlsl`**：
     在 `foliage_lit.hlsl` 的 `//Properties` 和 `PerMaterialCBufferBegin` 中（注意放置到已有字段末尾或填充槽位，不要破坏常量布局对齐）新增：
     - `float4 _SecondaryAlbedoColor;`（默认 `(1, 1, 1, 1)`）
     - `float _TintVariationStrength;`（默认 `0.0f`）
     - `float _MacroNoiseScale;`（默认 `0.08f`）
     - `float _MacroNoiseStrength;`（默认 `0.0f`）
     在 `FoliageGBufferPSMain` 中：
     - 用 `input.tint.a`（来自 `_packed_tint` 最高字节）与 `_TintVariationStrength` 在 `1.0` 和 `_SecondaryAlbedoColor.rgb` 之间插值，再乘以 `input.tint.rgb`；
     - 当 `_MacroNoiseStrength > 0.0f` 时，对 `input.world_pos.xz * _MacroNoiseScale` 计算轻量 2D 值噪声/梯度噪声并做 `lerp(1.0f - _MacroNoiseStrength, 1.0f + _MacroNoiseStrength, n)` 调制 `albedo.rgb`。
     - **默认值为 `0.0f` 可保证所有既有材质与 `FoliageRenderSmoke` 的像素结果严格向后兼容**。

4. **掠射角几何法线保护（对齐 `defered_standard_lit.hlsl`）**
   - **修改 `Engine/Res/Shaders/hlsl/foliage_lit.hlsl`**：
     在 `FoliageGBufferPSMain` 翻转 `!is_front_face` 法线之后、`PackNormal` 之前，参考 [defered_standard_lit.hlsl#L149-L168](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/defered_standard_lit.hlsl#L149-L168)，对面向观察者的表面检查 `shading_nv = dot(normal_ws, view_dir) < 0.05f` 时，向屏幕导数几何法线 `cross(ddx(input.world_pos), ddy(input.world_pos))` 平滑混合（注意双面 `Cull: Off` 下需将几何法线翻转至面向 `view_dir`）。

5. **修正暗部透射漏光与 DDGI/StaticProbe 间接背面透射**
   - **修改 `Engine/Res/Shaders/hlsl/lighting.hlsli`**：
     在 `EvaluateFoliageTransmission`（[lighting.hlsli#L173](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/lighting.hlsli#L173)）中，将 `const float trans_shadow = lerp(0.30f, 1.0f, shadow_atten);` 下调为 `lerp(0.06f, 1.0f, shadow_atten)`，避免树荫或建筑背阴面植被在无直射光时过度发亮。
     > 注意：调整后必须跑 `FoliageRenderSmoke`，确认其背光和 85° 侧光两组 `total_final_green` 增益（`> 1.02x` 和 `> 1.05x`）依然稳健通过。
   - **修改 `Engine/Res/Shaders/hlsl/deferred_lighting.hlsl`**：
     在 `DeferredLightingPSMain` 中，当 `has_diffuse_gi && is_foliage_subsurface && subsurface_strength > 0.0f` 时，对 `-surface_data.wnormal` 补充一次间接光照采样（与 `DDGI` / `StaticDiffuseProbe` 当前命中的路径一致），并将 `back_gi * subsurface_color * (subsurface_strength * 0.35f)` 累加到 `diffuse_irradiance` 或直接间接光项中，保持无论是否启用 GI 探针都有一致的叶片通透感。

6. **修复 `ssao.hlsl` 的 `BilateralBlur` 权重**
   - **修改 `Engine/Res/Shaders/hlsl/Compute/ssao.hlsl`**：
     在 `BilateralBlur`（[ssao.hlsl#L435-L464](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/ssao.hlsl#L435-L464)）中：
     - 用 `UnpackNormal(SAMPLE_TEXTURE2D_LOD(_CameraNormalsTexture, g_PointClampSampler, ..., 0).xy)` 解包三维法线，以 `pow(saturate(dot(n_center, n_neighbor)), 8.0f)` 或三维欧氏距离替代原本只取 `normal_distance.r` 的错误写法；
     - 读取 `_CameraDepthTexture` 计算线性深度差 `abs(z_neighbor - z_center)` 加入双边权重（使用 `g_PointClampSampler` 避免插值产生假深度），防止植被边缘 AO 渗色与黑晕。

#### M1 验证标准
- `cmake --build --preset build-debug --target FoliageRenderSmoke` 与全量 `cmake --build --preset build-debug` 编译通过。
- 运行 `FoliageRenderSmoke <fresh_dir> <engine_res>` 返回 0，`D3D12Validation.json` `"errors": 0`。
- 额外验证：可在 `FoliageRenderSmoke` 中新增一条测试用例验证 `FoliageComponent::_wind_strength = 0.0f` 时 `Motion` 像素显著减小（接近 0）以及远距 fade 区域无零体积坍缩；所有原有断言全部 PASS。

---

### M2 (P1-A): 材质通道扩展（`_MaskTex`）、正背面差异着色与 Coverage-Preserving Mipmap

**目标**：区分叶片/枝干透射、引入微表面 AO 遮蔽，并解决远处细碎草叶因 Mip 平均而消失的问题。

#### 实现清单

1. **在 `foliage_lit.hlsl` 增加 `_MaskTex` 与正背面外观差异**
   - **Properties 与绑定**：
     - `Texture2D _MaskTex : register(t3);`（默认 `"white"`，即 `R=1(AO), G=1(RoughnessMul), B=1(Thickness)`；如果希望支持自定义采样器，复用 `_RoughnessTexSamplerIndex` 或新增 `_MaskTexSamplerIndex`）。
     - 在 `PerMaterialCBufferBegin` 新增：
       - `float4 _BackfaceAlbedoTint;`（默认 `(0.85, 0.92, 0.78, 1.0)` 或 `(1,1,1,1)` 保持默认向后兼容，可设为 `(1,1,1,1)` 并通过属性按资产配置）
       - `float _BackfaceRoughnessOffset;`（默认 `0.0f`）
       - `float _AlphaMipScale;`（默认 `0.0f`，建议开启值 `0.25~0.5`：在 `ALPHA_TEST` 下按 `CalculateLevelOfDetail` 适度提升远景 Alpha，公式 `alpha *= 1.0f + max(mip_level, 0.0f) * _AlphaMipScale`）
   - **像素着色逻辑**：
     - 采样 `_MaskTex`：`ao = mask.r`，`roughness *= mask.g`，`thickness = mask.b`。
     - 若 `!is_front_face`：调制 `albedo.rgb *= _BackfaceAlbedoTint.rgb`、`roughness = saturate(roughness + _BackfaceRoughnessOffset)`。
     - 将 `ao` 乘入环境光/间接 irradiance（`irradiance *= ao`），并用 `_SubsurfaceIntensity * thickness` 写入 GBuffer2/GBuffer3 的透射通道（注意保证 `thickness == 0` 时不误触发 `is_foliage_subsurface` 负值分支或写入 `0` 颜色）。

2. **离线/导入期 Coverage-Preserving Alpha Mipmap（可选增强）**
   - **位置**：[TextureImporter.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Assets/TextureImporter.cpp)（`GenerateMipMaps` 附近）。
   - 在导入选项（如 `TextureImportSettings`）或通用保留覆盖率开关中增加 `bool _preserve_alpha_coverage = false` 与 `f32 _alpha_cutoff = 0.5f`。
   - 当开启时，在 `DirectX::GenerateMipMaps` 生成各级 Mip 后，按经典算法（统计 Mip0 `alpha >= cutoff` 的像素占比，然后对每一级 Mip 二分搜索一个缩放系数 `scale`，使该 Mip 经缩放后 `alpha >= cutoff` 的覆盖率逼近 Mip0）。
   - 保持默认 `_preserve_alpha_coverage = false`，完全不影响现有非植被纹理导入产物。

#### M2 验证标准
- `cmake --build --preset build-debug` 全量构建通过。
- `FoliageRenderSmoke` 全部 PASS，`D3D12Validation.json` 零错误。
- 在测试/示例场景中验证：`_MaskTex` 绑定黑白遮罩图时 `B=0` 的枝干无次表面透光、`B=1` 叶片正常透光；开启 `_AlphaMipScale > 0` 或导入期 Coverage-Preserving Mipmap 后远距离草叶覆盖度保持稳定。

---

### M3 (P1-B): 可选 `COLOR` 顶点流分层风场与法线重构

**目标**：让树木支持“树干慢摆 + 枝条随动 + 叶片高频颤动 + 顶点 AO”，并在风吹弯曲后同步修正法线使草浪明暗波动真实。

#### 实现清单

1. **按需上传 `Mesh::_colors` 到 `VertexBuffer`**
   - **修改 `Engine/Src/Render/Mesh.cpp`**：
     在 `Mesh::UploadGpuResources()`（[Mesh.cpp#L666-L712](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Mesh.cpp#L666-L712)）中检查 `if (_colors.size() == _vertex_count && _vertex_count > 0u)`：
     - 向 `desc_list` 追加 `{ EVertexSemantic::kColor, EShaderDateType::kFloat4, count }`，`color_index = count++`；
     - 调用 `_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_colors.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat4), color_index, false);`。
     - 注意：`Color` 在引擎中需确认是否为 `float4`（4 个 `f32` = 16 bytes），与 `EShaderDateType::kFloat4` 严格一致。

2. **关键字 `FOLIAGE_VERTEX_COLOR` 与分级风场**
   - **修改 `Engine/Res/Shaders/hlsl/foliage_lit.hlsl`**：
     - 在 GBuffer / ShadowCaster / MotionVector / DepthOnly / FoliageWireframe 5 个 Pass 中增加 `//multi_compile _ FOLIAGE_VERTEX_COLOR`。
     - 定义 `FoliageVSInput`（或条件字段 `float4 color : COLOR;` 包裹在 `#ifdef FOLIAGE_VERTEX_COLOR` 内）。
     - 约定通道语义（当没有 `FOLIAGE_VERTEX_COLOR` 时回退到 `saturate(local_pos.y / _HeightScale)`）：
       - `color.r`：主干弯曲权重（低频大摆）；
       - `color.g`：二级枝条相位/幅度权重；
       - `color.b`：叶片高频颤动权重（`flutter`）；
       - `color.a`：顶点烘焙 AO（默认 `1.0f`，在 PS 中乘入 `irradiance`）。
   - **修改 `Engine/Src/Render/Foliage/FoliageRenderer.cpp`**：
     - `MaterialKey` 增加 `bool _has_vertex_color = false;`；
     - 检验 `!layer._mesh->GetColors().empty() && layer._mesh->GetColors().size() == layer._mesh->VertexCount()`，若为真则在派生材质上 `derived->EnableKeyword("FOLIAGE_VERTEX_COLOR")`（注意 `GetOrCreateFoliageMaterial` 同步传入 `has_vertex_color`）。

3. **风场顶点偏移后同步旋转法线/切线**
   - **修改 `Engine/Res/Shaders/hlsl/foliage_common.hlsli` & `foliage_lit.hlsl`**：
     - `ApplyFoliageWind` 同时输出位移量 `offset`（或风弯梯度近似旋转轴 `cross(up, normalize(up + offset / max(height, 1e-2f)))`）；
     - 在 `FoliageGBufferVSMain` 中按近似弯曲角度（或有限差分求切空间基向量）轻量旋转 `N` 与 `T`，之后再执行 `lerp(N, up, _NormalUpBlend)` 与 `B = normalize(cross(T, N))`。
     - 确保 MotionVector 与 GBuffer 的 `ApplyFoliageWind` 位置计算完全一致，不引入 MV 偏差。

#### M3 验证标准
- `cmake --build --preset build-debug` 编译通过。
- `FoliageRenderSmoke`（不带顶点色的 `GrassTuft`）必须正常通过，确认无 PSO InputLayout 报错或 D3D12 Debug Layer 错误。
- 在 `FoliageRenderSmoke` 中新增一个带 `SetColors()` 的对比测试网格（或单元测试），验证 `FOLIAGE_VERTEX_COLOR` 关键字派生、VertexBuffer `kColor` 流绑定及 `D3D12Validation.json` 零错误。

---

### M4 (P1-C): Screen-Space Contact Shadows（草地贴地接触阴影）

**目标**：为大量默认关闭 CSM 投射的草丛和地面矮植被提供低开销、像素级贴地遮蔽阴影。

#### 实现清单

1. **新增 Shader `Engine/Res/Shaders/hlsl/Compute/contact_shadow.hlsl`**（及对应 `.alasset`）
   - Compute Shader 读取 `_CameraDepthTexture`、主方向光方向（`CBufferPerSceneData::_DirectionalLights[0]`）以及投影矩阵 `_MatrixVP` / `_MatrixIVP`。
   - 对每个像素重建世界/视图位置，沿主光源方向步进 `N = 8~12` 步（世界步长受距离自适应缩放，最大射线距离约 `0.35m ~ 0.6m`，并配合屏幕边缘与像素厚度阈值 `thickness` 避免误遮蔽）。
   - 使用 Interleaved Gradient Noise 抖动起始步进偏移，输出单通道 `R8_UNORM`（或 `R16_FLOAT`）接触阴影因子（`1.0` = 无遮蔽，`0.0` = 被近邻草叶/地面几何遮蔽）。

2. **作为 `RenderFeature` 或内置 Pass 接入 RenderGraph**
   - 参考 `SSAOFeature`（[SSAO.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Features/SSAO.cpp)）在 `ERenderPassEvent::kBeforeDeferedLighting`（或 `DeferredLightingPass` 之前）注册执行。
   - 在 `RenderGraphResources`（或 `RenderingData.h`）增加可选 handle `_contact_shadow_tex`；若未启用/无方向光，绑定 `Texture::s_p_default_white`。
   - 在 `DeferredLightingPass` 声明 `builder.Read(rendering_data._rg_handles._contact_shadow_tex)` 并绑定到 `deferred_lighting.hlsl`（注意给 `deferred_lighting.hlsl` 增加显式 SRV 槽位），在 `CalculateLightPBR` 中将主方向光的 `shadow_factor = min(shadow_factor, contact_shadow)`（仅作用于主方向光直射分量，不对天光漫反射做双倍变暗）。
   - 提供可关闭开关（`RenderFeature` override 或配置字段），默认开启或按场景配置控制，避免影响已有的纯平面/精确阴影基线测试（若默认开启需检查现有渲染烟雾测试是否受影响，建议先通过 `RenderFeature` 注册并可配置强度 `_contact_shadow_intensity`，或在主光近景范围内平滑淡出）。

#### M4 验证标准
- `cmake --build --preset build-debug` 全量构建通过。
- `FoliageRenderSmoke` 及相关渲染烟雾测试（如 `Test/TerrainRenderSmoke.cpp`）全部 PASS，`D3D12Validation.json` 零错误。
- 使用 `.agents/skills/ailu-render-frame-validation/SKILL.md` 规范捕获 Contact Shadow 开关前后的 `Final` 与 `_contact_shadow_tex` PNG 对比图，存放在 `F:\AiluEngine\TestArtifacts\foliage-quality\m4\`，确认草根接触处出现明显贴地阴影且无大面积条纹伪影。

---

## Decision Log

- `FoliageComponent::_wind_strength` 统一定义为材质 `_WindParams.x` 的倍率（默认 `1.0f`），以保持现有资产和 `FoliageRenderSmoke` 的默认风力幅度不变。
- `FOLIAGE_VERTEX_COLOR` 采用关键字分流而非强制修改 `StandardVSInput`，避免无顶点色网格出现 DX12 InputLayout 不匹配。
- Coverage-Preserving Mipmap 在导入期通过 `TextureImportSettings` 开关 opt-in，Shader 侧通过 `_AlphaMipScale`（默认 `0.0f`）提供零重导入成本的实时补偿。

## Surprises & Discoveries

- `Mesh::_colors` 在 C++ 侧已存在且有 `SetColors()`/`GetColors()` API，但 `Mesh::UploadGpuResources()` 当前未创建对应的 GPU 顶点流；M3 需先补齐上传逻辑。
- `Texture2D::GenerateMipmap()` 当前是空桩（`AL_ASSERT(true)`），实际纹理 Mipmap 在 `Engine/Src/Assets/TextureImporter.cpp` 中通过 `DirectX::GenerateMipMaps` 生成。
- `Material.cpp` 的 `_SamplerMask` 仅追踪 7 个 `StandardMaterialProperty`；`foliage_lit.hlsl` 若新增 `_MaskTex`，需给默认贴图 `"white"` 或显式扩展 mask 位，否则容易出现贴图不生效的问题。
- 2026-12-17（M1）：DXC HLSL cbuffer 将 `float4` 与数组起始位置对齐到 16-byte 向量边界。若按清单字面把 `float _cbo_paddings[10]` 换成 `float4 _FoliageWindOverride; float _cbo_paddings[6];`，C++ 侧 `Vector4f`（align 4）会把它放在 offset 216，而 HLSL 会放到 offset 224，造成字段错位和 cbuffer 大小漂移。M1 实际采用 `float _cbo_padding_prefix0/_cbo_padding_prefix1` 显式占满 216..223，再放 offset 224 的 `float4 _FoliageWindOverride` 与尾部 `float _cbo_paddings[4]`，复用了原 10 个填充 float，并用 `static_assert(sizeof(CBufferPerObjectData) == 256u)` 与 `offsetof(..., _FoliageWindOverride) == 224` 固化布局。
- 2026-12-17（M1）：`ssao.hlsl` 的 `BilateralBlur` 新增 `_CameraDepthTexture` 采样后，必须同步在 `SSAO.cpp` 的 BlurX/BlurY kernel 绑定该纹理，并在对应 RenderGraph pass 显式 `builder.Read(_depth_tex)`；仅修改 shader 会让深度纹理未绑定/未声明。

## Validation

每个 Milestone 完成后按以下模板记录真实命令、产物路径与结果：
- Debug build: `cmake --build --preset build-debug`
- Targeted smoke: `cmake --build --preset build-debug --target FoliageRenderSmoke` + 运行并校验 `FoliageRenderSmoke-report.json` 与 `D3D12Validation.json`
- Visual evidence (M2/M4): 参照 `.agents/skills/ailu-render-frame-validation/SKILL.md` 保存至 `F:\AiluEngine\TestArtifacts\foliage-quality\`

### M1 (P0) 验证记录（2026-12-17）

- Targeted build：`cmake --build --preset build-debug --target FoliageRenderSmoke` → PASS（exit 0；`Engine_d.dll`、`FoliageRenderSmoke.exe` 成功生成）。
- Full Debug build：`cmake --build --preset build-debug` → PASS（exit 0，全量目标构建成功）。
- Smoke run（全新空目录）：
  - 命令：`F:\AiluEngine\artifacts\out\test\bin\x64\debug\FoliageRenderSmoke.exe F:\AiluEngine\TestArtifacts\foliage-quality\m1\run_20261217_223138_final C:\Users\BoomBac\OneDrive\AiluEngine\Engine\Res`
  - 结果：`SMOKE_EXIT=0`；`FoliageRenderSmoke-report.json`：`{"status":"PASS","total_chunks":4,"visible_chunks":2,"visible_instances":2500,"scene_primitives":1,"green_gbuffer_pixels":12086,"nonzero_mv_pixels":11396,"sss_on_green":15644.600,"sss_off_green":13959.541}`。
  - 原有断言全部 PASS：可见绿色 GBuffer/Final、风场非零有限 Motion、逆光透射增益（15644.600 > 13959.541 × 1.02）、85° 侧光透射增益（offaxis_on=14241.331 > offaxis_off=12932.140 × 1.05）。
  - 新增专项断言 PASS：`FoliageComponent::_wind_strength = 0.0f` 时 `wind_on_mv=11726 → wind_off_mv=0`；远距 fade 测试场（cull_distance=112、fade_range=40、距离约 100m，fade≈0.2）`fade_green_gbuf=300`（阈值 >80），确认无零体积坍缩且全尺寸 Dithered 几何保持可见。
  - `D3D12Validation.json`：`{"completed":true,"transport":"info_queue_callback","gbv":false,"frames":14,"errors":0,"warnings":297,"messages":297}` —— 零错误；297 条 warnings 与改动前基线一致，无新增 shader/RenderGraph 错误。
  - 产物目录：`F:\AiluEngine\TestArtifacts\foliage-quality\m1\run_20261217_223138_final\`（含 `D3D12Validation.json`、`FoliageRenderSmoke-report.json`、`FoliageRenderSmoke.log`、`captures\`）。

## Outcomes

待各 Milestone 执行完成后汇总。
