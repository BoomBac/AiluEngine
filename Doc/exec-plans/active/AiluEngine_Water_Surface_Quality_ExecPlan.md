# Small River & Lake Water Surface Quality ExecPlan

## Purpose

针对 AiluEngine 当前 [water_surface.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl) 与 [WaterRenderPass.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Water/WaterRenderPass.cpp) 面向**小面积河湖场景（约 10m–150m 的溪流、池塘、水潭、小型湖泊）**观感差、塑料感强、高光闪烁、反射噪点多及存在若干物理与实现 Bug 的问题，制定一套可分阶段独立验证的完整优化实现方案。

目标是：在不引入大洋级 FFT/Clipmap 复杂度、不破坏既有 `WaterSurfaceComponent` 资产兼容性的前提下，让小面积河湖在**清澈通透度、水体色彩层次、细腻毛细涟漪与流动感、自然岸线泡沫/焦散、干净稳定的反射与高光、以及水下/半浸水过渡**六个维度达到写实级效果，同时降低单像素 ALU 开销。

---

## Scope / Non-goals

### Scope（聚焦小面积河湖）

- **M1 (P0) — 物理光学修正、核心 Bug 修复与 Specular AA**：
  - 修复吸收/散射颜色反相与体散射错误乘高频法线导致的“浑浊塑料感”。
  - 修复折射使用世界空间法线、前景遮挡渗色与深度不一致问题。
  - 接入 `IBLLut`（`EnvBRDF` / 粗糙度 Fresnel）、修正 GGX 粗糙度映射并加入屏幕导数 **Specular AA**，解决针尖火点与掠射角镀铬感。
  - 修复体积雾能量不守恒叠加、修复 `TraceWaterSSR` 二分 `hit_uv` 未初始化 Bug。
  - 修复水下背面判定（改用 `SV_IsFrontFace`）与半浸水区间天空全屏变糊 Bug。
- **M2 (P1) — 多尺度波浪频谱、标准美术贴图槽位（含默认占位资产）与河湖岸线表现**：
  - 在 Shader 与 `WaterRenderPass` 中建立**标准美术友好贴图契约**（`_WaterNormalMap`、`_WaterFoamMap`、`_WaterCausticsMap`），直接兼容外部标准无缝法线/泡沫/焦散资产；在正式美术资产尚未生产前，通过“默认引擎占位贴图（离线生成 `512×512` 标准 PNG+`.alasset`）+ 运行时安全兜底”两级回退机制保证开箱即用，后续美术出图直接覆盖或换绑即可，零代码返工。
  - 宏观波升级为 6 条物理色散（$\omega = \sqrt{gk}$）Gerstner 波 + 顺风扇形角分布 + 浅水岸边振幅衰减。
  - 微观法线改用基于 `_WaterNormalMap`（`UnpackTangentNormal`）的三层错速采样叠加，补齐 `5cm–50cm` 毛细微纹并借助硬件 Mipmap 抑制远处走样。
  - 重构水底焦散（`_WaterCausticsMap` 双层错速采样 + `ddx/ddy` 水底法线衰减 + 水底亮度调制）与泡沫（`_WaterFoamMap` 蕾丝气泡 + 岸线扰动打散斑马纹 + 浪尖 Jacobian 白沫）。
- **M3 (P1/P2) — Hi-Z SSR 升级与 TAA 管线协同**：
  - 复用引擎现成 `_hzb`（`_HZBuffer`）将水面 SSR 升级为屏幕空间 Hi-Z 步进，并结合粗糙度与边缘/背面衰减回退 `PrefilterEnvTex`。
  - 增加水面 `water_motion` Pass 并协调 `WaterRenderPass` 与 `TAAReactivePreparePass` 的顺序，解决全水面触发 `reactive = 1` 导致 TAA 彻底失效的问题。
- **M4 (P2，可选) — 小河湖参数预设与扩展属性**：
  - 保持旧场景兼容的前提下，按需为 `WaterSurfaceComponent` 增加可选贴图覆盖槽位（`_detail_normal_tex` / `_foam_tex` / `_caustics_tex`，留空即用引擎默认贴图）及少量河湖控制参数（如散射密度、浅水消浪深度、局部流向覆盖），并提供池塘/溪流/深潭三套推荐默认参数。

### Non-goals（本计划明确不做）

- 不实现开放海域级 Compute FFT（Tessendorf/JONSWAP）频谱模拟与多级联海洋位移。
- 不实现大世界 Clipmap / Projected Grid 无限海面网格（10m–150m 河湖使用当前 `grid_resolution` 最高 256×256，单元格 0.08m–0.6m 已足够覆盖几何轮廓）。
- 不实现 2D 浅水方程流体模拟（Shallow Water Equations）、交互式浮力涟漪或角色入水波纹仿真（可作为独立后续能力接入）。
- 不改造光追管线（RTGI/RTXDI）将水体纳入 TLAS。

---

## Architecture constraints

1. **渲染边界与 RenderGraph 约束**：
   - 水体继续通过现有 `WaterRenderFeature` / `WaterRenderPass` 接入，不向 `Renderer` 增加新的硬编码依赖或全局单例。
   - 新增的 RenderGraph 资源读取（如 `_hzb`、`_motion_vector_tex`）与写入必须在 `RDG::RenderGraphBuilder` 中显式声明 `Read` / `Write` 及正确的 `EResourceUsage`。
2. **Shader 互操作与引擎约定**：
   - 严格遵循 `_REVERSED_Z` 深度约定（统一用 `DeviceDepthToLogic`、`LinearEyeDepth`、`kZFar`、`ComputeWorldSpacePosition`），禁止写死正序深度比较。
   - 颜色域严格遵守 Pre-Exposure 规范：`_WaterSceneColor` 与 `_color_target` 处于 pre-exposed HDR 域；所有光照计算在 linear HDR 域完成，最终输出前统一乘 `GetPreExposure()`。
   - 静态采样器复用 [sampler.hlsli](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/sampler.hlsli) 中已有槽位（`g_LinearWrapSampler`、`g_LinearClampSampler`、`g_PointClampSampler`、`g_AnisotropicClampSampler`）。
