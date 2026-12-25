# 体积云渲染与体积雾集成修复及画质提升实现文档

- **创建日期**：2026-12-19
- **适用工程**：AiluEngine（DirectX 12 / RDG）
- **目标范围**：修复体积云现有渲染 Bug、打通体积云与体积雾的深度/阴影/消光一致性、全面提升云层光照物理真实感与建模细节。

## 1. 现状管线与核心文件清单

### 1.1 当前 RenderGraph 执行时序

| 阶段 | RenderPassEvent | Pass 名称 | 主要职责与输出 |
| :--- | :--- | :--- | :--- |
| 1 | `kBeforeDeferedLighting` (250) | `VolumetricCloudsPass::SolarAtlasPass` | 烘焙云层对太阳光的透射图集 `_fog_cloud_solar_atlas`（当前仅在 `region_count > 0` 或 `_trial_weather != 0` 时执行） |
| 2 | `kAfterDeferedLighting` (300) | `VolumetricFogPass` | Froxel 光照注入（有图集时走 `LightInjectionCloudSolarAtlas`）、时域滤波、光线步进累积输出 `_volumetric_fog_accum` |
| 3 | `kAfterSkybox` (400) | `VolumetricFogCompositePass` | 将 `_volumetric_fog_accum` 合成到已含不透明物体与天空盒的 `_color_target` |
| 4 | `kAfterMotionVector` (455) | `VolumetricCloudsPass` | 执行 `VolumetricClouds_Compute`（+ 可选 `TileReproject`），并通过 `VolumetricClouds_Compose`（`BlitForegroundFogPSMain` / `BlitPSMain`）以 `Blend: One, Src` 混合到 `_color_target` |

### 1.2 涉及核心文件

- **体积云 C++**：
  - `Engine/Inc/Render/Features/VolumetricClouds.h`
  - `Engine/Src/Render/Features/VolumetricClouds.cpp`
- **体积云 Shader**：
  - `Engine/Res/Shaders/hlsl/Compute/volumetric_cloud.hlsl`
  - `Engine/Res/Shaders/hlsl/Compute/cloud_fog_trial.hlsli`
  - `Engine/Res/Shaders/hlsl/Compute/cloud_congestus_reference_density.hlsli`
  - `Engine/Res/Shaders/hlsl/global_volumetric_cloud.hlsl`
  - `Engine/Res/Shaders/hlsl/cloud_shell.hlsli`
  - `Engine/Res/Shaders/hlsl/cloud_solar_visibility.hlsli`
  - `Engine/Res/Shaders/hlsl/Compute/volumetric_noise_generator.hlsl`
- **体积雾 C++ & Shader**：
  - `Engine/Inc/Render/Features/VolumetricFog.h`
  - `Engine/Src/Render/Features/VolumetricFog.cpp`
  - `Engine/Res/Shaders/hlsl/Compute/volumetric_light.hlsl`
  - `Engine/Res/Shaders/hlsl/volumetric_fog_common.hlsli`
  - `Engine/Res/Shaders/hlsl/volumetric_fog_composite.hlsl`

## 2. 问题清单与根因定位

### 2.1 P0：正确性与阻塞性 Bug

1. **合成阶段深度硬裁切与线性采样错误**
   - **位置**：`global_volumetric_cloud.hlsl:278-280` vs `cloud_fog_trial.hlsli:219-226`
   - **问题**：Raymarch 阶段已通过 `surface_distance` 正确截断积分上限，但 `LoadCloudBlitInput` 用 `g_LinearWrapSampler` 采样 `_CameraDepthTexture` 并在 `d != 1.0` 时直接返回 `(0,0,0,1)`。这会导致：
     - 远山、建筑或穿云场景中位于几何体前方的云被全部丢弃；
     - 深度纹理硬件双线性插值在物体边缘产生非 `1.0` 过渡值，形成轮廓黑边与闪烁。
2. **`_Exposure` 误用为幂次指数**
   - **位置**：`volumetric_cloud.hlsl:406`、`cloud_fog_trial.hlsli:319`
   - **问题**：`radiance = pow(max(radiance, 0.0), max(_Exposure, .001))` 把曝光当作非线性 Gamma 曲线，破坏线性 HDR 辐射度及与天空/体积雾的亮度匹配。
3. **`DetailNoiseMain` 频谱严重走样且丢失 Worley 结构**
   - **位置**：`volumetric_noise_generator.hlsl:146-160`
   - **问题**：3 通道 Worley FBM 被注释，改为 `lerp(1.0, perlinfbm(...), .5)`，动态范围压缩到 `[0.25, 0.75]`；且在 `32³` 纹理上使用 `freq=16, octaves=10`（最高频 8192），严重超出奈奎斯特频率，退化为高频白噪点。
