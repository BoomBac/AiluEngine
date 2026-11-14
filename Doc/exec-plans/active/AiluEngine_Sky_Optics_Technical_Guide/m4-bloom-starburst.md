# M4 — Bloom 高亮提取、Soft Knee、Starburst 与曝光稳定性

## Purpose

在现有 13-tap Downsample / Tent Upsample Bloom 上加入可选亮度阈值和 Soft Knee；让强烈的太阳圆盘、高亮反射、Emissive 能产生可控光晕，但**普通亮度画面不再被无差别卷积变亮**。再增加独立的相机星芒效果（Starburst），不污染大气或 IBL。

## Scope

- 亮度提取：Threshold / Soft Knee / 保留 Legacy No-Threshold。
- 明确场景 HDR 中 `Pre-Exposure` 对 Bloom 阈值的影响。
- 下采样高光稳定性（Karis-average 可选，先精确再优化）。
- Starburst 多方向、一维核的近似衍射光芒，独立强度/角度/叶片数。
- 增加 Debug View 与对比回归，保持 RenderGraph handle/Blend load 的正确性。

## Non-goals

不在本轮引入 HDR 原始 Sensor Bloom、镜片 PSF 频域卷积 FFT、物理测量光阑材质；不把 Starburst 当成真实波动光学模拟。

## Architecture Constraints

- `PostprocessStack` 继续先做 Metering 与 DOF，再做 Lens Flare / Bloom / Starburst，最后 ToneMap。
- 保留旧 Bloom 的选项/默认行为，避免旧资产自动从“无阈值”变成“阈值 >0”造成外观变化。
- RenderGraph 每个 Mip 必须明确 Read/Write；Upsample 原有 `_BloomTex` 读 SRV、较细级目标作 RTV load + fixed-function blend，不能默默改成 Read 同一资源的 SRV。
- Bloom/Starburst 的输出必须与输入一样是 `scene-linear * P`，不允许把 ToneMapped SDR 拿回来作为 HDR Blur 源。

## Baseline

`bloom.hlsl` 的 `ThresholdExtract`/`PSMain()` 原样返回 `_SourceTex`；`BloomPass.cpp` 实际从 source 直接 DownSample，不调用 ThresholdExtract。已有 13 tap 高斯近似降采样和 3×3 tent 上采样，Composite `source + bloom * _intensity`。当前 no-threshold 的输入为一张恒定 HDR `C` 时，上采样约保持恒定 `C`，合成理论为 `C*(1+intensity)`。`PostprocessSettings::BloomSettings` 只有 `_enabled/_intensity/_radius`。

## Target Outcome

高亮进入 Bloom，非高亮抑制；Threshold 软过渡无硬环；不同 `P`/摄像机 EV 下在一致 Scene-linear 光度阈值上提取同样的物体；Starburst 不依赖 Bloom 强度开关的偶然状态；改动旧 Bloom 默认值时不破坏现有场景。

## 算法 1：高亮阈值提取

令输入 `C_pre` 为已经预曝光的 RGB HDR，`P=GetPreExposure()`；场景线性颜色为 `C_scene=C_pre/P`。亮度定义（此处假设底层渲染使用 Rec.709/linear sRGB RGB 原色）：

\[
Y=0.2126R+0.7152G+0.0722B.
\]

阈值 `T` 应优先定义在 Scene-linear 域，类似 `T_scene=1.0`，避免因为前后帧 `P` 改变而让同一个发光物体突然通过/不通过 Bright-pass。

最简单阈值掩码：

\[
B(C)= C \max\left(0,\frac{Y-T}{\max(Y,\varepsilon)}\right)
\]

这会在 `Y=T` 处形成非常突兀的导数变化，需要 Soft Knee。

## 算法 2：Soft Knee

令 Knee 的绝对宽度 `K`，阈值附近使用一个二次连续过渡：

\[
q=\mathrm{clamp}(Y-T+K,0,2K), \quad
b_{soft}=\frac{q^2}{4K}, \quad
b=\max(Y-T,b_{soft}), \quad
C_{bright}=C\frac{b}{\max(Y,\varepsilon)}.
\]

`K=0` 时退化为硬阈值；`K>0` 时可平滑地从 `T-K` 开始淡入，到 `T+K` 已进入线性超阈值区域。这里 `Y` 与 `T/K` 必须处于同一种颜色域。

参考 HLSL（`GetPreExposure()` 可通过当前全局绑定获得，关键是阈值在 scene-linear 下判定）：

```hlsl
float3 ExtractBloom(float3 color_pre, float threshold_scene, float knee_fraction)
{
    float pre_exposure = max(GetPreExposure(), 1e-6);
    float threshold_pre = max(threshold_scene, 0.0) * pre_exposure;
    float y_pre = dot(max(color_pre, 0.0.xxx), float3(0.2126, 0.7152, 0.0722));
    float knee_pre = threshold_pre * saturate(knee_fraction);

    if (threshold_pre <= 0.0) return color_pre; // 显式保留旧 NoThreshold 行为
    float soft = clamp(y_pre - threshold_pre + knee_pre, 0.0, 2.0 * knee_pre);
    soft = soft * soft / max(4.0 * knee_pre, 1e-6);
    float contribution = max(y_pre - threshold_pre, soft);
    return color_pre * (contribution / max(y_pre, 1e-6));
}
```