3. **反射与资产兼容性**：
   - M1–M3 **不修改** `WaterSurfaceComponent` 反射字段，保证所有既有 `.alscene` 零迁移成本即可获得画质提升。
   - 若在 M4 扩展 `WaterSurfaceComponent` 字段，只能追加带合理默认值的成员，且必须通过 `AiluHeadTool` 正常构建更新 `generated/WaterComponents.gen.*`，**禁止手工修改生成文件**。
4. **构建与验证产物规则**：
   - 构建仅使用 `cmake --build --preset build-debug`，禁止使用 `build-develop`。
   - 渲染捕获、对比截图与验证日志统一输出到 `F:\AiluEngine\TestArtifacts\water-quality\<milestone>\`。

---

## Relevant files

- [water_surface.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl)（核心着色器：水面主 Pass、水下 Pass、新增 MotionVector Pass）
- [water_surface.alasset](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.alasset)（Shader 资产描述）
- [WaterRenderPass.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/Water/WaterRenderPass.h) / [WaterRenderPass.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Water/WaterRenderPass.cpp)（RenderGraph 录制、程序化纹理生成、资源绑定、水下判定）
- [WaterRenderFeature.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/Water/WaterRenderFeature.h) / [WaterRenderFeature.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Water/WaterRenderFeature.cpp)
- [WaterComponents.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Scene/Components/WaterComponents.h)（组件定义与默认值，M4 可选扩展）
- [SceneRenderPreparation.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/SceneRenderPreparation.cpp#L261-L325)（`PrepareWaters` 数据提取）
- [RenderingData.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/RenderingData.h#L345-L366) / [L439-L469](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/RenderingData.h#L439-L469)（`RGHandles` 与 `WaterRenderInstance`）
- [TemporalAA.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Features/TemporalAA.cpp#L68-L93) / [taa.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/taa.hlsl#L376-L470)（TAA Reactive 机制参考与协同）
- [ssr.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/ssr.hlsl#L260-L435)（`SSRBuildScreenRay` / `SSRTraceHiZ` 复用参考）
- [motion_vector.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/motion_vector.hlsl#L28-L40)（`CalculateNdcMotionFormClip` 运动向量约定参考）
- [brdf.hlsli](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/brdf.hlsli) / [lighting.hlsli](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/lighting.hlsli) / [volumetric_fog_common.hlsli](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/volumetric_fog_common.hlsli)

---

## Current milestone

已完成 **M1 (P0)** 与 **M2 (P1)** 的实现及 Debug 编译验证；按用户要求仅执行编译验证，运行时渲染捕获与视觉验收（V1–V6）待后续执行。

## Progress

- [x] **M1 (P0)**：物理光学修正、折射/SSR/水下 Bug 修复、IBLLut 与 Specular AA（实现完成；`build-debug` 与 DXC 6.1 入口编译通过；运行时视觉验收未执行）
- [x] **M2 (P1)**：标准美术贴图槽位（默认占位 PNG+兜底）、6 波色散 Gerstner、岸线消浪与河湖流动感（实现完成；`build-debug` 与 DXC 6.1 入口编译通过；运行时视觉验收未执行）
- [ ] **M3 (P1/P2)**：复用 `_HZBuffer` 升级 Hi-Z SSR + 水面 MotionVector 与 TAA 协同
- [ ] **M4 (P2，可选)**：小河湖默认参数校准与按需参数扩展

---

## Detailed Design by Milestone

### M1 (P0)：物理光学修正、核心 Bug 修复与 Specular AA

**目标**：不新增纹理或 Pass，仅修改 `water_surface.hlsl` 与 `WaterRenderPass.cpp` 的少量逻辑，彻底消除塑料感、脏色、折射错向、闪点噪点与半浸水糊屏。

#### 1.1 解耦水体透射吸收与体积散射（消除色相发脏与塑料感）

- **现状问题**：
  - `(1.0 - transmittance) * scatter_linear` 按通道相乘，红光吸收率最高（`0.42`）导致 `1 - T.r` 最大，把浅中水体乘偏红/发灰。
  - `scatter_lighting` 乘了高频 `dot(world_normal, direct_sun_dir)`，把水体体积散射画成凹凸不平的漫反射塑料。
- **目标公式**：
  1. **透射衰减（Beer-Lambert）**：统一使用折射且通过前景遮挡校验后的光程 `refracted_optical_depth` 与水深 `refracted_vertical_depth`：
     ```hlsl
     float3 absorption = max(_WaterAbsorption.xyz, 0.001f.xxx);
     float3 transmittance = exp(-refracted_optical_depth * absorption);
     ```
  2. **水体体积散射（Volume In-Scattering）**：
     - 深度渐变因子改用 `refracted_vertical_depth`：
       ```hlsl
       float depth_blend = 1.0f - exp(-refracted_vertical_depth * 0.65f);
       float3 water_body_color = lerp(_WaterShallowColor.rgb, _WaterDeepColor.rgb, saturate(depth_blend));
       ```
     - 体积散射光照**不乘高频表面涟漪法线**，改为由太阳高度角与宏观法线柔和调制，同时保留环境天空散射：
       ```hlsl
       // 折射入水后的太阳光受太阳仰角与宏观波面缓和影响，而非微涟漪 Lambert 阴影
       float macro_ndotl = saturate(dot(wave_normal, direct_sun_dir) * 0.5f + 0.5f);
       float sun_penetration = saturate(direct_sun_dir.y * 1.6f + 0.15f) * lerp(0.75f, 1.0f, macro_ndotl);
       // 水下体散射在浅水被阴影遮蔽明显，深水保持微弱多重散射底光
       float scatter_shadow = lerp(0.28f, 1.0f, sun_shadow);
       float3 scatter_lighting = sky_irradiance * INV_PI + direct_sun_color * (sun_penetration * scatter_shadow * INV_PI);
       float3 scatter_linear = water_body_color * scatter_lighting;
       ```
     - 散射不透明度使用**标量有效消光深度**（避免红通道 `1 - T.r` 压过蓝绿通道），使浅水清澈透底、中水呈青翠过渡、深水收敛到深蓝/墨绿散射色：
       ```hlsl
       // 取吸收系数均值（或绿色通道主导消光）控制体散射累积进度，保证色彩忠实于 shallow/deep tint
       float scatter_ext = dot(absorption, float3(0.20f, 0.50f, 0.30f));
       float scatter_opacity = 1.0f - exp(-refracted_optical_depth * max(scatter_ext, 0.05f));
       // 能量守恒：透射背景 + (1 - 透射或标量散射) 不超过入射总量，且随菲涅尔透射系数 (1 - F) 衰减
       float3 underwater_radiance = bg_linear * transmittance + scatter_linear * scatter_opacity;
       ```
     - **次表面前向散射（SSS）优化**：小河湖波幅较小，SSS 不应只在极高波峰才可见，改用 `(wave_height_norm * 0.5 + 0.5)` 与背光前向散射相位 `pow(saturate(dot(view_dir, -normalize(direct_sun_dir + wave_normal * 0.45f))), 4.0f)` 叠加到 `underwater_radiance` 中，仅在有足够水深（`saturate(refracted_vertical_depth * 2.0f)`）时生效，避免岸边 2cm 浅水发绿光。

#### 1.2 屏幕空间折射修正（View Space 偏移 + 防前景渗色）

- **目标实现**：
  ```hlsl
  // 1. 取相对平静水面的法线扰动，变换至观察空间（随相机旋转保持方向一致）
  float3 normal_delta_ws = world_normal - float3(0.0f, 1.0f, 0.0f);
  float3 normal_delta_vs = mul((float3x3)_MatrixV, normal_delta_ws);
  float aspect = _ScreenParams.z * _ScreenParams.y; // width / height
  float2 refract_dir_uv = float2(normal_delta_vs.x / max(aspect, 1e-3f), -normal_delta_vs.y);

  // 2. 折射幅度随浅水深度平滑归零，随相机距离温和衰减
  float refract_scale = _WaterAbsorption.w * saturate(optical_depth * 1.8f) / (1.0f + cam_dist * 0.05f);
  float2 refract_offset = refract_dir_uv * refract_scale;
  float2 texel = _ScreenParams.xy;
  float2 candidate_uv = clamp(screen_uv + refract_offset, texel * 1.5f, 1.0f - texel * 1.5f);

  // 3. 柔和前景遮挡保护：检查候选 UV 与向内偏移半步的深度，避免线性采样渗入水面以上前景色
  float cand_raw_d = _CameraDepthTexture.SampleLevel(g_PointClampSampler, candidate_uv, 0).r;
  float cand_view_d = LinearEyeDepth(cand_raw_d, _ProjectionParams.y, _ProjectionParams.z);
  float half_raw_d = _CameraDepthTexture.SampleLevel(g_PointClampSampler, screen_uv + refract_offset * 0.5f, 0).r;
  float half_view_d = LinearEyeDepth(half_raw_d, _ProjectionParams.y, _ProjectionParams.z);

  float valid_full = step(water_view_depth + 0.02f, cand_view_d);
  float valid_half = step(water_view_depth + 0.02f, half_view_d);
  // 距离前景物体很近时平滑衰减偏移，而不是硬 if 断层
  float refract_valid = valid_full * valid_half * saturate((cand_view_d - water_view_depth) * 4.0f);

  float2 refract_uv = lerp(screen_uv, candidate_uv, refract_valid);
  float refract_raw_depth = _CameraDepthTexture.SampleLevel(g_PointClampSampler, refract_uv, 0).r;
  float refract_view_depth = LinearEyeDepth(refract_raw_depth, _ProjectionParams.y, _ProjectionParams.z);
  if (refract_view_depth < water_view_depth)
  {
      refract_uv = screen_uv;
      refract_raw_depth = raw_scene_depth;
      refract_view_depth = scene_view_depth;
  }
  ```
- 后续的 `refracted_optical_depth`、`refracted_floor_pos`、`refracted_vertical_depth` 统一服务于 Beer-Lambert 透射、浅/深水散射插值与焦散投影。

#### 1.3 IBL 接入 `IBLLut`、粗糙度 Fresnel 与 Specular AA（消除火点与镀铬感）

- **Specular AA（屏幕导数法线方差滤波）**：
  在算出最终 `world_normal` 后，立即估算屏幕像素足迹内的法线斜率方差（Kaplanyan & Hill 2016 / Toksvig 简化式），将其转为额外粗糙度方差叠加到 `roughness`：
  ```hlsl
  float3 dndx = ddx(world_normal);
  float3 dndy = ddy(world_normal);
  float normal_variance = max(dot(dndx, dndx), dot(dndy, dndy));
  float kernel_roughness2 = min(2.0f * normal_variance, 0.25f);
  float base_roughness = clamp(_WaterSurfaceParams.x, 0.02f, 0.95f);
  float effective_roughness = sqrt(saturate(base_roughness * base_roughness + kernel_roughness2));
  ```
  - 效果：近景法线变化平缓处保持镜面清澈；远景与大掠射角像素内包含多条波纹时，自动抬高 `effective_roughness`，从源头消除 1px 针尖高光闪点（即使在 TAA 未介入时也高度稳定）。
- **GGX 太阳高光能量与稳定性**：
  - 使用标准 GGX 配合 `effective_roughness`（下限保底 `0.035f`，避免 `a2` 过小导致 25000+ 极端尖峰），并对 `direct_spec` 做合理的高光软限幅（或用 `V_SmithGGXCorrelated` 复用 [brdf.hlsli](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/brdf.hlsli#L175)）确保与引擎其余 PBR 材质高光响应一致。
- **环境反射接入 `IBLLut` 与正确归一化**：
  - `WaterRenderPass.cpp` 已绑定 `IBLLut`，在 `water_surface.hlsl` 中直接调用：
    ```hlsl
    float3 env_refl_dir = normalize(float3(refl_dir.x, max(refl_dir.y, 0.02f), refl_dir.z));
    float mip = effective_roughness * (float)(PREFILTER_CUBEMAP_NUM - 1);
    float3 env_refl = 0.0f.xxx;
    if ((_RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u && g_EnvironmentIntensity > 0.0f)
    {
        env_refl = PrefilterEnvTex.SampleLevel(g_AnisotropicClampSampler,
                                               RotateEnvironmentDirection(env_refl_dir), mip).rgb * g_EnvironmentIntensity;
    }
    ```
  - 菲涅尔权重区分**环境反射（受粗糙度衰减）**与**透射能量**：
    ```hlsl
    float2 brdf_lut = IBLLut.SampleLevel(g_LinearClampSampler, float2(ndotv, effective_roughness), 0.0f).xy;
    float env_fresnel = saturate(0.02f * brdf_lut.x + brdf_lut.y);
    // 太阳直接高光单独由 GGX 的 F(vdoth) 控制；环境反射按 env_fresnel 加权，折射透射按 (1 - env_fresnel) 守恒
    ```
  - 这样远距离或起风时粗糙水面不会在掠射角变成纯白镜面。

#### 1.4 体积雾能量守恒合成

- 将 [L582-L588](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L582-L588) 修正为：
  - 先获取水面处雾参数 `fog_water = SampleVolumetricFog(screen_uv, water_view_depth)`；
  - 若 `_volumetric_fog_enabled > 0.5f`，同时采样水底折射点处雾参数 `fog_floor = SampleVolumetricFog(refract_uv, refract_view_depth)`，用 `bg_unfogged = max((bg_linear - fog_floor.rgb) / max(fog_floor.a, 0.05f), 0.0f)` 近似去除水下段被误叠的空气雾（并安全限幅防除零爆亮）；
  - 最后对**整个水面合成结果**（折射 + 散射 + 反射 + 高光 + 泡沫）统一只施加一次 `ApplyVolumetricFogStraight(final_linear, screen_uv, water_view_depth)`！
  - 这样在开体积雾的河湖场景下，水下不再有空气雾、水面也不再按通道二次叠雾。

#### 1.5 修复 SSR 二分 `hit_uv` Bug（M1 先止血，M3 全面升级 Hi-Z）

- 在 [L313](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L313) 进入二分循环前显式初始化 `hit_uv = uv;`。
- 二分循环内增加 `if (mid_clip.w <= 1e-4f || any(mid_uv <= 0.001f) || any(mid_uv >= 0.999f)) break;` 与天空深度判断 `mid_raw_d != kZFar`。
- 剔除朝向相机背面反射（`dot(refl_dir, -view_dir)` 反向射线衰减），防止反射采样自身或近裁剪面穿帮。

#### 1.6 修复水下背面判定与半浸水天空糊屏 Bug

- **背面判定**：
  将 `WaterPSMain` 签名扩展为：
  ```hlsl
  float4 WaterPSMain(WaterPSInput input, bool is_front_face : SV_IsFrontFace) : SV_TARGET
  ```
  - 确认 `kWaterQuadCorners` 绕序（见 [L70-L78](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L70-L78)）：`(0,0)->(0,1)->(1,1)` 在左手系 Y-up 中法线朝 `+Y`，从上方看为正面（顺时针），从水下往上看为背面。
  - 用 `bool is_underwater_view = !is_front_face;` 替代 `cam_pos.y < input.world_pos.y`（实测构建时核对一次 DX12 `FrontCounterClockwise` 默认绕序，确保正反不颠倒）。
- **半浸水修复（`WaterUnderwaterPSMain` + `WaterRenderPass.cpp`）**：
  - 将 `FindSubmergedWaterIndex` 的触发边界保留波幅余量，同时在 `WaterUnderwaterPSMain` 中为每个像素重建射线方向 `view_ray` 与水面波高 `surface_y = water_y + EvaluateWaterHeight(...)`：
    - 计算像素对应的世界点 `world_pos`（天空像素沿 `view_ray` 延伸至远平面）与相机位置 `cam_pos` 相对 `surface_y` 的关系；
    - 若 `cam_pos.y >= surface_y`（相机在波谷上方空气中，仅因波峰触发 Pass）且射线向上或未穿入水体，直接输出原 `scene_linear`，`underwater_dist = 0`；
    - 相机真正潜入水下（`cam_pos.y < local_water_y`）时，仅对水下路径段积算 Beer-Lambert 雾，上方 Snell 窗口按水面交点精确截断。
  - 同时为 `WaterUnderwaterPass` 传入该水体的波浪参数（已在同一 `Material` 实例上），可在半浸水时自然呈现随波起伏的水线，而不是全屏瞬间变蓝。

---

### M2 (P1)：多尺度波浪频谱、标准美术贴图槽位与河湖岸线表现

**目标**：彻底告别 1D 正弦条纹、模糊棉花泡沫与彩虹等离子焦散；同时把贴图接口做成**标准美术通用格式**，现在能用高质量占位贴图立刻见效，后续美术产出正式水体贴图时可直接替换或按水体实例覆写，无需改任何 Shader。

#### 2.1 标准美术贴图契约与三级解析回退机制

**1. Shader 纹理槽位（标准美术通用格式，不做冷门通道打包）**：

| Shader 槽位 | 引擎默认资产路径 | 用途 | 美术制作规范（正式产图参考） |
| --- | --- | --- | --- |
| `_WaterNormalMap` | `Textures/Water/T_Water_Detail_N.alasset` | 多尺度毛细涟漪/微风波纹法线 | `512×512` 或 `1024×1024` 无缝四方连续；标准切线空间法线（OpenGL/DX 约定与引擎现有材质一致，经 [common.hlsli](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/common.hlsli#L202) `UnpackTangentNormal` 解码，自动兼容 `BC5_UNORM` 与 `RGBA8_UNORM`）；**Linear 色彩空间**；开启完整 Mipmap；建议含中高频风纹与细碎毛细波，避免强定向重复条纹 |
| `_WaterFoamMap` | `Textures/Water/T_Water_Foam.alasset` | 岸边接触泡沫与浪尖白沫遮罩 | `512×512` 无缝四方连续；单通道灰度或 RGB（读取 `.r` 通道，高值=浓密泡沫，中低值=蕾丝泡孔过渡，0=无泡沫）；Linear；开启完整 Mipmap；避免边缘硬块 |
| `_WaterCausticsMap` | `Textures/Water/T_Water_Caustics.alasset` | 水底焦散光网 | `512×512` 无缝四方连续；灰度或带轻微色散的 RGB（亮线=聚焦光网，暗部=背景）；Linear；开启完整 Mipmap |

**2. 三级解析顺序（保证“无美术资产可运行、有美术资产即插即用”）**：
1. **实例覆写（M4 可选扩展）**：若 `WaterSurfaceComponent` 指定了自定义贴图（非空 `Guid` / `AssetRef<Texture2D>`），优先绑定实例贴图，允许同一场景里溪流、池塘、浑浊沼泽用不同法线/泡沫风格。
2. **引擎默认占位资产（M2 阶段提供）**：在 `WaterRenderPass::EnsureResources()` 中按上述默认路径加载引擎内置贴图。由于目前尚未由美术生产，M2 阶段先用离线脚本生成三张高质量 `512×512` 无缝 PNG（基于 2D 周期频谱法线、Worley 泡孔蕾丝、Worley 焦散光网）并导入为默认 `.alasset`；**日后美术产出正式贴图只需直接替换这三张图，无需改 Shader 或 C++**。
3. **运行时安全兜底**：若默认资产尚未导入或加载失败，自动回退到引擎默认贴图（平法线 `Default_normal` / 最小内置回退），并在日志输出一次性 warning，确保不黑屏、不触发 D3D12 空绑定错误。

> **为什么选用标准分立贴图而不是自定义四通道打包？**
> 1. 任何来自 Substance Designer、Blender 烘焙、Quixel/PolyHaven 或美术手绘的标准无缝法线/泡沫/焦散贴图都能零转换直接接入；
> 2. 复用引擎已有 `UnpackTangentNormal` 与 `BC5`/`BC4` 压缩管线，Mipmap 预过滤效果好、显存占用低；
> 3. 现阶段离线生成的 `512×512` 默认 PNG 既是立即可用的视觉底座，也可直接作为美术迭代替换的尺寸/频段参考模板。

#### 2.2 宏观波浪升级（6 波色散 Gerstner + 浅水消浪）

位置：`EvaluateGerstnerWave` ([water_surface.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L97-L151))

- 从 3 条扩展为 **6 条非谐波比波长**的 Gerstner 波：
  - 波数比例：`{ 1.00, 1.37, 1.89, 2.53, 3.31, 4.27 }`（素数/无理比，消除周期网格感）；
  - 相对振幅：`{ 0.34, 0.24, 0.17, 0.12, 0.08, 0.05 }`（和为 1.0，兼容既有 `_wave_amplitude` 标定）；
  - 方向分布：以 `flow_dir` 为中心在 `[-48°, +48°]` 内非对称扇形展开（模拟真实河湖顺风涌浪，不再 360° 逆风对冲）；
  - **物理深水色散关系**：`omega_i = sqrt(9.81f * k_i) * speed_scale`，大波跑得快、小波跑得慢，运动自然度立升；
  - 额外输出 **波峰折叠 Jacobian 近似值** `crest_fold`（基于 $\sum q k a \sin p$），直接供 M2.5 浪尖白沫使用。
- **小河湖关键细节：浅水与边缘消浪**：
  - 在 PS 中根据 `vertical_depth` 对涟漪斜率做岸边柔和收敛（极浅水 `< 0.15m` 波纹略缓和，避免 1cm 浅水翻大浪）；
  - 在 VS 中可对距离水体矩形边界（`grid_uv` 靠边 2% 区域）或极低振幅做平滑处理，减少贴墙/贴岸穿模。

#### 2.3 三层错速细节法线（毛细微纹 + 顺流流动感）

替代原 `EvaluateRippleSlope` ([L184-L219](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L184-L219))：

- 使用 `_WaterNormalMap`（通过 `UnpackTangentNormal(tex.rg, 1.0)` 解码切线空间法线并转斜率 `n.xy / max(n.z, 0.25f)`）进行 **3 层不同空间尺度、不同角度与不同流速** 的滚动采样：
  - **Layer 0（中尺度涌纹，~2.8m 平铺周期）**：沿 `flow_dir` 慢速平移，贡献主视觉起伏；
  - **Layer 1（小尺度风纹，~1.05m 平铺周期）**：偏转 `+28°`，中速平移，并用 Layer 0 的法线偏移做轻微 UV 微扰，彻底消除单张法线图平铺重复感；
  - **Layer 2（高频毛细微纹，~0.35m 平铺周期）**：偏转 `-37°`，较快平移，按距离 `saturate(1 - cam_dist / 45.0)` 平滑淡出，专攻近景太阳碎光与“湿润液态感”。
- 采样后将 3 层斜率分别旋转回世界 XZ 空间再加权相加（斜率空间叠加等价于 RNM 级精确度且计算更省），最后与宏观 `base_slope` 合并归一化。

#### 2.4 水底焦散重构（贴图双层 + 水底法线与阴影调制）

替代原 `EvaluateWaterCaustics` ([L222-L252](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L222-L252), [L493-L500](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L493-L500))：

1. 将 `refracted_floor_pos` 沿太阳方向投射到水面坐标：`proj_xz = refracted_floor_pos.xz - direct_sun_dir.xz * (refracted_vertical_depth / max(direct_sun_dir.y, 0.25f))`（注意用**水深差 `refracted_vertical_depth`** 而非绝对世界 `floor_pos.y`，避免水体海拔不为 0 时焦散坐标大幅漂移！）。
2. 从 `_WaterCausticsMap` 做 **2 层错速/微角度旋转采样**（并仅对第 1 层在浅水区加极微小的 RGB 色散偏移 `0.006`），用 `min(c1, c2)` 或 `c1 * c2 * 2.5` 形成锐利灵动的动态光网交汇。
3. **水底法线与光照衰减**：
   ```hlsl
   float3 floor_dx = ddx(refracted_floor_pos);
   float3 floor_dy = ddy(refracted_floor_pos);
   float3 floor_normal = normalize(cross(floor_dy, floor_dx));
   // 确保朝上/朝太阳侧有效，并抑制垂直壁面和背光面焦散
   float floor_ndotl = saturate(dot(floor_normal, direct_sun_dir));
   ```
4. **水底阴影与反照率保护**：
   - 将焦散乘以水底漫反射近似亮度（`lerp(0.25f.xxx, saturate(bg_linear * 2.5f), 0.75f)`），避免黑影/暗色岩石自发光；
   - 阴影优先对 `refracted_floor_pos` 采样（或复用 CSM，当水深 > 0.3m 时避免水面阴影错位）；
   - 深度包络：极浅处（`< 0.08m`）从 0 渐入，中浅处（`0.2m–2.5m`）最清晰，深水随 `exp(-refracted_vertical_depth * 0.45f)` 自然消散。

#### 2.5 岸边泡沫与浪尖白沫重构

替代原泡沫逻辑 ([L563-L575](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl#L563-L575))：

1. **双尺度采样 `_WaterFoamMap` 打散岸边斑马纹**：
   - 仅用一张标准 `_WaterFoamMap` 即可完成多层次泡沫：低频大尺度采样（`uv * 0.27`）作为 `breakup` 破散与岸线深度扰动 `warp`，高频采样（`uv * 1.65`）作为细腻蕾丝泡孔 `lace_foam`；
   - 用 `distorted_depth = vertical_depth + (warp - 0.5f) * _WaterFoamParams.x * 0.45f` 替代死板直线水深；
   - 岸边拍岸浪环（shoreline surge）仅做 1–2 层弱相位推移并用 `breakup` 打断连续轮廓。
2. **蕾丝气泡质感**：
   - 岸边高密、离岸渐疏：`foam_mask = smoothstep(threshold, threshold + 0.18f, lace_foam * (0.55f + 0.45f * breakup))`；
   - 贴岸极浅处（`vertical_depth < 0.06m`）保留一道细微白色接触泡沫线，增强水面与石头/河岸的“咬合感”。
3. **浪尖白沫（Whitecaps）**：
   - 利用 M2.2 输出的 `crest_fold` 与 `wave_height_norm`，在风速/波幅较大时为陡峭波峰叠加少量气泡白沫。
4. **物理光照**：
   - 移除 `foam_color` 中的 `+ 0.08f` 常量项，泡沫使用漫反射粗糙材质响应（`roughness ≈ 0.85`），并正确参与环境 IBL 与太阳阴影，暗处不再发光。
5. **岸边接触柔和度**：
   - `edge_alpha` 改为基于 `min(optical_depth, vertical_depth * 1.6f)` 的柔和羽化，避免掠射角看浅水岸边时因 `optical_depth` 虚大而出现硬切边。

---

### M3 (P1/P2)：Hi-Z SSR 复用与 TAA 管线协同

**目标**：彻底解决当前水面 SSR 噪点多/薄物体穿帮/高开销问题，并让水面从 TAA 全屏 `reactive = 1` 的黑名单中解放出来，获得真正的电影级时域稳定性。

#### 3.1 复用引擎 `_HZBuffer` 实现屏幕空间 Hi-Z SSR

- **RenderGraph 改造（[WaterRenderPass.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Water/WaterRenderPass.cpp#L189-L264)）**：
  - 在 `WaterSurfacePass` 的 `builder` 阶段新增：
    ```cpp
    const RDG::RGHandle hzb_handle = rendering_data._rg_handles._hzb;
    if (hzb_handle.IsValid())
    {
        builder.Read(hzb_handle);
    }
    ```
  - 执行回调中解析并绑定 `_HZBuffer`，并将 `max_hzb_mip` 写入材质常量（可复用 `_WaterSizeAndGrid.w` 或 `_WaterFoamParams.z` 保留槽，无需扩 CBuffer！）。
- **Shader 改造（[water_surface.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/water_surface.hlsl)）**：
  - 复用 [ssr.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/ssr.hlsl#L260-L435) 的屏幕裁剪 `SSRBuildScreenRay` 与 `SSRTraceHiZ` 逻辑（可抽成公共头文件 `ssr_common.hlsli` 供 `ssr.hlsl` 与 `water_surface.hlsl` 共享，避免重复维护）：
    - 在屏幕像素空间沿 HZB 金字塔跨步，空旷区域 1 步跳 16–64 像素，靠近遮挡物自动降级到 Level 0 精确命中；
    - 无需 IGN 强随机抖动即可稳定命中河岸树影、桥墩、山体倒影，消除颗粒噪点；
    - 保留对 `_WaterP2ReflectionAndSubmerge.y`（最大反射距离）、屏幕四边柔和淡出、朝向相机射线淡出及粗糙度淡出的控制。
  - **进阶可选**：在 `WaterSceneColorCopy` 之后为 `_WaterSceneColor` 生成 3–4 级 Mipmap（复用引擎已有 `cs_mipmap_gen`），命中 SSR 时按 `effective_roughness` 与命中距离采样对应 Mip，实现近岸清晰倒影、远处/波纹处自然柔和模糊的真实河湖倒影。

#### 3.2 水面 MotionVector 与 TAA 管线协同

- **现状根因**：
  `MotionVectorPass (450)` → `VolumetricClouds (455)` → `TAAReactivePreparePass (456)` → `WaterRenderPass (457)`。
  因为水在 `456` 之后绘制，TAA 把整个水面像素判为 `reactive = 1` 并直接放弃历史帧。
- **推荐改造方案**：
  1. 在 `water_surface.hlsl` 中新增 Pass 2 `water_motion`：
     - 顶点着色器同时计算当前帧无抖动位置 `cur_world_pos`（时间 `_Time.y`）和上一帧位置 `prev_world_pos`（时间 `_Time.y - _DeltaTime.x`，对静态水面即与相机运动精准匹配），投影到 `_MatrixVP_NoJitter` 和 `_MatrixVP_Pre`；
     - 像素着色器按 [motion_vector.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/motion_vector.hlsl#L28-L40) 的 `CalculateNdcMotionFormClip` 写出水面自身屏幕速度到 `_motion_vector_tex`（开启 `ZTest: LEqual, ZWrite: Off`，仅覆盖可见水面像素）。
  2. 调整 Pass 顺序：
     - 将 `WaterRenderPass` 调整到 `kAfterMotionVector + 1 (456)`，在绘制水面颜色与深度的同时（或紧邻子 Pass）更新 `_motion_vector_tex`；
     - 将 `TAAReactivePreparePass` 移至 `kAfterMotionVector + 2 (457)`（仍早于 `Sprite 460` 与 `ForwardTransparent 475`）。
  3. **风险控制（折射鬼影抑制）**：
     - 当相机移动或水面折射极强时，透过水面看到的水底与水面运动速度略有差异。
     - 实际表现中，[taa.hlsl](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/taa.hlsl#L458-L469) 已具备 3×3 邻域方差裁剪（Variance Clipping）与 Karis 亮度加权，对小河湖的温和波浪和涟漪非常友好；若在极端折射处观察到轻微残影，可在 `WaterRenderPass` 中只将“强泡沫/强折射”边缘保留到 reactive 之后，或调小折射强度上限。

---

### M4 (P2，可选)：小河湖默认参数校准与扩展属性

在 M1–M3 视觉验证完成后，结合实机截图校准 [WaterComponents.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Scene/Components/WaterComponents.h) 的默认参数，使新拖入场景的水体“开箱即好看”。

#### 建议的小河湖参考参数预设

| 场景风格 | `_shallow_color` | `_deep_color` | `_absorption` | `_roughness` | `_wave_amplitude` | `_normal_strength` | `_refraction_strength` | `_foam_depth` |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **清澈溪流 / 山涧** | `(0.14, 0.48, 0.44)` | `(0.02, 0.11, 0.14)` | `(0.38, 0.13, 0.09)` | `0.04` | `0.035` | `0.65` | `0.045` | `0.35` |
| **公园湖泊 / 静水**（推荐默认） | `(0.09, 0.34, 0.36)` | `(0.015, 0.075, 0.11)` | `(0.48, 0.18, 0.12)` | `0.05` | `0.045` | `0.50` | `0.030` | `0.28` |
| **深潭 / 偏浑浊河道** | `(0.12, 0.28, 0.22)` | `(0.02, 0.06, 0.06)` | `(0.65, 0.32, 0.28)` | `0.07` | `0.055` | `0.55` | `0.025` | `0.40` |

> 若 M4 需要追加字段（如可选贴图覆盖槽位 `Guid _detail_normal_tex` / `_foam_tex` / `_caustics_tex`，以及 `_flow_direction_override`、`_scatter_density`、`_shallow_wave_damp_depth`），再走反射宏 `APROPERTY()` + `AiluHeadTool` 自动生成流程；在此之前 M1–M3 全部复用现有 CBuffer 保留分量（`_WaterSizeAndGrid.w`、`_WaterFoamParams.zw`）。

---

## Decision Log

| 日期 | 决策 | 备选方案 | 选择原因 |
| --- | --- | --- | --- |
| 2026-12-19 | 细节法线、泡沫、焦散采用**标准美术通用贴图槽位**（`_WaterNormalMap`/`_WaterFoamMap`/`_WaterCausticsMap`）+ 离线生成的 `512×512` 默认占位 PNG，日后美术产图直接替换 | 1) 继续纯 HLSL 解析噪波；2) 运行时 CPU 自定义四通道打包；3) Compute FFT | 兼容任何外部标准无缝法线/泡沫/焦散资产（支持 `BC5`/标准切线空间 `UnpackTangentNormal`），美术尚未产图前通过默认占位 PNG + 安全兜底即可立即跑通并出效果，后续替换零代码改动 |
| 2026-12-19 | SSR 优先复用引擎已有 `_HZBuffer` 做 Hi-Z 步进 | 保留 24 步世界空间步进 / 单独写全套半分辨率时域降噪 SSR | 引擎已构建全 mip `_HZBuffer` 并有成熟 `SSRTraceHiZ`，复用可大幅提升倒影准确度与性能且不引入额外历史帧缓存复杂度 |
| 2026-12-19 | M3 通过 `water_motion` + 调整 `TAAReactivePreparePass` 顺序让水面接入 TAA | 让水面保持在 TAA Reactive 之后、仅靠 Specular AA 硬抗 | M1 的 Specular AA 可立即压制主要闪点，但只有接入 TAA 才能根治 Halton Jitter 造成的整体锯齿和边缘抖动 |
| 2026-12-19 | M1–M3 不修改 `WaterSurfaceComponent` 序列化结构 | 第一步即大改组件字段 | 保证旧场景与测试资产 100% 兼容，先把基础光学与着色质量拉满后再按实测需求决定是否扩参数 |

---

## Surprises & Discoveries

本次源码审计已确认 6 个直接导致当前效果极差的隐蔽问题：

1. **吸收/散射反相**：`(1 - exp(-d * (0.42, 0.14, 0.08))) * body_color` 让红通道权重高达蓝通道的 5.5 倍，浅中水必然偏脏发灰。
2. **体散射当漫反射画**：`scatter_lighting` 乘以高频表面 `dot(world_normal, sun_dir)`，直接造就塑料/泥巴质感。
3. **TAA 全水面失效**：`WaterRenderPass (457)` 晚于 `TAAReactivePreparePass (456)`，导致所有水像素在 `taa.hlsl` 被标为 `reactive = 1` 而完全跳过时域抗锯齿，暴露出 `roughness^4` 尖峰火点与 IGN SSR 噪点。
4. **折射方向未转 View Space**：直接使用 `world_normal.xz` 偏移屏幕 UV，相机转角后折射错乱。
5. **SSR `hit_uv` 未初始化 Bug**：二分细化全进 `else` 分支时采样 `(0, 0)` 屏幕左上角。
6. **半浸水天空糊死 + 波峰误判水下**：`cam_pos.y < input.world_pos.y` 会把贴水视角看到的远处波峰翻面画成 Snell 窗口；相机在 `[water_y, water_y + wave_amp + 0.02]` 时触发全屏水下 Pass 且把天空算作 `80m` 水下雾。

---

## Validation

严格遵守最小充分验证原则，并区分不同验证层级：

1. **编译与链接验证（每个 Milestone 必须执行）**：
   ```powershell
   cmake --build --preset build-debug
   ```
   确认 `Engine`、`Editor` 及 shader 编译零错误、零新增告警。
2. **渲染帧捕获与视觉验收（每个 Milestone 完成后执行）**：
   使用 `.agents/skills/ailu-render-frame-validation/SKILL.md` 在小河湖测试场景（如包含岸坡、涉水石块/树木、浅水区与深水区、开启 SkyAtmosphere + Directional Light + TAA + VolumetricFog）下捕获 PNG 证据，产物输出至 `F:\AiluEngine\TestArtifacts\water-quality\<milestone>\`。
   固定 6 组验收视角：
   - **V1 近景俯视浅水岸线**：检查透射清澈度、红→青→深蓝渐变是否自然、折射方向随相机旋转是否正确、涉水物体边缘无前景渗色硬框、焦散不让暗影自发光。
   - **V2 逆光中景掠射角**：检查太阳高光碎光是否自然连续、无 1px 火点闪烁、无塑料块感、无镀铬金属过曝感。
   - **V3 倒影视角（面向岸边建筑/树木）**：检查 Hi-Z SSR 倒影无左上角脏色、无颗粒噪点、薄物体与岸边接触连贯、无倒影区平滑回退 IBL。
   - **V4 动态连续帧（多帧时间推进 + 相机缓移）**：检查 6 波色散运动与三层微纹流动无网格条纹感、TAA 下无严重闪烁或拖影。
   - **V5 贴水低机位 & 半浸水视角**：检查远处波峰不翻面、相机位于水面上下 ±10cm 过渡时天空不糊屏。
   - **V6 完全水下仰视视角**：检查 Snell 窗口与全反射（TIR）过渡自然、水下雾随距离衰减正常。
3. **D3D12 校验与性能记录**：
   - 确认无 D3D12 Validation Layer 报错（尤其是 M2 新增纹理 mipmap/SRV 状态与 M3 新增 `_HZBuffer`/`_motion_vector_tex` RenderGraph barrier）。
   - 若 M2/M3 显著降低 GPU 水面 Pass 耗时，按 `AGENTS.md` 第 13 节要求在 `Doc/performance/` 下补充性能工程笔记。

---

## Outcomes

### M1 (P0)

- 已完成 `water_surface.hlsl` 的物理光学与核心 Bug 修复：透射吸收与体积散射解耦（标量散射不透明度 + 宏观波面高度角调制）、SSS 改用波峰高度与背光相位并加入水深门控、View Space 折射偏移与双采样前景遮挡保护、Specular AA 粗糙度方差、IBL `PrefilterEnvTex` / `IBLLut` 粗糙度 Fresnel 与标准 GGX `V_SmithGGXCorrelated` 高光、体积雾先去水底雾再对水面整体施加一次、SSR 二分 `hit_uv` 初始化/边界与天空深度保护及背面反射衰减、`SV_IsFrontFace` 水下背面判定、`WaterUnderwaterPSMain` 逐像素波高表面与水下路径段积分。
- `WaterRenderPass.cpp` 抽取 `ApplyWaterMaterialParams`，在水下 Pass 绘制前为同一水体实例材质重新应用波浪/颜色/吸收参数，确保半浸水水下 Pass 使用正确波浪数据。
- 编译验证：`cmake --build --preset build-debug` 退出码 0；DXC `vs_6_1`/`ps_6_1` 编译 `WaterVSMain`/`WaterPSMain`/`WaterUnderwaterVSMain`/`WaterUnderwaterPSMain`（`_REVERSED_Z=1`）零诊断。按用户要求未执行运行时渲染捕获与 V1–V6 视觉验收，后续补测。

### M2 (P1)

- 离线贴图生成：`Tools/GenerateWaterTextures.py`（Python 3 + numpy + Pillow）生成 512×512 无缝 PNG：`T_Water_Detail_N.png`（周期频谱切线空间法线）、`T_Water_Foam.png`（周期 Worley 泡孔蕾丝）、`T_Water_Caustics.png`（双尺度周期 Worley 焦散光网）；输出至 `Engine/Res/Textures/Water/`，校验报告位于 `F:\AiluEngine\TestArtifacts\water-quality\M2\water-textures-validation.json`。三张 `.alasset` 已创建并登记到 `Engine/Res/assetdb.alasset`（法线 `kNormal`/BC5，泡沫与焦散 `kData`，Linear、完整 Mipmap、512 上限）。
- `water_surface.hlsl`：新增 `_WaterNormalMap` / `_WaterFoamMap` / `_WaterCausticsMap` 槽位；宏观波浪升级为 6 条色散 Gerstner（`ω=√(gk)`、非对称扇形角分布、波峰折叠 `crest_fold`、边缘 2% 平滑消浪与浅水涟漪收敛）；细节法线改为三层错速/错角采样（2.8m / 1.05m / 0.35m，Layer 1 受 Layer 0 法线微扰，Layer 2 距离 45m 淡出）；焦散改为水底法线与深度包络调制的双层贴图投射；泡沫改为双尺度贴图、深浅岸线打散、接触泡沫线、浪尖白沫与粗糙漫反射/IBL 光照，移除 `+0.08` 常量；`edge_alpha` 改为 `min(optical_depth, vertical_depth*1.6)` 柔和羽化。
- `WaterRenderPass.cpp/.h`：加载三张默认水面贴图，失败时一次性 warning 并回退 `Texture::s_p_default_normal` / `Texture::s_p_default_black`，在水面与水下 Pass 统一绑定。
- 编译验证：`cmake --build --preset build-debug` 退出码 0；DXC `vs_6_1`/`ps_6_1` 四个入口（`_REVERSED_Z=1`）零诊断。运行时渲染捕获、D3D12 校验与 V1–V6 视觉验收待后续执行。
