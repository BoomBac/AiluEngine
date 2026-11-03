#include "RHI/DX12/D3DFormat.h"
#include "Render/LegacyFormat.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Ailu;
using namespace Ailu::RHI;
using namespace Ailu::RHI::DX12;

namespace
{
    struct FormatCase { EPixelFormat _format; DXGI_FORMAT _native; EALGFormat _legacy; };
    constexpr std::array kFormats = {
        FormatCase{EPixelFormat::kR8Unorm, DXGI_FORMAT_R8_UNORM, EALGFormat::kALGFormatR8_UNORM},
        FormatCase{EPixelFormat::kR8Snorm, DXGI_FORMAT_R8_SNORM, EALGFormat::kALGFormatR8_SNORM},
        FormatCase{EPixelFormat::kR8Uint, DXGI_FORMAT_R8_UINT, EALGFormat::kALGFormatR8_UINT},
        FormatCase{EPixelFormat::kR8Sint, DXGI_FORMAT_R8_SINT, EALGFormat::kALGFormatR8_SINT},
        FormatCase{EPixelFormat::kRG8Unorm, DXGI_FORMAT_R8G8_UNORM, EALGFormat::kALGFormatR8G8_UNORM},
        FormatCase{EPixelFormat::kRG8Snorm, DXGI_FORMAT_R8G8_SNORM, EALGFormat::kALGFormatR8G8_SNORM},
        FormatCase{EPixelFormat::kRG8Uint, DXGI_FORMAT_R8G8_UINT, EALGFormat::kALGFormatR8G8_UINT},
        FormatCase{EPixelFormat::kRG8Sint, DXGI_FORMAT_R8G8_SINT, EALGFormat::kALGFormatR8G8_SINT},
        FormatCase{EPixelFormat::kRGBA8Unorm, DXGI_FORMAT_R8G8B8A8_UNORM, EALGFormat::kALGFormatR8G8B8A8_UNORM},
        FormatCase{EPixelFormat::kRGBA8Snorm, DXGI_FORMAT_R8G8B8A8_SNORM, EALGFormat::kALGFormatR8G8B8A8_SNORM},
        FormatCase{EPixelFormat::kRGBA8Uint, DXGI_FORMAT_R8G8B8A8_UINT, EALGFormat::kALGFormatR8G8B8A8_UINT},
        FormatCase{EPixelFormat::kRGBA8Sint, DXGI_FORMAT_R8G8B8A8_SINT, EALGFormat::kALGFormatR8G8B8A8_SINT},
        FormatCase{EPixelFormat::kRGBA8UnormSrgb, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB},
        FormatCase{EPixelFormat::kBGRA8Unorm, DXGI_FORMAT_B8G8R8A8_UNORM, EALGFormat::kALGFormatB8G8R8A8_UNORM},
        FormatCase{EPixelFormat::kBGRA8UnormSrgb, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB},
        FormatCase{EPixelFormat::kBGRX8Unorm, DXGI_FORMAT_B8G8R8X8_UNORM, EALGFormat::kALGFormatB8G8R8X8_UNORM},
        FormatCase{EPixelFormat::kBGRX8UnormSrgb, DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB},
        FormatCase{EPixelFormat::kR16Float, DXGI_FORMAT_R16_FLOAT, EALGFormat::kALGFormatR16_FLOAT},
        FormatCase{EPixelFormat::kR16Unorm, DXGI_FORMAT_R16_UNORM, EALGFormat::kALGFormatR16_UNORM},
        FormatCase{EPixelFormat::kR16Snorm, DXGI_FORMAT_R16_SNORM, EALGFormat::kALGFormatR16_SNORM},
        FormatCase{EPixelFormat::kR16Uint, DXGI_FORMAT_R16_UINT, EALGFormat::kALGFormatR16_UINT},
        FormatCase{EPixelFormat::kR16Sint, DXGI_FORMAT_R16_SINT, EALGFormat::kALGFormatR16_SINT},
        FormatCase{EPixelFormat::kRG16Float, DXGI_FORMAT_R16G16_FLOAT, EALGFormat::kALGFormatR16G16_FLOAT},
        FormatCase{EPixelFormat::kRG16Unorm, DXGI_FORMAT_R16G16_UNORM, EALGFormat::kALGFormatR16G16_UNORM},
        FormatCase{EPixelFormat::kRG16Snorm, DXGI_FORMAT_R16G16_SNORM, EALGFormat::kALGFormatR16G16_SNORM},
        FormatCase{EPixelFormat::kRG16Uint, DXGI_FORMAT_R16G16_UINT, EALGFormat::kALGFormatR16G16_UINT},
        FormatCase{EPixelFormat::kRG16Sint, DXGI_FORMAT_R16G16_SINT, EALGFormat::kALGFormatR16G16_SINT},
        FormatCase{EPixelFormat::kRGBA16Float, DXGI_FORMAT_R16G16B16A16_FLOAT, EALGFormat::kALGFormatR16G16B16A16_FLOAT},
        FormatCase{EPixelFormat::kRGBA16Unorm, DXGI_FORMAT_R16G16B16A16_UNORM, EALGFormat::kALGFormatR16G16B16A16_UNORM},
        FormatCase{EPixelFormat::kRGBA16Snorm, DXGI_FORMAT_R16G16B16A16_SNORM, EALGFormat::kALGFormatR16G16B16A16_SNORM},
        FormatCase{EPixelFormat::kRGBA16Uint, DXGI_FORMAT_R16G16B16A16_UINT, EALGFormat::kALGFormatR16G16B16A16_UINT},
        FormatCase{EPixelFormat::kRGBA16Sint, DXGI_FORMAT_R16G16B16A16_SINT, EALGFormat::kALGFormatR16G16B16A16_SINT},
        FormatCase{EPixelFormat::kR32Float, DXGI_FORMAT_R32_FLOAT, EALGFormat::kALGFormatR32_FLOAT},
        FormatCase{EPixelFormat::kR32Uint, DXGI_FORMAT_R32_UINT, EALGFormat::kALGFormatR32_UINT},
        FormatCase{EPixelFormat::kR32Sint, DXGI_FORMAT_R32_SINT, EALGFormat::kALGFormatR32_SINT},
        FormatCase{EPixelFormat::kRG32Float, DXGI_FORMAT_R32G32_FLOAT, EALGFormat::kALGFormatR32G32_FLOAT},
        FormatCase{EPixelFormat::kRG32Uint, DXGI_FORMAT_R32G32_UINT, EALGFormat::kALGFormatR32G32_UINT},
        FormatCase{EPixelFormat::kRG32Sint, DXGI_FORMAT_R32G32_SINT, EALGFormat::kALGFormatR32G32_SINT},
        FormatCase{EPixelFormat::kRGB32Float, DXGI_FORMAT_R32G32B32_FLOAT, EALGFormat::kALGFormatR32G32B32_FLOAT},
        FormatCase{EPixelFormat::kRGB32Uint, DXGI_FORMAT_R32G32B32_UINT, EALGFormat::kALGFormatR32G32B32_UINT},
        FormatCase{EPixelFormat::kRGB32Sint, DXGI_FORMAT_R32G32B32_SINT, EALGFormat::kALGFormatR32G32B32_SINT},
        FormatCase{EPixelFormat::kRGBA32Float, DXGI_FORMAT_R32G32B32A32_FLOAT, EALGFormat::kALGFormatR32G32B32A32_FLOAT},
        FormatCase{EPixelFormat::kRGBA32Uint, DXGI_FORMAT_R32G32B32A32_UINT, EALGFormat::kALGFormatR32G32B32A32_UINT},
        FormatCase{EPixelFormat::kRGBA32Sint, DXGI_FORMAT_R32G32B32A32_SINT, EALGFormat::kALGFormatR32G32B32A32_SINT},
        FormatCase{EPixelFormat::kRGB10A2Unorm, DXGI_FORMAT_R10G10B10A2_UNORM, EALGFormat::kALGFormatR10G10B10A2_UNORM},
        FormatCase{EPixelFormat::kRGB10A2Uint, DXGI_FORMAT_R10G10B10A2_UINT, EALGFormat::kALGFormatR10G10B10A2_UINT},
        FormatCase{EPixelFormat::kR11G11B10Float, DXGI_FORMAT_R11G11B10_FLOAT, EALGFormat::kALGFormatR11G11B10_FLOAT},
        FormatCase{EPixelFormat::kRGB9E5Float, DXGI_FORMAT_R9G9B9E5_SHAREDEXP, EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP},
        FormatCase{EPixelFormat::kA8Unorm, DXGI_FORMAT_A8_UNORM, EALGFormat::kALGFormatA8_UNORM},
        FormatCase{EPixelFormat::kB5G6R5Unorm, DXGI_FORMAT_B5G6R5_UNORM, EALGFormat::kALGFormatB5G6R5_UNORM},
        FormatCase{EPixelFormat::kB5G5R5A1Unorm, DXGI_FORMAT_B5G5R5A1_UNORM, EALGFormat::kALGFormatB5G5R5A1_UNORM},
        FormatCase{EPixelFormat::kD16Unorm, DXGI_FORMAT_D16_UNORM, EALGFormat::kALGFormatD16_UNORM},
        FormatCase{EPixelFormat::kD24UnormS8Uint, DXGI_FORMAT_D24_UNORM_S8_UINT, EALGFormat::kALGFormatD24S8_UINT},
        FormatCase{EPixelFormat::kD32Float, DXGI_FORMAT_D32_FLOAT, EALGFormat::kALGFormatD32_FLOAT},
        FormatCase{EPixelFormat::kD32FloatS8Uint, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT},
        FormatCase{EPixelFormat::kBC1Unorm, DXGI_FORMAT_BC1_UNORM, EALGFormat::kALGFormatBC1_UNORM},
        FormatCase{EPixelFormat::kBC1UnormSrgb, DXGI_FORMAT_BC1_UNORM_SRGB, EALGFormat::kALGFormatBC1_UNORM_SRGB},
        FormatCase{EPixelFormat::kBC2Unorm, DXGI_FORMAT_BC2_UNORM, EALGFormat::kALGFormatBC2_UNORM},
        FormatCase{EPixelFormat::kBC2UnormSrgb, DXGI_FORMAT_BC2_UNORM_SRGB, EALGFormat::kALGFormatBC2_UNORM_SRGB},
        FormatCase{EPixelFormat::kBC3Unorm, DXGI_FORMAT_BC3_UNORM, EALGFormat::kALGFormatBC3_UNORM},
        FormatCase{EPixelFormat::kBC3UnormSrgb, DXGI_FORMAT_BC3_UNORM_SRGB, EALGFormat::kALGFormatBC3_UNORM_SRGB},
        FormatCase{EPixelFormat::kBC7Unorm, DXGI_FORMAT_BC7_UNORM, EALGFormat::kALGFormatBC7_UNORM},
        FormatCase{EPixelFormat::kBC7UnormSrgb, DXGI_FORMAT_BC7_UNORM_SRGB, EALGFormat::kALGFormatBC7_UNORM_SRGB},
        FormatCase{EPixelFormat::kBC4Unorm, DXGI_FORMAT_BC4_UNORM, EALGFormat::kALGFormatBC4_UNORM},
        FormatCase{EPixelFormat::kBC4Snorm, DXGI_FORMAT_BC4_SNORM, EALGFormat::kALGFormatBC4_SNORM},
        FormatCase{EPixelFormat::kBC5Unorm, DXGI_FORMAT_BC5_UNORM, EALGFormat::kALGFormatBC5_UNORM},
        FormatCase{EPixelFormat::kBC5Snorm, DXGI_FORMAT_BC5_SNORM, EALGFormat::kALGFormatBC5_SNORM},
        FormatCase{EPixelFormat::kBC6HUfloat, DXGI_FORMAT_BC6H_UF16, EALGFormat::kALGFormatBC6H_UF16},
        FormatCase{EPixelFormat::kBC6HSfloat, DXGI_FORMAT_BC6H_SF16, EALGFormat::kALGFormatBC6H_SF16},
    };