**域转换的原因**：使用 `Y_pre` 与 `T_scene*P` 等价于还原至 scene-linear 做判定再乘 P，效率更高。在自动曝光模式下 GPU 上 `P` 对应上一帧稳定曝光，如果 `GetPreExposure()` 内部使用 GPU EV 纹理，Bright-pass 必须在 RG 中具备对应纹理/CB 依赖，否则 `P` 可能不匹配。

注意：Postprocess 的 `ToneMapping` 用当前 `E/P`，并不代表 Bloom 的物理阈值必须是当前显示曝光值。如果要求摄影风格的“曝光越高、Bloom 越强”，可以新增显式 Exposure-relative 模式，但需独立定义和测试，不应偷偷把 scene-linear 模式改为当前曝光域。

## 算法 3：在现有 Mip 链中的接线

### 简单可靠的第一版

```text
Scene HDR (after M3 flare)
    -> BrightPass Extract (source size or half size)
    -> Downsample Mip chain
    -> Upsample Tent pyramid (loading finer mip via RTV)
    -> Bloom Compose (source + gain*bloom)
    -> optional Starburst Compose
    -> ToneMapping
```

优先在完整/半分辨率的 BrightPass 单独提取，避免复用当前 `bloom.hlsl` 的 `PSMain()` 名字却忘了从 `BloomPass.cpp` Record 第一次运行该 Pass。确认行为后再将 BrightPass 与第一个 13-tap downsample 合并以减少带宽。

`BloomPass::Record()` 内：

1. 创建 `BloomPrefilter` HDR texture（建议半分辨率起步，允许 full-res 对比 Debug）。
2. AddPass read `source`，如果需要 GPU `pre_exposure_ev` 同时显式 read；write `BloomPrefilter`。
3. 第一层 Downsample 读 `prefilter`；之后不变。
4. Upsample 维持当前 fixed-function blend，注意目标原有较细 mip 在 RTV 中被 load，`builder.Read(target, kWriteRTV)` 与 `Write(target)` 的用法应与源码一致。
5. Additive Composite 保留 `C_out=C_source+gain*C_bloom`；以后可以加能量补偿，但不应偷偷改变 Legacy 模式。

### 13-tap 及高光防闪烁

现有下采样 13-tap 是空间积分近似。单个极亮像素可能在低分辨率上形成强烈脉冲；可选增加 Karis Average，把局部 HDR 权重设成 `w=1/(1+luminance)`，抑制 Firefly。但它不是物理正确的能量守恒，且 `luminance` 随预曝光改变；若启用，建议用 **scene-linear** 的 brightness 计算权重，保证 P 的独立性。M4 首轮不强制引入，只有在高亮物/亚像素亮点明显闪烁时再加。

### 现有 `UpSamplePS()` 的注意事项

当前 Shader 的 `Blend: Src,OneMinusSrc`，返回 alpha `0.5`，实现约 50/50 融合。不能无条件改 alpha=1，否则整个 Mip 能量与镜头 Bloom 半径随级数发生变化。若调整 Kernel 权重，使用**恒定 HDR 输入**以及单位脉冲输入测试：前者检查全局增益，后者检查模糊分布和能量泄漏。

## 算法 4：Starburst / Aperture Diffraction 的可控近似

真实光阑衍射来自波动光学（PSF / 傅里叶光瞳）；第一版建议做方向性模糊近似，而不是谎称它等价于真实衍射模拟。

对每个亮部像素 `p`，沿 `M` 条过中心对称的方向执行一维模糊：

\[
S(p)=\sum_{j=0}^{M-1} a_j \sum_{k=-K}^{K} w_k\,B(p + k\Delta\,d_j),
\qquad d_j=(\cos\phi_j,\sin\phi_j), \quad \phi_j=\phi_0+\frac{j\pi}{M}.
\]

- `M=2`：四向星芒；`M=3`：六向星芒；可对应摄影中不同叶片/风格，但**叶片数与星芒数的物理关系不是一一对应设置**。
- `w_k`：以中心最大、向外衰减的权重，例如 `exp(-|k|/sigma)`，归一化使 `sum(w)=1`；若希望更明显长尾，可多尺度采样不同半径。
- `Δ` 以**输出分辨率像素**定义，方向 UV 偏移为 `d_j * k*Δ / output_size`，否则 16:9 下斜向条纹变形。
- `a_j`：方向间强度；Starburst 应是小量添加的光学效应，不应重度改变 Sun Disk 本身的曝光标定。

伪 HLSL：

