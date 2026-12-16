#include <thread>
#include <chrono>
#include <optional>
#include "Framework/Common/Profiler.h"
#include "pch.h"
#include "Render/Texture.h"
#include "Render/RenderTexturePool.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/Application.h"
#include "RHI/DX12/D3DTexture.h"
#include "Render/Renderer.h"
#include "Render/FrameResource.h"
#include "Objects/Object.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "Ext/stb/stb_image_write.h"

namespace Ailu::Render
{
    HashMap<u64, RenderTexture *> RenderTexture::s_window_backbuffers{};
    std::mutex RenderTexture::s_window_backbuffers_mtx{};

    RenderTexture *RenderTexture::WindowBackBuffer(Window *w)
    {
        std::lock_guard<std::mutex> lock(s_window_backbuffers_mtx);
        const u64 id = reinterpret_cast<u64>(w);
        if (s_window_backbuffers.contains(id))
            return s_window_backbuffers[id];
        return nullptr;
    }

    Vector<RenderTexture *> RenderTexture::WindowBackBuffersSnapshot()
    {
        std::lock_guard<std::mutex> lock(s_window_backbuffers_mtx);
        Vector<RenderTexture *> backbuffers;
        backbuffers.reserve(s_window_backbuffers.size());
        for (auto &it : s_window_backbuffers)
            backbuffers.push_back(it.second);
        return backbuffers;
    }

    void RenderTexture::RegisterWindowBackBuffer(Window *w, RenderTexture *rt)
    {
        std::lock_guard<std::mutex> lock(s_window_backbuffers_mtx);
        s_window_backbuffers[reinterpret_cast<u64>(w)] = rt;
    }

    void RenderTexture::UnregisterWindowBackBuffer(Window *w, RenderTexture *expected)
    {
        std::lock_guard<std::mutex> lock(s_window_backbuffers_mtx);
        const auto it = s_window_backbuffers.find(reinterpret_cast<u64>(w));
        // A retired swapchain can be destroyed after a new native host reuses the Window address.
        if (it != s_window_backbuffers.end() && (expected == nullptr || it->second == expected))
            s_window_backbuffers.erase(it);
    }

    TextureDesc::TextureDesc()
        : _width(4u), _height(4u), _depth(1u), _format(EALGFormat::kALGFormatUNKOWN), _dimension(ETextureDimension::kTex2D),
          _mip_num(1u), _array_size(0u), _flags(0u), _load(ELoadStoreAction::kClear), _store(ELoadStoreAction::kStore)
    {
    }

    TextureDesc::TextureDesc(u16 width, u16 height, ERenderTargetFormat format, ETextureDimension dimension)
        : _width(width), _height(height), _depth(1u), _format(ConvertRenderTextureFormatToPixelFormat(format)), _dimension(dimension),
          _mip_num(1u), _array_size(0u), _flags(0u), _load(ELoadStoreAction::kClear), _store(ELoadStoreAction::kStore)
    {
        _is_depth_target = IsDepthFormat(format);
        _is_color_target = ~_is_depth_target;
        _fixed_size = true;
    }

    namespace TextureUtils
    {
        u8 *ExpandImageDataToFourChannel(u8 *p_data, std::size_t size, u8 channel, u8 alpha)
        {
            u8 *new_data = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, size / channel * 4);
            auto pixel_num = size / channel;
            for (size_t i = 0; i < pixel_num; i++)
            {
                memcpy(new_data + i * 4, p_data + i * channel, channel);
                new_data[i * 4 + channel] = alpha;
            }
            return new_data;
        }