    void CheckHr(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("D3D12 operation failed: " + std::to_string(static_cast<unsigned long>(result)));
    }

    struct Results
    {
        unsigned _checks = 0;
        unsigned _failures = 0;
        unsigned _unsupported = 0;
        unsigned _capability_rows = 0;
        unsigned _depth_created = 0;
        unsigned _depth_unsupported = 0;
        unsigned _readback_pixels = 0;
        std::ofstream _tests;
        void Expect(bool condition, const std::string &name)
        {
            ++_checks;
            if (!condition) ++_failures;
            _tests << (condition ? "PASS " : "FAIL ") << name << '\n';
            if (!condition) std::cerr << "FAIL " << name << '\n';
        }
    };

    struct DebugLog
    {
        std::atomic<unsigned> _errors{0};
        std::mutex _mutex;
        std::ofstream _stream;
        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR text, void *data)
        {
            auto &log = *static_cast<DebugLog *>(data);
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<unsigned>(severity) << ',' << static_cast<unsigned>(id) << ',' << text << std::endl;
        }
    };

    bool SameCaps(const FormatCapabilities &left, const FormatCapabilities &right)
    {
        return left._sampled == right._sampled && left._shader_load == right._shader_load && left._filterable == right._filterable &&
               left._storage_read == right._storage_read && left._storage_write == right._storage_write &&
               left._color_attachment == right._color_attachment && left._blendable == right._blendable &&
               left._depth_attachment == right._depth_attachment && left._copy_src == right._copy_src && left._copy_dst == right._copy_dst &&
               left._typed_buffer == right._typed_buffer && left._texture_1d == right._texture_1d && left._texture_2d == right._texture_2d &&
               left._texture_3d == right._texture_3d && left._texture_cube == right._texture_cube &&
               left._msaa_sample_counts == right._msaa_sample_counts;
    }

    DXGI_FORMAT NativeSrv(const FormatCase &test, EFormatAspect aspect)
    {
        switch (test._native)
        {
            case DXGI_FORMAT_D16_UNORM: return DXGI_FORMAT_R16_UNORM;
            case DXGI_FORMAT_D32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
            case DXGI_FORMAT_D24_UNORM_S8_UINT:
                return aspect == EFormatAspect::kDepth ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_X24_TYPELESS_G8_UINT;
            case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
                return aspect == EFormatAspect::kDepth ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
            default: return test._native;
        }
    }

    void TestMappings(Results &results)
    {
        for (const auto &test : kFormats)
        {
            DXGI_FORMAT native = DXGI_FORMAT_UNKNOWN;
            EPixelFormat roundtrip = EPixelFormat::kUnknown;
            results.Expect(ToDxgiFormat(test._format, native) == EFormatStatus::kSuccess && native == test._native,
                           std::string("FMT-01 typed-to-native ") + GetFormatInfo(test._format)._name);
            results.Expect(FromDxgiFormat(test._native, roundtrip) == EFormatStatus::kSuccess && roundtrip == test._format,
                           std::string("FMT-01 native-to-typed ") + GetFormatInfo(test._format)._name);
            EALGFormat legacy;
            results.Expect(FromPixelFormat(test._format, legacy) == EFormatStatus::kSuccess && legacy == test._legacy,
                           std::string("FMT-01 serialized-name ") + GetFormatInfo(test._format)._name);
        }
        constexpr std::array kLegacyOnly = {
            std::pair{EALGFormat::kALGFormatR32G32B32A32_TYPELESS, DXGI_FORMAT_R32G32B32A32_TYPELESS},
            std::pair{EALGFormat::kALGFormatR32G32B32_TYPELESS, DXGI_FORMAT_R32G32B32_TYPELESS},
            std::pair{EALGFormat::kALGFormatR16G16B16A16_TYPELESS, DXGI_FORMAT_R16G16B16A16_TYPELESS},
            std::pair{EALGFormat::kALGFormatR32G32_TYPELESS, DXGI_FORMAT_R32G32_TYPELESS},
            std::pair{EALGFormat::kALGFormatR32G8X24_TYPELESS, DXGI_FORMAT_R32G8X24_TYPELESS},
            std::pair{EALGFormat::kALGFormatR32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS},
            std::pair{EALGFormat::kALGFormatX32_TYPELESS_G8X24_UINT, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT},
            std::pair{EALGFormat::kALGFormatR10G10B10A2_TYPELESS, DXGI_FORMAT_R10G10B10A2_TYPELESS},
            std::pair{EALGFormat::kALGFormatR8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_TYPELESS},
            std::pair{EALGFormat::kALGFormatR16G16_TYPELESS, DXGI_FORMAT_R16G16_TYPELESS},
            std::pair{EALGFormat::kALGFormatR32_TYPELESS, DXGI_FORMAT_R32_TYPELESS},
            std::pair{EALGFormat::kALGFormatR24G8_TYPELESS, DXGI_FORMAT_R24G8_TYPELESS},
            std::pair{EALGFormat::kALGFormatR24_UNORM_X8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS},
            std::pair{EALGFormat::kALGFormatX24_TYPELESS_G8_UINT, DXGI_FORMAT_X24_TYPELESS_G8_UINT},
            std::pair{EALGFormat::kALGFormatR8G8_TYPELESS, DXGI_FORMAT_R8G8_TYPELESS},
            std::pair{EALGFormat::kALGFormatR16_TYPELESS, DXGI_FORMAT_R16_TYPELESS},
            std::pair{EALGFormat::kALGFormatR8_TYPELESS, DXGI_FORMAT_R8_TYPELESS},
            std::pair{EALGFormat::kALGFormatR1_UNORM, DXGI_FORMAT_R1_UNORM},
            std::pair{EALGFormat::kALGFormatR8G8_B8G8_UNORM, DXGI_FORMAT_R8G8_B8G8_UNORM},
            std::pair{EALGFormat::kALGFormatG8R8_G8B8_UNORM, DXGI_FORMAT_G8R8_G8B8_UNORM},
            std::pair{EALGFormat::kALGFormatBC1_TYPELESS, DXGI_FORMAT_BC1_TYPELESS},
            std::pair{EALGFormat::kALGFormatBC2_TYPELESS, DXGI_FORMAT_BC2_TYPELESS},
            std::pair{EALGFormat::kALGFormatBC3_TYPELESS, DXGI_FORMAT_BC3_TYPELESS},
            std::pair{EALGFormat::kALGFormatBC4_TYPELESS, DXGI_FORMAT_BC4_TYPELESS},
            std::pair{EALGFormat::kALGFormatBC5_TYPELESS, DXGI_FORMAT_BC5_TYPELESS},
            std::pair{EALGFormat::kALGFormatR10G10B10_XR_BIAS_A2_UNORM, DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM},
            std::pair{EALGFormat::kALGFormatB8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_TYPELESS},
            std::pair{EALGFormat::kALGFormatB8G8R8X8_TYPELESS, DXGI_FORMAT_B8G8R8X8_TYPELESS},
            std::pair{EALGFormat::kALGFormatBC6H_TYPELESS, DXGI_FORMAT_BC6H_TYPELESS},
            std::pair{EALGFormat::kALGFormatBC7_TYPELESS, DXGI_FORMAT_BC7_TYPELESS},
        };
        for (const auto &test : kFormats)
        {
            DXGI_FORMAT native;
            results.Expect(TryConvertToDXGIFormat(test._legacy, native) == EFormatStatus::kSuccess && native == test._native,
                           "FMT-01 legacy typed " + std::to_string(static_cast<unsigned>(test._legacy)));
        }
        for (const auto &[legacy, expected] : kLegacyOnly)
        {
            DXGI_FORMAT native;
            results.Expect(TryConvertToDXGIFormat(legacy, native) == EFormatStatus::kSuccess && native == expected,
                           "FMT-01 legacy native-only " + std::to_string(static_cast<unsigned>(legacy)));
        }
        results.Expect(kFormats.size() + kLegacyOnly.size() == 99, "FMT-01 every valid serialized legacy identity covered");
    }

    const char *NativeFormatName(DXGI_FORMAT format)
    {
        switch (format)
        {
            case DXGI_FORMAT_UNKNOWN: return "UNKNOWN";
            case DXGI_FORMAT_R8_UNORM: return "R8_UNORM";
            case DXGI_FORMAT_R8_SNORM: return "R8_SNORM";
            case DXGI_FORMAT_R8_UINT: return "R8_UINT";
            case DXGI_FORMAT_R8_SINT: return "R8_SINT";
            case DXGI_FORMAT_R8G8_UNORM: return "R8G8_UNORM";
            case DXGI_FORMAT_R8G8_SNORM: return "R8G8_SNORM";
            case DXGI_FORMAT_R8G8_UINT: return "R8G8_UINT";
            case DXGI_FORMAT_R8G8_SINT: return "R8G8_SINT";
            case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
            case DXGI_FORMAT_R8G8B8A8_SNORM: return "R8G8B8A8_SNORM";
            case DXGI_FORMAT_R8G8B8A8_UINT: return "R8G8B8A8_UINT";
            case DXGI_FORMAT_R8G8B8A8_SINT: return "R8G8B8A8_SINT";
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
            case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
            case DXGI_FORMAT_B8G8R8X8_UNORM: return "B8G8R8X8_UNORM";
            case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return "B8G8R8X8_UNORM_SRGB";
            case DXGI_FORMAT_R16_FLOAT: return "R16_FLOAT";
            case DXGI_FORMAT_R16_UNORM: return "R16_UNORM";
            case DXGI_FORMAT_R16_SNORM: return "R16_SNORM";
            case DXGI_FORMAT_R16_UINT: return "R16_UINT";
            case DXGI_FORMAT_R16_SINT: return "R16_SINT";
            case DXGI_FORMAT_R16G16_FLOAT: return "R16G16_FLOAT";
            case DXGI_FORMAT_R16G16_UNORM: return "R16G16_UNORM";
            case DXGI_FORMAT_R16G16_SNORM: return "R16G16_SNORM";
            case DXGI_FORMAT_R16G16_UINT: return "R16G16_UINT";
            case DXGI_FORMAT_R16G16_SINT: return "R16G16_SINT";
            case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
            case DXGI_FORMAT_R16G16B16A16_UNORM: return "R16G16B16A16_UNORM";
            case DXGI_FORMAT_R16G16B16A16_SNORM: return "R16G16B16A16_SNORM";
            case DXGI_FORMAT_R16G16B16A16_UINT: return "R16G16B16A16_UINT";
            case DXGI_FORMAT_R16G16B16A16_SINT: return "R16G16B16A16_SINT";
            case DXGI_FORMAT_R32_FLOAT: return "R32_FLOAT";
            case DXGI_FORMAT_R32_UINT: return "R32_UINT";
            case DXGI_FORMAT_R32_SINT: return "R32_SINT";
            case DXGI_FORMAT_R32G32_FLOAT: return "R32G32_FLOAT";
            case DXGI_FORMAT_R32G32_UINT: return "R32G32_UINT";
            case DXGI_FORMAT_R32G32_SINT: return "R32G32_SINT";
            case DXGI_FORMAT_R32G32B32_FLOAT: return "R32G32B32_FLOAT";
            case DXGI_FORMAT_R32G32B32_UINT: return "R32G32B32_UINT";
            case DXGI_FORMAT_R32G32B32_SINT: return "R32G32B32_SINT";
            case DXGI_FORMAT_R32G32B32A32_FLOAT: return "R32G32B32A32_FLOAT";
            case DXGI_FORMAT_R32G32B32A32_UINT: return "R32G32B32A32_UINT";
            case DXGI_FORMAT_R32G32B32A32_SINT: return "R32G32B32A32_SINT";
            case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
            case DXGI_FORMAT_R10G10B10A2_UINT: return "R10G10B10A2_UINT";
            case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10_FLOAT";
            case DXGI_FORMAT_R9G9B9E5_SHAREDEXP: return "R9G9B9E5_SHAREDEXP";
            case DXGI_FORMAT_A8_UNORM: return "A8_UNORM";
            case DXGI_FORMAT_B5G6R5_UNORM: return "B5G6R5_UNORM";
            case DXGI_FORMAT_B5G5R5A1_UNORM: return "B5G5R5A1_UNORM";
            case DXGI_FORMAT_D16_UNORM: return "D16_UNORM";
            case DXGI_FORMAT_D24_UNORM_S8_UINT: return "D24_UNORM_S8_UINT";
            case DXGI_FORMAT_D32_FLOAT: return "D32_FLOAT";
            case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return "D32_FLOAT_S8X24_UINT";
            case DXGI_FORMAT_BC1_UNORM: return "BC1_UNORM";
            case DXGI_FORMAT_BC1_UNORM_SRGB: return "BC1_UNORM_SRGB";
            case DXGI_FORMAT_BC2_UNORM: return "BC2_UNORM";
            case DXGI_FORMAT_BC2_UNORM_SRGB: return "BC2_UNORM_SRGB";
            case DXGI_FORMAT_BC3_UNORM: return "BC3_UNORM";
            case DXGI_FORMAT_BC3_UNORM_SRGB: return "BC3_UNORM_SRGB";
            case DXGI_FORMAT_BC7_UNORM: return "BC7_UNORM";
            case DXGI_FORMAT_BC7_UNORM_SRGB: return "BC7_UNORM_SRGB";
            case DXGI_FORMAT_BC4_UNORM: return "BC4_UNORM";
            case DXGI_FORMAT_BC4_SNORM: return "BC4_SNORM";
            case DXGI_FORMAT_BC5_UNORM: return "BC5_UNORM";
            case DXGI_FORMAT_BC5_SNORM: return "BC5_SNORM";
            case DXGI_FORMAT_BC6H_UF16: return "BC6H_UF16";
            case DXGI_FORMAT_BC6H_SF16: return "BC6H_SF16";
            case DXGI_FORMAT_R32G32B32A32_TYPELESS: return "R32G32B32A32_TYPELESS";
            case DXGI_FORMAT_R32G32B32_TYPELESS: return "R32G32B32_TYPELESS";
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "R16G16B16A16_TYPELESS";
            case DXGI_FORMAT_R32G32_TYPELESS: return "R32G32_TYPELESS";
            case DXGI_FORMAT_R32G8X24_TYPELESS: return "R32G8X24_TYPELESS";
            case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return "R32_FLOAT_X8X24_TYPELESS";
            case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT: return "X32_TYPELESS_G8X24_UINT";
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: return "R10G10B10A2_TYPELESS";
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "R8G8B8A8_TYPELESS";
            case DXGI_FORMAT_R16G16_TYPELESS: return "R16G16_TYPELESS";
            case DXGI_FORMAT_R32_TYPELESS: return "R32_TYPELESS";
            case DXGI_FORMAT_R24G8_TYPELESS: return "R24G8_TYPELESS";
            case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return "R24_UNORM_X8_TYPELESS";
            case DXGI_FORMAT_X24_TYPELESS_G8_UINT: return "X24_TYPELESS_G8_UINT";
            case DXGI_FORMAT_R8G8_TYPELESS: return "R8G8_TYPELESS";
            case DXGI_FORMAT_R16_TYPELESS: return "R16_TYPELESS";
            case DXGI_FORMAT_R8_TYPELESS: return "R8_TYPELESS";
            case DXGI_FORMAT_R1_UNORM: return "R1_UNORM";
            case DXGI_FORMAT_R8G8_B8G8_UNORM: return "R8G8_B8G8_UNORM";
            case DXGI_FORMAT_G8R8_G8B8_UNORM: return "G8R8_G8B8_UNORM";
            case DXGI_FORMAT_BC1_TYPELESS: return "BC1_TYPELESS";
            case DXGI_FORMAT_BC2_TYPELESS: return "BC2_TYPELESS";
            case DXGI_FORMAT_BC3_TYPELESS: return "BC3_TYPELESS";
            case DXGI_FORMAT_BC4_TYPELESS: return "BC4_TYPELESS";
            case DXGI_FORMAT_BC5_TYPELESS: return "BC5_TYPELESS";
            case DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM: return "R10G10B10_XR_BIAS_A2_UNORM";
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
            case DXGI_FORMAT_B8G8R8X8_TYPELESS: return "B8G8R8X8_TYPELESS";
            case DXGI_FORMAT_BC6H_TYPELESS: return "BC6H_TYPELESS";
            case DXGI_FORMAT_BC7_TYPELESS: return "BC7_TYPELESS";
            default: return "UNLISTED";
        }
    }

    void WriteFormatTable(const std::filesystem::path &output)
    {
        std::ofstream csv(output / "format-table.csv");
        csv << "format,format_class,component_kind,aspects,block_width,block_height,block_depth,bytes_per_block,channels,srgb,compressed";
        csv << ",linear_pair,srgb_pair,family";
        for (const auto *label : {"typed", "resource_default", "resource_mutable", "srv_color", "srv_depth", "srv_stencil", "dsv", "rtv", "uav"})
            csv << ',' << label << "_status," << label << "_value," << label << "_name";
        csv << '\n';
        for (const auto &test : kFormats)
        {
            const auto &info = GetFormatInfo(test._format);
            csv << info._name << ',' << static_cast<unsigned>(info._format_class) << ',' << static_cast<unsigned>(info._component_kind) << ','
                << static_cast<unsigned>(info._aspects) << ','
                << static_cast<unsigned>(info._block_width) << ',' << static_cast<unsigned>(info._block_height) << ','
                << static_cast<unsigned>(info._block_depth) << ',' << static_cast<unsigned>(info._bytes_per_block) << ','
                << static_cast<unsigned>(info._channel_count) << ',' << info._is_srgb << ',' << info._is_compressed << ','
                << GetFormatInfo(info._linear_pair)._name << ',' << GetFormatInfo(info._srgb_pair)._name << ','
                << static_cast<unsigned>(info._format_family);
            const auto write_mapping = [&](EFormatStatus status, DXGI_FORMAT native)
            {
                csv << ',' << GetFormatStatusName(status) << ',' << static_cast<unsigned>(native) << ',' << NativeFormatName(native);
            };
            DXGI_FORMAT native;
            auto status = ToDxgiFormat(test._format, native);
            write_mapping(status, native);
            status = ToDxgiResourceFormat(test._format, false, native);
            write_mapping(status, native);
            status = ToDxgiResourceFormat(test._format, true, native);
            write_mapping(status, native);
            for (const auto aspect : {EFormatAspect::kColor, EFormatAspect::kDepth, EFormatAspect::kStencil})
            {
                status = ToDxgiViewFormat(test._format, test._format, EFormatViewKind::kShaderResource, aspect, false, native);
                write_mapping(status, native);
            }
            for (const auto kind : {EFormatViewKind::kDepthStencil, EFormatViewKind::kRenderTarget, EFormatViewKind::kStorage})
            {
                const auto aspect = kind == EFormatViewKind::kDepthStencil ? info._aspects : EFormatAspect::kColor;
                status = ToDxgiViewFormat(test._format, test._format, kind, aspect, false, native);
                write_mapping(status, native);
            }
            csv << '\n';
        }
    }

    void TestNegative(Results &results)
    {
        DXGI_FORMAT native = DXGI_FORMAT_R8_UNORM;
        results.Expect(ToDxgiFormat(EPixelFormat::kUnknown, native) == EFormatStatus::kInvalidFormat && native == DXGI_FORMAT_UNKNOWN,
                       "FMT-05 unknown rejected with cleared output");
        results.Expect(ToDxgiFormat(static_cast<EPixelFormat>(65535), native) == EFormatStatus::kInvalidFormat, "FMT-05 out-of-range rejected");
        results.Expect(ToDxgiViewFormat(EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA8UnormSrgb, EFormatViewKind::kShaderResource,
                                       EFormatAspect::kColor, false, native) == EFormatStatus::kIncompatibleView, "FMT-05 mutable flag required");
        results.Expect(ToDxgiViewFormat(EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA16Float, EFormatViewKind::kShaderResource,
                                       EFormatAspect::kColor, true, native) == EFormatStatus::kIncompatibleView, "FMT-05 different layout rejected");
        results.Expect(ToDxgiViewFormat(EPixelFormat::kRGBA8UnormSrgb, EPixelFormat::kRGBA8UnormSrgb, EFormatViewKind::kStorage,
                                       EFormatAspect::kColor, false, native) == EFormatStatus::kUnsupported, "FMT-05 sRGB UAV rejected");
        for (const auto format : {EPixelFormat::kBC1Unorm, EPixelFormat::kBC3Unorm, EPixelFormat::kBC5Unorm,
                                  EPixelFormat::kBC6HUfloat, EPixelFormat::kBC7Unorm})
        {
            for (const auto kind : {EFormatViewKind::kStorage, EFormatViewKind::kRenderTarget})
                results.Expect(ToDxgiViewFormat(format, format, kind, EFormatAspect::kColor, false, native) == EFormatStatus::kUnsupported,
                               std::string("FMT-05 compressed attachment rejected ") + GetFormatInfo(format)._name);
        }
        results.Expect(ToDxgiViewFormat(EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD24UnormS8Uint, EFormatViewKind::kShaderResource,
                                       EFormatAspect::kDepth | EFormatAspect::kStencil, false, native) == EFormatStatus::kIncompatibleView,
                       "FMT-05 depth+stencil combined SRV rejected");
        results.Expect(ToDxgiViewFormat(EPixelFormat::kD32Float, EPixelFormat::kD32Float, EFormatViewKind::kShaderResource,
                                       EFormatAspect::kStencil, false, native) == EFormatStatus::kIncompatibleView, "FMT-05 absent stencil rejected");
        EPixelFormat format;
        results.Expect(FromDxgiFormat(DXGI_FORMAT_R8G8B8A8_TYPELESS, format) == EFormatStatus::kUnsupported &&
                       format == EPixelFormat::kUnknown, "FMT-05 typeless not promoted to public typed format");
        bool threw = false;
        try { ConvertToDXGIFormat(static_cast<EALGFormat>(65535)); }
        catch (const std::invalid_argument &) { threw = true; }
        results.Expect(threw, "FMT-05 legacy invalid conversion diagnostic");
        results.Expect(ConvertToDXGIFormat(EALGFormat::kALGFormatUNKOWN) == DXGI_FORMAT_UNKNOWN, "FMT-05 absent PSO attachment compatible");
    }

    void TestCapabilities(ID3D12Device *device, Results &results, const std::filesystem::path &output)
    {
        D3DFormatCapabilitiesCache cache;
        FormatCapabilities actual;
        results.Expect(cache.Query(EPixelFormat::kRGBA8Unorm, ETextureDimension::k2D, EFormatAspect::kColor, actual) ==
                       EFormatStatus::kInvalidArgument, "FMT-07 cache unbound device rejected");
        cache.Reset(device);
        std::ofstream csv(output / "format-capabilities.csv");
        csv << "format,dimension,aspect,status,native_support1,native_support2,srv_support1,srv_support2,msaa,oracle_match\n";
        const std::array dimensions{ETextureDimension::k1D, ETextureDimension::k2D, ETextureDimension::k3D, ETextureDimension::kCube};
        const std::array dimension_flags{D3D12_FORMAT_SUPPORT1_TEXTURE1D, D3D12_FORMAT_SUPPORT1_TEXTURE2D,
                                         D3D12_FORMAT_SUPPORT1_TEXTURE3D, D3D12_FORMAT_SUPPORT1_TEXTURECUBE};
        for (const auto &test : kFormats)
        {
            const auto &info = GetFormatInfo(test._format);
            std::vector<EFormatAspect> aspects;
            if (info._aspects == EFormatAspect::kColor) aspects.push_back(EFormatAspect::kColor);
            else
            {
                aspects.push_back(EFormatAspect::kDepth);
                if ((info._aspects & EFormatAspect::kStencil) != EFormatAspect::kNone) aspects.push_back(EFormatAspect::kStencil);
            }
            D3D12_FEATURE_DATA_FORMAT_SUPPORT native_support{test._native};
            CheckHr(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &native_support, sizeof(native_support)));
            for (const auto aspect : aspects)
            {
                D3D12_FEATURE_DATA_FORMAT_SUPPORT srv_support{NativeSrv(test, aspect)};
                CheckHr(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &srv_support, sizeof(srv_support)));
                for (std::size_t dimension_index = 0; dimension_index < dimensions.size(); ++dimension_index)
                {
                    ++results._capability_rows;
                    const auto dimension = dimensions[dimension_index];
                    bool supported = (native_support.Support1 & dimension_flags[dimension_index]) != 0;
                    if (dimension == ETextureDimension::kCube)
                        supported = supported && (native_support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
                    const auto status = cache.Query(test._format, dimension, aspect, actual);
                    bool match = status == (supported ? EFormatStatus::kSuccess : EFormatStatus::kUnsupported);
                    FormatCapabilities expected;
                    expected._texture_1d = (native_support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE1D) != 0;
                    expected._texture_2d = (native_support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
                    expected._texture_3d = (native_support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE3D) != 0;
                    expected._texture_cube = (native_support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURECUBE) != 0;
                    if (supported)
                    {
                        const bool color = aspect == EFormatAspect::kColor;
                        expected._shader_load = (srv_support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) != 0;
                        expected._sampled = (srv_support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) != 0;
                        expected._filterable = expected._sampled;
                        const bool uav = color && !info._is_srgb &&
                                         (srv_support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0;
                        expected._storage_read = uav && (srv_support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
                        expected._storage_write = uav && (srv_support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
                        expected._color_attachment = color && (native_support.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0;
                        expected._blendable = expected._color_attachment && (native_support.Support1 & D3D12_FORMAT_SUPPORT1_BLENDABLE) != 0;
                        expected._depth_attachment = !color && dimension != ETextureDimension::k3D &&
                                                     (native_support.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) != 0;
                        expected._copy_src = expected._copy_dst = true;
                        expected._typed_buffer = color && (native_support.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER) != 0;
                        expected._msaa_sample_counts = 1;
                        if (dimension == ETextureDimension::k2D && (expected._color_attachment || expected._depth_attachment))
                        {
                            for (UINT count = 2; count <= 32; count *= 2)
                            {
                                D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS query{test._native, count,
                                                                                 D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
                                CheckHr(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &query, sizeof(query)));
                                if (query.NumQualityLevels) expected._msaa_sample_counts |= count;
                            }
                        }
                    }
                    else ++results._unsupported;
                    match = match && SameCaps(actual, expected);
                    FormatCapabilities cached;
                    const auto cached_status = cache.Query(test._format, dimension, aspect, cached);
                    match = match && cached_status == status && SameCaps(cached, actual);
                    results.Expect(match, std::string("FMT-07 native oracle ") + info._name + "/" + std::to_string(dimension_index) +
                                          "/" + std::to_string(static_cast<unsigned>(aspect)));
                    csv << info._name << ',' << dimension_index << ',' << static_cast<unsigned>(aspect) << ',' << GetFormatStatusName(status) << ','
                        << static_cast<unsigned>(native_support.Support1) << ',' << static_cast<unsigned>(native_support.Support2) << ','
                        << static_cast<unsigned>(srv_support.Support1) << ',' << static_cast<unsigned>(srv_support.Support2) << ','
                        << actual._msaa_sample_counts << ',' << (match ? 1 : 0) << '\n';
                }
            }
        }
        cache.Reset(nullptr);
        results.Expect(cache.Query(EPixelFormat::kRGBA8Unorm, ETextureDimension::k2D, EFormatAspect::kColor, actual) ==
                       EFormatStatus::kInvalidArgument, "FMT-07 reset invalidates cached supported result");
        cache.Reset(device);
        results.Expect(cache.Query(EPixelFormat::kRGBA8Unorm, ETextureDimension::k2D, EFormatAspect::kColor, actual) ==
                       EFormatStatus::kSuccess, "FMT-07 rebind queries live device");
        results.Expect(cache.Query(EPixelFormat::kUnknown, ETextureDimension::k2D, EFormatAspect::kColor, actual) ==
                       EFormatStatus::kInvalidFormat, "FMT-07 invalid format cache rejected");
        results.Expect(QueryFormatCapabilities(nullptr, EPixelFormat::kRGBA8Unorm, ETextureDimension::k2D,
                                              EFormatAspect::kColor, actual) == EFormatStatus::kInvalidArgument,
                       "FMT-07 direct null device rejected");
        results.Expect(cache.Query(EPixelFormat::kRGBA8Unorm, static_cast<ETextureDimension>(255), EFormatAspect::kColor, actual) ==
                       EFormatStatus::kInvalidArgument, "FMT-07 invalid dimension cache rejected");
        cache.Reset(nullptr);
    }

    D3D12_RESOURCE_DESC TextureDesc(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags)
    {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = desc.Height = 4;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Flags = flags;
        return desc;
    }

    ComPtr<ID3D12Resource> CreateTexture(ID3D12Device *device, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                                       D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE *clear = nullptr)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ComPtr<ID3D12Resource> resource;
        const auto desc = TextureDesc(format, flags);
        CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, clear, IID_PPV_ARGS(&resource)));
        return resource;
    }

    void TestDepthViews(ID3D12Device *device, Results &results)
    {
        struct DepthCase { EPixelFormat _format; DXGI_FORMAT _resource; DXGI_FORMAT _dsv; DXGI_FORMAT _depth; DXGI_FORMAT _stencil; };
        const std::array cases{
            DepthCase{EPixelFormat::kD16Unorm, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_UNKNOWN},
            DepthCase{EPixelFormat::kD24UnormS8Uint, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT,
                      DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_X24_TYPELESS_G8_UINT},
            DepthCase{EPixelFormat::kD32Float, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN},
            DepthCase{EPixelFormat::kD32FloatS8Uint, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
                      DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT}
        };
        ComPtr<ID3D12DescriptorHeap> dsv_heap, srv_heap;
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.NumDescriptors = 2;
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&dsv_heap)));
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&srv_heap)));
        for (const auto &test : cases)
        {
            DXGI_FORMAT native;
            results.Expect(ToDxgiResourceFormat(test._format, false, native) == EFormatStatus::kSuccess && native == test._resource,
                           std::string("FMT-04 resource typeless ") + GetFormatInfo(test._format)._name);
            results.Expect(ToDxgiViewFormat(test._format, test._format, EFormatViewKind::kDepthStencil,
                                           GetFormatInfo(test._format)._aspects, false, native) == EFormatStatus::kSuccess && native == test._dsv,
                           std::string("FMT-04 DSV typed ") + GetFormatInfo(test._format)._name);
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support{test._dsv};
            CheckHr(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)));
            if ((support.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) == 0)
            {
                ++results._depth_unsupported;
                results._tests << "HARDWARE_UNSUPPORTED FMT-04 " << GetFormatInfo(test._format)._name << '\n';
                continue;
            }
            auto resource = CreateTexture(device, test._resource, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
            dsv.Format = native;
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            device->CreateDepthStencilView(resource.Get(), &dsv, dsv_heap->GetCPUDescriptorHandleForHeapStart());
            for (const auto aspect : {EFormatAspect::kDepth, EFormatAspect::kStencil})
            {
                if (aspect == EFormatAspect::kStencil && test._stencil == DXGI_FORMAT_UNKNOWN) continue;
                const auto expected = aspect == EFormatAspect::kDepth ? test._depth : test._stencil;
                results.Expect(ToDxgiViewFormat(test._format, test._format, EFormatViewKind::kShaderResource, aspect, false, native) ==
                               EFormatStatus::kSuccess && native == expected, "FMT-04 explicit SRV plane format");
                D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                srv.Format = native;
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srv.Texture2D.MipLevels = 1;
                srv.Texture2D.PlaneSlice = aspect == EFormatAspect::kStencil ? 1 : 0;
                device->CreateShaderResourceView(resource.Get(), &srv, srv_heap->GetCPUDescriptorHandleForHeapStart());
            }
            ++results._depth_created;
        }
    }

    void TestMutableViews(ID3D12Device *device, Results &results)
    {
        ComPtr<ID3D12DescriptorHeap> heap;
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap_desc.NumDescriptors = 2;
        CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)));
        DXGI_FORMAT native;
        results.Expect(ToDxgiResourceFormat(EPixelFormat::kRGBA8Unorm, true, native) == EFormatStatus::kSuccess &&
                       native == DXGI_FORMAT_R8G8B8A8_TYPELESS, "FMT-03 mutable color resource uses typeless");
        auto resource = CreateTexture(device, native, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
        for (const auto format : {EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA8UnormSrgb})
        {
            results.Expect(ToDxgiViewFormat(EPixelFormat::kRGBA8Unorm, format, EFormatViewKind::kShaderResource,
                                           EFormatAspect::kColor, true, native) == EFormatStatus::kSuccess, "FMT-03 explicit linear/sRGB pair");
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = native;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(resource.Get(), &srv, heap->GetCPUDescriptorHandleForHeapStart());
        }
    }

    void TestReadback(ID3D12Device *device, Results &results, const std::filesystem::path &output)
    {
        ComPtr<ID3D12CommandQueue> queue;
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        CheckHr(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
        ComPtr<ID3D12CommandAllocator> allocator;
        CheckHr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
        ComPtr<ID3D12GraphicsCommandList> command;
        CheckHr(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&command)));
        ComPtr<ID3D12Fence> fence;
        CheckHr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        ComPtr<ID3D12DescriptorHeap> rtv_heap;
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap_desc.NumDescriptors = 1;
        CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&rtv_heap)));
        UINT64 fence_value = 0;
        std::ofstream csv(output / "readback.csv");
        csv << "format,pixels,expected_r,expected_g,expected_b,expected_a,match\n";
        for (const auto format : {EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA16Float})
        {
            DXGI_FORMAT native;
            results.Expect(ToDxgiResourceFormat(format, false, native) == EFormatStatus::kSuccess, "FMT-09 readback format mapped");
            D3D12_CLEAR_VALUE clear{};
            clear.Format = native;
            clear.Color[0] = 1.0f; clear.Color[1] = 0.5f; clear.Color[2] = 0.25f; clear.Color[3] = 1.0f;
            auto resource = CreateTexture(device, native, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear);
            D3D12_RENDER_TARGET_VIEW_DESC rtv{};
            rtv.Format = native;
            rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            device->CreateRenderTargetView(resource.Get(), &rtv, rtv_heap->GetCPUDescriptorHandleForHeapStart());
            command->ClearRenderTargetView(rtv_heap->GetCPUDescriptorHandleForHeapStart(), clear.Color, 0, nullptr);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
            command->ResourceBarrier(1, &barrier);
            const auto texture_desc = resource->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows = 0;
            UINT64 row_bytes = 0, total_bytes = 0;
            device->GetCopyableFootprints(&texture_desc, 0, 1, 0, &footprint, &rows, &row_bytes, &total_bytes);
            D3D12_RESOURCE_DESC buffer_desc{};
            buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer_desc.Width = total_bytes;
            buffer_desc.Height = buffer_desc.DepthOrArraySize = buffer_desc.MipLevels = 1;
            buffer_desc.SampleDesc.Count = 1;
            buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            ComPtr<ID3D12Resource> readback;
            CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                    nullptr, IID_PPV_ARGS(&readback)));
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = resource.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            command->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            CheckHr(command->Close());
            ID3D12CommandList *lists[]{command.Get()};
            queue->ExecuteCommandLists(1, lists);
            CheckHr(queue->Signal(fence.Get(), ++fence_value));
            HANDLE completion_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!completion_event) throw std::runtime_error("Fence event creation failed");
            const auto event_status = fence->SetEventOnCompletion(fence_value, completion_event);
            if (FAILED(event_status)) { CloseHandle(completion_event); CheckHr(event_status); }
            const auto waited = WaitForSingleObject(completion_event, 30000);
            CloseHandle(completion_event);
            if (waited != WAIT_OBJECT_0) throw std::runtime_error("Readback fence timeout");
            CheckHr(device->GetDeviceRemovedReason());
            results.Expect(fence->GetCompletedValue() >= fence_value, "FMT-09 readback observed only after GPU completion");
            void *mapped = nullptr;
            D3D12_RANGE read_range{0, static_cast<SIZE_T>(total_bytes)};
            CheckHr(readback->Map(0, &read_range, &mapped));
            bool matches = true;
            for (unsigned y = 0; y < 4; ++y)
            {
                const auto *row = static_cast<const unsigned char *>(mapped) + footprint.Offset + y * footprint.Footprint.RowPitch;
                for (unsigned x = 0; x < 4; ++x)
                {
                    if (format == EPixelFormat::kRGBA8Unorm)
                    {
                        const std::array expected{255, 128, 64, 255};
                        for (unsigned channel = 0; channel < 4; ++channel)
                            matches = matches && std::abs(static_cast<int>(row[x * 4 + channel]) - expected[channel]) <= 1;
                    }
                    else
                    {
                        const std::array<std::uint16_t, 4> expected{0x3c00, 0x3800, 0x3400, 0x3c00};
                        std::array<std::uint16_t, 4> pixel{};
                        std::memcpy(pixel.data(), row + x * 8, sizeof(pixel));
                        matches = matches && pixel == expected;
                    }
                    ++results._readback_pixels;
                }
            }
            const D3D12_RANGE written_range{0, 0};
            readback->Unmap(0, &written_range);
            results.Expect(matches, std::string("FMT-09 independent clear/readback values ") + GetFormatInfo(format)._name);
            csv << GetFormatInfo(format)._name << ",16,1,0.5,0.25,1," << (matches ? 1 : 0) << '\n';
            CheckHr(allocator->Reset());
            CheckHr(command->Reset(allocator.Get(), nullptr));
        }
        CheckHr(command->Close());
    }
}

