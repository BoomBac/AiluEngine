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
- `Engine/Inc/Render/Features/SSR.h`（新建：`SSR` feature 与 Pass 声明、per-camera history state）
- `Engine/Src/Render/Features/SSR.cpp`（新建：RenderGraph 编排与历史状态管理）
- `Engine/Res/Shaders/hlsl/Compute/ssr.hlsl` + `ssr_cs.alasset`（新建：Raymarch / Spatial / Upsample / Temporal Compute kernels）
- `Engine/Res/Shaders/hlsl/ssr_resolve.hlsl` + `ssr_resolve.alasset`（新建：IBL + SSR 能量守恒合成与 debug）
- `Engine/Src/Render/Renderer.cpp`（`PrepareViewTargets` 初始化重置 + `register_builtin(SSR)`）
- `Engine/Src/Render/Features/CommonPasses.cpp` & `Engine/Res/Shaders/hlsl/deferred_lighting.hlsl` & `Engine/Res/Shaders/hlsl/lighting.hlsli`（`DeferredLightingPass` 支持 `_SkipSpecularIBL`）
- `Doc/architecture/rendering.md`（补充 SSR 数据流契约）
- `Doc/performance/2026/2026-12-18-ssr-render-feature.md`（SSR 噪声/成本工程笔记）

## Pipeline Placement & Data Flow

