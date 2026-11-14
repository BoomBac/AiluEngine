# M3 — 太阳可见性、几何遮挡、Lens Flare 与时域稳定性

## Purpose

用一个 GPU 端的小规模太阳圆盘遮挡检测，驱动镜头 Ghost、Halo、彩色色散与可选眩光元素。视角/遮挡变化时连续且稳定，同时保持 RenderGraph、TAA/DLSS、Auto Exposure 的颜色域与资源生命周期正确。

## Scope

1. 主太阳的无 Jitter 投影到场景深度 UV。
2. 太阳圆盘 16～32 个样本的几何遮挡率，输出 R32Float `visibility`（0～1）。
3. 每相机历史可见性平滑（GPU-only）、camera cut/resize/时间跳跃失效。
4. Data-driven Instanced Quad 光斑布局、形状函数、色散、Ghost、中心 Halo。
5. `PostprocessStack` 接线：DOF 后、Bloom 前、ToneMap 前；兼容 DOF/预曝光/超分/无后处理。

## Non-goals

本阶段只做**几何遮挡**，不使用不可信的云 Alpha；Sun Shafts 和云方向透射在 M5；不做整套 Screen-Space Highlight Flare（可作为后续增强），不需要复杂镜片追踪。

## Architecture Constraints

- 使用 `RenderingData` 的 `_rg_handles._depth_tex`（复制后可采样的设备深度）而非正在写入的 DSV；将 RFloat 输入声明 `ReadSRV`。
- `LensFlarePass` 推荐由 `PostprocessStack` 持有，不创建新单例。与已有 `_depth_of_field.Record()`、`_bloom.Record()` 的接口风格一致。
- 必须明确**场景渲染分辨率**与**输出分辨率**的区别：`_depth_tex` 可能比 DLSS 输出小；用于几何遮挡的 UV 是无量纲归一化坐标；Flare 的像素尺寸以 Postprocess 的输出目标为准。
- GPU 历史按相机 ID/真实对象身份维护 1×1 ping-pong，持有 `Ref<RenderTexture>` 与 fence 安全的生命周期；在 RG 中显式 `Import` 读旧写新。
- Sun Disk 的几何可见性不应让原本 SkyView/Volumetric Fog 改变；M3 仅作用于 Camera Flare。

## Baseline

目前 `bloom.hlsl` `Composite()` 中有 `Lensflare(uv,pos)` 的**注释代码**；`_SunScreenPos` 已有声明但未形成完整遮挡管线。`PostprocessStack` 当前选择 Upscale→TAA→CopyColor→Target，随后 `AutoExposure` 测光、DOF、Bloom、ToneMap。目标是增加独立 Pass，**复用现有曝光链，不直接取消注释旧 Shadertoy 代码**。

## Target Outcome

遮挡查询与太阳屏幕位置一致；建筑物、树枝造成的部分遮挡可以量化；Ghost 使用统一的 HDR/预曝光域，并能在多相机、resize、Jitter 和超分辨率场景中保持稳定。

## 算法 1：获得正确的太阳屏幕位置

### 世界/视图方向

M1 统一 `sun_dir_world = normalize(-main_light_propagation_dir)`；先检查它是否朝向相机前半球。

方向光没有具体世界坐标。可通过视图变换的旋转部分（w=0）得到相机空间方向，投影到 clip/NDC：

\[
d_{view}=V_{3\times3}\,d_{world},\quad c=P\,(d_{view},0),\quad p_{ndc}=c_{xy}/c_w.
\]

如果引擎矩阵采用行向量则矩阵左右次序需对应修改；本式仅说明计算意义。`clip.w <= 0` 的太阳被判为相机后方，不能拿它的 NDC 做镜头光斑。

D3D/NDC 上 `uv_x=0.5*ndc_x+0.5`；`uv_y` 是否是 `0.5-0.5*ndc_y` 必须用 AiluEngine 实际 `_depth_tex` 的纹理 UV 做一个左上/右下标记点测试确认。尤其现有 Fog 中注释指出 Froxel UV 为 bottom-left 而 Screen Texture 为 top-left，**不允许忽略坐标系差异**。

### 使用无 Jitter 矩阵

不能用 TAA 的随机子像素投影，否则太阳 UV 会逐帧跳变；未来若预曝光历史也需要稳定，须将镜头效果与相机主帧 jitter 解耦。优先读取 Camera 已有 NoJitter view/projection（如名称不一致，请在 Camera.cpp 找最终矩阵 API）；不要自己构造一个与 Camera 实际 FOV/纵横比不一致的矩阵。

### 太阳圆盘在深度缓冲中的半径

将角半径 `α` 映射成**场景深度像素**：

