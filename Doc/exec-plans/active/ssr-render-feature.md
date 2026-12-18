# Screen Space Reflections (SSR) + Denoise ExecPlan

## Purpose

在 AiluEngine 当前 Deferred 渲染管线中以独立 `RenderFeature` + `RenderPass` 形式实现标准的**屏幕空间反射（Hi-Z SSR）与时空降噪（Spatial-Temporal Denoise）**，在不破坏现有 IBL 能量守恒、物理曝光（Pre-Exposure）、TAA/SR 及半透明管线的前提下，为光滑与半光滑不透明表面提供高质量屏幕空间镜面反射。

## Scope

1. **前置基础修复**：修复现有 [hzb.hlsl](Engine/Res/Shaders/hlsl/Compute/hzb.hlsl) mip0 采样偏移错误，确保 Hi-Z 深度金字塔可用于光线步进。
2. **新增 `SSR` RenderFeature 与 Pass 管线集成**：
   - 接入 `Renderer` 内置 feature 列表（`Editor` Features 面板与自动化 `render.list_features` 自动可见）。
   - 支持 View 级别过滤（仅 Deferred + Lit + Camera + 非 DebugVoxel + 非 Cubemap）。
   - 保持 IBL Specular 能量守恒：由 `DeferredLightingPass` 跳过重复的 `PrefilterEnvTex` 镜面反射项，交由 `SSR_Resolve` 统一做 `lerp(PrefilterEnvTex, SSR, confidence) * EnvBRDF * ao`。
3. **标准 Hi-Z SSR Raymarch**：
   - 按深度（`depth != kZFar`）、粗糙度阈值（`_gbuffers[1].a <= _max_roughness`）、材质有效性（`_gbuffers[3].a >= 0` 且 F0/Metallic 非零）过滤像素。
   - 基于 `_hzb`（粗步进）与 `_depth_tex`（精步进/厚度判定）实现 `_REVERSED_Z` 下的屏幕空间光线步进，并做屏幕边缘渐隐与置信度输出。
4. **空间 + 时序降噪（Spatial-Temporal Denoise）**：
   - 支持全分辨率 / 半分辨率追踪切换。
   - 基于法线、深度与粗糙度权重的双边空间滤波（解决单射线/GGX 抖动噪声）。
   - 基于 `_motion_vector_tex` 与 per-camera 历史缓冲的时序累积（Temporal Accumulation）及相机切镜/曝光切换失效逻辑。

## Non-goals

- **不包含**水面（[water.hlsl](Engine/Res/Shaders/hlsl/water.hlsl)）与透明玻璃（[forwardlit.hlsl](Engine/Res/Shaders/hlsl/forwardlit.hlsl)）的 Forward 内联 SSR 特化。
- **不包含** Tile/Pixel Compaction + `DispatchIndirect` 稀疏调度优化（先采用 `WaveActiveAllTrue` 整组 early-out，性能瓶颈验证后再作为独立优化任务演进）。
- **不包含** 逐材质 `MaterialData::_flags` 禁用 SSR 开关与编辑器材质 Inspector 扩展。
- **不包含** 多重散射/二次反弹与软件/硬件 RayTracing 反射混合。

## Architecture Constraints

