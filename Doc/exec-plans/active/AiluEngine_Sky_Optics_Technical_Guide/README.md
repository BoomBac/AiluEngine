# AiluEngine 天空、大气与镜头光学效果：实现原理与分阶段技术指南

> 版本：2026-10-21 | 性质：**源码审查 + 算法设计文档，不是已经实施的补丁**  
> 审查对象：[BoomBac/AiluEngine](https://github.com/BoomBac/AiluEngine)，`master` 分支，搜索结果对应提交 `50f49cc8fe0d6b128c23d86b602b3820274f4831`。实现前需重新确认工作树与文档基线的一致性。  
> 目标读者：自行编写 DX12/C++/HLSL 与 RenderGraph 的引擎开发者。代码块均为参考伪代码/片段；除非明确标注为“当前源码”，不应视作完整可编译补丁。

## Purpose

在保留 AiluEngine 现有 Transmittance、Multi-Scattering、Sky-View LUT、Procedural Sky、IBL/SH、RenderGraph、Bloom、物理相机/曝光、体积雾与云的前提下，分层实现：**正确的太阳圆盘、大气前向散射光晕、带遮挡的相机镜头光斑、可控 Bloom/Starburst、可选 Sun Shafts 和云透射耦合**。重点是：不要用全局加雾或整体提亮天空模拟光学镜头效果。

## Scope

- M1：现有天空/散射的数值、角度、方向、LUT 参数与 HDR 契约修正。
- M2：太阳圆盘 / 大气 Aureole 与环境 Cubemap 职责解耦。
- M3：屏幕空间太阳可见性 / 镜头 Ghost / Halo / 镜头遮挡时域滤波。
- M4：Bloom 高亮阈值、Soft Knee、Starburst，复用现有 Bloom Mip 链。
- M5：云太阳透射率、屏幕空间 Sun Shafts、与现有 Froxel Volumetric Fog 的职责划分。

## Non-goals

- 本轮不重写整套物理大气为 UE 的完整 SkyAtmosphere，也不强制实现 Aerial Perspective LUT / 地外视角。
- 不构建真实光学镜片曲率、逐镜片折射追踪、波动光学 FFT PSF 等摄影级模拟；优先可控且低成本的 screen-space/data-driven 近似。
- 不改动无关 RHI、RenderGraph、资源管理或 Material 全局 API。
- 不宣称通过了编译、运行时 GPU 性能、视觉截图对比；本文所述为静态源审查和建议的验收协议。

## Architecture Constraints

1. **分清光学层级**：天空辐亮度 / 太阳圆盘来自 `EnvironmentSystem`；镜头反射/Starburst 来自 `PostprocessStack`；空间光束来自 Volumetric Fog 或可选 Sun Shafts。
2. **颜色域契约**：大气 LUT 与 IBL 保存不带相机预曝光的 scene-linear 值；摄像机 HDR 中间色为 `L_scene * P`（`P=GetPreExposure()`）；Bloom、Flare、DOF 同域运算；ToneMapping 执行 `HDR * E/P`。**不允许多乘/漏乘 P，禁止在天空 Shader 内应用显示 ToneMap/Gamma**。
3. **资源契约**：新增 RenderGraph Pass 所读写资源全部显式申明；`Import` 后由 RG 管理读/写与 Barrier；不要在 callback 中隐式绑定未申报的 SRV/UAV；禁止对同一纹理同时读 SRV 和写 RTV，除非使用支持的固定功能混合路径并正确声明。
4. **相机契约**：屏幕太阳投影使用**无 Jitter 矩阵**；遮挡取复制好的设备深度 `_depth_tex`，其 reversed-Z 及纹理 UV 朝向要先实测。任何镜头历史按 Camera 维度隔离，camera cut/resize/重建时失效。
5. **资产契约**：`APROPERTY`、`ASTRUCT` 新字段必须经 `AiluHeadTool` 生成流程，保留旧资产默认值；不要手工修改 `generated/*.gen.*`。
6. **性能契约**：太阳完全不可见/Camera 未开启后处理时必须有低开销退出路径；只用 GPU 资源传递 1×1 visibility，不做 CPU readback。
7. **验证契约**：按仓库 `AGENTS.md` 的推荐顺序，先小测试，再 `cmake --build --preset build-debug`；图像验证使用 `.agents/skills/ailu-render-frame-validation/SKILL.md`；区分编译、Capture、图像数值、人工视觉验收。
8. 编码风格：变量 `lower_snake_case`，成员 `_lower_snake_case`，静态变量 `s...`，常量 `kCamelCase`，类型/函数 `CamelCase`，新代码通常 ≤160 列；不要全仓库格式化。

## Baseline（静态审查确认）

| 子系统 | 当前事实 | 需要注意 |
|---|---|---|
| `sky_atmosphere.hlsl` | `sunWithBloom()` 混合太阳圆盘与经验性辉光，太阳角度常数为 `0.53°` | 注释称 sunSolidAngle，但用于 `cos` 阈值，应核对直径/半径；当前主方向光有单独 `_angular_radius=0.265°` |
| `atmosphere_common.hlsli` | 大气半径 `6.36/6.46 Mm`，固定观察高度 `200 m`；Mie g=0.8 | 固定高度模型，并有太阳天顶正交基退化风险 |
| `Compute/atmosphere_lut_gen.hlsl` | LUT：256×64、32×32、192×192；Sky-View 单次积分及写出均含 `saturate` | HDR 截断；先量化再改 |
| `Environment.cpp` | LUT 初始化与按需更新、主光角度迟滞、Cubemap/IBL/SH 烘焙、RG 导入 | 主光选取与 `Renderer::PrepareLight` 未统一；Sun 参数应区分 sky-LUT / env rebake / camera-only |
| `bloom.hlsl` / `BloomPass.cpp` | 多级 13-tap Downsample + 9-tap Upsample + Additive Composite；阈值 pass 当前未真正阈值化 | 自身已存在但被注释掉的旧 `Lensflare()`，不要直接恢复耦合 |
| `PostprocessStack.cpp` | Auto Exposure Metering → DOF → Bloom → ToneMapping | 可在 DOF 之后、Bloom 前加入独立 lens pass；Metering 不因 Flare 自反馈 |
| `VolumetricClouds.cpp` | 计算与时域重投影、Cloud Composite，现有云 Alpha 为 `saturate(length(T_rgb))` | 不等价于透射率；未暴露对太阳方向的真实光路积分 |
| `VolumetricFog.cpp` | Froxel、Local Fog、灯光注入、积分、Fog Composite | 已适合真实空间光束；镜头光晕不应修改它 |
| `PostprocessSettings.cpp` | 若没有选中 Global Volume，会关闭 Bloom，ToneMapping 设为 None | 视觉验收必须明确在场景中启用的 Volume 和相机设置 |

## Target Outcome

在同一套日出/正午/日落/建筑遮挡/树叶遮挡/阴云场景下，天空 HDR 不被任意截断，太阳角半径合理，太阳光晕与镜头效果可单独开关；镜头光斑随太阳遮挡连续变化、与曝光/分辨率无明显闪烁；普通物体不因 Bloom 一律发光；Sun Shafts 可在不开强雾时独立表现遮挡轮廓；运行 DX12 RenderGraph 无资源状态报错。要求新功能关闭时可回到相应 Milestone 之前的已记录基线。

## Relevant Files

**天空与环境**：
- `Engine/Res/Shaders/hlsl/{sky_atmosphere.hlsl,atmosphere_common.hlsli,skybox.hlsl,texture_sky.hlsl}`
- `Engine/Res/Shaders/hlsl/Compute/atmosphere_lut_gen.hlsl`
- `Engine/Inc/Render/Environment.h` / `Engine/Src/Render/Environment.cpp`
- `Engine/Inc/Scene/Component.h`、`Engine/Src/Render/Renderer.cpp`（太阳选择/CBuf）
- `Engine/Src/Render/Features/CommonPasses.cpp`（SkyPass / CubeMapGenPass）

**后处理、云/雾与 RG**：
- `Engine/Inc/Render/{RenderingData.h,PostprocessSettings.h,Camera.h}`
- `Engine/Src/Render/Features/{PostprocessStack.cpp,BloomPass.cpp,ToneMappingPass.cpp,AutoExposurePass.cpp,VolumetricClouds.cpp,VolumetricFog.cpp}`
- `Engine/Res/Shaders/hlsl/{PostProcess/bloom.hlsl,PostProcess/tone_mapping.hlsl,Compute/volumetric_cloud.hlsl,volumetric_fog_composite.hlsl}`
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`

## Milestone Overview

| Milestone | 详细文档 | 强制独立验收输出 |
|---|---|---|
| M1 | [m1-atmosphere-hdr.md](m1-atmosphere-hdr.md) | HDR LUT 数值校验、方向/正午/日落截图、Cubemap 输出校验 |
| M2 | [m2-sun-disk-aureole.md](m2-sun-disk-aureole.md) | 圆盘角直径准确、天空/Aureole/IBL 逐项开关验证 |
| M3 | [m3-sun-visibility-lens-flare.md](m3-sun-visibility-lens-flare.md) | 几何遮挡/帧间稳定/多相机/Pre-Exposure/分辨率通过 |
| M4 | [m4-bloom-starburst.md](m4-bloom-starburst.md) | 阈值、Soft Knee、恒定场 HDR 数值、星芒/曝光通过 |
| M5 | [m5-cloud-sun-shafts.md](m5-cloud-sun-shafts.md) | 云遮挡正确、径向光束 mask 正确、Fog 开关独立、GPU 成本合格 |

每个 M 文件同时包含 Purpose / Scope / Non-goals / Architecture Constraints / Baseline / Target Outcome / Relevant Files / 算法推导 / 实施步骤 / Validation / Acceptance Criteria / 回滚与后续。

## Current Milestone

**M1 — 大气数值与 HDR 契约**；当前状态“待实现”。M1 验收失败不能开始 M2；以此类推。

## Progress

详见 [progress.md](progress.md)。已完成：GitHub 源码静态审查与技术方案编写。未完成：源码变更、编译、运行时截图与 GPU 测量。

## Decision Log

- 保留现有三 LUT 结构，只修正数学/工程边界；不以“大气不够物理”为由整套重写。
- 太阳圆盘是世界环境/方向光现象；Camera Flare 是镜头后处理现象；将两者分开。
- 优先做几何太阳可见性，再解决云太阳透射率；不要把云现有 Alpha 当作“物理遮挡证明”。
- Bloom 保留旧模式，并新增阈值化选项，避免破坏老场景。
- 显式区分 **真实 Froxel 光束** 和 **屏幕空间模拟 Sun Shafts**。

## Surprises & Discoveries

1. `sunWithBloom()` 不是实际 Bloom Kernel，而是叠加在天空着色上的经验响应。
2. Sky-View LUT 的积分内部和最终输出使用两处 `saturate`。
3. `bloom.hlsl` 内已有被注释掉的 Shadertoy `Lensflare()` 实验代码。
4. 目前云的 Alpha 用 `length(T_rgb)`，对白色无云时甚至可能超过 1（最终裁到 1），不具透射率物理含义。
5. `Renderer::PrepareLight()` 与 `EnvironmentSystem::Update()` 的主方向光选取策略并不相同。
6. 没有 Global Postprocess Volume 时默认关闭 Bloom、ToneMapping=None。

## Validation

静态代码/架构审查完成；**未执行编译、自动化截图或 GPU 验收**。所有数值和性能阈值在 M 文件中标为建议初值，实际可按目标平台收紧。每 M 的完整验证记录写回 `progress.md`。

## Known Follow-ups

- 大气观察高度参数化与 Aerial Perspective LUT；真实太阳辐亮度/光度学标定；多太阳/多行星系统。
- 真实光学镜片 Ghost PSF、传感器污点/色散、FFT 衍射星芒。
- 真正沿太阳方向做云内透射率积分和分层云阴影，对现有 `CloudMain` 进行较大改造。
- GPU 光斑亮度的实时 ToneMap 校准；引擎 HDR10 / scRGB 显示链验证。

## Outcomes

**设计阶段**：已形成五阶段算法文档和可重复验收路径。**实现阶段**：尚未开始；不得将“设计完成”标记成效果/性能通过。

## Resume Protocol

若中途停止：仅阅读 `README.md`、`progress.md` 和进度所示**当前** `mX-*.md`；读取该阶段的少量实际源码验证文档仍然适用，记录偏差后继续。不预读未来所有阶段。每通过一个阶段，更新 `progress.md` 与 `Doc/architecture/rendering.md` 的长期事实；再进入下一个阶段。

## 参考资料

- Hillaire, *A Scalable and Production Ready Sky and Atmosphere Rendering Technique* (2020): https://onlinelibrary.wiley.com/doi/10.1111/cgf.14050
- GPU Gems 3, Chapter 13, *Volumetric Light Scattering as a Post-Process*: https://developer.nvidia.com/gpugems/gpugems3/part-ii-light-and-shadows/chapter-13-volumetric-light-scattering-post-process
- Unity HDRP, Screen Space Lens Flare: https://docs.unity.cn/Packages/com.unity.render-pipelines.high-definition%4017.4/manual/shared/lens-flare/Override-Screen-Space-Lens-Flare.html
- Unity HDRP, data-driven flare and screen-space feature overview: https://github.com/Unity-Technologies/Graphics/blob/master/Packages/com.unity.render-pipelines.high-definition/Documentation~/HDRP-Features.md
