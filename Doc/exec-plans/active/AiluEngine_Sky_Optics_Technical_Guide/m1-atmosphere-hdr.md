# M1 — 大气散射数值、方向与 HDR 契约

## Purpose

先让已存在的天空 LUT 体系在数值和颜色域上可信，再实现光晕。**先做 Debug 仪表，再修改算式；不能把“天空更亮/更蓝”直接等同于“修好了”。**

## Scope

1. Sky-View LUT 的积分与存储范围、稳定性、物理方向和 UV 映射。
2. 太阳方向选择的一致性、天空旋转契约、无太阳场景降级。
3. 大气相函数/射线光程/高度的边界情形。
4. Sky Pass / IBL Cubemap 烘焙 / Postprocess 的 scene-linear 和 Pre-Exposure 一致性。
5. 只在必要时增加简洁的参数结构与脏标记。

## Non-goals

不实现高空大气、Aerial Perspective、真实多次散射全路径积分，不改写全部程序天空 UI，不引入 Lens Flare。

## Architecture Constraints

- 保留 `EnvironmentSystem` 资源 owner；LUT 生命周期、Cubemap/SH 不迁移到 Postprocess。
- Transmittance 和 Multi-Scatter 可在大气参数变化时才更新；Sky-View 还需在太阳方向和观察高度变化时更新。
- `.alasset` 与 Reflection 资产兼容；`skybox.alasset` 指向 `sky_atmosphere.hlsl`，真正 Procedural Sky 入口不是同名 `skybox.hlsl`。
- 重排 LUT 资源需确保 `EnvironmentSkyLUT` 的 `builder.Read` / `Write`、`DrawSkyBox` 的 `builder.Read` 和 CubemapGen 的依赖链仍成立。

## Baseline / 关键源码

- `Engine/Res/Shaders/hlsl/Compute/atmosphere_lut_gen.hlsl`：积分段 `lum += saturate(scatteringIntegral*transmittance)`；`SkyLightGen()` 最终 `_SkyLightLUT[...] = saturate(float4(lum,1.0))`。
- `Engine/Res/Shaders/hlsl/atmosphere_common.hlsli`：固定观察点 `viewPos=(0,6.3602,0)` Mm，`groundRadiusMM=6.360`、`atmosphereRadiusMM=6.460`、Cornette-Shanks 类 Mie 相函数 `g=0.8`。
- `Engine/Src/Render/Environment.cpp`：Transmittance、MultiScattering 启动期生成；SkyViewLUT 根据太阳方向变化重算；Cubemap/SH 重烘设角度阈值。
- `Engine/Src/Render/Renderer.cpp`：`PrepareLight()` 逐个 Directional 更新 `_MainlightWorldPosition`，最终保留最后一个；`EnvironmentSystem::Update()` 找到第一个。
- `Engine/Res/Shaders/hlsl/sky_atmosphere.hlsl`：`GetPreExposure()` 已在返回 HDR 色值时乘入。

## Target Outcome

1. HDR LUT 保留正的高动态范围，不以 `saturate` 截断合法辐亮度；没有 NaN/Inf。
2. 太阳方向由同一场景抽取逻辑决定；法线、天空 LUT、Sun Disk、未来 Lens Flare 使用相同单位向量。
3. 非线性 Sky LUT UV 编码/解码对应，太阳天顶、地平线、太阳地下退化稳定。
4. 关闭新参数时旧资产仍可加载。环境 Cubemap 不含相机曝光，屏幕天空仅在最终 HDR 输出处施加 P。

## 算法 1：大气路径积分的真实计算域

从观察点 `x` 沿方向 `v` 进行单次散射，沿路径长度 `s` 的递推为：

\[
T(s) = \exp\left(-\int_0^{s}\sigma_t(x+tv)dt\right),\qquad
L(v)=\int_0^{s_{max}}T(s)\,\sigma_s(x+sv)\,L_{in}(x+sv,v)\,ds.
\]

按段积分，在段内消光 `sigma_t` 和光源项 `S` 近似常值时：

\[
\Delta L_i = T_i\,\frac{1-\exp(-\sigma_{t,i}\Delta s_i)}{\sigma_{t,i}} S_i,
\qquad T_{i+1}=T_i\exp(-\sigma_{t,i}\Delta s_i).
\]

