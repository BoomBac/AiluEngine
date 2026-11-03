# M6 — Sampler / Filter / Addressing / Comparison

> 状态：PASSED | 前置门禁：M5 PASSED | 当前文件只供 M6 执行 | 2026-11-01 验收，证据见progress.md；M7未启动

## Purpose

把采样器从 Texture 物理资源拆开，设计完整通用 SamplerDesc、SamplerCache 和 Handle，而不破坏现有 Texture/Material 默认采样表现。

## Scope

- 统一 `EFilter`、`EMipmapFilter`、`EAddressMode`、`ECompareFunc`、`ESamplerReduction`、`SamplerDesc`；显式 compare enable。
- Device/Cache 创建标准化 sampler 并映射到 D3D12。
- Material/TextureSamplingSettings 仅保留持有/覆写的业务行为。
- 保留现有静态采样器与 GPU descriptor heap，验证容量与生命周期。

## Non-goals

不在此阶段重构 Shader Binding Layout、不重建 bindless index allocation、不修改 shader 默认采样规则、不移除旧 Texture Asset。

## Architecture Constraints

- Resource 与 Sampler 不属于同一描述符对象。
- Shader 无法表达的 Filter/Comparison 组合必须拒绝或受 Caps 控制；DX12 Border Color 规则显式。
- Canonical SamplerDesc 不含 NaN/未初始化 padding；输入合法性校验先于缓存查找。
- 不允许缓存 heap 原始 index 在 GPU 未完成时被重用。

## Baseline

`Render/Texture.h` 中 `SamplerDesc` 及 `TextureSamplingSettings` 共存；`DescriptorManager.cpp::GetSamplerIndex` 将 `_filter` 转 native，固定 `ComparisonFunc=ALWAYS`。详细模型见 `contracts/sampler-contract.md`。

## Target Outcome

独立通用 Sampler 类型，字段完整且可规范化；`GetOrCreateSampler` 返回 opaque handle；普通/比较采样正确；原材质纹理与 Shadow/PCF 效果保持；旧接口桥接无破坏。

## Relevant Files

`Engine/Inc/Render/{Texture.h,Material.h,Shader.h,GraphicsContext.h}`；`Engine/Src/Render/Material.cpp`；`Engine/Inc/RHI/DX12/{DescriptorManager.h,D3DStaticSamplers.h}`、`Engine/Src/RHI/DX12/DescriptorManager.cpp`、`contracts/sampler-contract.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M6**；M5 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T6.1 采样器实际用例与契约对齐
1. 扫描 `GetSamplerIndex`、`SetSamplerOverride`、材质和 Shader 使用；建立 Point、Bilinear、Trilinear、Aniso、Clamp、Border、PCF 场景列表。
2. 冻结 min/mag/mip 独立枚举，比较模式和 ReductionMode 的支持/不支持语义。
3. 选定合法默认值与规范化规则，保留旧 `EFilterMode`→新结构的确定性转换。

### T6.2 独立 Sampler 及缓存
1. 将真实类型置于 `RHI/Types/Sampler.h`；相关 `ECompareFunc` 的定义位置只留一个 canonical owner。旧 `Render::SamplerDesc` 可 typedef/Adapter。
2. 建 `NormalizeSamplerDesc`、`ValidateSamplerDesc`、`Hash/Equal`，Float clamp/NaN/负零与 max anisotropy caps 明确。
3. `SamplerHandle` + Device sampler cache。底层现有 2048 容量需保留稳定行为；满时显式报错。

### T6.3 Native 后端映射
1. 修改 `D3DDescriptorMgr::GetSamplerIndex` 映射独立 min/mag/mip、Comparison、Anisotropy 与 Border。
2. `D3DStaticSamplers` 按同一算法转换，验证 Root signature 的静态 sampler 与动态 shader-visible heap 行为。
3. 旧纹理默认值不改变颜色采样结果；`Material` 仍可按属性覆盖采样器。

### T6.4 回归及退役
1. 增加 Shadow Compare（Less/Greater/ReverseZ）、PBR BaseColor、天空、LUT、UI Pixel Point 场景。
2. 保存跟旧 SamplerDesc 的兼容性记录，并标记 M10 要移除的裸 index API。

## Tests / Validation

| ID | 验证 | 预期 |
|---|---|---|
| SMP-01 | min/mag/mip 点/线性全部组合 | 与 DX12 native sampler 一致 |
| SMP-02 | MaxAnisotropy 1/4/16 | 合法范围/Clamp 决策一致 |
| SMP-03 | 比较采样 Less/LessEqual/Greater | Shadow/ReverseZ 测试结果正确 |
| SMP-04 | Border/Wrap/Mirror/MirrorOnce | 未支持值拒绝，合法值映射准确 |
| SMP-05 | MipLODBias / MinLOD / MaxLOD | 数学边界及 NaN 拒绝稳定 |
| SMP-06 | Static vs Dynamic Sampler | Compare/Wrap/Filter 行为一致 |
| SMP-07 | 强制缓存 Hash 冲突和 equal | 不混淆不同 sampler |
| SMP-08 | 缓存容量 2048 和 in-flight | 不覆盖仍在使用的 Descriptor |
| SMP-09 | Material/Texture 的旧采样设置 | 原效果 A/B 不回归 |
| SMP-10 | DX12 Debug layer / Descriptor dump | native `ComparisonFunc` 不被强制 ALWAYS |

## Acceptance Criteria

- [x] SMP-01~10适用用例通过；None mip明确拒绝、Min/Max受Caps控制，static/dynamic Border支持集明确。
- [x] RHI SamplerDesc为native/cache单一真值，旧authoring DTO作薄适配；旧材质序列化回归成功。
- [x] `Texture.h` 的旧定义不再是底层 Native sampler 的唯一来源，固定static palette保留原序列化ABI。

## Progress

执行者在 `progress.md` 记录 T6.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

若 Shadow PCF 原系统没有比较采样，应保留默认 non-comparison 并只对新使用者采用 compare sampler；不以行为改变冒充兼容。

## Surprises & Discoveries

真实 D3D12 过滤和 Static Sampler 的支持边界可能有不一致；记录并按支持集裁剪。

## Known Follow-ups

M10 将绑定系统从 sampler index 迁移到 View/Sampler binding，M6 不提前完成。

## Outcomes

M6 PASSED：32ad7fd9实现通用类型、完整校验/规范化/Hash/Equal、owner handle和2048不可变cache；25fefea7保留固定static原生ABI并关闭实际黄金图回归。纯类型206项、native Debug/GBV各283项/119GPU查询、旧资产/采样、8项功能、16轮严格M0黄金图、真实RenderThread的12帧DXR/Compute及恢复通过；13项性能FAIL按D036延期。完整证据链、范围限制与回退策略见progress.md，未进入M7。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T6.x。所有 Acceptance Criteria 满足后将 M6 标记 PASSED，才允许进入 M7。