\[
f_y=\frac{H_{depth}}{2\tan(FOV_y/2)},\quad r_{px}\approx f_y\tan\alpha,
\quad r_{uv}=(r_{px}/W_{depth},\;r_{px}/H_{depth}).
\]

上述小角度式在太阳靠近视野边缘、强透视变形时只是近似；更精确的实现是构造太阳方向的两条世界切线，各自偏离 `α` 后用同一无 Jitter 投影获取椭圆两轴。M3 可以先采用中心附近精确、边缘略近似的小角度公式，给宽 FOV 测试截图。

## 算法 2：几何 Sun Visibility

### 原理

在太阳圆盘上的 N 个固定低差异样本位置 `u_i`，采样已拷贝的设备深度，判定该处是否为空天空像素：

\[
V_{geom}=\frac{1}{N}\sum_{i=0}^{N-1} V_{sky}(u_i),\qquad V_{sky}\in\{0,1\}.
\]

- 太阳被建筑物完全遮挡：`V≈0`。
- 太阳露出一半圆盘：`V≈0.5`。
- 完整太阳：`V≈1`。
- 若圆盘部分在屏幕外，可将画面外样本计 0，提供天然渐隐；也可把边缘衰减另设一层，以便与真实遮挡比例分离。

### 低差异圆盘采样

```hlsl
float2 DiskSample(uint sample_index, uint sample_count)
{
    const float kGoldenAngle = 2.399963229728653;
    float radius = sqrt((sample_index + 0.5) / sample_count);
    float angle = kGoldenAngle * sample_index;
    return radius * float2(cos(angle), sin(angle));
}

float CalculateSunVisibility(float2 sun_uv, float2 sun_radius_uv)
{
    const uint kSampleCount = 32u;
    float visible_count = 0.0;
    for (uint sample_index = 0u; sample_index < kSampleCount; ++sample_index)
    {
        float2 uv = sun_uv + DiskSample(sample_index, kSampleCount) * sun_radius_uv;
        if (any(uv < 0.0.xx) || any(uv > 1.0.xx)) continue;

        float device_depth = _CameraDepthTexture.SampleLevel(g_PointClampSampler, uv, 0).r;
        float linear_depth_01 = DeviceDepthToLogic(device_depth);
        visible_count += linear_depth_01 >= (1.0 - 1e-5) ? 1.0 : 0.0;
    }
    return visible_count / kSampleCount;
}
```

这里 `g_PointClampSampler` 是**示意采样器名称**，需使用仓库实际存在的 PointClamp 绑定；若不存在则先按现有采样器设施声明。`DeviceDepthToLogic(depth)≈1` 为天空的判断依据来自现有 `volumetric_fog_composite.hlsl`：它以 `<1` 判断有限几何深度；M3 必须通过深度 Debug View 验证，不能盲猜 raw reversed-Z `0` 就是天空。

**关键问题**：如果场景有天空 Stencil 而背景深度拷贝在透明物体后面，测试仅能处理写入 depth 的遮挡物；玻璃、带透明混合的叶片不一定遮挡，而 AlphaTest 叶片的实际 depth coverage 则可以。不要把这个近似描述成通用的物理光路穿透率。

### 遮挡检测应采用什么输出？

最小实现创建 `R32_FLOAT 1×1 UAV`：Compute Pass 一组线程/一个 dispatch 即可处理 32 样本，避免 GPU→CPU 读回。也可直接在一个小 RT 的 Pixel Pass 中处理，由现有 Shader 系统和 RHI 实际调用成本决定。为了给后续云整合预留数据，推荐输出单个 `visibility` 的浮点标量即可，不要过度设计多个纹理。

建议拆分 debug：`geometry_visibility`、`cloud_visibility`（M5 才有）、`final_visibility`；M3 先约定 final=geometry。

## 算法 3：每相机可见性时间滤波

逐帧 32 样本会在细叶片经过太阳时略有跳变。使用指数时间响应，而非固定每帧 lerp，避免帧率改变时闪烁幅度不同：

\[
V_t=V_{t-1}+(V_{current}-V_{t-1})\left(1-e^{-\Delta t/\tau}\right).
\]

可用不同的 `tau_rise` / `tau_fall`（例如 0.04 秒和 0.08 秒作为调试初值）分别控制出现与消失速度。**动态曝光或云变化不应使历史错误地保留为亮**；遇到 camera cut、投影变化、resize、历史时间不连续、Sun Light identity 变化、跳转场景、无太阳，直接将新值设为当前、清零或跳过更新。

### 所有权与 RG 依赖

每相机一个小状态：`camera_hash, camera_ptr_identity, last_render_frame, reset_revision, valid, history_a, history_b, write_a`。每次在 RG 注册：

