#include "Render/FrameDebugger/CapturedTextureImage.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <BC.h>

namespace Ailu::Render::FrameDebugger
{
    namespace
    {
        constexpr u32 kMaximumExtent = 16384u;
        constexpr u32 kMaximumVolumeExtent = 2048u;

        struct IntegerFormatInfo
        {
            u32 _bits = 0u;
            u32 _count = 0u;
            bool _signed = false;
        };

        IntegerFormatInfo IntegerFormat(RHI::EPixelFormat format)
        {
            using enum RHI::EPixelFormat;
            switch (format)
            {
            case kR8Uint: return {8u, 1u, false}; case kR8Sint: return {8u, 1u, true};
            case kRG8Uint: return {8u, 2u, false}; case kRG8Sint: return {8u, 2u, true};
            case kRGBA8Uint: return {8u, 4u, false}; case kRGBA8Sint: return {8u, 4u, true};
            case kR16Uint: return {16u, 1u, false}; case kR16Sint: return {16u, 1u, true};
            case kRG16Uint: return {16u, 2u, false}; case kRG16Sint: return {16u, 2u, true};
            case kRGBA16Uint: return {16u, 4u, false}; case kRGBA16Sint: return {16u, 4u, true};
            case kR32Uint: return {32u, 1u, false}; case kR32Sint: return {32u, 1u, true};
            case kRG32Uint: return {32u, 2u, false}; case kRG32Sint: return {32u, 2u, true};
            case kRGB32Uint: return {32u, 3u, false}; case kRGB32Sint: return {32u, 3u, true};
            case kRGBA32Uint: return {32u, 4u, false}; case kRGBA32Sint: return {32u, 4u, true};
            case kRGB10A2Uint: return {10u, 4u, false};
            default: return {};
            }
        }

        u32 BlockBytes(RHI::EPixelFormat format)
        {
            using enum RHI::EPixelFormat;
            switch (format)
            {
            case kBC1Unorm: case kBC1UnormSrgb: case kBC4Unorm: case kBC4Snorm: return 8u;
            case kBC2Unorm: case kBC2UnormSrgb: case kBC3Unorm: case kBC3UnormSrgb:
            case kBC5Unorm: case kBC5Snorm: case kBC6HUfloat: case kBC6HSfloat: case kBC7Unorm: case kBC7UnormSrgb: return 16u;
            default: return 0u;
            }
        }

        u32 PixelBytes(RHI::EPixelFormat format)
        {
            const auto integer = IntegerFormat(format);
            if (integer._bits != 0u) return integer._bits == 10u ? 4u : integer._count * integer._bits / 8u;
            using enum RHI::EPixelFormat;
            switch (format)
            {
            case kR8Unorm: case kR8Snorm: return 1u;
            case kRG8Unorm: case kRG8Snorm: case kR16Float: case kR16Unorm: case kR16Snorm: case kD16Unorm: return 2u;
            case kRGBA8Unorm: case kRGBA8Snorm: case kRGBA8UnormSrgb: case kBGRA8Unorm: case kBGRA8UnormSrgb:
            case kBGRX8Unorm: case kBGRX8UnormSrgb: case kRG16Float: case kRG16Unorm: case kRG16Snorm:
            case kR32Float: case kD32Float: case kD24UnormS8Uint: case kRGB10A2Unorm: case kR11G11B10Float: return 4u;
            case kRGBA16Float: case kRGBA16Unorm: case kRGBA16Snorm: case kRG32Float: case kD32FloatS8Uint: return 8u;
            case kRGB32Float: return 12u;
            case kRGBA32Float: return 16u;
            default: return 0u;
            }
        }

        template<typename T>
        T Read(const u8 *data)
        {
            T value;
            std::memcpy(&value, data, sizeof(T));
            return value;
        }

        f32 Half(u16 value)
        {
            const u32 sign = static_cast<u32>(value & 0x8000u) << 16u;
            u32 exponent = (value >> 10u) & 0x1fu;
            u32 mantissa = value & 0x3ffu;
            if (exponent == 0u)
            {
                if (mantissa == 0u)
                    return std::bit_cast<f32>(sign);
                i32 unbiased = -14;
                while ((mantissa & 0x400u) == 0u) { mantissa <<= 1u; --unbiased; }
                mantissa &= 0x3ffu;
                return std::bit_cast<f32>(sign | (static_cast<u32>(unbiased + 127) << 23u) | (mantissa << 13u));
            }
            if (exponent == 31u)
                return std::bit_cast<f32>(sign | 0x7f800000u | (mantissa << 13u));
            return std::bit_cast<f32>(sign | ((exponent + 112u) << 23u) | (mantissa << 13u));
        }