4. **默认（Legacy）`CloudMain` 路径存在多处物理与逻辑损坏**
   - **位置**：`volumetric_cloud.hlsl:104, 128-130, 274, 294, 299, 307, 319-320, 340-342, 369, 385-392, 402`
   - **汇总**：外球半径重复加 `_height`（`294`）；`GetDensityHeightGradientForPoint` 第二行覆盖第一行导致 `stratus` 失效（`104`）；`cloud_coverage = 1.0` 硬编码（`128`）；`sigma_t` 截断为标量（`299`）；`cos_theta` 重映射到 `[0,1]` 再进 HG 相函数（`307`）；`LightMarch` 方向符号矛盾（`374, 385`）；`step_size` 在循环内指数放大后又乘 `step`（`340`）；`ambient` 恒为 0（`369`）；`BeerLambert` 写死步长 `0.07`（`388`）；`alpha = saturate(length(total_transmittance))` 在透射率 `> 0.577` 时全部截断为 `1.0`（`402`）。
5. **管线调度与尺寸细节缺陷**
   - `VolumetricClouds.cpp:637, 652`：`region_count > 0 && _trial_weather != 0` 时 `_solar_atlas_pass` 被重复入队两次。
   - `VolumetricClouds.cpp:285-286`：`rt_desc._width >> 2` 在非 4 倍数分辨率下截断，丢失右/底边缘像素。
   - `VolumetricClouds.cpp:174-184`：`cloud_settings_changed` 未检测 `_trial_weather` 和 `_region_*` 变化。

### 2.2 P1：体积云与体积雾集成缺陷

1. **前景雾深度估算失准**：`global_volumetric_cloud.hlsl:300-304` 使用全局 `_CloudForegroundShell` 的交点 `shell.x` 查询 `_VolumetricFogAccum`，而非云体真实密度加权距离，导致稀疏云、高海拔云或多 Region 场景下前景雾浓度与云距脱节。
2. **空气透视双重叠加**：`reference_congestus`（`cloud_fog_trial.hlsli:320-329`）在 Shader 内做了一层经验 `air_t` 空气透视，随后 `BlitForegroundFogPSMain` 又叠加了一次 Froxel 体积雾。
3. **Cloud Solar Atlas 精度、覆盖与边界问题**：
   - 分辨率过低：常规 `128×128 / 32768 m`（**256 m/texel**），参考模式 `256×256 / 28000 m`（**109 m/texel**），近中景难以形成清晰丁达尔光束。
   - 默认模式（`_params.x < 0.5 && _region_count == 0`）直接跳过烘焙（`VolumetricClouds.cpp:450`）。
   - 太阳仰角低于 ~5.7°（`sun.y < 0.1 * len`）硬截断禁用，日出日落产生亮度跳变。
   - `volumetric_light.hlsl:201-202` 仅衰减直射光 `directional_source`，未对 `environment_source` 做阴天/云下天光遮蔽。
   - 烘焙接收面硬编码 `y = 0`（`VolumetricClouds.cpp:512`）与单一 `_receiver_top`，对地形起伏和多高度 Region 适配性差。

### 2.3 P2：光照统一性、建模表现力与时域稳定性

1. **大气透射与地面反弹仅限 `reference_congestus`**：`VolumetricClouds.cpp:141-142`、`cloud_fog_trial.hlsli:261, 303` 将 `solar_lut_handle`、`getValFromTLUT` 和 `ground_bounce` 限定在 `_Params.x > 3.5`，其余模式与 Authored Regions 缺少日落红移与云底暖色反弹。
2. **CurlNoise 闲置与单通道细节侵蚀**：`_curl_noise`（`VolumetricClouds.cpp:110-124`）从未绑定；`EvalAuthoredCloudDensity` 仅用 `_DetailNoise.r` 单通道且未按高度调制侵蚀形态。
3. **Tile Reprojection 缺少云专用重投影与邻域约束**：`volumetric_cloud.hlsl:414-430` 直接使用前景几何体 MV，无 3×3 邻域 Clamping 与深度/越界回退，易拖影与边缘发黑。
4. **风场不统一**：Authored Region 使用 `_WindAdvectionCur`，Trial/Congestus 仅沿 `+X` 固定漂移。

## 3. 分阶段实施方案

### Phase 1：基础正确性与管线 Bug 修复（优先级最高）

**目标**：消除硬性渲染错误，保证深度遮挡、曝光线性度、Pass 调度与基础噪声频谱正确。

1. **修复云层合成阶段的深度处理（`global_volumetric_cloud.hlsl`）**
   - 将 `_CameraDepthTexture` 采样器由 `g_LinearWrapSampler` 替换为点采样 `g_PointClampSampler`。
   - 移除 `if (d != 1.0) return float4(0,0,0,1);` 硬裁切。
   - 在半/四分之一分辨率云渲染上采样到全分辨率时，增加**深度感知双边上采样（Bilateral Depth-Aware Upsample）**：对 2×2 低分辨率邻域比较其对应低分辨率深度与当前全分辨率像素深度，按深度差加权融合（若全部邻域深度均不匹配且当前像素处于远景前，再按最小深度差选最近邻），消除物体边缘锯齿与漏云。
2. **修正 `_Exposure` 为线性曝光**
   - 将 `volumetric_cloud.hlsl:406` 与 `cloud_fog_trial.hlsli:319` 中的 `pow(max(radiance, 0.0), max(_Exposure, .001))` 改为线性乘法 `radiance *= max(_Exposure, 0.0f)`，并将调用点统一放到大气散射与空气透视计算之后（或在启用自动曝光时直接设为 `1.0` 交由 `GetPreExposure()` 统一控制）。