```text
SunVisibilityRaw:    Read(depth_texture) -> Write(raw_visibility_1x1)
SunVisibilityFilter: Read(raw_visibility, previous_history_1x1) -> Write(next_history_1x1)
LensFlareGenerate:  Read(filtered_visibility) -> Write(flare_color_hdr)
LensFlareComposite: Read(source_hdr, flare_color_hdr) -> Write(output_hdr)
```

无历史时 `SunVisibilityFilter` 可以直接 Copy 当前值到新 history；不能读取未初始化的上一帧 RT。若旧 history 在 GPU 上仍被某帧使用，新资源释放必须通过现有 GPU retire/fence/Ref 生命周期规则，不允许靠 CPU `delete` 即刻销毁。不要在 pass execute lambda 中捕获随后的 RG 修改会改变的 `rendering_data._rg_handles` 变量引用；将本次 pass 的输入/输出 handle **按值捕获**。

## 算法 4：Data-driven Ghost / Halo / Chromatic Aberration

### 光斑位置沿太阳—画面中心分布

用以屏幕中心为原点的光学坐标 `p=(uv-0.5)*float2(aspect,1)`。太阳为 `p_s`，中心为 0，Ghost 第 i 个位置：

\[
p_i=(1-t_i)\,p_s,
\]

`ti=0` 在太阳，`ti=1` 在中心，`ti=2` 在屏幕对称点；`ti` 可超出 `[0,2]`。**先做 aspect correction 再生成形状**，避免 16:9 下正圆变椭圆。

光斑形状建议最小实现：

- Disk：`smoothstep(radius+width, radius-width, length(local))`。
- Ring：`exp(-((r-r0)/sigma)^2)`；
- Ghost 高光：用圆环/二次径向 mask 相乘；
- Chromatic Aberration：RGB 采用略不同 `r0`、`center_offset`、不同半径，不需要先拆三次全屏 Draw；
- Streak（后续 M4）：方向卷积或各向异性亮斑。

伪 HLSL：

```hlsl
float3 EvaluateGhost(float2 local_uv, float radius, float ring_radius, float edge_width, float3 tint)
{
    float r = length(local_uv);
    float disk = 1.0 - smoothstep(radius - edge_width, radius + edge_width, r);
    float ring = exp(-pow((r - ring_radius) / max(edge_width, 1e-4), 2.0));
    return tint * (0.2 * disk + 0.8 * ring);
}
```

### 推荐数据结构和渲染方式

建议 `LensFlareElement` 为内部固定小数组，含 `_position_factor`、`_radius_px_or_screen_height`、`_intensity`、`_color`、`_type`（Disk/Ring/Ghost），首版直接 6～10 个元素；Draw 使用单个 Instanced Quad Batch，避免每光斑一个 Pass。等视觉确认后再决定是否引入复杂 FlareAsset、材质曲线或纹理资源。

Lens Flare Shader 直接使用 `sun_uv` 和全局 `visibility`，每个 Quad 输出 HDR：

\[
C_{flare,pre}(u)=P\cdot V_t\cdot S_{flare}\sum_i w_i\,F_i(u).
\]

`S_flare` 是**明确独立的场景辐亮度/艺术强度**，不能把已乘 P 的 `scene_hdr` 再直接乘 P；如果采用真实太阳 radiance 的映射，先做上限控制和曝光下的视觉标定。光斑所有中间 RT 为 HDR（如 RGBA16F），在 ToneMapping **之前**做 Additive Composite，保证当前 AgX/ACES/None 均保持一致。

### 太阳的可见性和屏幕边缘权重

镜头后方必须为零；画面外太阳可以做 `smoothstep` 权重渐隐，不建议“太阳刚刚出画就彻底消失”造成明显跳变。为避免天空和光斑不一致，边缘权重可以单独设置 `V_screen`，最终 `V = V_geom * V_screen`；在太阳刚出界但镜头仍朝近太阳方向时可以允许少量 Ghost，取决于想模拟的镜头宽视场。

## 算法 5：Postprocess / 多分辨率 / 预曝光

推荐接入顺序：

```text
raw scene color
  -> TAA / SR HDR color (may be output-size)
  -> Auto Exposure metering (before artificial flare)
  -> DepthOfField (if enabled)
  -> SunVisibility from original scene-depth (device depth, smaller is OK)
  -> LensFlareGenerate -> LensFlareComposite (pre-exposed HDR)
  -> Bloom (can bloom flare)
  -> ToneMapping (E/P)
  -> final display path
```

要点：