        f32 Linear(f32 value) { return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f); }

        u32 ComponentCount(RHI::EPixelFormat format)
        {
            const auto integer = IntegerFormat(format);
            if (integer._count != 0u) return integer._count;
            using enum RHI::EPixelFormat;
            switch (format)
            {
            case kR8Unorm: case kR8Snorm: case kR16Unorm: case kR16Snorm: case kR16Float: case kR32Float:
            case kD16Unorm: case kD24UnormS8Uint: case kD32Float: case kD32FloatS8Uint: case kBC4Unorm: case kBC4Snorm: return 1u;
            case kRG8Unorm: case kRG8Snorm: case kRG16Unorm: case kRG16Snorm: case kRG16Float: case kRG32Float:
            case kBC5Unorm: case kBC5Snorm: return 2u;
            case kRGB32Float: case kR11G11B10Float: case kBGRX8Unorm: case kBGRX8UnormSrgb: case kBC6HUfloat: case kBC6HSfloat: return 3u;
            default: return 4u;
            }
        }

        void DecodeInteger(RHI::EPixelFormat format, const u8 *source, f32 *rgba, u32 *exact)
        {
            const auto integer = IntegerFormat(format);
            exact[0] = exact[1] = exact[2] = 0u;
            exact[3] = 1u;
            rgba[0] = rgba[1] = rgba[2] = 0.0f;
            rgba[3] = 1.0f;
            for (u32 channel = 0u; channel < integer._count; ++channel)
            {
                const u32 bits = integer._bits == 10u && channel == 3u ? 2u : integer._bits;
                const f64 range = std::ldexp(1.0, static_cast<i32>(bits)) - 1.0;
                if (integer._signed)
                {
                    const auto *component = source + channel * (bits / 8u);
                    const i32 value = bits == 8u ? Read<i8>(component) : bits == 16u ? Read<i16>(component) : Read<i32>(component);
                    exact[channel] = std::bit_cast<u32>(value);
                    rgba[channel] = static_cast<f32>((static_cast<f64>(value) + std::ldexp(1.0, static_cast<i32>(bits) - 1)) / range);
                }
                else
                {
                    const auto *component = source + channel * (bits / 8u);
                    const u32 value = integer._bits == 10u ? (Read<u32>(source) >> (channel * 10u)) & (channel == 3u ? 3u : 1023u) :
                        bits == 8u ? Read<u8>(component) : bits == 16u ? Read<u16>(component) : Read<u32>(component);
                    exact[channel] = value;
                    rgba[channel] = static_cast<f32>(static_cast<f64>(value) / range);
                }
            }
            if (integer._count == 1u) rgba[1] = rgba[2] = rgba[0];
        }

        void DecodeBlock(RHI::EPixelFormat format, const u8 *source, DirectX::XMVECTOR *block)
        {
            using enum RHI::EPixelFormat;
            switch (format)
            {
            case kBC1Unorm: case kBC1UnormSrgb: DirectX::D3DXDecodeBC1(block, source); break;
            case kBC2Unorm: case kBC2UnormSrgb: DirectX::D3DXDecodeBC2(block, source); break;
            case kBC3Unorm: case kBC3UnormSrgb: DirectX::D3DXDecodeBC3(block, source); break;
            case kBC4Unorm: DirectX::D3DXDecodeBC4U(block, source); break;
            case kBC4Snorm: DirectX::D3DXDecodeBC4S(block, source); break;
            case kBC5Unorm: DirectX::D3DXDecodeBC5U(block, source); break;
            case kBC5Snorm: DirectX::D3DXDecodeBC5S(block, source); break;
            case kBC6HUfloat: DirectX::D3DXDecodeBC6HU(block, source); break;
            case kBC6HSfloat: DirectX::D3DXDecodeBC6HS(block, source); break;
            case kBC7Unorm: case kBC7UnormSrgb: DirectX::D3DXDecodeBC7(block, source); break;
            default: break;
            }
        }

        f32 UnsignedFloat(u32 value, u32 mantissa_bits)
        {
            const u32 mantissa_mask = (1u << mantissa_bits) - 1u;
            const u32 exponent = value >> mantissa_bits;
            const u32 mantissa = value & mantissa_mask;
            if (exponent == 0u)
                return std::ldexp(static_cast<f32>(mantissa), -14 - static_cast<i32>(mantissa_bits));
            if (exponent == 31u)
                return mantissa == 0u ? std::numeric_limits<f32>::infinity() : std::numeric_limits<f32>::quiet_NaN();
            return std::ldexp(1.0f + static_cast<f32>(mantissa) / static_cast<f32>(1u << mantissa_bits), static_cast<i32>(exponent) - 15);
        }

