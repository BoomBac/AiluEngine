#include "Assets/TextureArtifact.h"
#include "Render/LegacyFormat.h"
#include "Render/Texture.h"
#include <array>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::RHI;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    // Frozen from b412ed0b, before the M5 migration; declaration order is serialized data.
    static_assert(static_cast<u32>(EALGFormat::kALGFormatUNKOWN) == 0u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32A32_TYPELESS) == 1u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32A32_FLOAT) == 2u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32A32_UINT) == 3u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32A32_SINT) == 4u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32_TYPELESS) == 5u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32_FLOAT) == 6u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32_UINT) == 7u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32B32_SINT) == 8u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16B16A16_TYPELESS) == 9u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16B16A16_FLOAT) == 10u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16B16A16_UNORM) == 11u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16B16A16_UINT) == 12u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16B16A16_SNORM) == 13u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16B16A16_SINT) == 14u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32_TYPELESS) == 15u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32_FLOAT) == 16u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32_UINT) == 17u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G32_SINT) == 18u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32G8X24_TYPELESS) == 19u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT) == 20u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32_FLOAT_X8X24_TYPELESS) == 21u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatX32_TYPELESS_G8X24_UINT) == 22u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR10G10B10A2_TYPELESS) == 23u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR10G10B10A2_UNORM) == 24u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR10G10B10A2_UINT) == 25u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR11G11B10_FLOAT) == 26u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8B8A8_TYPELESS) == 27u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8B8A8_UNORM) == 28u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB) == 29u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8B8A8_UINT) == 30u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8B8A8_SNORM) == 31u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8B8A8_SINT) == 32u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16_TYPELESS) == 33u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16_FLOAT) == 34u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16_UNORM) == 35u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16_UINT) == 36u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16_SNORM) == 37u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16G16_SINT) == 38u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32_TYPELESS) == 39u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatD32_FLOAT) == 40u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32_FLOAT) == 41u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32_UINT) == 42u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR32_SINT) == 43u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR24G8_TYPELESS) == 44u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatD24S8_UINT) == 45u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR24_UNORM_X8_TYPELESS) == 46u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatX24_TYPELESS_G8_UINT) == 47u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8_TYPELESS) == 48u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8_UNORM) == 49u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8_UINT) == 50u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8_SNORM) == 51u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8_SINT) == 52u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16_TYPELESS) == 53u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16_FLOAT) == 54u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatD16_UNORM) == 55u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16_UNORM) == 56u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16_UINT) == 57u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16_SNORM) == 58u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR16_SINT) == 59u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8_TYPELESS) == 60u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8_UNORM) == 61u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8_UINT) == 62u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8_SNORM) == 63u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8_SINT) == 64u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatA8_UNORM) == 65u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR1_UNORM) == 66u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP) == 67u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR8G8_B8G8_UNORM) == 68u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatG8R8_G8B8_UNORM) == 69u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC1_TYPELESS) == 70u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC1_UNORM) == 71u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC1_UNORM_SRGB) == 72u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC2_TYPELESS) == 73u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC2_UNORM) == 74u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC2_UNORM_SRGB) == 75u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC3_TYPELESS) == 76u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC3_UNORM) == 77u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC3_UNORM_SRGB) == 78u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC4_TYPELESS) == 79u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC4_UNORM) == 80u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC4_SNORM) == 81u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC5_TYPELESS) == 82u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC5_UNORM) == 83u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC5_SNORM) == 84u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB5G6R5_UNORM) == 85u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB5G5R5A1_UNORM) == 86u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB8G8R8A8_UNORM) == 87u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB8G8R8X8_UNORM) == 88u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatR10G10B10_XR_BIAS_A2_UNORM) == 89u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB8G8R8A8_TYPELESS) == 90u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB) == 91u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB8G8R8X8_TYPELESS) == 92u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB) == 93u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC6H_TYPELESS) == 94u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC6H_UF16) == 95u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC6H_SF16) == 96u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC7_TYPELESS) == 97u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC7_UNORM) == 98u);
    static_assert(static_cast<u32>(EALGFormat::kALGFormatBC7_UNORM_SRGB) == 99u);
    static_assert(static_cast<u32>(ETextureFormat::kR8UNorm) == 0u);
    static_assert(static_cast<u32>(ETextureFormat::kR8UInt) == 1u);
    static_assert(static_cast<u32>(ETextureFormat::kR8SInt) == 2u);
    static_assert(static_cast<u32>(ETextureFormat::kRG8UNorm) == 3u);
    static_assert(static_cast<u32>(ETextureFormat::kRG8UInt) == 4u);
    static_assert(static_cast<u32>(ETextureFormat::kRG8SInt) == 5u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA8UNorm) == 6u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA8UNormSRGB) == 7u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA8UInt) == 8u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA8SInt) == 9u);
    static_assert(static_cast<u32>(ETextureFormat::kR16Float) == 10u);
    static_assert(static_cast<u32>(ETextureFormat::kR16UNorm) == 11u);
    static_assert(static_cast<u32>(ETextureFormat::kR16UInt) == 12u);
    static_assert(static_cast<u32>(ETextureFormat::kR16SInt) == 13u);
    static_assert(static_cast<u32>(ETextureFormat::kRG16Float) == 14u);
    static_assert(static_cast<u32>(ETextureFormat::kRG16UNorm) == 15u);
    static_assert(static_cast<u32>(ETextureFormat::kRG16UInt) == 16u);
    static_assert(static_cast<u32>(ETextureFormat::kRG16SInt) == 17u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBAHalf) == 18u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA16UNorm) == 19u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA16UInt) == 20u);
    static_assert(static_cast<u32>(ETextureFormat::kR32Float) == 21u);
    static_assert(static_cast<u32>(ETextureFormat::kR32UInt) == 22u);
    static_assert(static_cast<u32>(ETextureFormat::kR32SInt) == 23u);
    static_assert(static_cast<u32>(ETextureFormat::kRGFloat) == 24u);
    static_assert(static_cast<u32>(ETextureFormat::kRG32UInt) == 25u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBAFloat) == 26u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA32UInt) == 27u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBFloat) == 28u);
    static_assert(static_cast<u32>(ETextureFormat::kR11G11B10) == 29u);
    static_assert(static_cast<u32>(ETextureFormat::kRGB10A2UNorm) == 30u);
    static_assert(static_cast<u32>(ETextureFormat::kRGB10A2UInt) == 31u);
    static_assert(static_cast<u32>(ETextureFormat::kD16UNorm) == 32u);
    static_assert(static_cast<u32>(ETextureFormat::kD24UNormS8UInt) == 33u);
    static_assert(static_cast<u32>(ETextureFormat::kD32Float) == 34u);
    static_assert(static_cast<u32>(ETextureFormat::kD32FloatS8X24) == 35u);
    static_assert(static_cast<u32>(ETextureFormat::kBC1_UNorm) == 36u);
    static_assert(static_cast<u32>(ETextureFormat::kBC1_UNorm_SRGB) == 37u);
    static_assert(static_cast<u32>(ETextureFormat::kBC3_UNorm) == 38u);
    static_assert(static_cast<u32>(ETextureFormat::kBC3_UNorm_SRGB) == 39u);
    static_assert(static_cast<u32>(ETextureFormat::kBC4_UNorm) == 40u);
    static_assert(static_cast<u32>(ETextureFormat::kBC5_UNorm) == 41u);
    static_assert(static_cast<u32>(ETextureFormat::kBC6H_UF16) == 42u);
    static_assert(static_cast<u32>(ETextureFormat::kBC6H_SF16) == 43u);
    static_assert(static_cast<u32>(ETextureFormat::kBC7_UNorm) == 44u);
    static_assert(static_cast<u32>(ETextureFormat::kBC7_UNorm_SRGB) == 45u);
    static_assert(static_cast<u32>(ETextureFormat::kRGBA32) == 46u);
    static_assert(static_cast<u32>(ETextureFormat::kBGRA8UNorm) == 47u);
    static_assert(static_cast<u32>(ETextureFormat::kBGRA8UNormSRGB) == 48u);
    static_assert(static_cast<u32>(ETextureFormat::kUnknown) == 49u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kUnknown) == 0u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kDefault) == 1u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kDefaultHDR) == 2u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kDepth) == 3u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kShadowMap) == 4u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRGFloat) == 5u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRGHalf) == 6u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRFloat) == 7u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRGBAHalf) == 8u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRGBAFloat) == 9u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRUint) == 10u);
    static_assert(static_cast<u32>(ERenderTargetFormat::kRInt) == 11u);
    static_assert(kTextureArtifactVersion == 3u && kTextureImporterVersion == 2u);
    static_assert(static_cast<u32>(Render::ETextureDimension::kTex2D) == 1u);

    constexpr EALGFormat kUnsupportedFormats[] = {
        EALGFormat::kALGFormatR32G32B32A32_TYPELESS,
        EALGFormat::kALGFormatR32G32B32_TYPELESS,
        EALGFormat::kALGFormatR16G16B16A16_TYPELESS,
        EALGFormat::kALGFormatR32G32_TYPELESS,
        EALGFormat::kALGFormatR32G8X24_TYPELESS,
        EALGFormat::kALGFormatR32_FLOAT_X8X24_TYPELESS,
        EALGFormat::kALGFormatX32_TYPELESS_G8X24_UINT,
        EALGFormat::kALGFormatR10G10B10A2_TYPELESS,
        EALGFormat::kALGFormatR8G8B8A8_TYPELESS,
        EALGFormat::kALGFormatR16G16_TYPELESS,
        EALGFormat::kALGFormatR32_TYPELESS,
        EALGFormat::kALGFormatR24G8_TYPELESS,
        EALGFormat::kALGFormatR24_UNORM_X8_TYPELESS,
        EALGFormat::kALGFormatX24_TYPELESS_G8_UINT,
        EALGFormat::kALGFormatR8G8_TYPELESS,
        EALGFormat::kALGFormatR16_TYPELESS,
        EALGFormat::kALGFormatR8_TYPELESS,
        EALGFormat::kALGFormatR1_UNORM,
        EALGFormat::kALGFormatR8G8_B8G8_UNORM,
        EALGFormat::kALGFormatG8R8_G8B8_UNORM,
        EALGFormat::kALGFormatBC1_TYPELESS,
        EALGFormat::kALGFormatBC2_TYPELESS,
        EALGFormat::kALGFormatBC3_TYPELESS,
        EALGFormat::kALGFormatBC4_TYPELESS,
        EALGFormat::kALGFormatBC5_TYPELESS,
        EALGFormat::kALGFormatR10G10B10_XR_BIAS_A2_UNORM,
        EALGFormat::kALGFormatB8G8R8A8_TYPELESS,
        EALGFormat::kALGFormatB8G8R8X8_TYPELESS,
        EALGFormat::kALGFormatBC6H_TYPELESS,
        EALGFormat::kALGFormatBC7_TYPELESS,
    };

    bool IsUnsupported(EALGFormat format)
    {
        for (const auto unsupported_format : kUnsupportedFormats)
            if (format == unsupported_format) return true;
        return false;
    }

    void TestLegacyBridge()
    {
        u32 active_count = 0;
        u32 unsupported_count = 0;
        for (u32 ordinal = 0; ordinal < 100u; ++ordinal)
        {
            const auto legacy_format = static_cast<EALGFormat>(ordinal);
            EPixelFormat pixel_format = EPixelFormat::kRGBA8Unorm;
            const auto status = ToPixelFormat(legacy_format, pixel_format);
            if (ordinal == 0u || IsUnsupported(legacy_format))
            {
                Require(status == (ordinal == 0u ? EFormatStatus::kInvalidFormat : EFormatStatus::kUnsupported), "legacy reject status");
                Require(pixel_format == EPixelFormat::kUnknown, "legacy reject clears output");
                if (ordinal != 0u) ++unsupported_count;
                continue;
            }
            Require(status == EFormatStatus::kSuccess, "active legacy format maps explicitly");
            EALGFormat restored_format = EALGFormat::kALGFormatUNKOWN;
            Require(FromPixelFormat(pixel_format, restored_format) == EFormatStatus::kSuccess && restored_format == legacy_format,
                    "active legacy format roundtrip");
            ++active_count;
        }
        EPixelFormat invalid_output = EPixelFormat::kRGBA8Unorm;
        Require(ToPixelFormat(static_cast<EALGFormat>(65535u), invalid_output) == EFormatStatus::kInvalidFormat, "out-of-range legacy reject");
        Require(invalid_output == EPixelFormat::kUnknown, "out-of-range legacy clears output");
        Require(active_count == 69u && unsupported_count == 30u, "complete legacy public classification");
        std::cout << "FMT-01 legacy bridge: active=" << active_count << " unsupported=" << unsupported_count << " invalid=1 PASS\n";
    }

    void TestDefaultTextureViewDescriptions()
    {
        RHI::TextureDesc texture;
        texture._format = EPixelFormat::kRGBA8Unorm;
        texture._extent = {16u, 8u, 1u};
        texture._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kColorAttachment;

        auto view = Render::DefaultTextureViewDesc(TexturePoolKey{texture, false});
        Require(view._dimension == ETextureViewDimension::k2D && view._range._layer_count == 1u &&
                    ValidateTextureViewDesc(view, texture) == nullptr,
                "ordinary 2D default view derives from physical description");

        texture._array_layers = 1u;
        view = Render::DefaultTextureViewDesc(TexturePoolKey{texture, true}, EViewType::kSampled);
        Require(view._dimension == ETextureViewDimension::k2DArray && view._range._layer_count == 1u &&
                    ValidateTextureViewDesc(view, texture) == nullptr,
                "single-layer legacy array view shape remains explicit and valid");

        texture._array_layers = 4u;
        view = Render::DefaultTextureViewDesc(TexturePoolKey{texture, false});
        Require(view._dimension == ETextureViewDimension::k2DArray && view._range._layer_count == 4u &&
                    ValidateTextureViewDesc(view, texture) == nullptr,
                "multi-layer array dimension and range derive from physical description");

        texture._array_layers = 6u;
        texture._extent = {8u, 8u, 1u};
        texture._cube_compatible = true;
        view = Render::DefaultTextureViewDesc(TexturePoolKey{texture, false});
        Require(view._dimension == ETextureViewDimension::kCube && view._range._layer_count == 6u &&
                    ValidateTextureViewDesc(view, texture) == nullptr,
                "ordinary cube view derives from physical description");
        view = Render::DefaultTextureViewDesc(TexturePoolKey{texture, true}, EViewType::kSampled);
        Require(view._dimension == ETextureViewDimension::kCubeArray && view._range._layer_count == 6u &&
                    ValidateTextureViewDesc(view, texture) == nullptr,
                "single-cube legacy cube-array view shape remains explicit and valid");

        texture._array_layers = 12u;
        view = Render::DefaultTextureViewDesc(TexturePoolKey{texture, false});
        Require(view._dimension == ETextureViewDimension::kCubeArray && view._range._layer_count == 12u &&
                    ValidateTextureViewDesc(view, texture) == nullptr,
                "multi-cube array dimension and range derive from physical description");

        RHI::TextureDesc volume;
        volume._dimension = RHI::ETextureDimension::k3D;
        volume._format = EPixelFormat::kRGBA8Unorm;
        volume._extent = {16u, 8u, 8u};
        volume._mip_levels = 4u;
        volume._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kStorage;
        auto sampled = Render::DefaultTextureViewDesc(TexturePoolKey{volume, false});
        Require(sampled._dimension == ETextureViewDimension::k3D && sampled._range._mip_count == 4u &&
                    sampled._range._layer_count == 1u && sampled._w_slice_count == 1u &&
                    ValidateTextureViewDesc(sampled, volume) == nullptr,
                "3D sampled view retains all mips without selecting W slices");
        auto writable = Render::DefaultTextureViewDesc(TexturePoolKey{volume, false}, EViewType::kStorage);
        Require(writable._dimension == ETextureViewDimension::k3D && writable._range._mip_count == 1u &&
                    writable._w_slice_count == 8u && ValidateTextureViewDesc(writable, volume) == nullptr,
                "3D storage view selects one mip and the mip-zero W-slice range");
        writable._range._base_mip = 2u;
        writable._w_slice_count = 2u;
        Require(ValidateTextureViewDesc(writable, volume) == nullptr,
                "3D storage view validates the W-slice range for a later mip");

        RHI::TextureDesc depth;
        depth._format = EPixelFormat::kD24UnormS8Uint;
        depth._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kDepthStencilAttachment;
        const auto sampled_depth = Render::DefaultTextureViewDesc(TexturePoolKey{depth, false}, EViewType::kSampled);
        const auto depth_stencil = Render::DefaultTextureViewDesc(TexturePoolKey{depth, false}, EViewType::kDepthStencil);
        Require(sampled_depth._range._aspect == EFormatAspect::kDepth &&
                    ValidateTextureViewDesc(sampled_depth, depth) == nullptr,
                "sampled depth-stencil view keeps the depth-only aspect");
        Require(depth_stencil._range._aspect == (EFormatAspect::kDepth | EFormatAspect::kStencil) &&
                    ValidateTextureViewDesc(depth_stencil, depth) == nullptr,
                "depth-stencil attachment view keeps the complete aspect set");
        std::cout << "FMT-07 default texture views: 2D/array/cube/3D/depth aspects PASS\n";
    }

    void TestLegacyMetadata()
    {
        u32 typed_count = 0;
        for (u16 ordinal = 1; ordinal < static_cast<u16>(EPixelFormat::kCount); ++ordinal)
        {
            const auto format = static_cast<EPixelFormat>(ordinal);
            EALGFormat legacy_format;
            Require(FromPixelFormat(format, legacy_format) == EFormatStatus::kSuccess, "metadata typed legacy mapping");
            const auto &info = GetFormatInfo(format);
            Require(GetPixelByteSize(legacy_format) == (info._is_compressed ? 0 : info._bytes_per_block),
                    "legacy pixel bytes use canonical metadata and preserve compressed sentinel");
            ++typed_count;
        }
        Require(typed_count == 69u, "all typed legacy metadata adapters covered");
        Require(GetPixelByteSize(EALGFormat::kALGFormatR8G8_UNORM) == 2u && GetPixelByteSize(EALGFormat::kALGFormatR8G8_UINT) == 2u &&
                GetPixelByteSize(EALGFormat::kALGFormatR8G8_SNORM) == 2u && GetPixelByteSize(EALGFormat::kALGFormatR8G8_SINT) == 2u,
                "RG8 ordinary CPU allocation and upload require two bytes");
        Require(GetFormatInfo(EPixelFormat::kR11G11B10Float)._channel_count == 3, "packed HDR has three channels");
        Require(GetFormatInfo(EPixelFormat::kRG8Unorm)._channel_count == 2, "RG8 has two channels");
        Require(GetPixelByteSize(EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP) == 4u, "shared-exponent HDR occupies four bytes");
        Require(GetPixelByteSize(EALGFormat::kALGFormatB5G6R5_UNORM) == 2u && GetPixelByteSize(EALGFormat::kALGFormatB5G5R5A1_UNORM) == 2u,
                "packed B5 formats occupy two bytes");
        Require(GetPixelByteSize(EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB) == 4u, "BGRX8 sRGB occupies four bytes");
        for (const auto legacy_format : kUnsupportedFormats)
        {
            const u16 expected_bytes = legacy_format == EALGFormat::kALGFormatR10G10B10A2_TYPELESS ? 4u : 0u;
            Require(GetPixelByteSize(legacy_format) == expected_bytes,
                    "native-only legacy metadata compatibility");
        }
        for (const auto invalid_format : {EALGFormat::kALGFormatUNKOWN, static_cast<EALGFormat>(65535)})
            Require(GetPixelByteSize(invalid_format) == 0u, "invalid metadata sentinels");
        std::cout << "FMT-01 legacy metadata: typed=69 native_only=30 invalid=2 RG8_bytes=2 HDR_channels=3 PASS\n";
    }

    void TestHighLevelPresets()
    {
        constexpr u32 kTextureExpectedLegacy[] = {
            61u, // kR8UNorm
            62u, // kR8UInt
            64u, // kR8SInt
            49u, // kRG8UNorm
            50u, // kRG8UInt
            52u, // kRG8SInt
            28u, // kRGBA8UNorm
            29u, // kRGBA8UNormSRGB
            30u, // kRGBA8UInt
            32u, // kRGBA8SInt
            54u, // kR16Float
            56u, // kR16UNorm
            57u, // kR16UInt
            59u, // kR16SInt
            34u, // kRG16Float
            35u, // kRG16UNorm
            36u, // kRG16UInt
            38u, // kRG16SInt
            10u, // kRGBAHalf
            11u, // kRGBA16UNorm
            12u, // kRGBA16UInt
            41u, // kR32Float
            42u, // kR32UInt
            43u, // kR32SInt
            16u, // kRGFloat
            17u, // kRG32UInt
            2u, // kRGBAFloat
            3u, // kRGBA32UInt
            6u, // kRGBFloat
            26u, // kR11G11B10
            24u, // kRGB10A2UNorm
            25u, // kRGB10A2UInt
            55u, // kD16UNorm
            45u, // kD24UNormS8UInt
            40u, // kD32Float
            20u, // kD32FloatS8X24
            71u, // kBC1_UNorm
            72u, // kBC1_UNorm_SRGB
            77u, // kBC3_UNorm
            78u, // kBC3_UNorm_SRGB
            80u, // kBC4_UNorm
            83u, // kBC5_UNorm
            95u, // kBC6H_UF16
            96u, // kBC6H_SF16
            98u, // kBC7_UNorm
            99u, // kBC7_UNorm_SRGB
            28u, // kRGBA32
            87u, // kBGRA8UNorm
            91u, // kBGRA8UNormSRGB
            0u, // kUnknown
        };
        constexpr u32 kRenderTargetExpectedLegacy[] = {
            0u, // kUnknown
            28u, // kDefault
            26u, // kDefaultHDR
            20u, // kDepth
            40u, // kShadowMap
            16u, // kRGFloat
            34u, // kRGHalf
            41u, // kRFloat
            10u, // kRGBAHalf
            2u, // kRGBAFloat
            42u, // kRUint
            43u, // kRInt
        };
        for (u32 index = 0; index < std::size(kTextureExpectedLegacy); ++index)
        {
            const auto legacy_format = ConvertTextureFormatToPixelFormat(static_cast<ETextureFormat>(index));
            Require(static_cast<u32>(legacy_format) == kTextureExpectedLegacy[index], "old texture preset mapping unchanged");
            EPixelFormat format = EPixelFormat::kUnknown;
            Require(ToPixelFormat(legacy_format, format) == (index == 49u ? EFormatStatus::kInvalidFormat : EFormatStatus::kSuccess),
                    "texture preset to public format");
        }
        for (u32 index = 0; index < std::size(kRenderTargetExpectedLegacy); ++index)
        {
            const auto preset = static_cast<ERenderTargetFormat>(index);
            const auto legacy_format = ConvertRenderTextureFormatToPixelFormat(preset);
            Require(static_cast<u32>(legacy_format) == kRenderTargetExpectedLegacy[index], "old RT preset mapping unchanged");
            EPixelFormat format = EPixelFormat::kUnknown;
            Require(ToPixelFormat(legacy_format, format) == (index == 0u ? EFormatStatus::kInvalidFormat : EFormatStatus::kSuccess),
                    "RT preset to public format");
            for (const bool linear : {false, true})
                for (const bool storage : {false, true})
                {
                    const u32 expected = index == 1u && !linear && !storage ? 29u : kRenderTargetExpectedLegacy[index];
                    Require(static_cast<u32>(ResolveRenderTexturePixelFormat(preset, linear, storage)) == expected,
                            "old RT color-space/storage resolution unchanged");
                }
        }
        std::cout << "FMT-06 old presets: texture=50 RT=12 color-space/storage=48 PASS\n";
    }

    void AppendLittleEndian(Vector<u8> &bytes, u64 value, u32 byte_count)
    {
        for (u32 index = 0; index < byte_count; ++index) bytes.push_back(static_cast<u8>(value >> (index * 8u)));
    }

    void TestOldArtifactDecode()
    {
        AssetArtifactKey key;
        key._source_hash = 0x123456789abcdef0ull;
        key._import_setting_hash = 0xfedcba9876543210ull;
        key._importer_version = 2u;
        key._artifact_version = 3u;
        Vector<u8> pixels(64u);
        for (u32 index = 0; index < pixels.size(); ++index) pixels[index] = static_cast<u8>(index * 3u);
        Vector<u8> subresource;
        AppendLittleEndian(subresource, 0u, 8u);
        AppendLittleEndian(subresource, pixels.size(), 8u);
        // The decoder must preserve even legacy-only ordinals; creation validity is a separate gate.
        for (u32 ordinal = 0; ordinal < 100u; ++ordinal)
        {
            Vector<u8> desc;
            AppendLittleEndian(desc, 4u, 4u); // width
            AppendLittleEndian(desc, 4u, 4u); // height
            AppendLittleEndian(desc, 1u, 2u); // depth
            AppendLittleEndian(desc, 1u, 2u); // mip count
            AppendLittleEndian(desc, 1u, 2u); // array size
            AppendLittleEndian(desc, ordinal, 4u); // original serialized EALGFormat ordinal
            AppendLittleEndian(desc, 1u, 4u); // original Tex2D dimension ordinal
            AppendLittleEndian(desc, 1u, 1u); // linear
            AppendLittleEndian(desc, 1u, 1u); // readable
            AppendLittleEndian(desc, 0u, 1u); // random access
            AssetArtifactWriter writer;
            writer.AddSection(1u, desc, 1u, static_cast<u32>(desc.size()));
            writer.AddSection(2u, subresource, 1u, 16u);
            writer.AddSection(3u, pixels, static_cast<u32>(pixels.size()), 1u);
            Vector<u8> old_bytes;
            Require(writer.Serialize(EAssetArtifactType::kTexture, 3u, key, old_bytes), "build independent old v3 texture payload");
            TextureArtifact restored;
            Require(DeserializeTextureArtifact(old_bytes, key, restored), "real old texture artifact decoder");
            Require(static_cast<u32>(restored._desc._format) == ordinal && restored._desc._width == 4u && restored._desc._height == 4u,
                    "old texture desc format/dimensions preserved");
            Require(restored._desc._dimension == Render::ETextureDimension::kTex2D && restored._desc._is_linear && restored._desc._is_readable &&
                    !restored._desc._is_random_access && restored._desc._depth == 1u && restored._desc._mip_count == 1u &&
                    restored._desc._array_size == 1u, "old texture desc flags preserved");
            Require(restored._subresources.size() == 1u && restored._subresources[0]._offset == 0u &&
                    restored._subresources[0]._size == 64u && std::equal(restored._pixel_data.begin(), restored._pixel_data.end(), pixels.begin(), pixels.end()), "old texture payload exact bytes");
            Vector<u8> roundtrip;
            Require(SerializeTextureArtifact(restored, key, roundtrip) && roundtrip == old_bytes, "old v3 artifact byte roundtrip");
        }
        std::cout << "FMT-06 old artifact decoder: ordinals=100 exact_payload=100 byte_roundtrip=100 PASS\n";
    }
}

int main()
{
    try
    {
        TestLegacyBridge();
        TestDefaultTextureViewDescriptions();
        TestLegacyMetadata();
        TestHighLevelPresets();
        TestOldArtifactDecode();
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "RhiLegacyFormatSmoke FAIL: " << exception.what() << "\n";
        return 1;
    }
}