int wmain(int argc, wchar_t **argv)
{
    std::filesystem::path output;
    bool gbv = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::wstring argument = argv[index];
        if (argument == L"--output" && index + 1 < argc) output = argv[++index];
        else if (argument == L"--gbv") gbv = true;
        else return 2;
    }
    if (output.empty()) return 2;
    output = std::filesystem::absolute(output).lexically_normal().make_preferred();
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    Results results;
    results._tests.open(output / "tests.log");
    DebugLog log;
    log._stream.open(output / "debug-messages.log");
    ComPtr<ID3D12Device> device;
    std::unique_ptr<D3DDebugMessageCapture> message_capture;
    std::string message_transport = "unavailable";
    bool complete_message_evidence = false;
    bool runtime_failed = false;
    try
    {
        ComPtr<ID3D12Debug1> debug;
        CheckHr(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        debug->EnableDebugLayer();
        debug->SetEnableGPUBasedValidation(gbv ? TRUE : FALSE);
        ComPtr<IDXGIFactory6> factory;
        CheckHr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
        for (UINT index = 0;; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const auto enumerated = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (enumerated == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("No hardware DX12 device");
            CheckHr(enumerated);
            DXGI_ADAPTER_DESC1 desc{};
            CheckHr(adapter->GetDesc1(&desc));
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                std::ofstream environment(output / "device.txt");
                environment << "vendor_id=" << desc.VendorId << "\ndevice_id=" << desc.DeviceId << "\n";
                LARGE_INTEGER version{};
                if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)))
                    environment << "driver_version=" << version.QuadPart << "\n";
                std::wcout << L"Adapter: " << desc.Description << '\n';
                break;
            }
        }
        ComPtr<ID3D12InfoQueue> info;
        CheckHr(device.As(&info));
        info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
        info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
        message_capture = std::make_unique<D3DDebugMessageCapture>(
            device.Get(), std::make_shared<std::atomic_bool>(false), DebugLog::Message, &log);
        message_transport = message_capture->Transport();
        TestMappings(results);
        WriteFormatTable(output);
        TestNegative(results);
        TestCapabilities(device.Get(), results, output);
        TestDepthViews(device.Get(), results);
        TestMutableViews(device.Get(), results);
        TestReadback(device.Get(), results, output);
        CheckHr(device->GetDeviceRemovedReason());
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        results._tests << "EXCEPTION " << error.what() << '\n';
        std::cerr << error.what() << '\n';
    }
    if (message_capture)
    {
        try
        {
            message_capture->Finish();
            complete_message_evidence = true;
        }
        catch (const std::exception &error)
        {
            runtime_failed = true;
            results._tests << "MESSAGE_CAPTURE_EXCEPTION " << error.what() << '\n';
            std::cerr << error.what() << '\n';
        }
    }
    const bool failed = runtime_failed || !complete_message_evidence || results._failures != 0 || log._errors.load() != 0;
    std::ofstream(output / "result.json")
        << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << results._checks << ",\"failures\":" << results._failures
        << ",\"debug_errors\":" << (complete_message_evidence ? std::to_string(log._errors.load()) : "null")
        << ",\"observed_debug_errors\":" << log._errors.load()
        << ",\"message_transport\":\"" << message_transport << "\",\"complete_message_evidence\":"
        << (complete_message_evidence ? "true" : "false") << ",\"capability_rows\":" << results._capability_rows
        << ",\"hardware_unsupported_dimension_rows\":" << results._unsupported << ",\"depth_resources_created\":" << results._depth_created
        << ",\"hardware_unsupported_depth_formats\":" << results._depth_unsupported
        << ",\"readback_pixels\":" << results._readback_pixels << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false")
        << ",\"gbv\":" << (gbv ? "true" : "false") << "}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
              << " debug_errors=" << (complete_message_evidence ? std::to_string(log._errors.load()) : "unavailable") << '\n';
    return failed ? 1 : 0;
}
