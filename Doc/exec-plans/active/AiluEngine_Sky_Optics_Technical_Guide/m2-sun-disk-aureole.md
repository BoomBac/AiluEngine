# M2 — 太阳圆盘、地平线遮挡与大气 Aureole

## Purpose

将当前单体 `sunWithBloom()` 拆成**真实方向的太阳圆盘**与**大气前向散射光晕（Aureole）**，保留 M1 已验证的大气颜色和 HDR 契约，并把未来 Camera Lens Flare 从天空 Shader 中彻底剥离。

## Scope

- 有限角半径的 Sun Disk；太阳在地平线/行星边缘正确消失，支持软边像素覆盖；使用 LUT 透射率。
- 大气 Mie 形成的真实前向散射与可选艺术 Aureole 独立控制，避免重复计亮。
- 与 `LightData::_angular_radius`（默认 `0.265°`）和主 Directional 绑定。
- 场景天空与环境 IBL Cubemap 对 Sun Disk 的不同策略；测试 sunlight/IBL/SH 一致性。

## Non-goals

不实现镜片鬼影/色散、不做屏幕建筑物遮挡（交给 M3）、不引入真实太阳表面纹理或光谱太阳亮度模型。

## Architecture Constraints

- 主要改动集中 `sky_atmosphere.hlsl`、大气公共函数、天空配置传值；`EnvironmentSystem` 仍为天空资源 owner。
- CPU 使用 Scene Directional 单一有效太阳信息；相机曝光不写入 LUT。
- 旧默认天空在模型切换前有截图基线，不把当前经验 `PI` / Tint 系数的纠正与 M2 SunDisk 改造混为一个无法定位的 patch。

## Baseline

`sunWithBloom()`：`sunSolidAngle=0.53*PI/180` 被用于 `cos(sunSolidAngle)`；其中 `0.53°` 通常为太阳角**直径**，而 `_angular_radius=0.265°` 是角**半径**；函数圆盘内部返回 `1.xxx`，圆盘外附加经验 Gaussian/逆距离辉光；随后天空 `lum *= PI * _EnvironmentIntensity` 并 `GetPreExposure()`。对于无实际方向光，`Renderer` 仍可能提供一个方向合法但颜色为 0 的 fallback `_MainlightWorldPosition`。

## Target Outcome

太阳屏幕半径与主光角半径、相机 FOV、输出分辨率对应；有遮挡地平线时看不到地表背后的太阳；Sun Disk、天空 Mie Aureole 和将来的 Camera Flare 可分别开关/调节；渲染 512 Cubemap 时不出现过亮日轮引发的 IBL 高光噪声。

## 算法 1：太阳圆盘在球面上的定义

令 `v` 为当前像素从相机指向远方的单位世界方向，`s` 为地面指向太阳的单位方向，太阳角半径 `α`（**弧度**）。相交条件：

\[
\mu=\mathrm{clamp}(v\cdot s,-1,1),\qquad
\theta=\arccos(\mu),\qquad
\theta\le \alpha.
\]

只需要阈值时可比较 `mu>=cos(alpha)` 避免每像素 `acos`。但圆盘边缘是亚像素几何，直接 `step()` 会在相机运动和云边缘时闪烁。

### 抗锯齿：在余弦域使用屏幕导数

假设 `c=cos(alpha)`，以 `fwidth(mu)` 估计一像素的角宽，圆盘覆盖率近似：

```hlsl
float EvaluateSunDiskCoverage(float3 view_dir, float3 sun_dir, float angular_radius_rad)
{
    float cos_theta = clamp(dot(normalize(view_dir), normalize(sun_dir)), -1.0, 1.0);
    float cos_radius = cos(angular_radius_rad);
    float edge_width = max(fwidth(cos_theta), 1e-6);
    return smoothstep(cos_radius - 0.5 * edge_width, cos_radius + 0.5 * edge_width, cos_theta);
}
```

这对于小太阳圆盘是便宜的近似；在极小半径/低渲染分辨率下，可改用单像素内多重角采样（4/8 个 sample）来得到更准确覆盖率。不要在 Compute Shader 中不加改动地使用依赖 Quad 像素导数的 `fwidth`。

### 半径随 FOV 的几何关系

对于小角度 `α` 和垂直 FOV `fov_y`，焦距的像素表达式：

\[
f_y=\frac{H}{2\tan(fov_y/2)},\qquad r_{px}\approx f_y\tan(\alpha).
\]

例如屏幕 1080 px 高，`fov_y=60°`、`α=0.265°`，得到太阳半径约 `4.33 px`，直径约 `8.65 px`（只用于几何验算，不是固定像素半径）。

## 算法 2：太阳到相机的介质透射率

Sun Disk 辐亮度近似：

