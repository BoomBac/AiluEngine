# M2 — Prefilter, Ghost, Warped Halo, Chromatic Aberration（开发者算法阶段）

> 执行边界：**本文件的公式、伪代码与调试步骤是给开发者自行编写 HLSL 的学习材料，绝对不是 Agent 的 Shader 实现任务。** Agent 只负责 M1 已有接口的编译接线、资源格式和参数绑定修复。M1 未验收不得开始。

## Purpose
在已接通的 `FlarePrefilter`、`FlareFeatures`、`FlareComposite` 上实现核心视觉特性，解释其数学来源、逆向采样、缩放、极坐标变换与色散机制。

## Scope
- 开发者填 `FlarePrefilterPS`、`FlareFeaturesPS`、`FlareCompositePS` 算法；
- Ghost 多元素独立 scale/weight/tint，Regular 与 Reversed；
- Warped Halo（极坐标变换）与可选 Ring Window；
- 先做 RGB 色散，再尝试多采样 Spectrum LUT；
- 可选轻度源图低通，但本阶段不引入专门的光圈模糊；
- Debug mode 可逐项观察变化，不能只看综合合成。

## Non-goals / Architecture Constraints
- 不实现光学双反射 Ray Tracing；不使用 CPU 光源检测；不依赖最终 BloomColor 再次提取高亮。
- Source 必须是线性 HDR、与现有 Bloom 一致的 pre-exposed 域；计算阈值时转回 scene-linear 相对亮度，筛选结果输出仍保持 pre-exposed 域。
- 全部 Feature 直接对同一个 `FlareSource` 反向采样；**不需要 GPU 在 Pass 内同步整张中间图**，所以 Ghost、Warped 和色散可合成一个 fullscreen PS。
- 不允许线性采样越界后误用 `CLAMP` 值制造硬条纹；角度接缝、屏幕宽高比和滤波半径要分别处理。
- Agent 不改此阶段任何 Shader 算法；从开发者角度写下的 HLSL 伪代码不可直接由 Agent 粘贴。

## Baseline / Target Outcome
输入为用户示例那样的黑底高亮纹理，也可以是真实 HDR Scene；输出包含多个 Ghost、局部弧/环形 Warped、颜色边缘，黑屏无 Flare，亮点被遮挡后对应 Ghost 消失。`_enabled=false` 完全还原原管线。

## Relevant Files
- `screen_space_flare.hlsl`：`FlarePrefilterPS` / `FlareFeaturesPS` / `FlareCompositePS`（开发者写）；
- `ScreenSpaceFlarePass.cpp`：M1 已完成的参数和纹理绑定（Agent 只负责接口问题）；
- `PostprocessSettings.h`：M1 已声明的 settings；
- `progress.md`：验收证据和状态。

## Milestones / Current Milestone
本文件只执行 M2。进入条件：M1 标记 `ACCEPTED`。完成需开发者在此阶段测试后明确 `ACCEPTED`，否则不推进 M3。

## 算法 1：独立 HDR Bright Prefilter

### 为什么需要

当前 AiluEngine Bloom 采用无阈值下采样。这对 Bloom 没问题，但屏幕空间 Ghost 会把整个画面的亮度分布映射到其他位置；大面积低亮区域参与时会产生灰雾、背景残影。Flare 应另设 Soft Threshold，和 Bloom 保持独立。

设像素颜色 `L_p` 为输入 **pre-exposed HDR RGB**，该帧预曝光系数 `P>0`，其 scene-linear 亮度：

\[
L_s = L_p/P,\qquad Y=0.2126L_{s,r}+0.7152L_{s,g}+0.0722L_{s,b}.
\]

此 `Y` 是线性 RGB 相对亮度，不保证是绝对 cd/m²。阈值 `T` 定义在与场景线性颜色一致的标定域；若将来引擎规范了物理光度单位，再独立完成单位映射。

简单软过渡权重：

\[
w(Y) = \operatorname{smoothstep}(T-K, T+K, Y),\quad K>0, \qquad L_{flare,p}=\max(L_p,0)\,w(Y).
\]

