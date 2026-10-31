# Contract B — EPixelFormat / FormatInfo / FormatCapabilities（M5）

## Purpose

摆脱公共 `dxgiformat.h` 依赖，统一格式命名、字节布局、色彩/深度、格式族、View 兼容、后端能力查询。

## Baseline

- `Engine/Inc/Render/AlgFormat.h` 提供 `EALGFormat`、`ConvertToDXGIFormat`，后者直接返回 `DXGI_FORMAT`；部分 ENUM 不在 switch 中显式映射。
- `Texture.h` 中有 `ETextureFormat`、`ERenderTargetFormat`，分别用于资产/RenderTarget 抽象，不能将所有枚举盲目一一合并。

## Target Outcome

推荐在 `Ailu::RHI` 创建 `EPixelFormat`（示例名字 `kUnknown/kRGBA8Unorm/kRGBA8UnormSrgb/kRG16Float/kRGBA16Float/kR11G11B10Float/kD32Float/kD24UnormS8Uint/kBC1Unorm/kBC7UnormSrgb`）。**枚举数值与 DXGI、VkFormat 解耦**；要有静态映射表，不追求穷举 DXGI 的每个视频/Typeless 名称。已有全项目枚举清单通过审计分成 Active/Migrated/Legacy/Unsupported，不丢历史资产读取能力。

`FormatInfo` 至少包含 `format_class`（Unorm/Snorm/Uint/Sint/Float/Depth/DepthStencil/Compressed）、`aspects`、`block_width`/`block_height`/`bytes_per_block`、`channel_count`、`is_srgb`、`is_compressed`、`linear_pair`、`format_family`。每项均是格式固定事实，不是设备 capability。

`FormatCapabilities` 由 Device 查询，包含 `sampled`、`filterable`、`storage_read`、`storage_write`、`color_attachment`、`blendable`、`depth_attachment`、`msaa_sample_counts`、`copy_src`、`copy_dst`、`typed_buffer` 等按目标 API 真正可查询项。后端按具体维度/用法查询，不能用全局格式表假设“支持”。

## Format 和 View 兼容规则

| 案例 | 行为 | 说明 |
|---|---|---|
| RGBA8 Unorm 资源 → RGBA8 Unorm SRV | ALLOW | 同型 |
| RGBA8 Unorm ↔ RGBA8 sRGB 视图 | CONDITIONAL | 需要可变 ViewFormat 创建策略及兼容格式族；不要自动容许 |
| D32/D24S8 资源 → Depth SRV | CONDITIONAL | DX12 使用适当 typeless resource + typed DSV/SRV；public desc 不暴露 DXGI typeless |
| D24S8 → Stencil SRV | CONDITIONAL | 必须明确 Aspect 与相应 view format |
| BC1 → Color UAV/RTV | REJECT | 压缩数据不具备任意 Storage/Attachment 能力 |
| 不同 bit-layout 或不兼容家族的 View | REJECT | 不静默转换 |
| sRGB UAV | EXPLICIT CHECK | 依据后端规范及 capability，不偷换为线性 |

## API 草案（规范，非直接补丁）

```cpp
namespace Ailu::RHI
{
    struct FormatInfo
    {
        u8 _block_width = 1;
        u8 _block_height = 1;
        u8 _bytes_per_block = 0;
        u8 _channel_count = 0;
        EFormatAspect _aspects = EFormatAspect::kNone;
        EFormatClass _format_class = EFormatClass::kUnknown;
        EPixelFormat _linear_pair = EPixelFormat::kUnknown;
    };

    const FormatInfo &GetFormatInfo(EPixelFormat format);
    bool AreViewFormatsCompatible(EPixelFormat resource_format, EPixelFormat view_format, EFormatAspect aspect);
}
```

**转换分层**：`Render::ETextureFormat → RHI::EPixelFormat` 是资产映射；`Render::ERenderTargetFormat → RHI::EPixelFormat` 是 RT 预设映射；`RHI::EPixelFormat → DXGI_FORMAT` 在 `RHI/DX12/D3DFormat.cpp`；深度 Resource 与 SRV/DSV/UAV 的 DXGI 格式映射须根据 ViewKind 分开。显式 Unknown/Unsupported。`EALGFormat` 保留迁移函数与反序列化版本，不作 static_cast 数值转换。

## Validation

FMT-01 所有活跃 `EALGFormat` 有明确迁移归类。FMT-02 BC1/3/5/6H/7 字节块/尺寸计算（含非 4 倍数和 mip 尾部）。FMT-03 sRGB 互为 Pair。FMT-04 Depth/Sten Aspect。FMT-05 未知/废弃格式 fail-fast。FMT-06 旧资产内容保持读入兼容。FMT-07 DX12 `CheckFeatureSupport`/设备格式查表比对。FMT-08 公共头无 DXGI include。

**通过门槛**：所有 FMT 测试、DX12 资源创建/Readback 黄金用例成功，错误格式有日志；不以“能转成 UNKNOWN”作为成功。

## Architecture Constraints / Known Follow-ups / Resume Protocol

不强迫本轮支持 ASTC/ETC（当前平台 DX12），可给 Unsupported；未来其他 backend 自己做映射。M5 通过后才允许 M6 使用新 Format；暂不重写纹理 Asset Loader。