\[
L_{disk}(v)=C_{disk}(v)\,L_{sun}\,T(x_{camera},s)\,V_{planet}(x_{camera},v).
\]

其中：

- `C_disk`：角度圆盘覆盖率（0～1）；
- `L_sun`：太阳原始场景线性辐亮度，尚未施加相机预曝光；
- `T`：来自 `Transmittance LUT` 的太阳直射透过率（RGB）；
- `V_planet`：从相机沿当前光线是否先碰到地表球体，碰到则为 0。

伪 HLSL：

```hlsl
float3 EvaluateSunDisk(float3 view_dir, float3 sun_dir, float3 camera_position_mm, float angular_radius_rad, float3 sun_radiance)
{
    float coverage = EvaluateSunDiskCoverage(view_dir, sun_dir, angular_radius_rad);
    if (coverage <= 0.0) return 0.0.xxx;
    if (rayIntersectSphere(camera_position_mm, view_dir, groundRadiusMM) > 0.0) return 0.0.xxx;

    float3 transmittance = getValFromTLUT(tLUTRes, camera_position_mm, sun_dir);
    return coverage * sun_radiance * transmittance;
}
```

**透射率用于太阳光线 `sun_dir`，而行星地平线遮挡判定用该像素的 `view_dir`**，这对半圆落到地平线以下的情况尤其重要。若光源已整体落到地平线以下，还要处理真实太阳的折射/地表遮挡；本轮不模拟大气折射，只做几何遮挡。

### 光源亮度应该如何定？

如果灯光给的是照到单位法向平面上的近似太阳照度 `E_sun`（辐射功率/面积），而太阳为角半径 `α` 的均匀辐亮度圆盘，则：

\[
E_{sun}\approx L_{sun}\,\pi\sin^2\alpha,
\qquad L_{sun}\approx\frac{E_{sun}}{\pi\sin^2\alpha}.
\]

对 `α=0.265°`，圆盘的立体角约为 `πsin²α ≈ 6.72e-5 sr`，因此辐亮度远大于单位入射照度的数字。**重要**：AiluEngine 的 `_MainlightColor` 采用已有 `ECS::GetLightRadiometricScale`，但是否严格等价于上式的 `E_sun` 需先对照方向光 BRDF 和 `LightUnits.h` 校准。不能直接把 `_MainlightColor` 除以 `6.72e-5` 后就声明结果物理正确；先用单独艺术系数和上限保护建立 HDR 可控的实现，再进行灰卡/照度验证。

推荐两个模式：
- **LegacyArtistic（默认兼容）**：亮度沿用引擎当前 scene-linear 尺度，经简单强度参数放大，但不裁到 0～1。
- **Photometric（后续）**：方向光数值已经有清晰物理单位时，严格按照太阳圆盘立体角换算。

最终场景 HDR 只在 `PSMain` 的返回处乘 `GetPreExposure()`，不让大气 LUT、Sun Disk helper、IBL 计算内部多乘一次。

## 算法 3：Aureole（太阳外围大气光晕）

**重要：现有 Sky-View LUT 已经包含 Mie 前向散射。** 较大的 `g` 本身会使太阳方向附近大气变亮。因此：

1. 首先只画 Sky LUT（无附加 `sunWithBloom`），检查 Mie 相函数形成的自然 aureole。
2. 再只增加 Sun Disk，检查太阳位置和地平线。
3. 若摄影风格仍要求更广泛、柔和的 halo，可以另加**明确标为艺术补偿**的响应，而不是把它描述成新的物理散射。

一个简单的双尺度衰减可写：

\[
H(\theta)=A_1\exp[-(\theta/\sigma_1)^2]+A_2\exp[-\theta/\sigma_2].
\]

`σ` 使用弧度参数，避免分辨率影响；例如可从 `σ1=0.8°、σ2=3°` 开始调整，但这只是艺术调参，不是材料常数。**只在天空可见像素计算**；对整个大气增加这个项时必须通过地平线球体测试，避免地下出现圆盘外光晕。

若希望强度依赖太阳物理辐亮度，宜使用有界的艺术缩放曲线，而不是将非常巨大的太阳圆盘辐亮度直接乘入长尾 halo（否则整张天空可能爆亮）。

```hlsl
float EvaluateArtisticAureole(float3 view_dir, float3 sun_dir, float width_rad)
{
    float angle_rad = acos(clamp(dot(view_dir, sun_dir), -1.0, 1.0));
    float width = max(width_rad, 1e-4);
    return exp(-angle_rad * angle_rad / (width * width));
}
```

**Aureole 与 Bloom 的区别**：Aureole 属于天空介质或艺术天空项，它存在于 `SkyPass` 中；Bloom 是相机 HDR 亮部卷积，在 M4 实现，即使 Aureole=0，明亮圆盘也可以产生 Bloom。