        void Decode(RHI::EPixelFormat format, const u8 *source, f32 *rgba)
        {
            using enum RHI::EPixelFormat;
            rgba[0] = rgba[1] = rgba[2] = 0.0f;
            rgba[3] = 1.0f;
            switch (format)
            {
            case kRGBA8Unorm: case kRGBA8UnormSrgb:
                for (u32 channel = 0u; channel < 4u; ++channel) rgba[channel] = source[channel] / 255.0f;
                break;
            case kR8Snorm: case kRG8Snorm: case kRGBA8Snorm:
            {
                const u32 count = format == kR8Snorm ? 1u : format == kRG8Snorm ? 2u : 4u;
                for (u32 channel = 0u; channel < count; ++channel)
                    rgba[channel] = std::max(-1.0f, Read<i8>(source + channel) / 127.0f);
                if (count == 1u) rgba[1] = rgba[2] = rgba[0];
                break;
            }
            case kRG8Unorm:
                rgba[0] = source[0] / 255.0f; rgba[1] = source[1] / 255.0f;
                break;
            case kBGRA8Unorm: case kBGRA8UnormSrgb: case kBGRX8Unorm: case kBGRX8UnormSrgb:
                rgba[0] = source[2] / 255.0f; rgba[1] = source[1] / 255.0f; rgba[2] = source[0] / 255.0f;
                rgba[3] = format == kBGRX8Unorm || format == kBGRX8UnormSrgb ? 1.0f : source[3] / 255.0f;
                break;
            case kRGBA16Float:
                for (u32 channel = 0u; channel < 4u; ++channel) rgba[channel] = Half(Read<u16>(source + channel * 2u));
                break;
            case kRG16Unorm: case kRGBA16Unorm:
                for (u32 channel = 0u; channel < (format == kRG16Unorm ? 2u : 4u); ++channel)
                    rgba[channel] = Read<u16>(source + channel * 2u) / 65535.0f;
                break;
            case kR16Snorm: case kRG16Snorm: case kRGBA16Snorm:
            {
                const u32 count = format == kR16Snorm ? 1u : format == kRG16Snorm ? 2u : 4u;
                for (u32 channel = 0u; channel < count; ++channel)
                    rgba[channel] = std::max(-1.0f, Read<i16>(source + channel * 2u) / 32767.0f);
                if (count == 1u) rgba[1] = rgba[2] = rgba[0];
                break;
            }
            case kRGBA32Float: case kRGB32Float: case kRG32Float:
            {
                const u32 count = format == kRGBA32Float ? 4u : format == kRGB32Float ? 3u : 2u;
                for (u32 channel = 0u; channel < count; ++channel) rgba[channel] = Read<f32>(source + channel * 4u);
                break;
            }
            case kRG16Float:
                rgba[0] = Half(Read<u16>(source)); rgba[1] = Half(Read<u16>(source + 2u));
                break;
            case kR16Float:
                rgba[0] = rgba[1] = rgba[2] = Half(Read<u16>(source));
                break;
            case kR8Unorm:
                rgba[0] = rgba[1] = rgba[2] = source[0] / 255.0f;
                break;
            case kR16Unorm: case kD16Unorm:
                rgba[0] = rgba[1] = rgba[2] = Read<u16>(source) / 65535.0f;
                break;
            case kRGB10A2Unorm:
            {
                const u32 packed = Read<u32>(source);
                rgba[0] = static_cast<f32>(packed & 0x3ffu) / 1023.0f;
                rgba[1] = static_cast<f32>((packed >> 10u) & 0x3ffu) / 1023.0f;
                rgba[2] = static_cast<f32>((packed >> 20u) & 0x3ffu) / 1023.0f;
                rgba[3] = static_cast<f32>(packed >> 30u) / 3.0f;
                break;
            }
            case kR11G11B10Float:
            {
                const u32 packed = Read<u32>(source);
                rgba[0] = UnsignedFloat(packed & 0x7ffu, 6u);
                rgba[1] = UnsignedFloat((packed >> 11u) & 0x7ffu, 6u);
                rgba[2] = UnsignedFloat(packed >> 22u, 5u);
                break;
            }
            case kD24UnormS8Uint:
                rgba[0] = rgba[1] = rgba[2] = static_cast<f32>(Read<u32>(source) & 0x00ffffffu) / 16777215.0f;
                break;
            case kR32Float: case kD32Float: case kD32FloatS8Uint:
                rgba[0] = rgba[1] = rgba[2] = Read<f32>(source);
                break;
            default: break;
            }
            if (format == kRGBA8UnormSrgb || format == kBGRA8UnormSrgb || format == kBGRX8UnormSrgb)
                for (u32 channel = 0u; channel < 3u; ++channel) rgba[channel] = Linear(rgba[channel]);
        }

