# M5 — 云遮挡、真实透射率契约与屏幕空间 Sun Shafts

## Purpose

将 Lens Flare 的几何遮挡扩展到云层，同时增加低成本屏幕空间径向光束。明确区分：**太阳向相机的遮挡/透射**、**大气散射形成的太阳 aureole**、**体积介质内的真实光束**和**屏幕空间 radial blur 的艺术近似**。目标是在不提高全局雾密度的情况下获得“太阳穿过树木/云层的光束”，并保证与现有体积雾、体积云合成正确。

## Scope

- 复核现有 `VolumetricClouds` Alpha/Transmittance，改为有定义的、可测试的契约或增加独立透射通道。
- 从云层可见性的适当资源读取太阳方向透过率，驱动 M3 的 `visibility`。
- 低分辨率 Screen-Space Sun Shafts：Sun/sky Mask、径向积分、双线性放大合成。
- Fog/Cloud/TAA、相机分辨率、Pre-Exposure、场景资源顺序与禁用开关校验。

## Non-goals

不在本阶段改造完整 Froxel 单次/多次散射模型，不实现真正云层体积影贴图、精确太阳光束沿太阳方向的多段阴影积分或时空重投影降噪，不强制让 Screen-Space Sun Shafts 假装正确处理所有屏幕外遮挡物。

## Architecture Constraints

- **镜头遮挡只依赖可见几何/云透射**，不能通过调大 Volumetric Fog `_g` 或 Density 逼出相机光晕。
- 云层的 `color` 与 `transmittance` 必须区分：`C_cloud` 是入射散射到相机的颜色，`T_view_rgb` 是相机→场景沿视线的能量透过率。
- 用到云纹理时在 RenderGraph 声明显式读依赖；不能从当前私有 `_cloud_cur_handle` 直接靠全局 Texture 名称偷绑定。
- 与云历史关联的 GPU 资源必须由 `VolumetricClouds` 的 owner 持有或导出短期 RGHandle；Sun Shafts 自己的低分辨率 Mask/结果可以由 RenderGraph 临时持有。
- 不要破坏 `VolumetricFogComposite` 原有 `Blend: One,Src` 合成语义：`C_out = C_scatter_pre + T*C_background_pre`。

## Baseline / 关键证据

在 `Compute/volumetric_cloud.hlsl`，路径积分将彩色 transmittance 维护在 `total_transmittance` 中：

```hlsl
float alpha = saturate(length(total_transmittance));
_CloudTex[pixel_index] = float4(accumulated_color, alpha);
```

这个 Alpha **不是物理可解释的标量透射率**：对于 `T_rgb=(0.6,0.6,0.6)`，`length(T)=1.039`，`saturate` 后为 1；对于 `(1,1,1)` 则 `length=1.732`→1。并且 Alpha 是**视线方向**累计透射，不能简单与任意光照路径的太阳入射透射混淆。

`VolumetricCloudsPass` 当前 Compute→Reproject→Compose，`VolumetricFogComposite` 已有 Froxel 光照积分与对无有限表面的天空使用完整体积的逻辑。

## Target Outcome

带云层时太阳圆盘或 Camera Flare 明显根据云厚度连续衰减，不会因 Alpha 长度错误而“薄云完全透明”；Sun Shafts 在树林/窗框/云边缘形成可见而可控的放射状光束；关闭 Screen-space Shafts 不会影响真实体积雾；禁用 Fog 也能独立显示艺术 shafts；性能与多分辨率稳定。

## 算法 1：体积介质透射率的定义

在具有 RGB 消光系数 `sigma_t_rgb` 的介质中：

\[
T_{view,RGB}=\exp\left(-\int_{camera}^{surface/atmosphere} \sigma_{t,RGB}(x)\,ds\right).
\]

单次散射颜色沿视线积分：

\[
L_{cloud}=\int T_{camera\to x}\,\sigma_s(x)\,L_{in}(x)\,ds.
\]

合成条件为（在屏幕 HDR/Pre-exposure 域）：

\[
C_{out,pre}=T_{view,RGB}\,C_{sky,pre}+P\,L_{cloud}.
\]

理想的 RGB 透射率存储需要 RGBA16F 外加三通道 T，或者在单色吸收模型中只用 R32F 存一个标量 T。若当前色散消光不同 RGB，强行将其压缩为 Alpha 会丢失色彩信息；但对**仅控制镜头 Flare** 可以合理使用亮度透射率近似。

### 减少破坏性的迁移选项

**选项 A：修改 Alpha 语义为 luminance(T_rgb)，复用当前 RGBA 数据**：

