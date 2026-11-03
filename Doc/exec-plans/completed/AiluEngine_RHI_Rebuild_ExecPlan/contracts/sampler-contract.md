# Contract C — SamplerDesc（M6）

> M15 contract review / 2026-11-03 (D107): 当前源码归属与兼容边界见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；旧阶段的验收数字/失败保留，本次动态验收以progress和ValidationReport为准。

## Purpose / Baseline

从 `Render/Texture.h` 抽出独立 Sampler 通用契约。当前 `Render::SamplerDesc` 仅有 `_filter` (Point/Bilinear/Trilinear/Anisotropic)、Wrap、Anisotropy、MipBias、LOD、BorderColor；`DescriptorManager.cpp::GetSamplerIndex` 固定 native `ComparisonFunc = ALWAYS` 并缓存 DX12 GPU heap 索引。`Material` 的贴图级 SamplingSettings 保留业务意义。

## Target Outcome

| 参数 | 规范 | 默认建议 |
|---|---|---|
| `min_filter`, `mag_filter` | Point / Linear 独立 | Linear/Linear |
| `mip_filter` | None/Point/Linear（需要判定 None 的 DX12 表达） | Linear |
| `address_u/v/w` | Repeat / Mirror / Clamp / Border / MirrorOnce（后端能力） | Repeat |
| `max_anisotropy` | 0/1 表示关闭？**冻结为** 1=关闭，2..caps.max 为启用；与 Filter 语义校验 | 1 |
| `compare_enabled`, `compare_func` | 显式 comparison sampler，非 CompareAlways 冒充 | false/Always |
| `reduction_mode` | Standard / Min / Max（可选 capability gated） | Standard |
| `mip_lod_bias`, `min_lod`, `max_lod` | float 规范化 NaN/-0/Inf、区间校验 | 0/0/FLT_MAX |
| `border_color` | 公共 RGBA float，DX12/其它后端对可表示集合做严格 capability 检查 | 透明黑 |

`SamplerHandle` 是稳定身份，由 Device/SamplerCache 创建，内部可以继续用固定 Heap Index；Material 不应把裸 DX12 Descriptor Index 认作 Sampler 对象本身。保留旧 `GetSamplerIndex` Adapter 直到 M10。

## 必须先做的设计选择

1. 明确比较采样与 filtering 组合的原生 D3D12_FILTER 映射；带 MINIMUM/MAXIMUM 的 filter 如不支持必须 reject。
2. 先枚举项目所有采样器场景：普通 Color、点采样 LUT、Shadow PCF、阴影深度采样、Clamp Border、各向异性、静态采样器。
3. 冻结 `NormalizeSamplerDesc`：合法的 `-0` 归零；NaN 绝不进 Cache；如果硬件上限低于用户请求，区分“拒绝”和“显式 clamp 策略”，避免 key 和 native 创建分叉。
4. Cache key 必须 **Normalize 后** 创建；相等与哈希精确一致；不同 Compare/Reduction/Border 必须不同 Key；达到现有 `kSamplerCapacity` 时明确失败而不是覆盖仍在用 Descriptor。
5. Bindless 资源保留 Shader 约定/索引的兼容迁移，不能改变默认 texture sampling 输出。

## Validation / Acceptance Criteria

SMP-01 point/linear mip 组合；SMP-02 anisotropy 1/4/16；SMP-03 Shadow comparison less/greater；SMP-04 BorderColor 合法/非法映射；SMP-05 lod_bias/min/max；SMP-06 静态与动态 sampler 行为一致；SMP-07 Hash 冲突/Cache 命中；SMP-08 2048 容量边界和 GPU in-flight；SMP-09 Material 旧设置视觉对比；SMP-10 DX12 native descriptor 检查。

## M6 冻结实现选择（32ad7fd9 + 25fefea7）

- `RHI::SamplerDesc`是native/cache真值；旧反射`Render::SamplerDesc`保留资产字段布局，由`Render/LegacySampler.h`确定性适配。
- 原输入先Validate，再Normalize及cache lookup；NaN/Inf、非法enum、反序LOD、超caps、comparison+min/max均拒绝。仅旧适配器保留历史finite/clamp政策。
- mip `None`无无损D3D12表达，本阶段明确不支持；需要禁用mip选择时使用显式LOD区间。anisotropy 1禁用，2..16要求linear min/mag/mip。
- `NormalizeSamplerDesc`消除负零、非比较时的compare func和未使用的border；Hash/Equal逐字段，不含padding或指针。
- DX12动态border分量为[0,1]；静态仅透明黑/不透明黑/不透明白。FL12_0保证Min/Max，FL11_1可选支持保守报告为不支持。
- `D3DDescriptorMgr`直接拥有`D3DSamplerCache`；条目不可变且常驻，2048满时只允许已有命中，禁止驱逐/覆盖。关闭沿用GPU idle屏障。
- `SamplerHandle`包含cache owner身份，默认/外来handle不能resolve；它不序列化，context销毁后失效。裸index及handle→index桥接保留到M10。
- 静态s0..s7共用同一映射，保留s2透明黑/s5白/s6 Less-PCF黑/s7 aniso16；普通Texture/Material默认不启用comparison。
- 固定8项palette还保留历史inactive native字段，使serialized root-signature ABI逐字节不变；不改变通用描述规范化或一般static/dynamic转换。
- 数值验收覆盖PCF/ReverseZ比较、映射和定点aniso采样，不冒充完整阴影场景或斜向各向异性画质验收。实际阶段状态与证据以progress.md为准。

## Scope / Non-goals / Relevant Files / Resume Protocol

`Render/Texture.h`、`Render/Material.h`、`Shader.h`、`RHI/DX12/{DescriptorManager.h,DescriptorManager.cpp,D3DStaticSamplers.h}`。不在此阶段重构所有 Shader Binding，M10 承接。M6 只读当前文件 + `progress.md`，验收不通过不要继续 M7。