        void Release(std::function<void()> callback) noexcept
        {
            if (callback)
                try { callback(); } catch (...) { /* Transport teardown cannot escape a capture/result destructor. */ }
        }

        bool ValidStoredPixels(const CapturedTexturePixels &pixels)
        {
            return pixels._width != 0u && pixels._height != 0u && pixels._depth != 0u && pixels._width <= kMaximumExtent &&
                pixels._height <= kMaximumExtent && pixels._depth <= kMaximumVolumeExtent &&
                static_cast<u64>(pixels._width) * pixels._height * pixels._depth * 4u == pixels._rgba.size() &&
                (IntegerFormat(pixels._format)._count == 0u || pixels._integer_rgba.size() == pixels._rgba.size());
        }

        void ReadPickedValue(const CapturedTexturePixels &pixels, size_t offset, CapturedTexturePixelValue &value)
        {
            const auto integer = IntegerFormat(pixels._format);
            value._source_format = pixels._format;
            value._component_count = ComponentCount(pixels._format);
            if (integer._count != 0u)
            {
                value._kind = integer._signed ? ECapturedTextureValueKind::kSint : ECapturedTextureValueKind::kUint;
                for (u32 channel = 0u; channel < 4u; ++channel)
                {
                    if (integer._signed) value._sint[channel] = std::bit_cast<i32>(pixels._integer_rgba[offset + channel]);
                    else value._uint[channel] = pixels._integer_rgba[offset + channel];
                }
            }
            else
                for (u32 channel = 0u; channel < 4u; ++channel) value._float[channel] = pixels._rgba[offset + channel];
        }

        u32 SourceCoordinate(u32 coordinate, u32 source_extent, u32 retained_extent)
        {
            return static_cast<u32>((static_cast<u64>(coordinate) * 2u + 1u) * source_extent / (2ull * retained_extent));
        }

        std::array<u32, 3> PlaneCoordinate(ECapturedTexturePlaneAxis axis, u32 index, u32 x, u32 y)
        {
            if (axis == ECapturedTexturePlaneAxis::kX) return {index, x, y};
            if (axis == ECapturedTexturePlaneAxis::kY) return {x, index, y};
            return {x, y, index};
        }

        bool ValidVolumePixels(const CapturedTexturePixels &pixels)
        {
            return pixels._is_volume && !pixels._is_plane && ValidStoredPixels(pixels) &&
                CapturedTextureImage::SupportsVolumeFormat(pixels._format) && pixels._source_width != 0u && pixels._source_height != 0u &&
                pixels._source_width <= kMaximumVolumeExtent && pixels._source_height <= kMaximumVolumeExtent &&
                pixels._width <= pixels._source_width && pixels._height <= pixels._source_height && pixels._depth == pixels._source_depth;
        }