这里 `S_i` 是**单位长度散射源项**，例如 Rayleigh 的 `sigma_s_r * (phase_r * T_sun + multi_scatter)` 与 Mie 项之和；RGB 除法为逐通道。

### 重点 A：`saturate()` 破坏 HDR 能量

- 现有 `saturate(ΔL_i)` 会改变每段能量，即使最后一段值不大，也可能整体超过 1。
- 最后 `saturate(L_total)` 会永久剪除 >1 的辐亮度，导致过曝/金色光晕/物理曝光失真。
- `RGBAHalf` 可以储存大于 1 的正数，**不能把纹理格式能存 HDR 与目前写入内容真的保留 HDR 混为一谈**。

建议先增加单独 Debug Compare 模式：原版 LegacyClamped、NoSegmentClamp、FullyUnclamped 分别生成 LUT，记录 min/max、平均、>1 占比、NaN/Inf 数量和截图。确定结果有限且正确后才真正移除截断。

示意积分（伪 HLSL）:

```hlsl
float3 IntegrateAtmosphere(float3 ray_origin, float3 ray_dir, float3 sun_dir, float distance_max, uint step_count)
{
    float3 result = 0.0.xxx;
    float3 transmittance = 1.0.xxx;
    if (distance_max <= 0.0 || step_count == 0u) return result;

    float segment_size = distance_max / step_count;
    for (uint step_index = 0u; step_index < step_count; ++step_index)
    {
        float segment_begin = segment_size * step_index;
        float3 sample_pos = ray_origin + ray_dir * (segment_begin + 0.5 * segment_size);
        float3 rayleigh_scattering, extinction;
        float mie_scattering;
        getScatteringValues(sample_pos, rayleigh_scattering, mie_scattering, extinction);

        float3 source_radiance = EvaluateScatteringSource(sample_pos, ray_dir, sun_dir, rayleigh_scattering, mie_scattering);
        float3 segment_transmittance = exp(-extinction * segment_size);
        float3 segment_integral = (1.0.xxx - segment_transmittance) / max(extinction, float3(1e-6, 1e-6, 1e-6));
        result += transmittance * segment_integral * source_radiance;
        transmittance *= segment_transmittance;
    }
    return max(result, 0.0.xxx);
}
```

`EvaluateScatteringSource()` 表示原 `rayleighPhase/sunTransmittance/psiMS` 组装，不是仓库已有函数。对于非常小的 `extinction * segment_size`，更稳定的表达应逼近 `(1-exp(-x))/extinction -> segment_size`；可在 `x<1e-3` 时使用 `segment_size*(1-x/2+x*x/6)` 的二阶近似。这里只需在数值实测出现明显取消误差时再做。

### 重点 B：当前路径推进没有恰好到达 `tMax`

原版 `newT=((i+0.3)/numSteps)*tMax`，最后一步到 `(N-0.7)/N*tMax`，未覆盖最后 `0.7/N` 长度；既然采用分段常值积分，更干净的是用 `(i+0.5)*ds` 作积分采样位置，段长度始终 `ds=tMax/N`，累计 `N` 次覆盖完整路径。这属于数值行为改变，需单独对比后合并，而非与曝光标定同一步改。

### 重点 C：区分相函数与太阳强度

`getMiePhase(mu)` 当前不是简单 Henyey-Greenstein，而是带 `(1+mu²)` 的 Cornette–Shanks 风格相函数：

\[
P_{CS}(\mu,g)=\frac{3(1-g^2)(1+\mu^2)}{8\pi(2+g^2)(1+g^2-2g\mu)^{3/2}}.
\]

`getRayleighPhase(-mu)` 与 `getRayleighPhase(mu)` 数值一样，因为 Rayleigh 只含 `mu²`。对于 Mie 需要严格维持 `mu = dot(view_towards_pixel, towards_sun)` 的号约定；**不要将把 `g` 调大等同于增加“相机 lens flare”**。

`getScatteringValues()` 用每 Mm 系数、视线距离单位也要是 Mm；如果将某段改成米却没换系数，会立即出现不合理的指数消光。