3. **修复 `VolumetricClouds.cpp` 管线调度与状态追踪**
   - **去重 `SolarAtlasPass` 入队**（`VolumetricClouds.cpp:637, 652`）：改为汇总 `bool need_solar_atlas = (region_count > 0u) || (_trial_weather != 0u) || _enable_default_cloud_shadow;`，统一只调用一次 `renderer.EnqueuePass(&pass._solar_atlas_pass)`。
   - **修复四分之一分辨率尺寸向上取整**（`VolumetricClouds.cpp:285-286`）：将 `rt_desc._width >> 2` 改为 `(rt_desc._width + 3u) >> 2`，高度同理，并同步更新对应的 Dispatch 线程组数与 UV 换算。
   - **补全历史失效检测**（`VolumetricClouds.cpp:174-184`）：在 `cloud_settings_changed` 中加入 `_params._params.x`、`_region_count` 以及区域参数哈希（或版本号）比对。
4. **收敛或修复 Legacy `CloudMain` 路径（`volumetric_cloud.hlsl`）**
   - 推荐策略：**将 Legacy 路径收敛至与 `cloud_fog_trial.hlsli` 共享的统一 Raymarch 内核**，仅保留密度场评估函数按模式分派；若需短期保留独立路径，则按清单逐项修复 `os.r`、高度梯度 `stratus` 分支、`weather_data.r` 覆盖率、`cos_theta` 区间 `[-1, 1]`、`LightMarch` 方向、增量步进、`BeerLambert(sigma_t, step_size)` 以及 `alpha = dot(total_transmittance, float3(0.2126, 0.7152, 0.0722))`（或单通道标量透射率）。

### Phase 2：体积云与体积雾深度/光照一致性集成

**目标**：消除云雾交界断层与双重雾化，让体积雾中的云影和丁达尔光束在所有模式下稳定、清晰、自然。

1. **云体透射率加权深度输出 + 前景雾精确采样**
   - **Raymarch 阶段**（`cloud_fog_trial.hlsli` / `volumetric_cloud.hlsl`）：在主射线步进中累积透射率加权距离：
     ```hlsl
     float step_opacity = prev_t - cur_t; // 本步贡献的不透明度
     weighted_dist_sum += step_opacity * current_dist;
     weight_sum += step_opacity;
     ```
     步进结束后得到 `float cloud_dist = (weight_sum > 1e-4f) ? (weighted_dist_sum / weight_sum) : shell_exit_dist;`。
   - **资源扩展**：将云渲染目标扩展或配对一张同分辨率 `R16_FLOAT` 纹理 `_CloudDepthTexture`（写入 `cloud_dist`），传给 `VolumetricClouds_Compose`。
   - **前景雾合成**（`global_volumetric_cloud.hlsl:291-311`）：
     - `BlitForegroundFogPSMain` 直接读取 `_CloudDepthTexture` 计算 `view_depth = cloud_dist * mul(_MatrixV, float4(ray, 0.0f)).z`，替代粗糙的全局 `shell.x`。
     - **消除双重空气透视**：移除 `cloud_fog_trial.hlsli:320-329` 中 `reference_congestus` 硬编码的 `air_t`。改为统一分工：
       - `[cam_near, _VolumetricFogFar]` 区间由 Froxel 体积雾 `_VolumetricFogAccum` 负责前景消光与散射；
       - 超出 `_VolumetricFogFar` 的超远景云距，仅对 `max(cloud_dist - _VolumetricFogFar, 0.0f)` 这一段叠加物理大气 Aerial Perspective 衰减，彻底避免重叠计算。
2. **Cloud Solar Atlas 升级（双级联 + 全模式覆盖 + 平滑过渡）**
   - **双级联（Cascade 0 + Cascade 1）**：
     - Cascade 0（近景）：`256×256`，以相机 XZ 为中心覆盖 `4096–6144 m`（约 **16–24 m/texel**），确保近中景体积雾内呈现锐利的丁达尔光束；
     - Cascade 1（远景）：`256×256`，覆盖 `28000–32768 m`（约 **110–128 m/texel**），无缝衔接大尺度云影。
     - 采样端 `cloud_solar_visibility.hlsli` 优先采 Cascade 0，边缘 10% 区间与 Cascade 1 线性融合。
   - **全模式覆盖**：移除 `VolumetricClouds.cpp:450` 对默认全局云的跳过限制，让所有云模式统一走同一密度场接口烘焙阴影图集。
   - **日出/日落平滑淡出**：将 `sun.y < 0.1 * len` 硬截断改为 `float sun_fade = smoothstep(0.05f, 0.18f, sun_dir.y)`，在图集写入端或 `SampleCloudSolarVisibility` 端 `lerp(1.0f, atlas_vis, sun_fade)`，消除低太阳角突变。
   - **调制体积雾环境散射**（`volumetric_light.hlsl:201-208`）：
     - 除用 `cloud_vis` 衰减 `directional_source` 外，对 `environment_source` 施加适度遮蔽，例如：
       ```hlsl
       float ambient_cloud_occ = lerp(0.45f, 1.0f, cloud_vis);
       environment_source *= ambient_cloud_occ;
       ```
     - 避免厚云下方雾体泛白，增强光柱与阴影区的明暗层次。
   - **相对相机/地形基准面优化**：烘焙接收面高度由硬编码 `0.0f` 改为 `min(cam_pos.y, min_cloud_base - 100.0f)`（或取场景基准高度），减少高海拔地图上的斜投影误差。