```hlsl
float3 EvaluateStreak(float2 uv, float2 direction_pixels, float2 inv_output_size)
{
    const int kRadius = 12;
    float3 sum_color = 0.0.xxx;
    float sum_weight = 0.0;
    for (int tap_index = -kRadius; tap_index <= kRadius; ++tap_index)
    {
        float weight = exp(-abs((float)tap_index) * 0.25);
        float2 sample_uv = uv + direction_pixels * ((float)tap_index * 2.0) * inv_output_size;
        sum_color += _BrightTexture.SampleLevel(g_LinearClampSampler, sample_uv, 0).rgb * weight;
        sum_weight += weight;
    }
    return sum_color / max(sum_weight, 1e-6);
}
```

如果直接把归一化的低半径 kernel 叠加在原图上，最终只是方向性模糊；为了得到清晰的“星芒尖”，建议额外取多种 `tap spacing`（如 1/4/16 像素）叠加长程核，或者沿半径以渐变的 `w(r)` 作多级稀疏采样。用有界的 ghost/PSF 能量控制，避免星芒的中心值大于原太阳几倍以上。

### Starburst 的输入与合成

使用**Bright-pass 结果**，而非最终已经包含 Bloom 的场景色，这可以避免背景/天空整体变成条纹。

```text
BrightPass ──┬── Standard Bloom Pyramid ──┐
             └── Directional Starburst ───┤
Scene HDR ─────────────────────────────────┤ HDR Composite ── ToneMap
```

`Starburst` 的 Enable/Intensity 不应导致 Standard Bloom 被强制开启。只要它启用，Bright-pass 即须存在，可拆为共享 helper `BrightPass::Record()`，由 Bloom/Starburst 调用，而不是多个流程重复生成相同资源。若中间按需创建 RenderGraph Pass，请确认 producer 被后续 consumer 显式依赖。

## 算法 5：测试中的图像数值合同

构造 CPU 参考数值和 GPU Debug texture：

| 输入 | 期望输出 |
|---|---|
| 恒定亮度 `Y<T-K` | BrightPass ≈0；Bloom 几乎无亮化 |
| 恒定亮度 `Y>T+K` | BrightPass 按线性超阈值贡献；不产生棋盘式 artifact |
| 单一高亮点，其余为 0 | Bloom 周围扩散平滑；Starburst 方向正确 |
| 同一场景 `P=1` 与 `P=0.1/10` | 解预曝光后 BrightPass 近似一致，最终 ToneMap 近似一致 |
| 原有 Legacy NoThreshold | 恒定色仍有旧版 `1+intensity` 近似增益 |
| 关闭 Bloom 开 Starburst | 星芒仍能产生且不引入标准 Bloom 整体扩散 |
| HDR SceneColor + SDR output | ToneMap 后才进行输出编码，防止 Gamma 重复 |

## 实施步骤

1. 新增 `BloomSettings::_threshold_mode`，默认 Legacy 无阈值；另外 `_threshold`、`_soft_knee` 默认不改变旧行为。
2. 新增独立 BrightPass（避免旧 pass metadata 与真实 C++ pass index 不一致）。
3. CPU 精确参考实现 `ExtractBloom()`，验证 `Y=T±K` 及数值连续性。
4. 将新的 Prefilter 接到 Downsample 输入，保持后半段 Mip 链不改，完成旧模式对比。
5. 实现 Starburst 单方向，再扩展 2/3/4 方向，统一像素与 UV 尺度，使用可选开关。
6. 开启自动曝光、物理相机、TAA/DLSS（可用的情况下）和不同显示输出模式，逐项检查稳定性。

## Validation / Acceptance Criteria

- [ ] Legacy 模式旧效果视觉/数值回归通过；新模式近阈值无不连续明显硬边。
- [ ] BrightPass 在不同 P 下与 Scene-linear 参考接近，ToneMapping 前 HDR 没有多余 gamma。
- [ ] 13-tap mip / Tent Upsample / Fixed Blend 在不同分辨率与不同 MipCount 下不出现资源读写冲突。
- [ ] 单点、恒定色、棋盘高光和太阳圆盘用例通过；Starburst 长度在分辨率切换时遵循期望的像素或视角约定。
- [ ] 镜头光斑在 Bloom 启/停时强度稳定，不出现明显“二次 Bloom 失控”；GPU 成本已测量。
- [ ] `Debug Build + Frame Capture + 数值/人工视觉验收` 通过后进入 M5。

## Decision Log / Surprises & Discoveries

现有 `ThresholdExtract` 只 copy HDR，不能靠名字推断亮度提取；旧 `Lensflare()` 不属于现代分离式光学层。

## Known Follow-ups / Outcomes / Resume Protocol

可继续探索 Karis weighted downsample、Anamorphic Bloom、FFT-based PSF、鬼影统一资产；本轮先确保可控的艺术效果。通过后在 `progress.md` 记录旧/新模式对比并进入 M5。