为了允许 `K=0`，可分支采用硬阈值或以很小 epsilon 替代。`T`、`K` 不要直接在不同 P 的 pre-exposed RGB 上比较；否则曝光变化会改动哪些像素有资格产生 Flare。

关键区别：这里 **筛选在 scene-linear 域，输出保持 pre-exposed 域**。后续 Feature/Bokeh/合成都使用 pre-exposed 值，Tonemapping 统一除去 P 并应用当前显示曝光。

**实现顺序（开发者）：**
1. 不做阈值，直接 Copy HDR -> 缩放；验证 Debug Source 与原 scene 在数值域一致。
2. 加线性 RGB 亮度计算；启用 `T/K`。先用固定曝光相机调好参数。
3. 启用自动曝光；检测亮点资格是否稳定、Flare 亮度是否随物理曝光自然变化。
4. 对 HDR 负数、NaN、Inf、非常高亮输入做有限值保护，别让一次坏采样污染整屏。
5. Source 的 Downsample 使用抗混叠低通，至少在 1/2、1/4 分辨率与奇数尺寸下不丢单点。

**容易误会：**`FlarePrefilter` 是算法（阈值与缩放），不是 Agent 可实现的“资源复制”，因此 M1 只能给空桩。

## 算法 2：Ghost = 输出坐标的逆向 Remapping

### 几何原理

令原始高亮图像中某点为 `p`，屏幕中心 `c=(0.5,0.5)`，某一 Ghost 采用缩放参数 `s`，正向关系：

\[
q=c+s(p-c).
\]

`q` 是该 Ghost 在**输出纹理**中的位置。`s=-1` 代表绕画面中心 180° 翻转，`|s|<1` 靠近中心且缩小，`|s|>1` 离中心更远并放大。正的 `s` 在光源同侧，负的在对侧。

**Full-screen Fragment Shader 必须反过来求 `p`：**

\[
\boxed{p=c+\frac{q-c}{s}}\qquad s\neq0.
\]

于是对每个输出像素 `q`，先按各 Ghost 的 `s_i` 计算 `p_i`，再分别读取同一张亮度纹理并累加：

\[
F_G(q)=\sum_{i=0}^{N-1} a_i\,t_i\odot L_{flare,p}\left(c+\frac{q-c}{s_i}\right) \, m_i(q).
\]

`a_i` 是强度、`t_i` 是 RGB Tint、`m_i` 是有效 UV / 边缘淡出权重。Color / scale / alpha **每个 Ghost 可独立设置**。当前并不需要每个 Ghost 一个独立 Pass，更不需要先寻找高亮点。

### 数值例子与测试

原点 `p=(0.2,0.25)`，`s=-1`，输出峰值应出现在 `q=(0.8,0.75)`。若 `s=-0.5`，`q=(0.65,0.625)`。可先只开单个 Ghost，避免多重叠加掩盖方向错误。

示意性的开发者伪代码（**仅供理解，Agent 不许落地**）：

```hlsl
float3 GenerateGhosts(float2 uv)
{
    const float2 kCenter = float2(0.5, 0.5);
    float3 sum = 0.0;
    for (int i = 0; i < kGhostCount; ++i)
    {
        float scale = _ghost_scales[i];
        float2 sample_uv = kCenter + (uv - kCenter) / scale;
        // TODO(user): valid-region mask, edge fade, chromatic samples, tint, intensity
        sum += /* TODO(user): sample source */ 0.0;
    }
    return sum;
}
```

### 关于边缘权重

GPU 的 `LinearClamp` 越界读取会重复最外缘像素；如果源图边缘有高亮，Ghost 会出现无尽条纹。先显式判断 `p∈[0,1]^2`，再按源 UV 到最近边界的距离做 fade。**边缘淡出应该基于 sample_uv（原高亮源位置），而不是输出 q 距中心的距离**，否则可能在错误位置突变。对超出范围的 UV 直接贡献 0；不要使用 `frac` 简单包裹，避免高亮纹理周期重复。

### 分辨率与宽高比

