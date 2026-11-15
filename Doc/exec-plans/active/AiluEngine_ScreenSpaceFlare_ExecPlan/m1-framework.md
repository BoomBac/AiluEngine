# M1 — Framework, RenderGraph and Shader Ownership Boundary

## Purpose
在**不实现任何光晕数学算法**的前提下，让独立 Screen Space Lens Flare Feature 以零风险方式挂入 AiluEngine 后处理。此阶段由 Agent 实现，用户验收后才进入 M2。

## Scope
- 接通设置 / 资源 / Shader asset / 材质 / 全屏绘制 / HDR 合成 / Debug 入口。
- 允许全黑 Prefilter / Feature Stub 和原颜色直通 Composite Stub；全部画质逻辑留给用户。
- 仅创建 M2 必需的 Pass；M3/M4 的 Streak/Bokeh 允许先在枚举中预留状态但不分配 RT。

## Non-goals
- 不做 Ghost、Halo、Chromatic、Soft Threshold、Streak、Bokeh 的任何采样/公式。
- 不改变 Bloom 采样核、HDR Tonemapping、RHI、RenderGraph 设计。
- 不为了省 Pass 插入 Bloom 上/下采样管线内部。

## Architecture Constraints / Baseline
- 参照 `Engine/Src/Render/Features/BloomPass.cpp`、`ToneMappingPass.cpp` 的 `Record` / `graph.AddPass` / `builder.Read` / `builder.Write` 模式。
- `Engine/Src/Render/Features/PostprocessStack.cpp` 负责选择 HDR source、metering、DoF、Bloom、Tonemapping。
- 新 Shader 按 `bloom.hlsl` 的 `//info begin` pass 声明与 `.alasset` 配置；不能假定 HLSL 文件直接被运行时发现。
- 保留 RenderGraph 版本化的资源句柄：读取上一个 pass 返回的**新版本句柄**，不使用创建时的旧 handle 导致 no producer。
- 不发生 RT 和 SRV 同子资源读写竞争；空纹理/尺寸为 0/Shader 无法加载时按 no-op 处理。

## Target Outcome
Agent 交付编译通过的独立模块。设置 `_enabled=false` 与原版完全一致；设置 `_enabled=true` 后多个带命名标签的 Shader 空 Pass 确实运行，但画面仍然完全一致（黑色 Flare 贡献为 0）。能在 GPU capture 里看到源/中间资源。

## Relevant Files

需检查 / 修改：
- `Engine/Inc/Render/PostprocessSettings.h`，必要时其生成/序列化/Inspector 路径；
- `Engine/Inc/Render/Features/PostprocessStack.h`、`Engine/Src/Render/Features/PostprocessStack.cpp`；
- 新增 `ScreenSpaceFlarePass.h/.cpp`；
- 新增 `screen_space_flare.hlsl/.alasset`（只含固定入口与空桩）；
- 若 SceneView / Editor Volume inspector 使用通用反射组件，则优先使用现有自动绑定；需要手动接线时只添最小 UI。

## Milestones / Current Milestone
本文件只执行 M1；M2/M3/M4 在 README 中列出，**本阶段通过前不得执行**。

## Detailed implementation — Agent checklist

### 1. 设置契约

在 `PostprocessSettings` 追加 `ASTRUCT` + `APROPERTY` 的 `ScreenSpaceFlareSettings`。M1 必需：`_enabled=false`、`_intensity=0.2`、`_threshold`、`_soft_knee`、`_ghost_intensity`、`_halo_intensity`、`_chromatic_intensity`、`_downsample_divisor`、`_debug_view`。

Debug enum：`kOff`、`kPrefilter`、`kGhost`、`kWarped`、`kChromatic`、`kFinal`；其实现可以通过 Features Shader 的一个调试选择控制同一个输出，不要求分配每类型单独输出。Streak/Bokeh 的枚举值留后续扩展。

`_enabled=false` 时完全跳过 `Record`，避免仅关闭可见性、仍执行空 GPU Pass。旧资产反序列化后应保持关闭；没有 Volume 时现有默认路径不变。限制非法值（负阈值、分母 0、超大 downsample），但不替开发者改算法。

### 2. Shader/Material 契约

建议 `screen_space_flare.hlsl` 的 pass 顺序：

| shader pass index | shader entry | M1 允许的行为 |
|---:|---|---|
| 0 | `FlarePrefilterPS` | 黑色输出 `float4(0,0,0,0)` |
| 1 | `FlareFeaturesPS` | 黑色输出 `float4(0,0,0,0)` |
| 2 | `FlareCompositePS` | 输入 `_SourceTex` 的 HDR 原样直通 |

三个 pass 使用现有 `FullscreenVSMain`；Agent 不重写 VS。M2 时用户填充 0/1/2 的 PS。用户代码加注释 `// USER_ALGORITHM_OWNED` 之后 Agent 不得覆盖；若开发者不希望 Agent 写 Shader，Agent 可以创建单纯的 `TODO` 签名与黑色 stub；不允许任何额外效果。

为后续扩展清楚约定各 pass 输入：
- `FlarePrefilterPS`：`_SourceTex`、pre-exposure scalar/纹理参数、threshold/soft knee、Source/Output size；
- `FlareFeaturesPS`：`_FlareSourceTex`、Ghost/Halo/色散参数、Source/Output size 和 debug mode；
- `FlareCompositePS`：`_SourceTex` = 原有 Bloom 叠加后的 HDR、`_FlareTex` = 当前 Flare，最终由开发者实现线性 HDR additive。