```hlsl
float view_transmittance = saturate(dot(total_transmittance, float3(0.2126, 0.7152, 0.0722)));
_CloudTex[pixel_index] = float4(accumulated_color, view_transmittance);
```

优点：无需新资源；缺点：`global_volumetric_cloud.hlsl` 的 `Blend: One,Src` 跟着变化，云整体会更厚、更符合能量衰减，但**外观属于行为变化**，需比对旧场景。还须检查云颜色积分是否在现有着色器里经历了额外 `_Exposure`，避免把“alpha 修正后更暗”错误地用经验 `SUN_LIGHT_POWER` 抵消。

**选项 B：保留旧 Alpha 的合成语义，另写 `CloudViewTransmittance` 纹理**：

优点：M5 可先独立验证光晕遮挡，不必一次性更改整个体积云；缺点：一张额外 RT/额外分支，维护周期可能变长。对于阶段验收，可先选 B 建立客观数值基线，视觉确认后再做统一迁移并删除冗余资源。

**不推荐**一上来增加 Cloud Shadow Map、体积光照矩阵、Sun Transmittance Volume 三种设施；本阶段只是太阳到相机方向光线的遮挡。

## 算法 2：从云数据获得太阳可见性

M3 的 `V_geom` 来自太阳圆盘覆盖 16～32 个像素的 depth 可见率。对应地，云层透射可以在太阳圆盘中同位置采样 `T_view`：

\[
V_{combined}=\frac{1}{N}\sum_i V_{sky}(u_i)\,T_{cloud}(u_i).
\]

这个公式比 `V_geom * T_cloud(sun_center)` 更准确，因为：太阳一半被建筑遮挡、另一半被云遮挡时，两个遮挡不是空间独立随机事件；简单相乘可能错误。第一版可先单点云透射作近似，确认无明显边缘伪影后优化为逐样本乘积。

**准确语义**：从相机沿太阳圆盘样本方向出去的光线路径，与云渲染对应像素的视线方向近似相同。因此可复用 `CloudMain` 计算出的 `T_view`；这不是“从任意云粒子到太阳”的光照阴影积分，后者属于云体积照明路径，不是相机看到太阳时的镜头遮挡路径。

### 资源时序：先云 Compose，再给 Flare 用云可见性

AiluEngine 当前 `VolumetricClouds_Compute` 事件 455、云 Compose 随后写入 `_color_target`；`CopyColor` 事件约 500，`PostprocessStack` 在 575（实际 Event 和 Sort 以最新代码确认）。建议：

```text
Sky / Fog / Clouds Compute + Reprojection + Compose
      ↓
CopyDepth, CopyColor, TAA/SR
      ↓
AutoExposure Metering -> DOF
      ↓
SunVisibilityCombined (scene depth + CloudViewTransmittance)
      ↓
SunShafts (optional) -> LensFlare -> Bloom -> ToneMap
```

如果在 PostprocessStack 中获取 `CloudViewTransmittance`：
1. 当前 `VolumetricClouds` 由 RenderFeature 拥有云 RT；可把本帧生成后的只读 RGHandle 放入 `RenderingData::_rg_handles`，而不是让 Postprocess 直接访问 RenderFeature 私有成员。
2. `builder.Read(cloud_transmittance_handle)` 明确依赖在云 compute/reprojection 完成后。
3. 资源 UV 在 Cloud full-res/tile-render 与 SR 后尺寸之间对应正确；若历史云纹理可能无效，返回 `T=1`，不要采未初始化数据。
4. 云禁用、纹理不可用或暂时无云：`V_combined=V_geom`，不给 RenderGraph 建立缺失的读依赖。
5. Camera cut/云历史失效时，Sun Visibility 自己的滤波历史同样可能需要重置，避免云瞬间消失但 Flare 仍然被遮挡一段时间。

### 更准确的长期方案（非 M5 必做）

太阳圆盘处以透射率射线 March `T=exp(-∑density*extinction*ds)`，使用当前 cloud density sampling 与精度设置，而不依赖屏幕云合成 Alpha。好处是适合独立云层/光源查询；代价是每帧圆盘 sample × ray steps，且云密度随机噪声/重投影与屏幕像素不同，需要专门时间滤波。只有实际画面显示现有 T_view 不够时再使用。

## 算法 3：Sun Shafts 屏幕空间遮挡 Mask

屏幕空间光束是一个**基于可见性遮挡图像的积分近似**。输入 mask 需要具备“哪里能看到由太阳照亮的天空/亮部、哪里被前景几何遮住”的空间结构。

构造四分之一分辨率 `SunShaftMask`：

\[
M(u)=V_{sky}(u)\cdot T_{cloud}(u)\cdot W_{sun}(u)\,.
\]

