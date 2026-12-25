#include "Render/LightTransport/CpuTextureSnapshotAdapter.h"

#include "Render/Texture.h"
#include "Render/LegacySampler.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Framework/Common/Allocator.hpp"

#include <DirectXTex.h>
#include <cmath>
#include <cstring>
#include <memory>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        struct DecodeFormat
        {
            DXGI_FORMAT _format = DXGI_FORMAT_UNKNOWN;
            uint _channels = 0u;
            bool _alpha_only = false;
        };

        DecodeFormat ResolveDecodeFormat(EALGFormat format)
        {
            // Explicitly map sampleable color formats. Typeless, integer and depth views are not float4 material samples.
            switch (format)
            {
            case EALGFormat::kALGFormatR8_UNORM: return {DXGI_FORMAT_R8_UNORM, 1u};
            case EALGFormat::kALGFormatR8_SNORM: return {DXGI_FORMAT_R8_SNORM, 1u};
            case EALGFormat::kALGFormatR8G8_UNORM: return {DXGI_FORMAT_R8G8_UNORM, 2u};
            case EALGFormat::kALGFormatR8G8_SNORM: return {DXGI_FORMAT_R8G8_SNORM, 2u};
            case EALGFormat::kALGFormatR8G8B8A8_UNORM: return {DXGI_FORMAT_R8G8B8A8_UNORM, 4u};
            case EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB: return {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4u};
            case EALGFormat::kALGFormatR8G8B8A8_SNORM: return {DXGI_FORMAT_R8G8B8A8_SNORM, 4u};
            case EALGFormat::kALGFormatB8G8R8A8_UNORM: return {DXGI_FORMAT_B8G8R8A8_UNORM, 4u};
            case EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB: return {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, 4u};
            case EALGFormat::kALGFormatB8G8R8X8_UNORM: return {DXGI_FORMAT_B8G8R8X8_UNORM, 3u};
            case EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB: return {DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, 3u};
            case EALGFormat::kALGFormatA8_UNORM: return {DXGI_FORMAT_A8_UNORM, 1u, true};
            case EALGFormat::kALGFormatR16_UNORM: return {DXGI_FORMAT_R16_UNORM, 1u};
            case EALGFormat::kALGFormatR16_SNORM: return {DXGI_FORMAT_R16_SNORM, 1u};
            case EALGFormat::kALGFormatR16_FLOAT: return {DXGI_FORMAT_R16_FLOAT, 1u};
            case EALGFormat::kALGFormatR16G16_UNORM: return {DXGI_FORMAT_R16G16_UNORM, 2u};
            case EALGFormat::kALGFormatR16G16_SNORM: return {DXGI_FORMAT_R16G16_SNORM, 2u};
            case EALGFormat::kALGFormatR16G16_FLOAT: return {DXGI_FORMAT_R16G16_FLOAT, 2u};
            case EALGFormat::kALGFormatR16G16B16A16_UNORM: return {DXGI_FORMAT_R16G16B16A16_UNORM, 4u};
            case EALGFormat::kALGFormatR16G16B16A16_SNORM: return {DXGI_FORMAT_R16G16B16A16_SNORM, 4u};
            case EALGFormat::kALGFormatR16G16B16A16_FLOAT: return {DXGI_FORMAT_R16G16B16A16_FLOAT, 4u};
            case EALGFormat::kALGFormatR32_FLOAT: return {DXGI_FORMAT_R32_FLOAT, 1u};
            case EALGFormat::kALGFormatR32G32_FLOAT: return {DXGI_FORMAT_R32G32_FLOAT, 2u};
            case EALGFormat::kALGFormatR32G32B32_FLOAT: return {DXGI_FORMAT_R32G32B32_FLOAT, 3u};
            case EALGFormat::kALGFormatR32G32B32A32_FLOAT: return {DXGI_FORMAT_R32G32B32A32_FLOAT, 4u};
            case EALGFormat::kALGFormatR10G10B10A2_UNORM: return {DXGI_FORMAT_R10G10B10A2_UNORM, 4u};
            case EALGFormat::kALGFormatR11G11B10_FLOAT: return {DXGI_FORMAT_R11G11B10_FLOAT, 3u};
            case EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP: return {DXGI_FORMAT_R9G9B9E5_SHAREDEXP, 3u};
            case EALGFormat::kALGFormatB5G6R5_UNORM: return {DXGI_FORMAT_B5G6R5_UNORM, 3u};
            case EALGFormat::kALGFormatB5G5R5A1_UNORM: return {DXGI_FORMAT_B5G5R5A1_UNORM, 4u};
            case EALGFormat::kALGFormatBC1_UNORM: return {DXGI_FORMAT_BC1_UNORM, 4u};
            case EALGFormat::kALGFormatBC1_UNORM_SRGB: return {DXGI_FORMAT_BC1_UNORM_SRGB, 4u};
            case EALGFormat::kALGFormatBC2_UNORM: return {DXGI_FORMAT_BC2_UNORM, 4u};
            case EALGFormat::kALGFormatBC2_UNORM_SRGB: return {DXGI_FORMAT_BC2_UNORM_SRGB, 4u};
            case EALGFormat::kALGFormatBC3_UNORM: return {DXGI_FORMAT_BC3_UNORM, 4u};
            case EALGFormat::kALGFormatBC3_UNORM_SRGB: return {DXGI_FORMAT_BC3_UNORM_SRGB, 4u};
            case EALGFormat::kALGFormatBC4_UNORM: return {DXGI_FORMAT_BC4_UNORM, 1u};
            case EALGFormat::kALGFormatBC4_SNORM: return {DXGI_FORMAT_BC4_SNORM, 1u};
            case EALGFormat::kALGFormatBC5_UNORM: return {DXGI_FORMAT_BC5_UNORM, 2u};
            case EALGFormat::kALGFormatBC5_SNORM: return {DXGI_FORMAT_BC5_SNORM, 2u};
            case EALGFormat::kALGFormatBC6H_UF16: return {DXGI_FORMAT_BC6H_UF16, 3u};
            case EALGFormat::kALGFormatBC6H_SF16: return {DXGI_FORMAT_BC6H_SF16, 3u};
            case EALGFormat::kALGFormatBC7_UNORM: return {DXGI_FORMAT_BC7_UNORM, 4u};
            case EALGFormat::kALGFormatBC7_UNORM_SRGB: return {DXGI_FORMAT_BC7_UNORM_SRGB, 4u};
            default: return {};
            }
        }

        bool DecodeCpuTextureMip(std::span<const u8> bytes, uint width, uint height, const DecodeFormat &format,
                                 CpuTextureMip &decoded_mip, String &error)
        {
            size_t row_pitch = 0u, slice_pitch = 0u;
            const HRESULT pitch_result = DirectX::ComputePitch(format._format, width, height, row_pitch, slice_pitch);
            if (FAILED(pitch_result) || bytes.empty() || bytes.size() != slice_pitch)
            {
                error = "CPU material texture snapshot requires complete CPU backing for every mip";
                return false;
            }
            DirectX::Image source{};
            source.width = width;
            source.height = height;
            source.format = format._format;
            source.rowPitch = row_pitch;
            source.slicePitch = slice_pitch;
            source.pixels = const_cast<u8 *>(bytes.data()); // DirectXTex conversion reads this borrowed image.
            DirectX::ScratchImage decoded;
            const DirectX::Image *linear_image = &source;
            if (source.format != DXGI_FORMAT_R32G32B32A32_FLOAT)
            {
                // Use the non-WIC converter so format transfer rules (including sRGB RGB-only decode) are deterministic.
                const HRESULT decode_result = DirectX::IsCompressed(source.format)
                    ? DirectX::Decompress(source, DXGI_FORMAT_R32G32B32A32_FLOAT, decoded)
                    : DirectX::Convert(source, DXGI_FORMAT_R32G32B32A32_FLOAT, DirectX::TEX_FILTER_FORCE_NON_WIC,
                                       DirectX::TEX_THRESHOLD_DEFAULT, decoded);
                if (FAILED(decode_result))
                {
                    error = "CPU material texture snapshot failed to decode the source format";
                    return false;
                }
                linear_image = decoded.GetImage(0u, 0u, 0u);
            }
            if (linear_image == nullptr)
            {
                error = "CPU material texture snapshot decoder returned no image";
                return false;
            }
            decoded_mip._width = width;
            decoded_mip._height = height;
            decoded_mip._texels.resize(static_cast<size_t>(width) * height);
            for (uint y = 0u; y < height; ++y)
            {
                for (uint x = 0u; x < width; ++x)
                {
                    float rgba[4];
                    std::memcpy(rgba, linear_image->pixels + y * linear_image->rowPitch + x * sizeof(rgba), sizeof(rgba));
                    // DirectXTex expands R to grayscale for image conversion; shader resource loads instead fill absent channels with 0/1.
                    if (format._alpha_only)
                        rgba[0] = rgba[1] = rgba[2] = 0.0f;
                    else
                    {
                        if (format._channels < 2u) rgba[1] = 0.0f;
                        if (format._channels < 3u) rgba[2] = 0.0f;
                        if (format._channels < 4u) rgba[3] = 1.0f;
                    }
                    if (!std::isfinite(rgba[0]) || !std::isfinite(rgba[1]) || !std::isfinite(rgba[2]) || !std::isfinite(rgba[3]))
                    {
                        error = "CPU material texture snapshot contains non-finite decoded texels";
                        return false;
                    }
                    decoded_mip._texels[static_cast<size_t>(y) * width + x] = CpuTextureTexel(rgba[0], rgba[1], rgba[2], rgba[3]);
                }
            }
            return true;
        }
    }

    bool BuildCpuTextureSampler(const SamplerDesc &source, CpuTextureSampler &sampler, String &error)
    {
        RHI::SamplerDesc normalized;
        try
        {
            normalized = RHI::NormalizeSamplerDesc(ToRhiSamplerDesc(source));
        }
        catch (const std::invalid_argument &exception)
        {
            error = exception.what();
            return false;
        }
        if (const char *validation_error = RHI::ValidateSamplerDesc(normalized))
        {
            error = validation_error;
            return false;
        }
        const auto address = [](RHI::EAddressMode mode)
        {
            switch (mode)
            {
            case RHI::EAddressMode::kClamp: return CpuTextureAddress::kClamp;
            case RHI::EAddressMode::kRepeat: return CpuTextureAddress::kRepeat;
            case RHI::EAddressMode::kMirror: return CpuTextureAddress::kMirror;
            default: return CpuTextureAddress::kBorder;
            }
        };
        CpuTextureSampler candidate;
        switch (source._filter)
        {
        case EFilterMode::kPoint: candidate._filter = CpuTextureFilter::kPoint; break;
        case EFilterMode::kBilinear: candidate._filter = CpuTextureFilter::kBilinear; break;
        case EFilterMode::kAnisotropic:
            if (normalized._max_anisotropy > 1u)
            {
                error = "CPU material profile does not yet support native anisotropic SampleLevel parity";
                return false;
            }
            candidate._filter = CpuTextureFilter::kTrilinear;
            break;
        default: candidate._filter = CpuTextureFilter::kTrilinear; break;
        }
        candidate._address_u = address(normalized._address_u);
        candidate._address_v = address(normalized._address_v);
        candidate._mip_bias = normalized._mip_lod_bias;
        candidate._min_lod = normalized._min_lod;
        candidate._max_lod = normalized._max_lod;
        candidate._border_color = CpuTextureTexel(normalized._border_color[0], normalized._border_color[1],
                                                normalized._border_color[2], normalized._border_color[3]);
        sampler = candidate;
        error.clear();
        return true;
    }

    bool BuildCpuEnvironmentSnapshot(const CubeMap &texture, CpuEnvironmentSnapshot &snapshot, String &error,
                                     uint distribution_resolution, float rotation, float intensity)
    {
        if (texture.Dimension() != ETextureDimension::kCube || texture.IsRenderTex() || texture.Width() == 0u || texture.MipmapLevel() == 0u)
        {
            error = "CPU environment snapshot requires an asset CubeMap with CPU mip-zero backing";
            return false;
        }
        const DecodeFormat format = ResolveDecodeFormat(texture.PixelFormat());
        if (format._format == DXGI_FORMAT_UNKNOWN)
        {
            error = "CPU environment snapshot does not support the cubemap pixel format";
            return false;
        }
        std::array<CpuTextureMip, 6> faces;
        for (uint face = 0u; face < 6u; ++face)
        {
            const auto bytes = texture.TryGetCpuMipData(static_cast<ECubemapFace>(face + 1u), 0u);
            if (!DecodeCpuTextureMip(bytes, texture.Width(), texture.Width(), format, faces[face], error))
                return false;
        }
        return BuildCpuEnvironmentSnapshot(faces, distribution_resolution, rotation, intensity, snapshot, error);
    }

    bool BuildCpuEnvironmentSnapshot(RenderTexture &texture, CpuEnvironmentSnapshot &snapshot, String &error,
                                     uint distribution_resolution, float rotation, float intensity)
    {
        if (texture.Dimension() != ETextureDimension::kCube || texture.Width() == 0u || texture.Width() > 16384u ||
            texture.Height() != texture.Width() || texture.ArraySlice() > 1u || texture.MipmapLevel() == 0u ||
            distribution_resolution == 0u || distribution_resolution > 1024u || !std::isfinite(rotation) ||
            !std::isfinite(intensity) || intensity < 0.0f)
        {
            error = "Generated CPU environment requires one square cube, valid mip zero, CDF resolution 1..1024 and finite rotation/nonnegative intensity";
            return false;
        }
        const DecodeFormat format = ResolveDecodeFormat(texture.PixelFormat());
        size_t row_pitch = 0u, slice_pitch = 0u;
        if (format._format == DXGI_FORMAT_UNKNOWN || DirectX::IsCompressed(format._format) ||
            FAILED(DirectX::ComputePitch(format._format, texture.Width(), texture.Height(), row_pitch, slice_pitch)))
        {
            error = "Generated CPU environment snapshot does not support this render-target format";
            return false;
        }
        std::array<CpuTextureMip, 6> faces;
        const auto release = [](u8 *bytes) { AL_FREE(bytes); };
        for (uint face = 0u; face < 6u; ++face)
        {
            std::unique_ptr<u8, decltype(release)> bytes(
                static_cast<u8 *>(texture.ReadBack(0u, 0u, static_cast<ECubemapFace>(face + 1u))), release);
            if (bytes == nullptr)
            {
                error = "Generated CPU environment mip-zero readback failed; submit its producer graph on the owner thread first";
                return false;
            }
            if (!DecodeCpuTextureMip(std::span<const u8>(bytes.get(), slice_pitch), texture.Width(), texture.Height(), format, faces[face], error))
                return false;
        }
        return BuildCpuEnvironmentSnapshot(faces, distribution_resolution, rotation, intensity, snapshot, error);
    }

    bool BuildCpuEnvironmentSnapshot(const EnvironmentRuntimeData &environment, CpuEnvironmentSnapshot &snapshot, String &error,
                                     uint distribution_resolution)
    {
        const Ref<Texture> source = environment._sky_cubemap;
        if (auto *generated = dynamic_cast<RenderTexture *>(source.get()))
            return BuildCpuEnvironmentSnapshot(*generated, snapshot, error, distribution_resolution, environment._rotation, environment._intensity);
        if (const auto *asset = dynamic_cast<const CubeMap *>(source.get()))
            return BuildCpuEnvironmentSnapshot(*asset, snapshot, error, distribution_resolution, environment._rotation, environment._intensity);
        error = "CPU environment runtime requires a published asset or generated sky cubemap";
        return false;
    }

    bool BuildCpuTextureSnapshot(const Texture2D &texture, CpuTextureSnapshot &snapshot, String &error)
    {
        if (texture.Dimension() != ETextureDimension::kTex2D || texture.IsRenderTex() || texture.Width() == 0u ||
            texture.Height() == 0u || texture.MipmapLevel() == 0u)
        {
            error = "CPU material texture snapshot requires a nonempty asset Texture2D";
            return false;
        }
        const DecodeFormat format = ResolveDecodeFormat(texture.PixelFormat());
        if (format._format == DXGI_FORMAT_UNKNOWN)
        {
            error = "CPU material texture snapshot does not support the texture pixel format";
            return false;
        }

        CpuTextureSnapshot candidate;
        candidate._sampled_channels = format._alpha_only ? 1u : format._channels;
        candidate._alpha_only = format._alpha_only;
        candidate._is_srgb = DirectX::IsSRGB(format._format);
        candidate._mips.reserve(texture.MipmapLevel());
        for (u16 mip = 0u; mip < texture.MipmapLevel(); ++mip)
        {
            const auto [width, height] = Texture::CalculateMipSize(texture.Width(), texture.Height(), mip);
            const auto bytes = texture.TryGetCpuMipData(mip);
            CpuTextureMip decoded_mip;
            if (!DecodeCpuTextureMip(bytes, width, height, format, decoded_mip, error))
                return false;
            candidate._mips.push_back(std::move(decoded_mip));
        }
        snapshot = std::move(candidate);
        error.clear();
        return true;
    }
}
