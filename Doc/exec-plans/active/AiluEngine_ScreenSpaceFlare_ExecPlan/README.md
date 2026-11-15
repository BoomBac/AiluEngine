# AiluEngine — Quality-first Screen Space Lens Flare ExecPlan

> 版本：2026-11-13 ｜分工：**Agent 仅搭建外部框架；开发者亲自实现所有 VS/PS 算法** ｜架构：按 Milestone 分文件；一个阶段验收通过前不得推进下一个阶段。

## Purpose

为 AiluEngine 新增质量优先、但不进行真实镜头光线追踪的 Screen Space Lens Flare：
- 以 HDR 场景亮度为输入，模仿 Unity HDRP 的 Regular/Reversed Ghost、Warped Halo、Anamorphic Streak、Chromatic Aberration；
- 用可选的光圈形状 Blur（Bokeh Shape）提升镜头感；
- 保留现有基于太阳/显式光源位置的 Lens Flare 方案，两者不互斥；
- 与 RenderGraph、Postprocess Volume、自动曝光、Bloom、Tonemapping、Editor Debug 集成。

**开发边界是最高优先级：Agent 不实现、不重写、不“优化”任何 VS/PS 光学算法；其工作是让开发者可以专注在 HLSL 公式与采样，并在引擎里直接运行和验收。**

## Scope

**Agent 负责：**
1. 调查当前源代码，冻结接口、HDR 颜色域和资源生命周期；搭建 `ScreenSpaceFlarePass` 的 C++/RenderGraph 录制与资源绑定；
2. 新增反射/序列化的参数结构、Volume 接入、Shader asset / pass 元数据、Material、编译接线；
3. 提供可编译的 Shader **空桩**（黑色输出、输入直通、固定的 `FullscreenVSMain` 声明或复用已有全屏 VS），预留函数入口与参数，不填写视觉逻辑；
4. 按需记录 Prefilter、Features、Streak 链、Bokeh Blur、Composite 资源；提供 Debug View、开关、无效资源降级、基线测试；
5. 在开发者提交算法后，仅处理非算法问题：绑定、格式、barrier、viewport、构建错误、回归、统计。**发现 Shader 数学逻辑问题时只报告，不主动修改。**

**开发者负责：**
- `FlarePrefilterPS`、`FlareFeaturesPS`（Ghost/Warped/色散）、`FlareStreakPrefilterPS`、`FlareStreakFilterPS`、`FlareBokehBlurPS`、`FlareCompositePS` 的视觉公式、纹理采样与调优；
- 如需要自定义 VS，也仅由开发者编写；第一版沿用已有 `FullscreenVSMain`；
- 所有画质验收与光学参数艺术调整；在各里程碑验收单上明确标记 PASS 后，才允许 Agent 继续下一阶段。

## Non-goals

- 不做镜片处方、光线追踪、真实镀膜、光谱射线传输、光学 Profile Baker。
- 不改变现有 **无阈值 Bloom** 的视觉算法、参数含义或开关；Flare 阈值完全独立。
- 不替换现有显式光源 Lens Flare；不加入 CPU 高亮点检测、光源聚类或 GPU readback。
- 不做大规模 RenderGraph/RHI/Shader 系统重构；不依赖额外第三方图形库。
- 不默认用上一帧历史和时间重投影掩盖闪烁；先解决预曝光和亮度阈值的稳定性。

## Architecture Constraints

### 已核对的 AiluEngine 基线（GitHub `BoomBac/AiluEngine` 的 `master`，2026-11-13 阅读）

- `Engine/Src/Render/Features/PostprocessStack.cpp`：后处理选择 `_upscaled_color`、`_taa_color` 或 scene HDR；曝光测光、DoF、Bloom、Tonemapping 顺序明确。
- `Engine/Src/Render/Features/BloomPass.cpp`：无阈值 Bloom，先 Downsample 再 Upsample、最后 `BloomCompose`；各层为 **独立 RG 纹理 `BloomMip_*`**，不是一个可直接用 `SampleLevel` 访问全部级别的贴图。
- `Engine/Inc/Render/PostprocessSettings.h`：`PostprocessSettings` / `BloomSettings` 等由 `ASTRUCT`、`APROPERTY` 反射；Volume 直接保存设置。
- `Engine/Src/Render/Features/ToneMappingPass.cpp` 与 `Engine/Res/Shaders/hlsl/PostProcess/tone_mapping.hlsl`：Tonemapping 应用当前曝光与 `GetPreExposure()` 比值。
- `Engine/Res/Shaders/hlsl/PostProcess/bloom.hlsl`：使用 `//info begin`、`//pass begin::` 的 pass 声明与 `FullscreenVSMain`；`bloom.alasset` 提供 Shader asset 元数据。
- `Doc/architecture/rendering.md`：Physical Camera 模式有 per-camera 预曝光，Bloom 在相同 pre-exposed HDR 域运算；Frame Graph 选择源与最终输出需遵守既有约定。