```text
[175..182] DeferredGeometry / Terrain / Foliage  --> _gbuffers[0..3], _depth_target
[200]      CopyDepthPass + HZBPass               --> _depth_tex, _hzb (mip 0..N-1)
[250]      SSAO / DDGI / SurfelGI                --> _ao_tex
[250]      SSRPreparePass                        --> 设置 _rg_handles._ssr_active = true
[275]      DeferredLightingPass                  --> 若 _ssr_active==true，跳过 Specular IBL；写 _color_target (pre-exposed)
[300..400] VolumetricFog + SkyPass + FogComposite--> 更新 _color_target
[450..452] MotionVector / TerrainMotion / FoliageMotion --> _motion_vector_tex (current - prev UV)
[453]      SSR_CopyColor + SSR_Trace + SSR_SpatialDenoise + SSR_Upsample + SSR_TemporalAccum
           --> 读 _color_target 快照 / _hzb / _depth_tex / _gbuffers / _motion_vector_tex / history
           --> 写全分辨率 _ssr_tex (RGBA16F: rgb=SSR SceneLinear radiance, a=confidence)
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
   - `SSR_Trace` 内部先除以当前 `GetPreExposure()` 存为 SceneLinear：历史纹理存储稳定的 SceneLinear 辐射度，不随自动曝光帧间波动闪烁；最终 `SSR_Resolve` 将 `lerp(PrefilterEnvTex, ssr.rgb, ssr.a) * EnvBRDF * ao` 统一乘以当前帧 `GetPreExposure()` 后叠加到 `_color_target`。
3. **Jitter 对齐**：
   - GBuffer、`_depth_tex`、`_hzb` 处于 jittered 网格，Raymarch 投影使用 `_MatrixVP` / `_MatrixIVP`。
   - Temporal Denoise 使用 `_motion_vector_tex`（unjittered `current - previous` UV）时，按 TAA 公式对齐前/后帧 jitter 差值 `previous_uv = uv - mv + (jitter_prev - jitter_cur)`。
4. **半分辨率与空间/时序降噪链路**：
   - `SSR_Trace` 输出 trace resolution（默认 1/2）；`SSRSpatialFilter` 按 roughness 自适应 3×3/5×5 双边滤波（roughness < 0.08 直接拷贝）；`SSRUpsample` 用全分辨率几何做 2×2 双边升采样；`SSRTemporalAccum` 在完整分辨率上累积。
   - 调试模式（`_debug_mode != 0`）跳过空间/升采样/时序链路，直接暴露 `SSR_Trace` 原始/调试数据，便于 mip/step/confidence 观察。
5. **历史契约**：
   - 每个 `Camera::RuntimeId()` 独立双缓冲 RGBA16F SceneLinear history；校验 ViewId、尺寸、投影/相机姿态 cut、曝光模式、`GetTemporalHistoryResetRevision()`、帧连续性、temporal 启用状态；120 帧未用淘汰。
   - `SSR_TemporalAccum` 读历史与写另一张历史纹理，二者为不同物理资源；历史失效或首帧时 shader 权重归零。

## Milestones

### M1: HZB 修复与 `SSR` Feature 骨架搭建

- **状态**：完成。
- **实现**：
  - `hzb.hlsl` `kOffset[2]` 修复为 `uint2(0,1)`。
  - `RenderingData.h` 新增 `_ssr_active` / `_ssr_tex`，`Renderer::PrepareViewTargets` 重置，`Renderer` 注册内置 `SSR`（默认 `false`）。
  - 新增 `SSR` feature（`SSRPreparePass` / `SSRPass` / `SSRResolvePass` / `SSRDebugPass`）与反射生成 `generated/SSR.gen.{h,cpp}`。
  - `DeferredLightingPass` / `deferred_lighting.hlsl` / `lighting.hlsli` 接入 `_SkipSpecularIBL`；`SSR_Resolve` 在 `_ssr_tex` 无效时回补 `PrefilterEnvTex * EnvBRDF * ao * GetPreExposure()`。
- **验证**：
  - `cmake --build --preset build-debug` 通过，`AiluHeadTool` 自动生成 `SSR.gen.{h,cpp}`。
  - 关闭/开启 SSR（`_max_roughness=0` 使 trace 无命中）抓取 `CopyColor` 与 `FinalBlit`：R11G11B10F 解码后绝对差均值 `0.000768`、RMS `0.00206`、P99 `0.0078125`、最大 `0.5`；FinalBlit 8-bit 差值均值 `0.383/255`、最大 `4/255`。差异受现有 R11G11B10 颜色目标两次写入量化限制，未发现公式漏项。

### M2: Hi-Z SSR Raymarch 与单帧反射合成

- **状态**：完成。
- **实现**：
  - `ssr.hlsl` `SSRTrace`：`WaveActiveAllTrue` 整组 early-out；half/full 分辨率；Smooth 确定性反射 / 粗糙 GGX VNDF 采样（PCG + 帧索引）；`_hzb`（mip0 半分辨率，最多 8 级）粗步进 + `_depth_tex` 精步进/厚度判定；`_REVERSED_Z` 比较；命中采样 `_SSRSceneColor` 并除 pre-exposure；边缘/朝向/粗糙度 confidence。
  - `SSRPass` 录制 `SSR_CopyColor` 与 `SSR_Trace`；`SSR_Resolve` 以 `One, One` 混合回写 `_color_target`；debug mode 1/2/3 输出 SSR/confidence/mip+steps。
- **验证**：
  - Debug 构建通过；运行时 DXC/Shader 编译无错误；RenderGraph 日志无 validation error。
  - `F:\AiluEngine\TestArtifacts\ssr_validation\final\`：`m23_half_final` / `m2_full_final` 反射方向、倒影遮挡与边缘回退正确；`m2_debug_mode_1/2/3` 三图与正常图哈希互异；`SSR_Trace` 544×320/1088×640、`SSR_Upsample` 1088×640 纹素有限且 alpha ∈ [0,1]。

### M3: 空间双边滤波（Spatial Bilateral Denoise）

- **状态**：完成。
- **实现**：
  - `SSRSpatialFilter`（trace 分辨率）：roughness < 0.08 复制中心像素；< 0.25 使用 3×3，其余 5×5；权重结合法线一致性 `pow(dot,32)`、沿中心法线的平面距离与粗糙度差。
  - `SSRUpsample`（half-res 时）：全分辨率像素按法线/平面距离/粗糙度权重对 2×2 trace 样本做双边升采样。
- **验证**：
  - Debug 构建通过；独立静态帧 ROI 3×3 高通 RMS：glossy teal 墙 `0.0249 → 0.00442`（0.18×），rough metal 球 `0.0214 → 0.0127`（0.59×），teal block `0.0124 → 0.00993`（0.80×），smooth gold 球 `0.0136 → 0.0134`（0.98×，保持锐利）。
  - 抓帧视觉检查粗糙表面噪点明显收敛，物体轮廓未见明显漏光。

### M4: 时序累积降噪（Temporal Accumulation）与稳定性验收

- **状态**：完成。
- **实现**：
  - `SSR` feature 内建立 per-camera `SSRHistoryState`：双缓冲 `Ref<RenderTexture>`（RGBA16F SceneLinear），校验 `view_id`、尺寸、投影/位姿 cut、曝光模式、reset revision、跳帧与 temporal 启用；120 帧空闲淘汰。
  - `ssr.hlsl` `SSRTemporalAccum`：表面 motion 重投影 + jitter 差对齐；3×3 variance clipping；邻居法线/平面深度/粗糙度不连续拒绝；历史 confidence/radiance 裁剪。
  - `SSR_Resolve` 与 `SSR_Debug` 完整接入 `_ssr_tex`；验证 TAA/FSR、曝光模式、双视口、相机/物体移动、相机 cut、temporal 开关与 130 帧空闲后复用。
- **验证**：
  - `cmake --build --preset build-debug` 通过。
  - 静态 8 帧 `SSR_TemporalAccum` ROI 连续帧平均绝对 RGB 差（尾部）vs 无 temporal：glossy teal 墙 `0.00251 vs 0.00534`（0.47×），teal block `0.000407 vs 0.000755`（0.54×），rough metal 球 `0.00109 vs 0.00179`（0.61×），smooth gold 球 `0.000046 vs 0.000087`（0.53×）。
  - 相机 cut、6 姿态相机移动快照序列、6 位置物体移动快照序列、TAA 开启、FSR 开启、Manual/Auto exposure 切换、SceneView+GameView 双视口（`FinalBlit` camera_ordinal 0/1 均完成）与 130 帧空闲后抓帧均完成且无 SSR 相关错误；视觉检查未见明显历史鬼影/跨 View 串扰。
  - 未覆盖/限制：当前构建 `AILU_ENABLE_D3D_DEBUG_LAYER=OFF`，未做 D3D12 DebugLayer 逐帧验证；未做 GPU timestamp/FPS/memory 对比；半分辨率镜面反射边缘仍有屏幕采样锯齿（依赖后续 TAA/更高分辨率）；动态动画/蒙皮物体运动未单独测试（仅测试了变换移动与相机运动）。

---

## Decision Log

- **调度时机选择 `453 ~ 454`（`MotionVector` 之后、`TAAReactivePreparePass` 456 之前）**：避免为了给 `250` 提供运动矢量而提前并拆分 `MotionVectorPass` / `TerrainMotion` / `FoliageMotion`，同时保证当帧不透明光照、天空、体积雾已就绪，且 SSR 结果能自然进入 `TAAReactivePreparePass`、`ForwardPass`（含薄玻璃）和 `TAA/SR/Postprocess`。
- **能量守恒采用 `_SkipSpecularIBL` 标量开关而非 Shader Keyword**：避免多 View（例如同帧既有主相机又有 ReflectionProbe）切换 keyword 触发额外变体状态切换或编译开销。
- **历史颜色域定为 SceneLinear**：在 `SSR_Trace` 写入时去除当帧 `GetPreExposure()`，避免 Auto Exposure 动态变化导致 Temporal SSR 历史亮度闪烁，最终在 `SSR_Resolve` 统一乘以当帧 `GetPreExposure()`。
- **暂时排除水面与透明材质、Tile Compaction**：遵循先简单直觉后优化原则，先交付稳定标准的 Deferred SSR + Denoise；后续可将水面（[water.hlsl](Engine/Res/Shaders/hlsl/water.hlsl)）作为 Forward 内联特化扩展、将 `WaveActiveAllTrue` 升级为 `DispatchIndirect` 稀疏压实。
- **半分辨率采用独立 `SSR_Upsample` Pass**：将 trace/spatial 的 1/4 像素成本与全分辨率双边升采样分离，空间滤波与最终输出分辨率解耦；全分辨率模式保留 `_half_res=false` 开关。
- **空间滤波自适应半径并在 roughness < 0.08 时 identity**：保持镜面锐度，避免对高光/反射轮廓做无意义模糊；3×3/5×5 与几何双边权重在成本与去噪之间平衡。
- **Temporal history 使用 per-camera 双缓冲 RGBA16F SceneLinear + 表面 motion + jitter 对齐 + 3×3 variance clipping**：与 TAA 相同地按 RuntimeId 管理历史，支持 SceneView/GameView 独立历史；几何不连续和 camera cut 失效逻辑避免明显拖影。
- **`SSR` 默认保持关闭（`register_builtin(..., false)`）**：不改变既有默认渲染结果/性能；Editor Features 面板和 Automation `render.set_feature_active` 可运行时开启；是否默认开启留给后续质量/性能验收决策。
- **Debug 模式跳过空间/时序链路**：`_debug_mode != 0` 时直接使用 `SSR_Trace` 输出，避免滤波和时间累积模糊 mip/steps/confidence 可视化。
- **保持现有 `R11G11B10` color target，不改全局 HDR 格式**：M1 拆分 additive 产生的误差是目标格式量化预算；改全管线颜色目标格式超出本特性范围。

## Surprises & Discoveries

- 检查 [hzb.hlsl](Engine/Res/Shaders/hlsl/Compute/hzb.hlsl#L15-L20) 发现 `kOffset[2]` 原为 `uint2(0,0)`（应为 `uint2(0,1)`），导致 HZB mip0 漏掉左下角像素采样；已在 M1 修复。
- `_hzb` 的 mip0 分辨率为半分辨率 `(width+1)>>1, (height+1)>>1`（[CommonPasses.cpp](Engine/Src/Render/Features/CommonPasses.cpp#L1212-L1215)），全分辨率命中校验依赖 `_depth_tex`；`HZBPass` 目前以两次 4-mip dispatch 最多写 8 级 mip，SSR 追踪按此上限读取。
- [water.hlsl](Engine/Res/Shaders/hlsl/water.hlsl) 与 [forwardlit.hlsl](Engine/Res/Shaders/hlsl/forwardlit.hlsl) 均属于 `ForwardPass`（`Queue: Transparent`、`ZWrite: Off`），不写入 GBuffer，因此不在本计划标准 Deferred SSR 范围内。
- Deferred Lighting 与 Resolve 拆分后，`_color_target` 是 R11G11B10F，diffuse 与 specular 分两次写入会造成约该格式 ULP 级差异；M1 验证差异均值约 `0.00077`、最大 `0.5`（底色值域至 50），属于颜色目标量化而非能量公式错误。
- 在当前 Debug Editor 中，`render.capture_pass` 激活期间通过 RPC 连续修改相机/物体并不可靠地在抓帧序列中反映（抓帧先完成，后续等待后单独抓取才能看到新状态）；因此 M4 的相机/物体移动验证采用“修改状态 + 等待若干帧 + 抓取单帧”的分步快照序列，确认历史跨状态更新无鬼影。
- 构建配置 `AILU_ENABLE_D3D_DEBUG_LAYER=OFF`，因此可验证 RenderGraph validation/日志无错误，但不能声称验证了 D3D12 DebugLayer。
- 运行期间出现 `GpuResourceMaintenance CPU drain after N skipped collections; pending=...` 级别的通用资源维护 WARNING（主要与高频抓帧/FSR/双视口切换有关），非 RenderGraph validation error，也不是 SSR 专属报错。

## Validation

- **构建**：`cmake --build --preset build-debug` 成功；`AiluHeadTool` 生成 `Engine/Inc/Render/Features/generated/SSR.gen.{h,cpp}`；Engine/Editor 构建通过。
- **Shader / 图验证**：运行时 DXC 编译无错误；RenderGraph 录制/执行日志无 validation error；无 SSR 相关 D3D 跳过绘制/计算 dispatch 警告（最终验证重启后 GPU snapshot 可用）。
- **抓帧证据**：`F:\AiluEngine\TestArtifacts\ssr_validation\final\`
  - `evidence.json`：所有 capture session 状态与文件列表；`errors: []`。
  - `analysis.json` / `inspect_*.png`：M1/M3/M4 数值统计与抽样对比图。
  - `m23_half_final`、`m2_full_final`、`m2_debug_mode_1/2/3`：半/全分辨率与 debug 输出。
  - `m4_temporal_final`、`m4_camera_cut_final`、`m4_camera_motion_step0..5`、`m4_object_motion_step0..5`：静止/相机运动/物体移动/切镜验收图。
  - `m4_temporal_off_final` / `m4_temporal_reenabled_final`、`m4_taa_final`、`m4_fsr_final`、`m4_exposure_manual_final` / `m4_exposure_auto_final`、`m4_dual_sceneview_final` / `m4_dual_gameview_final`、`m4_idle_eviction_final`。
  - 验证脚本与辅助日志：`ssr_validate.mjs`、`ssr_object_motion4.mjs`、`ssr_camera_motion.mjs`、`analyze_ssr.py`、`validate_console.log`、`full_editor_log.txt`。
- **工具/文档**：`Doc/architecture/rendering.md` 补充 SSR 数据流契约；`Doc/performance/2026/2026-12-18-ssr-render-feature.md` 记录性能/复杂度分析。

## Outcomes

- 已交付可编译、可独立开关和参数化的 Deferred `SSR` RenderFeature（默认关闭），包含 HZB 修复、能量守恒 `_SkipSpecularIBL` 对接、Hi-Z 屏幕空间追踪、法线/平面深度/粗糙度双边空间滤波、半分辨率双边升采样、per-camera 时序累积与 debug 视图。
- 计划范围内标准 Deferred 不透明表面的 SSR + Denoise 已完成并验证；水面/Forward 透明内联 SSR、稀疏 Tile Compaction、逐材质 SSR 开关与性能实测对比保持为后续独立任务。
- 已知限制：半分辨率镜面边缘仍依赖 TAA/全分辨率开关；R11G11B10 目标拆分写入存在目标量化误差；D3D12 DebugLayer 在当前 Debug 构建关闭；无 GPU 性能基准数据。