### Phase 3：光照物理质量升级

**目标**：让所有云模式具备一致的物理大气着色、通透的银边与丰富的立体层次。

1. **全模式启用大气透射 LUT 与地面反弹**
   - `VolumetricClouds.cpp:141-142`：移除 `_params._params.x > 3.5f` 判断，始终向云 Compute Shader 绑定 `solar_lut_handle`（大气 Transmittance LUT）与天空着色参数。
   - `cloud_fog_trial.hlsli`：将 `getValFromTLUT` 太阳光大气衰减与 `ground_bounce` 云底暖色反弹移出 `if (reference_congestus)` 分支，使其对所有预设和 Authored Regions 生效。
2. **双瓣相位函数 + 能量守恒多散射 + Powder 效应**
   - **Dual-Lobe Henyey-Greenstein**：
     ```hlsl
     float DualLobeHG(float cos_theta, float g_forward, float g_back, float blend)
     {
         return lerp(PhaseHG(cos_theta, g_back), PhaseHG(cos_theta, g_forward), blend);
     }
     ```
     推荐初始参数：`g_forward = 0.80`、`g_back = -0.30`、`blend = 0.72`（前向银边突出，背光面保留柔和回散射）。
   - **多散射 Octave 近似（Frostbite / Hillaire 风格）**：对 `oct = 0..3`，第 `n` 阶散射衰减系数取 `a^n`（贡献权重 `0.5^n`）、光学厚度缩放 `b^n`（`0.5^n`）、各向异性衰减 `c^n`（`0.5^n`），确保高阶散射趋向各向同性，厚云内部不发死黑。
   - **Powder Effect**：在背光厚云处引入 `powder = 1.0f - exp(-2.0f * light_optical_depth)`，并随视角 `lerp(1.0f, powder, saturate(-cos_theta * 0.5f + 0.5f))` 温和调制，突出云块褶皱的暗边细节而不导致迎光面过曝。
3. **物理梯度环境光**
   - 采样天空 LUT 的天顶色 `sky_zenith` 与地平线色 `sky_horizon`，按云内归一化高度 `h` 与局部上向透射率混合：
     - 云顶偏 `sky_zenith`（冷蓝）；
     - 云底偏 `sky_horizon` 与地面反弹色 `ground_albedo * sun_irradiance * sun_up_factor`；
     - 结合上向短距光程（1–2 次垂直采样）实现真实的云腔自阴影（Ambient Occlusion）。

### Phase 4：建模细节与时域稳定性升级

**目标**：消除 3D 噪声走样与塑料感，丰富大尺度天际线层次，并保证四分之一分辨率重投影在快速运镜下稳定无伪影。

1. **重构 `DetailNoiseMain`（`volumetric_noise_generator.hlsl`）**
   - 在 `32³` 纹理上恢复 3 通道 Tileable Worley FBM，严格控制频率在奈奎斯特极限内：
     - `R`：`worleyFbm(uvw, 2.0)`
     - `G`：`worleyFbm(uvw, 4.0)`
     - `B`：`worleyFbm(uvw, 8.0)`（最高频子 octave 需截断不超过 16，避免 32 体素网格混叠）
   - 采样端（`cloud_fog_trial.hlsli` / `volumetric_cloud.hlsl`）用 `dot(detail.rgb, float3(0.625, 0.25, 0.125))` 合成完整多频细节。
2. **启用 `_curl_noise` 并做高度分层侵蚀**
   - 在 `VolumetricClouds.cpp` 中将已生成的 `_curl_noise` 绑定到云 Compute Shader（SRV）。
   - 在采样细节噪声前，先按世界 XZ 采样 Curl 向量（重映射至 `[-1, 1]`）偏移细节采样坐标：
     `float3 detail_pos = sample_pos + float3(curl.x, 0.0f, curl.y) * curl_strength * (1.0f - h);`
   - 按归一化高度 `h` 混合细节形态：低处（`h` 小）偏向 `detail`（拉丝/轻柔云底），高处（`h` 大）偏向 `1.0 - detail`（翻涌/菜花状云顶）。
3. **风场统一与高空卷云层（可选扩展）**
   - 统一使用 `_WindAdvectionCur` 驱动全局云与 Authored Region，并叠加高度风切变 `sample_pos.xz += wind_dir * h * shear_amount`，使高耸积云呈现自然倾斜姿态。
   - 在 3D 云层之上（如 `10–12 km` 处）增加单次射线-球面求交的 **2D 卷云（Cirrus）薄层**，复用 `_curl_noise` 扭曲 2D FBM，并与同一套 `getValFromTLUT` 太阳光透射联动，以极低开销显著提升高空层次。