        u8 *DownSample(u8 *image, int width, int height, int channels, bool is_srgb)
        {
            constexpr static int kSubTaskBlockSize = 128;
            constexpr static bool kUseMultithread = false;
            int row_size = channels * width;
            int new_width = std::max(1, width >> 1);
            int new_height = std::max(1, height >> 1);
            int new_img_size = new_width * new_height * channels;
            u8 *new_image = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, new_img_size);
            auto downsample_sub_task = [&](int xbegin, int xend, int ybegin, int yend, int new_width) -> bool
            {
                u8 blend_color[4]{};
                for (int i = ybegin; i < yend; ++i)
                {
                    for (int j = xbegin; j < xend; ++j)
                    {
                        int a_i = i * 2;
                        int a_j = j * 2;
                        u8 *a = &image[a_i * row_size + a_j * channels];
                        int next_i = std::min(a_i + 1, height - 1);
                        int next_j = std::min(a_j + 1, width - 1);
                        u8 *b = &image[a_i * row_size + next_j * channels];
                        u8 *c = &image[next_i * row_size + a_j * channels];
                        u8 *d = &image[next_i * row_size + next_j * channels];
                        for (int k = 0; k < channels; ++k)
                        {
                            if (is_srgb && k < 3)
                            {
                                const auto to_linear = [](f32 value)
                                {
                                    return value <= 0.04045f ? value / 12.92f
                                        : std::pow((value + 0.055f) / 1.055f, 2.4f);
                                };
                                const auto to_srgb = [](f32 value)
                                {
                                    return value <= 0.0031308f ? value * 12.92f
                                        : 1.055f * std::pow(std::max(value, 0.0f), 1.0f / 2.4f) - 0.055f;
                                };
                                const f32 average = (to_linear(a[k] / 255.0f) + to_linear(b[k] / 255.0f) +
                                                     to_linear(c[k] / 255.0f) + to_linear(d[k] / 255.0f)) * 0.25f;
                                blend_color[k] = static_cast<u8>(std::clamp(to_srgb(average) * 255.0f + 0.5f, 0.0f, 255.0f));
                            }
                            else
                            {
                                blend_color[k] = static_cast<u8>((static_cast<u32>(a[k]) + b[k] + c[k] + d[k]) / 4u);
                            }
                        }
                        int new_index = i * new_width * channels + j * channels;
                        memcpy(new_image + new_index, blend_color, sizeof(blend_color));
                    }
                }
                return true;
            };
            if (kUseMultithread)
            {
                int task_num = new_width / kSubTaskBlockSize;
                task_num = task_num == 0 ? 1 : task_num;
                if (task_num == 1)
                    downsample_sub_task(0, new_width, 0, new_height, new_width);
                else
                {
                    Vector<std::future<bool>> task_status{};
                    for (int i = 0; i < task_num; i++)
                    {
                        for (int j = 0; j < task_num; j++)
                        {
                            task_status.emplace_back(Core::ThreadPool::Get().Enqueue(downsample_sub_task, j * kSubTaskBlockSize, (j + 1) * kSubTaskBlockSize,
                                                                            i * kSubTaskBlockSize, (i + 1) * kSubTaskBlockSize, new_width));
                            //downsample_sub_task(j * kSubTaskBlockSize, (j + 1) * kSubTaskBlockSize,
                            //                    i * kSubTaskBlockSize, (i + 1) * kSubTaskBlockSize, new_width);
                        }
                    }
                    for (auto &complete: task_status)
                    {
                        complete.get();
                    }
                }
            }
            else
                downsample_sub_task(0, new_width, 0, new_height, new_width);
            return new_image;
        }
    }// namespace TextureUtils

    namespace
    {
        bool IsAmbiguousArrayViewShape(const RHI::TextureDesc &resource) noexcept
        {
            if (resource._dimension != RHI::ETextureDimension::k2D || resource._sample_count != 1u) return false;
            return (resource._array_layers == 1u && !resource._cube_compatible) ||
                   (resource._array_layers == 6u && resource._cube_compatible);
        }

        TextureCreateDesc MakeRenderTextureCreateDesc(const TextureDesc &authoring)
        {
            auto render_authoring = authoring;
            if (!render_authoring._is_color_target && !render_authoring._is_depth_target)
                render_authoring._is_color_target = true;
            return MakeTextureCreateDesc(render_authoring);
        }

        TextureCreateDesc MakeTexture3DCreateDesc(const TextureDesc &authoring)
        {
            auto volume_authoring = authoring;
            volume_authoring._dimension = ETextureDimension::kTex3D;
            return MakeTextureCreateDesc(volume_authoring);
        }
    }

    TexturePoolKey NormalizeTexturePoolKey(TexturePoolKey key) noexcept
    {
        key._single_group_array = key._single_group_array && IsAmbiguousArrayViewShape(key._resource);
        return key;
    }

    const char *ValidateTexturePoolKey(const TexturePoolKey &key) noexcept
    {
        if (const auto *error = RHI::ValidateTextureDesc(key._resource)) return error;
        return nullptr;
    }

    const char *ValidateTextureCreateDesc(const TextureCreateDesc &desc) noexcept
    {
        if (const auto *error = ValidateTexturePoolKey(desc._key)) return error;
        const auto valid_action = [](ELoadStoreAction action)
        {
            switch (action)
            {
            case ELoadStoreAction::kLoad:
            case ELoadStoreAction::kStore:
            case ELoadStoreAction::kClear:
            case ELoadStoreAction::kNotCare: return true;
            default: return false;
            }
        };
        if (!valid_action(desc._lease._attachment._load) || !valid_action(desc._lease._attachment._store))
            return "Invalid texture lease attachment action";
        return nullptr;
    }

    bool TexturePoolKeyEqual::operator()(const TexturePoolKey &left, const TexturePoolKey &right) const noexcept
    {
        const auto a = NormalizeTexturePoolKey(left);
        const auto b = NormalizeTexturePoolKey(right);
        return RHI::CanonicalTextureEqual(a._resource, b._resource) && a._single_group_array == b._single_group_array;
    }

    std::size_t TexturePoolKeyHash::operator()(const TexturePoolKey &input) const noexcept
    {
        const auto key = NormalizeTexturePoolKey(input);
        const auto physical_hash = RHI::CanonicalTextureHash(key._resource);
        return physical_hash ^ (key._single_group_array ? static_cast<std::size_t>(0x9e3779b97f4a7c15ull) : 0u);
    }

    bool TextureCreateDescEqual(const TextureCreateDesc &left, const TextureCreateDesc &right) noexcept
    {
        const TexturePoolKeyEqual equal_key;
        const auto &a = left._lease;
        const auto &b = right._lease;
        return equal_key(left._key, right._key) && a._is_readable == b._is_readable && a._is_srgb == b._is_srgb &&
               a._attachment._load == b._attachment._load && a._attachment._store == b._attachment._store &&
               a._attachment._clear_color == b._attachment._clear_color && a._attachment._clear_depth == b._attachment._clear_depth;
    }

    ETextureDimension TextureDimensionFromPoolKey(const TexturePoolKey &input) noexcept
    {
        const auto key = NormalizeTexturePoolKey(input);
        const auto &resource = key._resource;
        if (resource._dimension == RHI::ETextureDimension::k1D) return ETextureDimension::kUnknown;
        if (resource._dimension == RHI::ETextureDimension::k3D) return ETextureDimension::kTex3D;
        if (resource._cube_compatible)
            return key._single_group_array || resource._array_layers > 6u ? ETextureDimension::kCubeArray : ETextureDimension::kCube;
        if (key._single_group_array || resource._array_layers > 1u) return ETextureDimension::kTex2DArray;
        return ETextureDimension::kTex2D;
    }

    RHI::TextureViewDesc DefaultTextureViewDesc(const TexturePoolKey &input, RHI::EViewType type) noexcept
    {
        const auto key = NormalizeTexturePoolKey(input);
        auto desc = RHI::DefaultTextureViewDesc(key._resource, type);
        if (!key._single_group_array) return desc;
        if (key._resource._cube_compatible && type == RHI::EViewType::kSampled)
            desc._dimension = RHI::ETextureViewDimension::kCubeArray;
        else if (!key._resource._cube_compatible)
            desc._dimension = RHI::ETextureViewDimension::k2DArray;
        return desc;
    }

    TextureCreateDesc MakeTextureCreateDesc(const TextureDesc &authoring)
    {
        TextureCreateDesc result{};
        auto &desc = result._key._resource;
        if (authoring._width > UINT16_MAX || authoring._height > UINT16_MAX)
            throw std::invalid_argument("Legacy texture dimensions exceed wrapper storage");
        if (RHI::ToPixelFormat(authoring._format, desc._format) != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument("Unsupported legacy texture format");
        desc._extent = {(std::max)(1u, authoring._width), (std::max)(1u, authoring._height), 1u};
        desc._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
        if (authoring._is_random_access) desc._usage |= RHI::ETextureUsage::kStorage;
        if (authoring._is_depth_target) desc._usage |= RHI::ETextureUsage::kDepthStencilAttachment;
        if (authoring._is_color_target) desc._usage |= RHI::ETextureUsage::kColorAttachment;
        switch (authoring._dimension)
        {
        case ETextureDimension::kUnknown:
        case ETextureDimension::kTex2D: break;
        case ETextureDimension::kTex2DArray:
            if (authoring._array_size == 0u) throw std::invalid_argument("Legacy array textures require a nonzero layer count");
            desc._array_layers = authoring._array_size;
            result._key._single_group_array = desc._array_layers == 1u;
            break;
        case ETextureDimension::kTex3D:
            desc._dimension = RHI::ETextureDimension::k3D;
            desc._extent._depth = (std::max)(1u, static_cast<u32>(authoring._depth));
            break;
        case ETextureDimension::kCube:
            desc._cube_compatible = true;
            desc._array_layers = 6u;
            break;
        case ETextureDimension::kCubeArray:
            if (authoring._array_size == 0u) throw std::invalid_argument("Legacy cube arrays require a nonzero cube count");
            desc._cube_compatible = true;
            desc._array_layers = 6u * authoring._array_size;
            result._key._single_group_array = authoring._array_size == 1u;
            break;
        default: throw std::invalid_argument("Unsupported legacy texture dimension");
        }
        const bool attachment = authoring._is_color_target || authoring._is_depth_target;
        desc._mip_levels = !attachment && authoring._mip_num > 1u
            ? RHI::FullTextureMipCount(desc._extent) : (std::max)(1u, static_cast<u32>(authoring._mip_num));
        if (authoring._dimension == ETextureDimension::kCubeArray) desc._mip_levels = 1u;
        result._lease._is_readable = authoring._is_readable;
        result._lease._is_srgb = attachment ? RHI::GetFormatInfo(desc._format)._is_srgb
                                             : !authoring._is_linear && !authoring._is_random_access;
        result._lease._attachment = {authoring._load, authoring._store, authoring._clear_color, authoring._clear_depth};
        result._key = NormalizeTexturePoolKey(result._key);
        if (const auto *error = ValidateTextureCreateDesc(result)) throw std::invalid_argument(error);
        return result;
    }

    namespace
    {
        float SRGBToLinear(float value)
        {
            if (value <= 0.04045f)
                return value / 12.92f;
            return std::pow((value + 0.055f) / 1.055f, 2.4f);
        }

        Vector3f SRGBToLinear(const Vector3f &value)
        {
            return Vector3f(SRGBToLinear(value.x), SRGBToLinear(value.y), SRGBToLinear(value.z));
        }

        float HalfToFloat(u16 value)
        {
            const u32 sign = static_cast<u32>(value & 0x8000u) << 16u;
            const u32 exponent = (value & 0x7C00u) >> 10u;
            const u32 mantissa = value & 0x03FFu;

            u32 float_bits = 0u;
            if (exponent == 0u)
            {
                if (mantissa == 0u)
                {
                    float_bits = sign;
                }
                else
                {
                    u32 normalized_mantissa = mantissa;
                    int normalized_exponent = -1;
                    while ((normalized_mantissa & 0x0400u) == 0u)
                    {
                        normalized_mantissa <<= 1u;
                        --normalized_exponent;
                    }
                    normalized_mantissa &= 0x03FFu;
                    const u32 float_exponent = static_cast<u32>(normalized_exponent + (127 - 15 + 1));
                    float_bits = sign | (float_exponent << 23u) | (normalized_mantissa << 13u);
                }
            }
            else if (exponent == 0x1Fu)
            {
                float_bits = sign | 0x7F800000u | (mantissa << 13u);
            }
            else
            {
                const u32 float_exponent = exponent + (127 - 15);
                float_bits = sign | (float_exponent << 23u) | (mantissa << 13u);
            }

            float result = 0.0f;
            memcpy(&result, &float_bits, sizeof(result));
            return result;
        }

        template<typename T>
        T ReadUnaligned(const u8 *data)
        {
            T value{};
            memcpy(&value, data, sizeof(T));
            return value;
        }

        // CPU color editing stores encoded channel values. sRGB transfer is a sampling/read operation, not an implicit write conversion.
        void EncodeTexturePixel(EALGFormat format, const Color &color, u8 *pixel_data)
        {
            u32 channels = 0;
            bool floating_point = false, bgra = false;
            switch (format)
            {
            case EALGFormat::kALGFormatR8_UNORM: channels = 1; break;
            case EALGFormat::kALGFormatR8G8_UNORM: channels = 2; break;
            case EALGFormat::kALGFormatR8G8B8A8_UNORM:
            case EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB: channels = 4; break;
            case EALGFormat::kALGFormatB8G8R8A8_UNORM:
            case EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB: channels = 4; bgra = true; break;
            case EALGFormat::kALGFormatR32_FLOAT: channels = 1; floating_point = true; break;
            case EALGFormat::kALGFormatR32G32_FLOAT: channels = 2; floating_point = true; break;
            case EALGFormat::kALGFormatR32G32B32_FLOAT: channels = 3; floating_point = true; break;
            case EALGFormat::kALGFormatR32G32B32A32_FLOAT: channels = 4; floating_point = true; break;
            default: throw std::invalid_argument("CPU SetPixel supports only R/RG/RGBA/BGRA 8-bit UNORM and R/RG/RGB/RGBA 32-bit float formats");
            }
            if (floating_point)
            {
                memcpy(pixel_data, color.Data(), channels * sizeof(float));
                return;
            }
            u8 encoded[4]{};
            for (u32 channel = 0; channel < channels; ++channel)
            {
                const auto source_channel = bgra && channel < 3 ? 2u - channel : channel;
                const float value = color.Data()[source_channel];
                if (!std::isfinite(value)) throw std::invalid_argument("CPU UNORM SetPixel requires finite channel values");
                encoded[channel] = static_cast<u8>(std::clamp(value, 0.f, 1.f) * 255.f + .5f);
            }
            memcpy(pixel_data, encoded, channels);
        }

        bool DecodeTexture2DPixel(const Texture2D &texture, const u8 *pixel_data, Color &color)
        {
            if (pixel_data == nullptr)
                return false;

            switch (texture.PixelFormat())
            {
            case EALGFormat::kALGFormatR8_UNORM:
            {
                const float red = static_cast<float>(pixel_data[0]) * (1.0f / 255.0f);
                color = Color(red, 0.0f, 0.0f, 1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR8G8_UNORM:
            {
                color = Color(static_cast<float>(pixel_data[0]) * (1.0f / 255.0f), static_cast<float>(pixel_data[1]) * (1.0f / 255.0f), 0.0f, 1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR8G8B8A8_UNORM:
            {
                color = Color(static_cast<float>(pixel_data[0]) * (1.0f / 255.0f),
                              static_cast<float>(pixel_data[1]) * (1.0f / 255.0f),
                              static_cast<float>(pixel_data[2]) * (1.0f / 255.0f),
                              static_cast<float>(pixel_data[3]) * (1.0f / 255.0f));
                return true;
            }
            case EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB:
            {
                const Vector3f linear_rgb = SRGBToLinear(Vector3f(static_cast<float>(pixel_data[0]) * (1.0f / 255.0f),
                                                                  static_cast<float>(pixel_data[1]) * (1.0f / 255.0f),
                                                                  static_cast<float>(pixel_data[2]) * (1.0f / 255.0f)));
                color = Color(linear_rgb.x, linear_rgb.y, linear_rgb.z, static_cast<float>(pixel_data[3]) * (1.0f / 255.0f));
                return true;
            }
            case EALGFormat::kALGFormatB8G8R8A8_UNORM:
            {
                color = Color(static_cast<float>(pixel_data[2]) * (1.0f / 255.0f),
                              static_cast<float>(pixel_data[1]) * (1.0f / 255.0f),
                              static_cast<float>(pixel_data[0]) * (1.0f / 255.0f),
                              static_cast<float>(pixel_data[3]) * (1.0f / 255.0f));
                return true;
            }
            case EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB:
            {
                const Vector3f linear_rgb = SRGBToLinear(Vector3f(static_cast<float>(pixel_data[2]) * (1.0f / 255.0f),
                                                                  static_cast<float>(pixel_data[1]) * (1.0f / 255.0f),
                                                                  static_cast<float>(pixel_data[0]) * (1.0f / 255.0f)));
                color = Color(linear_rgb.x, linear_rgb.y, linear_rgb.z, static_cast<float>(pixel_data[3]) * (1.0f / 255.0f));
                return true;
            }
            case EALGFormat::kALGFormatR16_UNORM:
            {
                const u16 red = ReadUnaligned<u16>(pixel_data);
                color = Color(static_cast<float>(red) * (1.0f / 65535.0f), 0.0f, 0.0f, 1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR16_FLOAT:
            {
                color = Color(HalfToFloat(ReadUnaligned<u16>(pixel_data)), 0.0f, 0.0f, 1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR16G16_UNORM:
            {
                color = Color(static_cast<float>(ReadUnaligned<u16>(pixel_data + 0u)) * (1.0f / 65535.0f),
                              static_cast<float>(ReadUnaligned<u16>(pixel_data + sizeof(u16))) * (1.0f / 65535.0f),
                              0.0f,
                              1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR16G16_FLOAT:
            {
                color = Color(HalfToFloat(ReadUnaligned<u16>(pixel_data + 0u)),
                              HalfToFloat(ReadUnaligned<u16>(pixel_data + sizeof(u16))),
                              0.0f,
                              1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR16G16B16A16_UNORM:
            {
                color = Color(static_cast<float>(ReadUnaligned<u16>(pixel_data + 0u)) * (1.0f / 65535.0f),
                              static_cast<float>(ReadUnaligned<u16>(pixel_data + sizeof(u16))) * (1.0f / 65535.0f),
                              static_cast<float>(ReadUnaligned<u16>(pixel_data + sizeof(u16) * 2u)) * (1.0f / 65535.0f),
                              static_cast<float>(ReadUnaligned<u16>(pixel_data + sizeof(u16) * 3u)) * (1.0f / 65535.0f));
                return true;
            }
            case EALGFormat::kALGFormatR16G16B16A16_FLOAT:
            {
                color = Color(HalfToFloat(ReadUnaligned<u16>(pixel_data + 0u)),
                              HalfToFloat(ReadUnaligned<u16>(pixel_data + sizeof(u16))),
                              HalfToFloat(ReadUnaligned<u16>(pixel_data + sizeof(u16) * 2u)),
                              HalfToFloat(ReadUnaligned<u16>(pixel_data + sizeof(u16) * 3u)));
                return true;
            }
            case EALGFormat::kALGFormatR32_FLOAT:
            {
                color = Color(ReadUnaligned<float>(pixel_data), 0.0f, 0.0f, 1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR32G32_FLOAT:
            {
                color = Color(ReadUnaligned<float>(pixel_data + 0u), ReadUnaligned<float>(pixel_data + sizeof(float)), 0.0f, 1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR32G32B32_FLOAT:
            {
                color = Color(ReadUnaligned<float>(pixel_data + 0u),
                              ReadUnaligned<float>(pixel_data + sizeof(float)),
                              ReadUnaligned<float>(pixel_data + sizeof(float) * 2u),
                              1.0f);
                return true;
            }
            case EALGFormat::kALGFormatR32G32B32A32_FLOAT:
            {
                color = Color(ReadUnaligned<float>(pixel_data + 0u),
                              ReadUnaligned<float>(pixel_data + sizeof(float)),
                              ReadUnaligned<float>(pixel_data + sizeof(float) * 2u),
                              ReadUnaligned<float>(pixel_data + sizeof(float) * 3u));
                return true;
            }
            case EALGFormat::kALGFormatR10G10B10A2_UNORM:
            {
                const u32 packed = ReadUnaligned<u32>(pixel_data);
                color = Color(static_cast<float>(packed & 0x3FFu) * (1.0f / 1023.0f),
                              static_cast<float>((packed >> 10u) & 0x3FFu) * (1.0f / 1023.0f),
                              static_cast<float>((packed >> 20u) & 0x3FFu) * (1.0f / 1023.0f),
                              static_cast<float>((packed >> 30u) & 0x3u) * (1.0f / 3.0f));
                return true;
            }
            default:
                break;
            }

            return false;
        }
    }

#pragma region Texture
    //-----------------------------------------------------------------------TextureNew----------------------------------------------------------------------------------
    u16 Texture::MaxMipmapCount(u16 w, u16 h)
    {
        u16 lw = 1, lh = 1;
        while (w > 1)
        {
            w >>= 1;
            ++lw;
        }
        while (h > 1)
        {
            h >>= 1;
            ++lh;
        }
        //return std::min<u16>(std::min<u16>(lw, lh) + 1, 8);
        return std::max<u16>(lw, lh);
    }
    u16 Texture::MaxMipmapCount(u16 w, u16 h, u16 d)
    {
        u16 lw = 1, lh = 1, ld = 1;
        while (w != 1)
        {
            w >>= 1;
            ++lw;
        }
        while (h != 1)
        {
            h >>= 1;
            ++lh;
        }
        while (d != 1)
        {
            d >>= 1;
            ++ld;
        }
        //return std::min<u16>(std::min<u16>(std::min<u16>(lw, lh) + 1, ld), 8);
        return std::max<u16>(ld, std::max<u16>(lw, lh));
    }
    std::tuple<u16, u16> Texture::CalculateMipSize(u16 w, u16 h, u16 mip)
    {
        while (mip--)
        {
            w = std::max<u16>(1u, w >> 1);
            h = std::max<u16>(1u, h >> 1);
        }
        return std::make_tuple(w, h);
    }
    std::tuple<u16, u16, u16> Texture::CalculateMipSize(u16 w, u16 h, u16 d, u16 mip)
    {
        while (mip--)
        {
            w = std::max<u16>(1u, w >> 1);
            h = std::max<u16>(1u, h >> 1);
            d = std::max<u16>(1u, d >> 1);
        }
        return std::make_tuple(w, h, d);
    }
    bool Texture::IsValidSize(u16 w, u16 h, u16 mip, u16 in_w, u16 in_h)
    {
        while (mip--)
        {
            w >>= 1;
            h >>= 1;
        }
        return in_w <= w && in_h <= h;
    }
    bool Texture::IsValidSize(u16 w, u16 h, u16 d, u16 mip, u16 in_w, u16 in_h, u16 in_d)
    {
        while (mip--)
        {
            w >>= 1;
            h >>= 1;
            d >>= 1;
        }
        return in_w <= w && in_h <= h && in_d <= d;
    }

    Texture::Texture() : _mipmap_count(1), _pixel_format(EALGFormat::kALGFormatUNKOWN), _dimension(ETextureDimension::kUnknown),
                         _is_readble(false), _is_srgb(false), _pixel_size(0), _is_random_access(false)
    {
        _res_type = EGpuResType::kTexture;
    }
    void Texture::ApplyLease(const TextureLeaseDesc &lease)
    {
        auto metadata_lock = LockMetadata();
        _is_readble = lease._is_readable;
        _is_srgb = lease._is_srgb;
        if (auto *render_texture = dynamic_cast<RenderTexture *>(this))
            render_texture->SetAttachmentDesc(lease._attachment);
    }
    CpuPayloadUsage Texture::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Retained CPU pixel allocations and mip bookkeeping; excludes GPU texture allocation/views and upload pools");
        usage.AddString(_name);
        usage.AddVector(_pixel_data);
        usage.AddVector(_pixel_allocation_sizes);
        usage.AddBytes((_is_data_filled.size() + 7u) / 8u, (_is_data_filled.capacity() + 7u) / 8u);
        for (size_t index = 0u; index < _pixel_data.size(); ++index)
        {
            if (_pixel_data[index] == nullptr) continue;
            if (index >= _pixel_allocation_sizes.size())
                return CpuPayloadUsage::Unavailable("CPU pixel allocation has no retained allocation-size record");
            usage.AddBytes(_pixel_allocation_sizes[index], _pixel_allocation_sizes[index]);
        }
        return usage;
    }

    CpuPayloadUsage Texture2D::GetCpuPayloadUsage() const
    {
        auto usage = Texture::GetCpuPayloadUsage();
        if (!usage._available) return usage;
        usage._coverage_note = "Procedural mip allocations or canonical imported bytes plus texture/mip bookkeeping; excludes GPU/views";
        usage.AddVector(_imported_pixel_data);
        usage.AddVector(_imported_subresources);
        return usage;
    }

    void Texture::Release()
    {
        FlushBeforeMutation();
        auto metadata_lock = LockMetadata();
        ReleaseCpuData();
    }

    void Texture::FlushBeforeMutation()
    {
        // Constructors have no published handle. Destructors use ReleaseCpuData directly after retirement.
        if (Handle().IsValid() && g_pGfxContext != nullptr)
            g_pGfxContext->FlushPendingCommands();
    }

    void Texture::ReleaseCpuData()
    {
        _pixel_size = 0u;
        _pixel_format = EALGFormat::kALGFormatUNKOWN;
        _dimension = ETextureDimension::kUnknown;
        // GPU resource recreation preserves texture sampling authoring settings.
        _is_readble = false;
        _is_srgb = false;
        _is_random_access = false;
        _is_have_total_view = false;
        _is_data_filled.clear();
        SetCreatedFence(~u64(0));
        for (size_t i = 0; i < _pixel_data.size(); i++)
        {
            AL_FREE(_pixel_data[i]);
        }
        _pixel_data.clear();
        _pixel_allocation_sizes.clear();
    }
    Texture::~Texture()
    {
        auto metadata_lock = LockMetadata();
        ReleaseCpuData();
    }
    u16 Texture::CalculateViewIndex(ETextureViewType view_type, u16 mipmap, u16 array_slice) const
    {
        const u32 type = static_cast<u32>(view_type);
        const u64 index = static_cast<u64>(_mipmap_count) * array_slice + mipmap;
        const u64 limit = view_type == ETextureViewType::kSRV ? 9999u : 10000u;
        if (type > static_cast<u32>(ETextureViewType::kDSV) || mipmap >= _mipmap_count || index >= limit)
            throw std::invalid_argument("Texture view exceeds the legacy selector range; use a structured ViewHandle");
        return static_cast<u16>(type * 10000u + index);
    }
    u16 Texture::CalculateViewIndex(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice) const
    {
        if (face == ECubemapFace::kUnknown)
            return CalculateViewIndex(view_type, mipmap, array_slice);
        const u32 type = static_cast<u32>(view_type);
        const u32 face_index = static_cast<u32>(face);
        const u64 index = static_cast<u64>(_mipmap_count) * (static_cast<u64>(array_slice) * 6u + face_index - 1u) + mipmap;
        const u64 limit = view_type == ETextureViewType::kSRV ? 9999u : 10000u;
        if (type > static_cast<u32>(ETextureViewType::kDSV) || face_index < 1u || face_index > 6u || mipmap >= _mipmap_count || index >= limit)
            throw std::invalid_argument("Cube view exceeds the legacy selector range; use a structured ViewHandle");
        return static_cast<u16>(type * 10000u + index);
    }
    u16 Texture::CalculateSubResIndex(u16 mipmap, u16 depth_slice) const
    {
        u16 idx = _mipmap_count * depth_slice + mipmap;
        return idx;
    }
    u16 Texture::CalculateSubResIndex(ECubemapFace face, u16 mipmap, u16 depth_slice) const
    {
        if (face == ECubemapFace::kUnknown)
            return CalculateSubResIndex(mipmap, depth_slice);
        u16 idx = 6 * _mipmap_count * depth_slice + ((u16) face - 1) * _mipmap_count + mipmap;
        return idx;
    }
#pragma endregion

#pragma region Texture2D
    //-----------------------------------------------------------------------Texture2DNew----------------------------------------------------------------------------------

    Ref<Texture2D> Texture2D::Create(const TextureDesc &initializer)
    {
        return Create(MakeTextureCreateDesc(initializer));
    }

    Ref<Texture2D> Texture2D::Create(const TextureCreateDesc &initializer)
    {
        if (const auto *error = ValidateTextureCreateDesc(initializer)) throw std::invalid_argument(error);
        if (initializer._key._resource._dimension != RHI::ETextureDimension::k2D ||
            initializer._key._resource._array_layers != 1u || initializer._key._resource._cube_compatible ||
            initializer._key._resource._sample_count != 1u ||
            !RHI::HasAnyFlags(initializer._key._resource._usage, RHI::ETextureUsage::kSampled))
            throw std::invalid_argument("Texture2D requires a physical single-layer 2D resource");
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                return PublishGpuResource(AdoptGpuResource(new RHI::DX12::D3DTexture2D(initializer)));
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    Ref<Texture2D> Texture2D::Create(u16 w,u16 h,ETextureFormat format,bool is_mip,bool is_random_access)
    {
        TextureDesc initializer;
        initializer._width = w;
        initializer._height = h;
        initializer._format = ConvertTextureFormatToPixelFormat(format);
        initializer._mip_num = is_mip? Texture::MaxMipmapCount(w,h) : 1;
        initializer._is_random_access = is_random_access;
        return Texture2D::Create(initializer);
    }
    

    Texture2D::Texture2D(const TextureDesc &initializer) : Texture()
    {
        Construct(MakeTextureCreateDesc(initializer));
    }
    Texture2D::Texture2D(const TextureCreateDesc &initializer) : Texture()
    {
        Construct(initializer);
    }
    void Texture2D::ReCreate(const TextureDesc &initializer)
    {
        ReCreate(MakeTextureCreateDesc(initializer));
    }
    void Texture2D::ReCreate(const TextureCreateDesc &initializer)
    {
        // Drain before taking a resource lock: earlier upload/record jobs may need that same lock.
        Release();
        auto metadata_lock = LockMetadata();
        auto imported_pixel_data = std::move(_imported_pixel_data);
        auto imported_subresources = std::move(_imported_subresources);
        _mem_size.store(0u, std::memory_order_relaxed);
        Construct(initializer);
        if (!imported_subresources.empty())
            SetImportedPixelDataInternal(std::move(imported_pixel_data), std::move(imported_subresources));
    }

    void Texture2D::Release()
    {
        Texture::Release();
    }

    void Texture2D::Construct(const TextureCreateDesc &initializer)
    {
        if (const auto *error = ValidateTextureCreateDesc(initializer)) throw std::invalid_argument(error);
        const auto &physical = initializer._key._resource;
        if (physical._dimension != RHI::ETextureDimension::k2D || physical._array_layers != 1u || physical._cube_compatible)
            throw std::invalid_argument("Texture2D requires a physical single-layer 2D resource");
        if (physical._sample_count != 1u || !RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kSampled))
            throw std::invalid_argument("Texture2D wrapper requires single-sample sampled usage");
        if (physical._extent._width > 16384u || physical._extent._height > 16384u)
            throw std::invalid_argument("Texture2D extent exceeds device limits");
        _pool_key = NormalizeTexturePoolKey(initializer._key);
        if (RHI::FromPixelFormat(physical._format, _pixel_format) != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument("Texture2D format has no legacy CPU pixel mapping");
        _width = static_cast<u16>(physical._extent._width);
        _height = static_cast<u16>(physical._extent._height);
        _dimension = ETextureDimension::kTex2D;
        _mipmap_count = static_cast<u16>(physical._mip_levels);
        ApplyLease(initializer._lease);
        _pixel_size = GetPixelByteSize(_pixel_format);
        _pixel_data.resize(_mipmap_count);
        _pixel_allocation_sizes.resize(_mipmap_count);
        _is_data_filled.resize(_mipmap_count);
        _is_random_access = RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kStorage);
        _texel_size = Vector4f(1.0f / _width, 1.0f / _height, (f32) _width, (f32) _height);
        for (int i = 0; i < _pixel_data.size(); i++)
        {
            auto [w, h] = CalculateMipSize(_width, _height, i);
            u64 cur_mipmap_byte_size = std::max<u64>(w * h * _pixel_size,4u);
            _pixel_data[i] = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, cur_mipmap_byte_size);
            _pixel_allocation_sizes[i] = cur_mipmap_byte_size;
            memset(_pixel_data[i], 0, cur_mipmap_byte_size);
            _mem_size.fetch_add(cur_mipmap_byte_size, std::memory_order_relaxed);
        }
    }

    Texture2D::~Texture2D()
    {
        auto metadata_lock = LockMetadata();
        ReleaseCpuData();
    }

    void Texture2D::CreateView()
    {
        for (u16 j = 0; j < _mipmap_count; j++)
        {
            CreateView(ETextureViewType::kSRV, j);
            if (_is_random_access)
                CreateView(ETextureViewType::kUAV, j);
        }
    }


    void Texture2D::GenerateMipmap()
    {
        AL_ASSERT(true);
    }
    Color Texture2D::GetPixel32(u16 x, u16 y) const
    {
        return GetPixel(x, y);
    }

    Color Texture2D::GetPixel(u16 x, u16 y) const
    {
        Color color = Colors::kBlack;
        TryGetPixel(x, y, color);
        return color;
    }

    Color Texture2D::GetPixelBilinear(float u, float v) const
    {
        Color color = Colors::kBlack;
        TryGetPixelBilinear(u, v, color);
        return color;
    }

    bool Texture2D::TryGetPixel(u16 x, u16 y, Color &color) const
    {
        if (_pixel_size == 0u || x >= _width || y >= _height)
            return false;
        const auto bytes = TryGetCpuMipData(0u);
        if (bytes.empty())
            return false;
        const u8 *pixel_data = bytes.data() + (static_cast<u32>(y) * _width + x) * _pixel_size;
        return DecodeTexture2DPixel(*this, pixel_data, color);
    }

    bool Texture2D::TryGetPixelBilinear(float u, float v, Color &color) const
    {
        if (_width == 0u || _height == 0u)
            return false;

        const float x = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(_width - 1u);
        const float y = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(_height - 1u);
        const u16 x0 = static_cast<u16>(std::floor(x));
        const u16 y0 = static_cast<u16>(std::floor(y));
        const u16 x1 = std::min<u16>(static_cast<u16>(x0 + 1u), static_cast<u16>(_width - 1u));
        const u16 y1 = std::min<u16>(static_cast<u16>(y0 + 1u), static_cast<u16>(_height - 1u));
        const float tx = x - static_cast<float>(x0);
        const float ty = y - static_cast<float>(y0);

        Color c00 = Colors::kBlack;
        Color c10 = Colors::kBlack;
        Color c01 = Colors::kBlack;
        Color c11 = Colors::kBlack;
        if (!TryGetPixel(x0, y0, c00) ||
            !TryGetPixel(x1, y0, c10) ||
            !TryGetPixel(x0, y1, c01) ||
            !TryGetPixel(x1, y1, c11))
        {
            return false;
        }

        color = c00 * ((1.0f - tx) * (1.0f - ty)) +
                c10 * (tx * (1.0f - ty)) +
                c01 * ((1.0f - tx) * ty) +
                c11 * (tx * ty);
        return true;
    }

    std::span<const u8> Texture2D::TryGetCpuMipData(u16 mipmap) const
    {
        if (mipmap >= _mipmap_count || mipmap >= _is_data_filled.size() || !_is_data_filled[mipmap])
            return {};
        RHI::EPixelFormat format;
        RHI::FormatFootprint footprint;
        const auto [width, height] = CalculateMipSize(_width, _height, mipmap);
        if (RHI::ToPixelFormat(_pixel_format, format) != RHI::EFormatStatus::kSuccess ||
            RHI::CalculateFormatFootprint(format, width, height, 1u, footprint) != RHI::EFormatStatus::kSuccess)
            return {};
        if (!_imported_subresources.empty())
        {
            if (mipmap >= _imported_subresources.size())
                return {};
            const auto &subresource = _imported_subresources[mipmap];
            if (subresource._size != footprint._total_bytes || subresource._offset > _imported_pixel_data.size() ||
                subresource._size > _imported_pixel_data.size() - subresource._offset)
                return {};
            return {_imported_pixel_data.data() + subresource._offset, static_cast<size_t>(subresource._size)};
        }
        if (mipmap >= _pixel_data.size() || _pixel_data[mipmap] == nullptr || _pixel_size == 0u)
            return {};
        return {_pixel_data[mipmap], static_cast<size_t>(footprint._total_bytes)};
    }

    Ptr Texture2D::GetPixelData(u16 mipmap)
    {
        if (!_imported_subresources.empty())
        {
            const auto bytes = TryGetCpuMipData(mipmap);
            return bytes.empty() ? nullptr : const_cast<u8 *>(bytes.data());
        }
        if (IsValidMipmap(mipmap))
            return _pixel_data[mipmap];
        return nullptr;
    }

    void Texture2D::SetPixel(u16 x, u16 y, Color color, u16 mipmap)
    {
        auto metadata_lock = LockMetadata();
        if (_pixel_size == 0u)
            throw std::invalid_argument("Block-compressed CPU data requires an explicit imported subresource layout");
        auto *pixel_data = static_cast<u8 *>(GetPixelData(mipmap));
        if (mipmap >= _mipmap_count || pixel_data == nullptr)
            throw std::out_of_range("Texture2D SetPixel mip is outside available CPU pixel data");
        auto [w, h] = CalculateMipSize(_width, _height, mipmap);
        if (x >= w || y >= h) throw std::out_of_range("Texture2D SetPixel coordinates exceed the mip extent");
        EncodeTexturePixel(_pixel_format, color, pixel_data + (static_cast<u64>(y) * w + x) * _pixel_size);
        _is_data_filled[mipmap] = true;
    }

    void Texture2D::SetPixel32(u16 x, u16 y, Color32 color, u16 mipmap)
    {
        auto metadata_lock = LockMetadata();
        Color c = {
                color.r / 255.f,
                color.g / 255.f,
                color.b / 255.f,
                color.a / 255.f,
        };
        SetPixel(x, y, c, mipmap);
    }

    void Texture2D::SetPixelData(u8 *data, u16 mipmap, u64 offset)
    {
        auto metadata_lock = LockMetadata();
        if (_pixel_size == 0) throw std::invalid_argument("Block-compressed CPU data requires an explicit imported subresource layout");
        auto *pixel_data = static_cast<u8 *>(GetPixelData(mipmap));
        if (mipmap >= _mipmap_count || pixel_data == nullptr)
            throw std::out_of_range("Texture2D SetPixelData mip is outside available CPU pixel data");
        _is_data_filled[mipmap] = true;
        auto [w, h] = CalculateMipSize(_width, _height, mipmap);
        memcpy(pixel_data, data + offset, w * h * _pixel_size);
    }

    void Texture2D::UpdateRegion(u16 mipmap, u16 x, u16 y, u16 width, u16 height, std::span<const u8> bytes, u32 source_row_pitch)
    {
        if (mipmap != 0u || width == 0u || height == 0u || _pixel_size == 0u)
            throw std::invalid_argument("Texture2D region upload supports only nonempty uncompressed mip-zero regions");
        if (_mipmap_count != 1u)
            throw std::invalid_argument("Texture2D region upload requires a single-mip texture");
        const u64 row_bytes = static_cast<u64>(width) * _pixel_size;
        if (source_row_pitch < row_bytes ||
            static_cast<u64>(source_row_pitch) * (height - 1u) + row_bytes > bytes.size())
            throw std::invalid_argument("Texture2D region upload source layout is too small");
        {
            auto metadata_lock = LockMetadata();
            auto *pixel_data = static_cast<u8 *>(GetPixelData(mipmap));
            if (mipmap >= _mipmap_count || pixel_data == nullptr || mipmap >= _is_data_filled.size())
                throw std::out_of_range("Texture2D region upload mip has no CPU backing");
            const auto [mip_width, mip_height] = CalculateMipSize(_width, _height, mipmap);
            if (x > mip_width || width > mip_width - x || y > mip_height || height > mip_height - y)
                throw std::out_of_range("Texture2D region upload exceeds the mip extent");
            for (u16 row = 0u; row < height; ++row)
            {
                const auto *source = bytes.data() + static_cast<u64>(row) * source_row_pitch;
                auto *destination = pixel_data + (static_cast<u64>(y + row) * mip_width + x) * _pixel_size;
                memcpy(destination, source, static_cast<size_t>(row_bytes));
            }
            _is_data_filled[mipmap] = true;
        }

        auto *params = new Texture2DRegionUploadParams();
        params->_mipmap = mipmap;
        params->_x = x;
        params->_y = y;
        params->_width = width;
        params->_height = height;
        params->_source_row_pitch = source_row_pitch;
        params->_bytes.assign(bytes.begin(), bytes.end());
        GraphicsContext::Get().CreateResource(this, params);
    }

    void Texture2D::SetImportedPixelData(HeapVector<u8, EMemoryTag::kResource> pixel_data,
                                       HeapVector<TextureSubresourceData, EMemoryTag::kResource> subresources)
    {
        CpuDiagnosticScope diagnostic_scope("texture.cpu_staging");
        PROFILE_BLOCK_CPU("texture.cpu_staging");
        auto metadata_lock = LockMetadata();
        if (UploadRevision() != 0) throw std::invalid_argument("Imported texture layout must be set before the first GPU upload");
        SetImportedPixelDataInternal(std::move(pixel_data), std::move(subresources));
    }

    void Texture2D::SetImportedPixelDataInternal(HeapVector<u8, EMemoryTag::kResource> pixel_data,
                                                 HeapVector<TextureSubresourceData, EMemoryTag::kResource> subresources)
    {
        if (subresources.empty() || subresources.size() > MaxMipmapCount(_width, _height))
            throw std::invalid_argument("Imported texture requires an explicit nonempty mip chain within the full extent");
        RHI::EPixelFormat format;
        if (RHI::ToPixelFormat(_pixel_format, format) != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument("Imported texture pixel format is unsupported");
        u64 imported_size = 0;
        for (u16 mip = 0; mip < subresources.size(); ++mip)
        {
            const auto &subresource = subresources[mip];
            const auto [width, height] = CalculateMipSize(_width, _height, mip);
            RHI::FormatFootprint footprint;
            if (RHI::CalculateFormatFootprint(format, width, height, 1, footprint) != RHI::EFormatStatus::kSuccess ||
                subresource._size != footprint._total_bytes || subresource._offset > pixel_data.size() ||
                subresource._size > pixel_data.size() - subresource._offset)
                throw std::invalid_argument("Imported texture mip byte footprint or data range is invalid");
            imported_size += footprint._total_bytes;
        }
        const auto mip_count = static_cast<u16>(subresources.size());
        HeapVector<u8 *, EMemoryTag::kResource> empty_shadow(mip_count, nullptr);
        HeapVector<u64, EMemoryTag::kResource> empty_sizes(mip_count, 0u);
        HeapVector<bool, EMemoryTag::kResource> filled(mip_count, true);
        // Imported bytes are the canonical CPU/upload backing; the constructor's zero-filled shadows have no separate contents.
        for (auto *pixels : _pixel_data)
            AL_FREE(pixels);
        _pixel_data = std::move(empty_shadow);
        _pixel_allocation_sizes = std::move(empty_sizes);
        _mipmap_count = mip_count;
        _pool_key._resource._mip_levels = mip_count;
        _mem_size = imported_size;
        _imported_pixel_data = std::move(pixel_data);
        _imported_subresources = std::move(subresources);
        _is_data_filled = std::move(filled);
    }

    void Texture2D::EncodeToPng(const Path &path)
    {
        if (_pixel_format != EALGFormat::kALGFormatR8G8B8A8_UNORM && _pixel_format != EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB)
            throw std::invalid_argument("PNG encoding requires RGBA8 UNORM or sRGB CPU pixel data");
        const auto *pixel_data = static_cast<const u8 *>(GetPixelData(0u));
        if (pixel_data == nullptr || _is_data_filled.empty())
            throw std::invalid_argument("PNG encoding requires filled CPU pixel data");
        AL_ASSERT(_is_data_filled[0]);
        stbi_write_png(path.string().c_str(), _width, _height, 4, pixel_data, _width * 4);
    }
#pragma endregion
    //-----------------------------------------------------------------------Texture2DNew----------------------------------------------------------------------------------

#pragma region CubeMap
    Ref<CubeMap> CubeMap::Create(u16 width, bool mipmap_chain, ETextureFormat format, bool linear, bool random_access)
    {
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                return PublishGpuResource(AdoptGpuResource(new RHI::DX12::D3DCubeMap(width, mipmap_chain, format, linear, random_access)));
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    //-----------------------------------------------------------------------CubeMap----------------------------------------------------------------------------------
    CubeMap::CubeMap(u16 width, bool mipmap_chain, ETextureFormat format, bool linear, bool random_access)
        : Texture()
    {
        const auto pixel_format = ConvertTextureFormatToPixelFormat(format);
        RHI::EPixelFormat physical_format;
        if (width > 16384 || RHI::ToPixelFormat(pixel_format, physical_format) != RHI::EFormatStatus::kSuccess ||
            (GetPixelByteSize(pixel_format) == 0u && !RHI::GetFormatInfo(physical_format)._is_compressed))
            throw std::invalid_argument("Legacy CPU CubeMap requires a supported pixel/block format and valid extent");
        if (random_access && RHI::GetFormatInfo(physical_format)._is_compressed)
            throw std::invalid_argument("Compressed CubeMap does not support random access");
        _width = std::max<u16>(width, 1u);
        _height = _width;
        _pixel_format = pixel_format;
        _format = format;
        _mipmap_count = mipmap_chain ? MaxMipmapCount(_width, _width) : 1;
        _is_readble = false;
        _is_srgb = linear;
        _pixel_size = GetPixelByteSize(_pixel_format);
        _pixel_data.resize(_mipmap_count * 6);
        _pixel_allocation_sizes.resize(_mipmap_count * 6);
        _is_data_filled.assign(_mipmap_count * 6u, false);
        _is_random_access = random_access;
        _dimension = ETextureDimension::kCube;
        _pool_key._resource._format = physical_format;
        _pool_key._resource._extent = {_width, _height, 1u};
        _pool_key._resource._dimension = RHI::ETextureDimension::k2D;
        _pool_key._resource._array_layers = 6u;
        _pool_key._resource._mip_levels = _mipmap_count;
        _pool_key._resource._sample_count = 1u;
        _pool_key._resource._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
        if (random_access) _pool_key._resource._usage |= RHI::ETextureUsage::kStorage;
        _pool_key._resource._cube_compatible = true;
        for (u16 face = 0; face < 6; ++face)
        {
            for (u16 mipmap = 0; mipmap < _mipmap_count; ++mipmap)
            {
                auto [w, h] = Texture::CalculateMipSize(_width, _width, mipmap);
                RHI::FormatFootprint footprint;
                if (RHI::CalculateFormatFootprint(physical_format, w, h, 1u, footprint) != RHI::EFormatStatus::kSuccess)
                    throw std::invalid_argument("CubeMap mip byte footprint is invalid");
                // Keep the legacy minimum allocation for small uncompressed mips; BC storage always occupies whole blocks.
                const u64 cur_mipmap_byte_size = std::max<u64>(footprint._total_bytes, 4u);
                _pixel_data[face * _mipmap_count + mipmap] =
                    AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, cur_mipmap_byte_size);
                _pixel_allocation_sizes[face * _mipmap_count + mipmap] = cur_mipmap_byte_size;
                memset(_pixel_data[face * _mipmap_count + mipmap], 0, cur_mipmap_byte_size);
                _mem_size.fetch_add(cur_mipmap_byte_size, std::memory_order_relaxed);
            }
        }
    }

    CubeMap::~CubeMap()
    {
    }

    Color CubeMap::GetPixel32(ECubemapFace face, u16 x, u16 y)
    {
        return Color();
    }

    Color CubeMap::GetPixel(ECubemapFace face, u16 x, u16 y)
    {
        return Color();
    }

    Ptr CubeMap::GetPixelData(ECubemapFace face, u16 mipmap)
    {
        const auto face_index = static_cast<u32>(face);
        if (face_index < 1 || face_index > 6 || mipmap >= _mipmap_count) return nullptr;
        const auto index = (face_index - 1u) * _mipmap_count + mipmap;
        return index < _pixel_data.size() ? _pixel_data[index] : nullptr;
    }

    std::span<const u8> CubeMap::TryGetCpuMipData(ECubemapFace face, u16 mipmap) const
    {
        const auto face_index = static_cast<u32>(face);
        if (face_index < 1u || face_index > 6u || mipmap >= _mipmap_count)
            return {};
        const size_t index = size_t(face_index - 1u) * _mipmap_count + mipmap;
        if (index >= _pixel_data.size() || index >= _is_data_filled.size() || !_is_data_filled[index] || _pixel_data[index] == nullptr)
            return {};
        const auto [width, height] = CalculateMipSize(_width, _width, mipmap);
        RHI::EPixelFormat format;
        RHI::FormatFootprint footprint;
        if (RHI::ToPixelFormat(_pixel_format, format) != RHI::EFormatStatus::kSuccess ||
            RHI::CalculateFormatFootprint(format, width, height, 1u, footprint) != RHI::EFormatStatus::kSuccess)
            return {};
        return {_pixel_data[index], static_cast<size_t>(footprint._total_bytes)};
    }

    void CubeMap::SetPixel(ECubemapFace face, u16 x, u16 y, Color color, u16 mipmap)
    {
        if (_pixel_size == 0u) throw std::invalid_argument("Compressed CubeMap requires complete block data, not per-pixel writes");
        auto *pixel_data = static_cast<u8 *>(GetPixelData(face, mipmap));
        if (pixel_data == nullptr) throw std::out_of_range("CubeMap SetPixel face or mip is outside available CPU pixel data");
        auto [w, h] = Texture::CalculateMipSize(_width, _width, mipmap);
        if (x >= w || y >= h) throw std::out_of_range("CubeMap SetPixel coordinates exceed the mip extent");
        EncodeTexturePixel(_pixel_format, color, pixel_data + (static_cast<u64>(y) * w + x) * _pixel_size);
        _is_data_filled[(static_cast<u32>(face) - 1u) * _mipmap_count + mipmap] = true;
    }

    void CubeMap::SetPixel32(ECubemapFace face, u16 x, u16 y, Color32 color, u16 mipmap)
    {
        Color c = {
                color.r / 255.f,
                color.g / 255.f,
                color.b / 255.f,
                color.a / 255.f,
        };
        SetPixel(face, x, y, c, mipmap);
    }

    void CubeMap::SetPixelData(ECubemapFace face, u8 *data, u16 mipmap, u64 offset)
    {
        auto *pixel_data = static_cast<u8 *>(GetPixelData(face, mipmap));
        if (pixel_data == nullptr || data == nullptr) throw std::invalid_argument("CubeMap SetPixelData requires a valid face, mip and source");
        const auto [width, height] = Texture::CalculateMipSize(_width, _width, mipmap);
        RHI::EPixelFormat format;
        RHI::FormatFootprint footprint;
        if (RHI::ToPixelFormat(_pixel_format, format) != RHI::EFormatStatus::kSuccess ||
            RHI::CalculateFormatFootprint(format, width, height, 1u, footprint) != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument("CubeMap SetPixelData mip byte footprint is invalid");
        memcpy(pixel_data, data + offset, static_cast<size_t>(footprint._total_bytes));
        _is_data_filled[(static_cast<u32>(face) - 1u) * _mipmap_count + mipmap] = true;
    }
#pragma endregion
    //-----------------------------------------------------------------------CubeMap----------------------------------------------------------------------------------

#pragma region Texture3D
    //----------------------------------------------------------Texture3D---------------------------------------------------------------------
    Ref<Texture3D> Texture3D::Create(const TextureDesc &initializer)
    {
        return Create(MakeTexture3DCreateDesc(initializer));
    }

    Ref<Texture3D> Texture3D::Create(const TextureCreateDesc &initializer)
    {
        if (const auto *error = ValidateTextureCreateDesc(initializer)) throw std::invalid_argument(error);
        if (initializer._key._resource._dimension != RHI::ETextureDimension::k3D)
            throw std::invalid_argument("Texture3D requires a physical 3D resource");
        if (!RHI::HasAnyFlags(initializer._key._resource._usage, RHI::ETextureUsage::kSampled))
            throw std::invalid_argument("Texture3D wrapper requires sampled usage");
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                return PublishGpuResource(AdoptGpuResource(new RHI::DX12::D3DTexture3D(initializer)));
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }
    Texture3D::Texture3D(const TextureDesc &initializer) : Texture3D(MakeTexture3DCreateDesc(initializer)) {}
    Texture3D::Texture3D(const TextureCreateDesc &initializer) : Texture()
    {
        if (const auto *error = ValidateTextureCreateDesc(initializer)) throw std::invalid_argument(error);
        const auto &physical = initializer._key._resource;
        if (physical._dimension != RHI::ETextureDimension::k3D)
            throw std::invalid_argument("Texture3D requires a physical 3D resource");
        if (!RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kSampled))
            throw std::invalid_argument("Texture3D wrapper requires sampled usage");
        if (physical._extent._width > 2048u || physical._extent._height > 2048u || physical._extent._depth > 2048u)
            throw std::invalid_argument("Texture3D extent exceeds device limits");
        _pool_key = NormalizeTexturePoolKey(initializer._key);
        if (RHI::FromPixelFormat(physical._format, _pixel_format) != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument("Texture3D format has no legacy CPU pixel mapping");
        _width = static_cast<u16>(physical._extent._width);
        _height = static_cast<u16>(physical._extent._height);
        _depth = static_cast<u16>(physical._extent._depth);
        _dimension = ETextureDimension::kTex3D;
        _mipmap_count = static_cast<u16>(physical._mip_levels);
        ApplyLease(initializer._lease);
        _pixel_size = GetPixelByteSize(_pixel_format);
        _pixel_data.resize(_mipmap_count);
        _pixel_allocation_sizes.resize(_mipmap_count);
        _is_data_filled.resize(_mipmap_count);
        _is_random_access = RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kStorage);
        _is_render_tex = false;
        for (int i = 0; i < _pixel_data.size(); i++)
        {
            auto [w, h, d] = Texture::CalculateMipSize(_width, _height, _depth, i);
            u64 cur_mipmap_byte_size = std::max<u64>(static_cast<u64>(w) * h * d * _pixel_size, 4u);
            _pixel_data[i] = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, cur_mipmap_byte_size);
            _pixel_allocation_sizes[i] = cur_mipmap_byte_size;
            memset(_pixel_data[i], 0, cur_mipmap_byte_size);
            _mem_size.fetch_add(cur_mipmap_byte_size, std::memory_order_relaxed);
        }
    }

    Texture3D::~Texture3D()
    {
    }

    void Texture3D::GenerateMipmap()
    {
        AL_ASSERT(true);
    }

    void Texture3D::CreateView()
    {
        for (u16 i = 0; i < _mipmap_count; i++)
        {
            CreateView(Texture::ETextureViewType::kSRV, i, -1);
            if (_is_random_access)
                CreateView(Texture::ETextureViewType::kUAV, i, -1);
        }
    }

    Color Texture3D::GetPixel32(u16 x, u16 y, u16 z)
    {
        return Color();
    }

    Color Texture3D::GetPixel(u16 x, u16 y, u16 z)
    {
        return Color();
    }

    Color Texture3D::GetPixelTrilinear(f32 u, f32 v, f32 w)
    {
        return Color();
    }

    Ptr Texture3D::GetPixelData(u16 mipmap)
    {
        if (IsValidMipmap(mipmap))
            return _pixel_data[mipmap];
        return nullptr;
    }

    void Texture3D::SetPixel(u16 x, u16 y, u16 z, Color color, u16 mipmap)
    {
        auto metadata_lock = LockMetadata();
        if (mipmap >= _mipmap_count || mipmap >= _pixel_data.size() || _pixel_data[mipmap] == nullptr)
            throw std::out_of_range("Texture3D SetPixel mip is outside available CPU pixel data");
        auto [w, h, d] = CalculateMipSize(_width, _height, _depth, mipmap);
        if (x >= w || y >= h || z >= d) throw std::out_of_range("Texture3D SetPixel coordinates exceed the mip extent");
        EncodeTexturePixel(_pixel_format, color, _pixel_data[mipmap] + ((static_cast<u64>(z) * h + y) * w + x) * _pixel_size);
        _is_data_filled[mipmap] = true;
    }

    void Texture3D::SetPixel32(u16 x, u16 y, u16 z, Color32 color, u16 mipmap)
    {
        auto metadata_lock = LockMetadata();
        Color c = Color(color.r / 255.f, color.g / 255.f, color.b / 255.f, color.a / 255.f);
        SetPixel(x, y, z, c, mipmap);
    }

    void Texture3D::SetPixelData(u8 *data, u16 mipmap, u64 offset)
    {
        auto metadata_lock = LockMetadata();
        AL_ASSERT(mipmap < _mipmap_count);
        _is_data_filled[mipmap] = true;
        auto [w, h, d] = CalculateMipSize(_width, _height, _depth, mipmap);
        memcpy(_pixel_data[mipmap], data + offset, w * _pixel_size * h * d);
    }
#pragma endregion
    //----------------------------------------------------------Texture3D---------------------------------------------------------------------

#pragma region RenderTexture
    static RTHash ConstructRTHash(const RHI::TextureDesc &desc) { return RTHash(RHI::CanonicalTextureHash(desc)); }
    //----------------------------------------------------------RenderTexture---------------------------------------------------------------------
    Ref<RenderTexture> RenderTexture::Create(u16 width, u16 height, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access)
    {
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                TextureDesc desc;
                desc._width = width;
                desc._height = height;
                desc._format = ResolveRenderTexturePixelFormat(format, linear, random_access);
                desc._dimension = ETextureDimension::kTex2D;
                desc._mip_num = mipmap_chain ? MaxMipmapCount(width, height) : 1;
                desc._is_random_access = random_access;
                desc._is_linear = linear;
                desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
                desc._is_color_target = !desc._is_depth_target;
                auto rt = AdoptGpuResource(new RHI::DX12::D3DRenderTexture(desc));
                rt->Name(name);
                rt->Apply();
                return rt;
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    Ref<RenderTexture> RenderTexture::Create(u16 width, u16 height, u16 array_slice, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access)
    {
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                TextureDesc desc;
                desc._width = width;
                desc._height = height;
                desc._format = ResolveRenderTexturePixelFormat(format, linear, random_access);
                desc._array_size = array_slice;
                desc._dimension = ETextureDimension::kTex2DArray;
                desc._mip_num = mipmap_chain ? MaxMipmapCount(width, height) : 1;
                desc._is_random_access = random_access;
                desc._is_linear = linear;
                desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
                desc._is_color_target = !desc._is_depth_target;
                auto rt = AdoptGpuResource(new RHI::DX12::D3DRenderTexture(desc));
                rt->Name(name);
                rt->Apply();
                return rt;
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    Ref<RenderTexture> RenderTexture::Create(u16 width, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access)
    {
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                TextureDesc desc;
                desc._width = width;
                desc._height = width;
                desc._format = ResolveRenderTexturePixelFormat(format, linear, random_access);
                desc._dimension = ETextureDimension::kCube;
                desc._mip_num = mipmap_chain ? MaxMipmapCount(width, width) : 1;
                desc._is_random_access = random_access;
                desc._is_linear = linear;
                desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
                desc._is_color_target = !desc._is_depth_target;
                auto rt = AdoptGpuResource(new RHI::DX12::D3DRenderTexture(desc));
                rt->Name(name);
                rt->Apply();
                return rt;
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    Ref<RenderTexture> RenderTexture::Create(const TextureDesc& desc, String name)
    {
        return Create(MakeRenderTextureCreateDesc(desc), std::move(name));
    }

    Ref<RenderTexture> RenderTexture::Create(const TextureCreateDesc &desc, String name)
    {
        if (const auto *error = ValidateTextureCreateDesc(desc)) throw std::invalid_argument(error);
        const auto usage = desc._key._resource._usage;
        if (!RHI::HasAnyFlags(usage, RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment))
            throw std::invalid_argument("RenderTexture requires a physical attachment usage");
        if (desc._key._resource._dimension != RHI::ETextureDimension::k2D || desc._key._resource._sample_count != 1u ||
            !RHI::HasAnyFlags(usage, RHI::ETextureUsage::kSampled))
            throw std::invalid_argument("RenderTexture wrapper requires a physical 2D resource");
        const auto &resource = desc._key._resource;
        if (resource._extent._depth != 1u || resource._array_layers > UINT16_MAX || resource._mip_levels > UINT16_MAX ||
            (resource._cube_compatible && (desc._key._single_group_array || resource._array_layers > 6u) && resource._mip_levels != 1u))
            throw std::invalid_argument("RenderTexture physical array, mip or CubeArray shape exceeds wrapper support");
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                auto rt = AdoptGpuResource(new RHI::DX12::D3DRenderTexture(desc));
                rt->Name(name);
                rt->Apply();
                return rt;
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    Ref<RenderTexture> RenderTexture::Create(u16 width, String name, ERenderTargetFormat format, u16 array_slice, bool linear, bool random_access)
    {
        switch (Renderer::GetAPI())
        {
            case RendererAPI::ERenderAPI::kNone:
                AL_ASSERT_MSG(false, "None render api used!");
                return nullptr;
            case RendererAPI::ERenderAPI::kDirectX12:
            {
                TextureDesc desc;
                desc._width = width;
                desc._height = width;
                desc._format = ResolveRenderTexturePixelFormat(format, linear, random_access);
                desc._array_size = array_slice;
                desc._dimension = ETextureDimension::kCubeArray;
                desc._mip_num = 0;
                desc._is_random_access = random_access;
                desc._is_linear = linear;
                desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
                desc._is_color_target = !desc._is_depth_target;
                auto rt = AdoptGpuResource(new RHI::DX12::D3DRenderTexture(desc));
                rt->Name(name);
                rt->Apply();
                return rt;
            }
        }
        AL_ASSERT_MSG(false, "Unsupport render api!");
        return nullptr;
    }

    RTHandle RenderTexture::GetTempRT(u16 width, u16 height, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access)
    {
        TextureDesc desc;
        desc._width = width;
        desc._height = height;
        desc._format = ResolveRenderTexturePixelFormat(format, linear, random_access);
        desc._mip_num = mipmap_chain ? MaxMipmapCount(width, height) : 1;
        desc._is_random_access = random_access;
        desc._is_linear = linear;
        desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
        desc._is_color_target = !desc._is_depth_target;
        return GetTempRT(desc, name);
    }
    RTHandle RenderTexture::GetTempRT(u16 width, u16 height,String name,ERenderTargetFormat format,ELoadStoreAction load_action)
    {
        TextureDesc desc;
        desc._width = width;
        desc._height = height;
        desc._format = ConvertRenderTextureFormatToPixelFormat(format);
        desc._mip_num = 1u;
        desc._is_random_access = false;
        desc._is_linear = true;
        desc._load = load_action;
        desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
        desc._is_color_target = !desc._is_depth_target;
        return GetTempRT(desc, name);
    }

    RTHandle RenderTexture::GetTempRT(const TextureDesc& desc, String name)
    {
        return GetTempRT(MakeRenderTextureCreateDesc(desc), std::move(name));
    }

    RTHandle RenderTexture::GetTempRT(const TextureCreateDesc &input, String name)
    {
        FrameTicket owner;
        if (g_pGfxContext != nullptr && !g_pGfxContext->IsFrontendOwnerThread())
            throw std::logic_error("Temporary RT acquisition on a frontend job requires its captured frame ticket");
        if (auto *manager = FrameResourceManager::TryGet())
            owner = manager->TryCaptureActiveProducingTicket();
        return GetTempRT(owner, input, std::move(name));
    }

    RTHandle RenderTexture::GetTempRT(const FrameTicket &owner, u16 width, u16 height, String name, ERenderTargetFormat format,
                                    bool mipmap_chain, bool linear, bool random_access)
    {
        TextureDesc desc;
        desc._width = width;
        desc._height = height;
        desc._format = ResolveRenderTexturePixelFormat(format, linear, random_access);
        desc._mip_num = mipmap_chain ? MaxMipmapCount(width, height) : 1u;
        desc._is_random_access = random_access;
        desc._is_linear = linear;
        desc._is_depth_target = format == ERenderTargetFormat::kDepth || format == ERenderTargetFormat::kShadowMap;
        desc._is_color_target = !desc._is_depth_target;
        return GetTempRT(owner, MakeRenderTextureCreateDesc(desc), std::move(name));
    }

    RTHandle RenderTexture::GetTempRT(const FrameTicket &owner, const TextureCreateDesc &input, String name)
    {
        if (!owner.IsValid() && g_pGfxContext != nullptr && !g_pGfxContext->IsFrontendOwnerThread())
            throw std::logic_error("Standalone temporary RTs require Main; joined jobs must carry a valid producing ticket");
        if (owner.IsValid())
        {
            auto *manager = FrameResourceManager::TryGet();
            if (manager == nullptr)
                throw std::logic_error("Temporary RT frame owner is unavailable");
            const auto state = manager->CaptureSlotState(owner);
            if (state._sealed || state._cpu_complete || state._failed)
                throw std::logic_error("Temporary RT acquisition requires its producing frame ticket");
        }
        auto desc = input;
        desc._key = NormalizeTexturePoolKey(desc._key);
        if (const auto *error = ValidateTextureCreateDesc(desc))
            throw std::invalid_argument(error);
        if (!RHI::HasAnyFlags(desc._key._resource._usage, RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment))
            throw std::invalid_argument("Temporary RenderTexture requires an attachment usage");
        const RTHash rt_hash = ConstructRTHash(desc._key._resource);
        auto rt = g_pRenderTexturePool->GetByIDHash(rt_hash, desc._key, owner);
        if (rt.has_value())
        {
            auto *texture = g_pRenderTexturePool->Get(RTHandle(rt.value()));
            if (texture == nullptr)
                throw std::logic_error("Temporary RenderTexture pool returned a stale handle");
            texture->ApplyLease(desc._lease);
            return RTHandle(rt.value());
        }
        auto new_rt = Create(desc, name);
        return RTHandle(g_pRenderTexturePool->Add(rt_hash, desc._key, std::move(new_rt), owner));
    }
    void RenderTexture::ReleaseTempRT(RTHandle handle)
    {
        if (RTHandle::Valid(handle))
            g_pRenderTexturePool->ReleaseRT(handle);
    }

    RenderTexture::RenderTexture(const TextureDesc &desc) : RenderTexture(MakeRenderTextureCreateDesc(desc)) {}

    RenderTexture::RenderTexture(const TextureCreateDesc &desc) : Texture()
    {
        if (const auto *error = ValidateTextureCreateDesc(desc)) throw std::invalid_argument(error);
        const auto &physical = desc._key._resource;
        if (physical._dimension != RHI::ETextureDimension::k2D || physical._extent._width > 16384u || physical._extent._height > 16384u)
            throw std::invalid_argument("RenderTexture requires a supported physical 2D resource");
        if (physical._extent._depth != 1u || physical._array_layers > UINT16_MAX || physical._mip_levels > UINT16_MAX ||
            (physical._cube_compatible && (desc._key._single_group_array || physical._array_layers > 6u) && physical._mip_levels != 1u))
            throw std::invalid_argument("RenderTexture physical array, mip or CubeArray shape exceeds wrapper support");
        if (!RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment))
            throw std::invalid_argument("RenderTexture requires a physical attachment usage");
        if (physical._sample_count != 1u || !RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kSampled))
            throw std::invalid_argument("RenderTexture wrapper requires single-sample sampled attachment usage");
        _pool_key = NormalizeTexturePoolKey(desc._key);
        if (RHI::FromPixelFormat(physical._format, _pixel_format) != RHI::EFormatStatus::kSuccess)
            throw std::invalid_argument("RenderTexture format has no legacy view mapping");
        _width = static_cast<u16>(physical._extent._width);
        _height = static_cast<u16>(physical._extent._height);
        _depth = static_cast<u16>(physical._extent._depth);
        _dimension = TextureDimensionFromPoolKey(_pool_key);
        _slice_num = physical._cube_compatible
            ? static_cast<u16>(_pool_key._single_group_array || physical._array_layers > 6u ? physical._array_layers / 6u : 0u)
            : static_cast<u16>(_dimension == ETextureDimension::kTex2DArray ? physical._array_layers : 0u);
        _mipmap_count = static_cast<u16>(physical._mip_levels);
        ApplyLease(desc._lease);
        _pixel_size = GetPixelByteSize(_pixel_format);
        _is_random_access = RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kStorage);
        _texel_size = Vector4f(1.0f / _width, 1.0f / _height, (f32) _width, (f32) _height);
        _depth_bit = RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kDepthStencilAttachment) ? 32u : 0u;
        u16 slice_num = 1;
        if (_dimension == ETextureDimension::kTex2DArray)
            slice_num = static_cast<u16>(physical._array_layers);
        else if (physical._cube_compatible)
            slice_num = static_cast<u16>(physical._array_layers);
        else if (_dimension == ETextureDimension::kCube)
            slice_num = 6;
        else {};
        for (int i = 0; i < _mipmap_count; i++)
        {
            auto [w, h, d] = CalculateMipSize(_width, _height, _depth, i);
            u64 cur_mipmap_byte_size = std::max<u64>(w * h * _pixel_size, 4u);
            _mem_size.fetch_add(cur_mipmap_byte_size, std::memory_order_relaxed);
        }
        _mem_size.store(_mem_size.load(std::memory_order_relaxed) * slice_num, std::memory_order_relaxed);
        s_render_texture_gpu_mem_usage.fetch_add(GetSize(), std::memory_order_relaxed);
        g_pRenderTexturePool->Register(this);
        _res_type = EGpuResType::kRenderTexture;
        _clear_color = desc._lease._attachment._clear_color;
        _clear_depth = desc._lease._attachment._clear_depth;
    }

    void RenderTexture::CreateView()
    {
        u16 view_slice_count = std::max<u16>(1, _slice_num);
        if (_dimension == ETextureDimension::kTex2D || _dimension == ETextureDimension::kTex2DArray)
        {
            for (u16 i = 0; i < view_slice_count; i++)
            {
                for (u16 j = 0; j < _mipmap_count; j++)
                {
                    if (_depth_bit > 0)
                        CreateView(ETextureViewType::kDSV, j, i);
                    else
                        CreateView(ETextureViewType::kRTV, j, i);
                    CreateView(ETextureViewType::kSRV, j, i);
                    if (_is_random_access)
                        CreateView(ETextureViewType::kUAV, j, i);
                }
            }
        }
        else if (_dimension == ETextureDimension::kCube || _dimension == ETextureDimension::kCubeArray)
        {
            for (u16 i = 0; i < view_slice_count; i++)
            {
                for (u16 j = 1; j <= 6; j++)
                {
                    for (u16 k = 0; k < _mipmap_count; k++)
                    {
                        if (_depth_bit > 0)
                            CreateView(ETextureViewType::kDSV, (ECubemapFace) j, k, i);
                        else
                            CreateView(ETextureViewType::kRTV, (ECubemapFace) j, k, i);
                        CreateView(ETextureViewType::kSRV, (ECubemapFace) j, k, i);
                        if (_is_random_access)
                            CreateView(ETextureViewType::kUAV, (ECubemapFace) j, k, i);
                    }
                }
            }
        }
        else
        {
            AL_ASSERT(true);
        }
    }

    void RenderTexture::GenerateMipmap()
    {
        AL_ASSERT(true);
    }

    RenderTexture::~RenderTexture()
    {
        s_render_texture_gpu_mem_usage.fetch_sub(GetSize(), std::memory_order_relaxed);
        if (g_pRenderTexturePool)
            g_pRenderTexturePool->UnRegister(ID());
    }
#pragma endregion

    //----------------------------------------------------------RenderTexture-------------------------------------------------------------------------

#pragma region RenderTexturePool
    RenderTexturePool::~RenderTexturePool()
    {
        // Context teardown has drained CPU/GPU users. Resource destructors may unregister from this pool.
        RTPool retired;
        {
            std::lock_guard lock(_mutex);
            retired.swap(_pool);
            _lut_pool.clear();
            _persistent_rts.clear();
        }
    }

    ObjectId RenderTexturePool::Add(RTHash hash, const TexturePoolKey &key, Ref<RenderTexture> rt, const FrameTicket &owner)
    {
        if (rt == nullptr)
            throw std::invalid_argument("Temporary RT lease requires a physical resource");
        RTInfo info{};
        info._id = rt->ID();
        info._lease_id = AllocateObjectId();
        info._rt = std::move(rt);
        info._key = NormalizeTexturePoolKey(key);
        info._owner = owner;
        info._last_access = std::chrono::steady_clock::now();
        std::lock_guard lock(_mutex);
        for (const auto &entry : _pool)
            if (entry.second._id == info._id)
                throw std::logic_error("Physical RT is already registered in this temporary pool");
        const auto it = _pool.emplace(hash, std::move(info));
        try
        {
            _lut_pool.emplace(it->second._lease_id, &it->second);
        }
        catch (...)
        {
            info._rt = std::move(it->second._rt);
            _pool.erase(it);
            throw;
        }
        return it->second._lease_id;
    }

    std::optional<ObjectId> RenderTexturePool::GetByIDHash(RTHash hash, const TexturePoolKey &key, const FrameTicket &owner)
    {
        const u64 completed_fence = g_pGfxContext != nullptr ? g_pGfxContext->GetFenceValueGPU() : 0u;
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(_mutex);
        const auto range = _pool.equal_range(hash);
        for (auto it = range.first; it != range.second; ++it)
        {
            auto &info = it->second;
            if (!TexturePoolKeyEqual{}(info._key, key) || info._rt == nullptr || !IsComplete(info, completed_fence))
                continue;
            const ObjectId lease_id = AllocateObjectId();
            // Insert first so allocation failure leaves the original, completed lease intact.
            _lut_pool.emplace(lease_id, &info);
            _lut_pool.erase(info._lease_id);
            info._lease_id = lease_id;
            info._is_available = false;
            info._owner = owner;
            info._fence_value = 0u;
            info._cpu_complete = false;
            info._submitted = false;
            info._pending_submit_count = 0u;
            info._failed = false;
            info._sealed = false;
            info._last_access = now;
            return lease_id;
        }
        return {};
    }

    bool RenderTexturePool::IsComplete(const RTInfo &info, u64 completed_fence)
    {
        return info._is_available && info._cpu_complete && !info._failed && info._pending_submit_count == 0u && completed_fence != ~u64(0) &&
               (!info._submitted || (info._fence_value != 0u && completed_fence >= info._fence_value));
    }

    RenderTexturePool::RTInfo &RenderTexturePool::RequireLease(RTHandle handle)
    {
        const auto it = _lut_pool.find(handle._id);
        if (it == _lut_pool.end() || it->second->_lease_id != handle._id)
            throw std::logic_error("Temporary RT lease is stale or belongs to another pool");
        return *it->second;
    }

    RenderTexture *RenderTexturePool::Get(RTHandle handle)
    {
        std::lock_guard lock(_mutex);
        const auto it = _lut_pool.find(handle._id);
        return it != _lut_pool.end() && !it->second->_sealed && !it->second->_cpu_complete && !it->second->_failed
            ? it->second->_rt.get() : nullptr;
    }

    void RenderTexturePool::ReleaseRT(RTHandle handle)
    {
        if (!RTHandle::Valid(handle))
            return;
        std::lock_guard lock(_mutex);
        auto &info = RequireLease(handle);
        if (info._is_available)
            throw std::logic_error("Temporary RT lease was already returned");
        // Frontend return is not evidence of CPU retirement or any submission fence.
        info._is_available = true;
    }

    void RenderTexturePool::MarkRTSubmissionStarted(RTHandle handle)
    {
        std::lock_guard lock(_mutex);
        auto &info = RequireLease(handle);
        if (info._failed || info._cpu_complete || info._pending_submit_count == ~u32(0))
            throw std::logic_error("Temporary RT submission cannot begin after retirement/failure or overflow");
        ++info._pending_submit_count;
    }

    void RenderTexturePool::ReleaseSubmittedRT(RTHandle handle, u64 submitted_fence)
    {
        if (submitted_fence == 0u || submitted_fence == ~u64(0))
            throw std::invalid_argument("Temporary RT submission requires its actual queue fence");
        std::lock_guard lock(_mutex);
        auto &info = RequireLease(handle);
        if (info._failed || info._cpu_complete)
            throw std::logic_error("Temporary RT submission arrived after retirement or failure");
        info._is_available = true;
        info._submitted = true;
        info._fence_value = std::max(info._fence_value, submitted_fence);
        if (info._pending_submit_count != 0u)
            --info._pending_submit_count;
        // A prefix fence is not the last consumer of a frame lease. Standalone leases need an explicit last-use proof too.
    }

    void RenderTexturePool::CancelUnsubmittedRT(RTHandle handle) noexcept
    {
        if (!RTHandle::Valid(handle))
            return;
        std::lock_guard lock(_mutex);
        const auto it = _lut_pool.find(handle._id);
        if (it == _lut_pool.end())
            return;
        // RAII cancellation cannot establish whether another group already borrows this lease.
        it->second->_is_available = true;
    }

    Vector<RTHandle> RenderTexturePool::SealStandaloneRTs()
    {
        if (std::this_thread::get_id() != _frontend_owner)
            throw std::logic_error("Standalone RT sealing requires the constructing Main thread");
        Vector<RTHandle> leases;
        std::lock_guard lock(_mutex);
        leases.reserve(_pool.size());
        for (auto &entry : _pool)
        {
            const auto &info = entry.second;
            if (!info._owner.IsValid() && !info._sealed && !info._cpu_complete && !info._failed)
                leases.emplace_back(info._lease_id);
        }
        // Finish the allocation-prone snapshot before publishing any seals.
        for (const auto handle : leases)
            _lut_pool.at(handle._id)->_sealed = true;
        return leases;
    }

    void RenderTexturePool::RetireStandaloneRTs(const Vector<RTHandle> &leases, u64 submitted_fence)
    {
        if (submitted_fence == 0u || submitted_fence == ~u64(0))
            throw std::invalid_argument("Standalone RT retirement requires its actual terminal fence");
        std::lock_guard lock(_mutex);
        for (auto it = leases.begin(); it != leases.end(); ++it)
        {
            const auto handle = *it;
            if (std::find_if(leases.begin(), it, [handle](RTHandle other) { return other._id == handle._id; }) != it)
                throw std::logic_error("Standalone RT completion contains a duplicate lease");
            const auto &info = RequireLease(handle);
            if (info._owner.IsValid() || !info._sealed || info._failed || info._cpu_complete ||
                info._pending_submit_count != 0u || info._fence_value > submitted_fence)
                throw std::logic_error("Standalone RT completion does not match a sealed live lease or its last submitted use");
        }
        for (const auto handle : leases)
        {
            auto &info = RequireLease(handle);
            info._is_available = true;
            info._cpu_complete = true;
            info._submitted = true;
            info._fence_value = submitted_fence;
        }
    }

    void RenderTexturePool::FailStandaloneRTs(const Vector<RTHandle> &leases) noexcept
    {
        std::lock_guard lock(_mutex);
        for (const auto handle : leases)
        {
            const auto it = _lut_pool.find(handle._id);
            if (it != _lut_pool.end() && !it->second->_owner.IsValid() && !it->second->_cpu_complete)
            {
                it->second->_failed = true;
                it->second->_is_available = true;
            }
        }
    }

    void RenderTexturePool::RetireFrameRTs(const FrameTicket &owner, u64 submitted_fence)
    {
        if (!owner.IsValid() || submitted_fence == 0u || submitted_fence == ~u64(0))
            throw std::invalid_argument("Temporary RT frame retirement requires its full ticket and actual terminal fence");
        std::lock_guard lock(_mutex);
        for (auto &entry : _pool)
        {
            auto &info = entry.second;
            if (info._owner != owner)
                continue;
            if (info._failed || info._cpu_complete || info._pending_submit_count != 0u || info._fence_value > submitted_fence)
                throw std::logic_error("Temporary RT frame completion is duplicate, failed or before its last submitted use");
        }
        for (auto &entry : _pool)
        {
            auto &info = entry.second;
            if (info._owner != owner)
                continue;
            info._is_available = true;
            info._cpu_complete = true;
            info._submitted = true;
            info._fence_value = submitted_fence;
        }
    }

    void RenderTexturePool::FailFrameRTs(const FrameTicket &owner) noexcept
    {
        if (!owner.IsValid())
            return;
        std::lock_guard lock(_mutex);
        for (auto &entry : _pool)
        {
            if (entry.second._owner == owner && !entry.second._cpu_complete)
            {
                entry.second._failed = true;
                entry.second._is_available = true;
            }
        }
    }

    void RenderTexturePool::TryCleanUp()
    {
        _cleanup_requested.store(true, std::memory_order_release);
        if (std::this_thread::get_id() != _frontend_owner)
            return;
        _cleanup_requested.exchange(false, std::memory_order_acq_rel);
        const auto now = std::chrono::steady_clock::now();
        constexpr auto kMaxInactiveTime = std::chrono::seconds(10);
        const u64 completed_fence = g_pGfxContext != nullptr ? g_pGfxContext->GetFenceValueGPU() : 0u;
        Vector<Ref<RenderTexture>> retired;
        {
            std::lock_guard lock(_mutex);
            retired.reserve(_pool.size());
            for (auto it = _pool.begin(); it != _pool.end();)
            {
                auto &info = it->second;
                if (!IsComplete(info, completed_fence) || now - info._last_access <= kMaxInactiveTime)
                {
                    ++it;
                    continue;
                }
                _lut_pool.erase(info._lease_id);
                retired.push_back(std::move(info._rt));
                it = _pool.erase(it);
            }
        }
        if (!retired.empty())
            LOG_DEBUG("RT pool release {} rt", retired.size());
        // Ref destruction (including UnRegister/Registry release) occurs after unlocking the pool.
    }

    void RenderTexturePool::Register(RenderTexture *rt)
    {
        std::lock_guard lock(_mutex);
        _persistent_rts[rt->ID()] = rt;
    }

    void RenderTexturePool::UnRegister(ObjectId rt_id)
    {
        std::lock_guard lock(_mutex);
        _persistent_rts.erase(rt_id);
    }

    void RenderTexturePool::CapturePoolStats(MemoryPoolStats &out) const
    {
        Vector<RTInfo> snapshot;
        size_t persistent_count = 0u;
        {
            std::lock_guard lock(_mutex);
            snapshot.reserve(_pool.size());
            for (const auto &entry : _pool)
                snapshot.push_back(entry.second);
            persistent_count = _persistent_rts.size();
        }
        out = MemoryPoolStats{};
        out._name = "RenderTexturePool";
        out._domain = EMemoryPoolDomain::kGpuRenderTargetPool;
        const u64 completed_fence = g_pGfxContext != nullptr ? g_pGfxContext->GetFenceValueGPU() : 0u;
        out._completed_fence_value = completed_fence;
        u32 cpu_pending = 0u, failed = 0u, standalone_pending = 0u;
        for (const auto &info : snapshot)
        {
            const u64 bytes = info._rt != nullptr ? info._rt->GetSize() : 0u;
            ++out._total_count;
            out._capacity_bytes += bytes;
            cpu_pending += !info._cpu_complete;
            failed += info._failed;
            standalone_pending += !info._owner.IsValid() && !info._cpu_complete;
            if (!info._is_available)
            {
                ++out._in_use_count;
                out._used_bytes += bytes;
            }
            else if (!IsComplete(info, completed_fence))
            {
                ++out._pending_fence_count;
                out._retired_bytes += bytes;
                out._fence_pending = true;
                out._pending_fence_value = std::max(out._pending_fence_value, info._fence_value);
            }
            else
            {
                ++out._cached_count;
            }
        }
        out._notes = std::format("persistent_rt_count={}, cpu_pending={}, failed={}, standalone_pending={}",
                                 persistent_count, cpu_pending, failed, standalone_pending);
    }
#pragma endregion
    //----------------------------------------------------------RenderTexturePool---------------------------------------------------------------------
}// namespace Ailu
