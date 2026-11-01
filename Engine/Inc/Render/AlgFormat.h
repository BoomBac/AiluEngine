#pragma once
#ifndef __ALG_FORMAT_H__
#define __ALG_FORMAT_H__
//#include "Framework/Common/Assert.h"
//#include "GlobalMarco.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/ReflectionMacros.h"
#include "generated/AlgFormat.gen.h"

namespace Ailu
{
    AENUM()
    enum class EALGFormat : u16
    {
        kALGFormatUNKOWN,
        kALGFormatR32G32B32A32_TYPELESS,
        kALGFormatR32G32B32A32_FLOAT,
        kALGFormatR32G32B32A32_UINT,
        kALGFormatR32G32B32A32_SINT,
        kALGFormatR32G32B32_TYPELESS,
        kALGFormatR32G32B32_FLOAT,
        kALGFormatR32G32B32_UINT,
        kALGFormatR32G32B32_SINT,
        kALGFormatR16G16B16A16_TYPELESS,
        kALGFormatR16G16B16A16_FLOAT,
        kALGFormatR16G16B16A16_UNORM,
        kALGFormatR16G16B16A16_UINT,
        kALGFormatR16G16B16A16_SNORM,
        kALGFormatR16G16B16A16_SINT,
        kALGFormatR32G32_TYPELESS,
        kALGFormatR32G32_FLOAT,
        kALGFormatR32G32_UINT,
        kALGFormatR32G32_SINT,
        kALGFormatR32G8X24_TYPELESS,
        kALGFormatD32_FLOAT_S8X24_UINT,
        kALGFormatR32_FLOAT_X8X24_TYPELESS,
        kALGFormatX32_TYPELESS_G8X24_UINT,
        kALGFormatR10G10B10A2_TYPELESS,
        kALGFormatR10G10B10A2_UNORM,
        kALGFormatR10G10B10A2_UINT,
        kALGFormatR11G11B10_FLOAT,
        kALGFormatR8G8B8A8_TYPELESS,
        kALGFormatR8G8B8A8_UNORM,
        kALGFormatR8G8B8A8_UNORM_SRGB,
        kALGFormatR8G8B8A8_UINT,
        kALGFormatR8G8B8A8_SNORM,
        kALGFormatR8G8B8A8_SINT,
        kALGFormatR16G16_TYPELESS,
        kALGFormatR16G16_FLOAT,
        kALGFormatR16G16_UNORM,
        kALGFormatR16G16_UINT,
        kALGFormatR16G16_SNORM,
        kALGFormatR16G16_SINT,
        kALGFormatR32_TYPELESS,
        kALGFormatD32_FLOAT,
        kALGFormatR32_FLOAT,
        kALGFormatR32_UINT,
        kALGFormatR32_SINT,
        kALGFormatR24G8_TYPELESS,
        kALGFormatD24S8_UINT,
        kALGFormatR24_UNORM_X8_TYPELESS,
        kALGFormatX24_TYPELESS_G8_UINT,
        kALGFormatR8G8_TYPELESS,
        kALGFormatR8G8_UNORM,
        kALGFormatR8G8_UINT,
        kALGFormatR8G8_SNORM,
        kALGFormatR8G8_SINT,
        kALGFormatR16_TYPELESS,
        kALGFormatR16_FLOAT,
        kALGFormatD16_UNORM,
        kALGFormatR16_UNORM,
        kALGFormatR16_UINT,
        kALGFormatR16_SNORM,
        kALGFormatR16_SINT,
        kALGFormatR8_TYPELESS,
        kALGFormatR8_UNORM,
        kALGFormatR8_UINT,
        kALGFormatR8_SNORM,
        kALGFormatR8_SINT,
        kALGFormatA8_UNORM,
        kALGFormatR1_UNORM,
        kALGFormatR9G9B9E5_SHAREDEXP,
        kALGFormatR8G8_B8G8_UNORM,
        kALGFormatG8R8_G8B8_UNORM,
        kALGFormatBC1_TYPELESS,
        kALGFormatBC1_UNORM,
        kALGFormatBC1_UNORM_SRGB,
        kALGFormatBC2_TYPELESS,
        kALGFormatBC2_UNORM,
        kALGFormatBC2_UNORM_SRGB,
        kALGFormatBC3_TYPELESS,
        kALGFormatBC3_UNORM,
        kALGFormatBC3_UNORM_SRGB,
        kALGFormatBC4_TYPELESS,
        kALGFormatBC4_UNORM,
        kALGFormatBC4_SNORM,
        kALGFormatBC5_TYPELESS,
        kALGFormatBC5_UNORM,
        kALGFormatBC5_SNORM,
        kALGFormatB5G6R5_UNORM,
        kALGFormatB5G5R5A1_UNORM,
        kALGFormatB8G8R8A8_UNORM,
        kALGFormatB8G8R8X8_UNORM,
        kALGFormatR10G10B10_XR_BIAS_A2_UNORM,
        kALGFormatB8G8R8A8_TYPELESS,
        kALGFormatB8G8R8A8_UNORM_SRGB,
        kALGFormatB8G8R8X8_TYPELESS,
        kALGFormatB8G8R8X8_UNORM_SRGB,
        kALGFormatBC6H_TYPELESS,
        kALGFormatBC6H_UF16,
        kALGFormatBC6H_SF16,
        kALGFormatBC7_TYPELESS,
        kALGFormatBC7_UNORM,
        kALGFormatBC7_UNORM_SRGB
    };


    AILU_API i8 GetFormatChannel(const EALGFormat &format);

    static bool IsShadowMapFormat(const EALGFormat &format)
    {
        switch (format)
        {
            case EALGFormat::kALGFormatR8G8B8A8_UNORM:
                return false;
            case EALGFormat::kALGFormatD24S8_UINT:
                return true;
            case EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT:
                return true;
            case EALGFormat::kALGFormatR24G8_TYPELESS:
                return true;
            case EALGFormat::kALGFormatR32_FLOAT:
                return true;
            case EALGFormat::kALGFormatD32_FLOAT:
                return true;
        }
        return false;
    }

    // Zero denotes compressed, unknown or unsupported pixel size; native-only RGB10A2 keeps its legacy four-byte result.
    AILU_API u16 GetPixelByteSize(const EALGFormat &format);

}// namespace Ailu

#endif// !ALG_FORMAT_H__