- `sun_uv` 是归一化无 Jitter 坐标，可同时用于小尺寸 depth 和大尺寸 flare buffer；`sun_radius_uv` 根据各自屏幕尺寸计算（见算法 1）。
- Camera 物理曝光/自动曝光只由原 scene HDR 测光，Lens Flare 不应让曝光系统追随自己形成反馈振荡。
- DOF 当前在 Bloom 前，与 Lens Flare 的物理顺序本身可辩论：真实 lens artifacts 可以被光阑影响；第一版保持在 DOF 后更符合“光学叠加”且代码简单。
- `GetPreExposure()` 在自动曝光时可能来自 GPU 1×1 EV 历史；`LensFlareGenerate` 必须申报其读依赖或复用已提供的 camera/global bindless 规则，别在 RenderGraph 外隐式偷读。
- RenderGraph 增加的 `flare_color` 和 `flare_composite` 以**新的 handle** 传回给 `BloomPass::Record()`；不能覆盖 `_color_target` 的 RG handle（仓库已有关于 overlay 依赖的注释）。
- Probe capture / Cubemap rendering 时默认不启用 Camera Flare；SceneView 可按相机 Postprocess enabled 判断。

## 示例类与文件布局（精简版）

```text
Engine/Inc/Render/Features/SunVisibilityPass.h
Engine/Src/Render/Features/SunVisibilityPass.cpp
Engine/Inc/Render/Features/LensFlarePass.h
Engine/Src/Render/Features/LensFlarePass.cpp
Engine/Res/Shaders/hlsl/Compute/sun_visibility.hlsl + matching .alasset
Engine/Res/Shaders/hlsl/PostProcess/lens_flare.hlsl + matching .alasset
Engine/Inc/Render/PostprocessSettings.h  (LensFlareSettings)
Engine/Src/Render/Features/PostprocessStack.cpp  (call site)
```

API 示意（具体方法名以已有类命名/资源接口调整）：

```cpp
RDG::RGHandle visibility = _sun_visibility.Record(graph, rendering_data, lens_settings);
RDG::RGHandle flare_color = _lens_flare.Record(graph, visibility, rendering_data, lens_settings);
color = _lens_flare.Composite(graph, color, flare_color, rendering_data);
```

建议 `LensFlareSettings`：`_enabled=false`（旧资产安全）、`_intensity=0.5`、`_ghost_count=6`、`_halo_strength=0.25`、`_temporal_speed=...`。新增 Reflection 生成/序列化/Volume 混合须按现有机制走自动生成。

## 实施步骤

1. 在只有太阳、简单建筑的 M2 场景显示 `sun_uv` Debug 十字与 `sun_radius_uv` 圆，核对朝向/FOV/深度 UV 正负。
2. 在 1×1 原始 Visibility Pass 计算几何遮挡；可将 0～1 放大为全屏灰度 Debug 方便捕捉。
3. 加入相机 per-view 历史 GPU Ping-pong、帧时间响应和 invalidation；测试多相机/编辑器 resize。
4. 先画一个无遮挡 Ring，调对 RGB HDR/P 和 UV；再扩成 6～10 个 Instanced Ghost 元素。
5. 后接到 PostprocessStack 的 DOF 后/Bloom 前；检查 LUT、Bloom、ToneMapping 不受破坏。
6. 禁用开关路径保持旧输出，测试 TAA 关闭/开启、renderScale 0.5/1、DLSS/FSR 回退及 HDR10/SDR 不同 output 模式（支持的平台按实际能力测试）。

## Validation / Acceptance Criteria

- [ ] 无太阳/相机背向/太阳地下时 Flare 完全关闭；没有从屏幕后方除以负 `clip.w` 的 NaN。
- [ ] 太阳圆盘 0/25/50/75/100% 几何遮挡时 Visibility 单调连续，树叶移动时平滑；效果无深度穿模。
- [ ] 圆盘深度采样在 RenderScale 与 DLSS 输出不同分辨率时仍定位一致；画面边缘行为可预测。
- [ ] TAA jitter 开关不会使 Flare Ghost 一帧一帧抖动；camera cut/resize 不保留旧相机历史。
- [ ] `P=1` 与 `P≠1` 最终 Tonemap 观感一致，光斑不会被曝光二次放大。
- [ ] 无 Global Volume 时默认新功能关闭，启用 Volume 后可反射编辑；旧场景/资产不改变外观。
- [ ] RG Debug Capture 明确看到读取 scene depth、写 raw/current/history、读 flare、写 HDR Composite；无隐式资源状态冲突。
- [ ] GPU 定时与内存已测量，32 sample 检测 + 几个 Quad 的消耗符合目标平台预算；编译与视觉验收通过才进入 M4。

## Decision Log / Surprises & Discoveries

采用 data-driven 光斑优先于全屏 Shadertoy `Lensflare()`，因为独立遮挡、形状、资源和曝光更容易控制。当前云 Alpha 只能留在 M5 修正后再连接。

## Known Follow-ups / Outcomes / Resume Protocol

可选增强：按 Bloom 亮部自动生成 Screen-Space Flare；相机污点、多级镜片 halo、真实光学焦距相关光斑；本轮不做。通过测试后更新 `progress.md` 并进入 M4。