## 算法 2：Sky-View LUT 参数化与极点稳定

当前 Sky LUT 以 `u` 存太阳相关方位角，`v` 存非线性 altitude：

\[
v=\frac12+\frac12\,\mathrm{sign}(a)\sqrt{\frac{2|a|}{\pi}},
\quad a = \theta_{horizon}-\theta_{view,up}.
\]

编码/解码必须在同一个数学定义下成对校验：对指定高度、太阳高度和随机单位视线生成 `u,v`，再逆变换回 `ray_dir`，比较角误差（极点处只验证颜色连续、不能强行要求唯一 azimuth）。

`right = cross(sunDir, up)` 当 `sunDir` 平行 `up` 时长度为零。在构建基底时：

```hlsl
float3 up = normalize(view_pos);
float3 sun_horizontal = sun_dir - up * dot(sun_dir, up);
float horizontal_length = length(sun_horizontal);
float3 forward = horizontal_length > 1e-4 ? sun_horizontal / horizontal_length : BuildStableTangent(up);
float3 right = normalize(cross(forward, up));
```

注意 `BuildStableTangent` 是概念辅助函数：需在固定世界 X/Z 中选择不与 `up` 平行的轴，再归一化叉积。符号/横纵顺序需要以当前 `SkyLightGen()` 的 `sunDir=(0,sin(alt),-cos(alt))` 验证，不可未经测试就替换。太阳接近天顶时若任意选择基底，画面颜色必须连续；可对近极点基底保持上一帧稳定方向，但如果 LUT 更新依赖了相机历史，需要考虑多相机一致性。优先使用确定性回退基底即可。

LUT 采样时 `acos(dot(...))` 加 `clamp(-1,1)`；对 `normalize(projectedDir)` 在近 0 时提前分支；UV 边缘最好使用半 texel clamp、防止 seam 和 clamp sampler 的边界重复采样，但由于 `u` 本质环状，**不能机械修改为 Wrap**，须先验证当前 0/1 端是否连续。

## 算法 3：主太阳选择 / 环境旋转 / 无太阳

### 选取同一个太阳

`EnvironmentSystem::Update()` 目前第一盏 Directional，`Renderer::PrepareLight()` 逐次覆盖最终最后一盏。建议统一为主太阳概念：

1. 从有效的、启用状态 Directional 中选确定性的一盏（最小 Entity ID、显式 Main Sun 标记，二选一；当前最小侵入用现有确定性策略）。
2. 场景抽取阶段将 `sun_valid`、`sun_direction_world`、`sun_rgb_radiometric`、`angular_radius_deg` 一同作为一份帧数据；同一帧由 Sky LUT、SkyPass、Visibility、Volumetric Fog 共用。
3. 原 `Mainlight` CB 仍可以设置合法 fallback 朝向防止 normalize(NaN)，**但必须同时有 `sun_valid=false`**，防止无 Directional 时画面里出现虚拟太阳圆盘。
4. 区分 `_LightDir`（光照传播方向，太阳→地面）和 `sun_dir`（地面→太阳），目前 Shader 使用 `sun_dir=-_MainlightWorldPosition.xyz`。建立单元测试：光方向 `{0,-1,0}` 时太阳位于天顶。

### 环境旋转不能只旋天空、太阳仍沿原来的世界方向

Procedural Sky 的 ray 取样旋转 `_EnvironmentRotation` 后与未经相同变换的 `sunDir` 点乘，容易让背景太阳和实体光方向错位。选一条明确约定：

- 推荐：Procedural Sky 与方向光物理绑定，不提供独立旋转太阳的场景效果；如果允许旋转背景方位，则 `ray` 与 `sun` 的相对变换仍应保留一致。
- Texture Sky 的环境旋转用于贴图采样，可继续支持与场景主光独立配置；Lens Flare 默认只跟场景主方向光，不根据纹理中最亮像素猜太阳。

变更旋转语义可能使旧场景外观不同，应以兼容默认或迁移标记控制；Cubemap 生成也应应用相同约定。

## 算法 4：预曝光和 Cubemap 颜色域