- `V_sky(u)`：根据 `DeviceDepthToLogic(depth)` 判断无有限几何遮挡，二值（或深度边缘做自定义软化）。
- `T_cloud(u)`：可选云视线透射率，不是原 `length(T)` Alpha。
- `W_sun(u)`：以太阳方向附近为中心的范围限制（例如屏幕半径或与太阳夹角衰减），否则整张背景天空可能参与径向模糊导致全局灰白。

默认 mask 优先标量 [0,1]，**不要直接把已经 Tonemap 的场景 RGB 当作 mask**，否则整个蓝天/亮建筑也可能拉出光束。复杂场景下，sky mask 对天空中的图形/云阴影是否足够正确，需要对照场景截图决定是否补丁式增加太阳亮部约束。

## 算法 4：Radial Blur 沿太阳方向的积分

令当前像素 UV 为 `u`，太阳投影为 `s`，沿 `u→s` 路径取 K 次样本：

\[
R(u)=\sum_{i=0}^{K-1} \underbrace{M\!\left(u+\frac{i+\xi}{K}\,d\,(s-u)\right)}_{\text{light visibility}}\,w_i,
\qquad w_i=\exp(-\lambda i/K).
\]

`d` 是可调的“密度/采样跨度”，`ξ` 是用于抗条纹的子采样偏移（固定或低幅时域 jitter）；`λ` 为沿光线衰减系数。最后用 `R(u)/Σw_i` 得到归一化可见光束，再乘显式的 `shaft_intensity`。如果需要更真实的亮度，应乘对应的太阳照明强度与已定义的大气散射映射，而不是 `R` 自行认定太阳辐亮度。

```hlsl
float CalculateRadialShaft(float2 uv, float2 sun_uv, float radial_extent, uint sample_count)
{
    float2 ray_uv = (sun_uv - uv) * radial_extent;
    float sum_value = 0.0;
    float sum_weight = 0.0;
    for (uint sample_index = 0u; sample_index < sample_count; ++sample_index)
    {
        float t = (sample_index + 0.5) / sample_count;
        float weight = exp(-2.0 * t);
        float2 sample_uv = uv + ray_uv * t;
        float mask = _SunShaftMask.SampleLevel(g_LinearClampSampler, sample_uv, 0).r;
        sum_value += mask * weight;
        sum_weight += weight;
    }
    return sum_value / max(sum_weight, 1e-6);
}
```

一开始用 `K=16～32`、1/4 分辨率、5-tap 简单滤波放大；根据采样条纹再考虑多次低样本 Blur/时域滤波，**不要为了追求极细光线每像素 K=128 全分辨率硬采样**。

### 为什么天空大部分都是 1 仍能形成光束？

如果天空 Mask 恒定为 1，没有几何遮挡结构，那么 Radial Blur 只是积分成一块渐变亮度，并不会凭空制造光束；光束来自树枝、建筑、云边缘的遮挡图案沿太阳方向被拉长。这也是屏幕空间方案的基本限制。

### 处理太阳被挡住、离开画面、夜间

- `sun_valid=false` 或太阳背对相机：不录 Pass 或输出纯黑。
- 太阳在地平线以下：按 M2 的球体地平线判定禁用，防止地下产生放射条纹。
- 太阳完全被建筑挡住：简单近似可用 M3 几何 Visibility 衰减至零；真实几何里遮挡物周围仍可能出现局部光束，但 screen-space mask 无法重构不可见的体积路径。
- 太阳在屏幕外：可以在边缘有小量 art fade，但离开较远时不要对 UV 无穷远光源做 radial sample。
- 大逆光镜头：避免直接放大薄云/高能 sky 数据导致整体过曝；可以用 clamp 增益防止 `shaft_intensity` 无界。

## 算法 5：HDR Composite 与体积雾独立开关

Screen-space shafts 是一张通过 `M` 积分得出的单通道增强图。合成时：

\[
C_{out,pre}=C_{in,pre}+P\,S_{shaft}\,R(u)\,C_{shaft}.
\]

`C_shaft` 应有明确 scene-linear radiance/intensity 语义，不能直接在 Tonemap 后叠加未编码的线性色值。置入 Bloom **之前**可以让光束自身产生合理轻微 Bloom；同时保持 Auto Exposure 测光在 shafts 之前，避免屏幕空间人工亮度形成自反馈。

已有 `VolumetricFogComposite` 应继续输出：

\[
C_{fog,pre}=T_{fog}(u)\,C_{background,pre}+P\,L_{fog}(u).
\]