        bool ValidPlanePixels(const CapturedTexturePixels &pixels)
        {
            if (!pixels._is_plane || pixels._is_volume || pixels._depth != 1u || !ValidStoredPixels(pixels) ||
                !CapturedTextureImage::SupportsVolumeFormat(pixels._format) || static_cast<u32>(pixels._plane_axis) > 2u)
                return false;
            const auto &extent = pixels._volume_extent;
            if (extent[0] == 0u || extent[1] == 0u || extent[2] == 0u || pixels._source_width > kMaximumVolumeExtent ||
                pixels._source_height > kMaximumVolumeExtent || extent[2] > kMaximumVolumeExtent ||
                extent[0] > pixels._source_width || extent[1] > pixels._source_height || extent[2] != pixels._source_depth ||
                pixels._plane_index >= extent[static_cast<u32>(pixels._plane_axis)])
                return false;
            const bool axis_x = pixels._plane_axis == ECapturedTexturePlaneAxis::kX;
            const bool axis_z = pixels._plane_axis == ECapturedTexturePlaneAxis::kZ;
            return pixels._width == extent[axis_x ? 1u : 0u] && pixels._height == extent[axis_z ? 1u : 2u];
        }
    }

    CapturedTextureImageSlot::CapturedTextureImageSlot(CapturedTextureIdentity identity) { _result._identity = identity; }

    CapturedTextureImageSlot::~CapturedTextureImageSlot()
    {
        std::function<void()> release;
        { std::lock_guard lock(_mutex); release = std::move(_release); _poll = {}; }
        Release(std::move(release));
    }

    CapturedTextureResult CapturedTextureImageSlot::Snapshot() const
    {
        std::function<void()> poll;
        Ref<CapturedTextureImageSlot> source;
        {
            std::lock_guard lock(_mutex);
            if (_result._status == ECapturedTextureStatus::kPending) { poll = _poll; source = _alias_source; }
        }
        if (source)
        {
            const auto result = source->Snapshot();
            auto *self = const_cast<CapturedTextureImageSlot *>(this);
            if (result._status == ECapturedTextureStatus::kReady) self->Complete(result._pixels);
            else if (result._status != ECapturedTextureStatus::kPending) self->Fail(result._status, result._message);
        }
        if (poll) poll();
        std::lock_guard lock(_mutex);
        return _result;
    }

    bool CapturedTextureImageSlot::Complete(Ref<const CapturedTexturePixels> pixels)
    {
        if (!pixels || !ValidStoredPixels(*pixels) || (pixels->_is_volume && !ValidVolumePixels(*pixels)) ||
            (pixels->_is_plane && !ValidPlanePixels(*pixels)) ||
            (!pixels->_is_volume && !pixels->_is_plane && (pixels->_depth != 1u || pixels->_source_depth != 1u)))
            return false;
        std::function<void()> release;
        Ref<CapturedTextureImageSlot> alias_source;
        {
            std::lock_guard lock(_mutex);
            if (_result._status != ECapturedTextureStatus::kPending) return false;
            _result._pixels = std::move(pixels);
            _result._status = ECapturedTextureStatus::kReady;
            _result._message.clear();
            _poll = {};
            alias_source = std::move(_alias_source);
            release = std::move(_release);
        }
        Release(std::move(release));
        return true;
    }

    bool CapturedTextureImageSlot::Fail(ECapturedTextureStatus status, String message)
    {
        if (status == ECapturedTextureStatus::kPending || status == ECapturedTextureStatus::kReady) return false;
        std::function<void()> release;
        Ref<CapturedTextureImageSlot> alias_source;
        {
            std::lock_guard lock(_mutex);
            if (_result._status != ECapturedTextureStatus::kPending) return false;
            _result._status = status;
            _result._message = std::move(message);
            _poll = {};
            alias_source = std::move(_alias_source);
            release = std::move(_release);
        }
        Release(std::move(release));
        return true;
    }

    bool CapturedTextureImageSlot::Cancel() { return Fail(ECapturedTextureStatus::kCancelled, "Capture cancelled"); }

    bool CapturedTextureImageSlot::AliasFrom(Ref<CapturedTextureImageSlot> source)
    {
        if (!source || source.get() == this) return false;
        std::scoped_lock lock(_mutex, source->_mutex);
        if (_result._status != ECapturedTextureStatus::kPending || _is_alias || source->_is_alias) return false;
        _alias_source = std::move(source);
        _is_alias = true;
        return true;
    }

    bool CapturedTextureImageSlot::IsAlias() const
    {
        std::lock_guard lock(_mutex);
        return _is_alias;
    }

    void CapturedTextureImageSlot::SetTransport(std::function<void()> poll, std::function<void()> release)
    {
        std::function<void()> previous;
        {
            std::lock_guard lock(_mutex);
            previous = std::move(_release);
            if (_result._status == ECapturedTextureStatus::kPending)
            {
                _poll = std::move(poll);
                _release = std::move(release);
            }
        }
        Release(std::move(previous));
        Release(std::move(release));
    }

    bool CapturedTextureImage::SupportsFormat(RHI::EPixelFormat format)
    {
        return (PixelBytes(format) != 0u || BlockBytes(format) != 0u) &&
            format != RHI::EPixelFormat::kD24UnormS8Uint && format != RHI::EPixelFormat::kD32FloatS8Uint;
    }

    bool CapturedTextureImage::SupportsVolumeFormat(RHI::EPixelFormat format)
    {
        using enum RHI::EPixelFormat;
        return PixelBytes(format) != 0u && format != kD16Unorm && format != kD24UnormS8Uint && format != kD32Float && format != kD32FloatS8Uint;
    }

    bool CapturedTextureImage::CalculateBytes(RHI::EPixelFormat format, u32 width, u32 height, u32 max_width, u32 max_height,
        CapturedTextureByteEstimate &estimate, String &error)
    {
        estimate = {};
        error.clear();
        const u32 pixel_bytes = PixelBytes(format);
        const u32 block_bytes = BlockBytes(format);
        if (pixel_bytes == 0u && block_bytes == 0u) { error = "Captured preview format is unsupported"; return false; }
        if (width == 0u || height == 0u || width > kMaximumExtent || height > kMaximumExtent)
        { error = "Captured preview extent is invalid or exceeds 16384"; return false; }
        f64 scale = 1.0;
        if (max_width != 0u) scale = std::min(scale, static_cast<f64>(max_width) / width);
        if (max_height != 0u) scale = std::min(scale, static_cast<f64>(max_height) / height);
        estimate._output_width = std::max(1u, static_cast<u32>(width * scale));
        estimate._output_height = std::max(1u, static_cast<u32>(height * scale));
        const u64 row_bytes = block_bytes != 0u ? ((static_cast<u64>(width) + 3u) / 4u) * block_bytes : static_cast<u64>(width) * pixel_bytes;
        const u32 row_count = block_bytes != 0u ? (height + 3u) / 4u : height;
        const u64 aligned_row = (row_bytes + 255u) & ~u64(255u);
        estimate._readback_bytes = (aligned_row * row_count + 511u) & ~u64(511u);
        estimate._gpu_preview_bytes = static_cast<u64>(estimate._output_width) * estimate._output_height * 4u * sizeof(f32);
        estimate._cpu_image_bytes = estimate._gpu_preview_bytes * (IntegerFormat(format)._count != 0u ? 2u : 1u);
        return true;
    }

    bool CapturedTextureImage::CalculateVolumeBytes(RHI::EPixelFormat format, u32 width, u32 height, u32 depth, u32 max_width, u32 max_height,
        CapturedTextureByteEstimate &estimate, String &error)
    {
        estimate = {};
        error.clear();
        if (!SupportsVolumeFormat(format) || width == 0u || height == 0u || depth == 0u ||
            width > kMaximumVolumeExtent || height > kMaximumVolumeExtent || depth > kMaximumVolumeExtent)
        { error = "Volume capture needs an uncompressed color format and nonzero XYZ extents at most 2048"; return false; }
        if (!CalculateBytes(format, width, height, max_width, max_height, estimate, error)) return false;
        const u64 output_xy = static_cast<u64>(estimate._output_width) * estimate._output_height;
        const u64 maximum_plane = std::max({output_xy, static_cast<u64>(estimate._output_width) * depth,
            static_cast<u64>(estimate._output_height) * depth});
        const u64 bytes_per_voxel = IntegerFormat(format)._count != 0u ? 32u : 16u;
        const u64 aligned_row = (static_cast<u64>(width) * PixelBytes(format) + 255u) & ~u64(255u);
        estimate._readback_bytes = (aligned_row * height * depth + 511u) & ~u64(511u);
        estimate._output_depth = depth;
        estimate._cpu_plane_bytes = maximum_plane * (bytes_per_voxel + 16u);
        estimate._cpu_image_bytes = output_xy * depth * bytes_per_voxel + estimate._cpu_plane_bytes;
        estimate._gpu_preview_bytes = maximum_plane * 16u;
        return true;
    }

    bool CapturedTextureImage::Convert(const CapturedTextureRawImage &source, u32 max_width, u32 max_height,
        Ref<const CapturedTexturePixels> &pixels, String &error)
    {
        pixels.reset();
        CapturedTextureByteEstimate estimate;
        const bool is_volume = source._is_volume || source._depth != 1u;
        const bool estimated = is_volume
            ? CalculateVolumeBytes(source._format, source._width, source._height, source._depth, max_width, max_height, estimate, error)
            : CalculateBytes(source._format, source._width, source._height, max_width, max_height, estimate, error);
        if (!estimated) return false;
        const u32 pixel_bytes = PixelBytes(source._format);
        const u32 block_bytes = BlockBytes(source._format);
        const u64 logical_row = block_bytes != 0u ? ((static_cast<u64>(source._width) + 3u) / 4u) * block_bytes :
            static_cast<u64>(source._width) * pixel_bytes;
        const u32 row_count = block_bytes != 0u ? (source._height + 3u) / 4u : source._height;
        const u64 last_slice_end = static_cast<u64>(row_count - 1u) * source._row_pitch + logical_row;
        const u64 slice_pitch = source._slice_pitch != 0u ? source._slice_pitch : static_cast<u64>(source._row_pitch) * row_count;
        if (!source._data || source._row_pitch < logical_row || slice_pitch < last_slice_end ||
            (source._depth > 1u && slice_pitch > (std::numeric_limits<u64>::max() - last_slice_end) / (source._depth - 1u)))
        { error = "Captured preview source rows/slices are incomplete or overflow"; return false; }
        const u64 required_bytes = static_cast<u64>(source._depth - 1u) * slice_pitch + last_slice_end;
        if (required_bytes > source._data_size)
        { error = "Captured preview source rows are incomplete or invalid"; return false; }
        auto result = MakeRef<CapturedTexturePixels>();
        result->_width = estimate._output_width;
        result->_height = estimate._output_height;
        result->_format = source._format;
        result->_source_width = source._width;
        result->_source_height = source._height;
        result->_depth = source._depth;
        result->_source_depth = source._depth;
        result->_is_volume = is_volume;
        result->_rgba.resize(static_cast<size_t>(result->_width) * result->_height * result->_depth * 4u);
        const bool is_integer = IntegerFormat(source._format)._count != 0u;
        if (is_integer) result->_integer_rgba.resize(result->_rgba.size());
        // Reuse one decoded block. Thumbnail conversion never allocates an intermediate full-resolution decompressed image.
        DirectX::XMVECTOR decoded_block[16];
        u64 cached_block_offset = std::numeric_limits<u64>::max();
        for (u32 z = 0u; z < result->_depth; ++z)
            for (u32 y = 0u; y < result->_height; ++y)
            {
                const u32 source_y = static_cast<u32>((static_cast<u64>(y) * 2u + 1u) * source._height / (2ull * result->_height));
                for (u32 x = 0u; x < result->_width; ++x)
                {
                    const u32 source_x = static_cast<u32>((static_cast<u64>(x) * 2u + 1u) * source._width / (2ull * result->_width));
                    const size_t output_offset = ((static_cast<size_t>(z) * result->_height + y) * result->_width + x) * 4u;
                    auto *rgba = result->_rgba.data() + output_offset;
                    if (block_bytes != 0u)
                    {
                        const u64 block_offset = static_cast<u64>(source_y / 4u) * source._row_pitch + static_cast<u64>(source_x / 4u) * block_bytes;
                        if (cached_block_offset != block_offset)
                        {
                            DecodeBlock(source._format, source._data + block_offset, decoded_block);
                            cached_block_offset = block_offset;
                        }
                        DirectX::XMFLOAT4 decoded;
                        DirectX::XMStoreFloat4(&decoded, decoded_block[(source_y % 4u) * 4u + source_x % 4u]);
                        rgba[0] = decoded.x; rgba[1] = decoded.y; rgba[2] = decoded.z; rgba[3] = decoded.w;
                        if (source._format == RHI::EPixelFormat::kBC4Unorm || source._format == RHI::EPixelFormat::kBC4Snorm)
                            rgba[1] = rgba[2] = rgba[0];
                        if (source._format == RHI::EPixelFormat::kBC1UnormSrgb || source._format == RHI::EPixelFormat::kBC2UnormSrgb ||
                            source._format == RHI::EPixelFormat::kBC3UnormSrgb || source._format == RHI::EPixelFormat::kBC7UnormSrgb)
                            for (u32 channel = 0u; channel < 3u; ++channel) rgba[channel] = Linear(rgba[channel]);
                    }
                    else
                    {
                        const auto *pixel = source._data + static_cast<u64>(z) * slice_pitch + static_cast<u64>(source_y) * source._row_pitch +
                            static_cast<u64>(source_x) * pixel_bytes;
                        if (is_integer) DecodeInteger(source._format, pixel, rgba, result->_integer_rgba.data() + output_offset);
                        else Decode(source._format, pixel, rgba);
                    }
                }
            }
        pixels = std::move(result);
        return true;
    }

    bool CapturedTextureImage::PickPixel(const CapturedTexturePixels &pixels, u32 x, u32 y, CapturedTexturePixelValue &value, String &error)
    {
        value = {};
        error.clear();
        if (pixels._is_volume)
        { error = "Volume pick needs XYZ coordinates or an extracted plane"; return false; }
        const bool valid_shape = pixels._is_plane ? ValidPlanePixels(pixels) :
            ValidStoredPixels(pixels) && pixels._depth == 1u && pixels._source_depth == 1u &&
            pixels._source_width != 0u && pixels._source_height != 0u && pixels._source_width <= kMaximumExtent &&
            pixels._source_height <= kMaximumExtent && pixels._width <= pixels._source_width && pixels._height <= pixels._source_height;
        if (!valid_shape || x >= pixels._width || y >= pixels._height || (PixelBytes(pixels._format) == 0u && BlockBytes(pixels._format) == 0u))
        {
            error = "Pixel pick needs valid retained coordinates, format and exact integer payload";
            return false;
        }
        if (pixels._is_plane)
        {
            const auto coordinate = PlaneCoordinate(pixels._plane_axis, pixels._plane_index, x, y);
            value._source_x = SourceCoordinate(coordinate[0], pixels._source_width, pixels._volume_extent[0]);
            value._source_y = SourceCoordinate(coordinate[1], pixels._source_height, pixels._volume_extent[1]);
            value._source_z = coordinate[2];
            value._is_resampled = pixels._volume_extent[0] != pixels._source_width || pixels._volume_extent[1] != pixels._source_height;
        }
        else
        {
            value._source_x = SourceCoordinate(x, pixels._source_width, pixels._width);
            value._source_y = SourceCoordinate(y, pixels._source_height, pixels._height);
            value._is_resampled = pixels._width != pixels._source_width || pixels._height != pixels._source_height;
        }
        ReadPickedValue(pixels, (static_cast<size_t>(y) * pixels._width + x) * 4u, value);
        return true;
    }

    bool CapturedTextureImage::PickVoxel(const CapturedTexturePixels &pixels, u32 x, u32 y, u32 z, CapturedTexturePixelValue &value, String &error)
    {
        value = {};
        error.clear();
        if (!ValidVolumePixels(pixels) || x >= pixels._width || y >= pixels._height || z >= pixels._depth)
        { error = "Voxel pick needs a complete retained volume and valid XYZ coordinates"; return false; }
        value._source_x = SourceCoordinate(x, pixels._source_width, pixels._width);
        value._source_y = SourceCoordinate(y, pixels._source_height, pixels._height);
        value._source_z = z;
        value._is_resampled = pixels._width != pixels._source_width || pixels._height != pixels._source_height;
        ReadPickedValue(pixels, ((static_cast<size_t>(z) * pixels._height + y) * pixels._width + x) * 4u, value);
        return true;
    }

    bool CapturedTextureImage::ExtractPlane(const CapturedTexturePixels &volume, ECapturedTexturePlaneAxis axis, u32 index,
        Ref<const CapturedTexturePixels> &plane, String &error)
    {
        // Permit in-place replacement of the caller's volume Ref without leaving the borrowed input dangling.
        [[maybe_unused]] const auto aliased_source = plane.get() == &volume ? plane : nullptr;
        plane.reset();
        error.clear();
        const std::array<u32, 3> extent{volume._width, volume._height, volume._depth};
        if (!ValidVolumePixels(volume) || static_cast<u32>(axis) > 2u || index >= extent[static_cast<u32>(axis)])
        { error = "Plane extraction needs a retained volume and valid axis/index"; return false; }
        auto result = MakeRef<CapturedTexturePixels>();
        result->_width = extent[axis == ECapturedTexturePlaneAxis::kX ? 1u : 0u];
        result->_height = extent[axis == ECapturedTexturePlaneAxis::kZ ? 1u : 2u];
        result->_format = volume._format;
        result->_source_width = volume._source_width;
        result->_source_height = volume._source_height;
        result->_source_depth = volume._source_depth;
        result->_is_plane = true;
        result->_plane_axis = axis;
        result->_plane_index = index;
        result->_volume_extent = extent;
        result->_rgba.resize(static_cast<size_t>(result->_width) * result->_height * 4u);
        if (!volume._integer_rgba.empty()) result->_integer_rgba.resize(result->_rgba.size());
        for (u32 y = 0u; y < result->_height; ++y)
            for (u32 x = 0u; x < result->_width; ++x)
            {
                const auto coordinate = PlaneCoordinate(axis, index, x, y);
                const size_t from = ((static_cast<size_t>(coordinate[2]) * volume._height + coordinate[1]) * volume._width + coordinate[0]) * 4u;
                const size_t to = (static_cast<size_t>(y) * result->_width + x) * 4u;
                std::copy_n(volume._rgba.data() + from, 4u, result->_rgba.data() + to);
                if (!volume._integer_rgba.empty()) std::copy_n(volume._integer_rgba.data() + from, 4u, result->_integer_rgba.data() + to);
            }
        plane = std::move(result);
        return true;
    }

    const char *CapturedTextureImage::StatusName(ECapturedTextureStatus status)
    {
        switch (status)
        {
        case ECapturedTextureStatus::kPending: return "Readback pending";
        case ECapturedTextureStatus::kReady: return "Captured";
        case ECapturedTextureStatus::kUnsupported: return "Unsupported";
        case ECapturedTextureStatus::kDiscarded: return "Discarded";
        case ECapturedTextureStatus::kUninitialized: return "Uninitialized";
        case ECapturedTextureStatus::kBudgetExceeded: return "Budget exceeded";
        case ECapturedTextureStatus::kNotFound: return "Not found";
        case ECapturedTextureStatus::kCancelled: return "Cancelled";
        case ECapturedTextureStatus::kFailed: return "Failed";
        }
        return "Unknown";
    }
}