此处列出的是实际检查到的代码路径，不代表这些文件在未来分支中永远不变。Agent 开始执行前须重新核对并在 `progress.md` 写清偏差。

### 正确的管线插入点

```text
PostprocessStack selects HDR (upscaled / TAA / scene) ──> AutoExposure / DoF
                                                  |
                                                  +─ source_hdr ─> FlarePrefilter ─> Features ─┐
                                                  |                     └─ Streak chain ────────┤
                                                  |                     └─ Bokeh blur <─────────┤
                                                  +─ Bloom.Record(source_hdr) ────────────────────┤
                                                                                                  v
                                                                                     FlareComposite (HDR)
                                                                                                  |
                                                                                           ToneMapping
```

- **Flare Prefilter 必须读取未叠加 Bloom 的 HDR**，不得读取 `BloomColor` 作为 Flare 输入，否则可能重复制造光晕。
- 默认使用独立 Prefilter；不要为了共享 Bloom Mip 抢先重构 `BloomPass`。将来若需共享，只能显式暴露 Downsample 阶段的 RGHandles，并处理上采样时的资源版本，不能把 Bloom Mip 当作同一纹理的真 Mip 链。
- Flare 输出和 Bloom 合成后的 HDR 使用相同的线性 / pre-exposed 域，在 Tonemapping 之前相加；不是在 LDR 后处理上叠加。
- Flare 与 Bloom **独立开启/关闭**；关闭 Bloom 仍可产生 Flare；关闭 Flare 必须完全走旧路径；缺失 Shader 则跳过该模块，不中止整个后处理链。
- 每个 Feature 的读取与写入显式向 RenderGraph 声明；不在同一个 pass 中既作为 SRV 读又作为 RTV 写相同实际子资源。
- 资源按当前 view 尺寸计算；支持奇数尺寸、动态分辨率、多个 Camera，避免跨 view 共享临时资源。
- 禁止修改 `ToneMappingPass` 的曝光/AgX/ACES 算法；预曝光规则必须在 Flare 输入与参数绑定侧匹配。

### 推荐最小接口（仅意图，Agent 以真实 API 对齐）

```cpp
struct ScreenSpaceFlareSettings
{
    bool _enabled = false;
    float _intensity = 0.2f;
    float _threshold = 3.0f;         // 设计为 scene-linear luminance 的阈值，单位需校验
    float _soft_knee = 1.0f;
    float _ghost_intensity = 0.5f;
    float _halo_intensity = 0.2f;
    float _chromatic_intensity = 0.3f;
    float _streak_intensity = 0.0f;
    float _bokeh_intensity = 0.0f;
    int32_t _downsample_divisor = 2;
    EScreenSpaceFlareDebugView _debug_view = EScreenSpaceFlareDebugView::kOff;
};

class ScreenSpaceFlarePass
{
public:
    ScreenSpaceFlarePass();
    RDG::RGHandle Record(RDG::RenderGraph &graph, RDG::RGHandle source_hdr, const RenderingData &rendering_data,
                         const ScreenSpaceFlareSettings &settings);
};
```

以上只是参数占位，`_debug_view`、反射枚举、类名/接口需符合引擎现有约定。每个功能的具体 Shader CBuffer 由 Agent 提供稳定绑定，但公式由开发者填写。不必在 M1 一次性加入 M3/M4 的全部参数；各 Milestone 按需扩展。

## Baseline

1. **画面基线**：Flare `_enabled=false` 与当前引擎完全一致；Bloom 开关、TAA/FSR/DLSS、DoF、曝光均不回归。
2. **测试图**：单点高亮、双点对称、不同色温亮点、细长条纹、画面边缘亮点、用户示例“亮点 + 地面反射”，并额外测白屏、黑屏、全局均匀 HDR。
3. **资源基线**：确认 RenderGraph Pass、资源尺寸/格式、可视化 Debug、内存/耗时统计可用；没有就记为 Blocker，不盲猜。
4. **手工验证**：建立截图命名规范 `flare_mX_case_*.png`，保持相机位置、曝光、后处理设置一致。

## Target Outcome

- 正确生成有层次的 Ghost、弧形 Warped Halo、独立可控的色散、定向 Streak；可选光圈形状 Blur。
- Editor 能分别观看 Prefilter、Features（Ghost/Warped）、Streak、Bokeh、Final（允许单一调试输出替换正常 pass 输出；不要求每项单独增加 RT）。
- 资源的分辨率/格式、输入来源、曝光域明确，启动/关闭/调整分辨率稳定；无 NaN、RT 脏读、边界复制或明显跳变。
- Agent 最终交付 **完全接通但算法仍由开发者拥有** 的可维护后处理 Feature。

## Relevant Files

