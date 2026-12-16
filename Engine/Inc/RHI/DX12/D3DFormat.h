#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/Types/Format.h"
#include <array>
#include <cstdint>
#include <dxgiformat.h>
#include <mutex>

struct ID3D12Device;

namespace Ailu
{
    enum class EALGFormat : std::uint16_t;
    // Compatibility entry point for backend callers. Unknown is valid only as an absent attachment.
    AILU_API DXGI_FORMAT ConvertToDXGIFormat(const EALGFormat &format);
}

namespace Ailu::RHI::DX12
{
    AILU_API EFormatStatus ToDxgiFormat(EPixelFormat format, DXGI_FORMAT &native_format);
    AILU_API EFormatStatus FromDxgiFormat(DXGI_FORMAT native_format, EPixelFormat &format);
    AILU_API EFormatStatus TryConvertToDXGIFormat(EALGFormat format, DXGI_FORMAT &native_format);
    AILU_API EFormatStatus ToDxgiResourceFormat(EPixelFormat format, bool mutable_format, DXGI_FORMAT &native_format);
    AILU_API EFormatStatus ToDxgiViewFormat(EPixelFormat resource_format, EPixelFormat view_format, EFormatViewKind kind,
                                          EFormatAspect aspect, bool mutable_format, DXGI_FORMAT &native_format);
    AILU_API EFormatStatus QueryFormatCapabilities(ID3D12Device *device, EPixelFormat format, ETextureDimension dimension,
                                                   EFormatAspect aspect, FormatCapabilities &capabilities);

    // The context owns this cache and the borrowed device. Reset before releasing/replacing the device.
    class AILU_API D3DFormatCapabilitiesCache
    {
    public:
        void Reset(ID3D12Device *device);
        EFormatStatus Query(EPixelFormat format, ETextureDimension dimension, EFormatAspect aspect, FormatCapabilities &capabilities);

    private:
        struct Entry
        {
            bool _queried = false;
            EFormatStatus _status = EFormatStatus::kInvalidFormat;
            FormatCapabilities _capabilities{};
        };
        static constexpr std::size_t kAspectCount = 3;
        static constexpr std::size_t kDimensionCount = 4;
        std::array<Entry, static_cast<std::size_t>(EPixelFormat::kCount) * kDimensionCount * kAspectCount> _entries{};
        ID3D12Device *_device = nullptr;
        std::mutex _mutex;
    };
}