- 遵循 `AGENTS.md` 第 8 节：`SSR` 通过 `RenderFeature` + `RenderPass` 接入，不向 `Renderer` 新增具体 feature 指针成员或直接依赖 DX12 RHI。
- 所有资源读写（`_gbuffers[0..3]`、`_depth_tex`、`_hzb`、`_motion_vector_tex`、`_ao_tex`、`_color_target`、`_environment_specular`、历史纹理与临时纹理）必须显式通过 `RenderGraphBuilder` 声明，禁止在 `Execute` 内隐式访问未声明资源或对同一物理资源同 pass 既读 SRV 又写 RTV。
- 跨帧历史纹理按 `Camera::RuntimeId()` 键值存储在 `SSR` feature 内，遵循 120 帧空闲淘汰规则与 `ViewId`/分辨率/投影/曝光模式变化失效规则（参考 `TemporalAA`）。
- 新建反射头文件使用 `ACLASS()` / `APROPERTY()` / `GENERATED_BODY()`，由正常构建触发 `AiluHeadTool` 生成 `generated/SSR.gen.{h,cpp}`，不手工编辑生成文件。
- 临时测试日志、抓帧与验证图像统一输出到 `F:\AiluEngine\TestArtifacts\ssr_validation\`。

## Relevant Files

- `Engine/Res/Shaders/hlsl/Compute/hzb.hlsl`（修复 `kOffset[2]`）
- `Engine/Inc/Render/RenderingData.h`（`RenderGraphResources` 增加 `_ssr_active` / `_ssr_tex`）
- `Engine/Inc/Render/Features/SSR.h`（新建：`SSR` feature 与 Pass 声明）
- `Engine/Src/Render/Features/SSR.cpp`（新建：RenderGraph 编排与历史状态管理）
- `Engine/Res/Shaders/hlsl/Compute/ssr.hlsl` + `ssr_cs.alasset`（新建：Raymarch / Spatial / Temporal Compute kernels）
- `Engine/Res/Shaders/hlsl/ssr_resolve.hlsl` + `ssr_resolve.alasset`（新建或复用全屏 PS：IBL + SSR 能量守恒合成）
- `Engine/Src/Render/Renderer.cpp`（`PrepareViewTargets` 初始化重置 + `register_builtin(SSR)`）
- `Engine/Src/Render/Features/CommonPasses.cpp` & `Engine/Res/Shaders/hlsl/deferred_lighting.hlsl` & `Engine/Res/Shaders/hlsl/lighting.hlsli`（`DeferredLightingPass` 支持 `_SkipSpecularIBL`）

## Pipeline Placement & Data Flow

```text
[175..182] DeferredGeometry / Terrain / Foliage  --> _gbuffers[0..3], _depth_target
[200]      CopyDepthPass + HZBPass               --> _depth_tex, _hzb (mip 0..N-1)
[250]      SSAO / DDGI / SurfelGI                --> _ao_tex
[250]      SSRPreparePass                        --> 设置 _rg_handles._ssr_active = true
[275]      DeferredLightingPass                  --> 若 _ssr_active==true，跳过 Specular IBL；写 _color_target (pre-exposed)
[300..400] VolumetricFog + SkyPass + FogComposite--> 更新 _color_target
[450..452] MotionVector / TerrainMotion / FoliageMotion --> _motion_vector_tex (current - prev UV)
[453]      SSR_CopyColor + SSR_Trace + SSR_Denoise --> 读 _color_target 快照 / _hzb / _depth_tex / _gbuffers / _motion_vector_tex / history
                                                       写 _ssr_tex (RGBA16F: rgb=SSR radiance, a=confidence)
[454]      SSR_Resolve                           --> 读 _ssr_tex, _gbuffers[0..3], _ao_tex, PrefilterEnvTex, IBLLut
                                                       以 Add 混合 (lerp(IBL, SSR, conf) * EnvBRDF * ao * pre_exposure) 回写 _color_target