**Fog 为真实空间路径积分，Shafts 为以屏幕遮挡近似的亮度贡献**。同一场景二者同时开启可能双计类似效果，因此应该支持独立开关/强度，默认低强度 shafts 或在 Fog 的 Sun Scattering 充分时自动减弱艺术 shafts（仅在可验证后引入该策略，不要做隐藏自动阈值）。

## 算法 6：多分辨率/时域/TAA 注意事项

- Shaft Mask 与 Blur 建议按当前 Postprocess 输入 HDR 的输出分辨率建立 1/4 RT；深度（scene render size）可按归一化 UV 采样，配合近邻/保守采样以保持枝叶边缘。
- 如果云透射率来自 TAA 前/云 tile 重投影结果，它和 DLSS 输出空间可能有一定时序差；避免用随机偏移不断重新采样高对比 Mask。
- Sun UV 必须**无 TAA jitter**；Mask 中的 depth 是当前帧 jittered render，亚像素漂移可能引入 1/4 scale flicker，先选择 conservative blur 和低强度时域稳定，再视需要将 jitter 变换补偿至 Mask 的 UV。
- Camera cut、Sun 方向大跳变、云历史重置时禁止继续混合旧 shafts 历史。若不做 shafts temporal，先由固定低差异 sample + 小核 blur 达到可接受效果即可。
- `PostprocessSettings` 增加 `SunShaftSettings`（如 `_enabled=false`、`_intensity`、`_radial_extent`、`_sample_count`），旧资产不启用。

## 实施步骤

1. 云 Alpha Debug：显示当前 raw `length(T)` 与参考 `luminance(T)`，做数值区间/白云/薄云/厚云、晴空记录。
2. 选独立 `CloudViewTransmittance` 或迁移 Alpha；首次迁移时先停留在云/Flare 颜色验收，不同时加入 Shafts。
3. 将云透射率只读 RGHandle 暴露给 M3 `SunVisibilityCombined`；验证图形遮挡 + 云遮挡并存时使用逐圆盘样本乘积。
4. 创建低分辨率 `SunShaftMask`，逐张 Debug：depth sky、cloud T、radius falloff、final Mask。
5. 实现 radial blur，先 16 tap 再评估 32 tap；单独调 Mask/Radial 参数不要靠提高 HDR exposure。
6. HDR Composite 接入 Lens Flare 前、Bloom 前、ToneMap 前；支持 No Fog/No Cloud/No Flare 的最小组合，确认开关独立。
7. 测试移动树枝、穿云、低太阳、resize、TAA/DLSS 与变曝光的时序稳定性；Profiling 并记录 GPU pass time。

## Validation / Acceptance Criteria

- [ ] 透射率测试：`T=(1,1,1)`→1，`T=(0,0,0)`→0，`T=(0.6,0.6,0.6)`→≈0.6，三个通道在 [0,1] 时 scalar 也在 [0,1]；不能继续把 `saturate(length(T))` 当物理透射率。
- [ ] 薄云/厚云对 Lens Flare 的抑制单调；云/树木/建筑组合遮挡不出现“太阳半遮挡却仍满亮度”。
- [ ] 云历史无效或云被关闭时，几何可见性仍正确且无未绑定 RG resource。
- [ ] Mask 为常量 1 时不会产生虚构的高频太阳放射条纹；建筑/树枝确实提供条纹方向。
- [ ] Sun Shafts 关闭但 Volumetric Fog 保持开启时不影响原雾；Fog 关闭但 Shafts 开启时能独立产生屏幕空间效果。
- [ ] 目标机/分辨率记录 Shafts pass GPU 时间与 VRAM；长期目标低于 Full-resolution 128 taps 的显著成本；没有超界采样/NaN。
- [ ] `P=1` / 自动曝光、TAA on/off、DLSS/FSR 兼容情况、相机切换/resize 的最终 HDR/SDR 观感通过。
- [ ] Debug Build、Frame Capture、图像验收通过；完成五阶段后更新长期 `Doc/architecture/rendering.md`。

## Decision Log / Surprises & Discoveries

本轮不是重写云或体积雾；重心是建立**可独立解释的透射率接口**，使用户看向太阳时云的实际覆盖情况正确驱动相机效果。Radial Blur 很轻，但无法知道屏幕之外或被挡住之后的 3D 空间介质结构。

## Known Follow-ups / Outcomes / Resume Protocol

之后如果确实需要云投影在地面的巨大阴影、场景内真实云幕光柱，再考虑 Cloud Shadow Map/3D 空间积分类算法；它不属于本次 Sun Shafts。保存五阶段 before-after 截图、GPU budget 及 remaining issue，补充全局 `progress.md` 后将文档移动到 `Doc/exec-plans/completed/`（如按 ExecPlan 管理）。