4. **升级 `CloudReprojection` 时域稳定性**
   - **云专用重投影**：不再依赖前景几何体 `_MotionVectorTexture`，改为用当前像素的云体世界坐标 `world_pos = cam_pos + ray_dir * cloud_dist` 乘以上一帧 `_MatrixVP_Pre` 反算 `prev_uv`（无云区域则用远球壳交点）。
   - **3×3 邻域 Clamping 与越界回退**：对当前帧（或当前帧+刚更新像素）的 3×3 邻域计算均值/方差包围盒（或 min/max），裁剪历史采样值；当 `prev_uv` 超出 `[0, 1]` 或相机/云参数剧变时直接回退当前帧评估，消除边缘黑块与拖影。

## 4. 实施顺序与验证方案

### 4.1 推荐落地里程碑

| 里程碑 | 包含内容 | 预期收益 |
| :--- | :--- | :--- |
| **M1** | Phase 1 全部修复（深度合成、线性曝光、调度去重、Legacy 收敛） | 彻底消除几何体轮廓黑边、穿云消失与曝光失真 |
| **M2** | Phase 2（加权云距前景雾、去双重 `air_t`、双级联 Cloud Solar Atlas + 环境雾遮蔽） | 云雾一体感显著提升，近中景丁达尔光束清晰无跳变 |
| **M3** | Phase 3（全模式 TLUT + 地面反弹 + 双瓣 HG + Powder + 天空梯度环境光） | 日出/正午/黄昏光照物理一致，积云立体感与银边明显改善 |
| **M4** | Phase 4（Worley DetailNoise、Curl 扭曲侵蚀、风切变、云专用 Reprojection、可选 2D 卷云） | 云体质感摆脱噪点/球状感，动态运镜无拖影 |

### 4.2 验收与回归测试清单

1. **深度遮挡与轮廓测试**：在包含远山/高层建筑的测试关卡中，验证云层可自然包裹远景山峰，物体边缘在静止与运镜时无黑边、无锯齿闪烁。
2. **云雾一致性测试**：
   - 将云层高度/覆盖率调至跨越 `_VolumetricFogFar`，对比云边（`0 < alpha < 1`）与相邻天空像素的雾色连续性；
   - 切换 `reference_congestus` 与常规模式，验证不再出现远景云双重发灰。
3. **云影与丁达尔光束测试**：
   - 正午/斜射（30°）条件下检查近中景体积雾内光柱边缘锐度（对比 256 m/texel vs 20 m/texel）；
   - 将太阳仰角从 `15°` 连续降到 `2°`，确认无突变闪烁，且云下阴影区雾体环境光有明显压暗。
4. **时域稳定性与性能测试**：
   - 开启 Tile Render，进行 90° 快速转头与前景物体高速横穿屏幕测试，检查无鬼影、无屏幕边缘黑边；
   - 对比 M1–M4 各阶段 `VolumetricClouds_Compute`、`SolarAtlasPass` 与 `VolumetricFog_LightInject` 的 GPU 耗时增量（目标：双级联 `256×256` 图集 + 加权云距输出整体增量控制在 `< 0.3 ms @ 1600×900`）。

### M2a checkpoint: opacity depth and one foreground air application

- CloudMain writes a frame-current per-view R32_FLOAT distance in **ray metres** alongside RGBA cloud radiance/transmittance. Zero means no contributing cloud. The write uses front-to-back opacity loss, not average raw density or shell entry. R32 is intentional: metre distances for authored regions may exceed raw FP16's 65.5 km range. Cost is one full-resolution 4 B/pixel surface (about 7.91 MiB per 1920×1080 view); GPU-time impact not measured.
- The fog-aware blit point-samples that same pixel, converts ray distance to view-Z, and applies the already-existing premultiplied foreground-air expression exactly once. Its result is composited over the already-fogged scene with ONE/SRC_ALPHA. The no-fog pass still uses the plain cloud blit.
- Reference-only empirical in-march distance haze is removed. This does not remove local cloud lighting through the atmospheric LUT; the remaining view-air lookup is limited to the existing froxel depth range. No far-range residual aerial perspective or solar atlas cascades, altitude/fade, or ambient-occlusion changes are included here.
- Sparse update stays disabled: it does not currently carry distance with depth-validated history. The new sidecar belongs only to the current full-resolution dispatch. M2a does not certify the tiled path.
### M2b/M2c landing checkpoint (local only)