均匀的 `s` 缩放直接在 UV 空间插值即可保持 Ghost 为原图同比缩放（其输出物理宽高比继承原图）。只有计算径向距离、环形窗口、色散方向和以像素为单位的半径时，才需要把 UV 转成像素空间或长宽比修正的中心坐标。

例如 `d_px = (uv-c)*float2(width,height)`，距离为 `length(d_px)`；可将像素量再除以 `height` 获得长宽比正确的归一化距离。避免把原来的 `r=length(uv-c)` 误当真正圆形距离。

### 独立的 Ghost 尺寸与“质感”

直接重映射只会把原输入亮点的**形状**复制/缩放。若输入是方形的灯箱，Ghost 也可能是一个模糊方形。M2 不要为了掩盖这一点塞大量 Gaussian tap；此问题留 M4 的 Bokeh Blur 处理。M2 重点是位置、强度、Tint、色散与边缘稳定。

## 算法 3：Chromatic Aberration（放在 Ghost 内采样）

### 简版 RGB 三通道

给定 Ghost 的源采样 `p`，计算其相对于光学中心的像素方向 `n`。如果希望色差在**输出像素**尺度约为 `δq`，输入域采样偏移要转换为 `δp≈δq/|s|`；最简单的是直接用输入纹理 texel 单位的 offset 控制色散，再对每个 Ghost 做独立调节。

\[
R=L_r(p+\delta),\qquad G=L_g(p),\qquad B=L_b(p-\delta).
\]

`δ` 应在正确的分辨率下以归一化 UV 存储，方向可沿 `p-c` 或 `q-c` 的径向向量（两者在负 `s` 时相反，视觉要求先约定）。不要误把 `(1/width,1/height)` 做各向同性 UV 向量归一化，否则不同宽高比色差长度不一致。

**注意：色散是空间错位，不应无缘无故增加 RGB 能量。** 若 LUT 采 5–9 次，多波长/颜色权重要做适当归一化。`Spectral LUT` 属于电影化艺术近似，不表示真正模拟色散介质折射率。

### 优先顺序

- 第一步只用 RGB 三采样，debug 中查看红蓝分离方向、中心附近是否趋近零；
- 第二步支持每个 Ghost 不同 color/intensity/radius；
- 画质确有必要时才追加 `Spectral LUT`。不要第一阶段就引入复杂重映射导致定位困难。

## 算法 4：Warped Halo = 极坐标图像映射

Unity HDRP 的 Warped Flare 是极坐标变换的一类；John Chapman 的 Halo 则使用**定长径向采样位移 + 环形权重**。两者都从 HDR 高亮纹理采样，但**不是同一个公式**，应明确选择。

### 版本 A（本阶段优先）：Polar Warped Image

令输出中心 `c`，将输出点坐标变成宽高比正确的空间：

\[
d(q) = ((q_x-c_x)\,W/H,\ q_y-c_y), \quad r=\|d\|,\quad \theta=\operatorname{atan2}(d_y,d_x).
\]

构建输入高亮纹理的采样位置：

\[
u_{sample}=\frac{\theta+\pi}{2\pi},\qquad v_{sample}=1-\frac{r}{R_{max}},\quad p=(u_{sample},v_{sample}).
\]

最后：`F_W(q)=a_w * L_flare(p) * Window(r,θ)`。`Window` 是可选的径向淡出/环带权重，不是生成 Warped 的必要条件。

**为什么会出现弧线？** 因为固定的 `v_sample` 对应输出空间中的固定半径，固定的 `u_sample` 对应角度。源图上一段亮纹被展开为一个半径范围内的弧；单个无限小的亮点更可能只产生一小段弧或斑点，**不会凭空变成完整、均匀的圆环**。要得到完整 Halo，要么源亮度沿角度有分布，要么人为增加角度方向的扩展/模糊或使用版本 B / 解析式 Halo。

**角度接缝**：`atan2` 在 `-π/π` 存在缝；UV 从 1 跳到 0，非周期性的真实场景高亮纹理不能直接 `WRAP`，否则两条源图边缘硬拼接。起步可在接缝附近淡出，或旋转 seam 到低亮区域；不要直接 `frac` 造成额外残像。