记录四个变量：原始场景辐亮度 `L_scene`、当前帧预曝光 `P`、屏幕 HDR `C_pre=L_scene*P`、当前相机曝光 `E`；进入 ToneMap 为 `C_display_input=C_pre*(E/P)=L_scene*E`。

- SkyView/Transmittance/MultiScattering LUT：`L_scene` / 无 P。
- 环境 Cubemap/IBL/SH：不随当前相机曝光变化。
- `DrawSkyBox` 输出 Camera HDR：`L_scene*P`。
- Cloud/Fog Composite：当前 Fresnel/Fog/Cloud 合成参数的预曝光应只作用在相机颜色部分。对颜色为 `C_scatter` 和透射 `T` 的组合：`C_out=C_bg*T+C_scatter*P`。
- `ToneMappingPass` 当前会 `* (exposure/GetPreExposure())`，不要把 ToneMap 再放回 Sky Shader。

### Cubemap 采样中的另一处风险

`CubeMapGenPass` 当前直接使用 Procedural Sky 材质生成六面；大气 `Sun Disk` 也可能烘进去，使 IBL 包含高频、过亮太阳。M1 只检查其数值和预曝光，M2 才作 “环境基底 vs Sun Disk” 区分。注意当太阳变动未触发 5° 的 IBL 重烘时屏幕太阳实时移动而 specular 环境可能暂滞后，这是现有性能/一致性折中，不是简单错误。

## 实施顺序

1. 建立固定测试组：正午 / 低太阳 / 日落 / 太阳地下 / 无 Directional / 多 Directional / `_EnvironmentRotation != 0` / 视角天顶。
2. 增加 Sky LUT Debug View（Raw R/G/B、Luminance、Heatmap、NaN/Inf/`>1` 统计），抓取旧版数值。
3. 先修 `SkyLightGen` 的最终写出 clamp，量化变化；再修逐段积分 clamp 和全部路径覆盖；逐项截图对比，不允许同时改全部参数。
4. 校核 Sky LUT 正逆映射、极点回退；确认无除零或短时间跳变。
5. 主太阳唯一化；测试 Env 更新脏标记和多光源行为。
6. 校核屏幕渲染与 Cubemap / SH 的颜色域；不在 Shader 中补偿 gamma / 暴力 `PI` 系数来“调回旧外观”。
7. 如果引入 `AtmosphereSettings`，按 Transmittance → MultiScattering → SkyView 的有向依赖树重算，不要把渲染侧 camera-only 的参数加进 expensive `EnvironmentSystem::_resources_dirty`。

## Validation / Acceptance Criteria

- [ ] 3 个 LUT 及相应 RT 不出现 NaN/Inf/负数爆炸；移除 clamp 后 HDR 能量分布已记录。
- [ ] 正午、低太阳、天顶附近运动、朝下、太阳地下均无突变 / UV seam / 纹理采样空白。
- [ ] 输入相同光方向和相同参数时结果确定；无 Directional 不生成虚拟可见 Sun Disk。
- [ ] 主太阳在 `Renderer` 与 `EnvironmentSystem` 中一致；多方向光没有“LUT 首个、Draw 最后一个”的错位。
- [ ] RG 读写依赖清楚，`DrawSkyBox` 和 `GenCubeMap` 不读取未初始化 Sky LUT；`_sky_lut_dirty` 只在有效变更时更新。
- [ ] `P=1` 和 `P≠1` 下除数值舍入外，最终 Tonemap 相同；Cubemap 和 SH 不随相机自动曝光变化。
- [ ] `cmake --build --preset build-debug`、Capture/图像验收完成后才允许进入 M2。

## Decision Log

保留三 LUT；优先数值正确与单太阳一致性；不随手重构 RHI 和云体积算法。

## Surprises & Discoveries

Shadertoy 残留包括固定 `viewPos`、写入 clamp、`sunWithBloom`、经验 tint/PI 倍率；它们不代表三 LUT 结构本身不可用。

## Known Follow-ups / Outcomes / Resume Protocol

后续再加入相机真实高度、Aerial Perspective LUT 和物理光谱；本阶段通过只代表固定观察高度模型在地表可用。验收结果写 `progress.md`，通过后读取 M2。