[456]      TAAReactivePreparePass                --> 拷贝含 SSR 的 _color_target 至 _taa_opaque_color
[475]      ForwardPass                           --> 透明/ThinGlass 可见带 SSR 的不透明背景
[500..575] CopyColor -> TAA / DLSS / FSR -> PostprocessStack
```

### 关键设计约束

1. **为什么放在 `453 ~ 454`（`MotionVector` 之后、`TAAReactivePreparePass` 456 之前）**：
   - `MotionVectorPass`（450）、`TerrainMotion`（451）、`FoliageMotion`（452）刚好全部完成，Temporal Denoise 可直接读取完整的 `_motion_vector_tex`（涵盖相机与动态物体）。
   - 当前帧不透明光照、天空盒与体积雾已经写入 `_color_target`，可实现零帧延迟反射，无需额外维护跨帧“上一帧完整场景颜色”缓存与上帧曝光回退。
   - 位于 `TAAReactivePreparePass`（456）和 `ForwardPass`（475）之前，TAA、SR 与半透明玻璃都能正确继承 SSR 结果。
2. **Pre-Exposure 域处理**：
   - `_color_target` 已乘当前帧 `GetPreExposure()`，采样到的当前帧反射 radiance 已处于当前帧 pre-exposure 域；而 `PrefilterEnvTex` 处于 SceneLinear 域。
   - 若在 `SSR_Trace` 内部先除以 `GetPreExposure()` 存为 SceneLinear（推荐）：历史纹理存储稳定的 SceneLinear 辐射度，不随自动曝光帧间波动闪烁；最终 `SSR_Resolve` 将 `lerp(PrefilterEnvTex, ssr.rgb, ssr.a) * EnvBRDF * ao` 统一乘以当前帧 `GetPreExposure()` 后叠加到 `_color_target`。
3. **Jitter 对齐**：
   - GBuffer、`_depth_tex`、`_hzb` 处于 jittered 网格，Raymarch 投影使用 `_MatrixVP` / `_MatrixIVP`。
   - Temporal Denoise 使用 `_motion_vector_tex`（unjittered `current - previous` UV）时，需对齐前/后帧 jitter 差值（参考 [taa.hlsl](Engine/Res/Shaders/hlsl/Compute/taa.hlsl)）。

---

## Milestones

### M1: HZB 修复与 `SSR` Feature 骨架搭建

- **目标**：修复 HZB bug，搭建可编译、可在 Editor Features 面板开关调参的 `SSR` feature 骨架，并完成 `DeferredLightingPass` 的能量守恒开关对接。
- **任务**：
  1. 修复 [hzb.hlsl](Engine/Res/Shaders/hlsl/Compute/hzb.hlsl#L18) 的 `kOffset[2]` 为 `uint2(0,1)`。
  2. 在 [RenderingData.h](Engine/Inc/Render/RenderingData.h) 的 `RenderGraphResources` 新增 `bool _ssr_active = false;` 与 `RDG::RGHandle _ssr_tex{};`，在 `Renderer::PrepareViewTargets` 重置。
  3. 新增 `Engine/Inc/Render/Features/SSR.h` 与 `Engine/Src/Render/Features/SSR.cpp`：
     - `SSR` 继承 `RenderFeature`，声明反射参数（`_max_roughness`、`_roughness_fade_start`、`_max_steps`、`_thickness`、`_half_res`、`_enable_temporal`、`_temporal_weight`、`_debug_mode`）。
     - 实现 `SupportsView`（Deferred + Lit + Camera + 非 DebugVoxel + 非 Cubemap）。
     - 实现 `SSRPreparePass`（`kBeforeDeferedLighting` 250，设置 `_ssr_active = true`）。
     - 在 [Renderer.cpp](Engine/Src/Render/Renderer.cpp) 注册内置 `SSR`（默认先设为 `false` 或按项目策略开启，待 M4 验收后决定默认开关）。
  4. 修改 [deferred_lighting.hlsl](Engine/Res/Shaders/hlsl/deferred_lighting.hlsl)、[lighting.hlsli](Engine/Res/Shaders/hlsl/lighting.hlsli) 与 [CommonPasses.cpp](Engine/Src/Render/Features/CommonPasses.cpp)：增加 `_SkipSpecularIBL` uniform，当 `_ssr_active == true` 时跳过 `AmbientLighting` 中的 `PrefilterEnvTex` 镜面项。
  5. 先放置一个 `SSR_Resolve` 占位 Pass（454）：当 `_ssr_tex` 尚未产生时仅输出 `PrefilterEnvTex * EnvBRDF * ao * GetPreExposure()` 加回 `_color_target`。
- **独立验证**：
  - `cmake --build --preset build-debug` 编译与 `AiluHeadTool` 代码生成通过。
  - 开启/关闭 `SSR` feature 开关时，`DeferredLighting + SSR_Resolve` 输出与关闭 SSR 时（仅 `DeferredLighting`）数值一致（误差接近浮点精度）。

### M2: Hi-Z SSR Raymarch 与单帧反射合成

- **目标**：实现单帧可用的 Hi-Z Screen Space Raymarching 与粗糙度平滑回退，在典型测试场景中可见清晰正确的物体与天空屏幕空间反射。
- **任务**：
  1. 创建 `Engine/Res/Shaders/hlsl/Compute/ssr.hlsl` 与 `ssr_cs.alasset`，实现 `SSRTrace` kernel：
     - `WaveActiveAllTrue` 整组 early-out：`depth == kZFar || roughness > _max_roughness || _GBuffer3.a < 0.0 || (F0 == 0 && metallic == 0)`。
     - 支持 `_half_res` 与全分辨率模式（半分辨率按 2×2 中心/最平滑样本选取或双线性对齐）。
     - 对光滑表面（`roughness < 0.08`）走确定性反射方向 `reflect(-V, N)`；对中等粗糙度（`0.08 <= roughness <= _max_roughness`）做 GGX VNDF 重要性采样（可复用 [sampling.hlsli](Engine/Res/Shaders/hlsl/ray_trace/sampling.hlsli) 思路或独立轻量 GGX VNDF helper）生成反射射线，并使用蓝噪/屏幕时空抖动（Halton / IGN）减少条带。
     - 实现 Hi-Z 层次步进（读 `_hzb` 粗跳过空白区 + `_depth_tex` 精步进与 `_thickness` 背面穿透检查），命中后采样 `_SSR_SceneColor` 并除以 `GetPreExposure()` 转换到 SceneLinear。
     - 计算命中置信度 `confidence`：综合屏幕边缘衰减（Edge Vignette）、背面朝向衰减（`dot(V, R)` 朝向相机背后衰减）、粗糙度衰减（`1 - smoothstep(_roughness_fade_start, _max_roughness, roughness)`）与命中距离/遮挡检查。
  2. 在 `SSRPass`（`453`）录制：
     - `SSR_CopyColor`：把 `_color_target` Blit 到瞬态 `_ssr_scene_color`。
     - `SSR_Trace`：声明读取 `_ssr_scene_color`、`_depth_tex`、`_hzb`、`_gbuffers[0..3]`，写入 `_ssr_tex`（UAV）。
  3. 创建 `Engine/Res/Shaders/hlsl/ssr_resolve.hlsl`（或 `ssr_resolve.alasset`），在 `SSR_Resolve`（`454`）执行：
     - 声明读取 `_ssr_tex`、`_gbuffers[0..3]`、`_ao_tex`、`_environment_specular`、`_pre_exposure_ev`，`WriteAfter(_color_target, kWriteRTV)`（Load Action）。
     - 以 `Blend: One, One` 叠加 `lerp(prefilter_env, ssr.rgb, ssr.a) * EnvBRDF * ao * GetPreExposure()`。
     - 支持 `_debug_mode` 输出纯 SSR 结果 / confidence / mip/ray steps 可视化。
- **独立验证**：
  - `build-debug` 通过，RenderGraph Validation（Read/Write/State Transition）零报错。
  - 使用 `.agents/skills/ailu-render-frame-validation/SKILL.md` 抓取测试场景（包含光滑地板/金属球/粗糙墙面）的 `SSR_Trace`、`SSR_Resolve`、`ToneMapping` 输出图，验证：
    - 反射倒影方向、遮挡关系正确（`_REVERSED_Z` 无倒反/穿帮）；
    - 粗糙墙面无反射溢出，超出屏幕边缘平滑过渡回 `PrefilterEnvTex`。

### M3: 空间双边滤波（Spatial Bilateral Denoise）

- **目标**：消除半光滑表面的 GGX 采样噪点与半分辨率走样，同时不糊掉边缘和理想镜面反射。
- **任务**：
  1. 在 `ssr.hlsl` 中新增 `SSRSpatialFilter` kernel（或可分离/单 pass 3×3 / 5×5 À-Trous 权重采样）：
     - 从当前像素周围采样邻域（根据 `roughness` 自适应采样半径：`roughness < 0.08` 时几乎不模糊以保持镜面锐度）。
     - 权重基于法线相似度（`pow(saturate(dot(n0, ni)), k)`）、平面深度/法线距离权重（Plane-distance / Normal-aware）以及粗糙度差异权重。
     - 若为半分辨率追踪，可在 Spatial Filter 或 Resolve 前完成双边上采样（Bilateral Upsample）回全分辨率。
  2. 在 `SSRPass` 中串联 `SSR_Trace` → `SSR_SpatialDenoise`（输出到 ping-pong 瞬态 `_ssr_tex`）。
- **独立验证**：
  - `build-debug` 通过。
  - 静态视角下对比 M2 与 M3 的 `SSR_Trace` / `SSR_SpatialDenoise` 抓帧，确认粗糙度 `0.15 ~ 0.45` 表面噪点显著收敛且物体轮廓无明显漏光（bleeding）。

### M4: 时序累积降噪（Temporal Accumulation）与稳定性验收

- **目标**：利用 `_motion_vector_tex` 与历史方差裁剪实现多帧收敛，确保相机运动、动态物体运动、曝光变化、视口缩放及多视口（SceneView + GameView）下的稳定性。
- **任务**：
  1. 在 `SSR` Feature / Pass 中仿照 [TemporalAA.h](Engine/Inc/Render/Features/TemporalAA.h) 与 [TemporalAA.cpp](Engine/Src/Render/Features/TemporalAA.cpp) 建立 per-camera 历史管理：
     - 以 `camera.RuntimeId()` 为 key 持有双缓冲 `Ref<RenderTexture>`（`_history_a` / `_history_b`，`RGBA16F` SceneLinear）。
     - 校验 `_view_id`、分辨率变化、相机位置/朝向/FOV/Near/Far cut、非连续帧、`exposure_mode` 变化，并执行 120 帧空闲淘汰。
  2. 在 `ssr.hlsl` 中新增 `SSRTemporalAccum` kernel：
     - 用 `_motion_vector_tex`（或视差修正：当反射命中点较近时可考虑反射命中点重投影 vs 表面重投影；基础版先做**表面 motion vector + 反射邻域 3×3 Variance Clipping**，并依据法线/深度/粗糙度不连续性拒绝无效历史）。
     - 确认前一帧未启用或历史失效时权重归零。
  3. 完整验证与边界测试：
     - TAA 开启/关闭切换、DLSS/FSR 开启、Physical Auto Exposure 亮度突变、SceneView/GameView 双视口同时渲染、相机快速旋转与物体移动。
     - 通过 `ailu-render-frame-validation` 做连续多帧抓帧，确认无历史鬼影（ghosting）、无跨 View 串扰、无 RenderGraph/D3D12 DebugLayer 警告。
- **独立验证**：
  - `build-debug` 通过；多场景、多相机模式下连续帧抓帧与视觉验收通过。
  - 若任务包含性能优化记录要求，按 `AGENTS.md` 第 13 节整理工程笔记；更新 [rendering.md](Doc/architecture/rendering.md) 补充 SSR 数据流契约。

---

## Current Milestone

待启动（等待确认进入 M1 实施）。

## Progress

- [ ] M1: HZB 修复与 `SSR` Feature 骨架搭建
- [ ] M2: Hi-Z SSR Raymarch 与单帧反射合成
- [ ] M3: 空间双边滤波（Spatial Bilateral Denoise）
- [ ] M4: 时序累积降噪（Temporal Accumulation）与稳定性验收

## Decision Log

- **调度时机选择 `453 ~ 454`（`MotionVector` 之后、`TAAReactivePreparePass` 456 之前）**：避免为了给 `250` 提供运动矢量而提前并拆分 `MotionVectorPass` / `TerrainMotion` / `FoliageMotion`，同时保证当帧不透明光照、天空、体积雾已就绪，且 SSR 结果能自然进入 `TAAReactivePreparePass`、`ForwardPass`（含薄玻璃）和 `TAA/SR/Postprocess`。
- **能量守恒采用 `_SkipSpecularIBL` 标量开关而非 Shader Keyword**：避免多 View（例如同帧既有主相机又有 ReflectionProbe）切换 keyword 触发额外变体状态切换或编译开销。
- **历史颜色域定为 SceneLinear**：在 `SSR_Trace` 写入时去除当帧 `GetPreExposure()`，避免 Auto Exposure 动态变化导致 Temporal SSR 历史亮度闪烁，最终在 `SSR_Resolve` 统一乘以当帧 `GetPreExposure()`。
- **暂时排除水面与透明材质、Tile Compaction**：遵循先简单直觉后优化原则，先交付稳定标准的 Deferred SSR + Denoise；后续可将水面（[water.hlsl](Engine/Res/Shaders/hlsl/water.hlsl)）作为 Forward 内联特化扩展、将 `WaveActiveAllTrue` 升级为 `DispatchIndirect` 稀疏压实。

## Surprises & Discoveries

- 检查 [hzb.hlsl](Engine/Res/Shaders/hlsl/Compute/hzb.hlsl#L15-L20) 发现 `kOffset[2]` 当前错写为 `uint2(0,0)`（应为 `uint2(0,1)`），导致 HZB mip0 漏掉左下角像素采样；必须在 M1 首先修复。
- `_hzb` 的 mip0 分辨率为半分辨率 `(width+1)>>1, (height+1)>>1`（[CommonPasses.cpp](Engine/Src/Render/Features/CommonPasses.cpp#L1212-L1215)），全分辨率命中校验需采样 `_depth_tex`。
- [water.hlsl](Engine/Res/Shaders/hlsl/water.hlsl) 与 [forwardlit.hlsl](Engine/Res/Shaders/hlsl/forwardlit.hlsl) 均属于 `ForwardPass`（`Queue: Transparent`、`ZWrite: Off`），不写入 GBuffer，因此不在本计划标准 Deferred SSR 范围内。

## Validation

- 待各 Milestone 执行时记录：`build-debug` 编译结果、RenderGraph validation 状态、`ailu-render-frame-validation` 抓帧证据路径（`F:\AiluEngine\TestArtifacts\ssr_validation\...`）与已知限制。

## Outcomes

- 待完成后汇总。