- M2b builds two per-view aerial perspective fields (96x54x64 RGBA32F each, 10.125 MiB/view nominal texture data, excluding allocation padding). The procedural-perspective path uses existing solar transmittance/multiscattering LUTs. With local fog, the aerial prefix starts behind its terminal view-Z; without fog, it starts at the camera near plane. Unsupported cameras, HDRI, missing LUTs or a dispatch not recorded retain the M2a cloud/fog composition. No prototype opt-in is required. No tile-history change or old empirical tint.
- Existing engine GPU timestamp result, RTX 5070, 1600x900 independent Editor runs: Congestus no fog AP prefix .01919 ms, compose .01687 -> .04587 ms (~.04819 ms prefix plus compose delta); authored 7 km fog AP prefix .01778 ms, compose .02194 -> .03180 ms (~.02764 ms prefix plus compose delta). Medians of 18 rolling-average polls per boot (64-slot engine window); not whole-frame GPU time and not exclusive GPU ownership. These measurements are from the verified prototype, before removal of its opt-in gate.
- M2c uses one baked solar transmittance for both ground and fog: smoothstep over normalized sun Y .05 -> .18 (2.87 -> 10.37 degrees). Matched native 5.85-degree comparison: 65,536 valid samples, expected blend RMS .000243, max .000488 with RGBA16F. 5.65-degree capture confirms a valid atlas below the old hard cutoff. An 8-degree 1600x1000 no-fog native image also passed a visual smoke check.
- Dual cascade, robust near/far footprint and cloud ambient attenuation are still separate M2 follow-ons. No default cascade/ambient change is included here.

### M2 follow-up status (local)

- Keep the existing single solar atlas. Defer dual cascade: matched RTX 5070 tests preserved the old far tile but added about 0.314 ms in the bake plus 0.044 ms in fog injection at 1600x900, with little visible benefit. These early figures were read from the old rolling display and are directional evidence, not precise performance acceptance. The cheaper 128² near tile did not show useful extra shadow detail in the tested moving/high-camera cases; neither dual variant is the default.
- Do not substitute projected Weather Map density for the far solar march: at 5.85° it saved about 0.291 ms in fence-completed atlas measurements, but 14,972 far texels were false shadows in the reference fixture. An air receiver only 800 m from the camera sampled the approximate region (10.67 km in projected atlas space) and changed from T=1 to T=0.648. All-zero painted coverage passed, but did not qualify the approximation for use.
- DX12 GPU timer fixed locally: readback pointer uses the allocated sample offset, and a pass-timestamp slot is read only once its own direct-queue submission fence completes. Retain the latest completed measurement if missing/in flight; reuse a free sibling if the preferred slot is busy, and do not wait or overwrite occupied slots. The rolling panel is not a frame-weighted metric for intermittently skipped passes. The scratch independent timestamp witness matched 75/75 updates and no samples for 75 absent frames; moving cadence matched 78/78 updates, no samples for 72 absent frames. Current main Debug Editor compiles and links. Old rolling medians from before this fix are not used as the new gate.
- Single-atlas edge quality and fog environment-only attenuation remain isolated validation cases; no default changes here. Keep direct fog shadowing on its existing solar-atlas path, and never multiply the already-shadowed direct and environment terms together for ambient testing.

- Single-atlas edge follow-up (local): shared consumer fades to neutral over the smaller of four atlas texels and 450 ground-plane metres. Bake footprint, hard validity, horizon fade, texture, update cadence and lighting terms do not change. Matching 150 consecutive native submissions at 5.85° on the 256² reference show the same front shadows. Sampling fixed world positions on the captured atlas across the motion path reduces the worst boundary step in the 1,239-point sweep from 0.345 to 0.124 in T (two texels gives 0.223); front 15 km T=0.66100 unchanged. This is not zero residual flicker or a universal guarantee. Native 22° authored 128² validation keeps all 16,384 atlas texels and 1,566,720 integrated fog voxels byte-exact, preserves shadowed ground samples at forward 9/12/15 km, and returns neutral T=1 in all 16,384 zero-paint samples. The cap prevents the much coarser authored grid from gaining a >1 km feather. The reference test changes the shared consumer only (no new GPU pass); fog injection rolling medians were about .0272/.0289/.0286 ms for hard/2/4 texel arms. Do not claim a whole-frame performance gain.
- Fog environment-only ambient experiment remains OFF. Its direct-only paired control (environment source zero in both arms) is byte-exact for all 1,566,720 integrated fog voxels; full paired fog alpha and atlas are unchanged, and only environment radiance is attenuated. Final center-fog image change is small (~.38/255 at 5.85°, ~.20/255 at 22°; authored fixture). A sun-path guide is not hemispherical ambient occlusion, so do not enable this subtle approximation by default or multiply already-shadowed direct lighting a second time.
- Local verification after the capped shader change: normal Debug Editor, DX12 offscreen authored daylight at 960x540, successfully captured the atlas, integrated fog and final PNG. Standalone DXC also compiled both current local shader consumers (deferred lighting and fog atlas light injection). No staged files, commits or remote changes were made.

### 2026-12-20 M3 local integration checkpoint

