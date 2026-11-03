# Contract B — EPixelFormat / FormatInfo / FormatCapabilities（M5）

> M15 contract review / 2026-11-03 (D107): 当前源码归属与兼容边界见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；旧阶段的验收数字/失败保留，本次动态验收尚以progress和ValidationReport为准。

## Purpose

公共格式类型不依赖 Windows 图形 SDK；固定字节布局、View 兼容与设备能力分别表达。M5 源码接缝已实现，阶段验收状态以 `progress.md` 为准。

## Baseline（M5 实施前）

- `Render/AlgFormat.h` 混合 `EALGFormat`、DXGI include 与转换，部分旧枚举静默落入 Unknown。
- `Texture.h` 的 `ETextureFormat`、`ERenderTargetFormat` 分别表达资产格式和 RT 预设，不能直接按整数合并。

## 冻结的公共类型与 metadata

`Ailu::RHI::EPixelFormat` 定义 69 个 typed 格式与 Unknown，值独立于 DXGI，也不是新的资产序列化表示。
覆盖 R/RG/RGB/RGBA typed 颜色、BGRA/BGRX、packed HDR、四种 depth/depth-stencil 和 BC1–BC7；不引入 public typeless 或 plane-only 枚举。
源码表位于 `Engine/Src/RHI/Types/FormatInfo.cpp`，声明位于 `Engine/Inc/RHI/Types/Format.h`。

`FormatInfo` 保存 `_format_class`、`_component_kind`、`_aspects`、三维 block extent、`_bytes_per_block`、`_channel_count`、
`_is_srgb`、`_is_compressed`、`_linear_pair`、`_srgb_pair`、`_format_family`。这些都是固定事实，不表达设备支持。
BC4/5 的 Unorm/Snorm、BC6H 的 Ufloat/Float 通过 component kind 区分；R11G11B10/RGB9E5 也是 Ufloat。
D16 是 Unorm、D32 是 Float，混合 depth/stencil 使用 DepthStencil kind；不将压缩类别当作分量解释。

`CalculateFormatFootprint` 返回紧密排列的 row/slice/volume bytes，按 BC block 向上取整并保留 mip 尾块。
零 extent、无效格式和 64 位乘法溢出返回明确 `EFormatStatus`，失败时清零输出。DX12 上传行对齐仍由后端 footprint API 计算。

```cpp
const FormatInfo &GetFormatInfo(EPixelFormat format);
bool AreViewFormatsCompatible(EPixelFormat resource_format, EPixelFormat view_format, EFormatAspect aspect, bool mutable_format = false);
EFormatStatus CalculateFormatFootprint(EPixelFormat format, std::uint64_t width, std::uint64_t height, std::uint64_t depth,
                                      FormatFootprint &footprint);
```

`GetFormatInfo` 对越界枚举返回 Unknown metadata；这不代表创建成功。映射、footprint 和资源创建仍拒绝无效格式。
公共头只使用标准 C++ 与轻量 export/platform 头，不传递 include DXGI/D3D12。

## Format 和 View 兼容规则

| 案例 | 行为 | 实现约束 |
|---|---|---|
| 同格式、有效 Aspect | ALLOW | Aspect 非空且属于该格式 |
| 线性 ↔ sRGB | CONDITIONAL | 只允许 RGBA8/BGRA8/BGRX8、BC1/2/3/7 的七对；显式 mutable permission |
| 同族 Unorm ↔ Uint/Float | REJECT | 同 family 或同字节数不足以授权 reinterpretation |
| Depth → Depth SRV | CONDITIONAL | 逻辑格式不变，后端 typeless resource + typed depth SRV |
| D24S8/D32S8 → Stencil SRV | CONDITIONAL | 明确 Stencil Aspect 与对应 native plane format |
| DSV | ALLOW | typed DSV 格式及完整 depth/stencil aspects；不使用 typeless view |
| BC → RTV/UAV | REJECT | 不静默解压或降级 |
| sRGB → UAV | REJECT | 不偷换成线性格式 |

`ToDxgiFormat` / `FromDxgiFormat` 仅提供显式 typed 映射。`ToDxgiResourceFormat` 与 `ToDxgiViewFormat` 分开，均返回 status。
Depth resource mapping 为 D16→R16_TYPELESS、D24S8→R24G8_TYPELESS、D32→R32_TYPELESS、D32S8→R32G8X24_TYPELESS；
DSV 和 optimized clear 分别使用 D16_UNORM、D24_UNORM_S8_UINT、D32_FLOAT、D32_FLOAT_S8X24_UINT。
Depth SRV 使用对应 R16_UNORM/R24_UNORM_X8_TYPELESS/R32_FLOAT/R32_FLOAT_X8X24_TYPELESS；Stencil SRV 使用对应 X24/X32 plane 格式。
Native mapping 成功只说明结构可表达，不能替代设备 capability 或完整资源 Desc 校验。

## 设备 FormatCapabilities

`DX12::QueryFormatCapabilities(device, format, dimension, aspect, out)` 使用实际 `CheckFeatureSupport`，与 metadata 独立。
`D3DContext` 持有 `D3DFormatCapabilitiesCache`；70 identities × 4 dimensions × 3 aspects 共 840 个固定 entry，按完整查询键缓存成功或失败。
Cache 借用 context device，初始化后 Reset、销毁 device 前清空；Query 受 mutex 保护，不在每 draw 路径新增全局查询或分配。

