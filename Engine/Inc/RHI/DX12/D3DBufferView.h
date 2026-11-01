#pragma once

#include "RHI/Types/BufferView.h"
#include <d3d12.h>

namespace Ailu::RHI::DX12
{
    struct BufferViewNativeDesc
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC _srv{};
        D3D12_UNORDERED_ACCESS_VIEW_DESC _uav{};
        D3D12_CONSTANT_BUFFER_VIEW_DESC _cbv{};
    };

    AILU_API const char *BuildBufferViewDesc(ID3D12Device *device, const RHI::BufferViewDesc &view, const RHI::BufferDesc &resource_desc,
                                            ID3D12Resource *resource, BufferViewNativeDesc &native,
                                            const RHI::BufferDesc *counter_desc = nullptr, ID3D12Resource *counter = nullptr);
}