- The authored path exposes two orthogonal Environment controls: Cloud Underside Fill [0,1] (default 0.35; 0 disables only this fill) and Unified Cloud Sun Scattering (default off; an actual CloudMain compute variant). The variant is selected only for authored cloud regions with a procedural sky and ready atmosphere transmittance LUT. The existing reference and texture-sky behavior stays unchanged. Changing either control invalidates cloud history. No additional render pass, cloud solar atlas lookup, exposure, or shape changes.
- Native RTX 5070 DX12 on a clean paired Debug Editor/Engine build: fixed 8.5° authored backlight, 960×540, four arms. Original/0, original/0.35, unified/0, unified/0.35 dark-region linear Y: 0.03681 / 0.04053 / 0.02942 / 0.03311. Atlas/fog inputs match byte-for-byte for all four arms. Named Cloud Compute GPU medians (12 warm polls): 1.649 / 1.676 / 1.884 / 1.917 ms respectively, not whole-frame timing.
- Confirmed the real generated Engine schema and archive support old fields omitted (0.35/false) and explicit round trips; a fresh old-schema native fixture also matched atlas/fog. An initial unchanged fixture gave different atlas/fog inputs and was not used for these measurements. Full linked native final comparison is stationary; moving-camera and second-weather production acceptance were not run for this patch.
- This lands the two agreed controls locally; it does not claim the full Phase 3 dual HG/Powder/gradient sky/physical diffuse transport scope is complete.

### 2026-12-20 M4a: repair the 3D mip prerequisite before changing erosion

- DX12 3D mip generation now uses rounded-up thread-group counts, keeps padded threads through shared-memory barriers with a replicated edge, bounds-checks every write, and uses the correct Z strides in the third/fourth group reductions. This is the shared 3D path; 2D generation is unchanged. Static texture inputs/asset authoring, existing Perlin cloud detail, M3 lighting controls and cloud/fog scheduling are unchanged. This is not a general NPOT/large-volume qualification.
- Independent RTX 5070 validation using actual production shader bytecode and matching dispatch/SRV/UAV layout (8/16/32/128³, constant, Z ramp, Z impulse and periodic RGB, poisoned unproduced mips): 8,227 wrong texels in the old path, zero after repair, of 9,757,840 checked. Production Engine wrapper VIEW-MIPMAP: 20 cases, 81 generated mip levels including legacy 2D controls, 9,763,621 texels with zero mismatches and DX12 validation errors, exit 0. Three existing 2D 8² tail levels remain outside numerical validation; no tested 3D mip is omitted.
- Paired native fixed side-lit Congestus smoke retains the same Perlin and lights. At alpha > 0.1, screen coverage 24.6003% → 24.6246%, IoU 0.9910, mean absolute T 0.00209. Named cloud compute 12-poll medians 10.21 → 9.64 ms, not a guaranteed gain or a full-frame measurement. No new per-frame pass.
- The isolated 32³ Worley trial stays out of main. Valley-type authored case improved the chosen edge metric only 2.25%; after both tower arms used the same diagnostic LOD clamp, it improved only 0.13% with coverage stable. An earlier uncontrolled distant coverage loss was rejected, not counted as detail improvement. Retest erosion on the now-correct mip chain before moving to curl/height layering; wind shear, cloud reprojection and optional cirrus are not complete.

### 2026-12-20 M4a: clouds now bind all generated 3D mips

- CloudMain and CloudSolarAtlasBake explicitly select the existing full-range 3D SRV for Shape and Detail only. Each pass declares all mips as sampled RenderGraph access. Legacy default/single-mip bindings and mip generation UAVs remain single-mip where previously selected; no new texture/pass, weather map, density equation, M3 lighting or asset change.
- DX12 RTX 5070 shader witness, both consumers: Shape 128^3 sees 8 rather than 1 mip, Detail 32^3 sees 6 rather than 1. Mip 0 is exact at 20 sampled positions, and all three channels at the final 1^3 mip have zero spatial variance. The old descriptor returned mip 0 for every LOD. Separate instrumented captures were not used to judge final image or GPU timing.
- Uninstrumented 960x540 low-side weather tests: authored alpha > 0.1 coverage 20.244% to 20.240% (IoU 0.9978), Congestus 24.540% to 23.893% (IoU 0.9706). Main silhouette remains; in Congestus >20 km alpha > 0.1 pixels 27,869 to 25,216 (less distant wispy detail). Shared atlas validity is unchanged; T MAE 0.000063/0.002577 authored/reference. Congestus atlas P95 0.0156, locally up to 0.143. Warm named cloud compute medians 1.516 to 1.543 ms authored and 11.313 to 9.534 ms Congestus, with bake 0.208 to 0.243 ms and 1.124 to 1.227 ms respectively. Not identical rendering work or frame-time gains.
- In 96 matched Congestus motion frames (300 to 1,399.64 m altitude), common-edge adjacent-frame T RMS 0.1061 to 0.1041, frame P95 0.1721 to 0.1693. This is limited to the tested trajectory, not a general temporal stability claim.
- On cold startup, the shared cloud owner now waits to record either consumer until Shape/Detail/Curl noise and MipmapGen3D have ready bytecode and native pipeline. It checks again on a later render call without adding a compilation wait. Existing one-time procedural dispatches/mips are queued on the direct queue before the first dependent graph. The prior intermittent skipped DetailNoiseMain dispatch could leave unwritten density (fixed-camera coverage 16.462% vs 23.893% with valid noise; atlas T MAE 0.12875).
- Readiness probe with 420 deliberate startup deferrals saw neither cloud view nor atlas GPU timestamp across 39 samples, then both passes appeared; post-release 65,242 valid atlas samples were bit-exact to the good warm full-chain capture. Native VIEW-MIPMAP under debug layer and GBV: 20 cases, 81 generated levels and 9,763,621 verified texels, zero incorrect texels/validation errors. Three legacy 2D tail levels stay outside that oracle.
- The edge-residual and height-curl experiments were not accepted and are not included. Shape authoring, cloud-type-specific erosion, shear and temporal reprojection remain separate M4 work.