- `_shader_load` 对应 SHADER_LOAD；`_sampled` 与 `_filterable` 保守对应 SHADER_SAMPLE 的过滤支持。没有该位时不额外推断 point-only 采样支持。
- typed UAV read/write 分别查 UAV_TYPED_LOAD/STORE；RTV、blend、DSV、typed buffer 与各 dimension 保留独立结果。
- `_copy_src/_copy_dst` 从成功的 texture dimension 支持推导；DX12 没有独立的 per-format copy feature bit。
- `_msaa_sample_counts` 为实际支持的 power-of-two count 直接 OR：`1 | 2 | 4 | 8 | 16 | 32`，不是 `1 << count`。

调用者必须先检查 status。未知格式、非法 aspect/dimension、硬件不支持或 device 查询失败都不能当作“默认支持”。

## Legacy 与创建边界

`Render/LegacyFormat` 的 `ToPixelFormat` / `FromPixelFormat` 显式桥接 69 个 typed legacy 值；其余 typeless/plane-only/特殊值不提升为公共 typed 格式。
后端 `TryConvertToDXGIFormat` 保留 native-only 兼容入口。`ConvertToDXGIFormat` 仅在后端声明/实现；Unknown 只容许表达缺席的 PSO attachment，不能用于创建纹理。

100 个 `EALGFormat`、50 个 `ETextureFormat`、12 个 `ERenderTargetFormat` 共 162 个名称/序数保持不变。
`AlgFormat.h` 的 `GetPixelByteSize` / `GetFormatChannel` 仅保留导出声明，在 `LegacyFormat.cpp` 查询同一份 typed metadata。
普通纹理 CPU mip 分配及 2D/cube/3D 上传因此与 imported layout 保持一致，RG8 为两字节、R11G11B10 为三通道。
BC 的 pixel-byte 查询仍返回 0；未知/不支持值返回 0/-1；仅 native-only RGB10A2 typeless 保留旧的四字节例外。
当前 `Texture.h::ConvertTextureFormatToPixelFormat` / `ResolveRenderTexturePixelFormat` 解析资产格式与 RT 预设，再由
`RHI::ToPixelFormat` 显式转换为 typed 格式；保留 linear/sRGB 和 random-access 决策，不修改旧资产磁盘格式。
M15 全库调用审查后删除两个无调用的 `ToRhiPixelFormat` 纯转发重载；上述 resolver、`LegacyTexture.h::ToRhiTextureDesc` 与旧资产读取器保留。
生产 2D/cube/3D/render-texture 创建边界先验证 typed mapping、dimension 及所需 SRV/UAV/attachment 能力，再调用 native allocation。
GPU resource registry、descriptor owner/generation、命令引用和 Fence 退役机制保持现有归属。

## Validation

FMT-01 全量 legacy inventory 与双向 typed 映射；FMT-02 BC odd extent/mip tail/overflow；FMT-03 sRGB pair/mutable 负向；
FMT-04 四种 depth/stencil；FMT-05 无效格式和不支持用途先于 allocation 拒绝；FMT-06 旧资产/生产上传；
FMT-07 实机 device caps；FMT-08 独立公共头编译及无 SDK 搜索路径；FMT-09 正式颜色/HDR/depth 黄金回归。

分层证据位于 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M5/2026-11-01/`：
纯类型 smoke 为 1660 checks；native Debug/GBV 各 640 checks、284 caps rows、4 depth resources 与 32 readback pixels；
最终生产 GBV 覆盖 4 个普通 RG8 上传、13 个 artifact 上传、59 mips、4 depth 与 5 个创建前拒绝。
`RhiLegacyFormatSmoke` 另覆盖全部 69 typed helper 结果、30 native-only 和未知/越界 sentinel，并固定断言 RG8 字节数及 packed HDR 通道数。
完整 Debug/Player 编译、16 轮 M0 黄金图、真实 RenderThread 的 12 个连续 DXR/Compute native 帧及恢复也已通过；
性能 12 项 FAIL 按 D036 延期，未改变阈值。拒绝路径另恢复基类既有记账，仍在任何 native allocation 前拒绝；五项增量回归及追加3D黄金图通过。
M5 已按 `progress.md` 的 D045 关闭，M6 未启动。

## Architecture Constraints / Known Follow-ups / Resume Protocol

M5 声明 `CoreTypes.h` 的创建 usage flags，不提前实现 M7/M8 Desc、M9 View cache、M11 PSO schema 或 M13 Device facade。
ASTC/ETC/多平面视频不属于当前 typed 格式集；可保留 legacy 读取并明确 Unsupported，未来 backend 自行实现。
`Texture::sRGB(bool)` 仍是可写 authoring 状态，参与 artifact `_is_linear` 和 Editor 展示；M5 不把它强制改为物理格式 metadata。
authoring flag 与 resolved sRGB format 的一致性在 M7 Texture model 阶段协调，避免在格式接缝任务中改变资产设置语义。
`Render::ETextureUsage` 仍是材质语义，使用时与 `RHI::ETextureUsage` 限定区分。M5 验收前不进入 M6。