实际代码入口：
- `Engine/Inc/Render/Features/PostprocessStack.h`
- `Engine/Src/Render/Features/PostprocessStack.cpp`
- `Engine/Inc/Render/Features/BloomPass.h`
- `Engine/Src/Render/Features/BloomPass.cpp`
- `Engine/Inc/Render/Features/ToneMappingPass.h`
- `Engine/Src/Render/Features/ToneMappingPass.cpp`
- `Engine/Inc/Render/PostprocessSettings.h`
- `Engine/Src/Render/PostprocessSettings.cpp`
- `Engine/Res/Shaders/hlsl/PostProcess/bloom.hlsl` / `bloom.alasset`
- `Engine/Res/Shaders/hlsl/PostProcess/tone_mapping.hlsl` / `tone_mapping.alasset`
- `Doc/architecture/rendering.md`

建议新增（仅示意；按项目注册/目录规范落地）：
- `Engine/Inc/Render/Features/ScreenSpaceFlarePass.h`
- `Engine/Src/Render/Features/ScreenSpaceFlarePass.cpp`
- `Engine/Res/Shaders/hlsl/PostProcess/screen_space_flare.hlsl`
- `Engine/Res/Shaders/hlsl/PostProcess/screen_space_flare.alasset`

研究参考：
- Unity HDRP 17.4 官方说明：<https://docs.unity.cn/Packages/com.unity.render-pipelines.high-definition@17.4/manual/shared/lens-flare/Override-Screen-Space-Lens-Flare.html>
- John Chapman, *Screen Space Lens Flare*：<https://john-chapman.github.io/2017/11/05/pseudo-lens-flare.html>
- Unity Graphics public repository（只参考设计，禁止 Agent 直接移植 Shader 算法）：<https://github.com/Unity-Technologies/Graphics>
- Unreal 4.27 image-based lens flare（主要参考形状参数，非必要依赖）：<https://dev.epicgames.com/documentation/en-us/unreal-engine/lens-flare?application_version=4.27>

## Milestones

| Milestone | 执行者 / 交付 | 必须验收的结果 | 详细文件 |
|---|---|---|---|
| M1 — Pipeline Scaffold | Agent：设置、RG、Shader 空桩、资源和调试入口 | 禁用零影响；开启黑 Flare 零影响；中间纹理可捕获；可编译 | [m1-framework.md](m1-framework.md) |
| M2 — Ghost / Warped / Chromatic | 开发者：Prefilter、Features PS；Agent：排除绑定问题 | 单点/多点 Ghost、Halo 与色散正确 | [m2-features.md](m2-features.md) |
| M3 — Streak | Agent：独立可选多级链；开发者：定向滤波 PS | 水平/斜向、多尺度长度和亮度正确 | [m3-streak.md](m3-streak.md) |
| M4 — Bokeh / Quality Closure | Agent：Blur 链、调试/回归；开发者：光圈卷积 PS 与视觉验收 | Ghost 光圈轮廓可控、画质/稳定性通过 | [m4-bokeh-validation.md](m4-bokeh-validation.md) |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Known Follow-ups / Outcomes

**唯一动态状态源：**[progress.md](progress.md)。当前 M1 / NOT STARTED。所有 Agent 在每次变更后更新那里，不要把阶段状态复制到所有文件导致冲突。

### 全局执行规则（强制）

1. 每次只读 `README.md` + `progress.md` + `Current Milestone` 对应的 `mX-*.md`。确需回看上阶段时，只读取验收摘要；不批量加载全部详细文件。
2. **Shader ownership fence：** 可新增编译通过的空桩，不能书写 / 改动任何 UV 变换、阈值、色散、滤波核、卷积权重、光圈形状或 HDR Composite 数学算法。例外仅为黑色输出和原输入直通这种不改变画质的测试代码。用户实现后标注 `// USER_ALGORITHM_OWNED: do not edit by agent`；Agent 不可覆盖该区域。
3. 不为“通过验证”自动用临时近似 PS 填补 TODO，也不得把某一阶段的验证降级为“编译通过”。M2/M3/M4 的算法视觉验收必须由开发者完成。
4. 减少无关改动、避免可有可无的配置层/泛型接口。优先复用现有 `Ref<Material>`、`RenderGraph`、`ASTRUCT`、`APROPERTY`、`PostprocessStack` 结构。
5. C++/HLSL：变量 lower_snake_case，类成员 `_lower_snake_case`，函数与类 UpperCamelCase，常量以 `k` 开头的驼峰（例 `kGhostCount`）；静态变量按用户约定以 `s` 开头；尽量在 160 列内排版。
6. 每个阶段交付：修改文件清单、编译结果、RG 事件截图或数据、参数验证、缺陷与剩余项；标记 `WAITING_FOR_SHADER` 或 `WAITING_FOR_USER_ACCEPTANCE` 时不得自作主张推进。
7. 用户若在某个 Milestone 自己改 Shader，Agent 必须将其视为不可覆盖的基线，不得清理、重排、格式化算法代码。

## Resume Protocol

Agent 恢复任务时：打开 `README.md` → `progress.md` → 当前 `mX-*.md` → `git status` / `git diff` → 检查 `USER_ALGORITHM_OWNED` 区域与最近提交 → 执行该阶段唯一的 Next Step → 更新 `progress.md`。上阶段未标记 `ACCEPTED` 时，不进入下一阶段。