绑定名、pass index、SRV 位置不能在 M2 自行变动导致 Agent 再次改 Shader；确认冲突时更新契约并在进度里记录。

### 3. RenderGraph 录制

伪代码（描述资源流，不允许代写 HLSL 算法）：

```cpp
RDG::RGHandle source_hdr = color;                                      // DoF 后、Bloom 前
RDG::RGHandle flare = _screen_space_flare.RecordFeatures(graph, source_hdr, rendering_data, settings._screen_space_flare);
if (settings._bloom._enabled)
    color = _bloom.Record(graph, source_hdr, rendering_data, settings._bloom);
if (flare.IsValid())
    color = _screen_space_flare.RecordComposite(graph, color, flare, settings._screen_space_flare);
color = _tone_mapping.Record(graph, color, rendering_data, settings._tone_mapping, exposure_ev, scalar_exposure);
```

若引擎设计不支持拆分 `RecordFeatures/RecordComposite`，可采用 `Record(graph, source_hdr, existing_bloom_color, ...)` 进行参数化，但保持 Features 输入使用 **source_hdr**，合成输入使用 **bloom_composed HDR**。接口选型交给 Agent，需在 Decision Log 说明。

资源建议：
- `FlareSource`：原 source 宽高除以 2（向上取整），`kRGBAHalf`；`_load=kNotCare`，每帧完整覆盖写入。
- `FlareFeatures`：同宽高，同格式，黑色 Shader 空桩。
- `FlareColor`：与输入 color 相同 HDR 格式、全分辨率，独立 Composite RTV；不能直接覆盖仍被 SRV 读取的 `color`。
- `graph.AddPass` 中显式 `builder.Read/Write`，使用实际版本化 handle，named RG events，如 `FlarePrefilter`、`FlareFeatures`、`FlareComposite`。
- 当 `_enabled=false` 时不创建上述资源；当某 Shader/material 无效时直接返回现有 color，不要导致整帧被抛弃。

### 4. 预曝光输入契约（只接参数，不写算法）

当前 Physical Camera 可对 scene HDR 先预曝光，Bloom 在这个域工作；`ToneMapping` 最终使用 `exposure/GetPreExposure()`。Flare Pass 必须明确告诉用户算法的输入颜色域和该帧 `P=pre_exposure`。建议提供用于 `Prefilter` 的 `pre_exposure_multiplier`，或沿用现有 HLSL `GetPreExposure()`（需确认与 source 的同一帧一致）。

算法预期：阈值作用在 `scene_linear_luminance = pre_exposed_luminance / max(P, epsilon)`，筛选后贡献保持 pre-exposed 单位。不允许 Agent 自行填入这一公式；只接通正确的 P 和参数。

### 5. 最小调试接口

支持关闭 Flare、仅输出 Prefilter 的调试图（可通过最终调试 Composite 的独立无算法直通 Shader pass 实现），截取 `FlareSource` / `FlareFeatures` RG 资源。DebugView `kGhost/kWarped/kChromatic` 先由 `FlareFeaturesPS` 的 `_DebugView` 常量作为算法入口参数，M1 不需要绘制图形。

### 6. 编译/反射/运行验收

- 检查 Shader 的三个 pass 被元数据识别，Material 正确找到、无死资源和未绑定纹理；
- 1920x1080、奇数 1279x719、半分辨率选项均可创建 RT；
- 将 `_enabled=false/true` 切换 20 次，不产生持久临时纹理泄漏、RenderGraph validation error；
- 无 Volume 默认不改变画面；Bloom 开关独立；HDR 处理在 Tonemapping 前；
- `Composite` 空桩是直通，视觉与之前一致；GPU capture 具有正确阶段与格式；
- 如果 `FlarePrefilterPS` 返回黑色，`FlareSource` 的像素数据为黑色，不是未初始化垃圾；
- 用实际日志与截图证明，不能只写“理论上通过”。

## Progress
初始 NOT STARTED；完成后在 `progress.md` 更新为 `WAITING_FOR_USER_ACCEPTANCE`。

## Decision Log
仅在 progress 中记录采用的 API、调试图实现方式、P 来源、Shader asset 注册方式与实际文件列表。

## Surprises & Discoveries
发现 Bloom/RenderGraph 资源句柄或 shader 反射不同于本文时，记录差异；不可借机重构算法。

## Validation — Acceptance Criteria
- [ ] 编译、Shader 载入、资源构建和后处理顺序 PASS。
- [ ] disabled / enabled-with-black-stub 的截图数值一致（允许非确定性场景内的细微噪声，须说明）。
- [ ] Debug 或 GPU capture 看到所有中间纹理、无 NaN / RG validation error。
- [ ] 文件 diff 不含 Ghost、Halo、阈值或色散算法。
- [ ] **用户明确接受 M1**，才能把 M2 设为 ACTIVE。

## Known Follow-ups
M2 用户填写 PS；M3/M4 仅按需增加专用资源，不先过度设计。

## Outcomes / Resume Protocol
待执行。恢复时按 `README → progress → m1 → git status/diff → 本阶段唯一 Next Step`，先确认没有 Agent 擅自写入算法。