## 算法 4：IBL / Cubemap 的太阳处理

现有 `CubeMapGenPass` 使用 Procedural Sky 材质渲染 6 个面。太阳圆盘集中、高亮，可能导致：

- Cubemap 512 尺寸仅能少量像素表示圆盘，太阳随旋转移动出现次像素峰值/不连续；
- Specular Prefilter 与 SH 统计被峰值主导，与方向光直接照明重复计算；
- 对于多个不同 BRDF 粗糙度，预过滤的太阳异常能量比天空底色更敏感。

推荐显式区分输出目的：

| 输出 | Sun Disk | Atmosphere Sky | Aureole | Camera Flare |
|---|---|---|---|---|
| Camera Sky | 开（有真实 Sun） | 开 | 可选开 | 不在此 Pass |
| SkyView LUT | 不含圆盘 | 开 | 基础 Mie 已包含 | 无 |
| IBL Cubemap | 默认关或仅受控保留 | 开 | 按建模模式决定 | 绝对不含 |
| Probe capture | 默认与 IBL 一致；需环境太阳一致性时专门决定 | 开 | 可选 | 绝对不含 |

若出于兼容必须允许 Cubemap 含 Sun Disk，应额外检查**方向光+IBL 双计能量**，并通过积分而非直接点采样近似 Cubemap 面内覆盖，避免过亮尖峰。对天空颜色与 IBL 基底用同样的 LUT/太阳方向；仅把极高动态范围的圆盘单独建模即可。

## 参数与脏标记（先少后多）

建议 API/数据结构方向（示意）：

```cpp
struct SunSettings
{
    bool _disk_enabled = true;
    bool _aureole_enabled = false;
    float _disk_intensity = 1.0f;
    float _aureole_intensity = 0.05f;
    float _aureole_width_deg = 2.0f;
};
```

`angular_radius_deg` 尽量直接从主方向光现有 `_angular_radius` 读取，不在 Environment 再存第二份可冲突的半径。若某场景关闭了主太阳，disk/aureole 必须完全禁用；`SunSettings` 只管视觉参数，不应该导致 Transmittance、MultiScatter、SkyView 不必要的重建。

## 实施步骤

1. Sky Shader 将 `sunWithBloom()` 替换成 `EvaluateSunDisk()`，先**保持画面、保留 Legacy 模式**，只校正角半径与无太阳路径。
2. Debug 模式分别展示 `L_sky`、`L_disk`、`L_aureole`、最终 `L_total`；记录 min/max、天空变亮面积。
3. 先让 Mie 自然光晕不受遮挡，再按需启用可选艺术 Aureole。
4. 在环境 Cubemap 捕获时设定明确的 `include_sun_disk` 标记，并在 IBL/SH 测试场景验证高光变化。
5. 将主太阳半径的 CPU→GPU CB 绑定接入已有数据；不新增一个单例 SunMgr。
6. 测试从日出到日落的方向变化与 Cubemap 重烘阈值，检查不出现“场景 Sun Disk 在动、环境基底太阳光滞后严重”的视觉问题；必要时重新定义烘焙策略。

## Validation / Acceptance Criteria

- [ ] 以 FOV=60°、H=1080 等控制案例核对角直径、边缘抗锯齿，缩放分辨率后角尺度不改变。
- [ ] 正午、地平线切边、太阳地下，Disk/Aureole 行为各自正确，无反向的太阳倒影。
- [ ] 无 Directional 时看不到虚拟太阳，SkyView 的降级行为与 M1 一致。
- [ ] 关闭 Sun Disk 后天空 Mie 散射仍正确；关闭 Mie/Aureole 后太阳圆盘仍可见。
- [ ] Cubemap/SH 不因 Camera Pre-Exposure 改变；如果包含太阳，已给出定量能量/alias 验证，否则明确不含。
- [ ] 使用相同灯光参数重复渲染得到一致的辐亮度与曝光结果。
- [ ] Debug Build、RenderGraph Capture 和人工场景验收通过，进入 M3。

## Decision Log / Surprises & Discoveries

`0.53°` 与 `_angular_radius=0.265°` 的语义不一致；Mie Sky LUT 自带 aureole，叠加旧经验 halo 属于二次视觉增强。重点是确保太阳 Disk、Aureole 与相机 Flare **不是同一个概念**。

## Known Follow-ups / Outcomes / Resume Protocol

未来可做真实太阳颜色/光谱随气溶胶变化、Sun Disk limb darkening、地平线折射。完成此 M 后保存相机/环境 Cubemap 的 before-after 图，更新 `progress.md` 并进入 M3。