### 2026-12-20 M4 收尾：生产基线已定，原 Phase 4 部分验收

本地整合记录：独立且已验收的 3D mip 修复及回归测试已记入本地 master，提交 cc73183d。完整链 SRV 和原子化冷启动保护已在当前 master 工作树；其云渲染文件同时包含前序里程碑改动，未混入本次独立提交。保留所有原有修改，未推送远端。

| 原 Phase 4 条款 | 实际状态及证据 | 处置 |
| --- | --- | --- |
| 32³ 可平铺 RGB Worley FBM（2/4/8，最高频不超过 16），三通道按 .625/.25/.125 混合 | 正式 DetailNoise 保留 Perlin，Authored 密度仍采 R。已修 3D mip 的 Z 步长、尾级与边界；CloudMain 和共享 SolarAtlas 使用完整 mip 链。原生 20 项、81 个 mip、9,763,621 个 texel 对照无误。隔离 Worley 的边缘指标在山谷约 +2.25%、塔云约 +0.13%，不足以替换现状。 | 正确性修复已通过；原形态目标未通过。 |
| Curl 高度扭曲与分层侵蚀（底部/顶部形态混合） | Curl 已生成但未进入正式云密度采样。已修复冷启动间歇读到未生成密度的问题：七条 noise/mip dispatch 原子化；故障注入 220 次未提前消费，正常释放后参考图集 65,536 个 T 精确恢复。有效 55 m Curl 样片收益难辨，CloudMain/Bake 约 +.090/+.038 ms；较强样片约多花 1.1 ms CloudMain，未采用。 | 启动修复已通过；Curl/分层侵蚀延后。 |
| 全局云与 Authored Region 统一世界风场、加入高度风切变 | Authored 已消费 ECS 的 _WindAdvectionCur，区域与画刷覆盖仍锚定世界坐标；普通非 Authored 和参考分支仍有基于时间/速度的旧平移。隔离风切变验证了不同高度差分位移，但没有较明显的画面收益，未进入正式路径。 | Authored 全局风已具备；全路径统一和风切变未完成。 |
| 可选 10–12 km 2D 卷云 | 未接入。 | 可选延后，不阻塞本轮收尾。 |
| 四分之一分辨率云专用重投影：云世界坐标、无云远球壳、3×3 历史裁剪及越界/突变回退 | 正式 tile 路径保持关闭，使用全分辨率。原生 64 姿态试验中，3,686,400 个有效稀疏采样输入匹配、切镜历史归零；但保留已采样像素的 C2，活跃云 RGB RMS 对密集参考从纯空间方案的 .004097 升至 .005067（+23.7%），且省时有限。 | 该原型拒绝入主线。原计划的 90° 快速转头及高速前景遮挡验收尚未执行；小角度自阴影切档试验不是此项验收。 |

### 局部自阴影默认档

- volumetric_cloud.hlsl:56/59 的两档质量均为 8，cloud_fog_trial.hlsli:332 的参考浓积云为 24。当前正式渲染与 Editor 源码（包括未跟踪的源文件）未检出本轮 8/6 硬切档、软过渡或优化/运动诊断开关。VolumetricClouds.cpp:291/810 禁用稀疏路径。
- 生产 -O3 云 shader、Debug Editor 宿主、RTX 5070、640×360 同进程试验，8→6 让 CloudMain 省约 .126–.175 ms，但逆光暗部中位亮度 -5.72%；单独减少 DetailNoise 或第二次 ShapeNoise 读取没有可靠收益。
- 64 帧匹配角度切档试验中，硬切造成原始云底亮度约 ±2.05% 中位台阶；双积分软过渡将旧切点 HDR P95 从 .00539 压到 .00181，却要在过渡带算 14 次潜在密度求值，两次持位复测比固定 8 步多约 1.01–1.05 ms。两条路都不启用；证据不涵盖 30° 仰角跨越或实际后 TAA 闪烁。独立的云透射率与共享地面/雾图集保持一致。
- 原总体清单还包括远景遮挡、跨雾距、云影与远近图集预算；不能把旧局部证据合并称为全链路通过。原组合预算为 1600×900 双级联图集 + 云距输出额外 <0.3 ms，之后采用单图集，不能拿本轮 640×360 自阴影指标抵扣。

#### 最短下一步

若项目接受生产基线型收尾：保持固定 8，不再为凑里程碑重启失败原型，单列形态与时域后续。若坚持原版 Phase 4：先明确 Worley/Curl 是否仍是指定算法，再用固定山谷/高耸积云的对照验收可见形态收益；另验统一风场及云重投影，补原要求的 90° 快速转头、高速前景遮挡、动态天气与完整 GPU 基线。卷云继续可选。

建议状态语：**M4 当前生产基线与工程取舍已收尾；原 Phase 4 部分验收，云形态、全路径风场/风切变及四分之一分辨率云时域路径延后。**