**采样导数 / 抗锯齿**：极坐标映射在中心附近导数迅速增大；太靠近 `r=0` 时可衰减，使用较低分辨率输入或手工计算 LOD，检查细弧锯齿；不能默认 `SampleLevel(...,0)` 永远足够。

### 版本 B（可选）：John Chapman Halo Warp

在当前图像 UV 方向上构造朝向中心的径向单位向量，移动固定的长度采样 `L(p=q + d*r_hat)`，再用 `Window(r)` 约束其出现在目标半径带。原文还包含源图镜像与边缘权重。这个方法更容易产生集中在某一环带的 halo，但结果仍然依赖画面亮源分布；它不是显式画圆。

**两种算法都可以提供选项用于 A/B，但第一版不需要同时实现。** 对于你希望接近 HDRP 的路线优先选 A。

## 算法 5：HDR 合成与预曝光

预期输出在 `FlareCompositePS` 中按 HDR 线性域合成：

\[
C_{out,p}=C_{bloom,p} + I_F(F_G+F_W),
\]

其中颜色与 Flare 都是 **同一个 pre-exposed HDR 域**；在 ToneMapping 内再统一乘 `display_exposure / P`。Debug modes 应可直接显示单独的 Flare，便于检查，不能在 PS 中提前 `saturate` / `pow(1/2.2)` / ACES。alpha 按现有后处理纹理契约输出。

如果 HDR 的某些值已是 pre-exposed 且会在 ToneMapping 中除以 P，那么 **不要在 Flare 输出里额外除/乘一次 P**。这与“阈值要在 scene-linear 域比较”不矛盾：一个决定哪些像素参与，另一个决定输出值的颜色域。

## Progress / Developer work order

- [ ] Debug Source，验证 Prefilter 的输入、尺寸、能量、P 的正确性。
- [ ] Threshold on/off 与软过渡，单点/大片高亮的参与范围稳定。
- [ ] 一个 `s=-1` Ghost，用数学位置验算；再加 3–5 个 Ghost。
- [ ] 独立 Tint/Weight/Edge fade，关闭色散验证几何正确。
- [ ] RGB Chromatic，检查不同分辨率、中心/边缘。
- [ ] Polar Warped（只启用 Warped），再添加环带淡出与边界处理。
- [ ] Ghost + Warped 组合、HDR Composite；对照 Bloom on/off。

## Decision Log / Surprises & Discoveries
开发者记录选用的 Warped A/B、色散方向、Brightness Threshold 默认值、实际曝光 P 来源；发现非数学性绑定问题由 Agent 排除，不随意更改 Shader。

## Validation — 独立 Acceptance Criteria

1. **数学定位**：输入 `p=(0.2,0.25)`，Scale=-1 的 Ghost 峰值约在 `q=(0.8,0.75)`；正负比例与数量表现与公式一致。
2. **边缘**：亮点贴近边界时不产生重复整条边、UV wrap 或随机闪烁；W/H 非 1 时圆形径向效果不变椭圆。
3. **图像结构**：双亮点能各自产生 Ghost；用户“亮点 + 地面反射”测试图中地面亮区不会被错误抹除（除非用户阈值设置将其过滤）。
4. **曝光**：固定摄像机物理亮度时，曝光适配过程不应导致亮源在阈值上来回出现/消失；暗场无灰雾。
5. **DEBUG**：独立 Ghost、Warped、Chromatic 的结果可观察；不依赖 Composite 的 Tonemapping 暗中修正错误数值。
6. **Owner**：由开发者本人提交 PS 代码并完成截图判定；Agent 只能检查绑定、构建和 RG；开发者明确标记 `ACCEPTED`。

## Known Follow-ups
- Ghost 的可见形状仍可能像源物体副本；M4 才通过 Aperture/Bokeh 卷积进一步改善。
- 大范围拉丝/衍射不属于 Features，本阶段不实现；M3 单独做 Streak。

## Outcomes / Resume Protocol
待执行。打开 `README`、`progress` 和本文件；若 M1 尚未 `ACCEPTED` 则停止。算法问题请反馈给开发者，不擅改其公式。
